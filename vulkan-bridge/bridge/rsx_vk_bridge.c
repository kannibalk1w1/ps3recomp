/*
 * rsx_vk_bridge.c -- see rsx_vk_bridge.h.
 *
 * Compiled against the PATCHED runtime's headers. The upstream engine is
 * reached only through the bundle's exported C functions, declared below by
 * hand with plain integer types, so no upstream header (and no upstream
 * struct layout) is ever mixed with a patched one in this translation unit.
 */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE   /* dladdr, REG_RIP: TJ_VKB_EXPERIMENT_WATCH only */
#endif
#include "rsx_vk_bridge.h"
#include "rsx_vk_reset_image.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include "rsx_vk_engine_observer.h"
extern uint8_t* vm_base;
int cellGcmResolveLocatedChecked(int local, uint32_t offset, uint32_t* out);
#if defined(__linux__)
#include <dlfcn.h>
#include <signal.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>
#endif

/* ---- TJ_VKB_EXPERIMENT_WATCH=1: who reads rendered colour in guest memory?
 * Measurement only. Instead of writing each completed colour target back,
 * the bridge makes its guest pages inaccessible; the first host access to a
 * region (guest CPU, SPU DMA, or the engine itself) is recorded with the
 * faulting code address, the region is made accessible again and the access
 * retried. Stale pixels are what the reader then sees: never ship this. */
#if defined(__linux__)
enum { WATCH_MAX = 64, WATCH_KEYS = 64 };
static int s_watch = -1;
static struct { uintptr_t lo, hi; uint32_t loc, off, w, h; volatile int armed; } s_wr[WATCH_MAX];
static volatile uint32_t s_wn;
/* (region, faulting pc, caller) -> count; lock-free insert, never removed. */
static struct { volatile uintptr_t pc; uintptr_t ret; uint32_t region; long tid; volatile uint64_t n; uint64_t shown; } s_keys[WATCH_KEYS];
static volatile uint64_t s_watch_overflow;
static struct sigaction s_watch_prev;
static void watch_fault(int sig, siginfo_t* si, void* ctx)
{
    const uintptr_t a = (uintptr_t)si->si_addr;
    for (uint32_t i = 0; i < s_wn; i++) {
        if (a < s_wr[i].lo || a >= s_wr[i].hi) continue;
        const ucontext_t* uc = (const ucontext_t*)ctx;
        const uintptr_t pc = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
        const uintptr_t ret = *(const uintptr_t*)uc->uc_mcontext.gregs[REG_RSP];
        const uintptr_t key = pc ^ (ret * 31u) ^ i;
        uint32_t k = 0;
        for (; k < WATCH_KEYS; k++) {
            uintptr_t cur = s_keys[k].pc;
            if (!cur) {
                uintptr_t zero = 0;
                if (__atomic_compare_exchange_n(&s_keys[k].pc, &zero, key, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                    s_keys[k].ret = ret; s_keys[k].region = i; s_keys[k].tid = (long)gettid();
                    break;
                }
                cur = s_keys[k].pc;
            }
            if (cur == key) break;
        }
        if (k < WATCH_KEYS) __atomic_add_fetch(&s_keys[k].n, 1, __ATOMIC_RELAXED);
        else __atomic_add_fetch(&s_watch_overflow, 1, __ATOMIC_RELAXED);
        mprotect((void*)s_wr[i].lo, s_wr[i].hi - s_wr[i].lo, PROT_READ | PROT_WRITE);
        s_wr[i].armed = 0;
        return;
    }
    sigaction(sig, &s_watch_prev, NULL);   /* not ours: fault again, as before */
}
static void watch_arm(uint32_t loc, uint32_t off, uint32_t pitch, uint32_t w, uint32_t h)
{
    if (s_watch < 0) {
        s_watch = getenv("TJ_VKB_EXPERIMENT_WATCH") != NULL;
        if (s_watch) {
            struct sigaction sa = {0};
            sa.sa_sigaction = watch_fault; sa.sa_flags = SA_SIGINFO; sigemptyset(&sa.sa_mask);
            sigaction(SIGSEGV, &sa, &s_watch_prev);
            fprintf(stderr, "[vkb-watch] colour write-back replaced by page guards (experiment)\n");
        }
    }
    if (!s_watch || !vm_base) return;
    uint32_t ea;
    if (!cellGcmResolveLocatedChecked(loc == 0, off, &ea)) return;
    const uintptr_t pg = (uintptr_t)sysconf(_SC_PAGESIZE);
    uintptr_t lo = (uintptr_t)(vm_base + ea) & ~(pg - 1);
    uintptr_t hi = ((uintptr_t)(vm_base + ea) + (uintptr_t)pitch * h + pg - 1) & ~(pg - 1);
    uint32_t i = 0;
    for (; i < s_wn; i++) if (s_wr[i].lo == lo && s_wr[i].hi == hi) break;
    if (i == s_wn) { if (s_wn == WATCH_MAX) return; s_wr[i].lo = lo; s_wr[i].hi = hi; s_wn = i + 1; }
    s_wr[i].loc = loc; s_wr[i].off = off; s_wr[i].w = w; s_wr[i].h = h;
    if (!s_wr[i].armed && !mprotect((void*)lo, hi - lo, PROT_NONE)) s_wr[i].armed = 1;
}
static void watch_name(uintptr_t a, char* out, size_t cap)
{
    Dl_info d = {0};
    if (dladdr((void*)a, &d) && d.dli_sname) snprintf(out, cap, "%s+0x%lX", d.dli_sname, (unsigned long)(a - (uintptr_t)d.dli_saddr));
    else if (d.dli_fname) snprintf(out, cap, "%s+0x%lX", strrchr(d.dli_fname, '/') ? strrchr(d.dli_fname, '/') + 1 : d.dli_fname, (unsigned long)(a - (uintptr_t)d.dli_fbase));
    else snprintf(out, cap, "0x%lX", (unsigned long)a);
}
/* Every ~2 s with TJ_VKB_PERF: callers seen since the last report. */
static void watch_report(void)
{
    if (s_watch <= 0) return;
    for (uint32_t k = 0; k < WATCH_KEYS && s_keys[k].pc; k++) {
        const uint64_t n = s_keys[k].n;
        if (n == s_keys[k].shown) continue;
        char by[160], from[160], tname[32] = "?", path[64];
        uintptr_t pc = s_keys[k].pc ^ (s_keys[k].ret * 31u) ^ s_keys[k].region;
        watch_name(pc, by, sizeof by); watch_name(s_keys[k].ret, from, sizeof from);
        snprintf(path, sizeof path, "/proc/self/task/%ld/comm", s_keys[k].tid);
        FILE* f = fopen(path, "r");
        if (f) { if (fgets(tname, sizeof tname, f)) tname[strcspn(tname, "\n")] = 0; fclose(f); }
        const uint32_t r = s_keys[k].region;
        fprintf(stderr, "[vkb-watch] +%llu (total %llu) loc=%u off=0x%08X %ux%u by %s from %s thread %ld:%s\n",
                (unsigned long long)(n - s_keys[k].shown), (unsigned long long)n,
                s_wr[r].loc, s_wr[r].off, s_wr[r].w, s_wr[r].h, by, from, s_keys[k].tid, tname);
        s_keys[k].shown = n;
    }
    if (s_watch_overflow) fprintf(stderr, "[vkb-watch] %llu hits beyond the key table\n", (unsigned long long)s_watch_overflow);
}
#else
static const int s_watch = 0;
static void watch_arm(uint32_t loc, uint32_t off, uint32_t pitch, uint32_t w, uint32_t h)
{ (void)loc; (void)off; (void)pitch; (void)w; (void)h; }
static void watch_report(void) {}
#endif

/* ---- TJ_VKB_PERF=1: per-frame cost of the bridge's expensive paths ------
 * Opt-in, observation only. Every ~2 s prints, per presented frame: prefix
 * completions (engine flush + GPU wait + colour readbacks), CPU transfer
 * reads/writes, engine depth-to-guest requests, and present time, plus the
 * wall time between presents. No behaviour changes. */
static int s_perf = -1;
static uint64_t s_perf_total_frames;
static struct {
    uint64_t t0, last_print, frames;
    uint64_t prefix_n, prefix_ns, flush_ns, readback_n, readback_ns;
    uint64_t gread_n, gread_ns, gwrote_n, gwrote_ns, present_ns, depth_to_guest_n, depth_obs_n, readback_bytes, gcopy_n;
    uint64_t lazy_n;  /* texture-read releases published without a GPU wait */
    uint64_t kicks0;  /* backend kick count at the start of this window */
    uint64_t why[4]; /* prefix completions by reason: other(reference/interrupt), texture label, release, acquire */
} P;
static uint64_t perf_now(void)
{ struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec; }
static void perf_observer(uint32_t op, uint32_t loc, uint32_t off, uint64_t span)
{
    (void)loc; (void)off; (void)span;
    if (op == VKB_OBS_DEPTH_TO_GUEST) P.depth_to_guest_n++;
    else if (op == VKB_OBS_DEPTH_SNAPSHOT || op == VKB_OBS_DEPTH_AS_COLOUR) P.depth_obs_n++;
}
unsigned long long rsx_vulkan_backend_kick(void);   /* engine bundle; no-op unless PS3RECOMP_VK_KICK=1 */
unsigned long long rsx_vulkan_backend_kicks(void);
int rsx_vulkan_backend_submit(void);
static void perf_frame(void)
{
    uint64_t now = perf_now();
    if (!P.t0) { P.t0 = P.last_print = now; }
    P.frames++; s_perf_total_frames++;
    watch_report();
    if (now - P.last_print < 2000000000ull) return;
    double f = P.frames ? (double)P.frames : 1.0, ms = 1e-6;
    fprintf(stderr, "[vkb-perf] fps=%.1f per-frame: prefix=%.1f(%.2fms, flush %.2fms) readback=%.1f(%.2fms) "
            "readMB=%.1f gread=%.1f(%.2fms) gwrote=%.1f(%.2fms) gcopy=%.1f depth_to_guest=%.1f depth_gpu=%.1f present=%.2fms why=o%.1f/t%.1f/r%.1f/a%.1f lazy=%.1f kick=%.1f\n",
            P.frames / ((now - P.last_print) / 1e9),
            P.prefix_n / f, P.prefix_ns * ms / f, P.flush_ns * ms / f, P.readback_n / f, P.readback_ns * ms / f,
            P.readback_bytes / f / 1e6, P.gread_n / f, P.gread_ns * ms / f, P.gwrote_n / f, P.gwrote_ns * ms / f, P.gcopy_n / f,
            P.depth_to_guest_n / f, P.depth_obs_n / f, P.present_ns * ms / f,
            P.why[0] / f, P.why[1] / f, P.why[2] / f, P.why[3] / f, P.lazy_n / f,
            (double)(rsx_vulkan_backend_kicks() - P.kicks0) / f);
    uint64_t t0 = P.t0; memset(&P, 0, sizeof P); P.t0 = t0; P.last_print = now;
    P.kicks0 = rsx_vulkan_backend_kicks();
}

/* ---- patched runtime (libps3recomp_runtime.a / host) ------------------- */
extern uint8_t* vm_base;
extern uint32_t ppu_vm_size;
int cellGcmResolveLocatedChecked(int local, uint32_t offset, uint32_t* out);
typedef struct { uint32_t offset, pitch, width, height; } bridge_display_info; /* == CellGcmDisplayInfo */
bridge_display_info* cellGcmGetDisplayInfo(uint32_t index);

/* ---- upstream bundle exports (rsx_draw_engine.h / rsx_vulkan_backend.h) - */
typedef const uint8_t* (*eng_guest_ptr_fn)(void*, uint32_t, uint32_t, uint32_t);
int      rsx_vulkan_backend_init(uint32_t w, uint32_t h, const char* title);
int      rsx_vulkan_backend_pump_messages(void);
void     rsx_vulkan_backend_shutdown(void);
void     rsx_vulkan_backend_present(void);
uint32_t rsx_vulkan_backend_readback_center(void);
uint32_t rsx_vulkan_backend_guest_draws(void);
int      rsx_vulkan_backend_guest_programs(void);
int      rsx_draw_engine_enabled(void);
void     rsx_draw_engine_set_guest_memory(eng_guest_ptr_fn reader, void* user);
void     rsx_draw_engine_method(uint32_t method, uint32_t arg);
void     rsx_draw_engine_set_display_buffer(uint32_t id, uint32_t location, uint32_t offset,
                                            uint32_t pitch, uint32_t w, uint32_t h);
void     rsx_draw_engine_flush(void);
unsigned long long rsx_draw_engine_bridge_guest_draws(void);
int rsx_draw_engine_bridge_readback(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
int rsx_draw_engine_bridge_presentable(uint32_t);
int rsx_draw_engine_bridge_depth_clear_writeback(void);
int rsx_draw_engine_bridge_dump_clear(uint32_t, const char*);
void     rsx_draw_engine_note_flip(uint32_t id);
void     rsx_draw_engine_guest_read(uint32_t loc, uint32_t off, uint32_t pitch, uint32_t w, uint32_t h);
void     rsx_draw_engine_guest_wrote(uint32_t loc, uint32_t off, uint32_t pitch, uint32_t w, uint32_t h);
int      rsx_draw_engine_gpu_copy(uint32_t sl, uint32_t so, uint32_t sp, uint32_t dl, uint32_t dof,
                                  uint32_t dp, uint32_t w, uint32_t h);

#define LOC_LOCAL 0u
#define LOC_MAIN  1u
#define DMA_MAIN  0xFEED0001u

/* ---- state -------------------------------------------------------------- */
typedef struct { uint32_t loc, offset, pitch, w, h, bpp, fmt; } dirty_rect;
#define MAX_DIRTY 32

static struct {
    int active, strict, legacy_requested;
    rsx_vkb_policy policy;
    int trace;
    const void* legacy_backend;
    rsx_vkb_guest_ptr_fn reader; void* reader_user;
    /* NV4097 surface shadow: only what the coherence edge needs */
    uint32_t fmt, target, clip_w, clip_h;
    uint32_t off[4], pitch[4], dma[4];
    /* draw-group accounting */
    int in_group, group_has_work;
    uint64_t issued_this_frame;
    uint64_t issued_total, executed_base, reported_dropped;
    uint32_t depth_test, depth_mask, stencil_test;
    uint32_t colour_mask;
    int depth_dirty, depth_general, fault, draw_fault, diagnostic_dumped;
    dirty_rect dirty[MAX_DIRTY]; uint32_t n_dirty; int dirty_overflow;
    rsx_vkb_stats st;
} B = { .strict = 1 };

/* ---- the four symbols the bundle's upstream code expects from its host --
 * (renamed in the bundle by objcopy --redefine-syms; see bundle/redefine.txt) */

/* Upstream would register its rsx_state vtable here when the engine is not
 * selected. That vtable is upstream's SHORTER rsx_backend; never let it near
 * the patched runtime. Record and refuse. */
void rsx_vkb_host_set_legacy_backend(const void* backend)
{
    if (backend) {
        B.legacy_requested = 1;
        fprintf(stderr, "[vk-bridge] upstream requested its legacy rsx_state vtable path: "
                        "unsupported against the patched rsx_backend ABI, refusing\n");
    }
    B.legacy_backend = NULL;
}
const void* rsx_vkb_host_get_legacy_backend(void) { return B.legacy_backend; }

/* Upstream cellGcmResolveIO: MAIN io offset -> EA, 0 if unmapped. The patched
 * checked resolver is stricter (no table-first guess). EA 0 is ambiguous in
 * this legacy value-only contract exactly as upstream's is. */
uint32_t rsx_vkb_host_resolve_io(uint32_t offset)
{
    uint32_t ea = 0;
    return cellGcmResolveLocatedChecked(0, offset, &ea) ? ea : 0u;
}

/* Upstream calls this from rsx_draw_engine_init to learn buffers registered
 * before it existed. Display buffers live in LOCAL memory. */
void rsx_vkb_host_replay_display_buffers(void)
{
    for (uint32_t i = 0; i < 8; i++) {
        bridge_display_info* d = cellGcmGetDisplayInfo(i);
        if (d && d->width && d->height)
            rsx_draw_engine_set_display_buffer(i, LOC_LOCAL, d->offset, d->pitch, d->width, d->height);
    }
}

/* ---- guest memory ------------------------------------------------------- */
static const uint8_t* default_reader(void* user, uint32_t loc, uint32_t off, uint32_t min_bytes)
{
    (void)user;
    uint32_t ea = 0;
    /* cellGcmInit's LOCAL aperture is 256 MiB. Its legacy checked resolver
     * performs unchecked base+offset arithmetic even for out-of-range LOCAL. */
    if (loc > LOC_MAIN || (loc == LOC_LOCAL &&
        (off >= (256u << 20) || (uint64_t)off + min_bytes > (256u << 20)))) return NULL;
    if (!vm_base || !cellGcmResolveLocatedChecked(loc == LOC_LOCAL, off, &ea)) return NULL;
    if ((uint64_t)off + min_bytes > (1ull << 32) ||
        (uint64_t)ea + min_bytes > (ppu_vm_size ? ppu_vm_size : (1ull << 32))) return NULL;
    /* The patched resolver only validates a starting address. Verify every
     * crossed IO page and the last byte; discontiguous MAIN mappings and
     * LOCAL arithmetic wrap must never appear contiguous to shader fetches. */
    if (min_bytes) {
        uint64_t end = (uint64_t)off + min_bytes - 1;
        for (uint64_t p = ((uint64_t)off | 0xFFFFFu) + 1; p <= end; p += 0x100000u) {
            uint32_t at;
            if (!cellGcmResolveLocatedChecked(loc == LOC_LOCAL, (uint32_t)p, &at) ||
                (uint64_t)at != (uint64_t)ea + p - off) return NULL;
        }
        uint32_t last;
        if (!cellGcmResolveLocatedChecked(loc == LOC_LOCAL, (uint32_t)end, &last) ||
            (uint64_t)last != (uint64_t)ea + min_bytes - 1) return NULL;
    }
    return vm_base + ea;
}
static const uint8_t* reader_tramp(void* user, uint32_t loc, uint32_t off, uint32_t min_bytes)
{ (void)user; return B.reader(B.reader_user, loc, off, min_bytes); }

void rsx_vkb_set_guest_reader(rsx_vkb_guest_ptr_fn fn, void* user)
{
    B.reader = fn ? fn : default_reader;
    B.reader_user = fn ? user : NULL;
}

/* ---- lifecycle ---------------------------------------------------------- */
int rsx_vkb_init(uint32_t width, uint32_t height, const char* title)
{
    if (B.active) return 0;
    const char* policy_env = getenv("PS3RECOMP_VKB_POLICY");
    if (policy_env && *policy_env) {
        rsx_vkb_policy selected;
        if (!strcmp(policy_env, "strict")) selected = RSX_VKB_POLICY_STRICT;
        else if (!strcmp(policy_env, "development-gpu-depth")) selected = RSX_VKB_POLICY_DEVELOPMENT_GPU_DEPTH;
        else { fprintf(stderr, "[vk-bridge] unknown PS3RECOMP_VKB_POLICY=%s\n", policy_env); return -1; }
        if (rsx_vkb_set_policy(selected)) return -1;
    }
    int strict = B.strict;
    rsx_vkb_policy policy = B.policy;
    rsx_vkb_guest_ptr_fn reader = B.reader; void* ru = B.reader_user;
    memset(&B, 0, sizeof B);
    B.strict = strict;
    B.policy = policy;
    B.trace = getenv("PS3RECOMP_VKB_TRACE") != NULL;
    B.reader = reader ? reader : default_reader; B.reader_user = ru;
    for (int i = 0; i < 4; i++) B.pitch[i] = 0x40;
    B.fmt = 0x121; B.target = 1;

    /* The engine is the only supported path: it needs guest programs. */
    setenv("PS3RECOMP_RSX_ENGINE", "dispatch", 1);
    if (!getenv("PS3RECOMP_VK_GUEST_PROGRAMS")) setenv("PS3RECOMP_VK_GUEST_PROGRAMS", "1", 0);
    if (rsx_vulkan_backend_init(width, height, title) != 0) {
        fprintf(stderr, "[vk-bridge] rsx_vulkan_backend_init failed\n");
        return -1;
    }
    if (B.legacy_requested || !rsx_draw_engine_enabled()) {
        fprintf(stderr, "[vk-bridge] draw engine not active (legacy=%d): refusing to run\n",
                B.legacy_requested);
        rsx_vulkan_backend_shutdown();
        return -1;
    }
    if (!rsx_vulkan_backend_guest_programs())
        fprintf(stderr, "[vk-bridge] WARNING: no HLSL->SPIR-V translation; every guest draw will "
                        "be counted as not executed (fixed-function fallback cannot render the game)\n");
    rsx_draw_engine_set_guest_memory(reader_tramp, NULL);
    if (s_perf < 0) s_perf = getenv("TJ_VKB_PERF") != NULL;
    if (s_perf) { rsx_draw_engine_bridge_set_access_observer(perf_observer);
                  fprintf(stderr, "[vkb-perf] TJ_VKB_PERF=1: per-frame bridge timing every 2 s\n"); }
    B.active = 1;
    rsx_vkb_context_reset();
    B.executed_base = rsx_draw_engine_bridge_guest_draws();
    fprintf(stderr, "[vk-bridge] policy=%s strict_diagnostics=%d; unsupported transfers remain counted; dropped/substituted draws never complete\n",
            B.policy == RSX_VKB_POLICY_DEVELOPMENT_GPU_DEPTH ? "DEVELOPMENT_GPU_DEPTH" : "STRICT", B.strict);
    return 0;
}

int rsx_vkb_set_policy(rsx_vkb_policy policy)
{
    if (B.active || (policy != RSX_VKB_POLICY_STRICT && policy != RSX_VKB_POLICY_DEVELOPMENT_GPU_DEPTH)) return -1;
    B.policy = policy;
    B.strict = policy == RSX_VKB_POLICY_STRICT;
    return 0;
}

void rsx_vkb_shutdown(void)
{
    if (!B.active) return;
    rsx_vulkan_backend_shutdown();
    B.active = 0;
}
int  rsx_vkb_active(void) { return B.active; }
/* cellPad's SDL lock (ps3recomp runtime); weak so the graphics tests, which
 * have no cellPad, still link. SDL's joystick state must not be pumped while
 * a guest thread polls the pads. */
#ifndef _WIN32
int  ps3recomp_sdl_trylock(void) __attribute__((weak));
void ps3recomp_sdl_unlock(void) __attribute__((weak));
#endif
int rsx_vkb_pump_messages(void)
{
    if (!B.active) return -1;
#ifndef _WIN32
    /* Held for up to ~8 ms while SDL looks for controllers: pump next frame. */
    if (ps3recomp_sdl_trylock && !ps3recomp_sdl_trylock()) return 0;
#endif
    const int rc = rsx_vulkan_backend_pump_messages();
#ifndef _WIN32
    if (ps3recomp_sdl_unlock) ps3recomp_sdl_unlock();
#endif
    return rc;
}
void rsx_vkb_set_strict(int strict) { B.strict = strict; }

/* ---- feed --------------------------------------------------------------- */
static uint32_t fmt_bpp(uint32_t fmt)
{
    switch (fmt & 0x1Fu) {
    case 0x3: case 0x4: return 2;          /* R5G6B5 family */
    case 0x9: return 1;                    /* B8 */
    case 0xA: return 2;                    /* G8B8 */
    case 0xB: return 8;                    /* F_W16Z16Y16X16 */
    case 0xC: return 16;                   /* F_W32Z32Y32X32 */
    default:  return 4;                    /* X8R8G8B8 / A8R8G8B8 / F_X32 ... */
    }
}

static void mark_dirty(uint32_t mask_targets)
{
    static const uint32_t order[4] = {0, 1, 2, 3};
    uint32_t t = B.target & 0x1Fu, n;
    switch (t) { case 0: n = 0; break; case 1: n = 1; break; case 2: n = 1; break;
                 case 0x13: n = 2; break; case 0x17: n = 3; break; case 0x1F: n = 4; break;
                 default: n = 1; }
    for (uint32_t k = 0; k < n && (mask_targets >> k & 1); k++) {
        uint32_t i = (t == 2) ? 1 : order[k];
        dirty_rect r = { B.dma[i] == DMA_MAIN ? LOC_MAIN : LOC_LOCAL, B.off[i], B.pitch[i],
                         B.clip_w, B.clip_h, fmt_bpp(B.fmt), B.fmt };
        if (!r.w || !r.h) continue;
        int dup = 0;
        for (uint32_t j = 0; j < B.n_dirty; j++)
            if (!memcmp(&B.dirty[j], &r, sizeof r)) { dup = 1; break; }
        if (dup) continue;
        if (B.n_dirty < MAX_DIRTY) B.dirty[B.n_dirty++] = r;
        else B.dirty_overflow = 1;
    }
}

static void engine_emit(void* user, uint32_t m, uint32_t v)
{ (void)user; rsx_draw_engine_method(m, v); }

void rsx_vkb_method(uint32_t subch, uint32_t m, uint32_t arg)
{
    if (!B.active) return;
    B.st.nv4097_methods++;
    if (B.trace && B.st.nv4097_methods <= 512)
        fprintf(stderr, "[vk-bridge method] #%llu subch=%u method=0x%04X arg=0x%08X\n",
                (unsigned long long)B.st.nv4097_methods, subch, m, arg);
    switch (m) {
    case 0x0208: B.fmt = arg; break;
    case 0x0220: B.target = arg; break;
    case 0x0200: B.clip_w = arg >> 16; break;
    case 0x0204: B.clip_h = arg >> 16; break;
    case 0x0210: B.off[0] = arg; break;   case 0x020C: B.pitch[0] = arg; break;
    case 0x0218: B.off[1] = arg; break;   case 0x021C: B.pitch[1] = arg; break;
    case 0x0288: B.off[2] = arg; break;   case 0x0280: B.pitch[2] = arg; break;
    case 0x028C: B.off[3] = arg; break;   case 0x0284: B.pitch[3] = arg; break;
    case 0x0194: B.dma[0] = arg; break;   case 0x018C: B.dma[1] = arg; break;
    case 0x01B4: B.dma[2] = arg; break;   case 0x01B8: B.dma[3] = arg; break;
    case 0x0A74: B.depth_test = arg; break;
    case 0x0A70: B.depth_mask = arg; break;
    case 0x0328: B.stencil_test = arg; break;
    case 0x0324: B.colour_mask = arg; break;
    case 0x1808:                                         /* SET_BEGIN_END */
        if (arg) { B.in_group = 1; B.group_has_work = 0; }
        else {
            if (B.in_group && B.group_has_work) {
                B.st.draws_issued++; B.issued_this_frame++; B.issued_total++;
                if (B.colour_mask) mark_dirty(0xF);
                if ((B.depth_test && B.depth_mask) || B.stencil_test) {
                    B.depth_dirty = 1; B.depth_general = 1;
                }
            }
            B.in_group = 0;
        }
        break;
    case 0x1814: case 0x1818: case 0x1824: B.group_has_work = 1; break;
    case 0x1D94:
        if (arg & 0xF0u) mark_dirty(0xF);
        if (arg & 3u) B.depth_dirty = 1;
        break;
    default:
        if (B.in_group && m >= 0x1880 && m < 0x1D00) B.group_has_work = 1; /* immediate vertex data */
        break;
    }
    rsx_draw_engine_method((subch << 13) | m, arg);
}

void rsx_draw_engine_constants(uint32_t word, const void* be, uint32_t n);
void rsx_vkb_constants(uint32_t word, const void* be, uint32_t n)
{
    if (!B.active) return;
    B.st.nv4097_methods += n;
    rsx_draw_engine_constants(word, be, n);
}

void rsx_vkb_display_buffer(uint32_t id, uint32_t offset, uint32_t pitch, uint32_t w, uint32_t h)
{
    if (B.active) rsx_draw_engine_set_display_buffer(id, LOC_LOCAL, offset, pitch, w, h);
}

/* Patched 0xFEAD: gcm_fifo_context_reset -> rsx_state_reset. Mirror it into
 * the engine's own register file at the same stream position. */
void rsx_vkb_context_reset(void)
{
    if (!B.active) return;
    rsx_vkb_emit_reset_image(engine_emit, NULL);
    B.fmt = 0x121; B.target = 1; B.clip_w = B.clip_h = 0;
    B.depth_test = 0; B.depth_mask = 1; B.stencil_test = 0;
    B.colour_mask = 0x01010101u;
    for (int i = 0; i < 4; i++) { B.off[i] = 0; B.pitch[i] = 0x40; B.dma[i] = 0xFEED0000u; }
}

/* bytes -> the engine's 32-bit-word rectangle (rsx_draw_engine_guest_read/
 * wrote count 32-bit pixels: w * 4 bytes per row). */
static void word_span(uint32_t off, uint32_t row_bytes, uint32_t* aligned, uint32_t* words)
{
    *aligned = off & ~3u;
    *words = (uint32_t)(((uint64_t)off - *aligned + row_bytes + 3u) / 4u);
}
/* Permanent until shutdown: retrying the same blocked FIFO edge must never
 * clear an unsupported operation and accidentally publish completion. */
void rsx_vkb_unsupported_transfer(uint32_t reason)
{
    (void)reason;
    if (B.active) {
        if (B.st.unsupported_transfer < 8)
            fprintf(stderr, "[vk-bridge] unsupported operation=%u (1=NV0039 2=NV3089 3=tile 4=unknown-object 0=span) methods=%llu draws=%llu fmt=0x%X target=0x%X clip=%ux%u colorA=%u:0x%X pitch=%u\n",
                    reason, (unsigned long long)B.st.nv4097_methods,
                    (unsigned long long)B.st.draws_issued, B.fmt, B.target, B.clip_w, B.clip_h,
                    B.dma[0] == DMA_MAIN ? LOC_MAIN : LOC_LOCAL, B.off[0], B.pitch[0]);
        B.st.unsupported_transfer++; B.fault = 1;
    }
}
void rsx_vkb_tile(uint32_t index, uint32_t loc, uint32_t off, uint32_t size,
                 uint32_t pitch, uint32_t compression, uint32_t bank, uint32_t bound)
{
    (void)bank;
    if (!B.active || !bound) return;
    /* The pinned rsx_tiling.h explicitly defines LOCAL tile layout as
     * transparent to RSX clients. This does not enable MAIN address tiling
     * or compressed storage, which require a separate coherence proof. */
    if (index < 15 && loc == LOC_LOCAL && compression == 0 && pitch && size &&
        (uint64_t)off + size <= (256u << 20)) {
        B.st.local_tile_configs++;
        return;
    }
    fprintf(stderr, "[vk-bridge] unsupported tile index=%u loc=%u off=0x%X size=0x%X pitch=%u compression=%u bank=%u\n",
            index, loc, off, size, pitch, compression, bank);
    rsx_vkb_unsupported_transfer(3);
}
void rsx_vkb_guest_read(uint32_t loc, uint32_t off, uint32_t pitch, uint32_t row_bytes, uint32_t rows)
{
    if (!B.active || !row_bytes || !rows) return;
    uint32_t a, words; word_span(off, row_bytes, &a, &words);
    B.st.blit_reads++;
    /* The PR's exact-blit snapshot/ownership protocol is not implemented by
     * this observer. Keep the edge blocked even if the upstream copy works. */
    rsx_vkb_unsupported_transfer(0);
    if (B.strict) return;
    uint64_t t = s_perf > 0 ? perf_now() : 0;
    rsx_draw_engine_guest_read(loc, a, pitch, words, rows);
    if (t) { P.gread_n++; P.gread_ns += perf_now() - t; }
}
void rsx_vkb_guest_wrote(uint32_t loc, uint32_t off, uint32_t pitch, uint32_t row_bytes, uint32_t rows)
{
    if (!B.active || !row_bytes || !rows) return;
    if ((off & 3u) || (row_bytes & 3u) || (pitch & 3u)) {
        B.st.unsupported_unaligned_wrote++; B.fault = 1; return;
    }
    B.st.blit_writes++;
    rsx_vkb_unsupported_transfer(0);
    if (B.strict) return;
    uint64_t t = s_perf > 0 ? perf_now() : 0;
    rsx_draw_engine_guest_wrote(loc, off, pitch, row_bytes / 4u, rows);
    if (t) { P.gwrote_n++; P.gwrote_ns += perf_now() - t; }
}

int rsx_vkb_gpu_copy(uint32_t sl, uint32_t so, uint32_t sp, uint32_t dl, uint32_t dof, uint32_t dp,
                     uint32_t w, uint32_t h)
{
    /* Guest memory at the destination is left unwritten: development policy
     * only, like the lazy colour write-back. */
    if (!B.active || B.strict || B.policy != RSX_VKB_POLICY_DEVELOPMENT_GPU_DEPTH || !w || !h) return 0;
    if (!rsx_draw_engine_gpu_copy(sl, so, sp, dl, dof, dp, w, h)) return 0;
    B.st.blit_reads++; B.st.blit_writes++;
    rsx_vkb_unsupported_transfer(0);
    if (s_perf > 0) P.gcopy_n++;
    return 1;
}

static uint64_t check_draws(void)
{
    uint64_t ran = rsx_draw_engine_bridge_guest_draws() - B.executed_base;
    uint64_t dropped = B.issued_total > ran ? B.issued_total - ran : 0;
    if (dropped > B.reported_dropped) {
        B.st.dropped_draws_total += dropped - B.reported_dropped;
        B.reported_dropped = dropped;
        B.fault = 1;
        B.draw_fault = 1;
    }
    return dropped;
}

int rsx_vkb_complete_prefix(uint32_t reason)
{
    if (!B.active) return -1;
    /* PS3RECOMP_VKB_LAZY_TEXTURE_RELEASE=1 (development policy): publish an
     * NV4097 texture-read semaphore release (0x1D74, reason 1) without the
     * GPU wait. The label tells the guest that earlier draws are done READING
     * guest memory. The engine reads every texture, vertex, index and
     * constant from guest memory on the CPU when it records a draw (batched
     * draws copy into the backend's staging rings; unbatched ones submit at
     * once), and rsx_flush_pending_draws ran before this call, so those reads
     * already happened. Colour and depth stay on the GPU in this policy, so
     * there is nothing to write back either. Tokyo Jungle releases ~40 of
     * these a Survival frame; each was a full submit-and-wait. */
    static int lazy_tex = -1;
    if (lazy_tex < 0) {
        const char* e = getenv("PS3RECOMP_VKB_LAZY_TEXTURE_RELEASE");
        const char* w = getenv("PS3RECOMP_VKB_EAGER_WRITEBACK");
        lazy_tex = e && !strcmp(e, "1") && !(w && !strcmp(w, "1"));
    }
    /* Pending dirty colour and depth are left for the next full completion,
     * which handles them the same way (development policy keeps both on the
     * GPU). */
    if (reason == 1u && lazy_tex && !B.strict && B.policy == RSX_VKB_POLICY_DEVELOPMENT_GPU_DEPTH &&
        !B.draw_fault) {
        B.st.prefix_completions++;
        if (s_perf > 0) P.lazy_n++;
        /* Without the wait the GPU would only see this work at the next
         * full completion; with PS3RECOMP_VK_KICK=1 it gets it now. */
        rsx_vulkan_backend_kick();
        return 0;
    }
    B.st.prefix_completions++;
    const uint64_t perf_t0 = s_perf > 0 ? perf_now() : 0;
    /* In the development policy nothing drawn is written back here (below), so
     * the guest sees the same whether the GPU has finished or not: submit
     * without a wait. PS3RECOMP_VKB_EAGER_WRITEBACK=1 still waits. */
    static int may_submit = -1;
    if (may_submit < 0) {
        const char* w = getenv("PS3RECOMP_VKB_EAGER_WRITEBACK");
        may_submit = !(w && !strcmp(w, "1"));
    }
    if (!(may_submit && !B.strict && B.policy == RSX_VKB_POLICY_DEVELOPMENT_GPU_DEPTH && rsx_vulkan_backend_submit()))
        rsx_draw_engine_flush();
    if (perf_t0) { P.prefix_n++; P.flush_ns += perf_now() - perf_t0; if (reason < 4) P.why[reason]++; }
    int bad = 0;
    check_draws();
    /* A known unsupported representation must never receive speculative
     * canonical guest writes, even while its completion remains blocked. */
    int skip_coherence = B.strict && B.fault;
    /* Development policy: colour stays on the GPU at a completion. The RSX
     * transfer path asks for exactly the rows it reads (rsx_vkb_guest_read ->
     * engine readback), which in Tokyo Jungle is the only reader of rendered
     * colour in guest memory: with every completed target page-guarded
     * (TJ_VKB_EXPERIMENT_WATCH=1) through Survival play, menus and pause, all
     * accesses came from that path, none from PPU code or SPU DMA. The eager
     * copy of every target (12 a frame, 26 MB) halved the Steam Deck's frame
     * rate. PS3RECOMP_VKB_EAGER_WRITEBACK=1 restores it for a title whose
     * CPU or SPUs read rendered pixels directly. Strict keeps it always. */
    static int eager = -1;
    if (eager < 0) {
        const char* e = getenv("PS3RECOMP_VKB_EAGER_WRITEBACK");
        eager = e && !strcmp(e, "1");
    }
    if (!B.strict && B.policy == RSX_VKB_POLICY_DEVELOPMENT_GPU_DEPTH) {
        if (s_watch != 0)
            for (uint32_t i = 0; i < B.n_dirty; i++)
                watch_arm(B.dirty[i].loc, B.dirty[i].offset, B.dirty[i].pitch, B.dirty[i].w, B.dirty[i].h);
        if (!eager || s_watch > 0) B.n_dirty = 0;
    }
    for (uint32_t i = 0; !skip_coherence && i < B.n_dirty; i++) {
        const dirty_rect* r = &B.dirty[i];
        const uint32_t row_bytes = r->w * r->bpp;
        /* Only proven linear A8R8G8B8, single-sample surfaces. No tile state
         * is forwarded yet. The engine helper checks exact extent, mapped
         * guest rows and successful copy rather than treating void as success. */
        const uint64_t rb_t = s_perf > 0 ? perf_now() : 0;
        const int rb_bad = r->bpp != 4 || (r->fmt & 0xFFFFu) != 0x148u ||
            r->w > UINT32_MAX / 4u || r->pitch < row_bytes ||
            (r->offset & 3u) || (r->pitch & 3u) ||
            rsx_draw_engine_bridge_readback(r->loc, r->offset, r->pitch, r->w, r->h) != 0;
        if (rb_t) {
            P.readback_n++; P.readback_ns += perf_now() - rb_t;
            P.readback_bytes += (uint64_t)r->pitch * r->h;
            if (s_perf_total_frames == 1500)
                fprintf(stderr, "[vkb-perf] frame1500 readback loc=%u off=0x%08X %ux%u pitch=%u fmt=0x%X\n",
                        r->loc, r->offset, r->w, r->h, r->pitch, r->fmt);
        }
        if (rb_bad) {
            if (r->loc == LOC_LOCAL) B.st.unsupported_local_writeback++;
            else B.st.unsupported_subword_target++;
            bad = 1; continue;
        }
        if (r->loc == LOC_MAIN) B.st.main_writebacks++;
        else B.st.local_writebacks++;
    }
    if (B.depth_dirty && B.policy == RSX_VKB_POLICY_DEVELOPMENT_GPU_DEPTH) {
        /* The engine has submitted/waited the real attachment above. Keep
         * its contents resident; no guessed compressed guest bytes are made. */
        B.st.gpu_owned_depth_completions++;
        B.depth_dirty = 0;
    }
    if (B.depth_dirty && !skip_coherence) {
        int wrote = B.depth_general ? -1 : rsx_draw_engine_bridge_depth_clear_writeback();
        if (wrote <= 0) { B.st.unsupported_zeta_writeback++; bad = 1; }
        else B.st.depth_clear_writebacks += (uint64_t)wrote;
        B.depth_dirty = 0;
    }
    if (perf_t0) P.prefix_ns += perf_now() - perf_t0;
    if (B.dirty_overflow) bad = 1;
    if (bad) B.fault = 1;
    B.n_dirty = 0; B.dirty_overflow = 0;
    if ((B.fault && B.strict) || B.draw_fault) {
        B.st.strict_failures++;
        if (B.st.strict_failures <= 8 || !(B.st.strict_failures & (B.st.strict_failures - 1)))
          fprintf(stderr, "[vk-bridge] completion blocked reason=%u: dropped=%llu local=%llu depth=%llu transfer=%llu format_or_mapping=%llu\n",
                reason, (unsigned long long)B.st.dropped_draws_total,
                (unsigned long long)B.st.unsupported_local_writeback,
                (unsigned long long)B.st.unsupported_zeta_writeback,
                (unsigned long long)B.st.unsupported_transfer,
                (unsigned long long)B.st.unsupported_subword_target);
        return -1;
    }
    return 0;
}

/* ---- host settings ------------------------------------------------------ */
int      rsx_vulkan_backend_overlay(const void* rgba, uint32_t w, uint32_t h, uint32_t x, uint32_t y);
uint32_t rsx_vulkan_backend_set_quality(uint32_t scale, int fxaa);
void     rsx_vulkan_backend_set_fsr(int on);
void     rsx_vulkan_backend_set_wide(int on);
void     rsx_vulkan_backend_set_hud(int edges, int percent);
void     rsx_vulkan_backend_set_hud_away(int permille);
void     rsx_vulkan_backend_set_ui_hidden(int on);
float    rsx_vulkan_backend_shape(void);
void     rsx_vulkan_backend_hold_shape(int on);
static struct {
    pthread_mutex_t mu;
    void* rgba; uint32_t w, h, x, y;
    int overlay_changed, quality_changed, fxaa;
    uint32_t scale;
    float fps;
} H = { .mu = PTHREAD_MUTEX_INITIALIZER };

void rsx_vkb_overlay(const void* rgba, uint32_t w, uint32_t h, uint32_t x, uint32_t y)
{
    void* copy = NULL;
    if (rgba && w && h) {
        copy = malloc((size_t)w * h * 4u);
        if (!copy) return;
        memcpy(copy, rgba, (size_t)w * h * 4u);
    }
    pthread_mutex_lock(&H.mu);
    free(H.rgba);
    H.rgba = copy; H.w = w; H.h = h; H.x = x; H.y = y;
    __atomic_store_n(&H.overlay_changed, 1, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&H.mu);
}

void rsx_vkb_request_quality(uint32_t scale, int fxaa)
{
    pthread_mutex_lock(&H.mu);
    H.scale = scale; H.fxaa = fxaa;
    __atomic_store_n(&H.quality_changed, 1, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&H.mu);
}

void rsx_vkb_request_fsr(int on) { rsx_vulkan_backend_set_fsr(on); }
void rsx_vkb_request_hud(int edges, int percent) { rsx_vulkan_backend_set_hud(edges, percent); }
void rsx_vkb_request_hud_away(int permille) { rsx_vulkan_backend_set_hud_away(permille); }
void rsx_vkb_request_ui_hidden(int on) { rsx_vulkan_backend_set_ui_hidden(on); }
void rsx_vkb_request_wide(int on) { rsx_vulkan_backend_set_wide(on); }
float rsx_vkb_shape(void) { return rsx_vulkan_backend_shape(); }
void rsx_vkb_hold_shape(int on) { rsx_vulkan_backend_hold_shape(on); }

float rsx_vkb_fps(void)
{
    float f; __atomic_load(&H.fps, &f, __ATOMIC_RELAXED); return f;
}

static void host_overlay_apply(void)
{
    if (!__atomic_load_n(&H.overlay_changed, __ATOMIC_ACQUIRE)) return;
    pthread_mutex_lock(&H.mu);
    H.overlay_changed = 0;
    rsx_vulkan_backend_overlay(H.rgba, H.w, H.h, H.x, H.y);
    free(H.rgba); H.rgba = NULL;
    pthread_mutex_unlock(&H.mu);
}

static void host_quality_apply(void)
{
    if (!__atomic_load_n(&H.quality_changed, __ATOMIC_ACQUIRE)) return;
    pthread_mutex_lock(&H.mu);
    H.quality_changed = 0;
    const uint32_t scale = H.scale; const int fxaa = H.fxaa;
    pthread_mutex_unlock(&H.mu);
    rsx_vulkan_backend_set_quality(scale, fxaa);
}

static void host_count_flip(void)
{
    static uint64_t t0; static uint32_t n;
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    const uint64_t t = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
    if (!t0) { t0 = t; return; }
    n++;
    if (t - t0 < 500000000ull) return;
    float f = (float)((double)n * 1e9 / (double)(t - t0));
    __atomic_store(&H.fps, &f, __ATOMIC_RELAXED);
    t0 = t; n = 0;
}

int rsx_vkb_present_buffer(uint32_t buffer_id)
{
    if (!B.active) return -1;
    check_draws();
    /* Completing a flip ticket is also a GPU completion publication. */
    rsx_vkb_complete_prefix(0);
    if (!rsx_draw_engine_bridge_presentable(buffer_id)) {
        fprintf(stderr, "[vk-bridge] no exact registered scanout for buffer %u\n", buffer_id);
        B.fault = 1;
        return -1;
    }
    if ((B.strict && B.fault) || B.draw_fault) {
        B.st.dropped_draws_last_frame = B.st.dropped_draws_total;
        B.st.strict_failures++;
        const char* path = getenv("PS3RECOMP_VKB_DIAGNOSTIC_DUMP");
        if (path && *path && !B.diagnostic_dumped && !B.st.draws_issued) {
            B.diagnostic_dumped = 1;
            int rc = rsx_draw_engine_bridge_dump_clear(buffer_id, path);
            fprintf(stderr, "[vk-bridge] diagnostic clear-only GPU colour dump rc=%d path=%s; no presentation or ticket completion\n", rc, path);
        }
        return -1;
    }
    rsx_draw_engine_note_flip(buffer_id);
    const uint64_t pr_t = s_perf > 0 ? perf_now() : 0;
    host_overlay_apply();
    rsx_vulkan_backend_present();
    host_quality_apply();
    host_count_flip();
    if (pr_t) { P.present_ns += perf_now() - pr_t; perf_frame(); }
    uint64_t executed = rsx_vulkan_backend_guest_draws();
    uint64_t dropped = B.issued_this_frame > executed ? B.issued_this_frame - executed : 0;
    B.st.dropped_draws_last_frame = dropped;
    /* check_draws accounts drops before either publication or presentation. */
    B.issued_this_frame = 0;
    B.st.flips++;
    if (dropped && B.strict) { B.st.strict_failures++; return -1; }
    return 0;
}

/* ---- observation -------------------------------------------------------- */
void     rsx_vkb_get_stats(rsx_vkb_stats* out) { if (out) *out = B.st; }
uint32_t rsx_vkb_readback_center(void) { return B.active ? rsx_vulkan_backend_readback_center() : 0; }
uint32_t rsx_vkb_guest_draws(void) { return B.active ? rsx_vulkan_backend_guest_draws() : 0; }
int      rsx_vkb_guest_programs(void) { return rsx_vulkan_backend_guest_programs(); }
