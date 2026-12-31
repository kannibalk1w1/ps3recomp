/*
 * rsx_gcm_tap -- optional host-registered observer of the GCM FIFO walker.
 *
 * Lets a renderer that keeps its own RSX register file (e.g. the shared
 * register-file draw engine with a Vulkan backend) follow the PATCHED walker
 * without owning the FIFO: cellGcmSys still decides GET/PUT, jumps, labels,
 * references, interrupts and flip tickets. With no tap registered (the
 * Windows D3D12 host never registers one) every call site is a NULL check.
 *
 * complete_prefix runs AFTER the D3D12 backend's completion at the same edge
 * and with the same contract: nonzero means "not complete, do not publish".
 */
#ifndef PS3RECOMP_RSX_GCM_TAP_H
#define PS3RECOMP_RSX_GCM_TAP_H
#include "ps3emu/ps3types.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct rsx_gcm_tap {
    /* Every NV4097 method, after rsx_process_method, in walker order. */
    void (*method)(u32 subch, u32 method, u32 arg);
    /* 0xFEAD flip word: the walker just ran rsx_state_reset. */
    void (*context_reset)(void);
    void (*display_buffer)(u32 id, u32 offset, u32 pitch, u32 width, u32 height);
    /* CPU transfer endpoints (NV0039 / NV3089). location: 0 LOCAL, 1 MAIN.
     * guest_read before the CPU reads, guest_wrote after the CPU wrote. */
    void (*guest_read)(u32 location, u32 offset, u32 pitch, u32 row_bytes, u32 rows);
    void (*guest_wrote)(u32 location, u32 offset, u32 pitch, u32 row_bytes, u32 rows);
    /* reason: RsxD3D12CompletionReason value (rsx_d3d12_backend.h). */
    int  (*complete_prefix)(u32 reason);
    /* State/transfer the observer cannot mirror; latch failure before any
     * future completion. 1: NV0039, 2: NV3089, 3: bound tile, 4: unknown object. */
    void (*unsupported)(u32 reason);
    void (*tile)(u32 index, u32 location, u32 offset, u32 size, u32 pitch,
                 u32 compression, u32 bank, u32 bound);
    /* Optional: an exact 1:1 copy of w x h 32-bit A8R8G8B8 pixels (NV3089
     * SRCCOPY, unit scale) offered before the CPU copy. Nonzero: the observer
     * did it on the GPU, so the CPU copy and both guest_read/guest_wrote are
     * skipped (guest memory at the destination is not written). */
    int  (*gpu_copy)(u32 src_location, u32 src_offset, u32 src_pitch,
                     u32 dst_location, u32 dst_offset, u32 dst_pitch, u32 w, u32 h);
    /* Optional: n words of SET_TRANSFORM_CONSTANT from register `word` (0..31)
     * on, as they lie in guest memory. Called in place of `method` and of
     * rsx_process_method: for a host whose renderer is the observer. Nearly
     * half of a busy frame's methods are these. */
    void (*constants)(u32 word, const void* be, u32 n);
} rsx_gcm_tap;
/* Register before guest execution starts; NULL unregisters. */
void rsx_gcm_set_tap(const rsx_gcm_tap* tap);
#ifdef __cplusplus
}
#endif
#endif
