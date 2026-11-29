#pragma once

#include "engine/core/native_float.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace foreverviewer {

struct NativePssmSettings {
    // CHmsShadowGroup constructor (0055c8c0), fields +92 through +128.
    std::uint32_t textureSize = 1280u;
    std::uint32_t shadowCount = 6u;
    float overlap = 0.05f;
    std::array<float, 5> distances{{4.0f, 10.0f, 27.0f, 60.0f, 140.0f}};
    float distanceScale = 1.0f;
};

struct NativePssmSplit {
    float nearDistance = 0.0f;
    float farDistance = 0.0f;
    float weightScale = 0.0f;
    float weightOffset = 0.0f;
};

struct NativePssmSplits {
    std::uint32_t count = 0u;
    std::array<NativePssmSplit, 5> values{};
};

inline NativePssmSplits BuildNativePssmSplits(const NativePssmSettings &settings = {}) {
    using namespace NativeFloat;
    NativePssmSplits result;
    // UpdateViewDependantShadows clamps the requested non-base count.
    result.count = static_cast<std::uint32_t>(std::clamp(
            static_cast<std::int32_t>(settings.shadowCount - 1u), 1, 5));
    std::array<float, 5> distances{};
    for (std::uint32_t i = 0; i < result.count; ++i) {
        distances[i] = static_cast<float>(Multiply(
                settings.distances[result.count - 1u - i], settings.distanceScale));
    }
    // PssmUpdateSplits (0055d370) stores the reciprocal before division by
    // each span. Reconstructing weights from rounded range endpoints differs.
    const float inverseOverlap = static_cast<float>(Divide(1.0, settings.overlap));
    for (std::uint32_t i = 0; i < result.count; ++i) {
        const float next = i + 1u < result.count ? distances[i + 1u] : 0.0f;
        const float span = static_cast<float>(Add(distances[i], -next));
        const float overlap = static_cast<float>(Multiply(span, settings.overlap));
        const float near = static_cast<float>(Add(next, -overlap));
        const float scale = static_cast<float>(Divide(-inverseOverlap, span));
        result.values[i] = {near <= 0.0f ? 0.0f : near, distances[i], scale,
                static_cast<float>(Multiply(distances[i], -scale))};
    }
    return result;
}

inline std::array<float, 2> NativeShadowTexelsPerMeter(
        const std::array<float, 2> &halfExtents,
        std::uint32_t width, std::uint32_t height) {
    using namespace NativeFloat;
    std::array<float, 2> result{};
    const std::array<std::uint32_t, 2> dimensions{{width, height}};
    for (std::size_t i = 0; i < 2u; ++i) {
        const float extent = std::abs(static_cast<float>(Multiply(halfExtents[i], 2.0)));
        // Shadow_VolumeGetTexelByM's high-bit unsigned conversion adds 2^32
        // in the x87 register; ordinary dimensions remain integers until FDIV.
        const double dimension = (dimensions[i] & 0x80000000u) != 0u
                ? RoundMantissa(static_cast<double>(dimensions[i])) : dimensions[i];
        result[i] = static_cast<float>(Divide(dimension, extent));
    }
    return result;
}

inline bool NativePssmSplitIsActive(const std::array<float, 2> &baseTexelsPerMeter,
        std::uint32_t textureSize, float farDistance) {
    using namespace NativeFloat;
    const float size = static_cast<float>(textureSize);
    const float density = static_cast<float>(Divide(size, Add(farDistance, farDistance)));
    const float areaDensity = static_cast<float>(Multiply(
            baseTexelsPerMeter[1], baseTexelsPerMeter[0]));
    const float baseDensity = static_cast<float>(RoundMantissa(std::sqrt(
            static_cast<double>(areaDensity))));
    // UpdateViewDependantShadows (009b1b71..009b1be0), inclusive at equality.
    return density >= Multiply(baseDensity, 1.75);
}

inline float NativeShadowReceiverBias(float groupBias,
        float projectionX, float projectionY, float projectionZ,
        std::uint32_t width, std::uint32_t height,
        bool linearDepthSplit = false, float depthScale = 1.0f) {
    using namespace NativeFloat;
    // Shadow_ComputeDepthRangeAndBias (009ac000..009ac16a). The original
    // projection coefficients are inputs, not algebraically cancelled extents.
    const float planarScale = std::min(std::abs(projectionX), std::abs(projectionY));
    const float depthToPlanar = static_cast<float>(Divide(
            Multiply(projectionZ, 2.0), planarScale));
    if (linearDepthSplit) groupBias = static_cast<float>(Multiply(groupBias, 3.0));
    const std::uint32_t dimensionSum = width + height;
    const double nativeSum = (dimensionSum & 0x80000000u) != 0u
            ? RoundMantissa(static_cast<double>(dimensionSum)) : dimensionSum;
    return static_cast<float>(Multiply(Divide(Multiply(2.0,
            Multiply(Multiply(groupBias, 7.0), depthScale)), nativeSum), depthToPlanar));
}

} // namespace foreverviewer
