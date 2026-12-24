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
    if (!tr_current || tr_current->width != 8 * s->cols || tr_current->height != 8 * s->rows ||
        tr_current->visible_height != s->h ||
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
    # A frame-parallel hidden picture may have more independent columns
    # than workers. Resume a column only at a full superblock row boundary.
    # All entropy, neighbor, residual and command state remains per-column.
    first = text.index('int decode_tiles_mt(')
    end = text.index('\n}', first) + 2
    worker = text[first:end]
    worker = 'int tr_decode_rows(AVCodecContext *avctx, int jobnr, int begin, int stop)\n' + worker[worker.index('{'):]
    worker = replace(worker, '    jobnr = ((const int *)tdata)[jobnr];\n', '')
    worker = replace(worker, '        td->c = &td->c_b[tile_row];', """        if (stop) {
            // Sliced dispatch is restricted to streams with one tile row.
            tile_row_start = begin * 8;
            tile_row_end = stop * 8;
            yoff += ls_y * 64 * begin;
            uvoff += (ls_uv * 64 >> s->ss_v) * begin;
        }
        td->c = &td->c_b[tile_row];""")
    worker = replace(worker, '    if (!td->error_info && s->s.h.filter.level',
                     '    if ((!stop || stop == s->sb_rows) && !td->error_info && s->s.h.filter.level')
    text = text[:first] + worker + """

static int decode_tiles_mt(AVCodecContext *avctx, void *tdata, int jobnr, int threadnr)
{
    return tr_decode_rows(avctx, ((const int *)tdata)[jobnr], 0, 0);
}

typedef struct TrPart {
    atomic_uint work;
    int row;
} TrPart;

static int tr_work_rows(AVCodecContext *avctx, void *tdata, int jobnr, int threadnr)
{
    VP9Context *s = avctx->priv_data;
    TrPart *parts = tdata;
    for (;;) {
        int index = 0;
        unsigned best = 0;
        for (int i = 0; i < s->active_tile_cols; ++i) {
            unsigned work = atomic_load_explicit(&parts[i].work, memory_order_relaxed);
            if (work > best) {
                best = work;
                index = i;
            }
        }
        // Zero means finished or owned. An owner republishes its column
        // before checking for more work, so no column can be stranded.
        if (!best) return 0;
        TrPart *part = parts + index;
        if (!atomic_compare_exchange_strong_explicit(&part->work, &best, 0,
                                                      memory_order_acquire, memory_order_relaxed))
            continue;

        int start = part->row;
        int stop = FFMIN(start + 4, s->sb_rows);
        int ret = tr_decode_rows(avctx, index, start, stop);
        if (ret < 0) return ret;
        if (s->td[index].error_info < 0) return s->td[index].error_info;
        if (stop != s->sb_rows) {
            const VPXRangeCoder *c = s->td[index].c;
            unsigned bytes = c->buffer < c->end ? (unsigned)(c->end - c->buffer) : 0;
            part->row = stop;
            // Hand off all preceding writes, including the private range
            // reader, edge contexts and the current upload arena cursor.
            atomic_store_explicit(&part->work, bytes + 1 + (s->sb_rows - stop) * 256,
                                  memory_order_release);
        }
    }
}
""" + text[end:]
    text = '#include <stdatomic.h>\n' + text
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
            // Sharing row groups helps even with smaller visible packets
            // when four workers have eight independent columns to pull.
            // Keep tiny pictures and other configurations on the old gate.
            int threshold = avctx->thread_count == 4 && s->active_tile_cols == 8 &&
                            !s->s.h.keyframe && !s->s.h.intraonly ? 8192 : 32768;
            if ((s->s.h.invisible || pkt->size >= threshold) &&
                s->s.h.parallelmode && s->s.h.tiling.tile_rows == 1 &&
                avctx->thread_count > 1 && s->active_tile_cols > avctx->thread_count &&
                s->sb_rows >= 8) {
                TrPart parts[64];
                for (int q = 0; q < s->active_tile_cols; ++q) {
                    parts[q].row = 0;
                    atomic_init(&parts[q].work, lengths[q] + 1 + s->sb_rows * 256);
                }
                avctx->execute2(avctx, tr_work_rows, parts, NULL, avctx->thread_count);
            } else {
                avctx->execute2(avctx, decode_tiles_mt, order, NULL, s->s.h.tiling.tile_cols);
            }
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
    text = replace(text, '    // main tile decode loop', '''    // Storage is rounded up to whole transform blocks. Keep the
    // original dimensions for motion compensation and presentation.
    if (!avctx->opaque || avctx->active_thread_type != FF_THREAD_SLICE ||
        f->format != AV_PIX_FMT_YUV420P10LE || f->width < 64 || f->height < 64 ||
        f->width > 3840 || f->height > 3840 || (f->width > 2160 && f->height > 2160)) {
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
    # Reuse FFmpeg's 10-bit magnitude tree. Start without adaptation
    # counters, then specialize a second reader that records every token.
    first = text.index('        if (!vpx_rac_get_prob_branchy(c, tp[2])) { // one')
    last = text.index('#define STORE_COEF', first)
    tree = text[first:last]
    tree = replace(tree, '            if (collect)\n                cnt[band][nnz][1]++;\n', '')
    tree = replace(tree, '            if (collect)\n                cnt[band][nnz][2]++;\n', '')
    # Share the table and arithmetic tree, with one refill check
    # for the frequent zero and signed-one paths.
    tree = replace(tree, 'vpx_rac_get_prob_branchy(c, tp[2])', 'tr_symbol(&r, tp[2], 0)')
    tree = re.sub(r'vpx_rac_get_prob(?:_branchy)?\(c, ([^()]+)\)', r'tr_symbol(&r, \1, 1)', tree)
    fast = """static av_noinline __attribute__((hot)) int tr_fast(VPXRangeCoder *state, int16_t *coef, int n_coeffs,
                                const uint8_t (*p)[6][11], int nnz,
                                const int16_t *scan, const int16_t *qmul)
{
    TrReader r = { (uint64_t)state->code_word << 40, (unsigned)state->high,
                   state->bits, state->buffer, state->end };
    tr_initialize(&r);
    int i = 0;
    const int is8bitsperpixel = 0, bpp = 10;
    const TrScan *all = tr_lookup(scan, n_coeffs);
    const TrScan *it = all;
    const uint8_t *tp = p[0][nnz];
    uint8_t cache[1024];
    do {
        int val, rc;
        TrScan entry;
        for (;;) {
            entry = *it++;
            rc = (uint16_t)entry;
            if (tr_symbol(&r, tp[1], 1)) break;
            cache[rc] = 0;
            if (++i == n_coeffs) goto done;
            tp = tr_probs(entry, &p[0][0][0], cache);
        }
""" + tree + """
        val = (val * (unsigned)qmul[!!i]) >> (n_coeffs == 1024);
        AV_WN32A((uint8_t *)coef + 4 * (unsigned)rc, tr_signed(&r, val));
        if (++i == n_coeffs) break;
        tp = tr_probs(entry, &p[0][0][0], cache);
    } while (tr_next_coeff(&r, tp[0]));
done:
    tr_finish_reader(state, &r);
    return i;
}

"""
    # A 4x4 or 8x8 scan never looks back more than twelve positions.
    # The smaller parser uses a 48-bit queue of those context sums.
    # Each zero just advances the queue. Both parsers use the same tree.
    small = replace(fast, 'tr_fast(', 'tr_small(')
    small = replace(small, '    uint8_t cache[1024];', '    uint64_t sums = 0x1111111111111111ull;')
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
    # Generate a second copy only for frames requiring adaptive symbol
    # counts. Every visited position has a token update. EOB is read once
    # at entry and after nonzero tokens unless the scan is already full.
    def counted(source, lookup, update):
        source = replace(source, 'static av_noinline __attribute__((hot)) int tr_',
                         'static av_noinline int tr_count_')
        source = replace(source, 'const int16_t *qmul)',
                         'const int16_t *qmul, unsigned (*cnt)[6][3], unsigned (*eob)[6][2])')
        source = replace(source, '    int i = 0;', '    int i = 0, band = 0;')
        source = replace(source, '            if (tr_symbol(&r, tp[1], 1)) break;',
                         """            if (tr_symbol(&r, tp[1], 1)) break;
            cnt[band][nnz][0]++;""")
        source = replace(source, '        if (!tr_symbol(&r, tp[2], 0)) { // one',
                         """        int more = tr_symbol(&r, tp[2], 0);
        cnt[band][nnz][1 + more]++;
        if (!more) {""")
        if source.count(lookup) != 2:
            raise RuntimeError('Unexpected VP9 coefficient context updates')
        source = source.replace(lookup, update)
        return replace(source, '    } while (tr_next_coeff(&r, tp[0]));',
                       """        int next = tr_next_coeff(&r, tp[0]);
        eob[band][nnz][next]++;
        if (!next) break;
    } while (1);""")

    counted_small = counted(small, 'tr_context(entry, (const uint8_t *)p, &sums)',
                            'tr_counted(p, (uint16_t)entry >> 6, tr_small_context(&sums), &band, &nnz)')
    counted_fast = counted(fast, 'tr_probs(entry, &p[0][0][0], cache)',
                           'tr_counted(p, entry >> 48, tr_large_context(entry, cache), &band, &nnz)')
    parsers = small + fast + counted_small + counted_fast
    text = text[:idx] + '#include "meta.inc"\n' + parsers + text[idx:]

    # Keep empty transforms inline. Only the adaptive version updates EOB.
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
    int first = vpx_rac_get_prob_branchy(td->c, p[0][nnz][0]);
    eob[0][nnz][first]++;
    if (!first) return 0;
    if (n_coeffs <= 64)
        return tr_count_small(td->c, coef, n_coeffs, p, nnz, scan, qmul, cnt, eob);
    return tr_count_fast(td->c, coef, n_coeffs, p, nnz, scan, qmul, cnt, eob);
#else
    return tr_slow_""" + name + """(td, coef, n_coeffs, cnt, eob, p, nnz, scan, nb, band_counts, qmul);
#endif
}"""
        text = text[:first] + normal + '\n\n' + quick + text[last:]
    # One complete 8x8 cell with an 8x8 transform contains one Y,
    # one U and one V transform. Constant-fold the loop bounds while
    # preserving the original scans, neighbor state and symbol counts.
    first = text.index('static av_always_inline int decode_coeffs(')
    last = text.index('\n}', first) + 2
    cell = replace(text[first:last], 'static av_always_inline int decode_coeffs(',
                   'static av_noinline int tr_coeff8(')
    for i, axis, pos, size in ((0, 'cols', 'col', 'w4'), (1, 'rows', 'row', 'h4')):
        cell = replace(cell, f'ff_vp9_bwh_tab[1][b->bs][{i}] << 1', '2')
        cell = replace(cell, f'FFMIN(2 * (s->{axis} - {pos}), {size})', '2')
    cell = cell.replace('b->tx', 'TX_8X8').replace('b->uvtx', 'TX_4X4')
    text = text[:first] + cell + '\n\n' + text[first:]
    text = replace(text, 'has_coeffs = decode_coeffs_16bpp(td);',
                   'has_coeffs = bs == BS_8x8 && b->tx == TX_8X8 ? tr_coeff8(td, 0) : decode_coeffs_16bpp(td);')
    # Fast exits below occur after optional block-structure reporting.
    text = replace(text, '        if (!b->skip) {\n            int has_coeffs;',
                   """        if (b->skip && !b->intra && !b->comp && !td->error_info &&
            (bs == BS_8x8 || bs == BS_16x16) && tr_skipped(td, lflvl))
            return;
        if (!b->skip) {
            int has_coeffs;""")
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


def parallel_motion(block):
    # tr_single shares a local range reader across mode and motion syntax.
    # tr_mode does the same for compound, segmented and smaller blocks.
    # The frame-parallel decoder never reads the adaptation counts. Keep
    # FFmpeg's predictor, precision adjustment and component reconstruction.
    first = block.index('static av_always_inline int read_mv_component(')
    last = block.index('\n}', block.index('void tr_fill_mv(', first)) + 2
    code = block[first:last] + '\n\n'
    code = re.sub(r'\s*td->counts\.mv_[^;\n]+;', '', code)
    code = replace(code, 'int read_mv_component(VP9TileData *td,',
                   'int tr_direct_component(VP9TileData *td, VPXRangeCoder *r,')
    code = replace(code, 'void tr_fill_mv(VP9TileData *td,',
                   'static av_always_inline void tr_direct_mv(VP9TileData *td, VPXRangeCoder *r,')
    code = replace(code, 'int mode, int sb)', 'int mode, int sb, int single)')
    code = replace(code, 'if (b->comp)', 'if (!single && b->comp)')
    code = code.replace('find_ref_mvs(td,', 'tr_pred_mv(td,')
    code = code.replace('read_mv_component(td,', 'tr_direct_component(td, r,')
    code = code.replace('td->c,', 'r,')
    code = replace(code, 'vp89_rac_get_tree(r, ff_vp9_mv_class_tree,\n                                 ',
                   'tr_direct_class(r, ')
    if re.search(r'td->(?:counts|c)\b', code):
        raise RuntimeError('Unexpected state access in VP9 motion parser')
    # Direct expansion of ff_vp9_mv_class_tree in the pinned vp9data.c.
    return """// For whole 8x8 and 16x16 blocks the first two candidates are
// always top then left. FFmpeg compares raw vectors before clipping.
// Fall back on any miss, including a second reference in either pair.
static av_always_inline void tr_pred_mv(VP9TileData *td, VP9mv *pmv,
                                         int ref, int z, int idx, int sb)
{
    const VP9Context *s = td->s;
    int row = td->row, col = td->col;
    if (sb == -1 && row > 0 && (td->b->bs == BS_8x8 || td->b->bs == BS_16x16)) {
        const VP9mvrefPair *pairs = s->s.frames[CUR_FRAME].mv;
        const VP9mvrefPair *top = &pairs[(row - 1) * s->sb_cols * 8 + col];
        if (top->ref[0] == ref) {
            if (!idx) {
                clamp_mv(pmv, &top->mv[0], td);
                return;
            }
            if (col > td->tile_col_start) {
                const VP9mvrefPair *left = &pairs[row * s->sb_cols * 8 + col - 1];
                uint32_t first = AV_RN32A(&top->mv[0]);
                if (left->ref[0] == ref && first != 0x80008000U && first != AV_RN32A(&left->mv[0])) {
                    clamp_mv(pmv, &left->mv[0], td);
                    return;
                }
            }
        }
    }
    find_ref_mvs(td, pmv, ref, z, idx, sb);
}

static av_always_inline int tr_direct_class(VPXRangeCoder *r, const uint8_t *p)
{
    if (!vpx_rac_get_prob_branchy(r, p[0])) return 0;
    if (!vpx_rac_get_prob_branchy(r, p[1])) return 1;
    if (!vpx_rac_get_prob_branchy(r, p[2])) return 2 + vpx_rac_get_prob(r, p[3]);
    if (!vpx_rac_get_prob_branchy(r, p[4])) return 4 + vpx_rac_get_prob(r, p[5]);
    if (!vpx_rac_get_prob_branchy(r, p[6])) return 6;
    if (!vpx_rac_get_prob_branchy(r, p[7])) return 7 + vpx_rac_get_prob(r, p[8]);
    return 9 + vpx_rac_get_prob(r, p[9]);
}

""" + code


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
    # Sub-8x8 and compound blocks still go through tr_mode below.
    quick = quick.replace('(td->c,', '(&reader,')
    quick = replace(quick, '    const VP9Context *s = td->s;', '''    VPXRangeCoder reader = *td->c;
    const VP9Context *s = td->s;''')
    quick = replace(quick, 'tr_fill_mv(td, b->mv[0], b->mode[0], -1);',
                    'tr_direct_mv(td, &reader, b->mv[0], b->mode[0], -1, 1);')
    quick = replace(quick, 'vref = b->ref[b->comp ? s->s.h.signbias[s->s.h.varcompref[0]] : 0];',
                    'vref = b->ref[0];')
    quick = quick.replace('} else if (b->comp) {', '} else if (0) {')
    quick = quick[:-1] + '    *td->c = reader;\n}'
    # Most motion blocks are 8x8 or 16x16. Fix their context widths
    # and reference-store bounds, retaining the partial 16x16 edge.
    cells = ''
    for size in (8, 16):
        bs = f'BS_{size}x{size}'
        cell = replace(quick, 'void tr_single(', f'void tr_single{size}(').replace('b->bs', bs)
        for axis in (0, 1):
            cell = cell.replace(f'ff_vp9_bwh_tab[1][{bs}][{axis}]', str(size // 8))
        if size == 8:
            cell = replace(cell, 'FFMIN(s->cols - col, bw4)', '1')
            cell = replace(cell, 'FFMIN(s->rows - row, bh4)', '1')
        cells += cell + '\n\n'
    generic = block[first:last].replace('(td->c,', '(&reader,')
    generic = replace(generic, '    const VP9Context *s = td->s;', '''    VPXRangeCoder reader = *td->c;
    const VP9Context *s = td->s;''')
    generic = replace(generic, 'tr_fill_mv(td, b->mv[0], b->mode[0], -1);',
                      'tr_direct_mv(td, &reader, b->mv[0], b->mode[0], -1, 0);')
    generic = generic.replace('tr_fill_mv(td, ', 'tr_other_mv(td, &reader, ')
    generic = generic[:-1] + '    *td->c = reader;\n}'
    helper = parallel_motion(block)
    helper += '''static av_noinline void tr_other_mv(VP9TileData *td, VPXRangeCoder *r, VP9mv *mv, int mode, int sb)
{
    tr_direct_mv(td, r, mv, mode, sb, 0);
}

'''
    block = block[:first] + helper + quick + '\n\n' + cells + generic + block[last:]
    block = replace(block, '        if (s->s.h.parallelmode) tr_mode(td); else decode_mode(td);',
                    '''        if (!s->s.h.parallelmode) decode_mode(td);
        else if (!s->s.h.keyframe && !s->s.h.intraonly && !s->s.h.segmentation.enabled &&
                 s->s.h.comppredmode == PRED_SINGLEREF && s->s.h.filtermode == FILTER_SWITCHABLE &&
                 s->s.h.txfmmode == TX_SWITCHABLE && b->bs <= BS_8x8) {
            if (bs == BS_8x8) tr_single8(td);
            else if (bs == BS_16x16) tr_single16(td);
            else tr_single(td);
        }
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
    key = re.sub(r'vp89_rac_get_tree\(&reader, ff_vp9_intramode_tree,\s*',
                 'tr_intra_mode(&reader, ', key)
    block = block[:first] + tree + key + '\n\n' + block[first:]
    return replace(block, '        else tr_mode(td);', """        else if ((s->s.h.keyframe || s->s.h.intraonly) && !s->s.h.segmentation.enabled)
            tr_key(td);
        else tr_mode(td);""")


def private_contexts(frame, block):
    # The reference decoder uses one above-row array per field. At 4K its
    # eight columns write adjacent stretches of 56 or 64 consecutive bytes.
    # The GPU handles edge extension, so the per-column edge scratch is idle.
    # Keep identical global column indices and independent tile lifetimes.
    if 'edge_emu_buffer' in frame or 'edge_emu_buffer' in block:
        raise RuntimeError('Pinned VP9 decoder uses edge scratch')
    header = '''
typedef struct __attribute__((may_alias)) TrAbove {
    uint8_t above_partition_ctx[512], above_skip_ctx[512], above_txfm_ctx[512];
    uint8_t above_intra_ctx[512], above_ref_ctx[512], above_comp_ctx[512];
    uint8_t above_filter_ctx[512], above_segpred_ctx[512], above_mode_ctx[1024];
    uint8_t above_y_nnz_ctx[1024], above_uv_nnz_ctx[2][512];
} TrAbove;
_Static_assert(sizeof(TrAbove) <= sizeof(((VP9TileData *)0)->edge_emu_buffer), "VP9 scratch size");
#define TR_ABOVE(td) ((TrAbove *)(void *)(td)->edge_emu_buffer)
'''
    include = '#include "vp9dec.h"'
    frame = replace(frame, include, include+header)
    block = block.replace(include, include+header, 1)
    block = block.replace('s->above', 'TR_ABOVE(td)->above')
    block = block.replace('TR_ABOVE(td)->above_mv_ctx', 's->above_mv_ctx')
    block = block.replace('SET_CTXS(s, above,', 'SET_CTXS(TR_ABOVE(td), above,')
    frame = replace(frame, 's->above_partition_ctx[col]', 'TR_ABOVE(td)->above_partition_ctx[col]')
    start = frame.index('    memset(s->above_partition_ctx,')
    end = frame.index('    s->pass =', start)
    frame = frame[:start] + frame[end:]
    at = '    td->tile_col_start  = tile_col_start;\n    uvoff ='
    return replace(frame, at, '''    td->tile_col_start  = tile_col_start;
    if (!begin) {
        TrAbove *a = TR_ABOVE(td);
        int x = tile_col_start, n = tile_col_end - x;
        int intra = s->s.h.keyframe || s->s.h.intraonly;
        memset(a->above_partition_ctx + x, 0, n);
        memset(a->above_skip_ctx + x, 0, n);
        memset(a->above_mode_ctx + (x << intra), intra ? DC_PRED : NEARESTMV, n << intra);
        memset(a->above_y_nnz_ctx + 2*x, 0, 2*n);
        memset(a->above_uv_nnz_ctx[0] + x, 0, n);
        memset(a->above_uv_nnz_ctx[1] + x, 0, n);
        memset(a->above_segpred_ctx + x, 0, n);
    }
    uvoff ='''), block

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
    frame, block = private_contexts(frame, block)
    Path('translate_frame.c').write_text(lazy_planes(codec, frame))
    Path('translate_block.c').write_text(block)
