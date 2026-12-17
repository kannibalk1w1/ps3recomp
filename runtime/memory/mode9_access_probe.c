#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "mode9_access_probe.h"
#if defined(PS3RECOMP_MODE9_ACCESS_PROBE) && defined(__linux__)
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

extern uint8_t* vm_base;
extern void mode9_access_probe_ppu_snapshot(uint64_t*, uint64_t*, uint64_t*)
    __attribute__((weak));
uint32_t mode9_access_probe_armed;
static int output_fd = -1;
static uint32_t captured;
enum { CAPTURE_LIVE = 0, CAPTURE_FAULT = 1, CAPTURE_END_WRITING = 2,
       CAPTURE_END_COMPLETE = 3 };
static uint32_t guard_ready;
static mode9_probe_event descriptor;
static uintptr_t host_begin, host_end;
static pthread_mutex_t arm_lock = PTHREAD_MUTEX_INITIALIZER;

/* Lock-free atomic builtins, clock_gettime, Linux gettid, write and _exit only
 * in the recording path. No allocation, stdio, symbolizer or stack unwinding.
 * Descriptor and mapping bounds are immutable once published. */
_Static_assert(__atomic_always_lock_free(sizeof(uint32_t), 0), "signal capture requires lock-free u32");
static void emit(mode9_probe_event* e)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) == 0)
        e->monotonic_ns = (uint64_t)now.tv_sec * 1000000000ull + now.tv_nsec;
    e->pid = (uint64_t)getpid();
    e->host_tid = (uint64_t)syscall(SYS_gettid);
    if (mode9_access_probe_ppu_snapshot)
        mode9_access_probe_ppu_snapshot(&e->ppu_thread, &e->ppu_cia, &e->ppu_lr);
    const char* data = (const char*)e;
    size_t left = sizeof(*e);
    while (left) {
        ssize_t n = write(output_fd, data, left);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) _exit(90);
        data += n; left -= (size_t)n;
    }
}
static __attribute__((noreturn)) void terminate_event(mode9_probe_event* e, int code)
{
    /* First fault wins over END, including an END callback interrupted on the
     * same thread. A second fault waits for the terminal recorder to exit. */
    uint32_t previous = __atomic_load_n(&captured, __ATOMIC_SEQ_CST);
    for (;;) {
        if (previous == CAPTURE_FAULT)
            for (;;) syscall(SYS_sched_yield);
        if (__atomic_compare_exchange_n(&captured, &previous, CAPTURE_FAULT, 0,
                                         __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) break;
    }
    e->sequence = previous == CAPTURE_LIVE ? 2 : 3;
    emit(e);
    _exit(code);
}
int mode9_access_probe_snapshot(mode9_probe_event* out)
{
    if (!out || !__atomic_load_n(&guard_ready, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&captured, __ATOMIC_ACQUIRE)) return 0;
    *out = descriptor;
    return !__atomic_load_n(&captured, __ATOMIC_ACQUIRE);
}
void mode9_access_probe_unsupported(uint32_t reason, uint64_t ea, uint64_t size,
                                  uintptr_t host_pc)
{
    if (!MODE9_PROBE_ACTIVE()) _exit(91);
    mode9_probe_event e = descriptor;
    e.event = MODE9_EVENT_UNSUPPORTED; e.operation = MODE9_OP_UNKNOWN;
    e.signal_number = 0; e.signal_code = reason;
    e.host_pc = host_pc; e.ea = ea; e.size = size;
    terminate_event(&e, 87);
}
void mode9_access_probe_finish(void)
{
    if (!MODE9_PROBE_ACTIVE()) return;
    mode9_probe_event e = descriptor;
    e.event = MODE9_EVENT_END; e.sequence = 2;
    e.host_pc = (uintptr_t)__builtin_return_address(0);
    uint32_t expected = CAPTURE_LIVE;
    if (!__atomic_compare_exchange_n(&captured, &expected, CAPTURE_END_WRITING, 0,
                                      __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
        for (;;) syscall(SYS_sched_yield);
    emit(&e);
    expected = CAPTURE_END_WRITING;
    if (!__atomic_compare_exchange_n(&captured, &expected, CAPTURE_END_COMPLETE, 0,
                                      __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
        for (;;) syscall(SYS_sched_yield); // terminal fault took priority
    /* Dedicated diagnostic process: END must never return to later guest or
     * destructor work, and must never manufacture a successful exit0. */
    _exit(85);
}
static void access_fault(int sig, siginfo_t* info, void* raw_context)
{
    (void)__atomic_load_n(&mode9_access_probe_armed, __ATOMIC_ACQUIRE);
    mode9_probe_event e = descriptor;
    e.event = MODE9_EVENT_ACCESS;
    e.signal_number = (uint64_t)sig;
    e.signal_code = (uint64_t)info->si_code;
    uintptr_t address = (uintptr_t)info->si_addr;
    e.ea = address - (uintptr_t)vm_base;
    e.flags = address >= host_begin && address < host_end ? 1u : 0u;
    e.size = 0; // instruction footprint unknown; do not invent a width
    ucontext_t* uc = (ucontext_t*)raw_context;
#if defined(__x86_64__)
    e.host_pc = (uint64_t)uc->uc_mcontext.gregs[REG_RIP];
    e.operation = (uc->uc_mcontext.gregs[REG_ERR] & 2) ? MODE9_OP_WRITE : MODE9_OP_READ;
#elif defined(__aarch64__)
    e.host_pc = uc->uc_mcontext.pc;
    e.operation = MODE9_OP_UNKNOWN;
#else
    (void)uc;
#endif
    terminate_event(&e, 86);
}
void mode9_access_probe_check(uint64_t ea, uint64_t size, uint32_t op,
    uintptr_t pc, int32_t image, uint32_t spu_pc, uint32_t lsa, uint32_t cmd)
{
    if (!MODE9_PROBE_ACTIVE() || !size) return;
    const uint64_t begin = 0xC0000000ull + descriptor.offset;
    const uint64_t end = begin + descriptor.allocation_size;
    if (ea >= end || (size <= UINT64_MAX - ea && ea + size <= begin)) return;
    mode9_probe_event e = descriptor;
    e.event = MODE9_EVENT_ACCESS; e.host_pc = pc;
    e.ea = ea; e.size = size; e.operation = op; e.flags = 1;
    e.spu_image = (uint64_t)(int64_t)image;
    e.spu_pc = spu_pc; e.spu_lsa = lsa; e.spu_cmd = cmd;
    terminate_event(&e, 86);
}
void mode9_access_probe_host(const void* p, uint64_t size, uint32_t op, uintptr_t pc)
{
    if (!MODE9_PROBE_ACTIVE()) return;
    uintptr_t ptr = (uintptr_t)p;
    if (ptr >= (uintptr_t)vm_base)
        mode9_access_probe_check(ptr - (uintptr_t)vm_base, size, op, pc, -1, 0, 0, 0);
}
void mode9_access_probe_tile(uint32_t index, uint32_t location, uint32_t offset,
    uint32_t size, uint32_t pitch, uint32_t compression, uint32_t base,
    uint32_t bank, uint32_t bound)
{
    if (MODE9_PROBE_ACTIVE()) {
        if (index != descriptor.index) {
            const uint64_t candidate_end = (uint64_t)offset + size;
            const uint64_t watched_end = descriptor.offset + descriptor.allocation_size;
            const int malformed = bound && (index >= 15 || location > 1 || !size || !pitch ||
                candidate_end > 0x100000000ull ||
                (location == 0 && candidate_end > (256ull << 20)));
            const int overlap = bound && location == 0 && size &&
                offset < watched_end && candidate_end > descriptor.offset;
            const int second_mode9 = bound && location == 0 && compression == 9;
            if (!malformed && !overlap && !second_mode9) return;
            mode9_probe_event e = descriptor;
            e.event = MODE9_EVENT_INVALIDATE; e.generation++;
            e.signal_code = index; // changed/alias descriptor index, no signal
            e.ea = 0xC0000000ull + offset; e.size = size;
            terminate_event(&e, 88);
        }
        if (location == descriptor.location && offset == descriptor.offset &&
            size == descriptor.allocation_size && pitch == descriptor.pitch &&
            compression == descriptor.compression && base == descriptor.base &&
            bank == descriptor.bank && bound == descriptor.bound) return;
        mode9_probe_event e = descriptor;
        e.event = MODE9_EVENT_INVALIDATE; e.generation++;
        e.signal_code = index;
        e.ea = 0xC0000000ull + offset; e.size = size;
        terminate_event(&e, 88);
    }
    if (location != 0 || compression != 9 || !bound) return;
    const char* path = getenv("TJ_MODE9_ACCESS_PROBE");
    if (!path || !*path) return;
    pthread_mutex_lock(&arm_lock);
    if (MODE9_PROBE_ACTIVE()) { pthread_mutex_unlock(&arm_lock); return; }
    output_fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_APPEND, 0600);
    if (output_fd < 0) _exit(90); // never run an unrecorded requested experiment
    if (atexit(mode9_access_probe_finish)) _exit(90);
    descriptor = (mode9_probe_event){0};
    descriptor.magic = 0x4d395052; descriptor.version = 1;
    descriptor.event = MODE9_EVENT_ARM; descriptor.sequence = 1;
    descriptor.generation = 1; descriptor.index = index; descriptor.location = location;
    descriptor.offset = offset; descriptor.allocation_size = size; descriptor.pitch = pitch;
    descriptor.compression = compression; descriptor.base = base; descriptor.bank = bank;
    descriptor.bound = bound; descriptor.spu_image = UINT64_MAX;
    descriptor.host_pc = (uintptr_t)__builtin_return_address(0);
    descriptor.ea = 0xC0000000ull + offset; descriptor.size = size;
    long page = sysconf(_SC_PAGESIZE);
    host_begin = (uintptr_t)vm_base + 0xC0000000ull + offset;
    host_end = host_begin + size;
    if (path[0] != '/' || !vm_base || page <= 0 || !size || !pitch ||
        index >= 15 || (uint64_t)offset + size > (256ull << 20) ||
        host_begin % (uintptr_t)page || size % (uintptr_t)page) {
        descriptor.event = MODE9_EVENT_SETUP_ERROR;
        emit(&descriptor); _exit(89);
    }
    struct sigaction action = {0};
    action.sa_sigaction = access_fault; action.sa_flags = SA_SIGINFO;
    sigemptyset(&action.sa_mask);
    /* This is a dedicated diagnostic process: every post-arm memory fault is
     * recorded and terminates, including out-of-range faults (flags=0). */
    if (sigaction(SIGSEGV, &action, NULL) || sigaction(SIGBUS, &action, NULL)) {
        descriptor.event = MODE9_EVENT_SETUP_ERROR;
        emit(&descriptor); _exit(89);
    }
    __atomic_store_n(&mode9_access_probe_armed, 1, __ATOMIC_RELEASE);
    /* The isolated executable wraps application mapping changes too. This
     * sole authorized arming operation deliberately uses the direct syscall. */
    if (syscall(SYS_mprotect, (void*)host_begin, size, PROT_NONE)) {
        descriptor.event = MODE9_EVENT_SETUP_ERROR;
        emit(&descriptor); _exit(89);
    }
    __atomic_store_n(&guard_ready, 1, __ATOMIC_RELEASE);
    mode9_probe_event arm_event = descriptor;
    emit(&arm_event);
    pthread_mutex_unlock(&arm_lock);
}
void mode9_access_probe_reset(void)
{
    if (!MODE9_PROBE_ACTIVE()) return;
    mode9_probe_event e = descriptor;
    e.event = MODE9_EVENT_RESET; e.generation++;
    terminate_event(&e, 88);
}
#elif defined(PS3RECOMP_MODE9_ACCESS_PROBE)
#error "mode9 access probe is a Linux-only terminating diagnostic"
#endif
