/* Differential test: spu_helpers_simd.h (sv_*) against spu_helpers.h (spu_*).
 * clang -O2 -march=x86-64-v3 -ffp-contract=off -I.. test_spu_helpers_simd.c -lm */
#include "../spu_helpers_simd.h"
static uint64_t s = 88172645463325252ull;
static uint32_t rnd(void) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return (uint32_t)(s >> 16); }
static u128 val(void)
{
    static const uint32_t sp[] = { 0, 0x80000000u, 1, 0xFFFFFFFFu, 0x7F800000u, 0xFF800000u, 0x7F7FFFFFu,
        0x3F800000u, 0xBF800000u, 0x7FC00000u, 0x00800000u, 0x007FFFFFu, 0x4F000000u, 0xCF000000u, 0x4F800000u,
        0x7FFFFFFFu, 0x00010203u, 0x10111213u, 0x80808080u, 0xC0C0C0C0u, 0xE0E0E0E0u, 0xFFFF0000u, 0x0000FFFFu };
    u128 r; const uint32_t mode = rnd() % 5;
    for (int i = 0; i < 4; i++) switch (mode) {
        case 0: r._u32[i] = rnd(); break;
        case 1: r._u32[i] = sp[rnd() % (sizeof sp / 4)]; break;
        case 2: r._f32[i] = (float)((int)rnd() % 100000) / 128.0f; break;
        case 3: r._u32[i] = rnd() % 64; break;
        default: r._u32[i] = (rnd() & 3) ? rnd() : sp[rnd() % (sizeof sp / 4)];
    }
    return r;
}
static int bad;
static void chk(const char* n, u128 x, u128 y, u128 a, u128 b, u128 c, int im)
{
    if (!memcmp(&x, &y, 16)) return;
    if (bad++ < 40) {
        printf("FAIL %s imm=%d\n", n, im);
        const u128 v[5] = { a, b, c, x, y };
        for (int i = 0; i < 5; i++) printf("   %c %08X %08X %08X %08X\n", "abcWG"[i], v[i]._u32[0], v[i]._u32[1], v[i]._u32[2], v[i]._u32[3]);
    }
}
#define T1(n) chk(#n, spu_##n(a), sv_to(sv_##n(A)), a, b, c, 0);
#define T2(n) chk(#n, spu_##n(a, b), sv_to(sv_##n(A, B)), a, b, c, 0);
#define T3(n) chk(#n, spu_##n(a, b, c), sv_to(sv_##n(A, B, C)), a, b, c, 0);
#define TI(n) chk(#n, spu_##n(a, im), sv_to(sv_##n(A, im)), a, b, c, im);
#define TK(n) chk(#n, spu_##n(im), sv_to(sv_##n(im)), a, b, c, im);
/* a NaN result may differ only in payload between compilers' operand orders */
int main(void)
{
    static spu_context ctx;
    for (long k = 0; k < 4000000; k++) {
        const u128 a = val(), b = val(), c = val();
        const sv A = sv_from(a), B = sv_from(b), C = sv_from(c);
        int im = (int)(rnd() % 1024) - 512;
        T2(a) T2(sf) T2(ah) T2(sfh) T3(addx) T3(sfx) T2(cg) T2(bg) T3(cgx) T3(bgx)
        TI(ai) TI(ahi) TI(sfi) TI(sfhi)
        T2(mpy) T3(mpya) TI(mpyi) T2(mpyu) TI(mpyui) T2(mpyh) T2(mpyhh) T2(mpyhhu) T3(mpyhha) T3(mpyhhau) T2(mpys)
        T2(and) T2(or) T2(xor) T2(nand) T2(nor) T2(eqv) T2(andc) T2(orc) T3(selb) T3(shufb)
        TI(andi) TI(ori) TI(xori) TI(andhi) TI(orhi) TI(xorhi) TI(andbi) TI(orbi) TI(xorbi)
        T2(ceq) T2(ceqh) T2(ceqb) T2(cgt) T2(cgth) T2(cgtb) T2(clgt) T2(clgth) T2(clgtb)
        TI(ceqi) TI(ceqhi) TI(ceqbi) TI(cgti) TI(cgthi) TI(cgtbi) TI(clgti) TI(clgthi) TI(clgtbi)
        TI(shli) TI(shlhi) TI(roti) TI(rothi) TI(rotmi) TI(rotmai) TI(rotmhi) TI(rothmi) TI(rotmahi)
        T2(shl) T2(rotm) T2(rotma) T2(rot) T2(shlh) T2(roth) T2(rothm) T2(rothma)
        TI(shlqbii) T2(shlqbi) TI(rotqbii) T2(rotqbi) TI(rotqmbii) T2(rotqmbi)
        TI(shlqbyi) TI(rotqbyi) TI(rotqmbyi) T2(shlqby) T2(rotqby) T2(rotqmby) T2(shlqbybi) T2(rotqbybi) T2(rotqmbybi)
        TI(cbd) TI(chd) TI(cwd) TI(cdd) T2(cbx) T2(chx) T2(cwx) T2(cdx)
        T1(xsbh) T1(xshw) T1(xswd) T1(orx) T1(gb) T1(gbh) T1(gbb) T1(fsm) T1(fsmh) T1(fsmb) T1(cntb) T1(clz)
        T2(sumb) T2(absdb) T2(avgb) T1(frest) T1(frsqest) T2(fi)
        TK(il) TK(ila) TK(ilh) TK(ilhu) TK(fsmbi) TI(iohl) TK(link) TK(pref_u32)
        T2(fceq) T2(fcgt) T2(fcmeq) T2(fcmgt) TI(csflt) TI(cuflt) TI(cflts) TI(cfltu)
        T2(fm) T3(fma) T3(fms) T3(fnms)
        /* fa/fs may return NaN; compare those by NaN-ness */
        { u128 w = spu_fa(a, b), g = sv_to(sv_fa(A, B)); for (int i = 0; i < 4; i++) if (isnan(w._f32[i]) && isnan(g._f32[i])) g._u32[i] = w._u32[i]; chk("fa", w, g, a, b, c, 0); }
        { u128 w = spu_fs(a, b), g = sv_to(sv_fs(A, B)); for (int i = 0; i < 4; i++) if (isnan(w._f32[i]) && isnan(g._f32[i])) g._u32[i] = w._u32[i]; chk("fs", w, g, a, b, c, 0); }
        { const uint32_t at = rnd(); sv_ls_write128(&ctx, at, A); chk("ls", spu_ls_read128(&ctx, at), sv_to(sv_ls_read128(&ctx, at)), a, b, c, (int)at);
          spu_ls_write128(&ctx, at + 5, b); chk("ls2", b, sv_to(sv_ls_read128(&ctx, at + 5)), a, b, c, (int)at); }
    }
    printf(bad ? "%d FAILURES\n" : "ok\n", bad);
    return bad != 0;
}
