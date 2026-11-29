#pragma once

#include "engine/rendering/native_frustum.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace foreverviewer {

using NativeDeferredVector = std::array<float, 4>;

namespace deferred_occlusion_detail {

// Preserve the binary32 boundaries even when a caller enables contraction.
inline float Multiply(float a, float b) {
    volatile float result = a * b;
    return result;
}

inline float Add(float a, float b) {
    volatile float result = a + b;
    return result;
}

inline float Divide(float a, float b) {
    volatile float result = a / b;
    return result;
}

} // namespace deferred_occlusion_detail

// GmFrustum layout: orthographic flag, left, bottom, near/center depth,
// right, top, far/half depth. This constructor follows the perspective path.
inline std::array<float, 7> NativeDeferredPerspectiveFrustum(
        float verticalFovDegrees, float aspect, float nearZ, float farZ) {
    const auto values = NativeFrustumMath::Perspective(verticalFovDegrees, aspect, nearZ, farZ);
    return {{0.0f, values[0], values[1], values[2], values[3], values[4], values[5]}};
}

struct NativeDeferredOcclusionConstants {
    // SetShaderLoadFx_OccZCmp (00851320): vertex c8..c12, pixel c8..c11.
    std::array<NativeDeferredVector, 5> vertex{};
    std::array<NativeDeferredVector, 4> pixel{};
    NativeDeferredVector radiusPerPixel{};
};

// Requires a valid native frustum, nonzero viewport dimensions and finite
// parameters. This transports constants, not resource/quality activation.
inline NativeDeferredOcclusionConstants BuildNativeDeferredOcclusionConstants(
        const std::array<float, 7> &frustum, std::uint32_t width,
        std::uint32_t height, bool flipX, bool flipY, float radius,
        const std::array<float, 2> &randomOffset = {{0.0f, 0.0f}}) {
    using namespace deferred_occlusion_detail;
    const auto &f = frustum;
    const bool ortho = f[0] != 0.0f;
    const float nearZ = ortho ? Add(f[3], -f[6]) : f[3];
    const float farZ = ortho ? Add(f[6], f[3]) : f[6];
    NativeDeferredOcclusionConstants result;
    auto &v = result.vertex;
    auto &p = result.pixel;
    v[0] = {{Multiply(f[4], farZ), Multiply(f[2], farZ), farZ, 0.0f}};
    v[1] = {{Add(Multiply(f[1], farZ), -v[0][0]),
             Add(Multiply(f[2], farZ), -v[0][1]), Add(farZ, -v[0][2]), 0.0f}};
    v[2] = {{Add(Multiply(f[4], farZ), -v[0][0]),
             Add(Multiply(f[5], farZ), -v[0][1]), Add(farZ, -v[0][2]), 0.0f}};
    v[3] = p[0] = {{nearZ, farZ, Divide(1.0f, farZ), Add(farZ, -nearZ)}};
    const float frustumWidth = Add(f[4], -f[1]);
    const float frustumHeight = Add(f[5], -f[2]);
    float px = Divide(2.0f, ortho ? Multiply(f[4], 2.0f) : frustumWidth);
    float py = Divide(2.0f, ortho ? Multiply(f[5], 2.0f) : frustumHeight);
    float pzX = ortho ? 0.0f : -Divide(Add(f[1], f[4]), frustumWidth);
    float pzY = ortho ? 0.0f : -Divide(Add(f[2], f[5]), frustumHeight);
    if (flipX) { px = -px; pzX = -pzX; }
    if (flipY) { py = -py; pzY = -pzY; }
    p[1] = {{Multiply(px, 0.5f), Multiply(py, 0.5f), 1.0f, 0.0f}};
    p[2] = {{Multiply(Add(Add(Divide(1.0f, static_cast<float>(width)), 1.0f), pzX), 0.5f),
             Multiply(Add(Add(Divide(1.0f, static_cast<float>(height)), 1.0f), pzY), 0.5f),
             0.0f, 0.0f}};
    const float radiusScale = ortho ? 1.0f : Multiply(frustumHeight, 0.5f);
    p[3] = {{Multiply(radiusScale, radius), 0.0f, 0.0f, 1.0f}};
    v[4] = {{randomOffset[0], randomOffset[1], 0.0f, 1.0f}};
    result.radiusPerPixel = {{Divide(radiusScale, static_cast<float>(height)),
                             0.0f, 0.0f, 1.0f}};
    return result;
}

// TexRender_BlurHV_Depth (00993cdc..00993e1d). The wrapper rounds even tap
// counts upward and skips counts <= 1. Falloff must be positive and finite.
inline std::vector<float> NativeDeferredGaussianWeights(
        std::uint32_t tapCount, float falloff = 2.0f, float scale = 1.0f) {
    using namespace deferred_occlusion_detail;
    const std::uint32_t count = tapCount | 1u;
    if (count <= 1u) return {};
    const float center = std::max(Multiply(static_cast<float>(count - 1u), 0.5f), 0.5f);
    const float logarithm = static_cast<float>(std::log(static_cast<double>(falloff)));
    const float factor = Divide(Divide(logarithm, center), center);
    std::vector<float> weights(count);
    float sum = 0.0f;
    for (std::uint32_t i = 0; i < count; ++i) {
        const float offset = Add(static_cast<float>(i), -center);
        const float exponent = Multiply(Multiply(offset, -offset), factor);
        weights[i] = static_cast<float>(std::exp(static_cast<double>(exponent)));
        sum = Add(sum, weights[i]);
    }
    const float normalize = Divide(scale, sum);
    for (float &weight : weights) weight = Multiply(weight, normalize);
    return weights;
}

// Pixel constants for the selected DGaussCount specialization. Shader
// compilation/fallback and the native scratch-target lifecycle are separate.
inline std::vector<NativeDeferredVector> BuildNativeDeferredBlurConstants(
        std::uint32_t tapCount, std::uint32_t width, std::uint32_t height,
        float farZ, float depthDelta, float finalPower, bool vertical) {
    using namespace deferred_occlusion_detail;
    const auto weights = NativeDeferredGaussianWeights(tapCount);
    if (weights.empty()) return {};
    const std::size_t halfCount = weights.size() / 2u + 1u;
    const std::size_t scaleRow = halfCount / 2u;
    const std::size_t dimensionsRow = scaleRow + (halfCount + 3u) / 4u;
    std::vector<NativeDeferredVector> result(dimensionsRow + 3u);
    for (std::size_t sample = 0; sample < halfCount; ++sample) {
        result[scaleRow + sample / 4u][sample % 4u] = weights[weights.size() / 2u + sample];
        if (sample == 0u) continue;
        const auto pair = sample - 1u;
        const auto component = (pair & 1u) == 0u ? (vertical ? 1u : 0u) : (vertical ? 2u : 3u);
        result[pair / 2u][component] = Divide(static_cast<float>(sample),
                static_cast<float>(vertical ? height : width));
    }
    result[dimensionsRow] = {{static_cast<float>(width), static_cast<float>(height), 0.5f, 1.0f}};
    result[dimensionsRow + 1u] = {{vertical ? finalPower : 1.0f, 0.0f, 0.0f, 0.0f}};
    result[dimensionsRow + 2u] = {{Divide(farZ, depthDelta), 0.0f, 0.0f, 1.0f}};
    return result;
}

} // namespace foreverviewer
