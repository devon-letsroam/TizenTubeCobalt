#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Generate private copies of the pinned FFmpeg sources for the GPU probe."""
from pathlib import Path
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
    if (!tr_current || tr_current->width != s->w || tr_current->height != s->h ||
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
    text = replace(text, '    // main tile decode loop', '''    if (!avctx->opaque || avctx->active_thread_type != FF_THREAD_SLICE ||
        f->format != AV_PIX_FMT_YUV420P10LE || (f->width | f->height) & 15 ||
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
    return replace(text, 'void ff_vp9_decode_block(',
                   '#include "record.inc"\n\nvoid ff_vp9_decode_block(')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit('usage: translate.py PATH_TO_FFMPEG')
    codec = Path(sys.argv[1]) / 'libavcodec'
    frame = frame_source((codec / 'vp9.c').read_text())
    block = block_source((codec / 'vp9block.c').read_text())
    Path('translate_frame.c').write_text(frame)
    Path('translate_block.c').write_text(block)
