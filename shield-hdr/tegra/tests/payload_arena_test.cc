// SPDX-License-Identifier: LGPL-2.1-or-later
// Exhaust the same upload spans used by VP9 tile workers. No codec or GPU.
#include "../payload_arena.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <random>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace vp9_upload;
constexpr int filters = 64 + 96; // WaveFilters plus NarrowFilters, words per SB

void bounds() {
    constexpr int span = slice(capacityWords(60, 34, filters));
    static_assert(span < (1 << 24)); // residual offsets in the motion records
    static_assert(slice(1) == motionWords);
    static_assert(slice(motionWords + 1) == motionWords + sliceWords);
    constexpr int end = tableWords + 3 * span;
    assert(frameOffset(end - span, end, span) == end - span);
    assert(frameOffset(end - span + sliceWords, end, span) == tableWords);

    PayloadArena arena;
    arena.reset(span);
    assert(!arena.open(span + 1));
    arena.reset(span);
    assert(arena.open(span));
    assert(!arena.claim(-1) && !arena.claim(span + 1));

    TrTile tile{};
    tile.pos = tile.limit = span;
    PayloadSpan payload;
    payload.init(arena, tile, 1);
    assert(!payload.refill(tile, 0));
    assert(!payload.refill(tile, maxTransform + 1));
    assert(!payload.refill(tile, 4)); // no room for the next page
    assert(tile.pos == span && tile.limit == span);
    ++tile.pos;
    assert(!payload.finish(tile));
}

enum class Pattern { full, straddle, packed };

// Simulate the transform writer. A packed block may commit only half
// of its reservation. Never touch a byte before its page is granted.
void layout(int cols, int rows, int tiles, Pattern pattern) {
    const int blocks = cols * rows;
    const int prefix = tileOffset(cols, rows, tiles, tiles);
    const int tail = blocks * (commandWords + filters);
    const int capacity = capacityWords(cols, rows, filters);
    PayloadArena arena;
    arena.reset(slice(capacity));
    assert(arena.open(prefix));

    using Range = std::pair<int, int>;
    std::vector<std::vector<Range>> ranges(tiles);
    std::vector<uint32_t> mapped(capacity);
    std::vector<std::thread> workers;
    for (int id = 0; id < tiles; ++id) workers.emplace_back([&, id] {
        TrTile tile{};
        tile.input = mapped.data();
        tile.pos = tileOffset(cols, rows, id, tiles);
        tile.limit = tileOffset(cols, rows, id + 1, tiles);
        const int localBlocks = ((id + 1) * cols / tiles - id * cols / tiles) * rows;
        PayloadSpan payload;
        payload.init(arena, tile, localBlocks);
        std::minstd_rand random(id + tiles * 137);
        int firstEnd = tile.limit;
        int start = tile.pos;
        int remaining = localBlocks * residualWords;
        while (remaining) {
            int words = maxTransform;
            if (pattern == Pattern::straddle && tile.limit - tile.pos >= maxTransform)
                words = 8; // leave just less than one transform at the page end
            if (pattern == Pattern::packed) words = 8 << (random() % 7);
            while (words > remaining) words /= 2;
            assert(words >= 4);
            if (words > tile.limit - tile.pos) {
                if (ranges[id].empty()) firstEnd = tile.pos;
                ranges[id].emplace_back(start, tile.limit);
                assert(payload.refill(tile, words));
                start = tile.pos;
            }
            assert(tile.pos % 4 == 0 && tile.pos + words <= tile.limit);
            assert(tile.limit <= capacity - tail);
            std::fill_n(tile.input + tile.pos, words, uint32_t(id + 1));
            const bool pack = pattern == Pattern::packed && words >= 8 && (random() & 1);
            const int used = pack ? words / 2 : words;
            tile.pos += used;
            remaining -= used;
        }
        ranges[id].emplace_back(start, tile.limit);
        assert(payload.finish(tile));
        assert(payload.firstEnd == firstEnd);
        assert(tile.pos == tile.limit);
        assert(!payload.refill(tile, 4)); // logical budget exhausted
    });
    for (auto& worker : workers) worker.join();

    // Every reservation is disjoint, including abandoned page tails.
    std::vector<Range> all;
    for (const auto& local : ranges) all.insert(all.end(), local.begin(), local.end());
    std::sort(all.begin(), all.end());
    int cursor = tileOffset(cols, rows, 0, tiles);
    for (auto [first, last] : all) {
        assert(first == cursor && last > first);
        cursor = last;
    }
    assert(cursor == arena.next.load() && cursor + tail <= capacity);
    assert(arena.claim(cursor + tail));
}

} // namespace

int main() {
    bounds();
    // Landscape, portrait, partial edge blocks, small frames, uneven columns.
    for (auto [cols, rows] : {std::pair{60, 34}, {34, 60}, {20, 12}, {7, 4}, {4, 3}}) {
        for (int tiles : {1, 2, 4, 8, cols}) {
            if (tiles > cols) continue;
            for (auto pattern : {Pattern::full, Pattern::straddle, Pattern::packed})
                layout(cols, rows, tiles, pattern);
        }
    }
}
