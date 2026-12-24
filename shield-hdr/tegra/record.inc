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

// The low k inputs are present (k <= n/2, 3*n/4 or n).
// For n=16, a 32-point IDCT with zero odd coefficients is identical
// up to the output reversal.
static av_always_inline void tr_dct1(int16x8_t *restrict dst,
                                     const int16x8_t *restrict src, int n, int k)
{
    int16x8_t zero = vdupq_n_s16(0);
    int16x8_t d0 = tr_constants((int16x8_t){2 * 11585, 2 * 804, 2 * 16364, 2 * 1606, 2 * 16305, -2 * 2404, 2 * 16207, 2 * 3196});
    int16x8_t r0 = tr_constants((int16x8_t){6270, -15137, 15137, -6270, 3196, -16069, 16069, -3196});
    int16x8_t r1 = tr_constants((int16x8_t){13623, -9102, 9102, -13623});
    int16x8_t t0a, t1a, t2a, t3a, t4a, t5a, t6a, t7a;
    int16x8_t t8a, t9a, t10a, t11a, t12a, t13a, t14a, t15a;
    int16x8_t t16a, t17a, t18a, t19a, t20a, t21a, t22a, t23a;
    int16x8_t t24a, t25a, t26a, t27a, t28a, t29a, t30a, t31a;
    // The first rotation pairs frequency i with 32-i. With only the
    // lower half present, every such pair has at most one nonzero term.
    if (k <= n/2) {
        int16x8_t d1 = tr_constants((int16x8_t){2 * 16069, 2 * 3981, 2 * 15893, -2 * 4756, 2 * 15679, -2 * 5520, 2 * 15426, 2 * 6270});
        int16x8_t d2 = tr_constants((int16x8_t){2 * 15137, 2 * 7005, 2 * 14811, 2 * 7723, 2 * 14449, -2 * 8423, 2 * 14053, -2 * 9102});
        int16x8_t d3 = tr_constants((int16x8_t){2 * 13623, 2 * 9760, 2 * 13160, -2 * 10394, 2 * 12665, -2 * 11003, 2 * 12140});
        // SQRDMULH can set the cumulative saturation flag. Clang can keep
        // even a multiply of a compile-time zero. Omit absent inputs explicitly.
#define TR_FIRST(i, c) \
        (n == 16 ? (((i) & 1) || (i)/2 >= k ? zero : vqrdmulhq_n_s16(src[(i)/2], (c))) : \
                  ((i) >= k ? zero : vqrdmulhq_n_s16(src[i], (c))))
        t0a = TR_FIRST(0, vgetq_lane_s16(d0, 0));
        t1a = TR_FIRST(0, vgetq_lane_s16(d0, 0));
        t2a = TR_FIRST(8, vgetq_lane_s16(d1, 7));
        t3a = TR_FIRST(8, vgetq_lane_s16(d2, 0));
        t4a = TR_FIRST(4, vgetq_lane_s16(d0, 7));
        t7a = TR_FIRST(4, vgetq_lane_s16(d1, 0));
        t5a = TR_FIRST(12, vgetq_lane_s16(d2, 7));
        t6a = TR_FIRST(12, vgetq_lane_s16(d3, 0));
        t8a = TR_FIRST(2, vgetq_lane_s16(d0, 3));
        t15a = TR_FIRST(2, vgetq_lane_s16(d0, 4));
        t9a = TR_FIRST(14, vgetq_lane_s16(d3, 3));
        t14a = TR_FIRST(14, vgetq_lane_s16(d3, 4));
        t10a = TR_FIRST(10, vgetq_lane_s16(d2, 3));
        t13a = TR_FIRST(10, vgetq_lane_s16(d2, 4));
        t11a = TR_FIRST(6, vgetq_lane_s16(d1, 3));
        t12a = TR_FIRST(6, vgetq_lane_s16(d1, 4));
        t16a = TR_FIRST(1, vgetq_lane_s16(d0, 1));
        t31a = TR_FIRST(1, vgetq_lane_s16(d0, 2));
        t17a = TR_FIRST(15, vgetq_lane_s16(d3, 5));
        t30a = TR_FIRST(15, vgetq_lane_s16(d3, 6));
        t18a = TR_FIRST(9, vgetq_lane_s16(d2, 1));
        t29a = TR_FIRST(9, vgetq_lane_s16(d2, 2));
        t19a = TR_FIRST(7, vgetq_lane_s16(d1, 5));
        t28a = TR_FIRST(7, vgetq_lane_s16(d1, 6));
        t20a = TR_FIRST(5, vgetq_lane_s16(d1, 1));
        t27a = TR_FIRST(5, vgetq_lane_s16(d1, 2));
        t21a = TR_FIRST(11, vgetq_lane_s16(d2, 5));
        t26a = TR_FIRST(11, vgetq_lane_s16(d2, 6));
        t22a = TR_FIRST(13, vgetq_lane_s16(d3, 1));
        t25a = TR_FIRST(13, vgetq_lane_s16(d3, 2));
        t23a = TR_FIRST(3, vgetq_lane_s16(d0, 5));
        t24a = TR_FIRST(3, vgetq_lane_s16(d0, 6));
    } else {
        int16x8_t e0 = tr_constants((int16x8_t){1606, -16305, 16305, 12665, -10394, 10394, 7723, -14449});
        int16x8_t e1 = tr_constants((int16x8_t){14449, 15679, -4756, 4756, 804, -16364, 16364, 12140});
        int16x8_t e2 = tr_constants((int16x8_t){-11003, 11003, 7005, -14811, 14811, 15426, -5520, 5520});
        int16x8_t e3 = tr_constants((int16x8_t){3981, -15893, 15893, 14053, -8423, 8423, 9760, -13160});
        int16x8_t e4 = tr_constants((int16x8_t){13160, 16207, -2404, 2404});
#define TR_INPUT(i) (src[n == 16 ? (i)/2 : (i)])
        t0a = vqrdmulhq_n_s16(TR_INPUT(0) + TR_INPUT(16), vgetq_lane_s16(d0, 0));
        t1a = vqrdmulhq_n_s16(TR_INPUT(0) - TR_INPUT(16), vgetq_lane_s16(d0, 0));
        t5a = tr_rotate(TR_INPUT(20), vgetq_lane_s16(r1, 0), TR_INPUT(12), vgetq_lane_s16(r1, 1));
        t6a = tr_rotate(TR_INPUT(20), vgetq_lane_s16(r1, 2), TR_INPUT(12), vgetq_lane_s16(r1, 0));
        t9a = tr_rotate(TR_INPUT(18), vgetq_lane_s16(e0, 3), TR_INPUT(14), vgetq_lane_s16(e0, 4));
        t14a = tr_rotate(TR_INPUT(18), vgetq_lane_s16(e0, 5), TR_INPUT(14), vgetq_lane_s16(e0, 3));
        t10a = tr_rotate(TR_INPUT(10), vgetq_lane_s16(e0, 6), TR_INPUT(22), vgetq_lane_s16(e0, 7));
        t13a = tr_rotate(TR_INPUT(10), vgetq_lane_s16(e1, 0), TR_INPUT(22), vgetq_lane_s16(e0, 6));
        t17a = n == 16 ? zero : tr_rotate(TR_INPUT(17), vgetq_lane_s16(e1, 7), TR_INPUT(15), vgetq_lane_s16(e2, 0));
        t30a = n == 16 ? zero : tr_rotate(TR_INPUT(17), vgetq_lane_s16(e2, 1), TR_INPUT(15), vgetq_lane_s16(e1, 7));
        t18a = n == 16 ? zero : tr_rotate(TR_INPUT(9), vgetq_lane_s16(e2, 2), TR_INPUT(23), vgetq_lane_s16(e2, 3));
        t29a = n == 16 ? zero : tr_rotate(TR_INPUT(9), vgetq_lane_s16(e2, 4), TR_INPUT(23), vgetq_lane_s16(e2, 2));
        t21a = n == 16 ? zero : tr_rotate(TR_INPUT(21), vgetq_lane_s16(e3, 3), TR_INPUT(11), vgetq_lane_s16(e3, 4));
        t26a = n == 16 ? zero : tr_rotate(TR_INPUT(21), vgetq_lane_s16(e3, 5), TR_INPUT(11), vgetq_lane_s16(e3, 3));
        t22a = n == 16 ? zero : tr_rotate(TR_INPUT(13), vgetq_lane_s16(e3, 6), TR_INPUT(19), vgetq_lane_s16(e3, 7));
        t25a = n == 16 ? zero : tr_rotate(TR_INPUT(13), vgetq_lane_s16(e4, 0), TR_INPUT(19), vgetq_lane_s16(e3, 6));
        // For k == 3*n/4 the upper quarter is absent. These pairs
        // alone can use the single-term rotation from the sparse case.
        if (k == 3*n/4) {
            int16x8_t d1 = tr_constants((int16x8_t){2 * 16069, 2 * 3981, 2 * 15893, -2 * 4756, 2 * 15679, -2 * 5520, 2 * 15426, 2 * 6270});
            int16x8_t d2 = tr_constants((int16x8_t){2 * 15137, 2 * 7005, 2 * 14811, 2 * 7723, 2 * 14449, -2 * 8423, 2 * 14053, -2 * 9102});
            t2a = TR_FIRST(8, vgetq_lane_s16(d1, 7));
            t3a = TR_FIRST(8, vgetq_lane_s16(d2, 0));
            t4a = TR_FIRST(4, vgetq_lane_s16(d0, 7));
            t7a = TR_FIRST(4, vgetq_lane_s16(d1, 0));
            t8a = TR_FIRST(2, vgetq_lane_s16(d0, 3));
            t15a = TR_FIRST(2, vgetq_lane_s16(d0, 4));
            t11a = TR_FIRST(6, vgetq_lane_s16(d1, 3));
            t12a = TR_FIRST(6, vgetq_lane_s16(d1, 4));
            t16a = TR_FIRST(1, vgetq_lane_s16(d0, 1));
            t31a = TR_FIRST(1, vgetq_lane_s16(d0, 2));
            t19a = TR_FIRST(7, vgetq_lane_s16(d1, 5));
            t28a = TR_FIRST(7, vgetq_lane_s16(d1, 6));
            t20a = TR_FIRST(5, vgetq_lane_s16(d1, 1));
            t27a = TR_FIRST(5, vgetq_lane_s16(d1, 2));
            t23a = TR_FIRST(3, vgetq_lane_s16(d0, 5));
            t24a = TR_FIRST(3, vgetq_lane_s16(d0, 6));
        } else {
            t2a = tr_rotate(TR_INPUT(8), vgetq_lane_s16(r0, 0), TR_INPUT(24), vgetq_lane_s16(r0, 1));
            t3a = tr_rotate(TR_INPUT(8), vgetq_lane_s16(r0, 2), TR_INPUT(24), vgetq_lane_s16(r0, 0));
            t4a = tr_rotate(TR_INPUT(4), vgetq_lane_s16(r0, 4), TR_INPUT(28), vgetq_lane_s16(r0, 5));
            t7a = tr_rotate(TR_INPUT(4), vgetq_lane_s16(r0, 6), TR_INPUT(28), vgetq_lane_s16(r0, 4));
            t8a = tr_rotate(TR_INPUT(2), vgetq_lane_s16(e0, 0), TR_INPUT(30), vgetq_lane_s16(e0, 1));
            t15a = tr_rotate(TR_INPUT(2), vgetq_lane_s16(e0, 2), TR_INPUT(30), vgetq_lane_s16(e0, 0));
            t11a = tr_rotate(TR_INPUT(26), vgetq_lane_s16(e1, 1), TR_INPUT(6), vgetq_lane_s16(e1, 2));
            t12a = tr_rotate(TR_INPUT(26), vgetq_lane_s16(e1, 3), TR_INPUT(6), vgetq_lane_s16(e1, 1));
            t16a = n == 16 ? zero : tr_rotate(TR_INPUT(1), vgetq_lane_s16(e1, 4), TR_INPUT(31), vgetq_lane_s16(e1, 5));
            t31a = n == 16 ? zero : tr_rotate(TR_INPUT(1), vgetq_lane_s16(e1, 6), TR_INPUT(31), vgetq_lane_s16(e1, 4));
            t19a = n == 16 ? zero : tr_rotate(TR_INPUT(25), vgetq_lane_s16(e2, 5), TR_INPUT(7), vgetq_lane_s16(e2, 6));
            t28a = n == 16 ? zero : tr_rotate(TR_INPUT(25), vgetq_lane_s16(e2, 7), TR_INPUT(7), vgetq_lane_s16(e2, 5));
            t20a = n == 16 ? zero : tr_rotate(TR_INPUT(5), vgetq_lane_s16(e3, 0), TR_INPUT(27), vgetq_lane_s16(e3, 1));
            t27a = n == 16 ? zero : tr_rotate(TR_INPUT(5), vgetq_lane_s16(e3, 2), TR_INPUT(27), vgetq_lane_s16(e3, 0));
            t23a = n == 16 ? zero : tr_rotate(TR_INPUT(29), vgetq_lane_s16(e4, 1), TR_INPUT(3), vgetq_lane_s16(e4, 2));
            t24a = n == 16 ? zero : tr_rotate(TR_INPUT(29), vgetq_lane_s16(e4, 3), TR_INPUT(3), vgetq_lane_s16(e4, 1));
        }
#undef TR_INPUT
    }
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
// the two 1-D transforms is below 1.42, even before Q14 rotations.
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

// Process each eight-column stripe as soon as the accumulated norm
// permits it, without spilling a second temporary copy of the block.
static av_always_inline int tr_dense2(uint16_t *restrict dst,
                                      int32_t *restrict coeff, int n, int eob)
{
    // Scan positions 0..335 in a 32x32 DCT are in its upper 24x24.
    int k = n == 32 && eob <= 336 ? 24 : n;
    int16x8_t in[32], tmp[128], out[32];
    uint32x4_t total = vdupq_n_u32(0);
    for (int x = 0; x < k; x += 8) {
        for (int y = 0; y < k; y++) {
            const int32_t *ptr = coeff + y*n + x;
            int16x4_t lo = vqmovn_s32(vld1q_s32(ptr));
            int16x8_t q = vqmovn_high_s32(lo, vld1q_s32(ptr + 4));
            total = vpadalq_u16(total, vreinterpretq_u16_s16(vabsq_s16(q)));
            in[y] = q;
        }
        if (vaddvq_u32(total) > 16384) return 0;
        tr_dct1(out, in, n, k);
        for (int y = 0; y < n; y += 8)
            tr_transpose(tmp + y/8*n + x, out + y, n);
    }
    uint16x8_t mask = vdupq_n_u16(0);
    for (int x = 0; x < n; x += 8) {
        tr_dct1(out, tmp + x/8*n, n, k);
        for (int y = 0; y < n; y++) {
            mask |= vreinterpretq_u16_s16(out[y]) + vdupq_n_u16(8224);
            vst1_s8((int8_t *)dst + y*n + x, vrshrn_n_s16(out[y], 6));
        }
    }
    // Rounded residuals fit iff -8224 <= out <= 8159. Otherwise
    // retain all inputs for the existing wide fallback to retry.
    if (vmaxvq_u16(mask) >= 16384) return 0;
    memset(coeff, 0, n*n * sizeof(*coeff));
    return 2;
}

static av_noinline int tr_dense16(uint16_t *dst, int32_t *coeff, int eob) {
    return tr_dense2(dst, coeff, 16, eob);
}
static av_noinline int tr_dense32(uint16_t *dst, int32_t *coeff, int eob) {
    return tr_dense2(dst, coeff, 32, eob);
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
    if (bytes && tx == TX_16X16) return tr_dense16(dst, coeff, eob);
    if (bytes && tx == TX_32X32) return tr_dense32(dst, coeff, eob);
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

// Every committed span is four-word aligned, including packed transforms.
// Reserve the maximum writable size before touching any payload bytes.
// The transform may subsequently commit less than it reserved.
static av_always_inline uint32_t *tr_space(TrTile *t, int words)
{
    if (words > t->limit - t->pos && tr_grow_tile(t, words) < 0)
        return NULL;
    return t->input + t->pos;
}

// A motion job covers one 8x8 transform or a 2x2 group. Delay coefficient
// clears until the whole job fits the signed-byte payload. Otherwise the
// original wide transform can retry at the same address.
static av_noinline int tr_inter8(TrTile *t, const uint8_t *ends,
                                 int32_t *base, int cols, int side)
{
    if (side == 8 ? !ends[0] : !(ends[0] | ends[4] | ends[4*cols] | ends[4*cols + 4]))
        return 0;
    int8_t *dst = (int8_t *)tr_space(t, side*side/4);
    if (!dst) return -1;
    unsigned start = t->pos, end = start + side*side/4;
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

// FFmpeg's 4-point inverse cosine and asymmetric sine transforms with
// their original Q14 rounding. Each lane computes one independent line.
static av_always_inline void tr_pass4(int16x4_t *restrict d, const int16x4_t *restrict s, int adst)
{
    if (!adst) {
        int16x4_t a = vqrdmulh_n_s16(s[0] + s[2], 23170);
        int16x4_t b = vqrdmulh_n_s16(s[0] - s[2], 23170);
        int32x4_t c = vmlsl_n_s16(vmull_n_s16(s[1], 6270), s[3], 15137);
        int32x4_t e = vmlal_n_s16(vmull_n_s16(s[1], 15137), s[3], 6270);
        int16x4_t x = vrshrn_n_s32(c, 14), y = vrshrn_n_s32(e, 14);
        d[0] = a + y;
        d[1] = b + x;
        d[2] = b - x;
        d[3] = a - y;
    } else {
        int32x4_t a = vmlal_n_s16(vmull_n_s16(s[0], 5283), s[2], 15212);
        int32x4_t b = vmlsl_n_s16(vmull_n_s16(s[0], 9929), s[2], 5283);
        a = vmlal_n_s16(a, s[3], 9929);
        b = vmlsl_n_s16(b, s[3], 15212);
        int32x4_t c = vmull_n_s16(s[0] - s[2] + s[3], 13377);
        int32x4_t e = vmull_n_s16(s[1], 13377);
        d[0] = vrshrn_n_s32(a + e, 14);
        d[1] = vrshrn_n_s32(b + e, 14);
        d[2] = vrshrn_n_s32(c, 14);
        d[3] = vrshrn_n_s32(a + b - e, 14);
    }
}

// A 4-point basis weight is at most 15212/16384 in magnitude. Each
// first pass adds at most one unit of rounding error per output. With
// sum(abs(coeff)) <= 2200, the second pass is bounded by
// (15212/16384)^2 * 2200 + 4 + 1 < 1903. The last /16 thus fits int8.
// Saturating the test inputs rejects any coefficient outside int16.
static av_noinline int tr_byte4(int8_t *restrict dst, int32_t *restrict coeff, int type)
{
    int16x8_t lo = vqmovn_high_s32(vqmovn_s32(vld1q_s32(coeff)), vld1q_s32(coeff + 4));
    int16x8_t hi = vqmovn_high_s32(vqmovn_s32(vld1q_s32(coeff + 8)), vld1q_s32(coeff + 12));
    uint32x4_t sum = vpaddlq_u16(vreinterpretq_u16_s16(vabsq_s16(lo)));
    sum = vpadalq_u16(sum, vreinterpretq_u16_s16(vabsq_s16(hi)));
    if (vaddvq_u32(sum) > 2200) return 0;

    int16x4_t x[] = { vget_low_s16(lo), vget_high_s16(lo), vget_low_s16(hi), vget_high_s16(hi) };
    int16x4_t y[4];
    memset(coeff, 0, 16 * sizeof(*coeff));
    tr_pass4(y, x, type == DCT_ADST || type == ADST_ADST);
    int16x4x2_t a = vtrn_s16(y[0], y[1]), b = vtrn_s16(y[2], y[3]);
    for (int j = 0; j < 2; ++j) {
        int32x2x2_t z = vtrn_s32(vreinterpret_s32_s16(a.val[j]), vreinterpret_s32_s16(b.val[j]));
        x[j] = vreinterpret_s16_s32(z.val[0]);
        x[j + 2] = vreinterpret_s16_s32(z.val[1]);
    }
    tr_pass4(y, x, type == ADST_DCT || type == ADST_ADST);
    int8x8_t first = vrshrn_n_s16(vcombine_s16(y[0], y[1]), 4);
    vst1q_s8(dst, vrshrn_high_n_s16(first, vcombine_s16(y[2], y[3]), 4));
    return 1;
}

// Keep the wide predictor off mapped upload memory. A centered value
// fits a signed byte iff unsigned(value - 1920) < 256. Its low byte
// already encodes the exact residual because the predictor is 2048.
// The caller reserves the full width before either representation.
static av_always_inline int tr_pack_samples(uint32_t *restrict data,
                                            const uint16_t *restrict tmp, int count)
{
    uint16x8_t mask = vdupq_n_u16(0), bias = vdupq_n_u16(1920);
    for (int i = 0; i < count; i += 16) {
        uint16x8_t a = vld1q_u16(tmp + i), b = vld1q_u16(tmp + i + 8);
        mask = vorrq_u16(mask, vorrq_u16(a - bias, b - bias));
        vst1q_u8((uint8_t *)data + i, vmovn_high_u16(vmovn_u16(a), b));
    }
    if (vmaxvq_u16(mask) < 256) return 2;
    memcpy(data, tmp, count * sizeof(*tmp));
    return 1;
}

static av_noinline int tr_pack_wide(uint32_t *restrict data, int16_t *coeff,
                                    int index, int type, int eob, int n)
{
    _Alignas(32) uint16_t tmp[32*32];
    for (int i = 0; i < n*n; i += 8)
        vst1q_u16(tmp + i, vdupq_n_u16(2048));
    tr_wide.itxfm_add[index][type]((uint8_t *)tmp, n*2, coeff, eob);
    return tr_pack_samples(data, tmp, n*n);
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
    _Alignas(32) uint16_t tmp[32*32];
    int offset = 0;
    uint32_t *data = NULL;
    for (int j = y; j < FFMIN(y + side, h); j += dim) {
        for (int i = x; i < FFMIN(x + side, w); i += dim) {
            int n = (((j >> (2 + tx)) * cols) + (i >> (2 + tx))) << (2 * tx);
            int eob = tx > TX_8X8 ? AV_RN16A(ends + n) : ends[n];
            if (!eob)
                continue;
            if (!offset) {
                int words = side * side / 2;
                data = tr_space(t, words);
                if (!data) return AVERROR(ENOSPC);
                unsigned start = t->pos;
                if (tx == TX_4X4 && side == 4 && !td->s->s.h.lossless &&
                    tr_byte4((int8_t *)data, (int32_t *)(base + n * 32), type)) {
                    t->pos = start + 4;
                    return start | (1 << 30);
                }
                if (tx >= TX_16X16 && type == DCT_DCT && dim == side) {
                    int r = tr_reduced((uint16_t *)data, (int32_t *)(base + n * 32), tx, eob, !td->b->intra);
                    if (r < 0) return 0;
                    if (r > 0) {
                        t->pos = start + (words >> (r - 1));
                        return start | ((r - 1) << 30);
                    }
                }
                offset = start;
                for (int k = 0; k < side*side; k += 8)
                    vst1q_u16(tmp + k, vdupq_n_u16(2048));
            }
            int pos = (j - y) * side + i - x;
            int index = tx + 4 * td->s->s.h.lossless;
            tr_wide.itxfm_add[index][type]((uint8_t *)(tmp + pos), side * 2,
                                            base + n * 32, eob);
        }
    }
    if (!offset) return 0;
    int packed = tr_pack_samples(data, tmp, side*side) - 1;
    t->pos = offset + (side*side/2 >> packed);
    return offset | (packed << 30);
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
    if (k == 2 && ((a >> 12) & 8191) >= t->height) {
        p = t->end[k] -= 4;
    } else {
        t->next[k] = p + 4;
    }
    p[0] = a; p[1] = b; p[2] = c; p[3] = d;
}

// The two gather origins each need 12+13 bits. Store 7 of 8
// phase bits above the origin. The last bit uses the aligned
// destination x, whose low two bits are always zero even on chroma.
static av_always_inline int tr_compound_source(int x, int y, int uv,
                                              int left, int top, int right, int bottom,
                                              uint32_t mv, uint32_t *word)
{
    int scale = uv ? 1 : 2;
    int mx = (int16_t)mv * scale, my = (int16_t)(mv >> 16) * scale;
    int px = mx & 15, py = my & 15;
    int sx = x + (mx >> 4) - (px ? 3 : 0), sy = y + (my >> 4) - (py ? 3 : 0);
    if (sx < left || sy < top || sx + (px ? 8 : 0) > right ||
        sy + (py ? 8 : 0) > bottom)
        return -1;
    *word = (sx + 1) | ((sy + 1) << 12) | ((uint32_t)px << 25) | ((uint32_t)py << 29);
    return py >> 3;
}

// A subgroup covers one 16x16 record regardless of its reference
// count. Keep luma at the start, chroma at the end. Borders, unsupported
// pairs and spills still use the general motion records.
static av_always_inline void tr_pred(TrTile *t, int visible_width, int k, uint32_t a,
                                      uint32_t mv0, uint32_t mv1, uint32_t residual)
{
    // Direct 16x16 stationary pairs sample at the output coordinates.
    // On cropped frames only edge blocks can require border replication.
    if (k==2 && !(mv0 | mv1) && ((a >> 27) & 3) != 3) {
        if (visible_width != t->width || t->visible_height != t->height) {
            int x = a & 4095, y = (a >> 12) & 8191;
            int uv = y >= t->height;
            if (uv) {
                y -= t->height;
                if (x >= t->width / 2) x -= t->width / 2;
            }
            if (x + 16 > ((visible_width + uv) >> uv) ||
                y + 16 > ((t->visible_height + uv) >> uv)) {
                tr_emit(t, k, a, 0, 0, residual);
                return;
            }
        }
        tr_inter(t, k, a, 0, 0, residual);
        return;
    }
    // Consume space in the corresponding mapped span only
    // when both references fit. Borders and spill keep the original
    // commands so their per-sample edge replication stays unchanged.
    // Only the forward 0/1 versus backward 2 reference pairs enter
    // this shader. Other valid reference orders retain the general path.
    if ((k == 1 || k == 2) && ((a >> 26) & 7) == 4 && t->next[k] < t->end[k]) {
        int x = a & 4095, y = (a >> 12) & 8191;
        int uv = y >= t->height;
        int left = uv && x >= t->width / 2 ? t->width / 2 : 0, top = uv ? t->height : 0;
        int size = 4 << k;
        int right = left + (visible_width >> uv) - size;
        int bottom = top + (t->visible_height >> uv) - size;
        uint32_t src0, src1;
        int hi0 = tr_compound_source(x, y, uv, left, top, right, bottom, mv0, &src0);
        int hi1 = tr_compound_source(x, y, uv, left, top, right, bottom, mv1, &src1);
        if ((hi0 | hi1) >= 0) {
            uint32_t *p;
            if (k == 2 && !uv) {
                p = t->next[k];
                t->next[k] += 4;
            } else {
                p = t->end[k] -= 4;
            }
            p[0] = a | hi0 | (hi1 << 1);
            p[1] = src0; p[2] = src1; p[3] = residual;
            return;
        }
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
            sy + size + (py ? 8 : 0) <= top + (t->visible_height >> uv)) {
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

// Whole 16/32 inter DCTs whose nonzero coefficients lie on one axis.
// The default scan starts 0, 1, n, 2, n+1, 2*n, 3 for both sizes.
// For EOB 2,4,7 the last coefficient is on the first row, and for
// EOB 3,6 on the first column. Reject any off-axis terms. A single
// Q14 DC rotation replaces the other pass. Keep both rounding steps.
static av_always_inline int tr_axis(uint32_t *dst, int32_t *coeff, int n, int eob)
{
    int row = eob == 2 || eob == 4 || eob == 7;
    int32x4_t input;
    if (row) {
        if (coeff[n] || coeff[n + 1] || coeff[2*n]) return 0;
        input = vld1q_s32(coeff);
    } else {
        if ((eob != 3 && eob != 6) || coeff[1] || coeff[2] || coeff[n + 1]) return 0;
        input = (int32x4_t){coeff[0], coeff[n], coeff[2*n], 0};
    }
    int16x4_t c = vqmovn_s32(input);
    // The same signed-byte bound as tr_dct2. Saturated inputs,
    // including -32768, are rejected before consuming coefficients.
    if (vaddlv_u16(vreinterpret_u16_s16(vabs_s16(c))) > 7168) return 0;
    if (row) {
        c = vqrdmulh_n_s16(c, 2 * 11585);
        vst1q_s32(coeff, vdupq_n_s32(0));
    } else {
        coeff[0] = coeff[n] = coeff[2*n] = 0;
    }
    int16x8_t in[4] = {vdupq_lane_s16(c, 0), vdupq_lane_s16(c, 1),
                       vdupq_lane_s16(c, 2), vdupq_lane_s16(c, 3)};
    int16x8_t out[32];
    tr_dct1(out, in, n, 4);
    for (int y = 0; y < n; y += 8) {
        // Collect one of the eight identical output lanes.
        int32x4_t p0 = vreinterpretq_s32_s16(vzip1q_s16(out[y], out[y+1]));
        int32x4_t p1 = vreinterpretq_s32_s16(vzip1q_s16(out[y+2], out[y+3]));
        int32x4_t p2 = vreinterpretq_s32_s16(vzip1q_s16(out[y+4], out[y+5]));
        int32x4_t p3 = vreinterpretq_s32_s16(vzip1q_s16(out[y+6], out[y+7]));
        int64x2_t a = vreinterpretq_s64_s32(vzip1q_s32(p0, p1));
        int64x2_t b = vreinterpretq_s64_s32(vzip1q_s32(p2, p3));
        int16x8_t v = vreinterpretq_s16_s64(vzip1q_s64(a, b));
        if (!row) v = vqrdmulhq_n_s16(v, 2 * 11585);
        vst1_s8((int8_t *)dst + y, vrshrn_n_s16(v, 6));
    }
    // Signed-byte pitches 1 and 2 are otherwise impossible. Pitch
    // zero stays reserved for the original DC table.
    return row ? 1 : 2;
}

static av_noinline int tr_axis16(uint32_t *dst, int32_t *coeff, int eob)
{
    return tr_axis(dst, coeff, 16, eob);
}
static av_noinline int tr_axis32(uint32_t *dst, int32_t *coeff, int eob)
{
    return tr_axis(dst, coeff, 32, eob);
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
            sy + h + (py ? 8 : 0) <= top + (t->visible_height >> uv)) {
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
            int dx = 0, dy = 0;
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
                int words = n*n/2;
                uint32_t *data = tr_space(t, words);
                if (!data) return AVERROR(ENOSPC);
                unsigned start = t->pos;
                int16_t *coeff = base + idx * 32;
                int axis = 0;
                if (eob >= 2 && eob <= 7) {
                    axis = n == 32 ? tr_axis32(data, (int32_t *)coeff, eob)
                                   : tr_axis16(data, (int32_t *)coeff, eob);
                }
                if (axis) {
                    t->pos = start + n/4;
                    dx = axis == 2 ? 4 : 0;
                    dy = axis == 1 ? 4 : 0;
                    payload = start | ((0x80u + axis) << 24);
                } else {
                    int r = tr_reduced((uint16_t *)data, (int32_t *)coeff, tx, eob, 1);
                    if (!r) r = tr_pack_wide(data, coeff, tx, DCT_DCT, eob, n);
                    if (r > 0) {
                        int packed = r - 1;
                        t->pos = start + (words >> packed);
                        dx = 8 >> packed;
                        dy = 32 * dx;
                        payload = start | (n << 24) | ((uint32_t)packed << 31);
                    }
                }
            }
            if (big) {
                tr_inter(t, 3, a, source + (y << 16) + x, phases, payload);
                continue;
            }
            tr_pred(t, td->s->w, 2, a, mv0, mv1, payload);
            if (n == 32) {
                tr_pred(t, td->s->w, 2, a + 16, mv0, mv1, payload + dx);
                tr_pred(t, td->s->w, 2, a + (16 << 12), mv0, mv1, payload + dy);
                tr_pred(t, td->s->w, 2, a + (16 << 12) + 16, mv0, mv1, payload + dx + dy);
            }
        }
    }
    return 0;
}

// Use the same inline DC payload in the square and general paths.
// A zero return leaves the coefficients intact for the full transform.
static av_always_inline int tr_short_dc(VP9TileData *td, int p, int tx, uint32_t *payload)
{
    int eob = p ? td->uveob[p-1][0] : td->eob[0];
    if (eob > 1) return 0;
    int32_t *coeff = (int32_t *)(p ? td->uvblock[p-1] : td->block);
    int dc = eob ? tr_dc(*coeff, 4 + tx) : 0;
    if ((unsigned)(dc + 128) >= 256) return 0;
    if (eob) *coeff = 0;
    *payload = dc ? 0x80000000u | (TR_DC_BASE + 4 * (uint8_t)dc) : 0;
    return 1;
}

// One prediction command per plane. Use the ordinary residual encoder
// in Y,U,V order. This path only handles transforms up to 8x8.
static av_noinline int tr_square_residual(TrTile *t, VP9TileData *td, int k, uint32_t *payload)
{
    for (int p = 0; p < 3; ++p) {
        int tx = p ? td->b->uvtx : td->b->tx;
        int side = (p ? 4 : 8) << k;
        if (side == (4 << tx) && tr_short_dc(td, p, tx, &payload[p])) continue;
        int r = tr_residual(t, td, p, tx, DCT_DCT, 0, 0, side, side, side);
        if (r < 0) return r;
        payload[p] = r ? (r & 0xffffff) | (side << 24) | ((uint32_t)(r >> 30) << 31) : 0;
    }
    return 0;
}

// Store matching single-reference U and V predictions in one warp.
// Each local destination coordinate is a multiple of four below 1920.
// A U source needs eleven x bits and thirteen absolute y bits, leaving
// room for both seven-bit phase indices and two full residual addresses.
static av_always_inline void tr_chroma_pair(TrTile *t, uint32_t dst, uint32_t src,
                                            uint32_t phase, uint32_t u, uint32_t v)
{
    unsigned x = dst & 4095u, y = ((dst >> 12) & 8191u) - t->height;
    uint32_t *q = t->end[2] -= 4;
    q[0] = (x >> 2) | ((y >> 2) << 9) | ((phase & 0x7f00u) << 10) |
           (dst & (3u << 25)) | (1u << 27);
    q[1] = (src & 2047u) | ((src >> 16) << 11) | ((phase & 127u) << 24);
    q[2] = u;
    q[3] = v;
}

// Both chroma planes share the same footprint on square inter blocks.
// The luma footprint lies inside twice that chroma footprint. Per axis,
// an integral chroma motion doubles exactly. For fractional chroma the
// luma start is 3, 4 or 7 samples after twice the chroma start and its
// added halo is at most 8 samples, within the doubled 16-sample halo.
static av_always_inline int tr_square(TrTile *t, VP9TileData *td, uint32_t flags, int residual)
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
        sy + n + (py ? 8 : 0) > (t->visible_height >> 1))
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
    uint32_t *uv = k == 2 ? t->end[k] - 8 : t->next[k], *luma = t->next[k+1];
    // All eligibility and capacity checks precede the first transform.
    // Once it clears coefficients an allocation error must propagate.
    uint32_t payload[3] = {0};
    if (residual) {
        int status = tr_square_residual(t, td, k, payload);
        if (status < 0) return status;
    }
    luma[0] = ydst; luma[1] = ysrc; luma[2] = lp; luma[3] = payload[0];
    // Two chroma blocks fit one 32-lane job. Keep it beside neighboring
    // 16x16 chroma commands. The spare tag 1 is never used by a direct
    // moving pair, and stationary 16x16 pairs have source zero.
    if (k == 1 && t->end[2] - luma >= 8) {
        tr_chroma_pair(t, udst, usrc, cp, payload[1], payload[2]);
        t->next[2] = luma + 4;
        return 1;
    }
    uv[0] = udst; uv[1] = usrc; uv[2] = cp; uv[3] = payload[1];
    uv[4] = udst + offset; uv[5] = usrc + offset; uv[6] = cp; uv[7] = payload[2];
    if (k == 2) t->end[k] = uv;
    else t->next[k] = uv + 8;
    t->next[k+1] = luma + 4;
    return 1;
}

// A skipped whole inter block has no coefficients to decode. Fold the
// context widths and loop-filter masks for the two common square sizes.
// All cropped, scaled, compound and smaller-transform cases fall through.
static av_always_inline int tr_skipped(VP9TileData *td, VP9Filter *lflvl)
{
    const VP9Block *b = td->b;
    const VP9Context *s = td->s;
    int small = b->bs == BS_8x8;
    if (b->tx != (small ? TX_8X8 : TX_16X16) ||
        s->mvscale[b->ref[0]][0] || b->filter > FILTER_BILINEAR) return 0;
    uint32_t flags = (b->ref[0] << 25) | (3 << 27) | ((uint32_t)b->filter << 29);
    if (!tr_square(tr_current, td, flags, 0)) return 0;
    int row = td->row, col = td->col, row7 = td->row7, col7 = td->col7;
    if (small) {
        AV_ZERO16(&TR_ABOVE(td)->above_y_nnz_ctx[col * 2]);
        TR_ABOVE(td)->above_uv_nnz_ctx[0][col] = 0;
        TR_ABOVE(td)->above_uv_nnz_ctx[1][col] = 0;
        AV_ZERO16(&td->left_y_nnz_ctx[row7 * 2]);
        td->left_uv_nnz_ctx[0][row7] = 0;
        td->left_uv_nnz_ctx[1][row7] = 0;
    } else {
        AV_ZERO32(&TR_ABOVE(td)->above_y_nnz_ctx[col * 2]);
        AV_ZERO16(&TR_ABOVE(td)->above_uv_nnz_ctx[0][col]);
        AV_ZERO16(&TR_ABOVE(td)->above_uv_nnz_ctx[1][col]);
        AV_ZERO32(&td->left_y_nnz_ctx[row7 * 2]);
        AV_ZERO16(&td->left_uv_nnz_ctx[0][row7]);
        AV_ZERO16(&td->left_uv_nnz_ctx[1][row7]);
    }
    if (!s->s.h.filter.level) return 1;
    int lvl = s->s.h.segmentation.feat[b->seg_id].lflvl[b->ref[0] + 1][b->mode[3] != ZEROMV];
    if (lvl > 0) {
        if (small) {
            lflvl->level[row7 * 8 + col7] = lvl;
            mask_edges(lflvl->mask[0], 0, 0, row7, col7, 1, 1, 0, 0, TX_8X8, 1);
            mask_edges(lflvl->mask[1], 1, 1, row7, col7, 1, 1,
                       s->cols & 1 && col + 1 == s->cols ? s->cols & 7 : 0,
                       s->rows & 1 && row + 1 == s->rows ? s->rows & 7 : 0,
                       TX_4X4, 1);
        } else {
            setctx_2d(&lflvl->level[row7 * 8 + col7], 2, 2, 8, lvl);
            mask_edges(lflvl->mask[0], 0, 0, row7, col7, 2, 2, 0, 0, TX_16X16, 1);
            mask_edges(lflvl->mask[1], 1, 1, row7, col7, 2, 2, 0, 0, TX_8X8, 1);
        }
    }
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
    int32_t *coeff = (int32_t *)(p ? td->uvblock[p-1] : td->block) + idx*16;
    const int dct = type == DCT_DCT && !td->s->s.h.lossless;
    // Marker bit 29 carries the exact 12-bit offset value inline.
    // The full adjustment lands in the shader before ten-bit clipping.
    if (dct && eob == 1) {
        int delta = av_clip(2048 + tr_dc(*coeff, 4 + FFMIN(tx, 2)), 0, 4095);
        *coeff = 0;
        return delta == 2048 ? 0 : (1 << 29) | delta;
    }
    // The existing inter path verifies a signed byte suffices before
    // clearing coefficients. Otherwise keep the 12-bit reference path.
    if (dct && tx == TX_8X8) {
        int result = tr_inter8(t, ends + idx, coeff, 1, 8);
        if (result >= 0) return result;
    }
    int side = 4 << tx;
    uint32_t *words = tr_space(t, side*side/2);
    if (!words) return AVERROR(ENOSPC);
    unsigned start = t->pos;
    uint16_t *data = (uint16_t *)words;
    int done = 0;
    if (tx == TX_4X4 && !td->s->s.h.lossless &&
        tr_byte4((int8_t *)data, coeff, type)) {
        t->pos = start + 4;
        return start | (1 << 30);
    }
    if (dct && tx >= TX_16X16) {
        done = tr_reduced(data, coeff, tx, eob, 1);
        if (done < 0) return 0;
    }
    if (!done) {
        int index = tx + 4*td->s->s.h.lossless;
        done = tr_pack_wide(words, (int16_t *)coeff, index, type, eob, side);
    }
    int packed = done - 1;
    t->pos = start + (side*side/2 >> packed);
    return start | (packed << 30);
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
            tr_square(t, td, flags, 0))
            return 0;
        if (!b->skip && !b->comp && !s->s.h.lossless && b->tx <= TX_8X8 &&
            (b->bs == BS_8x8 || b->bs == BS_16x16)) {
            int status = tr_square(t, td, flags, 1);
            if (status) return status < 0 ? status : 0;
        }
    }
    uint32_t *before = !b->intra && b->comp ? t->end[1] : t->next[1];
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
            uint32_t payload;
            if (tr_short_dc(td, p, tx, &payload)) {
                tr_pred(t, s->w, batch, flags | ox | (oy << 12),
                        tr_motion(b, 0, 0, 0, 0),
                        b->comp ? tr_motion(b, 1, 0, 0, 0) : 0, payload);
                continue;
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
    // Other 16x16 blocks may reach the direct chroma path after
    // completing a larger luma transform. Require two matching in-plane
    // origins and phases before retiring those two 8x8 commands.
    if (!b->intra && !b->comp && b->bs == BS_16x16 &&
        t->next[1] - before == 8 && t->next[2] < t->end[2]) {
        const uint32_t *u = before, *v = u+4;
        const unsigned pitch = t->width >> 1;
        unsigned x = u[0] & 4095u, y = ((u[0] >> 12) & 8191u) - t->height;
        if (x < pitch && y < (unsigned)(t->height >> 1) &&
            v[0] == u[0] + pitch && v[1] == u[1] + pitch && v[2] == u[2]) {
            tr_chroma_pair(t, u[0], u[1], u[2], u[3], v[3]);
            t->next[1] = before;
        }
    }
    // Compound sources already occupy two full words. The last
    // word can hold two 16-bit DC indices, including zero for a skip.
    // Leave crops, different vectors and full transforms untouched.
    if (!b->intra && b->comp && b->bs == BS_16x16 &&
        before - t->end[1] == 8 && t->next[2] < t->end[2]) {
        const uint32_t *v = t->end[1], *u = v + 4;
        unsigned pitch = t->width >> 1;
        if (((u[3] | v[3]) & 0x7fff0000u) == 0 &&
            v[0] == u[0] + pitch && v[1] == u[1] + pitch && v[2] == u[2] + pitch) {
            uint32_t *q = t->end[2] -= 4;
            q[0] = u[0] & ~(3u << 27);
            q[1] = u[1]; q[2] = u[2];
            q[3] = (u[3] & 65535u) | (v[3] << 16);
            t->end[1] = before;
        }
    }
    return 0;
}
