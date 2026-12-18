/* Probe: does the patched rsx_process_method route NV4097_SET_SHADER_PACKER
 * (0x1FEC) to shader_packer, or into the 64-word transform-constant window
 * (0x1F00..0x1FFF) that precedes it in the decoder? Hardware's window is
 * 32 words (0x1F00..0x1F7C), as upstream rsx_dispatch.c models it. */
#include "rsx_commands.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void vm_write32(uint32_t ea, uint32_t v) { (void)ea; (void)v; abort(); }
int main(void)
{
    static rsx_state st; rsx_state_init(&st); rsx_state_reset(&st);
    rsx_process_method(&st, NV4097_SET_TRANSFORM_CONSTANT_LOAD, 12);
    for (u32 i = 0; i < 32; i++)
        rsx_process_method(&st, NV4097_SET_TRANSFORM_CONSTANT + i * 4, 0x3F800000u + i);
    for (u32 i = 0; i < 32; i++) {
        u32 raw; memcpy(&raw, &st.vertex_constants[12 + i / 4][i % 4], 4);
        if (raw != 0x3F800000u + i) return 1;
    }
    if (st.transform_constant_load != 12) return 2;
    /* Reissuing the same method does not auto-advance LOAD. */
    rsx_process_method(&st, NV4097_SET_TRANSFORM_CONSTANT, 0x40000000);
    u32 raw; memcpy(&raw, &st.vertex_constants[12][0], 4);
    if (raw != 0x40000000) return 3;
    float before[RSX_MAX_VERTEX_CONSTANTS][4];
    memcpy(before, st.vertex_constants, sizeof before);
    rsx_process_method(&st, NV4097_SET_SHADER_PACKER, 1);
    if (st.shader_packer != 1 || memcmp(before, st.vertex_constants, sizeof before)) return 4;
    rsx_process_method(&st, NV4097_SET_SHADER_PACKER, 0);
    if (st.shader_packer || memcmp(before, st.vertex_constants, sizeof before)) return 5;
    puts("shader packer: PASS (32 lanes, LOAD unchanged, no constant clobber)");
    return 0;
}
