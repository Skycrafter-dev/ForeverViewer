#ifndef FOREVERVIEWER_RENDER_WORKERS_H
#define FOREVERVIEWER_RENDER_WORKERS_H

#include "app/vk/frame.h"

// Threads that run a frame's jobs (recording draws into a pass's segments,
// each from the thread's own command pool) while the frame thread waits for
// them in order.
//
// A frame runs many short batches of jobs, and waking a sleeping thread
// for each would cost about as much as the jobs (in virtual machines, more):
// idle threads, and Wait, spin for a short time (SpinTime, or
// FOREVERVIEWER_WORKER_SPIN_US microseconds) before they sleep, so they stay
// awake between a frame's close batches but sleep through pipeline
// compiles, GPU waits and the time between frames. A batch wakes only as
// many sleeping threads as it has jobs. Wait first runs the batch's jobs no
// thread took yet, so that the waiting thread works instead.
//
// A job that throws ends as done; WaitAll rethrows the batch's first such
// exception once every job ran. A Joined made right after Run waits for the
// whole batch when the scope unwinds before WaitAll (the jobs reference the
// caller's frame). WaitAllWhile lets the waiting thread do other work while
// the batch's last jobs run elsewhere.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
#include <immintrin.h>
#endif

namespace foreverviewer {

class RenderWorkers {
public:
    // recordingSlots: whether the threads take the recording slots after the
    // frame thread's (they record command buffers); a pool whose jobs only
    // compute leaves its threads without one.
    explicit RenderWorkers(unsigned threads, bool recordingSlots = true) {
        for (unsigned index = 0u; index < threads; ++index) {
            threads_.emplace_back([this, index, recordingSlots] {
                // Slot 0 is the frame thread's.
                if (recordingSlots) vk::Context::ThreadSlot() = index + 1u;
                Loop();
            });
        }
    }
    ~RenderWorkers() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_.store(true, std::memory_order_relaxed);
            Publish(0u);
        }
        wake_.notify_all();
        for (std::thread &thread : threads_) thread.join();
    }
    RenderWorkers(const RenderWorkers &) = delete;
    RenderWorkers &operator=(const RenderWorkers &) = delete;

    std::size_t Threads() const { return threads_.size(); }

    // Waits for every job of the batch begun just before it when it goes
    // out of scope (a no-op once WaitAll returned).
    class Joined {
    public:
        explicit Joined(RenderWorkers &workers) : workers_(workers) {}
        ~Joined() {
            for (std::size_t index = 0u; index < workers_.count_; ++index) workers_.Wait(index);
        }
        Joined(const Joined &) = delete;
        Joined &operator=(const Joined &) = delete;

    private:
        RenderWorkers &workers_;
    };

    // Starts job(index) for each index in [0, count), in index order as
    // threads free up; count is below 2^20. Every index of the previous
    // batch must have been waited for. The job's references must outlive
    // the Wait of every index.
    void Run(std::size_t count, std::function<void(std::size_t)> job) {
        job_ = std::move(job);
        count_ = count;
        error_ = nullptr;
        if (doneSize_ < count) {
            done_ = std::make_unique<std::atomic<std::uint8_t>[]>(count);
            doneSize_ = count;
        }
        for (std::size_t index = 0u; index < count; ++index) {
            done_[index].store(0u, std::memory_order_relaxed);
        }
        {
            // Under the lock, a thread about to sleep either sees the new
            // batch or is waiting when it is announced.
            std::lock_guard<std::mutex> lock(mutex_);
            Publish(count);
        }
        const unsigned sleeping = sleeping_.load(std::memory_order_seq_cst);
        if (sleeping == 0u) return;
        if (count >= sleeping) {
            wake_.notify_all();
        } else {
            for (std::size_t woken = 0u; woken < count; ++woken) wake_.notify_one();
        }
    }
    // Returns once every job of the batch ran; then rethrows the first
    // exception one threw.
    void WaitAll() {
        for (std::size_t index = 0u; index < count_; ++index) Wait(index);
        std::exception_ptr error;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            error = std::exchange(error_, nullptr);
        }
        if (error) std::rethrow_exception(error);
    }
    // WaitAll, but once no job is left to take, calls side() while a job
    // still runs on another thread and side() returns true (it did some
    // other work).
    template <class Side>
    void WaitAllWhile(Side &&side) {
        while (RunNext()) {}
        std::size_t index = 0u;
        for (;;) {
            while (index < count_ && done_[index].load(std::memory_order_acquire) != 0u) ++index;
            if (index == count_ || !side()) break;
        }
        WaitAll();
    }
    // Returns once job index has run.
    void Wait(std::size_t index) {
        while (done_[index].load(std::memory_order_acquire) == 0u && RunNext()) {}
        const auto deadline = Clock::now() + spinTime_;
        for (unsigned spin = 1u; done_[index].load(std::memory_order_seq_cst) == 0u; ++spin) {
            Pause();
            if ((spin & 63u) != 0u || Clock::now() < deadline) continue;
            std::unique_lock<std::mutex> lock(mutex_);
            waiting_.fetch_add(1u, std::memory_order_seq_cst);
            finished_.wait(lock, [&] { return done_[index].load(std::memory_order_seq_cst) != 0u; });
            waiting_.fetch_sub(1u, std::memory_order_seq_cst);
            return;
        }
    }

private:
    using Clock = std::chrono::steady_clock;
    static constexpr auto SpinTime = std::chrono::microseconds(200);

    static std::chrono::microseconds ConfiguredSpinTime() {
        const char *value = std::getenv("FOREVERVIEWER_WORKER_SPIN_US");
        if (value == nullptr || *value == '\0') return SpinTime;
        return std::chrono::microseconds(std::max(0L, std::strtol(value, nullptr, 10)));
    }

    static void Pause() {
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
        _mm_pause();
#else
        std::this_thread::yield();
#endif
    }

    // A batch is one word: its generation, its job count and the next
    // index, taken by compare-and-swap. A thread still finishing an earlier
    // batch can neither take an index of a later one nor read a later
    // count with an earlier index.
    static constexpr unsigned IndexBits = 20u;
    static constexpr std::uint64_t IndexMask = (std::uint64_t{1} << IndexBits) - 1u;
    static constexpr std::uint32_t GenerationMask = (std::uint32_t{1} << (64u - 2u * IndexBits)) - 1u;
    void Publish(std::size_t count) {
        std::uint32_t generation = (generation_.load(std::memory_order_relaxed) + 1u) & GenerationMask;
        if (generation == 0u) generation = 1u;
        next_.store(static_cast<std::uint64_t>(generation) << (2u * IndexBits) |
                            (static_cast<std::uint64_t>(count) & IndexMask) << IndexBits,
                    std::memory_order_seq_cst);
        generation_.store(generation, std::memory_order_seq_cst);
    }

    // Runs the current batch's next job no thread took; false when none is
    // left.
    bool RunNext() {
        const std::uint32_t seen = generation_.load(std::memory_order_acquire);
        std::uint64_t state = next_.load(std::memory_order_acquire);
        while ((state >> (2u * IndexBits)) == seen &&
               (state & IndexMask) < ((state >> IndexBits) & IndexMask)) {
            if (next_.compare_exchange_weak(state, state + 1u, std::memory_order_acq_rel,
                                            std::memory_order_acquire)) {
                Execute(static_cast<std::size_t>(state & IndexMask));
                return true;
            }
        }
        return false;
    }

    // Runs job index and marks it done, keeping the batch's first exception.
    void Execute(std::size_t index) {
        try {
            job_(index);
        } catch (...) {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!error_) error_ = std::current_exception();
        }
        done_[index].store(1u, std::memory_order_seq_cst);
    }

    void Loop() {
        std::uint32_t seen = 0u;
        for (;;) {
            const auto deadline = Clock::now() + spinTime_;
            for (unsigned spin = 1u; generation_.load(std::memory_order_acquire) == seen; ++spin) {
                Pause();
                if ((spin & 63u) != 0u || Clock::now() < deadline) continue;
                std::unique_lock<std::mutex> lock(mutex_);
                sleeping_.fetch_add(1u, std::memory_order_seq_cst);
                wake_.wait(lock, [&] { return generation_.load(std::memory_order_acquire) != seen; });
                sleeping_.fetch_sub(1u, std::memory_order_seq_cst);
            }
            seen = generation_.load(std::memory_order_acquire);
            if (stop_.load(std::memory_order_relaxed)) return;
            for (;;) {
                std::uint64_t state = next_.load(std::memory_order_acquire);
                bool taken = false;
                while ((state >> (2u * IndexBits)) == seen &&
                       (state & IndexMask) < ((state >> IndexBits) & IndexMask)) {
                    if (next_.compare_exchange_weak(state, state + 1u, std::memory_order_acq_rel,
                                                    std::memory_order_acquire)) {
                        taken = true;
                        break;
                    }
                }
                if (!taken) break;
                Execute(static_cast<std::size_t>(state & IndexMask));
                if (waiting_.load(std::memory_order_seq_cst) != 0u) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    finished_.notify_all();
                }
            }
        }
    }

    const std::chrono::microseconds spinTime_ = ConfiguredSpinTime();
    std::vector<std::thread> threads_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable finished_;
    std::function<void(std::size_t)> job_;
    std::atomic<std::uint32_t> generation_{0u};
    std::atomic<std::uint64_t> next_{0u};
    std::atomic<unsigned> sleeping_{0u};
    std::atomic<unsigned> waiting_{0u};
    std::atomic<bool> stop_{false};
    std::unique_ptr<std::atomic<std::uint8_t>[]> done_;
    std::size_t doneSize_ = 0u;
    std::size_t count_ = 0u;
    std::exception_ptr error_;
};

}  // namespace foreverviewer

#endif
