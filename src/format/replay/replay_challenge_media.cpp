#include "format/replay/replay_challenge_media.h"

#include <limits>

std::optional<ReplayMediaTimeRange> ReplayChallengeMedia::BlockTimeRange(
        std::uint32_t id) const {
    if (status != ReplayMediaArchiveStatus::Decoded) return std::nullopt;
    const auto found = nodes.find(id);
    if (found == nodes.end()) return std::nullopt;
    const auto &node = found->second;
    switch (node.classId) {
    case 0x0304c000u: case 0x0304b000u:
        if (!node.triangles || node.triangles->times.empty()) return std::nullopt;
        return ReplayMediaTimeRange{node.triangles->times.front(), node.triangles->times.back()};
    case 0x030a5000u: case 0x030a8000u: {
        const auto effect = nodes.find(node.auxiliary);
        if (effect == nodes.end() || effect->second.classId != 0x07010000u) return std::nullopt;
        return effect->second.timeRange;
    }
    case 0x03084000u: case 0x030a2000u: case 0x030a7000u:
    case 0x030ab000u: case 0x030e5000u:
    case 0x030a4000u: case 0x030a6000u: case 0x03080000u:
    case 0x030a9000u: case 0x030a1000u: case 0x03081000u: case 0x03082000u: case 0x03083000u:
        return node.timeRange;
    default:
        return std::nullopt;
    }
}

std::optional<ReplayMediaClipTiming> ReplayChallengeMedia::ClipTiming(
        std::uint32_t id) const {
    if (status != ReplayMediaArchiveStatus::Decoded) return std::nullopt;
    const auto clip = nodes.find(id);
    if (clip == nodes.end() || clip->second.classId != 0x03079000u) return std::nullopt;
    ReplayMediaClipTiming result;
    bool keepPlaying = false;
    for (const auto trackId : clip->second.children) {
        const auto track = nodes.find(trackId);
        if (track == nodes.end() || track->second.classId != 0x03078000u) return std::nullopt;
        keepPlaying |= track->second.keepPlaying != 0u;
        if (track->second.children.empty()) continue;
        // GetMediaBlockEndMax (006742a0) visits only each track's LAST block.
        const auto time = BlockTimeRange(track->second.children.back());
        if (!time) return std::nullopt;
        if (result.stop < time->end) result.stop = time->end;
    }
    // StartTimeGet reads the constructor's zero, not the first key. The
    // default StopTime override is -1; EndClipTimeSetFromClip handles KeepPlaying.
    result.playerEnd = keepPlaying ? std::numeric_limits<float>::max() : result.stop;
    return result;
}
