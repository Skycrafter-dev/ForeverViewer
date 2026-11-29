#pragma once

#include <cstdint>
#include <limits>
#include <optional>

namespace foreverviewer {

inline std::uint32_t LocalSceneAdapterTimeMs(
        std::int64_t racePresentationTimeMs,
        std::uint32_t prestartDurationMs) {
    const std::int64_t prestart = prestartDurationMs;
    if (racePresentationTimeMs <= -prestart) return 0u;
    const std::int64_t maximumRaceTime =
            std::numeric_limits<std::uint32_t>::max() - prestart;
    if (racePresentationTimeMs >= maximumRaceTime) {
        return std::numeric_limits<std::uint32_t>::max();
    }
    return static_cast<std::uint32_t>(racePresentationTimeMs + prestart);
}

inline std::uint32_t ResolveLocalSceneAdapterTimeMs(
        std::optional<std::uint32_t> presentationAdapterTimeMs,
        std::int64_t racePresentationTimeMs,
        std::uint32_t prestartDurationMs) {
    return presentationAdapterTimeMs.value_or(
            LocalSceneAdapterTimeMs(
                    racePresentationTimeMs, prestartDurationMs));
}

inline float NativeSceneAdapterTimeSeconds(std::uint32_t adapterTimeMs) {
    // FILD is exact for positive signed words. The unsigned correction at
    // 0x007eb588 rounds to PC24 before division only when the high bit is set.
    double milliseconds = static_cast<double>(adapterTimeMs);
    if ((adapterTimeMs & 0x80000000u) != 0u) {
        milliseconds = static_cast<float>(milliseconds);
    }
    return static_cast<float>(milliseconds / 1000.0);
}

inline float NativeGpuTimeSeconds(std::uint32_t adapterTimeMs) {
    // RenderFrameBegin (009a0a5d) uses the same unsigned PC24 correction,
    // but multiplies by the widened binary32 0.001 constant, unlike Colors.
    std::uint64_t milliseconds = adapterTimeMs;
    if ((adapterTimeMs & 0x80000000u) != 0u) {
        milliseconds = static_cast<std::uint64_t>(
                static_cast<float>(adapterTimeMs));
    }
    // 0.001f is exactly 0x83126f * 2^-33. Round its integer product once;
    // a binary64 intermediate can double-round near binary32 midpoints.
    return static_cast<float>(milliseconds * 0x83126full) * 0x1p-33f;
}

}  // namespace foreverviewer
