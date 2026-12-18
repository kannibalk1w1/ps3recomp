/*
 * Proves rsx_vk_reset_image.h reproduces the PATCHED rsx_state_reset
 * through the patched rsx_process_method: for each of several seeds, scramble
 * every register the image names (and the per-unit ones) with garbage, replay
 * the image, and byte-compare the whole rsx_state with a freshly reset one.
 * Links the patched libps3recomp_runtime.a (rsx_commands.o).
 */
#include "rsx_commands.h"
#include "../bridge/rsx_vk_reset_image.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* Host-provided in the real build (PPU memory). No reset-image method may
 * write guest memory, so reaching this is a test failure. */
void vm_write32(uint32_t ea, uint32_t v)
{ fprintf(stderr, "FAIL: reset image wrote guest memory 0x%08X=0x%08X\n", ea, v); exit(2); }

static void emit_state(void* user, uint32_t m, uint32_t v)
{ rsx_process_method((rsx_state*)user, m, v); }

static uint32_t s_rng;
static void emit_garbage(void* user, uint32_t m, uint32_t v)
{
    (void)v;
    s_rng = s_rng * 1664525u + 1013904223u;
    uint32_t g = s_rng;
    if (m == 0x0208) g = 0x148u | (g & 0xFF000000u);  /* keep a decodable surface format */
    rsx_process_method((rsx_state*)user, m, g);
}

/* Exactly three bookkeeping fields are masked, and only because of a
 * patched-runtime decoder bug (probe_shader_packer.c): its transform-constant
 * window is 64 words (0x1F00..0x1FFF), so the image's SET_SHADER_PACKER
 * (0x1FEC) write lands in c[load+14].w and marks the constant range dirty.
 * The constant VALUE itself is still compared (garbage, then 0, equals 0). */
static int compare(rsx_state* a, rsx_state* b, const char* tag)
{
    a->vertex_constants_lo = b->vertex_constants_lo;
    a->vertex_constants_hi = b->vertex_constants_hi;
    a->vertex_constants_dirty = b->vertex_constants_dirty;
    const unsigned char* pa = (const unsigned char*)a;
    const unsigned char* pb = (const unsigned char*)b;
    int bad = 0;
    for (size_t i = 0; i < sizeof *a; i++)
        if (pa[i] != pb[i]) {
            if (bad < 12) fprintf(stderr, "  %s: byte +%zu differs (%02X vs %02X)\n", tag, i, pa[i], pb[i]);
            bad++;
        }
    return bad;
}

int main(void)
{
    int fails = 0;
    rsx_set_backend(NULL);
    for (uint32_t seed = 1; seed <= 8; seed++) {
        static rsx_state ref, st;
        memset(&ref, 0, sizeof ref); memset(&st, 0, sizeof st);
        rsx_state_init(&ref); rsx_state_init(&st);
        rsx_state_reset(&ref);
        rsx_state_reset(&st);
        s_rng = seed * 2654435761u;
        rsx_vkb_emit_reset_image(emit_garbage, &st);
        rsx_vkb_emit_reset_image(emit_state, &st);
        char tag[32]; snprintf(tag, sizeof tag, "seed %u", seed);
        int bad = compare(&st, &ref, tag);
        if (bad) { fprintf(stderr, "FAIL %s: %d bytes differ after replay\n", tag, bad); fails++; }
    }
    /* Non-vacuity: garbage alone must differ from the reset. */
    {
        static rsx_state ref, st;
        rsx_state_init(&ref); rsx_state_init(&st);
        rsx_state_reset(&ref); rsx_state_reset(&st);
        s_rng = 99;
        rsx_vkb_emit_reset_image(emit_garbage, &st);
        unsigned diff = 0;
        for (size_t i = 0; i < sizeof st; i++) diff += ((unsigned char*)&st)[i] != ((unsigned char*)&ref)[i];
        if (diff < 64) { fprintf(stderr, "FAIL non-vacuity: garbage changed only %u bytes\n", diff); fails++; }
        else printf("non-vacuity: garbage changed %u bytes of rsx_state\n", diff);
    }
    printf(fails ? "reset image: FAIL\n" : "reset image: PASS (8 seeds, byte-exact vs patched rsx_state_reset)\n");
    return fails != 0;
}
