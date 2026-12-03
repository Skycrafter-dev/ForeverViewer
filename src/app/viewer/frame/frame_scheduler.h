#pragma once

// How a frame runs its parallel loops.
//
// Chunks(count, chunkSize, job) runs job(chunk, first, last) over
// [0, count) and returns once every chunk ran: on the draw workers and the
// calling thread, or on the side workers when called from the side thread
// that records off-screen passes. While a batch is in flight (a side step
// running early), the loop runs on the calling thread alone. A thread
// waiting for its workers runs the frame's side steps meanwhile.

#include "app/viewer/frame_side_work.h"
#include "app/viewer/render_workers.h"
#include "app/viewer/side_thread.h"

#include <algorithm>
#include <cstddef>

namespace foreverviewer {

class FrameScheduler {
public:
    // Workers may be null (no parallel recording).
    FrameScheduler(RenderWorkers *drawWorkers, RenderWorkers *sideWorkers, FrameSideWork &sideWork)
        : drawWorkers_(drawWorkers), sideWorkers_(sideWorkers), sideWork_(sideWork) {}

    template <class Job>
    void Chunks(std::size_t count, std::size_t chunkSize, const Job &job) const {
        const std::size_t chunks = (count + chunkSize - 1u) / chunkSize;
        const auto run = [&](std::size_t chunk) {
            job(chunk, chunk * chunkSize, std::min(count, (chunk + 1u) * chunkSize));
        };
        if (SideThread::OnSideThread() && sideWorkers_ != nullptr && chunks >= 2u) {
            sideWorkers_->Run(chunks - 1u, [&](std::size_t chunk) { run(chunk + 1u); });
            const RenderWorkers::Joined joined(*sideWorkers_);
            run(0u);
            sideWorkers_->WaitAll();
            return;
        }
        if (drawWorkers_ == nullptr || chunks < 2u || SideThread::OnSideThread() || sideWork_.Running()) {
            for (std::size_t chunk = 0u; chunk < chunks; ++chunk) run(chunk);
            return;
        }
        drawWorkers_->Run(chunks - 1u, [&](std::size_t chunk) { run(chunk + 1u); });
        const RenderWorkers::Joined joined(*drawWorkers_);
        run(0u);
        drawWorkers_->WaitAllWhile([this] { return sideWork_.RunNext(); });
    }

    // The next side step (see FrameSideWork); false when none may run.
    bool RunSideWork() const { return sideWork_.RunNext(); }

private:
    RenderWorkers *drawWorkers_;
    RenderWorkers *sideWorkers_;
    FrameSideWork &sideWork_;
};

}  // namespace foreverviewer
