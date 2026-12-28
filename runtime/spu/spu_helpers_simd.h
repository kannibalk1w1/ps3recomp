/*
 * ps3recomp - SPU instruction semantics on native SSE/AVX2 registers.
 *
 * Same results as spu_helpers.h, bit for bit, for code that keeps SPU
 * registers in __m128i locals (tools/fuse_spu_blocks.py output) instead of in
 * spu_context. Word lane i is SPU word i as a host value, exactly the u128
 * layout. Rare instructions go through the scalar helper. The equivalence is
 * tested by tests/test_spu_helpers_simd.c.
 *
 * Needs AVX2 (x86-64-v3). Compile with -ffp-contract=off: the scalar helpers
 * round the product and the sum separately, and so must these.
 */
#ifndef SPU_HELPERS_SIMD_H
#define SPU_HELPERS_SIMD_H

#include "spu_helpers.h"
#include <immintrin.h>

typedef __m128i sv;
#define SV_INLINE static inline __attribute__((always_inline, unused))

SV_INLINE sv   sv_from(u128 a) { return _mm_loadu_si128((const __m128i*)&a); }
SV_INLINE u128 sv_to(sv a)     { u128 r; _mm_storeu_si128((__m128i*)&r, a); return r; }
#define SV_U32(r, k) ((uint32_t)_mm_extract_epi32((r), (k)))
#define SV_U16(r, k) ((uint16_t)_mm_extract_epi16((r), (k)))
#define SV_W(x)  _mm_set1_epi32((int)(x))
#define SV_H(x)  _mm_set1_epi16((short)(x))
#define SV_B(x)  _mm_set1_epi8((char)(x))
#define SV_PS(x) _mm_castsi128_ps(x)
#define SV_SI(x) _mm_castps_si128(x)

/* Fallbacks through the scalar helper. */
#define SV_G1(n)  SV_INLINE sv sv_##n(sv a) { return sv_from(spu_##n(sv_to(a))); }
#define SV_G2(n)  SV_INLINE sv sv_##n(sv a, sv b) { return sv_from(spu_##n(sv_to(a), sv_to(b))); }
#define SV_G3(n)  SV_INLINE sv sv_##n(sv a, sv b, sv c) { return sv_from(spu_##n(sv_to(a), sv_to(b), sv_to(c))); }
#define SV_G1I(n) SV_INLINE sv sv_##n(sv a, int32_t i) { return sv_from(spu_##n(sv_to(a), i)); }

/* ---- local store ---- */
#define SV_WREV _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)
SV_INLINE sv sv_ls_read128(const spu_context* ctx, uint32_t lsa)
{
    lsa &= SPU_LS_MASK & ~0xFu;
    /* SpursKernelContext view, see spu_ls_read128. */
    if (__builtin_expect(lsa == 0x1C0u, 0) && ctx->spurs_job_kernel)
        return _mm_setr_epi32(0, (int)ctx->spu_group_id, (int)ctx->spu_id, 8);
    return _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)&ctx->ls[lsa]), SV_WREV);
}
SV_INLINE void sv_ls_write128(spu_context* ctx, uint32_t lsa, sv v)
{
    lsa &= SPU_LS_MASK & ~0xFu;
    _mm_storeu_si128((__m128i*)&ctx->ls[lsa], _mm_shuffle_epi8(v, SV_WREV));
}

/* ---- constants ---- */
SV_INLINE sv sv_link(uint32_t v)     { return _mm_cvtsi32_si128((int)v); }
SV_INLINE sv sv_pref_u32(uint32_t v) { return _mm_cvtsi32_si128((int)v); }
SV_INLINE sv sv_il(int32_t i)        { return SV_W(i); }
SV_INLINE sv sv_ila(uint32_t i)      { return SV_W(i & 0x3FFFF); }
SV_INLINE sv sv_ilh(uint16_t i)      { return SV_H(i); }
SV_INLINE sv sv_ilhu(uint16_t i)     { return SV_W((uint32_t)i << 16); }
SV_INLINE sv sv_iohl(sv a, uint16_t i) { return _mm_or_si128(a, SV_W(i)); }
#define SV__FB(p) ((char)((((uint32_t)i >> (15 - (p))) & 1) ? 0xFF : 0))
SV_INLINE sv sv_fsmbi(int32_t i)
{
    return _mm_setr_epi8(SV__FB(3), SV__FB(2), SV__FB(1), SV__FB(0), SV__FB(7), SV__FB(6), SV__FB(5), SV__FB(4),
                         SV__FB(11), SV__FB(10), SV__FB(9), SV__FB(8), SV__FB(15), SV__FB(14), SV__FB(13), SV__FB(12));
}

/* ---- integer add/subtract ---- */
SV_INLINE sv sv_a(sv a, sv b)   { return _mm_add_epi32(a, b); }
SV_INLINE sv sv_sf(sv a, sv b)  { return _mm_sub_epi32(b, a); }
SV_INLINE sv sv_ah(sv a, sv b)  { return _mm_add_epi16(a, b); }
SV_INLINE sv sv_sfh(sv a, sv b) { return _mm_sub_epi16(b, a); }
SV_INLINE sv sv_ai(sv a, int32_t i)   { return _mm_add_epi32(a, SV_W(i)); }
SV_INLINE sv sv_ahi(sv a, int32_t i)  { return _mm_add_epi16(a, SV_H(i)); }
SV_INLINE sv sv_sfi(sv a, int32_t i)  { return _mm_sub_epi32(SV_W(i), a); }
SV_INLINE sv sv_sfhi(sv a, int32_t i) { return _mm_sub_epi16(SV_H(i), a); }
SV_INLINE sv sv_addx(sv a, sv b, sv t) { return _mm_add_epi32(_mm_add_epi32(a, b), _mm_and_si128(t, SV_W(1))); }
SV_INLINE sv sv_sfx(sv a, sv b, sv t)  { return _mm_add_epi32(_mm_add_epi32(b, _mm_xor_si128(a, SV_W(-1))), _mm_and_si128(t, SV_W(1))); }
SV_INLINE sv sv_cg(sv a, sv b)
{
    const sv s = _mm_add_epi32(a, b);
    return _mm_andnot_si128(_mm_cmpeq_epi32(_mm_max_epu32(s, a), s), SV_W(1));
}
SV_INLINE sv sv_bg(sv a, sv b) { return _mm_and_si128(_mm_cmpeq_epi32(_mm_max_epu32(a, b), b), SV_W(1)); }
SV_G3(cgx) SV_G3(bgx)

/* ---- multiply ---- */
SV_INLINE sv sv__mulu16(sv a, sv b)   /* low u16 x low u16 of each word */
{
    return _mm_blend_epi16(_mm_mullo_epi16(a, b), _mm_slli_epi32(_mm_mulhi_epu16(a, b), 16), 0xAA);
}
SV_INLINE sv sv_mpy(sv a, sv b)  { return _mm_madd_epi16(a, _mm_and_si128(b, SV_W(0xFFFF))); }
SV_INLINE sv sv_mpya(sv a, sv b, sv c) { return _mm_add_epi32(sv_mpy(a, b), c); }
SV_INLINE sv sv_mpyi(sv a, int32_t i)  { return _mm_madd_epi16(a, SV_W(i & 0xFFFF)); }
SV_INLINE sv sv_mpyu(sv a, sv b)       { return sv__mulu16(a, b); }
SV_INLINE sv sv_mpyui(sv a, int32_t i) { return sv__mulu16(a, SV_W(i & 0xFFFF)); }
SV_INLINE sv sv_mpyh(sv a, sv b)   { return _mm_slli_epi32(_mm_mullo_epi16(_mm_srli_epi32(a, 16), b), 16); }
SV_INLINE sv sv_mpyhh(sv a, sv b)  { return _mm_madd_epi16(_mm_srli_epi32(a, 16), _mm_srli_epi32(b, 16)); }
SV_INLINE sv sv_mpyhhu(sv a, sv b) { return sv__mulu16(_mm_srli_epi32(a, 16), _mm_srli_epi32(b, 16)); }
SV_INLINE sv sv_mpyhha(sv a, sv b, sv t)  { return _mm_add_epi32(sv_mpyhh(a, b), t); }
SV_INLINE sv sv_mpyhhau(sv a, sv b, sv t) { return _mm_add_epi32(sv_mpyhhu(a, b), t); }
SV_INLINE sv sv_mpys(sv a, sv b)   { return _mm_srai_epi32(_mm_slli_epi32(_mm_mulhi_epi16(a, b), 16), 16); }

/* ---- logic ---- */
SV_INLINE sv sv_and(sv a, sv b)  { return _mm_and_si128(a, b); }
SV_INLINE sv sv_or(sv a, sv b)   { return _mm_or_si128(a, b); }
SV_INLINE sv sv_xor(sv a, sv b)  { return _mm_xor_si128(a, b); }
SV_INLINE sv sv_nand(sv a, sv b) { return _mm_xor_si128(_mm_and_si128(a, b), SV_W(-1)); }
SV_INLINE sv sv_nor(sv a, sv b)  { return _mm_xor_si128(_mm_or_si128(a, b), SV_W(-1)); }
SV_INLINE sv sv_eqv(sv a, sv b)  { return _mm_xor_si128(_mm_xor_si128(a, b), SV_W(-1)); }
SV_INLINE sv sv_andc(sv a, sv b) { return _mm_andnot_si128(b, a); }
SV_INLINE sv sv_orc(sv a, sv b)  { return _mm_or_si128(a, _mm_xor_si128(b, SV_W(-1))); }
SV_INLINE sv sv_andi(sv a, int32_t i)  { return _mm_and_si128(a, SV_W(i)); }
SV_INLINE sv sv_ori(sv a, int32_t i)   { return _mm_or_si128(a, SV_W(i)); }
SV_INLINE sv sv_xori(sv a, int32_t i)  { return _mm_xor_si128(a, SV_W(i)); }
SV_INLINE sv sv_andhi(sv a, int32_t i) { return _mm_and_si128(a, SV_H(i)); }
SV_INLINE sv sv_orhi(sv a, int32_t i)  { return _mm_or_si128(a, SV_H(i)); }
SV_INLINE sv sv_xorhi(sv a, int32_t i) { return _mm_xor_si128(a, SV_H(i)); }
SV_INLINE sv sv_andbi(sv a, int32_t i) { return _mm_and_si128(a, SV_B(i)); }
SV_INLINE sv sv_orbi(sv a, int32_t i)  { return _mm_or_si128(a, SV_B(i)); }
SV_INLINE sv sv_xorbi(sv a, int32_t i) { return _mm_xor_si128(a, SV_B(i)); }
SV_INLINE sv sv_selb(sv a, sv b, sv c) { return _mm_or_si128(_mm_andnot_si128(c, a), _mm_and_si128(c, b)); }

/* ---- compare ---- */
SV_INLINE sv sv_ceq(sv a, sv b)   { return _mm_cmpeq_epi32(a, b); }
SV_INLINE sv sv_ceqh(sv a, sv b)  { return _mm_cmpeq_epi16(a, b); }
SV_INLINE sv sv_ceqb(sv a, sv b)  { return _mm_cmpeq_epi8(a, b); }
SV_INLINE sv sv_cgt(sv a, sv b)   { return _mm_cmpgt_epi32(a, b); }
SV_INLINE sv sv_cgth(sv a, sv b)  { return _mm_cmpgt_epi16(a, b); }
SV_INLINE sv sv_cgtb(sv a, sv b)  { return _mm_cmpgt_epi8(a, b); }
#define SV__FLIP32 SV_W(0x80000000u)
#define SV__FLIP16 SV_H(0x8000)
#define SV__FLIP8  SV_B(0x80)
SV_INLINE sv sv_clgt(sv a, sv b)  { return _mm_cmpgt_epi32(_mm_xor_si128(a, SV__FLIP32), _mm_xor_si128(b, SV__FLIP32)); }
SV_INLINE sv sv_clgth(sv a, sv b) { return _mm_cmpgt_epi16(_mm_xor_si128(a, SV__FLIP16), _mm_xor_si128(b, SV__FLIP16)); }
SV_INLINE sv sv_clgtb(sv a, sv b) { return _mm_cmpgt_epi8(_mm_xor_si128(a, SV__FLIP8), _mm_xor_si128(b, SV__FLIP8)); }
SV_INLINE sv sv_ceqi(sv a, int32_t i)   { return _mm_cmpeq_epi32(a, SV_W(i)); }
SV_INLINE sv sv_ceqhi(sv a, int32_t i)  { return _mm_cmpeq_epi16(a, SV_H(i)); }
SV_INLINE sv sv_ceqbi(sv a, int32_t i)  { return _mm_cmpeq_epi8(a, SV_B(i)); }
SV_INLINE sv sv_cgti(sv a, int32_t i)   { return _mm_cmpgt_epi32(a, SV_W(i)); }
SV_INLINE sv sv_cgthi(sv a, int32_t i)  { return _mm_cmpgt_epi16(a, SV_H(i)); }
SV_INLINE sv sv_cgtbi(sv a, int32_t i)  { return _mm_cmpgt_epi8(a, SV_B(i)); }
SV_INLINE sv sv_clgti(sv a, int32_t i)  { return sv_clgt(a, SV_W(i)); }
SV_INLINE sv sv_clgthi(sv a, int32_t i) { return sv_clgth(a, SV_H(i)); }
SV_INLINE sv sv_clgtbi(sv a, int32_t i) { return sv_clgtb(a, SV_B(i)); }

/* ---- word/halfword shifts (counts past the width give 0 / the sign) ---- */
SV_INLINE sv sv_shli(sv a, int s)   { return _mm_slli_epi32(a, s & 0x3F); }
SV_INLINE sv sv_shlhi(sv a, int s)  { return _mm_slli_epi16(a, s & 0x1F); }
SV_INLINE sv sv_roti(sv a, int s)   { s &= 31; return _mm_or_si128(_mm_slli_epi32(a, s), _mm_srli_epi32(a, 32 - s)); }
SV_INLINE sv sv_rothi(sv a, int s)  { s &= 15; return _mm_or_si128(_mm_slli_epi16(a, s), _mm_srli_epi16(a, 16 - s)); }
SV_INLINE sv sv_rotmi(sv a, int i)  { return _mm_srli_epi32(a, (0 - i) & 0x3F); }
SV_INLINE sv sv_rotmai(sv a, int i) { return _mm_srai_epi32(a, (0 - i) & 0x3F); }
SV_INLINE sv sv_rotmhi(sv a, int i) { return _mm_srli_epi16(a, (0 - i) & 0x1F); }
SV_INLINE sv sv_rothmi(sv a, int i) { return _mm_srli_epi16(a, (0 - i) & 0x1F); }
SV_INLINE sv sv_rotmahi(sv a, int i){ return _mm_srai_epi16(a, (0 - i) & 0x1F); }
SV_INLINE sv sv_shl(sv a, sv b)   { return _mm_sllv_epi32(a, _mm_and_si128(b, SV_W(0x3F))); }
SV_INLINE sv sv_rotm(sv a, sv b)  { return _mm_srlv_epi32(a, _mm_and_si128(_mm_sub_epi32(SV_W(0), b), SV_W(0x3F))); }
SV_INLINE sv sv_rotma(sv a, sv b) { return _mm_srav_epi32(a, _mm_and_si128(_mm_sub_epi32(SV_W(0), b), SV_W(0x3F))); }
SV_INLINE sv sv_rot(sv a, sv b)
{
    const sv s = _mm_and_si128(b, SV_W(31));
    return _mm_or_si128(_mm_sllv_epi32(a, s), _mm_srlv_epi32(a, _mm_sub_epi32(SV_W(32), s)));
}
SV_G2(shlh) SV_G2(roth) SV_G2(rothm) SV_G2(rothma)

/* ---- quadword bit shifts, 0..7 bits, word 0 most significant ---- */
SV_INLINE sv sv__qshl(sv a, sv next, int s)
{
    return _mm_or_si128(_mm_sll_epi32(a, _mm_cvtsi32_si128(s)), _mm_srl_epi32(next, _mm_cvtsi32_si128(32 - s)));
}
SV_INLINE sv sv__qshr(sv a, int s)
{
    return _mm_or_si128(_mm_srl_epi32(a, _mm_cvtsi32_si128(s)),
                        _mm_sll_epi32(_mm_slli_si128(a, 4), _mm_cvtsi32_si128(32 - s)));
}
#define SV__ROTW(a) _mm_shuffle_epi32((a), _MM_SHUFFLE(0, 3, 2, 1))
SV_INLINE sv sv_shlqbii(sv a, int s)  { return sv__qshl(a, _mm_srli_si128(a, 4), s & 7); }
SV_INLINE sv sv_shlqbi(sv a, sv b)    { return sv__qshl(a, _mm_srli_si128(a, 4), _mm_cvtsi128_si32(b) & 7); }
SV_INLINE sv sv_rotqbii(sv a, int s)  { return sv__qshl(a, SV__ROTW(a), s & 7); }
SV_INLINE sv sv_rotqbi(sv a, sv b)    { return sv__qshl(a, SV__ROTW(a), _mm_cvtsi128_si32(b) & 7); }
SV_INLINE sv sv_rotqmbii(sv a, int i) { return sv__qshr(a, (0 - i) & 7); }
SV_INLINE sv sv_rotqmbi(sv a, sv b)   { return sv__qshr(a, (0 - _mm_cvtsi128_si32(b)) & 7); }

/* ---- quadword byte shifts (see spu_qby_* for the index derivation) ---- */
#define SV__POS SV_WREV
SV_INLINE sv sv__qby_shl(sv a, sv n)
{
    const sv src = _mm_add_epi8(SV__POS, n);
    return _mm_shuffle_epi8(a, _mm_or_si128(_mm_xor_si128(src, SV_B(3)), _mm_cmpgt_epi8(src, SV_B(15))));
}
SV_INLINE sv sv__qby_shr(sv a, sv n) { return _mm_shuffle_epi8(a, _mm_xor_si128(_mm_sub_epi8(SV__POS, n), SV_B(3))); }
SV_INLINE sv sv__qby_rot(sv a, sv n) { return _mm_shuffle_epi8(a, _mm_xor_si128(_mm_add_epi8(SV__POS, n), SV_B(3))); }
SV_INLINE sv sv__bcast(int v)        { return _mm_broadcastb_epi8(_mm_cvtsi32_si128(v)); }
/* count byte = low byte of word 0, masked: no trip through a scalar register */
SV_INLINE sv sv__cnt(sv b, int mask) { return _mm_broadcastb_epi8(_mm_and_si128(b, SV_W(mask))); }
SV_INLINE sv sv_shlqbyi(sv a, int s)  { return sv__qby_shl(a, SV_B(s & 0x1F)); }
SV_INLINE sv sv_rotqbyi(sv a, int s)  { return sv__qby_rot(a, SV_B(s & 0x0F)); }
SV_INLINE sv sv_rotqmbyi(sv a, int i) { return sv__qby_shr(a, SV_B((0 - i) & 0x1F)); }
SV_INLINE sv sv_shlqby(sv a, sv b)    { return sv__qby_shl(a, sv__cnt(b, 0x1F)); }
SV_INLINE sv sv_rotqby(sv a, sv b)    { return sv__qby_rot(a, sv__cnt(b, 0x0F)); }
SV_INLINE sv sv_rotqmby(sv a, sv b)   { return sv__qby_shr(a, sv__cnt(_mm_sub_epi32(SV_W(0), b), 0x1F)); }
SV_INLINE sv sv_shlqbybi(sv a, sv b)  { return sv__qby_shl(a, sv__cnt(_mm_srli_epi32(b, 3), 0x1F)); }
SV_INLINE sv sv_rotqbybi(sv a, sv b)  { return sv__qby_rot(a, sv__cnt(_mm_srli_epi32(b, 3), 0x0F)); }
SV_INLINE sv sv_rotqmbybi(sv a, sv b) { return sv__qby_shr(a, sv__cnt(_mm_sub_epi32(SV_W(0), _mm_srai_epi32(b, 3)), 0x1F)); }

/* ---- shuffle and generate-controls ---- */
SV_INLINE sv sv_shufb(sv a, sv b, sv c)
{
    const sv idx = _mm_xor_si128(_mm_and_si128(c, SV_B(0x1F)), SV_B(0x03));
    /* index 0..15 picks a, 16..31 picks b: bit 4 moved to bit 7 selects */
    const sv pick = _mm_blendv_epi8(_mm_shuffle_epi8(a, idx), _mm_shuffle_epi8(b, idx), _mm_slli_epi16(c, 3));
    /* selectors 0x80..0xFF: 100xxxxx/101xxxxx -> 00, 110xxxxx -> FF, 111xxxxx -> 80 */
    const sv spec = _mm_shuffle_epi8(_mm_setr_epi8(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, -1, -128, -128),
                                     _mm_and_si128(_mm_srli_epi16(c, 4), SV_B(0x0F)));
    return _mm_blendv_epi8(pick, spec, c);
}
SV_INLINE sv sv__cgen(sv pos, int n, int off)
{
    const sv base = _mm_add_epi8(SV__POS, SV_B(0x10));
    const sv key = _mm_and_si128(SV__POS, SV_B(~(n - 1)));
    const sv ins = _mm_add_epi8(_mm_and_si128(SV__POS, SV_B(n - 1)), SV_B(off));
    const sv hit = _mm_cmpeq_epi8(key, _mm_broadcastb_epi8(_mm_and_si128(pos, SV_W(0xF & ~(n - 1)))));
    return _mm_xor_si128(base, _mm_and_si128(hit, _mm_xor_si128(base, ins)));
}
SV_INLINE sv sv_cbd(sv a, int i) { return sv__cgen(_mm_add_epi32(a, SV_W(i)), 1, 3); }
SV_INLINE sv sv_chd(sv a, int i) { return sv__cgen(_mm_add_epi32(a, SV_W(i)), 2, 2); }
SV_INLINE sv sv_cwd(sv a, int i) { return sv__cgen(_mm_add_epi32(a, SV_W(i)), 4, 0); }
SV_INLINE sv sv_cdd(sv a, int i) { return sv__cgen(_mm_add_epi32(a, SV_W(i)), 8, 0); }
SV_INLINE sv sv_cbx(sv a, sv b)  { return sv__cgen(_mm_add_epi32(a, b), 1, 3); }
SV_INLINE sv sv_chx(sv a, sv b)  { return sv__cgen(_mm_add_epi32(a, b), 2, 2); }
SV_INLINE sv sv_cwx(sv a, sv b)  { return sv__cgen(_mm_add_epi32(a, b), 4, 0); }
SV_INLINE sv sv_cdx(sv a, sv b)  { return sv__cgen(_mm_add_epi32(a, b), 8, 0); }

/* ---- sign extension, gather, form-select, bytes ---- */
SV_INLINE sv sv_xsbh(sv a) { return _mm_srai_epi16(_mm_slli_epi16(a, 8), 8); }
SV_INLINE sv sv_xshw(sv a) { return _mm_srai_epi32(_mm_slli_epi32(a, 16), 16); }
SV_INLINE sv sv_xswd(sv a)
{
    return _mm_blend_epi32(_mm_srai_epi32(_mm_shuffle_epi32(a, _MM_SHUFFLE(3, 3, 1, 1)), 31), a, 0xA);
}
SV_INLINE sv sv_orx(sv a)
{
    const sv h = _mm_or_si128(a, _mm_shuffle_epi32(a, _MM_SHUFFLE(1, 0, 3, 2)));
    const sv w = _mm_or_si128(h, _mm_shuffle_epi32(h, _MM_SHUFFLE(2, 3, 0, 1)));
    return _mm_blend_epi32(_mm_setzero_si128(), w, 1);
}
SV_INLINE sv sv_gb(sv a)
{
    const sv s = _mm_slli_epi32(_mm_shuffle_epi32(a, _MM_SHUFFLE(0, 1, 2, 3)), 31);
    return _mm_cvtsi32_si128(_mm_movemask_ps(SV_PS(s)));
}
SV_INLINE sv sv_gbb(sv a)
{
    const sv s = _mm_shuffle_epi8(_mm_slli_epi16(a, 7),
                                  _mm_setr_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3));
    return _mm_cvtsi32_si128(_mm_movemask_epi8(s));
}
SV_G1(gbh) SV_G1(fsmh) SV_G1(fsmb) SV_G1(cntb) SV_G1(clz) SV_G2(sumb)
SV_INLINE sv sv_fsm(sv a)
{
    const sv bits = _mm_setr_epi32(8, 4, 2, 1);
    return _mm_cmpeq_epi32(_mm_and_si128(_mm_shuffle_epi32(a, 0), bits), bits);
}
SV_INLINE sv sv_absdb(sv a, sv b) { return _mm_or_si128(_mm_subs_epu8(a, b), _mm_subs_epu8(b, a)); }
SV_INLINE sv sv_avgb(sv a, sv b)  { return _mm_avg_epu8(a, b); }
SV_INLINE sv sv_mfspr(sv a)  { (void)a; return _mm_setzero_si128(); }
SV_INLINE sv sv_fscrrd(sv a) { (void)a; return _mm_setzero_si128(); }

/* ---- single precision ---- */
/* The scalar helpers leave IEEE arithmetic when an INPUT has exponent 255.
 * Such an input always gives an Inf or NaN result (Inf*0 and Inf-Inf are NaN),
 * so one test of the result finds every case. An overflow also lands there;
 * the slow helper then recomputes the same IEEE value for that lane. */
SV_INLINE int sv__ext(__m128 r)
{
    const sv e = SV_W(0x7f800000);
    return __builtin_expect(_mm_movemask_epi8(_mm_cmpeq_epi32(_mm_and_si128(SV_SI(r), e), e)) != 0, 0);
}
static __attribute__((noinline, cold, unused)) sv sv__fm_slow(sv a, sv b)          { return sv_from(spu_fm(sv_to(a), sv_to(b))); }
static __attribute__((noinline, cold, unused)) sv sv__fma_slow(sv a, sv b, sv c)   { return sv_from(spu_fma(sv_to(a), sv_to(b), sv_to(c))); }
static __attribute__((noinline, cold, unused)) sv sv__fms_slow(sv a, sv b, sv c)   { return sv_from(spu_fms(sv_to(a), sv_to(b), sv_to(c))); }
static __attribute__((noinline, cold, unused)) sv sv__fnms_slow(sv a, sv b, sv c)  { return sv_from(spu_fnms(sv_to(a), sv_to(b), sv_to(c))); }
SV_INLINE sv sv_fa(sv a, sv b) { return SV_SI(_mm_add_ps(SV_PS(a), SV_PS(b))); }
SV_INLINE sv sv_fs(sv a, sv b) { return SV_SI(_mm_sub_ps(SV_PS(a), SV_PS(b))); }
SV_INLINE sv sv_fm(sv a, sv b)
{
    const __m128 r = _mm_mul_ps(SV_PS(a), SV_PS(b));
    return sv__ext(r) ? sv__fm_slow(a, b) : SV_SI(r);
}
SV_INLINE sv sv_fma(sv a, sv b, sv c)
{
    const __m128 r = _mm_add_ps(_mm_mul_ps(SV_PS(a), SV_PS(b)), SV_PS(c));
    return sv__ext(r) ? sv__fma_slow(a, b, c) : SV_SI(r);
}
SV_INLINE sv sv_fms(sv a, sv b, sv c)
{
    const __m128 r = _mm_sub_ps(_mm_mul_ps(SV_PS(a), SV_PS(b)), SV_PS(c));
    return sv__ext(r) ? sv__fms_slow(a, b, c) : SV_SI(r);
}
SV_INLINE sv sv_fnms(sv a, sv b, sv c)
{
    const __m128 r = _mm_sub_ps(SV_PS(c), _mm_mul_ps(SV_PS(a), SV_PS(b)));
    return sv__ext(r) ? sv__fnms_slow(a, b, c) : SV_SI(r);
}
SV_INLINE sv sv_fceq(sv a, sv b) { return SV_SI(_mm_cmpeq_ps(SV_PS(a), SV_PS(b))); }
SV_INLINE sv sv_fcgt(sv a, sv b) { return SV_SI(_mm_cmpgt_ps(SV_PS(a), SV_PS(b))); }
SV_G2(fcmeq) SV_G2(fcmgt)
SV_INLINE sv sv_cflts(sv a, int i)
{
    const __m128 v = _mm_mul_ps(SV_PS(a), _mm_set1_ps(exp2f((float)(173 - i))));
    /* cvttps gives INT_MIN for every out-of-range lane; positive overflow -> INT_MAX */
    return _mm_xor_si128(_mm_cvttps_epi32(v), SV_SI(_mm_cmpge_ps(v, _mm_set1_ps(2147483648.0f))));
}
SV_INLINE sv sv_csflt(sv a, int i) { return SV_SI(_mm_mul_ps(_mm_cvtepi32_ps(a), _mm_set1_ps(exp2f((float)(i - 155))))); }
SV_G1I(cfltu) SV_G1I(cuflt)
SV_G1(frest) SV_G1(frsqest)
SV_INLINE sv sv_fi(sv a, sv b)
{
    /* spu_fi with the 33-bit base split: base = 2^32 + f, f = (b & 0x7ffc00) << 9.
     * interpolated - 2^32 = f - corr, so "interpolated >= 2^32" is f >= corr. */
    const sv f = _mm_slli_epi32(_mm_and_si128(b, SV_W(0x007ffc00)), 9);
    const sv corr = _mm_mullo_epi32(_mm_and_si128(b, SV_W(0x3ff)), _mm_and_si128(a, SV_W(0x7ffff)));
    const sv low = _mm_sub_epi32(f, corr);
    const sv ge = _mm_cmpeq_epi32(_mm_max_epu32(f, corr), f);
    const sv m = _mm_blendv_epi8(_mm_srli_epi32(low, 8), _mm_srli_epi32(low, 9), ge);
    return _mm_or_si128(_mm_and_si128(b, SV_W(0xff800000u)), _mm_and_si128(m, SV_W(0x007fffff)));
}

/* ---- double precision: rare, scalar ---- */
SV_G2(dfa) SV_G2(dfs) SV_G2(dfm) SV_G3(dfma) SV_G3(dfms) SV_G3(dfnms) SV_G3(dfnma)
SV_G2(dfceq) SV_G2(dfcmeq) SV_G2(dfcgt) SV_G2(dfcmgt) SV_G1I(dftsv) SV_G1(fesd) SV_G1(frds)

#endif /* SPU_HELPERS_SIMD_H */
