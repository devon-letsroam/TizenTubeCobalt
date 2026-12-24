// SPDX-License-Identifier: LGPL-2.1-or-later
#include "../submission_queue.h"
#include <array>
#include <atomic>
#include <cassert>
#include <future>
#include <stdexcept>

// Test the same ordering used by the decoder and presenter without a GPU.
static void recordAndDraw() {
    constexpr int slots=6, frames=12000;
    std::array<int,slots> commands{};
    int last=0, completed=0, deepest=0;
    SubmissionQueue q;
    q.start([&](int sequence){
        assert(sequence==last+1 && commands[(sequence-1)%slots]==sequence);
        last=sequence;
        if (last-completed>deepest) deepest=last-completed;
        return last-completed<=2;
    },[&](int sequence){
        assert(sequence==completed+1 && last>=sequence);
        assert(commands[(sequence-1)%slots]==sequence);
        completed=sequence;
        return true;
    });
    assert(!q.publish(2));
    assert(!q.beforeDraw(1));
    for (int i=1;i<=frames;++i) {
        if (i>slots) assert(q.beforeReuse(i-slots));
        commands[(i-1)%slots]=i;
        assert(q.publish(i));
        assert(!q.publish(i));
        if (i%13==0) {
            assert(q.beforeDraw(i));
            assert(q.ready(i) && q.ready(i-1));
        }
    }
    // Drain without needing an additional input packet.
    assert(q.beforeReuse(frames));
    q.stop();
    assert(last==frames && completed==frames && deepest==2);
    assert(!q.publish(frames+1));
}

static void speculativeReadNeverWaitsForGpu() {
    SubmissionQueue q;
    std::promise<void> started, release;
    auto gate=release.get_future();
    q.start([&](int){
        started.set_value();
        gate.wait();
        return true;
    },[](int){return true;});
    assert(q.publish(1));
    started.get_future().wait();
    assert(!q.ready(1));
    release.set_value();
    assert(q.beforeDraw(1));
    assert(q.beforeReuse(1));
}

static void failuresWakeWaiters() {
    for (int mode=0;mode<3;++mode) {
        SubmissionQueue q;
        q.start([mode](int) {
            if (mode==2) throw std::runtime_error("lost device");
            return mode!=0;
        },[mode](int){return mode!=1;});
        assert(q.publish(1));
        assert(!q.beforeReuse(1));
        assert(!q.beforeDraw(1));
        assert(!q.publish(2));
    }
}

int main() {
    recordAndDraw();
    speculativeReadNeverWaitsForGpu();
    failuresWakeWaiters();
}
