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


def lazy_planes(codec, text):
    # Reuse the pinned allocator's actual plane sizes, padding and lifetime.
    # Only the private Vulkan decoder takes this path. Preserve user callbacks
    # and leave the reference decoder and normal FFmpeg build unchanged.
    pool = (codec / 'get_buffer.c').read_text()
    pool = replace(pool, 'int avcodec_default_get_buffer2(', 'static int tr_get_buffer2(')
    start = pool.index('case AVMEDIA_TYPE_VIDEO: {')
    end = pool.index('case AVMEDIA_TYPE_AUDIO: {', start)
    video = replace(pool[start:end], 'av_buffer_allocz);', 'tr_zero_plane);')
    pool = '#include "plane_pool.h"\n' + pool[:start] + video + pool[end:]
    init = 'static av_cold int vp9_decode_init(AVCodecContext *avctx)\n{'
    return replace(text, init, pool + '\n' + init + """
    if (avctx->opaque && avctx->get_buffer2 == avcodec_default_get_buffer2)
        avctx->get_buffer2 = tr_get_buffer2;""")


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
        f->width > 4096 || f->height > 3840 || f->width * f->height > 3840 * 2160) {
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

    ret = tr_submit(avctx->opaque, avctx, s->s.h.filter.level, s->s.h.filter.sharpness);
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
    fast = """static av_noinline __attribute__((hot)) int tr_fast(VPXRangeCoder *state, int16_t *coef, int n_coeffs,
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
    do {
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
    } while (vpx_rac_get_prob_branchy(c, tp[0]));
done:
    *state = local;
    return i;
}

"""
    # A 4x4 or 8x8 scan never looks back more than twelve positions.
    # The smaller parser uses a 48-bit queue of those context sums.
    # Each zero just advances the queue. Both parsers use the same tree.
    small = replace(fast, 'tr_fast(', 'tr_small(')
    small = replace(small, '    uint8_t cache[1024];', '    uint64_t sums = 0;')
    small = replace(small, '        int val, rc;', '        int val, rc, energy;')
    small = replace(small, '            rc = (uint16_t)entry;', '            rc = entry & 63;')
    small = replace(small, '            cache[rc] = 0;\n', '')
    small = small.replace('cache[rc]', 'energy')
    small = replace(small, '        val = (val * (unsigned)qmul[!!i]) >> (n_coeffs == 1024);',
                    """        sums += (entry >> 16) * energy;
        val = val * (unsigned)qmul[!!i];""")
    small = small.replace('tr_probs(entry, &p[0][0][0], cache)',
                          'tr_context(entry, (const uint8_t *)p, &sums)')
    idx = text.index('static int decode_coeffs_b_16bpp(')
    text = text[:idx] + '#include "meta.inc"\n' + small + fast + text[idx:]

    # Read the first EOB flag inline so an empty transform needs no parser
    # call or cache. Keep the original count-collecting path out of line.
    for name in ('decode_coeffs_b_16bpp', 'decode_coeffs_b32_16bpp'):
        first = text.index('static int ' + name + '(')
        last = text.index('\n}', first) + 2
        signature, body = text[first:last].split('#if ARCH_AARCH64')
        normal = signature.replace('static int ', 'static av_noinline int tr_slow_') + body.split('#endif\n')[1]
        quick = signature.replace('static int ', 'static av_always_inline int ') + """#if ARCH_AARCH64
    if (td->s->s.h.parallelmode) {
        if (!vpx_rac_get_prob_branchy(td->c, p[0][nnz][0])) return 0;
        if (n_coeffs <= 64)
            return tr_small(td->c, coef, n_coeffs, p, nnz, scan, qmul);
        return tr_fast(td->c, coef, n_coeffs, p, nnz, scan, qmul);
    }
#endif
    return tr_slow_""" + name + """(td, coef, n_coeffs, cnt, eob, p, nnz, scan, nb, band_counts, qmul);
}"""
        text = text[:first] + normal + '\n\n' + quick + text[last:]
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


def motion_contexts(block):
    # Above and left subblock context copies duplicate the frame's bottom
    # right pair on all non-split 8x8 and larger cells. Only the low bit of
    # the partition context denotes a half-width or half-height neighbor.
    # Read the frame pair directly except for these half-cell predictors.
    for direction, src, offset, bit in (
        ('above', 's->', 'col', '(sb & 1)'),
        ('left', 'td->', 'row7', '(sb >> 1)'),
    ):
        first = block.index('                RETURN_MV(' + src + direction + '_mv_ctx')
        first = block.rindex('            if (mv->ref[0]', 0, first)
        last = block.index('\n        }', first)
        test = f'({src}{direction}_partition_ctx[{offset}] & 1) && !{bit}'
        pairs = f'{src}{direction}_mv_ctx[2 * {offset}]'
        block = block[:first] + f'''            const VP9mv *pair = {test} ? {pairs} : mv->mv;
            if (mv->ref[0] == ref)
                RETURN_MV(pair[0]);
            else if (mv->ref[1] == ref)
                RETURN_MV(pair[1]);''' + block[last:]
    # The block recorder and predictors use slot zero on every unsplit
    # block. Store only that slot and read it for the shared frame pair.
    for name in ['tr_mode', 'decode_mode']:
        first = block.index('static void ' + name + '(')
        last = block.index('\n}', first)
        mode = block[first:last]
        start = mode.index('\n', mode.index('tr_fill_mv(td, b->mv[0], b->mode[0], -1);'))
        stop = mode.index('\n        }', start)
        mode = mode[:start] + mode[stop:]
        start = mode.index('    if (!s->s.h.keyframe', mode.index('#undef SET_CTXS'))
        stop = mode.index('    // FIXME kinda ugly', start)
        mode = mode[:start] + '''    if (!b->intra && b->bs > BS_8x8) {
        AV_COPY32(&td->left_mv_ctx[row7 * 2][0], &b->mv[1][0]);
        AV_COPY32(&td->left_mv_ctx[row7 * 2][1], &b->mv[1][1]);
        AV_COPY32(&s->above_mv_ctx[col * 2][0], &b->mv[2][0]);
        AV_COPY32(&s->above_mv_ctx[col * 2][1], &b->mv[2][1]);
    }
    int last_mv = b->bs > BS_8x8 ? 3 : 0;
''' + mode[stop:].replace('b->mv[3]', 'b->mv[last_mv]')
        block = block[:first] + mode + block[last:]
    return block


def fixed_trees(frame, block):
    # The partition, motion joint and fractional motion trees in vp9data.c
    # share the four-symbol order 0, 10, 110, 111. Inline their decisions,
    # retaining the original range updates and probabilities.
    def lower(src, name, reader):
        return re.sub(r'vp89_rac_get_tree\(td->c, ff_vp9_' + name + r'_tree,\s*',
                      reader + '(td->c, ', src)

    four = '''static av_always_inline int tr_four(VPXRangeCoder *c, const uint8_t *p)
{
    if (!vpx_rac_get_prob_branchy(c, p[0])) return 0;
    if (!vpx_rac_get_prob_branchy(c, p[1])) return 1;
    return 2 + vpx_rac_get_prob(c, p[2]);
}

'''
    modes = '''static av_always_inline int tr_inter_mode(VPXRangeCoder *c, const uint8_t *p)
{
    if (!vpx_rac_get_prob_branchy(c, p[0])) return ZEROMV;
    if (!vpx_rac_get_prob_branchy(c, p[1])) return NEARESTMV;
    return vpx_rac_get_prob(c, p[2]) ? NEWMV : NEARMV;
}

static av_always_inline int tr_filter_mode(VPXRangeCoder *c, const uint8_t *p)
{
    if (!vpx_rac_get_prob_branchy(c, p[0])) return 0;
    return 1 + vpx_rac_get_prob(c, p[1]);
}

'''
    frame = lower(frame, 'partition', 'tr_four')
    frame = replace(frame, 'static void decode_sb(', four + 'static void decode_sb(')
    block = lower(block, 'inter_mode', 'tr_inter_mode')
    block = lower(block, 'filter', 'tr_filter_mode')
    block = lower(block, 'mv_fp', 'tr_four')
    block = lower(block, 'mv_joint', 'tr_four')
    block = replace(block, 'static av_always_inline int read_mv_component(',
                    four + modes + 'static av_always_inline int read_mv_component(')
    return frame, block


def single_reference(block):
    # For nonsegmented, single-reference inter frames, let the compiler
    # remove the compound/segmentation trees and sub-8x8 motion states.
    # The specialized function is derived from the same FFmpeg parser.
    first = block.index('static void tr_mode(VP9TileData *td)')
    last = block.index('\n}', first) + 2
    quick = block[first:last].replace('static void tr_mode(', 'static av_noinline void tr_single(')
    for member in ['keyframe', 'intraonly', 'segmentation.enabled']:
        quick = quick.replace('s->s.h.' + member, '0')
    quick = quick.replace('s->s.h.comppredmode', 'PRED_SINGLEREF')
    quick = quick.replace('s->s.h.filtermode == FILTER_SWITCHABLE', '1')
    quick = quick.replace('s->s.h.txfmmode == TX_SWITCHABLE', '1')
    quick = quick.replace('b->bs > BS_8x8', '0').replace('b->bs <= BS_8x8', '1')
    quick = quick.replace('s->above_comp_ctx[col]', '0').replace('td->left_comp_ctx[row7]', '0')
    # Keep the reader local except during the one call that can consume
    # motion bits through td->c. Sub-8x8 blocks use the general parser.
    quick = quick.replace('(td->c,', '(&reader,')
    quick = replace(quick, '    const VP9Context *s = td->s;', '''    VPXRangeCoder reader = *td->c;
    const VP9Context *s = td->s;''')
    quick = replace(quick, '            tr_fill_mv(td, b->mv[0], b->mode[0], -1);', '''            *td->c = reader;
            tr_fill_mv(td, b->mv[0], b->mode[0], -1);
            reader = *td->c;''')
    quick = quick[:-1] + '    *td->c = reader;\n}'
    block = block[:first] + quick + '\n\n' + block[first:]
    block = replace(block, '        if (s->s.h.parallelmode) tr_mode(td); else decode_mode(td);',
                    '''        if (!s->s.h.parallelmode) decode_mode(td);
        else if (!s->s.h.keyframe && !s->s.h.intraonly && !s->s.h.segmentation.enabled &&
                 s->s.h.comppredmode == PRED_SINGLEREF && s->s.h.filtermode == FILTER_SWITCHABLE &&
                 s->s.h.txfmmode == TX_SWITCHABLE && b->bs <= BS_8x8) tr_single(td);
        else tr_mode(td);''')
    return block


def key_modes(block):
    # A parallel keyframe has neither motion syntax nor inter references.
    # Keep its fixed intra tree separate from the hot inter parser.
    tree = """static av_always_inline int tr_intra_mode(VPXRangeCoder *c, const uint8_t *p)
{
    if (!vpx_rac_get_prob_branchy(c, p[0])) return DC_PRED;
    if (!vpx_rac_get_prob_branchy(c, p[1])) return TM_VP8_PRED;
    if (!vpx_rac_get_prob_branchy(c, p[2])) return VERT_PRED;
    if (!vpx_rac_get_prob_branchy(c, p[3])) {
        if (!vpx_rac_get_prob_branchy(c, p[4])) return HOR_PRED;
        return vpx_rac_get_prob(c, p[5]) ? VERT_RIGHT_PRED : DIAG_DOWN_RIGHT_PRED;
    }
    if (!vpx_rac_get_prob_branchy(c, p[6])) return DIAG_DOWN_LEFT_PRED;
    if (!vpx_rac_get_prob_branchy(c, p[7])) return VERT_LEFT_PRED;
    return vpx_rac_get_prob(c, p[8]) ? HOR_UP_PRED : HOR_DOWN_PRED;
}

"""
    first = block.index('static void tr_mode(VP9TileData *td)')
    last = block.index('\n}', first) + 2
    key = block[first:last].replace('static void tr_mode(', 'static av_noinline void tr_key(')
    key = key.replace('s->s.h.keyframe || s->s.h.intraonly', '1')
    key = key.replace('!s->s.h.keyframe && !s->s.h.intraonly', '0')
    key = key.replace('s->s.h.segmentation.enabled', '0')
    key = re.sub(r'vp89_rac_get_tree\(td->c, ff_vp9_intramode_tree,\s*',
                 'tr_intra_mode(td->c, ', key)
    key = key.replace('(td->c,', '(&reader,')
    key = replace(key, '    const VP9Context *s = td->s;', """    VPXRangeCoder reader = *td->c;
    const VP9Context *s = td->s;""")
    key = key[:-1] + '    *td->c = reader;\n}'
    block = block[:first] + tree + key + '\n\n' + block[first:]
    return replace(block, '        else tr_mode(td);', """        else if ((s->s.h.keyframe || s->s.h.intraonly) && !s->s.h.segmentation.enabled)
            tr_key(td);
        else tr_mode(td);""")


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit('usage: translate.py PATH_TO_FFMPEG')
    codec = Path(sys.argv[1]) / 'libavcodec'
    frame = frame_source((codec / 'vp9.c').read_text())
    block = block_source((codec / 'vp9block.c').read_text())
    frame, block = parallel_modes(frame, block)
    frame, block = range_reader(codec, frame, block)
    block = motion_contexts(block)
    frame, block = fixed_trees(frame, block)
    block = single_reference(block)
    block = key_modes(block)
    Path('translate_frame.c').write_text(lazy_planes(codec, frame))
    Path('translate_block.c').write_text(block)
