// SPDX-License-Identifier: LGPL-2.1-or-later
// Derive one scan record per coefficient from FFmpeg's VP9 tables.
// A short record holds the coefficient index, the next probability
// band offset and the contribution mask for twelve future contexts.
// A long record stores two neighbor indices instead of the mask.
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
            int previous[64];
            for (int i = 0; i < size; ++i) {
                int j = i + 1;
                int band = j < 3 ? 1 : j < 6 ? 2 : j < 10 ? 3 : j < (tx ? 21 : 13) ? 4 : 5;
                const int16_t *nb = ff_vp9_scans_nb[tx][mode][i];
                if (size <= 64) {
                    // Store the coefficient index in the low six bits
                    // and the next probability offset in the next ten.
                    int rc = ff_vp9_scans[tx][mode][i];
                    previous[rc] = i;
                    *dst++ = rc | ((band * 66) << 6);
                    if (j < size) {
                        for (int k = 0; k < 2; ++k) {
                            // Reverse each dependency. A symbol contributes
                            // at most 5 per link to two-neighbor sums, so a
                            // nibble holds even a duplicated edge neighbor.
                            int back = i - previous[nb[k]];
                            av_assert0(back >= 0 && back < 12);
                            dst[-1 - back] += (TrScan)1 << (16 + 4 * back);
                        }
                    }
                    continue;
                }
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

static av_always_inline unsigned tr_large_context(TrScan meta, const uint8_t *cache)
{
    int a = cache[(uint16_t)(meta >> 16)];
    int b = cache[(uint16_t)(meta >> 32)];
    return (1 + a + b) >> 1;
}

static av_always_inline unsigned tr_small_context(uint64_t *sums)
{
    // Seed every nibble with the rounding unit. Even two identical
    // neighbors contribute at most ten, which still fits in a nibble.
    unsigned context = (*sums >> 1) & 7;
#if defined(__aarch64__) && (defined(__clang__) || defined(__GNUC__))
    __asm__("extr %0, %1, %0, #4" : "+r"(*sums) : "r"(1ull));
#else
    *sums = (*sums >> 4) | (1ull << 60);
#endif
    return context;
}

static av_always_inline const uint8_t *tr_probs(TrScan meta, const uint8_t *p,
                                               const uint8_t *cache)
{
    return p + (meta >> 48) + 11 * tr_large_context(meta, cache);
}

static av_always_inline const uint8_t *tr_context(TrScan entry, const uint8_t *p,
                                                 uint64_t *sums)
{
    return p + ((uint16_t)entry >> 6) + 11 * tr_small_context(sums);
}

// Counted transforms keep the probability coordinates for VP9 adaptation.
// The scan offset is band * 66 bytes. For bands 0..5, shifting it by six
// recovers the band because 66 * b = 64 * b + 2 * b and 2 * b < 64.
static av_always_inline const uint8_t *tr_counted(const uint8_t (*p)[6][11],
                                                 unsigned offset, unsigned context,
                                                 int *band, int *nnz)
{
    *band = offset >> 6;
    *nnz = context;
    return p[*band][*nnz];
}

// A VP9 coefficient usually takes three range decisions plus an equal-
// probability sign. Keep the 24-bit code in the top of a 64-bit word,
// making room for two or three prefetched 16-bit chunks below it.
typedef struct TrReader {
    uint64_t word;
    unsigned high;
    int bits;
    const uint8_t *buf, *end;
} TrReader;

// Mark the first unloaded position with a one below the prefetched
// bits. The lower words are otherwise zero. Shifts move the marker
// along with the code, so normal range decisions need no bit counter.
// Keep r->bits only for the correction at the end of a short input.
static av_always_inline uint64_t tr_payload(TrReader *r)
{
    uint64_t payload;
    if (__builtin_expect(r->end - r->buf >= 3, 1)) {
        payload = bytestream_get_be32(&r->buf);
    } else if (r->buf < r->end) {
        // The last padded halfword matches FFmpeg's reader.
        payload = (uint64_t)bytestream_get_be16(&r->buf) << 16;
        r->bits += 16;
    } else {
        payload = 0;
        r->bits += 32;
    }
    return (payload << 1) | 1;
}

static av_always_inline void tr_initialize(TrReader *r)
{
    if (r->buf < r->end) {
        // A reader with input remaining has -16..-1 pending bits.
        int offset = 23 + r->bits;
        r->bits = 0;
        r->word |= tr_payload(r) << offset;
    } else {
        // On exhausted inputs FFmpeg's counter may already be positive.
        r->word |= 1;
        r->bits += 55;
    }
}

static av_always_inline void tr_prefill(TrReader *r)
{
    uint64_t word = r->word;
    if (__builtin_expect(!(uint32_t)word, 0)) {
        // The marker begins at bit 0..31. Even 22 shifts leave it
        // below bit 56, so a range subtraction cannot destroy it.
        unsigned offset = __builtin_ctzll(word) - 32;
        r->word = (word & (word - 1)) | (tr_payload(r) << offset);
    }
}

// Each normalization consumes at most seven bits. A refill before the
// zero flag covers zero, one, sign and the next EOB (7+7+7+1). Larger
// tokens check again before continuing down FFmpeg's probability tree.
static av_always_inline int tr_symbol(TrReader *r, unsigned p, int fill)
{
    if (fill) tr_prefill(r);
    unsigned shift = __builtin_clz(r->high << 24);
    unsigned high = r->high << shift;
    uint64_t word = r->word << shift;
    unsigned split = ((high - 1) * p + 256) >> 8;
    uint64_t cut = (uint64_t)split << 56;
    if (word >= cut) {
        r->word = word - cut;
        r->high = high - split;
        return 1;
    }
    r->word = word;
    r->high = split;
    return 0;
}

static av_always_inline int tr_signed(TrReader *r, int value)
{
    unsigned shift = __builtin_clz(r->high << 24);
    unsigned high = r->high << shift;
    uint64_t word = r->word << shift;
    unsigned split = (high + 1) >> 1;
#if defined(__aarch64__) && (defined(__clang__) || defined(__GNUC__))
    // A single comparison chooses the remaining code, the rounded
    // half-range and the sign. Keep all three on the same carry flag.
    uint64_t difference;
    unsigned sum;
    __asm__("subs %0, %1, %x4, lsl #56\n\t"
            "csel %1, %0, %1, hs\n\t"
            "cinc %w2, %w5, lo\n\t"
            "cneg %w3, %w3, hs"
            : "=&r"(difference), "+&r"(word), "=&r"(sum), "+r"(value)
            : "r"(split), "r"(high) : "cc");
    r->word = word;
    r->high = sum >> 1;
    return value;
#else
    uint64_t cut = (uint64_t)split << 56;
    int negative = word >= cut;
    r->word = negative ? word - cut : word;
    r->high = negative ? high - split : split;
    return negative ? -value : value;
#endif
}

// A split already occurred before the sign. Its normalized range is
// 128..254, so either sign leaves 64..127 and needs exactly one shift.
static av_always_inline int tr_next_coeff(TrReader *r, unsigned p)
{
    unsigned high = r->high * 2;
    uint64_t word = r->word << 1;
    unsigned split = ((high - 1) * p + 256) >> 8;
    uint64_t cut = (uint64_t)split << 56;
    if (word < cut) {
        r->word = word;
        r->high = split;
        return 0;
    }
    r->word = word - cut;
    r->high = high - split;
    return 1;
}

// Hand back the original decoder state at a transform boundary. Hide
// all unread halfwords, including the padding in the final short read.
static av_always_inline void tr_finish_reader(VPXRangeCoder *c, TrReader *r)
{
    // The marker is one bit below the data. Restore the exact count
    // and clear that bit before returning to the ordinary range reader.
    r->bits += (int)__builtin_ctzll(r->word) - 55;
    r->word &= r->word - 1;
    int back = r->bits < -48 ? 6 : r->bits < -32 ? 4 : r->bits < -16 ? 2 : 0;
    int bits = r->bits + 8 * back;
    const uint8_t *buf = r->buf - back;
    unsigned word = r->word >> 40;
    if (bits < 0) {
        unsigned mask = ~0u << (16 + bits);
        unsigned old = buf == c->buffer ? c->code_word << (bits - c->bits) : 0;
        word = (word & mask) | (old & ~mask);
    }
    c->bits = bits;
    c->buffer = buf;
    c->high = r->high;
    c->code_word = word;
}
