/*
 * End-to-end through the REAL patched FIFO walker (cellGcm_rsx_process_fifo
 * from the runtime-tap build of the patched runtime) with rsx_vk_bridge
 * registered as its rsx_gcm_tap, rendering on Lavapipe through the upstream
 * engine bundle. Guest memory is a sparse 4 GiB mapping, so the patched
 * resolver's real LOCAL (0xC0000000 + off) and IO-mapped MAIN addresses are
 * used unmodified (the bridge's default reader). Synthetic command buffers;
 * NOT game frames.
 *
 *   A control : before the tap is registered, a MAIN colour clear followed
 *               by a reference leaves guest bytes untouched (Linux status quo:
 *               D3D12 completion is a no-op stub)
 *   B frame   : bind NV4097, surface, clear, guest VP/FP, triangle, reference;
 *               the walker publishes the reference, the host presents
 *   C MAIN wb : MAIN colour clear + reference: bytes are coherent at the
 *               moment the walker publishes the reference
 *   D flip    : COLOR_MASK=0, 0xFEAD flip word, draw: the walker's context
 *               reset reaches the engine through the tap (draw visible)
 */
#include "../bridge/rsx_vk_bridge.h"
#include "rsx_gcm_tap.h"
#include "../../../ps3recomp/libs/video/cellGcmSys.h"
#include "rsx_test_programs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

uint8_t* vm_base;
uint32_t ppu_vm_size;
unsigned graphics_host_comdat(const char*);
u32 cellGcmSetupContext(u32, u32, u32, u32, u32 (*)(u32,u32), void (*)(u32,u32));
s32  cellGcmSetDisplayBuffer(u32 id, u32 offset, u32 pitch, u32 w, u32 h);
void cellGcm_rsx_process_fifo(void);
uint32_t vm_read32(uint32_t a);
void     vm_write32(uint32_t a, uint32_t v);

#define IO_ADDR   0x20000000u
#define IO_SIZE   (16u << 20)
#define CTRL      0x03002000u        /* GCM_CONTROL_GUEST_ADDR: put +0, get +4, ref +8 */
#define LOCAL_EA  0xC0000000u
#define W 640u
#define H 360u
#define VTX_OFF   0x00400000u        /* IO offsets (MAIN) */
#define FP_OFF    0x00410000u
#define RT_MAIN_A 0x00600000u        /* control target */
#define RT_MAIN_C 0x00A00000u
#define VFMT(size, stride) (2u | ((u32)(size) << 4) | ((u32)(stride) << 8))

static u32 put;
static void hdr(u32 subch, u32 m, u32 v)
{
    vm_write32(IO_ADDR + put, (1u << 18) | (subch << 13) | m); put += 4;
    vm_write32(IO_ADDR + put, v); put += 4;
}
#define M(m, v) hdr(0, (m), (v))
static void kick(void) { vm_write32(CTRL + 0, put); cellGcm_rsx_process_fifo(); }

static int fails;
#define CHECK(cond, ...) do { if (cond) printf("  ok   " __VA_ARGS__); \
    else { printf("  FAIL " __VA_ARGS__); fails++; } printf("\n"); } while (0)

static void surface(u32 dma, u32 off)
{
    M(0x0194, dma); M(0x0210, off); M(0x020C, W * 4u); M(0x0208, 0x148u);
    M(0x0200, W << 16); M(0x0204, H << 16); M(0x0220, 1);
    M(0x0A00, W << 16); M(0x0A04, H << 16); M(0x08C0, W << 16); M(0x08C4, H << 16);
    u32 f; float v;
    v = W * 0.5f; memcpy(&f, &v, 4); M(0x0A20, f); M(0x0A30, f);
    v = H * 0.5f; memcpy(&f, &v, 4); M(0x0A24, f); v = -(float)H * 0.5f; memcpy(&f, &v, 4); M(0x0A34, f);
    v = 0.5f; memcpy(&f, &v, 4); M(0x0A28, f); M(0x0A38, f); M(0x0A2C, 0); M(0x0A3C, 0);
}
static void programs(void)
{
    u8 vp[32];
    rsx_test_vp_mov_out(vp + 0, 0, RSX_TEST_VP_SWZ_IDENT, 0, 0);
    rsx_test_vp_mov_out(vp + 16, 3, RSX_TEST_VP_SWZ_IDENT, 1, 1);
    M(0x1E9C, 0);
    for (u32 k = 0; k < 8; k++) {
        const u8* w = vp + k * 4;
        M(0x0B80 + k * 4, (u32)w[0] | (u32)w[1] << 8 | (u32)w[2] << 16 | (u32)w[3] << 24);
    }
    M(0x1EA0, 0); M(0x08E4, FP_OFF | 2u); M(0x1D60, 0x40u);
}
static void triangle(void)
{
    M(0x1680 + 0, 0x80000000u | VTX_OFF);        M(0x1740 + 0, VFMT(4, 32));
    M(0x1680 + 12, 0x80000000u | (VTX_OFF + 16)); M(0x1740 + 12, VFMT(4, 32));
    M(0x1808, 5); M(0x1814, 2u << 24); M(0x1808, 0);
}
static u32 center_main(u32 rt) { return vm_read32(IO_ADDR + rt + (H / 2) * W * 4u + (W / 2) * 4u); }
static void fill_main(u32 rt, u32 v) { for (u32 i = 0; i < W * H; i++) vm_write32(IO_ADDR + rt + i * 4u, v); }

static u32 alloc_context(u32 size, u32 align)
{ static u32 next = 0x04000000u; next = (next + align - 1) & ~(align - 1); u32 a = next; next += size; return a; }

int main(void)
{
    vm_base = mmap(NULL, 1ull << 32, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (vm_base == MAP_FAILED) { perror("mmap"); return 2; }
    ppu_vm_size = 0xFFFFFFFFu;
    CHECK(graphics_host_comdat("fifo") == 3, "host C++ template/exception COMDAT remains independent of bundle");
    if (!cellGcmSetupContext(0, 0x10000, IO_SIZE, IO_ADDR, alloc_context, vm_write32)) { printf("FAIL cellGcmInit\n"); return 1; }
    static const float tri[3][8] = {
        {-1, -1, 0, 1, 0, 1, 0, 1}, {3, -1, 0, 1, 0, 1, 0, 1}, {-1, 3, 0, 1, 0, 1, 0, 1}};
    for (int i = 0; i < 3; i++) for (int k = 0; k < 8; k++) {
        u32 b; memcpy(&b, &tri[i][k], 4); vm_write32(IO_ADDR + VTX_OFF + (u32)(i * 32 + k * 4), b); }
    rsx_test_fp_mov_r0_col0(vm_base + IO_ADDR + FP_OFF, RSX_TEST_FP_SWZ_IDENT);

    printf("A: control, no tap registered\n");
    hdr(0, 0x0000, 0x31337000u);                 /* bind NV4097 on subchannel 0 */
    fill_main(RT_MAIN_A, 0xFFABCDEFu);
    surface(0xFEED0001u, RT_MAIN_A); M(0x1D90, 0xFF204060u); M(0x1D94, 0xF0u); M(0x0050, 1);
    kick();
    CHECK(vm_read32(CTRL + 4) == put, "walker consumed the buffer: get=0x%X put=0x%X", vm_read32(CTRL + 4), put);
    CHECK(center_main(RT_MAIN_A) == 0xFFABCDEFu,
          "without a renderer the MAIN clear never reaches guest memory: 0x%08X", center_main(RT_MAIN_A));

    if (rsx_vkb_init(W, H, "fifo-tap-test") != 0) { printf("FAIL rsx_vkb_init\n"); return 1; }
    rsx_vkb_set_strict(1);
    rsx_gcm_set_tap((const rsx_gcm_tap*)rsx_vkb_gcm_tap());
    cellGcmSetTile(0, 0, 0, 0x200000, W * 4u, 0, 0, 0);
    cellGcmBindTile(0);
    cellGcmSetDisplayBuffer(0, 0, W * 4u, W, H);   /* reaches the engine through the tap */

    printf("B: frame through the walker\n");
    surface(0xFEED0000u, 0); M(0x1D90, 0xFF101830u); M(0x1D94, 0xF0u);
    programs(); triangle(); M(0x0050, 2);
    vm_write32(IO_ADDR + put, 0xFEAD0000u); put += 4;
    kick();
    rsx_vkb_stats s; rsx_vkb_get_stats(&s);
    CHECK(vm_read32(CTRL + 4) == put, "get==put after kick (0x%X)", put);
    CHECK(s.prefix_completions >= 1, "reference ran the bridge completion edge: %llu", (unsigned long long)s.prefix_completions);
    CellGcmFlipTicket ticket;
    int took = cellGcm_take_flip_ticket(&ticket);
    CHECK(took && ticket.buffer_id == 0, "real FIFO flip produced named buffer-0 ticket");
    int prc = rsx_vkb_present_buffer(0);
    u32 c = rsx_vkb_readback_center();
    CHECK(prc == 0 && c == 0xFF00FF00u, "presented triangle 0x%08X (rc=%d, guest draws %u)", c, prc, rsx_vkb_guest_draws());
    CHECK(took && prc == 0 && cellGcm_complete_flip_ticket(&ticket), "successful Vulkan present completes that exact FIFO ticket");

    printf("C: MAIN colour target coherent at the reference\n");
    fill_main(RT_MAIN_C, 0xFFABCDEFu);
    surface(0xFEED0001u, RT_MAIN_C); M(0x1D90, 0xFF204060u); M(0x1D94, 0xF0u); M(0x0050, 3);
    kick();
    CHECK(center_main(RT_MAIN_C) == 0xFF204060u, "guest bytes at publication: 0x%08X", center_main(RT_MAIN_C));
    surface(0xFEED0000u, 0);
    kick();

    printf("D: 0xFEAD flip word resets the engine's register file\n");
    surface(0xFEED0000u, 0); M(0x1D90, 0xFF101830u); M(0x1D94, 0xF0u);
    M(0x0324, 0);                                /* COLOR_MASK off */
    vm_write32(IO_ADDR + put, 0xFEAD0000u); put += 4;
    kick();                                      /* walker stops after the flip word */
    surface(0xFEED0000u, 0); M(0x1D90, 0xFF101830u); M(0x1D94, 0xF0u);
    programs(); triangle(); M(0x0050, 4);
    kick();
    prc = rsx_vkb_present_buffer(0);
    c = rsx_vkb_readback_center();
    CHECK(c == 0xFF00FF00u, "draw after flip visible (mask reset): 0x%08X", c);

    rsx_vkb_get_stats(&s);
    printf("stats: methods=%llu draws=%llu prefixes=%llu main_wb=%llu local_not_wb=%llu "
           "unaligned_wrote=%llu dropped_total=%llu strict_failures=%llu\n",
           (unsigned long long)s.nv4097_methods, (unsigned long long)s.draws_issued,
           (unsigned long long)s.prefix_completions, (unsigned long long)s.main_writebacks,
           (unsigned long long)s.unsupported_local_writeback, (unsigned long long)s.unsupported_unaligned_wrote,
           (unsigned long long)s.dropped_draws_total, (unsigned long long)s.strict_failures);
    CHECK(s.strict_failures == 0 && s.dropped_draws_total == 0, "strict: no failures, no dropped draws");
    CHECK(s.local_writebacks >= 2, "linear LOCAL readbacks completed: %llu", (unsigned long long)s.local_writebacks);
    CHECK(s.local_tile_configs == 1, "uncompressed LOCAL tile retains transparent RSX client layout");
    CHECK(vm_read32(LOCAL_EA + (H / 2) * W * 4u + (W / 2) * 4u) == 0xFF00FF00u,
          "LOCAL guest bytes contain the real triangle at reference publication");

    printf("E: texture/backend/frontend releases publish real completed MAIN pixels\n");
    surface(0xFEED0001u, RT_MAIN_C); M(0x1D90, 0xFF123456u); M(0x1D94, 0xF0u);
    M(0x1D6C, 0x400); M(0x1D74, 0x12345678u);
    kick();
    CHECK(vm_read32(0x03000400u) == 0x12345678u && center_main(RT_MAIN_C) == 0xFF123456u,
          "texture label releases unchanged value after MAIN writeback");
    M(0x1D6C, 0x410); M(0x1D70, 0x12345678u);
    kick();
    CHECK(vm_read32(0x03000410u) == 0x12785634u, "backend release preserves PS3 byte 0/2 swap");
    M(0x60, 0x66606660u); M(0x64, 0x420); M(0x6C, 0xAABBCCDDu); M(0x68, 0xAABBCCDDu);
    kick();
    CHECK(vm_read32(0x03000420u) == 0xAABBCCDDu && vm_read32(CTRL + 4) == put,
          "frontend release/acquire uses real label value");

    printf("E2: real depth+zero-stencil clear readback before label release\n");
    surface(0xFEED0000u, 0);
    M(0x0198, 0xFEED0000u); M(0x0214, 0x00400000u); M(0x022C, W * 4u);
    vm_write32(LOCAL_EA + 0x00400000u, 0x12345678u);
    M(0x1D8C, 0xFFFFFF00u); M(0x1D94, 0xF3u); M(0x1D6C, 0x440); M(0x1D74, 0x89ABCDEFu);
    kick();
    CHECK(vm_read32(0x03000440u) == 0x89ABCDEFu && vm_read32(LOCAL_EA + 0x00400000u) == 0xFFFFFF00u,
          "real GPU depth readback is PS3 Z24S8 before texture label publication");
    rsx_vkb_get_stats(&s);
    CHECK(s.depth_clear_writebacks == 1, "bounded depth clear readback counted");

    printf("F: substituted shader blocks texture label and every retry\n");
    surface(0xFEED0001u, RT_MAIN_C); programs();
    M(0x08E4, 0x02000002u); /* MAIN offset outside IO mapping */
    triangle(); M(0x1D6C, 0x430); M(0x1D74, 0xCAFEBABEu);
    kick();
    u32 blocked_get = vm_read32(CTRL + 4);
    CHECK(blocked_get < put && vm_read32(0x03000430u) == 0,
          "unfetchable FP cannot publish texture label (get=0x%X put=0x%X)", blocked_get, put);
    kick();
    CHECK(vm_read32(CTRL + 4) == blocked_get && vm_read32(0x03000430u) == 0,
          "retry stays blocked, label unchanged");
    CHECK(rsx_vkb_present_buffer(0) == -1, "sticky strict failure refuses named present");
    rsx_vkb_get_stats(&s);
    CHECK(s.dropped_draws_total == 1 && s.strict_failures >= 3,
          "substitution reported before publication: drops=%llu strict=%llu",
          (unsigned long long)s.dropped_draws_total, (unsigned long long)s.strict_failures);
    rsx_gcm_set_tap(NULL);
    rsx_vkb_shutdown();
    printf(fails ? "fifo tap vk: FAIL (%d)\n" : "fifo tap vk: PASS\n", fails);
    return fails != 0;
}
