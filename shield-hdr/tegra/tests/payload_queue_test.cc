// SPDX-License-Identifier: LGPL-2.1-or-later
// Simulate the decoder, recorder and ordered GPU fences using the same
// upload arena and submission queues as the player.
#include "../payload_arena.h"
#include <array>
#include <atomic>
#include <cassert>
#include <random>
#include <thread>
#include <vector>

namespace {
using namespace vp9_upload;

void overlapBoundaries() {
    SubmissionQueue queue;
    std::atomic<int> retired{0};
    queue.start([](int) { return true; }, [&](int i) {
        retired.store(i);
        return i < 3; // simulate loss of the last fence
    });
    assert(queue.publish(1) && queue.publish(2));

    PayloadArena arena;
    arena.reset(64, &queue);
    assert(arena.protect(-8, 8, 3)); // touches the left edge
    assert(arena.protect(64, 8, 3)); // touches the right edge
    assert(arena.protect(0, 0, 3));  // show-existing, no upload
    assert(arena.protect(8, 8, 2));
    assert(arena.protect(-4, 8, 1)); // straddles the new start
    assert(arena.open(8));
    assert(retired.load() == 1);
    assert(arena.claim(9));
    assert(retired.load() == 2);
    assert(arena.claim(64));

    // The failure must be reported before the caller writes anything.
    assert(queue.publish(3));
    arena.reset(64, &queue);
    assert(arena.protect(32, 8, 3));
    assert(arena.open(32));
    assert(!arena.claim(33));
    assert(retired.load() == 3);
    queue.stop();
}

void fullWindow() {
    // A run of unusually small frames can fit in the address range that
    // the next large picture is about to use. Every prior slot matters.
    SubmissionQueue queue;
    std::atomic<int> retired{0};
    queue.start([](int) { return true; }, [&](int i) {
        retired.store(i);
        return true;
    });
    PayloadArena arena;
    arena.reset(recordingSlots * sliceWords, &queue);
    for (int i = 1; i < recordingSlots; ++i) {
        assert(queue.publish(i));
        assert(arena.protect(i * sliceWords, sliceWords, i));
    }
    assert(arena.open(sliceWords));
    for (int i = 1; i < recordingSlots; ++i) {
        assert(arena.claim(i * sliceWords + 1));
        assert(retired.load() >= i);
    }
    assert(arena.claim(arena.limit));
    assert(!arena.claim(arena.limit + 1));
    queue.stop();
}

struct Frame {
    PayloadArena arena;
    int index = 0, offset = 0, words = 0;
};

void reuseUnderLoad() {
    constexpr int slots = recordingSlots, frames = 2048;
    constexpr int span = 2 * motionWords;
    constexpr int heapEnd = tableWords + 3 * span; // minimum pool
    std::array<Frame, slots> ring;
    // One marker per alignment unit. Each live marker must remain valid
    // through recording, submission and the final fence callback.
    std::vector<int> marker(heapEnd / sliceWords);
    auto slot = [&](int i) -> Frame& { return ring[(i - 1) % slots]; };
    auto check = [&](int i) {
        auto& frame = slot(i);
        assert(frame.index == i);
        for (int k = 0; k < frame.words; k += sliceWords)
            assert(marker[(frame.offset + k) / sliceWords] == i);
        return true;
    };

    SubmissionQueue recorder, feeder;
    feeder.start(check, check);
    recorder.start([&](int i) { return check(i) && feeder.publish(i); },
                   [](int) { return true; });
    std::minstd_rand random(1049);
    int cursor = tableWords;
    int wraps = 0;
    for (int i = 1; i <= frames; ++i) {
        if (i > 2) assert(recorder.beforeDraw(i - 2));
        if (i > slots) assert(feeder.beforeReuse(i - slots));
        auto& frame = slot(i);
        frame.index = i;
        frame.words = 0; // previous use of this slot has retired
        if (i % 19 == 0) {
            assert(recorder.publish(i)); // show-existing
            continue;
        }

        frame.offset = frameOffset(cursor, heapEnd, span);
        wraps += frame.offset < cursor;
        auto& arena = frame.arena;
        arena.reset(span, &feeder);
        for (const auto& prior : ring) {
            if (!prior.words) continue;
            assert(arena.protect(prior.offset - frame.offset, prior.words, prior.index));
        }
        assert(arena.open(motionWords));
        auto mark = [&](int start) { marker[(frame.offset + start) / sliceWords] = i; };
        for (int k = 0; k < motionWords; k += sliceWords) mark(k);

        // Consecutive worst-case frames force early fence waits. Varying
        // lengths exercise partial overlaps, including unaligned tails.
        const int used = i % 37 < 8 ? span : motionWords + int(random() % motionWords);
        const int end = used - used % sliceWords;
        auto writePages = [&](int lane) {
            for (int k = motionWords + lane * sliceWords; k < end; k += 2 * sliceWords) {
                assert(arena.claim(k + sliceWords));
                mark(k);
            }
        };
        std::thread other(writePages, 1);
        writePages(0);
        other.join();
        assert(arena.claim(used));
        if (used > end) mark(end);
        frame.words = slice(used);
        cursor = frame.offset + frame.words;
        assert(cursor <= heapEnd);
        assert(recorder.publish(i));
    }
    assert(wraps > frames / slots);
    assert(recorder.beforeDraw(frames));
    assert(feeder.beforeReuse(frames));
    recorder.stop();
    feeder.stop();
    for (int k = 0; k < tableWords; k += sliceWords) assert(marker[k / sliceWords] == 0);
}

} // namespace

int main() {
    overlapBoundaries();
    fullWindow();
    reuseUnderLoad();
}
