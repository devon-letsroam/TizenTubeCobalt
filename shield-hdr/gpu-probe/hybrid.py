"""Instrument temporary FFmpeg copies. Only used in the offscreen GPU trial."""
import pathlib
import sys

src, tmp, cpp = map(pathlib.Path, sys.argv[1:4])

def replace(s, old, new, n=1):
    if s.count(old) != n:
        raise SystemExit(f"Unexpected source layout for {old}")
    return s.replace(old, new)

# Add storage access to the test pool only. Ordinary playback does not need it.
for name in ('tegra_pool.cc', 'tegra_sync.h', 'tegra_memory.h'):
    s = (cpp / name).read_text()
    if name == 'tegra_memory.h':
        s = replace(s, 'VK_BUFFER_USAGE_TRANSFER_SRC_BIT;',
                    'VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;')
    (tmp / name).write_text(s)

s = (src / 'vp9.c').read_text()
s = replace(s, 'avctx->active_thread_type == FF_THREAD_FRAME && s->s.h.refreshctx && !s->s.h.parallelmode;',
'''avctx->active_thread_type == FF_THREAD_FRAME;
    extern void start_jobs(void);
    start_jobs();''')
# Keep MV and segmentation data ordered. FFmpeg assumes those maps are
# complete at setup for any two-pass frame, even in parallel mode.
s = replace(s, '''        ff_thread_finish_setup(avctx);
    } else if (!s->s.h.refreshctx) {
        ff_thread_finish_setup(avctx);''', '')
s = replace(s, '''            ff_vp9_adapt_probs(s);
            ff_thread_finish_setup(avctx);''', '''            ff_vp9_adapt_probs(s);
        }
        if (s->pass == 1) {
            extern unsigned job_refs(void);
            extern void run_jobs(void);
            ff_thread_finish_setup(avctx);
            unsigned mask = job_refs();
            for (int r = 0; r < 8; ++r)
                if (mask & (1u << r)) ff_progress_frame_await(&s->s.refs[r], INT_MAX);
            if (mask) run_jobs();''')
(tmp / 'vp9.c').write_text(s)

s = (src / 'vp9block.c').read_text()
s = replace(s, '            s->td[0].b++;', '''            const int bw = w4 * 8, bh = h4 * 8;
            if (!b->intra && !b->comp && b->filter < FILTER_BILINEAR &&
                s->s.h.bpp == 10 && s->ss_h && s->ss_v && !s->mvscale[b->ref[0]][0] &&
                bw >= 32 && bh >= 32 && col * 8 + bw <= f->width && row * 8 + bh <= f->height) {
                const int r = s->s.h.refidx[b->ref[0]];
                const AVFrame *ref = s->s.refs[r].f;
                extern void add_job(int, int, const uint8_t *const *, const uint8_t *const *,
                                    int, int, int, int, int, int, int, int, int, const int16_t (*)[16][8]);
                add_job(b - td->b_base, r, (const uint8_t *const *)ref->data,
                        (const uint8_t *const *)f->data, f->width, f->height, col*8, row*8,
                        bw, bh, b->mv[0][0].x, b->mv[0][0].y, b->filter, ff_vp9_subpel_filters);
            }
            s->td[0].b++;''')
(tmp / 'vp9block.c').write_text(s)

s = (src / 'vp9recon.c').read_text()
s = replace(s, '            inter_pred_16bpp(td);', '''            extern int job_done(int);
            if (s->pass != 2 || !job_done(b - td->b_base))
                inter_pred_16bpp(td);''')
(tmp / 'vp9recon.c').write_text(s)
