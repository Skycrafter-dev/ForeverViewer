#pragma once

// A frame's recording of instance windows: draws in order, recorded by the
// draw workers in chunks, each into its own segment of the pass; the frame
// thread's draws get segments of their own, recorded once the workers are
// done. A window is cut into about four chunks per worker (fewer leave
// workers idle at the window's end while one finishes a slow chunk), of at
// least MinimumChunkDraws draws: every segment costs a secondary command
// buffer, its state set-up and submission time, so big windows must not make
// thousands of them.

#include "app/viewer/frame/frame_scheduler.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace foreverviewer {

struct InstanceRecording {
    static constexpr std::size_t MinimumRecordedDraws = 16u;
    static constexpr std::size_t MinimumChunkDraws = 64u;
    static constexpr std::size_t ChunksPerThread = 4u;
    // Vehicle parts cost a few us a draw (drawn through their code each
    // frame): chunks of fewer than a window's usual minimum.
    static constexpr std::size_t VehicleChunkDraws = 16u;

    // Clouds cost ~10 us a draw (posed and lit each frame): chunks of a few
    // (FOREVERVIEWER_CLOUD_CHUNK).
    static std::size_t CloudChunkDraws() {
        static const std::size_t draws = [] {
            const char *value = std::getenv("FOREVERVIEWER_CLOUD_CHUNK");
            return value != nullptr ? static_cast<std::size_t>(std::max(1, std::atoi(value))) : std::size_t(8);
        }();
        return draws;
    }
    // FOREVERVIEWER_INSTANCE_STATS.
    static bool InstanceStats() {
        static const bool stats = std::getenv("FOREVERVIEWER_INSTANCE_STATS") != nullptr;
        return stats;
    }

    struct DrawChunk {
        std::size_t first = 0u, last = 0u;
        bool frameThread = false;
    };

    explicit InstanceRecording(const FrameScheduler &frameScheduler) : scheduler(frameScheduler) {}
    InstanceRecording(const InstanceRecording &) = delete;
    InstanceRecording &operator=(const InstanceRecording &) = delete;

    const FrameScheduler &scheduler;
    // The current window's chunks.
    std::vector<DrawChunk> chunks;
};

}  // namespace foreverviewer
