// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once
#include "submission_queue.h"
#include "translation.h"
#include <algorithm>
#include <array>
#include <atomic>

// Host-side layout of the VP9 upload pool. All lengths and offsets are
// 32-bit words. No allocation or remapping takes place during decoding.
namespace vp9_upload {

// A dynamic motion UBO covers 4096 four-word records. Its offset is
// 256-byte aligned. A slice also starts on a separate noncoherent atom.
constexpr int motionWords = 4096 * 4;
constexpr int alignmentWords = 256 / 4;
constexpr int sliceWords = 512;
constexpr int tableWords = TR_DC_BASE + TR_DC_WORDS;
static_assert(sliceWords % alignmentWords == 0 && tableWords % sliceWords == 0);

// Allow the parser to fill Cobalt's twelve-picture window while display
// waits for vsync. Invisible references use a slot too. All slots draw from
// the same bounded upload heap and every live overlap needs a fence.
constexpr int recordingSlots = 12;

// Cumulative motion offsets per superblock. The direct spans hold 40
// small jobs per type, all 24 16x16 jobs and six 32x32 jobs. Other
// partitions can spill into the general command area.
constexpr int directWords[] = {0, 160, 320, 416, 440};
constexpr int baseWords = 96 + directWords[4]; // masks, wide jobs, motion
// A 64x64 superblock has 6144 samples and at most 384 4x4 jobs.
constexpr int residualWords = 3072, commandWords = 1536;
constexpr int firstWords = 256, pageWords = 16384, maxTransform = 512;
static_assert(pageWords > maxTransform && !(pageWords % 4) && !(firstWords % 4));

constexpr int slice(int words) {
    return (std::max(words, motionWords) + sliceWords - 1) & ~(sliceWords - 1);
}

constexpr int capacityWords(int cols, int rows, int filterWords) {
    // Each abandoned page wastes less than one 32x32 transform. All
    // non-final pages consumed at least pageWords - maxTransform words.
    // Allow one abandoned initial span per tile column as well.
    const int blocks = cols * rows;
    const int slack = cols + blocks * residualWords / (pageWords - maxTransform);
    return tableWords + blocks * (baseWords + residualWords + commandWords + filterWords)
           + maxTransform * slack;
}

constexpr int tileOffset(int cols, int rows, int id, int tiles) {
    return tableWords + baseWords * cols * rows + (id * cols / tiles) * rows * firstWords;
}

// Leave enough contiguous room for any legal next frame. The global UBO
// stays mapped at the beginning across wraps.
constexpr int frameOffset(int cursor, int end, int span) {
    return cursor > end - span ? tableWords : cursor;
}

class PayloadArena {
    struct Prior { int start, sequence; };
    std::array<Prior, recordingSlots> busy{};
    int count = 0, safe = 0;
    SubmissionQueue* feeder = nullptr;
    std::atomic<int> writable{0};

public:
    int limit = 0;
    std::atomic<int> next{0};

    // The decoder alone takes this snapshot before starting tile workers.
    void reset(int span, SubmissionQueue* queue = nullptr) {
        count = 0;
        limit = safe = span;
        feeder = queue;
    }

    // start is relative to this frame. A prior input may straddle the
    // new start after a wrap. A show-existing packet owns no input.
    bool protect(int start, int words, int sequence) {
        if (words <= 0 || start >= limit || start <= -words) return true;
        if (count >= int(busy.size())) return false;
        start = std::max(0, start);
        busy[count++] = {start, sequence};
        safe = std::min(safe, start);
        return true;
    }

    bool open(int prefix) {
        writable.store(safe, std::memory_order_relaxed);
        next.store(prefix, std::memory_order_relaxed);
        return claim(prefix);
    }

    // Wait only when a dense frame laps an earlier one. The feeder
    // retires fences in order. Never reset them from a tile worker.
    bool claim(int end) {
        if (end < 0 || end > limit) return false;
        if (end <= writable.load(std::memory_order_acquire)) return true;
        int through = 0, nextStart = limit;
        for (int k = 0; k < count; ++k) {
            const auto& b = busy[k];
            if (b.start < end) through = std::max(through, b.sequence);
            else nextStart = std::min(nextStart, b.start);
        }
        if (through && (!feeder || !feeder->beforeReuse(through))) return false;
        // A concurrent shorter claim can lower this bound. That only
        // repeats a check for an already retired fence.
        writable.store(nextStart, std::memory_order_release);
        return true;
    }
};

// Each tile has a fixed first span. Only refills share the page cursor.
// The first flush must stop at the last committed word in the fixed span.
class PayloadSpan {
    PayloadArena* arena = nullptr;
    int start = 0, left = 0;

public:
    int firstEnd = 0;

    void init(PayloadArena& owner, const TrTile& tile, int blocks) {
        arena = &owner;
        start = tile.pos;
        firstEnd = tile.limit;
        left = blocks * residualWords;
    }

    bool refill(TrTile& tile, int words) {
        if (words <= 0 || words > maxTransform || tile.pos < start || tile.pos > tile.limit)
            return false;
        left -= tile.pos - start;
        if (left < words) return false;
        const int size = std::min(left, pageWords);
        const int base = arena->next.fetch_add(size, std::memory_order_relaxed);
        if (base < 0 || base > arena->limit - size || !arena->claim(base + size)) return false;
        if (start < firstEnd) firstEnd = tile.pos;
        tile.pos = start = base;
        tile.limit = base + size;
        return true;
    }

    bool finish(const TrTile& tile) {
        if (tile.pos < start || tile.pos > tile.limit) return false;
        if (start < firstEnd) firstEnd = tile.pos;
        return true;
    }
};

} // namespace vp9_upload
