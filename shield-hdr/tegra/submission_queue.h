// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

// A single producer records in order into a fixed ring. Recording a VP9
// reference can take longer than one refresh. Allow the CPU to prepare it
// early without submitting a long run of compute work ahead of a due draw.
// Sequence numbers start at 1 and include invisible references.
class SubmissionQueue {
    std::thread worker;
    mutable std::mutex mutex;
    std::condition_variable progress;
    int recorded=0, submitted=0, retired=0, requested=0;
    bool ending=false, failed=false;
    static constexpr int maxPending=2;

    template<class Submit,class Retire>
    void run(Submit submit,Retire retire) noexcept {
        try {
            std::unique_lock<std::mutex> lock(mutex);
            for (;;) {
                progress.wait(lock,[this]{
                    return ending || recorded>submitted || requested>retired;
                });
                if (ending) return;
                const bool wait=submitted-retired>=maxPending || recorded==submitted;
                const int sequence=(wait?retired:submitted)+1;
                // Never hold the control mutex over GPU waits or queue calls.
                lock.unlock();
                const bool ok=wait?retire(sequence):submit(sequence);
                lock.lock();
                if (!ok) {
                    failed=true;
                    progress.notify_all();
                    return;
                }
                if (wait) retired=sequence;
                else submitted=sequence;
                progress.notify_all();
            }
        } catch (...) {
            std::lock_guard<std::mutex> lock(mutex);
            failed=true;
            progress.notify_all();
        }
    }
    bool waitFor(int sequence,bool completion) {
        std::unique_lock<std::mutex> lock(mutex);
        if (sequence<0 || sequence>recorded) return false;
        if (completion && sequence>requested) {
            requested=sequence;
            progress.notify_all();
        }
        return progress.wait_for(lock,std::chrono::milliseconds(1200),[&]{
            return (completion?retired:submitted)>=sequence || failed || ending;
        }) && !failed && !ending;
    }
public:
    SubmissionQueue()=default;
    SubmissionQueue(const SubmissionQueue&)=delete;
    SubmissionQueue& operator=(const SubmissionQueue&)=delete;
    ~SubmissionQueue() { stop(); }

    template<class Submit,class Retire>
    void start(Submit submit,Retire retire) {
        worker=std::thread([this,submit,retire]{ run(submit,retire); });
    }
    bool publish(int sequence) {
        std::lock_guard<std::mutex> lock(mutex);
        if (failed || ending || sequence!=recorded+1) return false;
        recorded=sequence;
        progress.notify_all();
        return true;
    }
    bool ready(int sequence) const {
        std::lock_guard<std::mutex> lock(mutex);
        return !failed && !ending && sequence>=0 && submitted>=sequence;
    }
    bool beforeDraw(int sequence) { return waitFor(sequence,false); }
    bool beforeReuse(int sequence) { return waitFor(sequence,true); }
    void stop() {
        if (!worker.joinable()) return;
        {
            std::lock_guard<std::mutex> lock(mutex);
            ending=true;
        }
        progress.notify_all();
        worker.join();
    }
};
