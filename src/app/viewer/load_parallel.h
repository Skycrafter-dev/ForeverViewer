#ifndef FOREVERVIEWER_LOAD_PARALLEL_H
#define FOREVERVIEWER_LOAD_PARALLEL_H

// Runs a loop's independent iterations on all cores, for work done once per
// scene load (not per frame: each call starts its own threads). Iterations
// are handed out in chunks of `grain`; job(index) must touch only state of
// its own index (or read shared state no iteration writes).
// FOREVERVIEWER_LOAD_SERIAL=1 makes every such loop serial (A/B checks).

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace foreverviewer {

template <typename Job>
void LoadParallelFor(std::size_t count, std::size_t grain, const Job &job) {
    grain = std::max<std::size_t>(grain, 1u);
    const std::size_t chunks = (count + grain - 1u) / grain;
    // FOREVERVIEWER_LOAD_SERIAL=1 runs every loop on the calling thread.
    static const bool serial = std::getenv("FOREVERVIEWER_LOAD_SERIAL") != nullptr;
    const std::size_t threads = serial
            ? 1u
            : std::min<std::size_t>(std::max(1u, std::thread::hardware_concurrency()), chunks);
    if (threads <= 1u) {
        for (std::size_t index = 0u; index < count; ++index) job(index);
        return;
    }
    std::atomic<std::size_t> next{0u};
    std::exception_ptr failure;
    std::mutex failureMutex;
    const auto run = [&] {
        try {
            for (std::size_t chunk = next++; chunk < chunks; chunk = next++) {
                const std::size_t end = std::min(count, (chunk + 1u) * grain);
                for (std::size_t index = chunk * grain; index < end; ++index) job(index);
            }
        } catch (...) {
            std::lock_guard<std::mutex> lock(failureMutex);
            if (!failure) failure = std::current_exception();
            next = chunks;
        }
    };
    std::vector<std::thread> workers;
    workers.reserve(threads - 1u);
    for (std::size_t worker = 1u; worker < threads; ++worker) workers.emplace_back(run);
    run();
    for (std::thread &worker : workers) worker.join();
    if (failure) std::rethrow_exception(failure);
}

}  // namespace foreverviewer

#endif
