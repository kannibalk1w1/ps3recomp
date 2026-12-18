/*
 * Synthetic end-to-end test of rsx_vk_bridge against REAL code on both
 * sides: the upstream draw engine + Vulkan backend (isolated bundle, run on
 * Lavapipe) and the PATCHED runtime archive (cellGcmSys resolve/display
 * accessors, rsx_commands). Synthetic NV4097 streams; NOT game frames.
 *
 *   1 clear      : clear colour reaches the presented display buffer
 *   2 guest prog : a guest VP/FP pair draws a full-screen triangle
 *   3 flip reset : COLOR_MASK=0 hides a draw; the patched-equivalent flip
 *                  context reset restores the mask (control: no reset -> hidden)
 *   4 MAIN wb    : a MAIN-memory colour target is written back to guest bytes
 *                  at complete_prefix and NOT before (non-vacuity)
 *   5 drop count : a draw whose fragment program cannot be fetched is counted
 *                  as not guest-executed (upstream substitutes a built-in
 *                  pipeline, so it is not even a clean drop), and strict mode
 *                  turns it into a failure
 */
#include "../bridge/rsx_vk_bridge.h"
#include "rsx_test_programs.h"     /* upstream libs/video, header-only */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- host symbols the patched runtime expects -------------------------- */
#define VM_SIZE   (96u << 20)
#define LOCAL_EA  (0x01000000u)    /* our pretend VRAM window inside the VM */
#define IO_EA     (0x04000000u)    /* our pretend IO-mapped MAIN window     */
uint8_t* vm_base;
uint32_t ppu_vm_size;

static const uint8_t* test_reader(void* user, uint32_t loc, uint32_t off, uint32_t min_bytes)
{
    (void)user;
    uint64_t ea = (loc == 0 ? LOCAL_EA : IO_EA) + (uint64_t)off;
    if (ea + min_bytes > VM_SIZE) return NULL;
    if (loc == 1 && off >= 0x00800000u) return NULL;   /* "unmapped" IO beyond 8 MiB */
    return vm_base + ea;
}

static void w32be(uint32_t ea, uint32_t v)
{ uint8_t* p = vm_base + ea; p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = (uint8_t)v; }
static uint32_t r32be(uint32_t ea)
{ const uint8_t* p = vm_base + ea; return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void wf32be(uint32_t ea, float f) { uint32_t w; memcpy(&w, &f, 4); w32be(ea, w); }

#define M(m, v) rsx_vkb_method(0, (m), (v))
#define W 640u
#define H 360u
#define VTX_OFF 0x00010000u   /* MAIN */
#define FP_OFF  0x00020000u   /* MAIN */
#define RT_MAIN 0x00100000u   /* MAIN colour target for scene 4 */
#define VFMT(size, stride) (2u | ((uint32_t)(size) << 4) | ((uint32_t)(stride) << 8))

static int fails;
#define CHECK(cond, ...) do { if (cond) printf("  ok   " __VA_ARGS__); \
    else { printf("  FAIL " __VA_ARGS__); fails++; } printf("\n"); } while (0)

static void surface(uint32_t dma, uint32_t off)
{
    M(0x0194, dma); M(0x0210, off); M(0x020C, W * 4u);
    M(0x0208, 0x148u);                 /* A8R8G8B8, Z24S8, linear */
    M(0x0200, W << 16); M(0x0204, H << 16); M(0x0220, 1);
    M(0x0A00, W << 16); M(0x0A04, H << 16);
    M(0x08C0, W << 16); M(0x08C4, H << 16);
    /* viewport transform for W x H, as a title's cellGcmSetViewport does */
    uint32_t f; float v;
    v = W * 0.5f; memcpy(&f, &v, 4); M(0x0A20, f); M(0x0A30, f);
    v = H * 0.5f; memcpy(&f, &v, 4); M(0x0A24, f); v = -(float)H * 0.5f; memcpy(&f, &v, 4); M(0x0A34, f);
    v = 0.5f; memcpy(&f, &v, 4); M(0x0A28, f); M(0x0A38, f);
    M(0x0A2C, 0); M(0x0A3C, 0);
}

static void clear(uint32_t argb) { M(0x1D90, argb); M(0x1D94, 0xF0u); }

static void programs(uint32_t fp_off)
{
    uint8_t vp[32];
    rsx_test_vp_mov_out(vp + 0, 0, RSX_TEST_VP_SWZ_IDENT, 0, 0);   /* MOV o0, v0      */
    rsx_test_vp_mov_out(vp + 16, 3, RSX_TEST_VP_SWZ_IDENT, 1, 1);  /* MOV o1, v3, END */
    M(0x1E9C, 0);
    for (uint32_t k = 0; k < sizeof vp / 4; k++) {
        const uint8_t* w = vp + k * 4;
        M(0x0B80 + k * 4, (uint32_t)w[0] | (uint32_t)w[1] << 8 | (uint32_t)w[2] << 16 | (uint32_t)w[3] << 24);
    }
    M(0x1EA0, 0);
    M(0x08E4, fp_off | 2u);            /* MAIN */
    M(0x1D60, 0x40u);                  /* 32-bit exports */
}

static void triangle(void)
{
    M(0x1680 + 0 * 4, 0x80000000u | (VTX_OFF + 0));  M(0x1740 + 0 * 4, VFMT(4, 32));
    M(0x1680 + 3 * 4, 0x80000000u | (VTX_OFF + 16)); M(0x1740 + 3 * 4, VFMT(4, 32));
    M(0x1808, 5); M(0x1814, 0u | (2u << 24)); M(0x1808, 0);
}

static uint32_t present(uint32_t* dropped)
{
    rsx_vkb_present_buffer(0);
    rsx_vkb_stats s; rsx_vkb_get_stats(&s);
    if (dropped) *dropped = (uint32_t)s.dropped_draws_last_frame;
    return rsx_vkb_readback_center();
}

int main(void)
{
    vm_base = calloc(1, VM_SIZE); ppu_vm_size = VM_SIZE;
    if (!vm_base) return 2;
    /* vertices: full-screen triangle, colour green */
    static const float tri[3][8] = {
        {-1, -1, 0, 1, 0, 1, 0, 1}, {3, -1, 0, 1, 0, 1, 0, 1}, {-1, 3, 0, 1, 0, 1, 0, 1}};
    for (int i = 0; i < 3; i++) for (int k = 0; k < 8; k++)
        wf32be(IO_EA + VTX_OFF + (uint32_t)(i * 32 + k * 4), tri[i][k]);
    rsx_test_fp_mov_r0_col0(vm_base + IO_EA + FP_OFF, RSX_TEST_FP_SWZ_IDENT);

    rsx_vkb_set_guest_reader(test_reader, NULL);
    if (rsx_vkb_init(W, H, "vk-bridge-test") != 0) { printf("FAIL init\n"); return 1; }
    printf("guest programs: %d\n", rsx_vkb_guest_programs());
    rsx_vkb_display_buffer(0, 0, W * 4u, W, H);

    printf("scene 1: clear\n");
    surface(0xFEED0000u, 0); clear(0xFF101830u);
    uint32_t c = present(NULL);
    CHECK(c == 0xFF101830u, "clear colour presented: 0x%08X", c);

    printf("scene 2: guest-program triangle\n");
    surface(0xFEED0000u, 0); clear(0xFF101830u); programs(FP_OFF); triangle();
    uint32_t dropped = 99; c = present(&dropped);
    CHECK(c == 0xFF00FF00u, "triangle colour presented: 0x%08X (guest draws %u)", c, rsx_vkb_guest_draws());
    CHECK(dropped == 0, "no dropped draws: %u", dropped);

    printf("scene 3: flip-time context reset\n");
    surface(0xFEED0000u, 0); clear(0xFF101830u); programs(FP_OFF);
    M(0x0324, 0);                                   /* COLOR_MASK: write nothing */
    triangle();
    c = present(NULL);
    CHECK(c == 0xFF101830u, "masked draw invisible: 0x%08X", c);
    /* control: the next frame WITHOUT the reset keeps the mask (persistence) */
    surface(0xFEED0000u, 0); clear(0xFF101830u); programs(FP_OFF); triangle();
    c = present(NULL);
    CHECK(c == 0xFF101830u, "control: no reset -> mask persists, still invisible: 0x%08X", c);
    rsx_vkb_context_reset();                        /* what the 0xFEAD word does in the patched walker */
    surface(0xFEED0000u, 0); clear(0xFF101830u); programs(FP_OFF); triangle();
    c = present(NULL);
    CHECK(c == 0xFF00FF00u, "after reset the mask is restored: 0x%08X", c);

    printf("scene 4: MAIN colour target writeback at the completion edge\n");
    for (uint32_t i = 0; i < W * H; i++) w32be(IO_EA + RT_MAIN + i * 4u, 0xFFABCDEFu);
    surface(0xFEED0001u, RT_MAIN); clear(0xFF204060u);
    const uint32_t probe = IO_EA + RT_MAIN + (H / 2) * W * 4u + (W / 2) * 4u;
    uint32_t before = r32be(probe);
    CHECK(before == 0xFFABCDEFu, "non-vacuity: guest bytes untouched before the edge: 0x%08X", before);
    int rc = rsx_vkb_complete_prefix(0);
    uint32_t after = r32be(probe);
    CHECK(rc == 0 && after == 0xFF204060u, "written back at complete_prefix: rc=%d 0x%08X", rc, after);
    rsx_vkb_stats s; rsx_vkb_get_stats(&s);
    CHECK(s.main_writebacks >= 1, "main_writebacks=%llu, local dirty not written back=%llu (counted)",
          (unsigned long long)s.main_writebacks, (unsigned long long)s.unsupported_local_writeback);
    surface(0xFEED0000u, 0);
    present(NULL);

    printf("scene 5: an unfetchable fragment program is counted, strict fails\n");
    rsx_vkb_set_strict(1);
    surface(0xFEED0000u, 0); clear(0xFF101830u); programs(0x00900000u /* unmapped */); triangle();
    rc = rsx_vkb_present_buffer(0);
    rsx_vkb_get_stats(&s);
    CHECK(s.dropped_draws_last_frame == 1 && rc == -1,
          "dropped=%llu strict present rc=%d", (unsigned long long)s.dropped_draws_last_frame, rc);
    rsx_vkb_set_strict(0);

    rsx_vkb_get_stats(&s);
    printf("stats: methods=%llu draws=%llu flips=%llu prefixes=%llu main_wb=%llu "
           "local_not_wb=%llu dropped_total=%llu strict_failures=%llu\n",
           (unsigned long long)s.nv4097_methods, (unsigned long long)s.draws_issued,
           (unsigned long long)s.flips, (unsigned long long)s.prefix_completions,
           (unsigned long long)s.main_writebacks, (unsigned long long)s.unsupported_local_writeback,
           (unsigned long long)s.dropped_draws_total, (unsigned long long)s.strict_failures);
    rsx_vkb_shutdown();
    printf("scene 6: unsupported depth writeback remains failed on retry and present\n");
    if (rsx_vkb_init(W, H, "strict-depth-test") != 0) return 2;
    rsx_vkb_set_strict(1);
    rsx_vkb_display_buffer(0, 0, W * 4u, W, H);
    surface(0xFEED0000u, 0); clear(0xFF101830u);
    M(0x0198, 0xFEED0000u); M(0x0214, 0x00400000u); M(0x022C, W * 4u);
    M(0x1D8C, 0xFFFFFF01u); M(0x1D94, 3); /* nonzero stencil: not reconstructible by depth-only readback */
    CHECK(rsx_vkb_complete_prefix(0) == -1 && rsx_vkb_complete_prefix(0) == -1 &&
          rsx_vkb_present_buffer(0) == -1, "depth failure latches across retries and presentation");
    rsx_vkb_get_stats(&s);
    CHECK(s.unsupported_zeta_writeback > 0, "depth gap reported");
    rsx_vkb_shutdown();
    printf("scene 7: unproven formats and CPU transfer snapshots refuse completion\n");
    if (rsx_vkb_init(W, H, "strict-format-test") != 0) return 2;
    surface(0xFEED0000u, 0); M(0x0208, 0x248); clear(0xFF101830u);
    CHECK(rsx_vkb_complete_prefix(0) == -1 && rsx_vkb_complete_prefix(0) == -1,
          "swizzled surface cannot report linear completion");
    rsx_vkb_shutdown();
    if (rsx_vkb_init(W, H, "strict-transfer-test") != 0) return 2;
    rsx_vkb_guest_read(0, 0, W * 4, W * 4, H);
    CHECK(rsx_vkb_complete_prefix(0) == -1 && rsx_vkb_complete_prefix(0) == -1,
          "unsupported exact-blit snapshot stays failed");
    rsx_vkb_shutdown();
    printf("scene 8: named scanout cannot fall back to current surface\n");
    if (rsx_vkb_init(W, H, "strict-scanout-test") != 0) return 2;
    surface(0xFEED0000u, 0); clear(0xFF101830u);
    CHECK(rsx_vkb_present_buffer(7) == -1, "unregistered buffer 7 refuses current-surface substitution");
    rsx_vkb_shutdown();
    printf("scene 9: MAIN tiling and compressed LOCAL storage remain unsupported\n");
    if (rsx_vkb_init(W, H, "strict-tile-test") != 0) return 2;
    rsx_vkb_tile(0, 1, 0, 0x200000, W * 4u, 0, 0, 1);
    CHECK(rsx_vkb_complete_prefix(0) == -1, "MAIN address tiling cannot publish completion");
    rsx_vkb_shutdown();
    if (rsx_vkb_init(W, H, "strict-compression-test") != 0) return 2;
    rsx_vkb_tile(0, 0, 0, 0x200000, W * 4u, 1, 0, 1);
    CHECK(rsx_vkb_complete_prefix(0) == -1, "compressed LOCAL storage cannot publish completion");
    rsx_vkb_shutdown();
    printf("scene 10: mode9 diagnostic colour readback cannot publish or alter depth backing\n");
    if (rsx_vkb_init(W, H, "strict-mode9-diagnostic") != 0) return 2;
    rsx_vkb_display_buffer(0, 0, W * 4u, W, H);
    surface(0xFEED0000u, 0); clear(0x00333333u);
    M(0x0198, 0xFEED0000u); M(0x0214, 0x00400000u); M(0x022C, W * 4u);
    w32be(LOCAL_EA + 0x00400000u, 0x12345678u);
    rsx_vkb_tile(2, 0, 0x00400000u, 0x200000, W * 4u, 9, 3, 1);
    M(0x1D8C, 0xFFFFFF00u); M(0x1D94, 3);
    const char* diagnostic = getenv("GRAPHICS_DIAG_TEST_PATH");
    if (diagnostic) setenv("PS3RECOMP_VKB_DIAGNOSTIC_DUMP", diagnostic, 1);
    CHECK(rsx_vkb_present_buffer(0) == -1 && r32be(LOCAL_EA + 0x00400000u) == 0x12345678u,
          "mode9 refuses present and preserves unknown separate-stencil backing bytes");
    rsx_vkb_get_stats(&s);
    CHECK(s.flips == 0 && s.depth_clear_writebacks == 0,
          "failed representation publishes neither frame nor speculative depth writeback");
    if (diagnostic) {
        FILE* file = fopen(diagnostic, "rb");
        unsigned dw = 0, dh = 0, max = 0; char magic[3] = {0}; unsigned char rgb[3] = {0};
        int header = file ? fscanf(file, "%2s%u%u%u", magic, &dw, &dh, &max) : 0;
        if (file) { fgetc(file); fread(rgb, 1, 3, file); fclose(file); }
        CHECK(header == 4 && !strcmp(magic, "P6") && dw == W && dh == H && max == 255 &&
              rgb[0] == 0x33 && rgb[1] == 0x33 && rgb[2] == 0x33,
              "diagnostic-only host GPU colour readback contains actual grey clear");
        unsetenv("PS3RECOMP_VKB_DIAGNOSTIC_DUMP");
    }
    rsx_vkb_shutdown();
    printf(fails ? "bridge vk: FAIL (%d)\n" : "bridge vk: PASS\n", fails);
    return fails != 0;
}
