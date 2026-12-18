/*
 * Minimal host for linking the PATCHED runtime archive into a graphics test
 * without the PPU runtime (runtime/ppu is excluded from the library and is
 * provided by the title host). Memory accessors are real (big-endian over
 * vm_base). The reservation hooks are the real "no reservation active" state.
 * Everything else must not be reached by these tests and aborts loudly.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
extern uint8_t* vm_base;

uint32_t vm_read32(uint32_t a)
{ const uint8_t* p = vm_base + a; return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
uint64_t vm_read64(uint32_t a) { return (uint64_t)vm_read32(a) << 32 | vm_read32(a + 4); }
void vm_write8(uint32_t a, uint8_t v) { vm_base[a] = v; }
void vm_write32(uint32_t a, uint32_t v)
{ uint8_t* p = vm_base + a; p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = (uint8_t)v; }
void vm_write64(uint32_t a, uint64_t v) { vm_write32(a, (uint32_t)(v >> 32)); vm_write32(a + 4, (uint32_t)v); }

int g_resv_store_active = 0;                 /* no PPU reservation exists in these tests */
void ppu_resv_break_store(uint64_t ea, uint32_t width) { (void)ea; (void)width; }
__thread void* g_active_ctx;
uint32_t g_barrier_sync_watch;
volatile long g_rsx_survival_trace_armed;

#define UNREACHABLE(name, ...) void name(__VA_ARGS__) { fprintf(stderr, "host_stubs: %s reached\n", #name); abort(); }
UNREACHABLE(ppu_dump_guest_stack, void* c, const char* s)
UNREACHABLE(ppu_log_host_chain, const char* s)
UNREACHABLE(ppu_guest_callstack, const char* s)
UNREACHABLE(ppu_resv_register, void* c)
UNREACHABLE(ppu_poll_display_callbacks, void* c)
UNREACHABLE(ppu_guard_page, uint32_t a)
UNREACHABLE(lbp_breadcrumb_dump, const char* s)
UNREACHABLE(ps3_hle_register_ctx, uint32_t nid, const char* n, void (*fn)(void*))
int ppu_fs_resolve_host_path(const char* g, char* out, size_t cap)
{ (void)g; (void)out; (void)cap; fprintf(stderr, "host_stubs: ppu_fs_resolve_host_path reached\n"); abort(); }
