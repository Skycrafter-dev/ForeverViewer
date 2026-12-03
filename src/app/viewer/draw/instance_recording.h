#pragma once

// A frame's recording of instance windows: draws in order, recorded by the
// draw workers in chunks, each into its own segment of the pass; the frame
// thread's draws get segments of their own, recorded once the workers are
// done. A window is cut into about four chunks per worker (fewer leave
// workers idle at the window's end while one finishes a slow chunk), of at
// least MinimumChunkDraws draws: every segment costs a secondary command
// buffer, its state set-up and submission time, so big windows must not make
// thousands of them.
//
// World draw packets (see world_packets.h): workers capture an instance's
// draws once and replay them in later frames with this frame's dynamic
// values. Windows are told apart by the pass flags the draws read, the state
// they start from, and their order in the frame among windows of that kind.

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
    // The frames an instance whose capture failed draws uncaptured.
    static constexpr std::uint32_t PacketRetryFrames = 120u;

    // Clouds cost ~10 us a draw (posed and lit each frame): chunks of a few
    // (FOREVERVIEWER_CLOUD_CHUNK).
    static std::size_t CloudChunkDraws() {
        static const std::size_t draws = [] {
            const char *value = std::getenv("FOREVERVIEWER_CLOUD_CHUNK");
            return value != nullptr ? static_cast<std::size_t>(std::max(1, std::atoi(value))) : std::size_t(8);
        }();
        return draws;
    }
    // FOREVERVIEWER_PACKETS=0 turns the packets off.
    static bool PacketsEnabled() {
        static const bool enabled = [] {
            const char *value = std::getenv("FOREVERVIEWER_PACKETS");
            return value == nullptr || std::strcmp(value, "0") != 0;
        }();
        return enabled;
    }
    // World draws go as records and multi-draws (DrawState::Batch);
    // FOREVERVIEWER_BATCH=0 draws them one by one.
    static bool WorldBatching() {
        static const bool batching = [] {
            const char *value = std::getenv("FOREVERVIEWER_BATCH");
            return value == nullptr || std::strcmp(value, "0") != 0;
        }();
        return batching;
    }
    // FOREVERVIEWER_PACKET_STATS, FOREVERVIEWER_INSTANCE_STATS.
    static bool PacketStats() {
        static const bool stats = std::getenv("FOREVERVIEWER_PACKET_STATS") != nullptr;
        return stats;
    }
    static bool InstanceStats() {
        static const bool stats = std::getenv("FOREVERVIEWER_INSTANCE_STATS") != nullptr;
        return stats;
    }

    struct DrawChunk {
        std::size_t first = 0u, last = 0u;
        bool frameThread = false;
    };

    InstanceRecording(const FrameScheduler &frameScheduler, bool usablePackets)
        : scheduler(frameScheduler), packetsUsable(usablePackets) {}
    InstanceRecording(const InstanceRecording &) = delete;
    InstanceRecording &operator=(const InstanceRecording &) = delete;
    // Reports the packets' use (FOREVERVIEWER_PACKET_STATS).
    ~InstanceRecording();

    const FrameScheduler &scheduler;
    // Whether windows draw through packets this frame (no diagnostic
    // filters).
    const bool packetsUsable;
    // The current window's chunks.
    std::vector<DrawChunk> chunks;
    std::atomic<std::size_t> packetsReplayed{0u}, packetsCaptured{0u};
};

}  // namespace foreverviewer
