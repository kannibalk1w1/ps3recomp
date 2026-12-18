/*
 * The patched runtime's flip-time 3D context reset (rsx_commands.c
 * rsx_state_reset, run by gcm_fifo_context_reset at every 0xFEAD flip word)
 * expressed as NV4097 method writes, so a consumer that keeps its OWN register
 * file (the upstream draw engine) can be put into the same state at the same
 * place in the stream. Upstream's walker resets only ZSTENCIL_CLEAR_VALUE at
 * a flip; the patched one resets everything below.
 *
 * test_reset_image.c proves this table against the patched rsx_state_reset:
 * scramble -> replay -> byte-compare. Keep them in step.
 */
#ifndef RSX_VK_RESET_IMAGE_H
#define RSX_VK_RESET_IMAGE_H
#include <stdint.h>

#define RSX_VKB_F(x) (x)   /* float bit patterns below are exact IEEE-754 */
#define RSX_VKB_DMA_LOCAL 0xFEED0000u

typedef struct { uint32_t method, value; } rsx_vkb_mv;

static const rsx_vkb_mv rsx_vkb_reset_image[] = {
    /* surface */
    {0x0208, 0x121}, {0x0220, 1},
    {0x0210, 0}, {0x0218, 0}, {0x0288, 0}, {0x028C, 0},          /* colour A..D offsets */
    {0x020C, 0x40}, {0x021C, 0x40}, {0x0280, 0x40}, {0x0284, 0x40}, /* colour A..D pitches */
    {0x0194, RSX_VKB_DMA_LOCAL}, {0x018C, RSX_VKB_DMA_LOCAL},
    {0x01B4, RSX_VKB_DMA_LOCAL}, {0x01B8, RSX_VKB_DMA_LOCAL},
    {0x0214, 0}, {0x022C, 0x40}, {0x0198, RSX_VKB_DMA_LOCAL},    /* zeta */
    {0x0200, 0}, {0x0204, 0}, {0x02B8, 0},                       /* clip, window offset */
    /* viewport / clip / scissor / fog / clears */
    {0x0A00, 4096u << 16}, {0x0A04, 4096u << 16},
    {0x0A20, 0x45000000u}, {0x0A24, 0x45000000u}, {0x0A28, 0x3F000000u}, {0x0A2C, 0},  /* offset 2048,2048,.5,0 */
    {0x0A30, 0x45000000u}, {0x0A34, 0x45000000u}, {0x0A38, 0x3F000000u}, {0x0A3C, 0},  /* scale  2048,2048,.5,0 */
    {0x0394, 0}, {0x0398, 0x3F800000u},
    {0x08C0, 4096u << 16}, {0x08C4, 4096u << 16},
    {0x08CC, 0x800}, {0x08D0, 0}, {0x08D4, 0},
    {0x1D90, 0}, {0x1D8C, 0xFFFFFF00u},
    /* depth */
    {0x0A74, 0}, {0x0A6C, 0x201}, {0x0A70, 1},
    {0x0380, 0}, {0x0384, 0}, {0x0388, 0x3F800000u},
    {0x0A60, 0}, {0x0A64, 0}, {0x0A68, 0}, {0x0A78, 0}, {0x0A7C, 0},
    {0x1D78, 1},
    /* blend / logic / colour mask */
    {0x0310, 0}, {0x036C, 0}, {0x0314, 0x00010001u}, {0x0318, 0},
    {0x0320, 0x80068006u}, {0x031C, 0}, {0x037C, 0},
    {0x0374, 0}, {0x0378, 0x1503},
    {0x0324, 0x01010101u}, {0x0370, 0},
    /* stencil */
    {0x0328, 0}, {0x0348, 0},
    {0x032C, 0xFF}, {0x034C, 0xFF},
    {0x0330, 0x207}, {0x0350, 0x207},
    {0x0334, 0}, {0x0354, 0},
    {0x0338, 0xFF}, {0x0358, 0xFF},
    {0x033C, 0x1E00}, {0x0340, 0x1E00}, {0x0344, 0x1E00},
    {0x035C, 0x1E00}, {0x0360, 0x1E00}, {0x0364, 0x1E00},
    /* raster */
    {0x183C, 0}, {0x1830, 0x405}, {0x1834, 0x901},
    {0x1828, 0x1B02}, {0x182C, 0x1B02}, {0x0368, 0x1D01},
    /* alpha test */
    {0x0304, 0}, {0x0308, 0x207}, {0x030C, 0},
    /* vertex input / program interface */
    {0x1738, 0}, {0x173C, 0}, {0x1FC0, 0},
    {0x1DAC, 0}, {0x1DB0, 0xFFFFFFFFu},
    {0x1FEC, 0}, {0x1D88, 0x1000},
    {0x142C, 0}, {0x1FF0, 0xFFFF}, {0x1FF4, 0x3FFFFF},
    {0x1478, 0}, {0x1FF8, 0},
};

/* Per-unit registers, emitted by loop (see rsx_vkb_emit_reset_image). */
#define RSX_VKB_RESET_TEXTURES        16u   /* 0x1A00 + 32*i */
#define RSX_VKB_RESET_VERTEX_TEXTURES  4u   /* 0x0900 + 32*i */
#define RSX_VKB_RESET_VERTEX_ATTRIBS  16u
#define RSX_VKB_RESET_TEXCOORD_UNITS  10u

typedef void (*rsx_vkb_emit_fn)(void* user, uint32_t method, uint32_t value);

static inline void rsx_vkb_emit_reset_image(rsx_vkb_emit_fn emit, void* user)
{
    for (uint32_t i = 0; i < sizeof rsx_vkb_reset_image / sizeof rsx_vkb_reset_image[0]; i++)
        emit(user, rsx_vkb_reset_image[i].method, rsx_vkb_reset_image[i].value);
    for (uint32_t i = 0; i < RSX_VKB_RESET_TEXTURES; i++) {
        const uint32_t b = 0x1A00u + 32u * i;
        emit(user, b + 0x08, 0x30101u);     /* ADDRESS  */
        emit(user, b + 0x0C, 0x60000u);     /* CONTROL0 */
        emit(user, b + 0x14, 0x2052000u);   /* FILTER   */
        emit(user, b + 0x1C, 0);            /* BORDER_COLOR */
    }
    for (uint32_t i = 0; i < RSX_VKB_RESET_VERTEX_TEXTURES; i++) {
        const uint32_t b = 0x0900u + 32u * i;
        emit(user, b + 0x08, 0x101u);
        emit(user, b + 0x0C, 0x60000u);
        emit(user, b + 0x14, 0);
        emit(user, b + 0x1C, 0);
    }
    for (uint32_t i = 0; i < RSX_VKB_RESET_VERTEX_ATTRIBS; i++) {
        emit(user, 0x1740u + 4u * i, 2u);   /* FORMAT: float, size 0 (disabled), stride 0, freq 0 */
        emit(user, 0x1680u + 4u * i, 0u);   /* OFFSET */
    }
    for (uint32_t i = 0; i < RSX_VKB_RESET_TEXCOORD_UNITS; i++)
        emit(user, 0x0B40u + 4u * i, 0u);
}
#endif
