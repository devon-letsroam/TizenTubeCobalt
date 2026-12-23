// SPDX-License-Identifier: LGPL-2.1-or-later
// Included by the diagnostic copy of FFmpeg's vp9block.c. Block geometry,
// sub-8x8 chroma averaging and EOB addressing follow vp9recon.c and
// vp9_mc_template.c (Ronald S. Bultje and Clément Bœsch, 2013).
#include <arm_neon.h>
#include "translation.h"

// 16-bit vectorized IDCT adapted from FFmpeg vp9dsp_template.c, LGPL-2.1+.
// Copyright (C) 2013 Ronald S. Bultje and Clement Boesch.
// Each vector processes eight independent rows or columns.
static av_always_inline int16x8_t tr_rotate(int16x8_t a, int x, int16x8_t b, int y)
{
    int32x4_t lo = vmull_n_s16(vget_low_s16(a), x);
    int32x4_t hi = vmull_high_n_s16(a, x);
    lo = vmlal_n_s16(lo, vget_low_s16(b), y);
    hi = vmlal_high_n_s16(hi, b, y);
    return vrshrn_high_n_s32(vrshrn_n_s32(lo, 14), hi, 14);
}

// Force constants into lanes, giving each packed vector a single
// read-only load instead of a MOV/DUP pair and a register per weight.
static av_always_inline int16x8_t tr_constants(int16x8_t values)
{
    __asm__("" : "+w"(values));
    return values;
}

// Only the low k inputs are present. For n=16, a 32-point IDCT with zero
// odd coefficients is identical up to the output reversal.
static av_always_inline void tr_dct1(int16x8_t *restrict dst,
                                     const int16x8_t *restrict src, int n, int k)
{
    int16x8_t zero = vdupq_n_s16(0);
    int16x8_t d0 = tr_constants((int16x8_t){2 * 11585, 2 * 804, 2 * 16364, 2 * 1606, 2 * 16305, -2 * 2404, 2 * 16207, 2 * 3196});
    int16x8_t d1 = tr_constants((int16x8_t){2 * 16069, 2 * 3981, 2 * 15893, -2 * 4756, 2 * 15679, -2 * 5520, 2 * 15426, 2 * 6270});
    int16x8_t d2 = tr_constants((int16x8_t){2 * 15137, 2 * 7005, 2 * 14811, 2 * 7723, 2 * 14449, -2 * 8423, 2 * 14053, -2 * 9102});
    int16x8_t d3 = tr_constants((int16x8_t){2 * 13623, 2 * 9760, 2 * 13160, -2 * 10394, 2 * 12665, -2 * 11003, 2 * 12140});
    int16x8_t r0 = tr_constants((int16x8_t){6270, -15137, 15137, -6270, 3196, -16069, 16069, -3196});
    int16x8_t r1 = tr_constants((int16x8_t){13623, -9102, 9102, -13623});
    // SQRDMULH can set the cumulative saturation flag. Clang can keep
// even a multiply of a compile-time zero. Omit absent inputs explicitly.
#define TR_FIRST(i, c) \
    (n == 16 ? (((i) & 1) || (i)/2 >= k ? zero : vqrdmulhq_n_s16(src[(i)/2], (c))) : \
              ((i) >= k ? zero : vqrdmulhq_n_s16(src[i], (c))))
    int16x8_t t0a = TR_FIRST(0, vgetq_lane_s16(d0, 0));
    int16x8_t t1a = TR_FIRST(0, vgetq_lane_s16(d0, 0));
    int16x8_t t2a = TR_FIRST(8, vgetq_lane_s16(d1, 7));
    int16x8_t t3a = TR_FIRST(8, vgetq_lane_s16(d2, 0));
    int16x8_t t4a = TR_FIRST(4, vgetq_lane_s16(d0, 7));
    int16x8_t t7a = TR_FIRST(4, vgetq_lane_s16(d1, 0));
    int16x8_t t5a = TR_FIRST(12, vgetq_lane_s16(d2, 7));
    int16x8_t t6a = TR_FIRST(12, vgetq_lane_s16(d3, 0));
    int16x8_t t8a = TR_FIRST(2, vgetq_lane_s16(d0, 3));
    int16x8_t t15a = TR_FIRST(2, vgetq_lane_s16(d0, 4));
    int16x8_t t9a = TR_FIRST(14, vgetq_lane_s16(d3, 3));
    int16x8_t t14a = TR_FIRST(14, vgetq_lane_s16(d3, 4));
    int16x8_t t10a = TR_FIRST(10, vgetq_lane_s16(d2, 3));
    int16x8_t t13a = TR_FIRST(10, vgetq_lane_s16(d2, 4));
    int16x8_t t11a = TR_FIRST(6, vgetq_lane_s16(d1, 3));
    int16x8_t t12a = TR_FIRST(6, vgetq_lane_s16(d1, 4));
    int16x8_t t16a = TR_FIRST(1, vgetq_lane_s16(d0, 1));
    int16x8_t t31a = TR_FIRST(1, vgetq_lane_s16(d0, 2));
    int16x8_t t17a = TR_FIRST(15, vgetq_lane_s16(d3, 5));
    int16x8_t t30a = TR_FIRST(15, vgetq_lane_s16(d3, 6));
    int16x8_t t18a = TR_FIRST(9, vgetq_lane_s16(d2, 1));
    int16x8_t t29a = TR_FIRST(9, vgetq_lane_s16(d2, 2));
    int16x8_t t19a = TR_FIRST(7, vgetq_lane_s16(d1, 5));
    int16x8_t t28a = TR_FIRST(7, vgetq_lane_s16(d1, 6));
    int16x8_t t20a = TR_FIRST(5, vgetq_lane_s16(d1, 1));
    int16x8_t t27a = TR_FIRST(5, vgetq_lane_s16(d1, 2));
    int16x8_t t21a = TR_FIRST(11, vgetq_lane_s16(d2, 5));
    int16x8_t t26a = TR_FIRST(11, vgetq_lane_s16(d2, 6));
    int16x8_t t22a = TR_FIRST(13, vgetq_lane_s16(d3, 1));
    int16x8_t t25a = TR_FIRST(13, vgetq_lane_s16(d3, 2));
    int16x8_t t23a = TR_FIRST(3, vgetq_lane_s16(d0, 5));
    int16x8_t t24a = TR_FIRST(3, vgetq_lane_s16(d0, 6));
    int16x8_t t0 = t0a + t3a;
    int16x8_t t1 = t1a + t2a;
    int16x8_t t2 = t1a - t2a;
    int16x8_t t3 = t0a - t3a;
    int16x8_t t4 = t4a + t5a;
    int16x8_t t5 = t4a - t5a;
    int16x8_t t6 = t7a - t6a;
    int16x8_t t7 = t7a + t6a;
    int16x8_t t8 = t8a + t9a;
    int16x8_t t9 = t8a - t9a;
    int16x8_t t10 = t11a - t10a;
    int16x8_t t11 = t11a + t10a;
    int16x8_t t12 = t12a + t13a;
    int16x8_t t13 = t12a - t13a;
    int16x8_t t14 = t15a - t14a;
    int16x8_t t15 = t15a + t14a;
    int16x8_t t16 = t16a + t17a;
    int16x8_t t17 = t16a - t17a;
    int16x8_t t18 = t19a - t18a;
    int16x8_t t19 = t19a + t18a;
    int16x8_t t20 = t20a + t21a;
    int16x8_t t21 = t20a - t21a;
    int16x8_t t22 = t23a - t22a;
    int16x8_t t23 = t23a + t22a;
    int16x8_t t24 = t24a + t25a;
    int16x8_t t25 = t24a - t25a;
    int16x8_t t26 = t27a - t26a;
    int16x8_t t27 = t27a + t26a;
    int16x8_t t28 = t28a + t29a;
    int16x8_t t29 = t28a - t29a;
    int16x8_t t30 = t31a - t30a;
    int16x8_t t31 = t31a + t30a;
    t5a = vqrdmulhq_n_s16((t6 - t5), vgetq_lane_s16(d0, 0));
    t6a = vqrdmulhq_n_s16((t6 + t5), vgetq_lane_s16(d0, 0));
    t9a = tr_rotate(t14, vgetq_lane_s16(r0, 0), t9, vgetq_lane_s16(r0, 1));
    t14a = tr_rotate(t14, vgetq_lane_s16(r0, 2), t9, vgetq_lane_s16(r0, 0));
    t10a = tr_rotate(t13, vgetq_lane_s16(r0, 1), t10, vgetq_lane_s16(r0, 3));
    t13a = tr_rotate(t13, vgetq_lane_s16(r0, 0), t10, vgetq_lane_s16(r0, 1));
    t17a = tr_rotate(t30, vgetq_lane_s16(r0, 4), t17, vgetq_lane_s16(r0, 5));
    t30a = tr_rotate(t30, vgetq_lane_s16(r0, 6), t17, vgetq_lane_s16(r0, 4));
    t18a = tr_rotate(t29, vgetq_lane_s16(r0, 5), t18, vgetq_lane_s16(r0, 7));
    t29a = tr_rotate(t29, vgetq_lane_s16(r0, 4), t18, vgetq_lane_s16(r0, 5));
    t21a = tr_rotate(t26, vgetq_lane_s16(r1, 0), t21, vgetq_lane_s16(r1, 1));
    t26a = tr_rotate(t26, vgetq_lane_s16(r1, 2), t21, vgetq_lane_s16(r1, 0));
    t22a = tr_rotate(t25, vgetq_lane_s16(r1, 1), t22, vgetq_lane_s16(r1, 3));
    t25a = tr_rotate(t25, vgetq_lane_s16(r1, 0), t22, vgetq_lane_s16(r1, 1));
    t0a = t0 + t7;
    t1a = t1 + t6a;
    t2a = t2 + t5a;
    t3a = t3 + t4;
    t4a = t3 - t4;
    t5 = t2 - t5a;
    t6 = t1 - t6a;
    t7a = t0 - t7;
    t8a = t8 + t11;
    t9 = t9a + t10a;
    t10 = t9a - t10a;
    t11a = t8 - t11;
    t12a = t15 - t12;
    t13 = t14a - t13a;
    t14 = t14a + t13a;
    t15a = t15 + t12;
    t16a = t16 + t19;
    t17 = t17a + t18a;
    t18 = t17a - t18a;
    t19a = t16 - t19;
    t20a = t23 - t20;
    t21 = t22a - t21a;
    t22 = t22a + t21a;
    t23a = t23 + t20;
    t24a = t24 + t27;
    t25 = t25a + t26a;
    t26 = t25a - t26a;
    t27a = t24 - t27;
    t28a = t31 - t28;
    t29 = t30a - t29a;
    t30 = t30a + t29a;
    t31a = t31 + t28;
    t10a = vqrdmulhq_n_s16((t13 - t10), vgetq_lane_s16(d0, 0));
    t13a = vqrdmulhq_n_s16((t13 + t10), vgetq_lane_s16(d0, 0));
    t11 = vqrdmulhq_n_s16((t12a - t11a), vgetq_lane_s16(d0, 0));
    t12 = vqrdmulhq_n_s16((t12a + t11a), vgetq_lane_s16(d0, 0));
    t18a = tr_rotate(t29, vgetq_lane_s16(r0, 0), t18, vgetq_lane_s16(r0, 1));
    t29a = tr_rotate(t29, vgetq_lane_s16(r0, 2), t18, vgetq_lane_s16(r0, 0));
    t19 = tr_rotate(t28a, vgetq_lane_s16(r0, 0), t19a, vgetq_lane_s16(r0, 1));
    t28 = tr_rotate(t28a, vgetq_lane_s16(r0, 2), t19a, vgetq_lane_s16(r0, 0));
    t20 = tr_rotate(t27a, vgetq_lane_s16(r0, 1), t20a, vgetq_lane_s16(r0, 3));
    t27 = tr_rotate(t27a, vgetq_lane_s16(r0, 0), t20a, vgetq_lane_s16(r0, 1));
    t21a = tr_rotate(t26, vgetq_lane_s16(r0, 1), t21, vgetq_lane_s16(r0, 3));
    t26a = tr_rotate(t26, vgetq_lane_s16(r0, 0), t21, vgetq_lane_s16(r0, 1));
    t0 = t0a + t15a;
    t1 = t1a + t14;
    t2 = t2a + t13a;
    t3 = t3a + t12;
    t4 = t4a + t11;
    t5a = t5 + t10a;
    t6a = t6 + t9;
    t7 = t7a + t8a;
    t8 = t7a - t8a;
    t9a = t6 - t9;
    t10 = t5 - t10a;
    t11a = t4a - t11;
    t12a = t3a - t12;
    t13 = t2a - t13a;
    t14a = t1a - t14;
    t15 = t0a - t15a;
    t16 = t16a + t23a;
    t17a = t17 + t22;
    t18 = t18a + t21a;
    t19a = t19 + t20;
    t20a = t19 - t20;
    t21 = t18a - t21a;
    t22a = t17 - t22;
    t23 = t16a - t23a;
    t24 = t31a - t24a;
    t25a = t30 - t25;
    t26 = t29a - t26a;
    t27a = t28 - t27;
    t28a = t28 + t27;
    t29 = t29a + t26a;
    t30a = t30 + t25;
    t31 = t31a + t24a;
    t20 = vqrdmulhq_n_s16((t27a - t20a), vgetq_lane_s16(d0, 0));
    t27 = vqrdmulhq_n_s16((t27a + t20a), vgetq_lane_s16(d0, 0));
    t21a = vqrdmulhq_n_s16((t26 - t21 ), vgetq_lane_s16(d0, 0));
    t26a = vqrdmulhq_n_s16((t26 + t21 ), vgetq_lane_s16(d0, 0));
    t22 = vqrdmulhq_n_s16((t25a - t22a), vgetq_lane_s16(d0, 0));
    t25 = vqrdmulhq_n_s16((t25a + t22a), vgetq_lane_s16(d0, 0));
    t23a = vqrdmulhq_n_s16((t24 - t23 ), vgetq_lane_s16(d0, 0));
    t24a = vqrdmulhq_n_s16((t24 + t23 ), vgetq_lane_s16(d0, 0));
    if (n == 16) {
        dst[0] = t0;
        dst[1] = t1;
        dst[2] = t2;
        dst[3] = t3;
        dst[4] = t4;
        dst[5] = t5a;
        dst[6] = t6a;
        dst[7] = t7;
        dst[8] = t8;
        dst[9] = t9a;
        dst[10] = t10;
        dst[11] = t11a;
        dst[12] = t12a;
        dst[13] = t13;
        dst[14] = t14a;
        dst[15] = t15;
        return;
    }
    dst[0] = t0 + t31;
    dst[1] = t1 + t30a;
    dst[2] = t2 + t29;
    dst[3] = t3 + t28a;
    dst[4] = t4 + t27;
    dst[5] = t5a + t26a;
    dst[6] = t6a + t25;
    dst[7] = t7 + t24a;
    dst[8] = t8 + t23a;
    dst[9] = t9a + t22;
    dst[10] = t10 + t21a;
    dst[11] = t11a + t20;
    dst[12] = t12a + t19a;
    dst[13] = t13 + t18;
    dst[14] = t14a + t17a;
    dst[15] = t15 + t16;
    dst[16] = t15 - t16;
    dst[17] = t14a - t17a;
    dst[18] = t13 - t18;
    dst[19] = t12a - t19a;
    dst[20] = t11a - t20;
    dst[21] = t10 - t21a;
    dst[22] = t9a - t22;
    dst[23] = t8 - t23a;
    dst[24] = t7 - t24a;
    dst[25] = t6a - t25;
    dst[26] = t5a - t26a;
    dst[27] = t4 - t27;
    dst[28] = t3 - t28a;
    dst[29] = t2 - t29;
    dst[30] = t1 - t30a;
    dst[31] = t0 - t31;
#undef TR_FIRST
}

static av_always_inline void tr_transpose(int16x8_t *restrict out, const int16x8_t *restrict in, int k)
{
    int16x8x2_t a = vtrnq_s16(in[0], in[1]);
    int16x8x2_t b = vtrnq_s16(in[2], in[3]);
    int16x8x2_t c = vtrnq_s16(in[4], in[5]);
    int16x8x2_t d = vtrnq_s16(in[6], in[7]);
    for (int i = 0; i < 2; i++) {
        int32x4x2_t x = vtrnq_s32(vreinterpretq_s32_s16(a.val[i]), vreinterpretq_s32_s16(b.val[i]));
        int32x4x2_t y = vtrnq_s32(vreinterpretq_s32_s16(c.val[i]), vreinterpretq_s32_s16(d.val[i]));
        for (int j = 0; j < 2; j++) {
            int64x2_t lo = vreinterpretq_s64_s32(x.val[j]), hi = vreinterpretq_s64_s32(y.val[j]);
            out[i + 2*j] = vreinterpretq_s16_s64(vzip1q_s64(lo, hi));
            if (k >= 8) out[i + 2*j + 4] = vreinterpretq_s16_s64(vzip2q_s64(lo, hi));
        }
    }
}

// Largest coefficient magnitude in any intermediate linear combination of
// the two sparse 1-D transforms is below 1.42, even before Q14 rotations.
// Propagating an independent 0.5 error per rotation adds under 600. The
// absolute input sum limit leaves headroom for all 16-bit intermediates.
// Signed saturation before the sum also rejects oversized coefficients.
static av_always_inline int tr_dct2(uint16_t *restrict dst, int32_t *restrict coeff, int n, int k, int allow_bytes)
{
    int16x8_t in[32], tmp[64], out[32];
    uint32x4_t total = vdupq_n_u32(0);
    for (int x = 0; x < k; x += 8) {
        for (int y = 0; y < k; y++) {
            const int32_t *ptr = coeff + y*n + x;
            int16x4_t lo = vqmovn_s32(vld1q_s32(ptr));
            int16x8_t q = k == 4 ? vcombine_s16(lo, vdup_n_s16(0)) :
                                          vqmovn_high_s32(lo, vld1q_s32(ptr + 4));
            total = vpadalq_u16(total, vreinterpretq_u16_s16(vabsq_s16(q)));
            in[x/8*k + y] = q;
        }
    }
    unsigned norm = vaddvq_u32(total);
    if (norm > 16384) return 0;
    // Before rounding by 64, output magnitude <= 1.001 * norm + 600.
    // This threshold leaves room for all rounding errors in signed bytes.
    int bytes = allow_bytes && norm <= 7168;
    for (int y = 0; y < k; y++) memset(coeff + y*n, 0, k * sizeof(*coeff));
    for (int x = 0; x < k; x += 8) {
        tr_dct1(out, in + x/8*k, n, k);
        for (int y = 0; y < n; y += 8)
            tr_transpose(tmp + y/8*k + x, out + y, k);
    }
    for (int x = 0; x < n; x += 8) {
        tr_dct1(out, tmp + x/8*k, n, k);
        if (bytes) {
            for (int y = 0; y < n; ++y)
                vst1_s8((int8_t *)dst + y*n + x, vrshrn_n_s16(out[y], 6));
        } else {
            int16x8_t bias = vdupq_n_s16(2048);
            for (int y = 0; y < n; ++y) {
                int16x8_t v = vrsraq_n_s16(bias, out[y], 6);
                vst1q_s16((int16_t *)dst + y*n + x, v);
            }
        }
    }
    return 1 + bytes;
}

static av_noinline int tr_dct32_low(uint16_t *dst, int32_t *coeff, int bytes) {
    return tr_dct2(dst, coeff, 32, 4, bytes);
}
static av_noinline int tr_dct16_low(uint16_t *dst, int32_t *coeff, int bytes) {
    return tr_dct2(dst, coeff, 16, 4, bytes);
}
static av_noinline int tr_dct32_half(uint16_t *dst, int32_t *coeff, int bytes) {
    return tr_dct2(dst, coeff, 32, 16, bytes);
}
static av_noinline int tr_dct32_quarter(uint16_t *dst, int32_t *coeff, int bytes) {
    return tr_dct2(dst, coeff, 32, 8, bytes);
}
static av_noinline int tr_dct16_half(uint16_t *dst, int32_t *coeff, int bytes) {
    return tr_dct2(dst, coeff, 16, 8, bytes);
}


static av_always_inline int tr_dc(int32_t coeff, int shift)
{
    int64_t dc = coeff;
    dc = (dc * 11585 + 8192) >> 14;
    dc = (dc * 11585 + 8192) >> 14;
    return (dc + (1 << (shift-1))) >> shift;
}

static av_noinline int tr_reduced(uint16_t *restrict dst, int32_t *restrict coeff, int tx, int eob, int bytes)
{
    int n = 4 << tx;
    if (eob == 1) {
        int v = av_clip(2048 + tr_dc(*coeff, 6), 0, 4095);
        *coeff = 0;
        if (v == 2048) return -1;
        if (bytes && v >= 1920 && v <= 2175) {
            int8x16_t byte = vdupq_n_s8(v - 2048);
            for (int i = 0; i < n*n; i += 64) {
                vst1q_s8((int8_t *)dst + i, byte);
                vst1q_s8((int8_t *)dst + i + 16, byte);
                vst1q_s8((int8_t *)dst + i + 32, byte);
                vst1q_s8((int8_t *)dst + i + 48, byte);
            }
            return 2;
        }
        uint16x8_t data = vdupq_n_u16(v);
        for (int i = 0; i < n*n; i += 32) {
            vst1q_u16(dst + i, data);
            vst1q_u16(dst + i + 8, data);
            vst1q_u16(dst + i + 16, data);
            vst1q_u16(dst + i + 24, data);
        }
        return 1;
    }
    if (tx == TX_32X32) {
        // Default scan indices 0..8 are all in the first 4x4.
        if (eob <= 9) return tr_dct32_low(dst, coeff, bytes);
        if (eob <= 34) return tr_dct32_quarter(dst, coeff, bytes);
        if (eob <= 135) return tr_dct32_half(dst, coeff, bytes);
    } else if (eob <= 38) {
        if (eob <= 10) return tr_dct16_low(dst, coeff, bytes);
        return tr_dct16_half(dst, coeff, bytes);
    }
    return 0;

}



_Thread_local TrTile *tr_current;
static VP9DSPContext tr_wide;

void tr_init_dsp(void)
{
    // A 10-bit dummy predictor of 512 would clip some real residuals.
    // A 12-bit target centered on 2048 preserves the entire useful range
    // [-1023,1023]. Final reconstruction clips only after adding prediction.
    tr_init_scans();
    ff_vp9dsp_init(&tr_wide, 12, 1);
}

void tr_filter_table(int32_t *dst)
{
    for (int kernel = 0; kernel < 3; ++kernel)
        for (int phase = 0; phase < 16; ++phase)
            for (int tap = 0; tap < 8; ++tap)
                *dst++ = ff_vp9_subpel_filters[kernel][phase][tap];
}

static uint32_t tr_motion(const VP9Block *b, int ref, int uv, int x, int y)
{
    int sub = !uv && b->bs > BS_8x8 ? (y >> 2) * 2 + (x >> 2) : 0;
    int mx = b->mv[sub][ref].x, my = b->mv[sub][ref].y;
    if (uv && b->bs > BS_8x8) {
        // decode_mode duplicates both vectors of 8x4 and 4x8 partitions.
        for (int i = 1; i < 4; ++i) {
            mx += b->mv[i][ref].x;
            my += b->mv[i][ref].y;
        }
        mx = ROUNDED_DIV(mx, 4);
        my = ROUNDED_DIV(my, 4);
    }
    return (uint16_t)mx | ((uint32_t)(uint16_t)my << 16);
}

// Each 4x4 entry stores an epoch and a dependency level. Starting max()
// at the new epoch ignores stale dependencies without clearing the map.
// Tiles never read left of their own start. The top-right extension cannot
// cross a coding block, so neighboring tile jobs are independent.
static av_always_inline int tr_intra(TrTile *t, int x, int y, int w, int h, int tx, int mode,
                    int top, int left, int right, int residual)
{
    int pitch = t->width >> 2;
    uint32_t *d = t->depth + (y >> 2) * pitch + (x >> 2);
    uint32_t level = t->epoch;
    if (top && mode != HOR_PRED && mode != HOR_UP_PRED) {
        int more = !tx && right &&
                   (mode == DIAG_DOWN_LEFT_PRED || mode == VERT_LEFT_PRED);
        for (int i = 0; i < (w >> 2) + more; ++i)
            level = FFMAX(level, d[i - pitch]);
    }
    if (left && mode != VERT_PRED && mode != DIAG_DOWN_LEFT_PRED && mode != VERT_LEFT_PRED)
        for (int i = 0; i < (h >> 2); ++i)
            level = FFMAX(level, d[i * pitch - 1]);
    if (left && top && ((mode >= DIAG_DOWN_RIGHT_PRED && mode <= HOR_DOWN_PRED) ||
                        mode == TM_VP8_PRED))
        level = FFMAX(level, d[-pitch - 1]);
    if (!(++level & UINT16_MAX))
        return AVERROR_INVALIDDATA;
    for (int j = 0; j < (h >> 2); ++j)
        for (int i = 0; i < (w >> 2); ++i)
            d[j * pitch + i] = level;
    tr_emit(t, 2 + (level & UINT16_MAX), x, y, mode | (tx << 4) | (top << 6) |
            (left << 7) | (right << 8), residual);
    return 0;
}


// Eight 8-point inverse cosine transforms. The two rounded rotations
// use the same Q14 constants and rounding points as FFmpeg idct8_1d.
static av_always_inline void tr_dct8_1d(int16x8_t *restrict out,
                                       const int16x8_t *restrict in, int k)
{
    int16x8_t a, b, c, d, e, f, g, h;
    if (k == 4) {
        a = b = vqrdmulhq_n_s16(in[0], 2 * 11585);
        c = vqrdmulhq_n_s16(in[2], 2 * 6270);
        d = vqrdmulhq_n_s16(in[2], 2 * 15137);
        e = vqrdmulhq_n_s16(in[1], 2 * 3196);
        f = vqrdmulhq_n_s16(in[3], -2 * 9102);
        g = vqrdmulhq_n_s16(in[3], 2 * 13623);
        h = vqrdmulhq_n_s16(in[1], 2 * 16069);
    } else {
        a = vqrdmulhq_n_s16(in[0] + in[4], 2 * 11585);
        b = vqrdmulhq_n_s16(in[0] - in[4], 2 * 11585);
        c = tr_rotate(in[2], 6270, in[6], -15137);
        d = tr_rotate(in[2], 15137, in[6], 6270);
        e = tr_rotate(in[1], 3196, in[7], -16069);
        f = tr_rotate(in[5], 13623, in[3], -9102);
        g = tr_rotate(in[5], 9102, in[3], 13623);
        h = tr_rotate(in[1], 16069, in[7], 3196);
    }
    int16x8_t p = vqrdmulhq_n_s16((h-g) - (e-f), 2 * 11585);
    int16x8_t q = vqrdmulhq_n_s16((h-g) + (e-f), 2 * 11585);
    out[0] = (a+d) + (h+g);
    out[1] = (b+c) + q;
    out[2] = (b-c) + p;
    out[3] = (a-d) + (e+f);
    out[4] = (a-d) - (e+f);
    out[5] = (b-c) - p;
    out[6] = (b+c) - q;
    out[7] = (a+d) - (h+g);
}

// Each final 1-D weight has magnitude below one. Rounding can add one
// unit to the even branch and at most 4*0.5*11585/16384+0.5 to the odd.
// Two passes therefore add less than 8*3+3=27. Limiting the input L1
// norm to 4000 keeps every rounded output in [-126,126] after /32, and
// even the largest unscaled intermediate sum fits signed 16 bits.
static av_always_inline int tr_ac8(int8_t *restrict dst, int side,
                                   const int32_t *restrict coeff, int k)
{
    int16x8_t in[8], tmp[8];
    uint32x4_t total = vdupq_n_u32(0);
    for (int y = 0; y < k; y++) {
        const int32_t *row = coeff + y*8;
        int16x4_t lo = vqmovn_s32(vld1q_s32(row));
        in[y] = k == 4 ? vcombine_s16(lo, vdup_n_s16(0)) :
                         vqmovn_high_s32(lo, vld1q_s32(row + 4));
        total = vpadalq_u16(total, vreinterpretq_u16_s16(vabsq_s16(in[y])));
    }
    if (vaddvq_u32(total) > 4000) return 0;
    tr_dct8_1d(tmp, in, k);
    tr_transpose(in, tmp, k);
    tr_dct8_1d(tmp, in, k);
    for (int y = 0; y < 8; y++)
        vst1_s8(dst + y*side, vrshrn_n_s16(tmp[y], 5));
    return 1;
}

static av_noinline int tr_byte8(int8_t *restrict dst, int side,
                                const int32_t *restrict coeff, int eob)
{
    if (eob <= 1) {
        int dc = eob ? tr_dc(*coeff, 5) : 0;
        if ((unsigned)(dc + 128) >= 256) return 0;
        for (int y = 0; y < 8; y++)
            vst1_s8(dst + y*side, vdup_n_s8(dc));
        return 1;
    }
    // The first 12 entries of the default VP9 8x8 scan fit in 4x4.
    if (eob <= 12) return tr_ac8(dst, side, coeff, 4);
    return tr_ac8(dst, side, coeff, 8);
}

// A motion job covers one 8x8 transform or a 2x2 group. Delay coefficient
// clears until the whole job fits the signed-byte payload. Otherwise the
// original wide transform can retry at the same address.
static av_noinline int tr_inter8(TrTile *t, const uint8_t *ends,
                                 int32_t *base, int cols, int side)
{
    if (side == 8 ? !ends[0] : !(ends[0] | ends[4] | ends[4*cols] | ends[4*cols + 4]))
        return 0;
    unsigned start = FFMAX(4u, ((unsigned)t->pos + 3u) & ~3u);
    unsigned end = start + side*side/4;
    if (t->pos < 0 || t->pos > t->limit || end > (unsigned)t->limit || end > (1u << 24))
        return -1;
    int8_t *dst = (int8_t *)(t->input + start);
    if (!tr_byte8(dst, side, base, ends[0])) return -1;
    if (side == 16) {
        for (int i = 1; i < 4; i++) {
            int offset = (i >> 1)*cols + (i & 1);
            int8_t *block = dst + (i >> 1)*128 + (i & 1)*8;
            if (!tr_byte8(block, 16, base + offset*64, ends[offset*4]))
                return -1;
        }
    }
    int count = side == 16 ? 4 : 1;
    for (int i = 0; i < count; i++) {
        int offset = (i >> 1)*cols + (i & 1);
        int32_t *p = base + offset*64;
        int eob = ends[offset*4];
        if (!eob) continue;
        if (eob == 1) *p = 0;
        else if (eob <= 12) {
            for (int y = 0; y < 4; y++) memset(p + y*8, 0, 4*sizeof(*p));
        } else memset(p, 0, 64*sizeof(*p));
    }
    t->pos = end;
    return start | (1 << 30);
}

// A region can pack multiple small transforms into one motion command or
// split a 32x32 transform among four 16x16 motion commands. Reserve space
// only on the first nonempty transform. Pad the full square even at edges.
static int tr_residual(TrTile *t, VP9TileData *td, int plane, int tx, int type,
                       int x, int y, int w, int h, int side)
{
    const uint8_t *ends = plane ? td->uveob[plane - 1] : td->eob;
    int16_t *base = plane ? td->uvblock[plane - 1] : td->block;
    int dim = 4 << tx;
    int cols = (w + dim - 1) >> (2 + tx);
    if (tx == TX_8X8 && !td->b->intra && x + side <= w && y + side <= h) {
        int i = ((y >> 3)*cols + (x >> 3)) << 2;
        int status = tr_inter8(t, ends + i, (int32_t *)(base + i*32), cols, side);
        if (status >= 0) return status;
    }
    int offset = 0;
    for (int j = y; j < FFMIN(y + side, h); j += dim) {
        for (int i = x; i < FFMIN(x + side, w); i += dim) {
            int n = (((j >> (2 + tx)) * cols) + (i >> (2 + tx))) << (2 * tx);
            int eob = tx > TX_8X8 ? AV_RN16A(ends + n) : ends[n];
            if (!eob)
                continue;
            if (!offset) {
                unsigned start = FFMAX(4u, ((unsigned)t->pos + 3u) & ~3u);
                int words = side * side / 2;
                if (t->pos < 0 || t->pos > t->limit || start + words > (unsigned)t->limit ||
                    start + words > (1u << 24))
                    return AVERROR(ENOSPC);
                if (tx >= TX_16X16 && type == DCT_DCT && dim == side) {
                    int r = tr_reduced((uint16_t *)(t->input + start), (int32_t *)(base + n * 32), tx, eob, !td->b->intra);
                    if (r < 0) return 0;
                    if (r > 0) {
                        t->pos = start + (words >> (r - 1));
                        return start | ((r - 1) << 30);
                    }
                }
                offset = start;
                t->pos = offset + words;
                for (int k = 0; k < words; ++k)
                    t->input[offset + k] = 0x08000800u;
            }
            int pos = offset + ((j - y) * side + i - x) / 2;
            int index = tx + 4 * td->s->s.h.lossless;
            tr_wide.itxfm_add[index][type]((uint8_t *)(t->input + pos), side * 2,
                                            base + n * 32, eob);
        }
    }
    return offset;
}

// Inter predictions in a tile do not depend on any other tile. Store
// common batches straight in the mapped input, bypassing the per-record
// C++ callback, vector growth and the serial copy before queue submission.
static av_always_inline void tr_inter(TrTile *t, int k, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    uint32_t *p = t->next[k];
    if (p == t->end[k]) {
        tr_emit(t, k, a, b, c, d);
        return;
    }
    p[0] = a; p[1] = b; p[2] = c; p[3] = d;
    t->next[k] = p + 4;
}

// A single-reference tile whose entire footprint is in one plane can
// use the same precomputed gather centers and tap indices as a 32x32.
// Only those commands enter the 4/8/16 direct spans. Keep the general
// format for borders, compound motion, and any spill into a batch.
static av_always_inline void tr_pred(TrTile *t, int visible_width, int k, uint32_t a,
                                      uint32_t mv0, uint32_t mv1, uint32_t residual)
{
    // A complete uncropped 16x16 with two stationary references can
    // read both frames at its output coordinates. Zero motion also
    // retains the original command format if this direct span fills.
    if (k==2 && !(mv0 | mv1) && ((a >> 27) & 3) != 3 && visible_width == t->width) {
        tr_inter(t, k, a, 0, 0, residual);
        return;
    }
    if (t->next[k] < t->end[k] && ((a >> 27) & 3) == 3) {
        int x = a & 4095, y = (a >> 12) & 8191;
        int uv = y >= t->height, scale = uv ? 1 : 2;
        int mx = (int16_t)mv0 * scale, my = (int16_t)(mv0 >> 16) * scale;
        int px = mx & 15, py = my & 15;
        int sx = x + (mx >> 4) - (px ? 3 : 0), sy = y + (my >> 4) - (py ? 3 : 0);
        int left = uv && x >= t->width / 2 ? t->width / 2 : 0;
        int top = uv ? t->height : 0;
        int size = 4 << k;
        if (sx >= left && sy >= top &&
            sx + size + (px ? 8 : 0) <= left + (visible_width >> uv) &&
            sy + size + (py ? 8 : 0) <= top + (t->height >> uv)) {
            int kernel = a >> 29;
            mv0 = (sx + 1) | ((sy + 1) << 16);
            mv1 = (px ? 2 * (kernel * 16 + px) : 0) |
                 ((py ? 2 * (kernel * 16 + py) : 0) << 8);
            tr_inter(t, k, a, mv0, mv1, residual);
            return;
        }
    }
    tr_emit(t, k, a, mv0, mv1, residual);
}

// Common inter case. All partitions share one (or one pair of) motion
// vectors. Large transforms already match the payload shape, so avoid
// generic transform indexing and residual subdivision.
static av_always_inline int tr_full(TrTile *t, VP9TileData *td, int p,
                                    uint32_t origin, int w, int h, int tx,
                                    int batch, uint32_t mv0, uint32_t mv1)
{
    // Whole single-reference 32x32 blocks with an in-plane filter halo.
    // Store the source origin, including the textureGather center offset,
    // and the two precomputed vec4 coefficient indices.
    int big = 0;
    unsigned source = 0, phases = 0;
    // This fourth span never spills into the regular intra command batches.
    if (!td->b->comp && !((w | h) & 31) && (td->b->skip || tx == TX_32X32) &&
        t->end[3] - t->next[3] >= (w * h) / 256) {
        int uv = !!p, scale = uv ? 1 : 2;
        int mx = (int16_t)mv0 * scale, my = (int16_t)(mv0 >> 16) * scale;
        int px = mx & 15, py = my & 15;
        int sx = (int)(origin & 4095) + (mx >> 4) - (px ? 3 : 0);
        int sy = (int)((origin >> 12) & 8191) + (my >> 4) - (py ? 3 : 0);
        int left = p == 2 ? t->width / 2 : 0, top = uv ? t->height : 0;
        if (sx >= left && sy >= top &&
            sx + w + (px ? 8 : 0) <= left + (td->s->w >> uv) &&
            sy + h + (py ? 8 : 0) <= top + (t->height >> uv)) {
            int kernel = origin >> 29;
            source = (sx + 1) | ((sy + 1) << 16);
            phases = (px ? 2 * (kernel * 16 + px) : 0) |
                     ((py ? 2 * (kernel * 16 + py) : 0) << 8);
            big = 1;
        }
    }
    if (td->b->skip && big) {
        for (int y = 0; y < h; y += 32)
            for (int x = 0; x < w; x += 32)
                tr_inter(t, 3, origin + (y << 12) + x, source + (y << 16) + x, phases, 0);
        return 0;
    }
    if (td->b->skip) {
        int d = 4 << batch;
        for (int y = 0; y < h; y += d)
            for (int x = 0; x < w; x += d)
                tr_pred(t, td->s->w, batch, origin + (y << 12) + x, mv0, mv1, 0);
        return 0;
    }

    const uint8_t *ends = p ? td->uveob[p - 1] : td->eob;
    int16_t *base = p ? td->uvblock[p - 1] : td->block;
    int n = 4 << tx;
    int idx = 0, step = 1 << (2*tx);
    for (int y = 0; y < h; y += n) {
        for (int x = 0; x < w; x += n, idx += step) {
            uint32_t a = origin + (y << 12) + x;
            int eob = AV_RN16A(ends + idx);
            uint32_t payload = 0;
            int dx = 0;
            // A whole inter transform containing only DC needs a single
            // repeated signed-byte row. No new upload and no shader branch.
            if (eob == 1) {
                int32_t *coeff = (int32_t *)(base + idx * 32);
                int delta = tr_dc(*coeff, 6);
                if ((unsigned)(delta + 128) < 256) {
                    *coeff = 0;
                    if (delta)
                        payload = 0x80000000u | (TR_DC_BASE + 4 * (uint8_t)delta);
                    eob = 0;
                }
            }
            if (eob) {
                unsigned start = t->pos;
                int words = n*n/2;
                if (start > (1u << 24) - words || start + words > t->limit)
                    return AVERROR(ENOSPC);
                uint32_t *data = t->input + start;
                int16_t *coeff = base + idx * 32;
                int r = tr_reduced((uint16_t *)data, (int32_t *)coeff, tx, eob, 1);
                if (!r) {
                    for (int i = 0; i < words; i++) data[i] = 0x08000800u;
                    tr_wide.itxfm_add[tx][DCT_DCT]((uint8_t *)data, n*2, coeff, eob);
                    r = 1;
                }
                if (r > 0) {
                    int packed = r - 1;
                    t->pos = start + (words >> packed);
                    dx = 8 >> packed;
                    payload = start | (n << 24) | ((uint32_t)packed << 31);
                }
            }
            if (big) {
                tr_inter(t, 3, a, source + (y << 16) + x, phases, payload);
                continue;
            }
            tr_pred(t, td->s->w, 2, a, mv0, mv1, payload);
            if (n == 32) {
                tr_pred(t, td->s->w, 2, a + 16, mv0, mv1, payload + dx);
                tr_pred(t, td->s->w, 2, a + (16 << 12), mv0, mv1, payload + 32*dx);
                tr_pred(t, td->s->w, 2, a + (16 << 12) + 16, mv0, mv1, payload + 33*dx);
            }
        }
    }
    return 0;
}

// Skipped square blocks have one motion vector, no residual, and one
// output command per plane. Both chroma planes share the same footprint.
// The luma footprint lies inside twice that chroma footprint. Per axis,
// an integral chroma motion doubles exactly. For fractional chroma the
// luma start is 3, 4 or 7 samples after twice the chroma start and its
// added halo is at most 8 samples, within the doubled 16-sample halo.
static av_always_inline int tr_skip_square(TrTile *t, const VP9TileData *td, uint32_t flags)
{
    const VP9Block *b = td->b;
    const VP9Context *s = td->s;
    int k = b->bs == BS_8x8 ? 0 : b->bs == BS_16x16 ? 1 : 2;
    int n = 4 << k;
    if (td->col + (1 << k) > s->cols || td->row + (1 << k) > s->rows ||
        t->end[k] - t->next[k] < 8 || t->end[k+1] - t->next[k+1] < 4)
        return 0;
    int x = td->col * 4, y = td->row * 4;
    int mx = b->mv[0][0].x, my = b->mv[0][0].y;
    int px = mx & 15, py = my & 15;
    int sx = x + (mx >> 4) - (px ? 3 : 0);
    int sy = y + (my >> 4) - (py ? 3 : 0);
    if (sx < 0 || sy < 0 || sx + n + (px ? 8 : 0) > (s->w >> 1) ||
        sy + n + (py ? 8 : 0) > (t->height >> 1))
        return 0;
    int lx = 2*x + (mx >> 3) - ((px & 7) ? 3 : 0);
    int ly = 2*y + (my >> 3) - ((py & 7) ? 3 : 0);
    unsigned kernel = (flags >> 29) * 32;
    uint32_t cp = (px ? kernel + px*2 : 0) | ((py ? kernel + py*2 : 0) << 8);
    uint32_t lp = ((px & 7) ? kernel + (px & 7)*4 : 0) |
                  (((py & 7) ? kernel + (py & 7)*4 : 0) << 8);
    uint32_t ydst = flags | (y << 13) | (x << 1);
    uint32_t ysrc = (lx + 1) | ((ly + 1) << 16);
    uint32_t udst = flags | ((y + t->height) << 12) | x;
    uint32_t usrc = (sx + 1) | ((sy + t->height + 1) << 16);
    unsigned offset = t->width >> 1;
    uint32_t *uv = t->next[k], *luma = t->next[k+1];
    luma[0] = ydst; luma[1] = ysrc; luma[2] = lp; luma[3] = 0;
    uv[0] = udst; uv[1] = usrc; uv[2] = cp; uv[3] = 0;
    uv[4] = udst + offset; uv[5] = usrc + offset; uv[6] = cp; uv[7] = 0;
    t->next[k] = uv + 8;
    t->next[k+1] = luma + 4;
    return 1;
}


// Intra command sizes already match their transform. Each record reads
// at most one EOB entry, including transforms clipped at the frame edge.
static av_always_inline int tr_intra_residual(TrTile *t, VP9TileData *td, int p,
                                              int tx, int type, int idx)
{
    const uint8_t *ends = p ? td->uveob[p-1] : td->eob;
    int eob = tx > TX_8X8 ? AV_RN16A(ends + idx) : ends[idx];
    if (!eob) return 0;
    unsigned start = FFMAX(4u, ((unsigned)t->pos + 3u) & ~3u);
    int side = 4 << tx;
    unsigned end = start + side*side/2;
    if (t->pos < 0 || t->pos > t->limit || end > (unsigned)t->limit || end > (1u << 24))
        return AVERROR(ENOSPC);
    uint16_t *data = (uint16_t *)(t->input + start);
    int32_t *coeff = (int32_t *)(p ? td->uvblock[p-1] : td->block) + idx*16;
    int done = 0;
    if (type == DCT_DCT && !td->s->s.h.lossless) {
        if (tx >= TX_16X16) {
            done = tr_reduced(data, coeff, tx, eob, 0);
            if (done < 0) return 0;
        } else if (eob == 1) {
            int delta = av_clip(2048 + tr_dc(*coeff, 4 + tx), 0, 4095);
            *coeff = 0;
            for (int i = 0; i < side*side; i += 8)
                vst1q_u16(data+i, vdupq_n_u16(delta));
            done = 1;
        }
    }
    if (!done) {
        for (int i = 0; i < side*side/2; ++i) t->input[start+i] = 0x08000800u;
        int index = tx + 4*td->s->s.h.lossless;
        tr_wide.itxfm_add[index][type]((uint8_t *)data, side*2, (int16_t *)coeff, eob);
    }
    t->pos = end;
    return start;
}

static av_always_inline int tr_intra_plane_body(TrTile *t, VP9TileData *td, int p, int tx,
                                      int ox, int oy, int w, int h)
{
    const VP9Block *b = td->b;
    int side = 4 << tx, idx = 0;
    for (int y = 0; y < h; y += side) {
        for (int x = 0; x < w; x += side, idx += 1 << (2*tx)) {
            int sub = b->bs > BS_8x8 && !tx ? (y >> 2)*2 + (x >> 2) : 0;
            int mode = p ? b->uvmode : b->mode[sub];
            int type = p ? DCT_DCT : ff_vp9_intra_txfm_type[mode];
            int r = b->skip ? 0 : tr_intra_residual(t, td, p, tx, type, idx);
            if (r < 0) return r;
            int top = td->row || y, left = td->col > td->tile_col_start || x;
            int status = !tx ?
                tr_intra(t, ox+x, oy+y, 4, 4, 0, mode, top, left, x+4 < w, r) :
                tr_intra(t, ox+x, oy+y, FFMIN(w-x, side), FFMIN(h-y, side),
                         tx, mode, top, left, x+4 < w, r);
            if (status < 0) return status;
        }
    }
    return 0;
}

static av_noinline int tr_intra_plane(TrTile *t, VP9TileData *td, int p, int tx,
                                      int ox, int oy, int w, int h)
{
    if (!tx) return tr_intra_plane_body(t, td, p, 0, ox, oy, w, h);
    return tr_intra_plane_body(t, td, p, tx, ox, oy, w, h);
}

static int tr_record(VP9TileData *td)
{
    TrTile *t = tr_current;
    const VP9Block *b = td->b;
    const VP9Context *s = td->s;
    uint32_t flags = 0;
    if (!b->intra) {
        if (s->mvscale[b->ref[0]][0] || (b->comp && s->mvscale[b->ref[1]][0]) ||
            b->filter > FILTER_BILINEAR)
            return AVERROR(ENOSYS);
        // Chroma follows luma in the same image. A 2160x3840 portrait
        // picture needs 13 bits for its 5760 rows. x remains 12 bits.
        flags = (b->ref[0] << 25) | ((b->comp ? b->ref[1] : 3) << 27) |
                ((uint32_t)b->filter << 29);
        if (b->skip && !b->comp &&
            (b->bs == BS_8x8 || b->bs == BS_16x16 || b->bs == BS_32x32) &&
            tr_skip_square(t, td, flags))
            return 0;
    }
    for (int p = 0; p < 3; ++p) {
        int uv = !!p, scale = 8 >> uv;
        int bw = ff_vp9_bwh_tab[1][b->bs][0] * scale;
        int bh = ff_vp9_bwh_tab[1][b->bs][1] * scale;
        int w = FFMIN(bw, (s->cols - td->col) * scale);
        int h = FFMIN(bh, (s->rows - td->row) * scale);
        int ox = td->col * scale + (p == 2 ? t->width / 2 : 0);
        int oy = td->row * scale + (uv ? t->height : 0);
        int tx = uv ? b->uvtx : b->tx;
        if (b->intra) {
            int status = tr_intra_plane(t, td, p, tx, ox, oy, w, h);
            if (status < 0) return status;
            continue;
        }
        int batch = (w | h) & 4 ? 0 : (w | h) & 8 ? 1 : 2;
        if (!uv && b->bs > BS_8x8)
            batch = 0;
        if (b->bs <= BS_8x8 && (b->skip ||
            (tx >= TX_16X16 && !((w | h) & ((4 << tx) - 1))))) {
            uint32_t pos = flags | ox | (oy << 12);
            int status = tr_full(t, td, p, pos, w, h, tx, batch,
                                 tr_motion(b, 0, 0, 0, 0),
                                 b->comp ? tr_motion(b, 1, 0, 0, 0) : 0);
            if (status < 0) return status;
            continue;
        }
        // One 4x4 or 8x8 inter transform can be the whole plane of
        // this block. Zero/DC-only residuals need no scratch allocation.
        if (b->bs <= BS_8x8 && tx < TX_16X16 && !s->s.h.lossless &&
            w == (4 << tx) && h == w) {
            int eob = uv ? td->uveob[p-1][0] : td->eob[0];
            if (eob <= 1) {
                int32_t *coeff = (int32_t *)(uv ? td->uvblock[p-1] : td->block);
                int dc = eob ? tr_dc(*coeff, 4 + tx) : 0;
                if ((unsigned)(dc + 128) < 256) {
                    if (eob) *coeff = 0;
                    uint32_t r = dc ? 0x80000000u | (TR_DC_BASE + 4 * (uint8_t)dc) : 0;
                    tr_pred(t, s->w, batch, flags | ox | (oy << 12),
                            tr_motion(b, 0, 0, 0, 0),
                            b->comp ? tr_motion(b, 1, 0, 0, 0) : 0, r);
                    continue;
                }
            }
        }
        int size = 4 << batch;
        int side = FFMAX(4 << tx, size);
        for (int y = 0; y < h; y += side) {
            for (int x = 0; x < w; x += side) {
                int r = b->skip ? 0 : tr_residual(t, td, p, tx, DCT_DCT, x, y, w, h, side);
                if (r < 0) return r;
                uint32_t mv0 = tr_motion(b, 0, uv, x, y);
                uint32_t mv1 = b->comp ? tr_motion(b, 1, uv, x, y) : 0;
                for (int j = y; j < FFMIN(y + side, h); j += size) {
                    for (int i = x; i < FFMIN(x + side, w); i += size) {
                        uint32_t payload = 0;
                        if (r) {
                            int packed = r >> 30;
                            int sample = (j - y) * side + i - x;
                            payload = ((r & 0xffffff) + (sample >> (1 + packed))) |
                                      (side << 24) | ((uint32_t)packed << 31);
                        }
                        tr_pred(t, s->w, batch, flags | (ox + i) | ((oy + j) << 12),
                                mv0, mv1, payload);
                    }
                }
            }
        }
    }
    return 0;
}
