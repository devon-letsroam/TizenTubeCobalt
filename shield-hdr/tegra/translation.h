// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
// 4 kernels with 16 phases and 8 coefficients, then one row per DC value.
enum { TR_DC_BASE = 4 * 16 * 8, TR_DC_WORDS = 4 * 256 };
typedef struct TrTile {
    uint32_t *input;
    int pos, limit;
    int width, height;
    uint32_t *depth;
    void *batches;
    uint32_t epoch;
    int visible_height;
    // Per-tile mapped command spans. Any overflow uses the general path.
    uint32_t *next[4], *end[4];
    uint32_t *filters;
} TrTile;

// Implemented by the instrumented VP9 decoder.
void tr_init_dsp(void);
void tr_filter_table(int32_t *dst); // First 3*16*8 coefficients, as signed words.

// Implemented by the Vulkan command recorder.
int tr_begin(void *opaque, int width, int height, int tile_cols, int r0, int r1,
             int r2, int refresh, int invisible);
TrTile *tr_tile(void *opaque, int jobnr);
void tr_emit(TrTile *tile, int batch, uint32_t a, uint32_t b, uint32_t c, uint32_t d);
int tr_grow_tile(TrTile *tile, int words);
int tr_finish_tile(TrTile *tile);
struct AVCodecContext;
int tr_submit(void *opaque, struct AVCodecContext *decoder, int level, int sharpness);
int tr_show_existing(void *opaque, int ref);
#ifdef __cplusplus
}
#endif
