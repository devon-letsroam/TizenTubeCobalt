#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Generate private copies of the pinned FFmpeg sources for the GPU probe."""
from pathlib import Path
import re
import sys


def replace(text, old, new):
    if text.count(old) != 1:
        raise RuntimeError(f"Unexpected FFmpeg source at {old!r}")
    return text.replace(old, new)


def frame_source(text):
    # The GPU owns reconstructed pictures. FFmpeg still maintains metadata,
    # reference slots, tile entropy contexts and the per-superblock masks.
    text = replace(text, '#include "avcodec.h"', '''#include "avcodec.h"
#include "libavutil/internal.h"
#include "translation.h"
extern _Thread_local TrTile *tr_current;''')
    text = replace(text, '#include "vp9dec.h"', '''#include "vp9dec.h"
_Static_assert(sizeof(VP9Filter) == 192, "unexpected VP9 filter layout");''')
    text = replace(text, '    VP9TileData *td = &s->td[jobnr];', '''    jobnr = ((const int *)tdata)[jobnr];
    VP9TileData *td = &s->td[jobnr];
    tr_current = tr_tile(avctx->opaque, jobnr);
    if (!tr_current || tr_current->width != 8 * s->cols || tr_current->height != s->h ||
        !tr_current->input || !tr_current->depth)
        return td->error_info = AVERROR(EINVAL);''')
    # The worker no longer needs to save the unfiltered top edge or signal
    # the CPU loop filter. Joining every tile is the only synchronization.
    start = text.index('            // backup pre-loopfilter', text.index('int decode_tiles_mt('))
    end = text.index('\n        }\n    }\n    return 0;', start)
    text = text[:start] + text[end:]
    text = replace(text, 'lflvl_ptr_base = s->lflvl+(tile_col_start >> 3);',
                   'lflvl_ptr_base = (VP9Filter *)tr_current->filters + (tile_col_start >> 3);')
    start = text.index('                memset(lflvl_ptr->mask, 0', text.index('int decode_tiles_mt('))
    text = text[:start] + '                if (s->s.h.filter.level)\n    ' + text[start:]
    end = text.index('    return 0;', start)
    text = text[:end] + '''    if (!td->error_info && s->s.h.filter.level && tr_finish_tile(tr_current) < 0)
        return td->error_info = AVERROR_INVALIDDATA;
''' + text[end:]
    # FFmpeg schedules one worker per column, with the next unclaimed
    # column going to the first free worker. Prioritize heavier columns
    # by compressed length. Keep all per-tile state indexed by real column.
    # tr_begin limits the number of columns to 64 before this point.
    text = replace(text, '            int tile_row, tile_col;', """            int tile_row, tile_col;
            int order[64];
            unsigned lengths[64] = {0};""")
    text = replace(text, '                    ret = ff_vpx_init_range_decoder(&s->td[tile_col].c_b[tile_row], data, tile_size);',
                   """                    lengths[tile_col] += tile_size;
                    ret = ff_vpx_init_range_decoder(&s->td[tile_col].c_b[tile_row], data, tile_size);""")
    # Only non-frame-parallel updates can consume merged symbol counts.
    text = replace(text, '        // Sum all counts fields into td[0].counts for tile threading\n'
                   '        if (avctx->active_thread_type == FF_THREAD_SLICE)',
                   '        if (s->s.h.refreshctx && !s->s.h.parallelmode && avctx->active_thread_type == FF_THREAD_SLICE)')
    text = replace(text, 'ff_slice_thread_execute_with_mainfunc(avctx, decode_tiles_mt, loopfilter_proc, s->td, NULL, s->s.h.tiling.tile_cols);',
                   '''for (int col = 0; col < s->s.h.tiling.tile_cols; ++col) {
                int at = col;
                while (at && lengths[order[at - 1]] < lengths[col]) {
                    order[at] = order[at - 1];
                    --at;
                }
                order[at] = col;
            }
            avctx->execute2(avctx, decode_tiles_mt, order, NULL, s->s.h.tiling.tile_cols);
            for (i = 0; i < s->active_tile_cols; ++i) {
                if (s->td[i].error_info < 0) {
                    ret = s->td[i].error_info;
                    goto fail;
                }
            }''')
    text = replace(text, '                             FF_CODEC_CAP_SLICE_THREAD_HAS_MF |\n', '')
    text = replace(text, '        frame->pts     = pkt->pts;', '''        ret = tr_show_existing(avctx->opaque, ref);
        if (ret < 0) {
            av_frame_unref(frame);
            return ret;
        }
        frame->pts     = pkt->pts;''')
    text = replace(text, '    // main tile decode loop', '''    // All supported luma heights are 8-aligned. A partial 4:2:0
    // chroma strip still contains a full four-sample transform.
    if (!avctx->opaque || avctx->active_thread_type != FF_THREAD_SLICE ||
        f->format != AV_PIX_FMT_YUV420P10LE || (f->width & 1) || (f->height & 7) ||
        f->width > 4096 || f->height > 2730) {
        ret = AVERROR(EINVAL);
        goto fail;
    }
    ret = tr_begin(avctx->opaque, f->width, f->height, s->active_tile_cols,
                   s->s.h.refidx[0], s->s.h.refidx[1], s->s.h.refidx[2],
                   s->s.h.refreshrefmask, s->s.h.invisible);
    if (ret < 0)
        goto fail;

    // main tile decode loop''')
    return replace(text, '    } while (s->pass++ == 1);', '''    } while (s->pass++ == 1);

    ret = tr_submit(avctx->opaque, s->lflvl, s->s.h.filter.level, s->s.h.filter.sharpness);
    if (ret < 0)
        goto fail;''')


def block_source(text):
    # Keep decode_mode, dequantization, EOBs, probability adaptation and mask
    # generation identical to the decoder. Only replace pixel reconstruction.
    start = text.index('    // emulated overhangs', text.index('void ff_vp9_decode_block('))
    end = text.index('    // pick filter level', start)
    text = text[:start] + '''    if (!td->error_info)
        td->error_info = tr_record(td);

''' + text[end:]
    # The frame gate above guarantees 10-bit 4:2:0 and single-pass tile
    # threading. Let the compiler fold the generic decoder alternatives.
    text = text.replace('s->ss_h', '1').replace('s->ss_v', '1')
    text = text.replace('s->pass', '0').replace('s->bytesperpixel', '2')
    text = text.replace('td->s->s.h.bpp', '10')
    # Reuse the decoder's probability tree verbatim for 10-bit
    # frame-parallel tiles. They never consume symbol counts.
    first = text.index('        if (!vpx_rac_get_prob_branchy(c, tp[2])) { // one')
    last = text.index('#define STORE_COEF', first)
    tree = text[first:last]
    tree = replace(tree, '            if (collect)\n                cnt[band][nnz][1]++;\n', '')
    tree = replace(tree, '            if (collect)\n                cnt[band][nnz][2]++;\n', '')
    fast = """#include "meta.inc"
static av_noinline int tr_fast(VPXRangeCoder *state, int16_t *coef, int n_coeffs,
                                const uint8_t (*p)[6][11], int nnz,
                                const int16_t *scan, const int16_t *qmul)
{
    VPXRangeCoder local = *state;
    VPXRangeCoder *c = &local;
    int i = 0;
    const int is8bitsperpixel = 0, bpp = 10;
    const TrScan *all = tr_lookup(scan, n_coeffs);
    const uint8_t *tp = p[0][nnz];
    uint8_t cache[1024];
    while (vpx_rac_get_prob_branchy(c, tp[0])) {
        int val, rc;
        TrScan entry;
        for (;;) {
            entry = all[i];
            rc = (uint16_t)entry;
            if (vpx_rac_get_prob_branchy(c, tp[1])) break;
            cache[rc] = 0;
            if (++i == n_coeffs) goto done;
            tp = tr_probs(entry, &p[0][0][0], cache);
        }
""" + tree + """
        val = (val * (unsigned)qmul[!!i]) >> (n_coeffs == 1024);
        AV_WN32A(&coef[2 * rc], vp89_rac_get(c) ? -val : val);
        if (++i == n_coeffs) break;
        tp = tr_probs(entry, &p[0][0][0], cache);
    }
done:
    *state = local;
    return i;
}

"""
    idx = text.index('static int decode_coeffs_b_16bpp(')
    text = text[:idx] + fast + text[idx:]
    for name in ('decode_coeffs_b_16bpp', 'decode_coeffs_b32_16bpp'):
        start = text.index('#if ARCH_AARCH64', text.index('static int ' + name + '('))
        end = text.index('#endif', start)
        text = text[:start] + """#if ARCH_AARCH64
    if (td->s->s.h.parallelmode)
        return tr_fast(td->c, coef, n_coeffs, p, nnz, scan, qmul);
""" + text[end:]
    return replace(text, 'void ff_vp9_decode_block(',
                   '#include "record.inc"\n\nvoid ff_vp9_decode_block(')


def range_reader(codec, frame, block):
    # Both subranges are always nonzero. Once normalized to [128,255],
    # splitting by 1 + floor((high - 1) * prob / 256) gives [1,high-1].
    # CLZ replaces the shift lookup on the AArch64 hot path. Keep the
    # pinned FFmpeg struct layout, refill width and short-tail behavior.
    rac = (codec / 'vpx_rac.h').read_text()
    rac = replace(rac, 'int shift = ff_vpx_norm_shift[c->high];',
                  'unsigned shift = __builtin_clz((unsigned)c->high << 24);')
    rac = replace(rac, 'if(bits >= 0 && c->buffer < c->end)',
                  'if (__builtin_expect(bits >= 0, 0) && c->buffer < c->end)')
    rac = rac.replace('1 + (((c->high - 1) * prob) >> 8)',
                      '(((unsigned)(c->high - 1) * prob + 256) >> 8)')
    # Include before vp89_rac.h so both generated sources share the
    # private header, leaving the FFmpeg library untouched.
    Path('tr_rac.h').write_text(rac)
    include = '#include "vp89_rac.h"'
    prefix = '#include "tr_rac.h"\n' + include
    frame = replace(frame, include, prefix)
    block = replace(block, include, prefix)

    # Use this reader for motion vectors too. Probabilities are unchanged.
    motion = replace((codec / 'vp9mvs.c').read_text(), 'ff_vp9_fill_mv(', 'tr_fill_mv(')
    block = block.replace('ff_vp9_fill_mv(', 'tr_fill_mv(')
    first = block.index('static av_always_inline void setctx_2d')
    block = block[:first] + motion + '\n\n' + block[first:]
    # The frame gate guarantees 4:2:0. For sign bits prob=128, so the
    # split above equals (high + 1) >> 1, as used in vpx_rac_get.
    block = replace(block, 'if (s->ss_##dir2)', 'if (1)')
    block = block.replace('vp89_rac_get(c) ? -val : val', 'vpx_rac_get(c) ? -val : val')
    block = replace(block, 'static av_noinline int tr_fast(',
                    'static av_noinline __attribute__((hot)) int tr_fast(')
    return frame, block


def parallel_modes(frame, block):
    # FFmpeg only adapts probabilities from mode and partition counts
    # when frame-parallel mode is off. Preserve its full parser there.
    first = block.index('static void decode_mode(VP9TileData *td)')
    last = block.index('\n}', first) + 2
    simple = replace(block[first:last], 'decode_mode(', 'tr_mode(')
    simple = re.sub(r'td->counts\.[^;\n]+\+\+;', '(void)0;', simple)
    if 'td->counts.' in simple:
        raise RuntimeError('Unexpected counter in VP9 mode parser')
    block = block[:first] + simple + '\n\n' + block[first:]
    block = replace(block, '        decode_mode(td);',
                    '        if (s->s.h.parallelmode) tr_mode(td); else decode_mode(td);')
    frame = replace(frame, '    td->counts.partition[bl][c][bp]++;',
                    '    if (!s->s.h.parallelmode) td->counts.partition[bl][c][bp]++;')
    return frame, block


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit('usage: translate.py PATH_TO_FFMPEG')
    codec = Path(sys.argv[1]) / 'libavcodec'
    frame = frame_source((codec / 'vp9.c').read_text())
    block = block_source((codec / 'vp9block.c').read_text())
    frame, block = parallel_modes(frame, block)
    frame, block = range_reader(codec, frame, block)
    Path('translate_frame.c').write_text(frame)
    Path('translate_block.c').write_text(block)
