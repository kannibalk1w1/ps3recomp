/*
 * rsx_vk_bridge -- staged adapter between the Tokyo-Jungle-patched ps3recomp
 * runtime (d7fff845 + PR patch + runtime-port.patch) and the upstream
 * (e85647a) shared RSX draw engine with its Vulkan backend, linked in as one
 * isolated, symbol-localised object (experiments/graphics/bundle).
 *
 * The patched runtime keeps ownership of the FIFO: GET/PUT, jumps/calls,
 * semaphores, labels, references, user interrupts and flip tickets are all
 * still decided by the patched cellGcmSys. The bridge only *observes* the
 * NV4097 method stream, display-buffer registrations, CPU blits and flip
 * presentation, and it is told when the FIFO is about to publish GPU
 * completion (reference / label / interrupt), so it can make the guest
 * memory it owns coherent first.
 *
 * Nothing here is a game frame. A frame is only as correct as the upstream
 * engine's coverage of the state the title uses; every path the bridge knows
 * it does not cover is counted (rsx_vkb_stats) and, in strict mode, turns
 * into a hard failure of the prefix completion instead of a silent drop.
 */
#ifndef RSX_VK_BRIDGE_H
#define RSX_VK_BRIDGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct rsx_vkb_stats {
    uint64_t gpu_owned_depth_completions; /* development profile: real GPU wait, no raw depth materialization */
    /* methods */
    uint64_t nv4097_methods;        /* forwarded to the engine */
    uint64_t draws_issued;          /* DRAW_ARRAYS/DRAW_INDEX_ARRAY/INLINE_ARRAY batches seen */
    uint64_t flips;
    /* coherence */
    uint64_t prefix_completions;
    uint64_t main_writebacks;       /* MAIN colour rectangles copied to guest memory */
    uint64_t local_writebacks;      /* proven linear A8R8G8B8 LOCAL rectangles */
    uint64_t depth_clear_writebacks; /* real depth readback of bounded full zero-stencil clears */
    uint64_t local_tile_configs;    /* uncompressed LOCAL tiles: transparent RSX client layout */
    uint64_t unsupported_transfer;  /* PR exact-blit snapshot/ownership unsupported */
    uint64_t blit_reads, blit_writes;
    /* explicit gaps: none of these may be read as "handled" */
    uint64_t unsupported_local_writeback; /* dirty LOCAL target at a completion edge: NOT written back */
    uint64_t unsupported_zeta_writeback;  /* dirty depth target at a completion edge: NOT written back */
    uint64_t unsupported_unaligned_wrote; /* CPU write span not word-aligned: not pushed to engine surfaces */
    uint64_t unsupported_subword_target;  /* dirty colour target narrower than 32-bit rows at an edge */
    /* issued draw groups minus those the engine ran with the GUEST's programs,
     * last presented frame: covers draws upstream drops AND draws it silently
     * substitutes with a built-in pipeline (unfetchable/untranslatable FP). */
    uint64_t dropped_draws_last_frame;
    uint64_t dropped_draws_total;
    uint64_t strict_failures;
} rsx_vkb_stats;

/* Guest-memory reader used by the engine for vertex/index/program/texture
 * fetches. Default: patched cellGcmResolveLocatedChecked + vm_base, bounded
 * by ppu_vm_size. Tests may install their own. */
typedef const uint8_t* (*rsx_vkb_guest_ptr_fn)(void* user, uint32_t location,
                                               uint32_t offset, uint32_t min_bytes);

/* Create the Vulkan device + engine (headless unless the upstream backend
 * opens an SDL window, see PS3RECOMP_VK_* knobs). Returns 0 on success.
 * Fails (nonzero) instead of falling back to upstream's legacy rsx_state
 * vtable path: that path would need the patched rsx_backend ABI. */
int  rsx_vkb_init(uint32_t width, uint32_t height, const char* title);
typedef enum rsx_vkb_policy {
    RSX_VKB_POLICY_STRICT = 0,
    RSX_VKB_POLICY_DEVELOPMENT_GPU_DEPTH = 1,
} rsx_vkb_policy;
/* Before init only. Explicit development profile retains GPU depth, reports
 * compatibility gaps and permits diagnosis; it is not a compression decoder.
 * PS3RECOMP_VKB_POLICY=strict|development-gpu-depth selects it at first init. */
int rsx_vkb_set_policy(rsx_vkb_policy policy);
void rsx_vkb_shutdown(void);
int  rsx_vkb_active(void);
/* 0: continue; nonzero: window close requested or bridge inactive. */
int  rsx_vkb_pump_messages(void);
void rsx_vkb_set_guest_reader(rsx_vkb_guest_ptr_fn fn, void* user);
void rsx_vkb_set_strict(int strict);

/* ---- feed (applied video tap, exported as experiments/graphics/patches) -- */
/* One NV4097 method in the order the patched walker executes it. Must be
 * called for exactly the methods rsx_process_method sees, including the
 * flip-time ZSTENCIL reset write. */
void rsx_vkb_constants(uint32_t word, const void* be, uint32_t n);   /* transform constants, big-endian, many at once */
void rsx_vkb_method(uint32_t subch, uint32_t method, uint32_t arg);
/* The patched walker's 0xFEAD flip word runs gcm_fifo_context_reset ->
 * rsx_state_reset. Call this at the same point: the engine keeps its own
 * register file, and upstream would only reset ZSTENCIL_CLEAR_VALUE. */
void rsx_vkb_context_reset(void);
void rsx_vkb_display_buffer(uint32_t id, uint32_t offset, uint32_t pitch,
                            uint32_t width, uint32_t height);
/* CPU-side transfer (NV3089 scaled blit / NV0039 copy) about to read guest
 * bytes, and having written guest bytes. location: 0 LOCAL, 1 MAIN. A span is
 * rows x row_bytes at offset with pitch. Strict mode records the unsupported
 * exact-blit snapshot/ownership protocol and blocks completion. Diagnostic
 * non-strict mode may copy whole-word spans; unaligned writes are never pushed
 * because they could overwrite neighbouring GPU-owned bytes. */
void rsx_vkb_guest_read(uint32_t location, uint32_t offset, uint32_t pitch,
                        uint32_t row_bytes, uint32_t rows);
void rsx_vkb_guest_wrote(uint32_t location, uint32_t offset, uint32_t pitch,
                         uint32_t row_bytes, uint32_t rows);
/* An exact 1:1 A8R8G8B8 copy between two colour surfaces, done on the GPU
 * (development policy only). Nonzero: done; the caller skips its CPU copy. */
int  rsx_vkb_gpu_copy(uint32_t src_location, uint32_t src_offset, uint32_t src_pitch,
                      uint32_t dst_location, uint32_t dst_offset, uint32_t dst_pitch,
                      uint32_t w, uint32_t h);
void rsx_vkb_unsupported_transfer(uint32_t reason);
void rsx_vkb_tile(uint32_t index, uint32_t location, uint32_t offset, uint32_t size,
                 uint32_t pitch, uint32_t compression, uint32_t bank, uint32_t bound);
/* Completion publication: submit, wait and copy proven linear A8R8G8B8
 * LOCAL/MAIN colours and bounded full zero-stencil depth clears to guest.
 * Strict errors latch until shutdown/reinit. General depth/stencil, MAIN
 * tiling, compression and PR exact-blit snapshots remain unsupported.
 * 0: complete; -1: inactive or strict fault (caller must not publish). */
int  rsx_vkb_complete_prefix(uint32_t reason);
/* Complete the prefix and present the exact registered scanout named by the
 * flip ticket. Missing/mismatched buffers never fall back to current target
 * in strict mode. The host completes that ticket only on return 0. */
int  rsx_vkb_present_buffer(uint32_t buffer_id);

/* The rsx_gcm_tap (runtime-tap patch) table that routes the patched walker
 * into this bridge: pass to rsx_gcm_set_tap(). Defined in rsx_vk_bridge_tap.c. */
const void* rsx_vkb_gcm_tap(void);

/* ---- host settings, from any thread; applied by the renderer at the next flip */
/* An opaque RGBA8 picture of w x h guest pixels at x, y over the frame (copied).
 * NULL hides it. */
void rsx_vkb_overlay(const void* rgba, uint32_t w, uint32_t h, uint32_t x, uint32_t y);
/* Render scale 1 to 4 and post-process anti-aliasing, changed while running. */
void rsx_vkb_request_quality(uint32_t scale, int fxaa);
/* FSR 1 for the world when the window is larger than the render scale. */
void rsx_vkb_request_fsr(int on);
/* Fill a window that is not 16:9. The host must then widen the game's camera by
 * rsx_vkb_shape(): the shown frame's width over height, divided by 16/9 (1: as
 * the game has it, also while a frame without 3D is shown; below 1 the frame
 * is taller). */
void rsx_vkb_request_wide(int on);
/* Tokyo Jungle's HUD: at the screen's edges, and its size in percent (50-100). */
void rsx_vkb_request_hud(int edges, int percent);
void rsx_vkb_request_ui_hidden(int on);            /* leave out everything flat, for a photo */
void rsx_vkb_request_hud_away(int permille);      /* the same parts: 0 = in place, 1000 = slid off the screen */
float rsx_vkb_shape(void);
/* 1: keep the guest's shape, black at the sides, for a screen whose 3D is laid
 * out to fit its flat pictures (rsx_vkb_shape() is 1 meanwhile). */
void rsx_vkb_hold_shape(int on);
/* Flips over the last half second, per second. */
float rsx_vkb_fps(void);

/* ---- observation ------------------------------------------------------- */
void     rsx_vkb_get_stats(rsx_vkb_stats* out);
uint32_t rsx_vkb_readback_center(void);   /* 0xFFRRGGBB of the last present, 0 if none */
uint32_t rsx_vkb_guest_draws(void);       /* draws the engine executed with guest programs */
int      rsx_vkb_guest_programs(void);    /* 1: HLSL->SPIR-V guest programs available+enabled */

#ifdef __cplusplus
}
#endif
#endif
