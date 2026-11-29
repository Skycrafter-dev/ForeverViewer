#pragma once

#include "engine/core/native_float.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

namespace foreverviewer {

using NativeDeferredShadowMatrix = std::array<float, 16>;
using NativeDeferredShadowVector = std::array<float, 4>;

struct NativeDeferredShadowConstants {
    std::array<NativeDeferredShadowVector, 6> origin{}, u{}, v{}, translation{};
    NativeDeferredShadowVector depthRange{};
    std::array<NativeDeferredShadowVector, 3> weights{};
};

namespace deferred_shadow_detail {

inline NativeDeferredShadowVector Transform(const NativeDeferredShadowVector &p,
        const NativeDeferredShadowMatrix &m) {
    using namespace NativeFloat;
    NativeDeferredShadowVector result{};
    // GmVec4::SetMult (008e5c00), including the zero fourth component.
    for (std::size_t row = 0; row < 4; ++row) {
        result[row] = static_cast<float>(Add(Add(Add(
                Multiply(m[row * 4 + 1], p[1]), Multiply(m[row * 4], p[0])),
                Multiply(m[row * 4 + 2], p[2])), Multiply(m[row * 4 + 3], p[3])));
    }
    return result;
}

} // namespace deferred_shadow_detail

// PssmDeferred_ShaderFromDefZ_Init (0099e590). Matrices and scale/offset
// weights are the retained shadow-group inputs, not recomputed clip ranges.
// Frustum layout is flag, left, bottom, near/center, right, top, far/half.
inline std::optional<NativeDeferredShadowConstants> BuildNativeDeferredShadowConstants(
        const std::array<float, 7> &frustum,
        const std::vector<NativeDeferredShadowMatrix> &cameraToShadow,
        const std::vector<std::array<float, 2>> &splitWeights) {
    using namespace NativeFloat;
    const auto count = cameraToShadow.size();
    if (count == 0u || count > 6u || splitWeights.size() < count - 1u)
        return std::nullopt;
    const auto &f = frustum;
    std::uint32_t orthographic;
    std::memcpy(&orthographic, &f[0], sizeof(orthographic));
    const float nearZ = orthographic != 0u ? static_cast<float>(Add(f[3], -f[6])) : f[3];
    const float farZ = orthographic != 0u ? static_cast<float>(Add(f[6], f[3])) : f[6];
    const float farInv = static_cast<float>(Divide(1.0, farZ));
    // GetVertices4AtZ multiplies by Z even on the orthographic branch.
    const NativeDeferredShadowVector origin{{static_cast<float>(Multiply(f[4], farZ)),
            static_cast<float>(Multiply(f[2], farZ)), farZ, 0.0f}};
    const NativeDeferredShadowVector u{{static_cast<float>(Add(
            static_cast<float>(Multiply(f[1], farZ)), -origin[0])),
            static_cast<float>(Add(static_cast<float>(Multiply(f[2], farZ)), -origin[1])),
            static_cast<float>(Add(farZ, -origin[2])), 0.0f}};
    const NativeDeferredShadowVector v{{static_cast<float>(Add(
            static_cast<float>(Multiply(f[4], farZ)), -origin[0])),
            static_cast<float>(Add(static_cast<float>(Multiply(f[5], farZ)), -origin[1])),
            static_cast<float>(Add(farZ, -origin[2])), 0.0f}};
    NativeDeferredShadowConstants result;
    result.depthRange = {{nearZ, farZ, farInv, static_cast<float>(Add(farZ, -nearZ))}};
    for (std::size_t i = 0; i < count; ++i) {
        const auto scale = [&](const auto &p) {
            auto transformed = deferred_shadow_detail::Transform(p, cameraToShadow[i]);
            // 0099d230 stores the matrix product before multiplying by 1/far.
            for (float &value : transformed)
                value = static_cast<float>(Multiply(value, farInv));
            return transformed;
        };
        result.origin[i] = scale(origin);
        result.u[i] = scale(u);
        result.v[i] = scale(v);
        result.translation[i] = deferred_shadow_detail::Transform(
                {{0.0f, 0.0f, 0.0f, 1.0f}}, cameraToShadow[i]);
        if (i + 1u < count) {
            result.weights[i / 2u][(i % 2u) * 2u] = splitWeights[i][0];
            result.weights[i / 2u][(i % 2u) * 2u + 1u] = splitWeights[i][1];
        }
    }
    return result;
}

// GPU_LoadCstFloats case 118's deferred branch (009bb5af..009bb6e9).
// The caller supplies its selected native combined projection, before GL
// clip conversion. Target dimensions belong to the current render target.
inline NativeDeferredShadowMatrix BuildNativeDeferredShadowProjection(
        const NativeDeferredShadowMatrix &projection,
        std::uint32_t width, std::uint32_t height) {
    using namespace NativeFloat;
    const auto scale = [](std::uint32_t dimension) {
        const double nativeDimension = (dimension & 0x80000000u) != 0u
                ? RoundMantissa(static_cast<double>(dimension)) : dimension;
        return static_cast<float>(Add(Divide(1.0, nativeDimension), 1.0));
    };
    const float xScale = scale(width), yScale = scale(height);
    NativeDeferredShadowMatrix result{};
    for (std::size_t column = 0; column < 4; ++column) {
        const float x = static_cast<float>(Multiply(xScale, projection[12u + column]));
        const float y = static_cast<float>(Multiply(yScale, projection[12u + column]));
        result[column] = static_cast<float>(Multiply(
                static_cast<float>(Add(x, projection[column])), 0.5));
        result[4u + column] = static_cast<float>(Multiply(
                static_cast<float>(Add(y, -projection[4u + column])), 0.5));
        result[12u + column] = projection[12u + column];
    }
    return result;
}

} // namespace foreverviewer
