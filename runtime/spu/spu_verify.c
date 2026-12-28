/* See spu_verify.h. Empty unless PS3RECOMP_SPU_VERIFY is defined. */
#ifdef PS3RECOMP_SPU_VERIFY
#include "spu_verify.h"
#include <stdatomic.h>

int spu_run_with_halt(void (*)(spu_context*), spu_context*);
void (*spu_lookup(uint32_t addr, int image_id))(spu_context*);
void spu_halt(spu_context* ctx);
void spu_wrch(spu_context* ctx, uint32_t channel, u128 value);
SPU_THREAD_LOCAL spu_verify_log* g_spu_verify;
static atomic_ulong s_jobs, s_checked[32], s_bad[32], s_reports;

static uint8_t* ls_copy(const spu_context* ctx)
{
    uint8_t* p = malloc(SPU_LS_SIZE);
    memcpy(p, ctx->ls, SPU_LS_SIZE);
    return p;
}
static void ls_diff(const char* what, const uint8_t* fused, const uint8_t* orig)
{
    int shown = 0;
    for (unsigned a = 0; a < SPU_LS_SIZE && shown < 6; a += 16)
        if (memcmp(fused + a, orig + a, 16)) {
            fprintf(stderr, "[spu-verify]   %s LS %05X fused", what, a);
            for (int i = 0; i < 16; i++) fprintf(stderr, "%s%02X", i % 4 ? "" : " ", fused[a + i]);
            fprintf(stderr, " original");
            for (int i = 0; i < 16; i++) fprintf(stderr, "%s%02X", i % 4 ? "" : " ", orig[a + i]);
            fputc('\n', stderr);
            shown++;
        }
}
static int report(spu_verify_log* v, const char* why)
{
    v->failed = 1;
    if (atomic_fetch_add(&s_reports, 1) > 60) return 0;
    fprintf(stderr, "[spu-verify] MISMATCH image=%d job=%08X event %d/%d: %s\n", v->image, v->job, v->pos, v->n, why);
    return 1;
}
static spu_verify_event* push(spu_verify_log* v)
{
    if (v->n == v->cap) { v->cap = v->cap ? v->cap * 2 : 256; v->ev = realloc(v->ev, (size_t)v->cap * sizeof *v->ev); }
    memset(&v->ev[v->n], 0, sizeof *v->ev);
    return &v->ev[v->n++];
}
int spu_verify_enter_wrch(spu_context* ctx, uint32_t channel, u128 value)
{
    spu_verify_log* v = g_spu_verify;
    if (!v->replay) {
        spu_verify_event* e = push(v);
        e->kind = SPU_VERIFY_WRCH; e->channel = channel; e->value = value;
        if (channel == MFC_Cmd) {
            e->before = ls_copy(ctx);
            /* run the command now, then snapshot: a later LS store must not leak in */
            const int at = v->n - 1;
            g_spu_verify = NULL;
            spu_wrch(ctx, channel, value);
            g_spu_verify = v;
            v->ev[at].after = ls_copy(ctx);
            return 0;
        }
        return 1;
    }
    spu_verify_event* e = v->pos < v->n ? &v->ev[v->pos] : NULL;
    if (!e || e->kind != SPU_VERIFY_WRCH || e->channel != channel || memcmp(&e->value, &value, 16)) {
        if (report(v, "channel write"))
            fprintf(stderr, "[spu-verify]   original ch%u=%08X, fused kind %d ch%u=%08X\n", channel, value._u32[0],
                    e ? e->kind : -1, e ? e->channel : 0, e ? e->value._u32[0] : 0);
        spu_halt(ctx);
        return 0;
    }
    v->pos++;
    if (e->before) {
        if (memcmp(e->before, ctx->ls, SPU_LS_SIZE)) {
            if (report(v, "local store at DMA command")) ls_diff("before", e->before, ctx->ls);
            spu_halt(ctx);
        }
        memcpy(ctx->ls, e->after, SPU_LS_SIZE);
    }
    return 0;
}
int spu_verify_replay_read(int kind, uint32_t channel, u128* out)
{
    spu_verify_log* v = g_spu_verify;
    if (!v->replay) return 0;
    spu_verify_event* e = v->pos < v->n ? &v->ev[v->pos] : NULL;
    if (!e || e->kind != kind || e->channel != channel) {
        report(v, "channel read");
        spu_halt(v->ctx);
        memset(out, 0, sizeof *out);
        return 1;
    }
    v->pos++;
    *out = e->value;
    return 1;
}
void spu_verify_record_read(int kind, uint32_t channel, u128 value)
{
    spu_verify_event* e = push(g_spu_verify);
    e->kind = kind; e->channel = channel; e->value = value;
}
void spu_verify_run(void (*entry)(spu_context*), spu_context* ctx, uint32_t job)
{
    static atomic_int every = -1;
    int n = atomic_load(&every);
    if (n < 0) { const char* e = getenv("TJ_SPU_VERIFY"); n = e ? atoi(e) : 0; atomic_store(&every, n); }
    const unsigned long k = atomic_fetch_add(&s_jobs, 1);
    if (n <= 0 || k % (unsigned)n) { spu_run_with_halt(entry, ctx); return; }

    spu_context* copy = aligned_alloc(64, (sizeof *copy + 63) & ~(size_t)63);
    memcpy(copy, ctx, sizeof *copy);
    const int image = ctx->image_id;
    spu_verify_log v = { .image = image, .job = job, .ctx = ctx };
    g_spu_verify = &v;
    spu_run_with_halt(entry, ctx);
    v.replay = 1;
    v.ctx = copy;
    spu_run_with_halt(spu_lookup(0, image), copy);
    if (!v.failed && v.pos != v.n) report(&v, "original stopped early");
    if (!v.failed && memcmp(ctx->ls, copy->ls, SPU_LS_SIZE) && report(&v, "final local store")) ls_diff("final", ctx->ls, copy->ls);
    if (!v.failed && (ctx->status != copy->status || ctx->stop_code != copy->stop_code || ctx->pc != copy->pc))
        report(&v, "final status");
    if (!v.failed && memcmp(ctx->gpr, copy->gpr, sizeof ctx->gpr)) {
        for (int r = 0; r < 128; r++)
            if (memcmp(&ctx->gpr[r], &copy->gpr[r], 16)) {
                char why[96];
                snprintf(why, sizeof why, "final r%d fused %08X original %08X", r, ctx->gpr[r]._u32[0], copy->gpr[r]._u32[0]);
                report(&v, why);
                break;
            }
    }
    g_spu_verify = NULL;
    for (int i = 0; i < v.n; i++) { free(v.ev[i].before); free(v.ev[i].after); }
    free(v.ev);
    free(copy);
    atomic_fetch_add(&s_checked[image & 31], 1);
    if (v.failed) atomic_fetch_add(&s_bad[image & 31], 1);
    static atomic_ulong done;
    if ((atomic_fetch_add(&done, 1) + 1) % 2000 == 0) {
        char line[1024]; int p = snprintf(line, sizeof line, "[spu-verify] checked/bad per image:");
        for (int i = 0; i < 32; i++) if (s_checked[i]) p += snprintf(line + p, sizeof line - (size_t)p, " %d:%lu/%lu", i, s_checked[i], s_bad[i]);
        fprintf(stderr, "%s\n", line);
    }
}
#endif
