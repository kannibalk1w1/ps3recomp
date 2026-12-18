/* Real guest VP/FP through Vulkan. No game assets or scratch build dependency. */
#include "../bridge/rsx_vk_bridge.h"
#include "rsx_test_programs.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VM_SIZE (96u << 20)
#define LOCAL_EA (16u << 20)
#define MAIN_EA (64u << 20)
#define W 1280u
#define H 720u
#define VTX 0x10000u
#define FP 0x20000u
#define M(m,v) rsx_vkb_method(0,(m),(v))

#define REQUIRE(c) do { if (!(c)) { \
    fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); abort(); \
} } while (0)

uint8_t* vm_base;
uint32_t ppu_vm_size;
static const uint8_t* reader(void* u, uint32_t loc, uint32_t off, uint32_t n)
{
    (void)u;
    uint64_t ea = (loc ? MAIN_EA : LOCAL_EA) + (uint64_t)off;
    return loc <= 1 && ea + n <= VM_SIZE ? vm_base + ea : NULL;
}
static void put(uint32_t ea, uint32_t v)
{ vm_base[ea] = v >> 24; vm_base[ea+1] = v >> 16; vm_base[ea+2] = v >> 8; vm_base[ea+3] = v; }
static uint32_t bits(float v) { uint32_t b; memcpy(&b, &v, 4); return b; }
static void surface(uint32_t w, uint32_t h, uint32_t pitch)
{
    M(0x0194, 0xFEED0000u); M(0x0210, 0); M(0x020C, pitch); M(0x0208, 0x090A0148u);
    M(0x0200, w << 16); M(0x0204, h << 16); M(0x0220, 1);
    M(0x0A00, w << 16); M(0x0A04, h << 16); M(0x08C0, w << 16); M(0x08C4, h << 16);
    M(0x0A20, bits(w * 0.5f)); M(0x0A30, bits(w * 0.5f));
    M(0x0A24, bits(h * 0.5f)); M(0x0A34, bits(-(float)h * 0.5f));
    M(0x0A28, bits(0.5f)); M(0x0A38, bits(0.5f)); M(0x0A2C, 0); M(0x0A3C, 0);
}
static void programs(void)
{
    uint8_t vp[32];
    rsx_test_vp_mov_out(vp, 0, RSX_TEST_VP_SWZ_IDENT, 0, 0);
    rsx_test_vp_mov_out(vp + 16, 3, RSX_TEST_VP_SWZ_IDENT, 5, 1);
    M(0x1E9C, 0);
    for (unsigned k = 0; k < 8; k++) {
        uint32_t word; memcpy(&word, vp + k * 4, 4); M(0x0B80 + k * 4, word);
    }
    M(0x1EA0, 0); M(0x08E4, FP | 2u); M(0x1D60, 0x40u);
    M(0x1680, VTX | 0x80000000u); M(0x1740, 2u | (4u << 4) | (32u << 8));
    M(0x168C, (VTX + 16) | 0x80000000u); M(0x174C, 2u | (4u << 4) | (32u << 8));
}
static void vertices(float fog)
{
    const float pos[3][4] = {{-1,-1,0,1},{3,-1,0,1},{-1,3,0,1}};
    for (unsigned i = 0; i < 3; i++) for (unsigned k = 0; k < 8; k++)
        put(MAIN_EA + VTX + i * 32 + k * 4, bits(k < 4 ? pos[i][k] : fog));
}
static uint32_t frame(uint32_t mode, float p0, float p1, float fog)
{
    surface(W, H, W * 4);
    M(0x0324, 0x01010101); M(0x1D90, 0xFF101830); M(0x1D94, 0xF0);
    programs(); vertices(fog);
    M(0x08CC, mode); M(0x08D4, bits(p0)); M(0x08D8, bits(p1));
    M(0x1808, 5); M(0x1814, 2u << 24); M(0x1808, 0);
    REQUIRE(rsx_vkb_present_buffer(0) == 0);
    REQUIRE(rsx_vkb_guest_draws() == 1);
    return rsx_vkb_readback_center();
}
static void expect_gray(uint32_t pixel, double expected, const char* label)
{
    if (expected < 0) expected = 0; if (expected > 1) expected = 1;
    int want = (int)lrint(expected * 255);
    for (unsigned shift = 0; shift < 24; shift += 8)
        REQUIRE(abs((int)((pixel >> shift) & 255) - want) <= 1);
    printf("PASS %-28s actual=%08X expected_rgb=%d\n", label, pixel, want);
}
int main(int argc, char** argv)
{
    int development = argc == 2 && !strcmp(argv[1], "--development-profile");
    if (development) REQUIRE(setenv("PS3RECOMP_VKB_POLICY", "development-gpu-depth", 1) == 0);
    else unsetenv("PS3RECOMP_VKB_POLICY");
    vm_base = calloc(1, VM_SIZE); REQUIRE(vm_base); ppu_vm_size = VM_SIZE;
    rsx_test_fp_instr(vm_base + MAIN_EA + FP,
        RSX_TEST_FP_OPC(RSX_TEST_FP_OP_MOV) | RSX_TEST_FP_MASK_XYZW |
        RSX_TEST_FP_INSRC(3) | RSX_TEST_FP_END,
        RSX_TEST_FP_SRC_INPUT | RSX_TEST_FP_SWZ(1,1,1,1));
    rsx_vkb_set_guest_reader(reader, NULL); rsx_vkb_set_strict(1);
    REQUIRE(rsx_vkb_init(W, H, "fog-dummy-regression") == 0);
    REQUIRE(rsx_vkb_set_policy(RSX_VKB_POLICY_STRICT) == -1); /* no live ownership switch */
    rsx_vkb_display_buffer(0, 0, W * 4, W, H);
    if (development) {
        memset(vm_base + LOCAL_EA + 0x740000, 0xA5, 0x3A0000);
        rsx_vkb_tile(2, 0, 0x740000, 0x3A0000, 5120, 9, 3, 1);
        surface(W, H, W * 4);
        M(0x0198, 0xFEED0000u); M(0x0214, 0x740000); M(0x022C, 5120);
        M(0x1D8C, 0xFFFFFF00u); M(0x1D90, 0x00333333u); M(0x1D94, 0xF3);
        REQUIRE(rsx_vkb_present_buffer(0) == 0);
        expect_gray(rsx_vkb_readback_center(), 0.2, "development real clear");
    }
    expect_gray(frame(0x2601, 1.5f, -0.01f, 20), 0.3, "linear equation");
    expect_gray(frame(0x0800, 1.5f, -0.01f, 20), exp(11.084 * -0.2), "exponential equation");
    expect_gray(frame(0x0801, 1.5f, -0.01f, 20), exp(-pow(4.709 * -0.2, 2)), "exp2 negative intermediate");
    expect_gray(frame(0x0802, 1.5f, -0.01f, -20), exp(11.084 * -0.2), "absolute exponential");
    expect_gray(frame(0x0803, 1.5f, -0.01f, -20), exp(-pow(4.709 * -0.2, 2)), "absolute exp2");
    expect_gray(frame(0x0804, 1.5f, -0.01f, -20), 0.3, "absolute linear");
    expect_gray(frame(0x2601, 1.0f, -0.01f, 20), 0, "fog lower saturation");
    expect_gray(frame(0x2601, 2.0f, 0.01f, 20), 1, "fog upper saturation");
    expect_gray(frame(0x2601, 1.5f, 0, 2000), 0.5, "dynamic params, same shader");

    /* Exact gameplay alias: shadow dummy A=0,1024x1024,pitch64,write mask0.
     * Resolving even a no-op clear used to recreate/destroy the real scanout. */
    surface(1024, 1024, 64); M(0x0324, 0); M(0x1D94, 0);
    REQUIRE(rsx_vkb_present_buffer(0) == 0);
    expect_gray(rsx_vkb_readback_center(), 0.5, "dummy target preserves scanout");
    expect_gray(frame(0x2601, 1.25f, 0, 2000), 0.25, "real framebuffer reused after dummy");
    rsx_vkb_stats stats; rsx_vkb_get_stats(&stats);
    REQUIRE(stats.strict_failures == 0 && stats.dropped_draws_total == 0);
    if (development) {
        REQUIRE(stats.gpu_owned_depth_completions >= 1 && stats.unsupported_transfer >= 1);
        for (unsigned i = 0; i < 0x3A0000; i++)
            REQUIRE(vm_base[LOCAL_EA + 0x740000 + i] == 0xA5);
        puts("PASS development GPU depth retained, raw backing unchanged, compatibility census visible");
        M(0x08E4, 0x04000002u); /* deliberately unfetchable guest FP */
        M(0x1808, 5); M(0x1814, 2u << 24); M(0x1808, 0);
        REQUIRE(rsx_vkb_complete_prefix(0) == -1 && rsx_vkb_complete_prefix(0) == -1);
        REQUIRE(rsx_vkb_present_buffer(0) == -1);
        puts("PASS development profile never publishes substituted draw completion");
    }
    rsx_vkb_shutdown(); free(vm_base);
    REQUIRE(setenv("PS3RECOMP_VKB_POLICY", "invalid-policy", 1) == 0);
    REQUIRE(rsx_vkb_init(W, H, "invalid-policy") == -1);
    puts("fog/dummy Vulkan: PASS (real guest programs, strict path)");
    return 0;
}
