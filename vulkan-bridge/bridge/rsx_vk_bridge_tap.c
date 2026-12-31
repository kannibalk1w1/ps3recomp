/* Adapts rsx_vk_bridge to the runtime-tap patch's rsx_gcm_tap table.
 * Compiled with the tapped runtime's include path (libs/video). */
#include "rsx_vk_bridge.h"
#include "rsx_gcm_tap.h"

static void tap_method(u32 subch, u32 m, u32 v) { rsx_vkb_method(subch, m, v); }
static void tap_constants(u32 word, const void* be, u32 n) { rsx_vkb_constants(word, be, n); }
static void tap_reset(void) { rsx_vkb_context_reset(); }
static void tap_display(u32 id, u32 off, u32 pitch, u32 w, u32 h) { rsx_vkb_display_buffer(id, off, pitch, w, h); }
static void tap_read(u32 l, u32 o, u32 p, u32 rb, u32 r) { rsx_vkb_guest_read(l, o, p, rb, r); }
static void tap_wrote(u32 l, u32 o, u32 p, u32 rb, u32 r) { rsx_vkb_guest_wrote(l, o, p, rb, r); }
static int  tap_prefix(u32 reason) { return rsx_vkb_complete_prefix(reason); }
static int  tap_gpu_copy(u32 sl, u32 so, u32 sp, u32 dl, u32 dof, u32 dp, u32 w, u32 h)
{ return rsx_vkb_gpu_copy(sl, so, sp, dl, dof, dp, w, h); }

static const rsx_gcm_tap s_tap = {
    tap_method, tap_reset, tap_display, tap_read, tap_wrote, tap_prefix,
    rsx_vkb_unsupported_transfer,
    rsx_vkb_tile,
    tap_gpu_copy,
    tap_constants,
};
const void* rsx_vkb_gcm_tap(void) { return &s_tap; }
