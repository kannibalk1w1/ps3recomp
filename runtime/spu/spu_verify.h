/* Record/replay check of fused SPU images (tools/fuse_spu_blocks.py) against
 * the lifted originals. Only in PS3RECOMP_SPU_VERIFY builds.
 *
 * TJ_SPU_VERIFY=<n>: for every n-th SPURS job, run the fused code for real and
 * log every channel read, channel write and the local store around each DMA
 * command. Then run the original on a copy of the starting context against
 * that log. Any difference in the channel sequence, in local store at a DMA
 * command, or in the final local store is reported on stderr. */
#ifndef SPU_VERIFY_H
#define SPU_VERIFY_H
#include "spu_context.h"
enum { SPU_VERIFY_WRCH, SPU_VERIFY_RDCH, SPU_VERIFY_RCHCNT };
typedef struct spu_verify_event { int kind; uint32_t channel; u128 value; uint8_t *before, *after; } spu_verify_event;
typedef struct spu_verify_log {
    spu_verify_event* ev;
    int n, cap, pos, replay, failed;
    int image;
    uint32_t job;
    spu_context* ctx;
} spu_verify_log;
extern SPU_THREAD_LOCAL spu_verify_log* g_spu_verify;
/* Returns 0 when the write is fully handled (replay). */
int  spu_verify_enter_wrch(spu_context* ctx, uint32_t channel, u128 value);
int  spu_verify_replay_read(int kind, uint32_t channel, u128* out);
void spu_verify_record_read(int kind, uint32_t channel, u128 v);
void spu_verify_run(void (*entry)(spu_context*), spu_context* ctx, uint32_t job);
#endif
