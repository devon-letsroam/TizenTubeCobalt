// Included inside FFmpeg's unscaled 16-bit inter_recon, after prediction and
// before residuals. Only the offscreen diagnostic compiles with this hook.
{
    extern void record_predictor(const uint8_t *, int, int, int, int, int, int, int,
                                 int, int, int, const int16_t *, const uint8_t *, int);
    const AVFrame *ref = s->s.refs[s->s.h.refidx[b->ref[0]]].f;
    const int bw = ff_vp9_bwh_tab[0][b->bs][0] * 4;
    const int bh = ff_vp9_bwh_tab[0][b->bs][1] * 4;
    if (!s->s.h.invisible && !b->comp && b->filter < FILTER_BILINEAR && s->s.h.bpp == 10 &&
        s->ss_h && s->ss_v && bw >= 16 && bh >= 16) {
        for (int plane = 0; plane < 3; plane++) {
            int shift = plane != 0, scale = 2 - shift;
            record_predictor(ref->data[plane], ref->linesize[plane], ref->width >> shift,
                             ref->height >> shift, col * 4 * scale, row * 4 * scale,
                             bw >> shift, bh >> shift, b->mv[0][0].x * scale,
                             b->mv[0][0].y * scale, b->filter, &ff_vp9_subpel_filters[b->filter][0][0],
                             td->dst[plane], plane ? td->uv_stride : td->y_stride);
        }
    }
}
