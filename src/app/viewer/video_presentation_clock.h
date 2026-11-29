#pragma once

#include <algorithm>
#include <cstdint>

namespace foreverviewer {

inline std::int64_t VideoFrameTimeUs(std::uint64_t frameIndex, int fps) {
    const auto rate = static_cast<std::uint64_t>(std::max(fps, 1));
    constexpr std::uint64_t MicrosecondsPerSecond = 1000000u;
    return static_cast<std::int64_t>(
            (frameIndex / rate) * MicrosecondsPerSecond +
            (frameIndex % rate) * MicrosecondsPerSecond / rate);
}

} // namespace foreverviewer
