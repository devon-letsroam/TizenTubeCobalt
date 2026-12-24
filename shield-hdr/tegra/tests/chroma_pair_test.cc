// SPDX-License-Identifier: LGPL-2.1-or-later
#include "../translation.h"
#include <cassert>
#include <random>

#define av_always_inline inline
#include "chroma_pair.h"

int main() {
    std::mt19937 sequence(19462);
    TrTile tile{};
    uint32_t span[6] = {0x12345678, 0, 0, 0, 0, 0x87654321};
    for (int i = 0; i < 100000; ++i) {
        // All dimensions have already been padded to 8. Exercise both
        // 11-bit horizontal sources and the high rows of portrait clips.
        tile.width = i & 1 ? 3840 : 2160;
        tile.height = i & 1 ? 2160 : 3840;
        tile.end[2] = span + 5;
        unsigned x = 4 * (sequence() % (tile.width / 8 - 1));
        unsigned y = 4 * (sequence() % (tile.height / 8 - 1));
        unsigned sx = 1 + sequence() % (tile.width / 2 - 15);
        unsigned sy = 1 + tile.height + sequence() % (tile.height / 2 - 15);
        unsigned ref = sequence() % 3;
        unsigned cx = 2 * (sequence() % 64), cy = 2 * (sequence() % 64);
        uint32_t u = sequence(), v = sequence();
        tr_chroma_pair(&tile, x | ((y + tile.height) << 12) | (ref << 25) | (3u << 27),
                       sx | (sy << 16), cx | (cy << 8), u, v);
        const uint32_t *q = tile.end[2];
        assert(q == span + 1 && span[0] == 0x12345678 && span[5] == 0x87654321);
        assert(((q[0] >> 27) & 3) == 1 && ((q[0] >> 25) & 3) == ref);
        assert(4 * (q[0] & 511) == x && 4 * ((q[0] >> 9) & 511) == y);
        assert((q[1] & 2047) == sx && ((q[1] >> 11) & 8191) == sy);
        assert((q[1] >> 24) == cx && ((q[0] >> 18) & 127) == cy);
        assert(q[2] == u && q[3] == v);
    }

    // In the compound case, two compact DC residuals share one word.
    auto dc = [](int value) -> uint32_t {
        return value ? 0x80000000u | (TR_DC_BASE + 4u * uint8_t(value)) : 0;
    };
    auto unpack = [](uint32_t r) { return r ? int(int8_t((r - TR_DC_BASE) >> 2)) : 0; };
    for (int u = -128; u < 128; ++u) for (int v = -128; v < 128; ++v) {
        const uint32_t pair = (dc(u) & 65535) | (dc(v) << 16);
        assert(unpack(pair & 65535) == u && unpack(pair >> 16) == v);
    }
}
