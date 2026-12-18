/* Admission test, not an enabled renderer prototype. Reuses the real mode9
 * probe and its executable wrappers. Demonstrates observer gaps that forbid
 * opaque logical completion under the current task's fail-closed contract. */
#define _GNU_SOURCE
#include "mode9_access_probe.h"
#include <assert.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

uint8_t* vm_base;
static volatile uint8_t observed;

int main(int argc, char** argv)
{
    assert(argc == 2 && argv[1][0] == '/');
    const uint32_t offset = 0x740000, size = 0x3A0000;
    vm_base = mmap(NULL, 0x100000000ull, PROT_NONE,
                   MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    assert(vm_base != MAP_FAILED);
    uint8_t* memory = vm_base + 0xC0000000ull + offset;
    assert(mprotect(memory, size, PROT_READ | PROT_WRITE) == 0);
    memset(memory, 0xA5, size);
    void* libc = dlopen("libc.so.6", RTLD_NOW | RTLD_LOCAL);
    assert(libc);
    ssize_t (*libc_write)(int, const void*, size_t) = dlsym(libc, "write");
    assert(libc_write);
    const char* names[] = {"wrapped_mapping", "direct_mapping", "process_vm_readv",
                           "direct_kernel_write", "shared_libc_write", "wrapped_write"};
    for (unsigned test = 0; test < sizeof names / sizeof names[0]; test++) {
        char path[4096];
        assert(snprintf(path, sizeof path, "%s/%s.bin", argv[1], names[test]) > 0);
        unlink(path);
        pid_t child = fork(); assert(child >= 0);
        if (!child) {
            int pipefd[2]; assert(pipe(pipefd) == 0);
            assert(setenv("TJ_MODE9_ACCESS_PROBE", path, 1) == 0);
            mode9_access_probe_tile(2, 0, offset, size, 5120, 9, 0, 3, 1);
            assert(MODE9_PROBE_ACTIVE());
            errno = 0;
            switch (test) {
            case 0:
                mprotect(memory, size, PROT_READ);
                _exit(10); /* wrapper should terminate first */
            case 1:
                /* No new guard: deliberately exercise the existing guard's
                 * unmediated syscall path in this synthetic child only. */
                assert(syscall(SYS_mprotect, memory, size, PROT_READ) == 0);
                assert(MODE9_PROBE_ACTIVE());
                observed = *(volatile uint8_t*)memory;
                assert(observed == 0xA5);
                observed = *(volatile uint8_t*)(memory + size - 1);
                assert(observed == 0xA5);
                break;
            case 2: {
                uint8_t byte = 0;
                struct iovec local = {&byte, 1}, remote = {memory + size - 1, 1};
                assert(process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == -1);
                assert(errno == EFAULT && byte == 0);
                break;
            }
            case 3:
                assert(syscall(SYS_write, pipefd[1], memory, 1) == -1);
                assert(errno == EFAULT);
                break;
            case 4:
                assert(libc_write(pipefd[1], memory, 1) == -1);
                assert(errno == EFAULT);
                break;
            case 5:
                write(pipefd[1], memory, 1);
                _exit(11); /* executable wrapper should terminate first */
            }
            assert(MODE9_PROBE_ACTIVE());
            _exit(0);
        }
        int status; assert(waitpid(child, &status, 0) == child && WIFEXITED(status));
        int expected_exit = test == 0 || test == 2 || test == 5 ? 86 : 0;
        assert(WEXITSTATUS(status) == expected_exit);
        int fd = open(path, O_RDONLY); assert(fd >= 0);
        mode9_probe_event events[2];
        assert(read(fd, events, sizeof events) == sizeof events);
        char tail; assert(read(fd, &tail, 1) == 0); close(fd);
        assert(events[0].event == MODE9_EVENT_ARM && events[0].generation == 1);
        assert(events[0].offset == offset && events[0].allocation_size == size &&
               events[0].pitch == 5120 && events[0].compression == 9 &&
               events[0].base == 0 && events[0].bank == 3);
        unsigned expected_event = expected_exit ? MODE9_EVENT_ACCESS : MODE9_EVENT_END;
        assert(events[1].event == expected_event);
        if (test == 0) assert(events[1].operation == MODE9_OP_MAPPING);
        if (test == 5) assert(events[1].operation == MODE9_OP_KERNEL_READ);
        for (unsigned i = 0; i < size; i++) assert(memory[i] == 0xA5);
        printf("PASS %-22s exit=%d event=%llu generation=%llu backing=unchanged %s\n",
               names[test], WEXITSTATUS(status), (unsigned long long)events[1].event,
               (unsigned long long)events[1].generation,
               expected_exit ? "mediated terminal control" : "UNMEDIATED: admission blocked");
    }
    puts("GUARDED LOGICAL DEPTH ADMISSION: REFUSED (mapping/kernel observer boundary incomplete)");
    assert(munmap(vm_base, 0x100000000ull) == 0);
    dlclose(libc);
    return 0;
}
