// SPDX-License-Identifier: LGPL-2.1-or-later
// Derive one scan record per coefficient from FFmpeg's VP9 tables.
// Each record contains the output index, two next-context neighbors
// and byte offset of the next probability band.
typedef uint64_t TrScan;
static TrScan tr_scan[3 * (16 + 64 + 256) + 1024];
static const TrScan *tr_variants[4][3];

static void tr_init_scans(void)
{
    TrScan *dst = tr_scan;
    for (int tx = 0; tx < 4; ++tx) {
        int size = 16 << (2 * tx);
        for (int mode = 0; mode < (tx == 3 ? 1 : 3); ++mode) {
            tr_variants[tx][mode] = dst;
            for (int i = 0; i < size; ++i) {
                int j = i + 1;
                int band = j < 3 ? 1 : j < 6 ? 2 : j < 10 ? 3 : j < (tx ? 21 : 13) ? 4 : 5;
                const int16_t *nb = ff_vp9_scans_nb[tx][mode][i];
                *dst++ = ff_vp9_scans[tx][mode][i] | ((TrScan)nb[0] << 16) |
                         ((TrScan)nb[1] << 32) | ((TrScan)(band * 66) << 48);
            }
        }
    }
}

static av_always_inline const TrScan *tr_lookup(const int16_t *scan, int n)
{
    if (n == 1024) return tr_variants[3][0];
    int tx = n == 256 ? 2 : n == 64;
    if (scan == ff_vp9_scans[tx][0]) return tr_variants[tx][0];
    return tr_variants[tx][scan == ff_vp9_scans[tx][1] ? 1 : 2];
}

static av_always_inline const uint8_t *tr_probs(TrScan meta, const uint8_t *p,
                                               const uint8_t *cache)
{
    int a = cache[(uint16_t)(meta >> 16)];
    int b = cache[(uint16_t)(meta >> 32)];
    return p + (meta >> 48) + 11 * ((1 + a + b) >> 1);
}
