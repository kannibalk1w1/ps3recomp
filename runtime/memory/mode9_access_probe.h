/* Opt-in terminating diagnostic. No decoder, byte writes or completion policy.
 * Enable in an isolated build with PS3RECOMP_MODE9_ACCESS_PROBE and supply an
 * absolute TJ_MODE9_ACCESS_PROBE binary event path. All fields are host u64. */
#ifndef PS3RECOMP_MODE9_ACCESS_PROBE_H
#define PS3RECOMP_MODE9_ACCESS_PROBE_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct mode9_probe_event {
    uint64_t magic, version, event, sequence, monotonic_ns;
    uint64_t pid, host_tid, host_pc, ea, size, operation, signal_number, signal_code;
    uint64_t generation, index, location, offset, allocation_size, pitch;
    uint64_t compression, base, bank, bound;
    uint64_t ppu_thread, ppu_cia, ppu_lr;
    uint64_t spu_image, spu_pc, spu_lsa, spu_cmd, flags;
} mode9_probe_event;
enum { MODE9_EVENT_ARM = 1, MODE9_EVENT_ACCESS = 2,
       MODE9_EVENT_INVALIDATE = 3, MODE9_EVENT_RESET = 4,
       MODE9_EVENT_SETUP_ERROR = 5, MODE9_EVENT_END = 6,
       MODE9_EVENT_UNSUPPORTED = 7 };
enum { MODE9_OP_UNKNOWN = 0, MODE9_OP_READ = 1, MODE9_OP_WRITE = 2,
       MODE9_OP_KERNEL_READ = 3, MODE9_OP_KERNEL_WRITE = 4, MODE9_OP_MAPPING = 5 };
#ifdef PS3RECOMP_MODE9_ACCESS_PROBE
extern uint32_t mode9_access_probe_armed;
void mode9_access_probe_tile(uint32_t index, uint32_t location, uint32_t offset,
    uint32_t size, uint32_t pitch, uint32_t compression, uint32_t base,
    uint32_t bank, uint32_t bound);
void mode9_access_probe_reset(void);
/* Returns only when unarmed. Armed END is a nonreturning diagnostic exit85:
 * no later exit callbacks/guest work may run behind a clean END marker. */
void mode9_access_probe_finish(void);
/* Descriptor readiness only; no universal consumer-coverage certificate.
 * Returns 1 after full protection and before terminal capture, otherwise 0.
 * Immutable fields: generation, index/location/offset/allocation_size/pitch/
 * compression/base/bank/bound. No new guard, epoch or byte representation. */
int mode9_access_probe_snapshot(mode9_probe_event* out);
/* Nonreturning unsupported GPU/interface edge. Event=7, operation=0,
 * signal_number=0, signal_code=caller-defined reason, current epoch retained.
 * A missing active guard exits with status91 instead of silently returning. */
void mode9_access_probe_unsupported(uint32_t reason, uint64_t ea, uint64_t size,
                                  uintptr_t host_pc) __attribute__((noreturn));
void mode9_access_probe_check(uint64_t ea, uint64_t size, uint32_t operation,
    uintptr_t host_pc, int32_t image, uint32_t spu_pc, uint32_t lsa, uint32_t cmd);
void mode9_access_probe_host(const void* pointer, uint64_t size,
                            uint32_t operation, uintptr_t host_pc);
/* Supplied by ppu_loader only. It performs plain TLS/context loads and is
 * deliberately safe to call from the terminating signal recorder. */
void mode9_access_probe_ppu_snapshot(uint64_t* tid, uint64_t* cia, uint64_t* lr);
#define MODE9_PROBE_ACTIVE() (__atomic_load_n(&mode9_access_probe_armed, __ATOMIC_ACQUIRE) != 0)
#endif
#ifdef __cplusplus
}
#endif
#endif
