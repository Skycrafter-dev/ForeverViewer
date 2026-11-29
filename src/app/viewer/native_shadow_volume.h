#pragma once

#include "native_shadow_cascades.h"
#include "native_shadow_frame.h"

#include <algorithm>
#include <cstdint>

namespace foreverviewer::NativeShadowVolume {

using NativeShadowFrame::Box;
using NativeShadowFrame::Pose;
using NativeShadowFrame::Vector;

inline Vector Minimum(const Box &box) {
    Vector result{};
    for (std::size_t i = 0; i < 3u; ++i)
        result[i] = static_cast<float>(NativeFloat::Add(box[i], -static_cast<double>(box[i + 3u])));
    return result;
}

inline Vector Maximum(const Box &box) {
    Vector result{};
    for (std::size_t i = 0; i < 3u; ++i)
        result[i] = static_cast<float>(NativeFloat::Add(box[i], box[i + 3u]));
    return result;
}

// GmFrustum::SetFarZ, 0053efa0: all three axes pass through SetMinMax,
// including the unchanged X/Y axes. Retaining only min/max loses rounding.
inline Box SetFarZ(const Box &box, float farZ) {
    auto maximum = Maximum(box);
    maximum[2] = farZ;
    return NativeShadowFrame::BoxFromBounds(Minimum(box), maximum);
}

// Shadow_ComputeWorldPrVolume, 009acb70, directional/no-corpus fitting.
// Camera corners are already in light space. The defaults retain the D16
// path; floating cascades can also publish the native near-override state.
inline Box Directional(Box worldCasters, const Pose &view,
        const Box *worldReceivers = nullptr,
        const std::array<Vector, 8> *cameraCorners = nullptr,
        std::uint32_t width = 4096u, std::uint32_t height = 4096u,
        bool expandBorder = false, std::uint32_t borderPixels = 0u,
        const Vector *worldFarPoint = nullptr, bool extendFarZ = true,
        std::uint32_t *volumeFlags = nullptr, float *nearOverride = nullptr) {
    using namespace NativeFloat;
    if (expandBorder) {
        const auto denominator = std::max<std::int32_t>(
                static_cast<std::int32_t>(std::min(width, height) - (borderPixels & 63u)), 4);
        const auto numerator = std::max(width, height);
        const double nativeNumerator = (numerator & 0x80000000u) != 0u
                ? RoundMantissa(static_cast<double>(numerator)) : numerator;
        const float scale = static_cast<float>(Divide(nativeNumerator, denominator));
        for (std::size_t i = 3u; i < 6u; ++i)
            worldCasters[i] = static_cast<float>(Multiply(worldCasters[i], scale));
    }
    Box result = NativeRenderTransformBox(worldCasters, view);
    if (cameraCorners != nullptr) {
        auto receiverMin = (*cameraCorners)[0], receiverMax = receiverMin;
        for (const auto &corner : *cameraCorners) {
            for (std::size_t i = 0; i < 3u; ++i) {
                if (corner[i] < receiverMin[i]) receiverMin[i] = corner[i];
                if (corner[i] > receiverMax[i]) receiverMax[i] = corner[i];
            }
        }
        auto minimum = Minimum(result), maximum = Maximum(result);
        for (std::size_t i = 0; i < 3u; ++i) {
            if (i < 2u && minimum[i] < receiverMin[i]) minimum[i] = receiverMin[i];
            if (maximum[i] > receiverMax[i]) maximum[i] = receiverMax[i];
        }
        if (volumeFlags != nullptr && (*volumeFlags & 0x10000u)) {
            if (Add(Multiply(std::abs(minimum[2]), 0.01f), minimum[2]) >= receiverMin[2])
                *volumeFlags &= ~0x10000u;
            else if (nearOverride != nullptr) *nearOverride = receiverMin[2];
        }
        result = NativeShadowFrame::BoxFromBounds(minimum, maximum);
    }
    if (worldReceivers != nullptr) {
        const float farZ = Maximum(NativeRenderTransformBox(*worldReceivers, view))[2];
        if (Maximum(result)[2] < farZ) result = SetFarZ(result, farZ);
    } else if (worldFarPoint != nullptr) {
        // 009ad42b stores the dot product before adding view translation.
        const float z = NativeShadowFrame::Detail::Dot(
                {{view[6], view[7], view[8]}}, *worldFarPoint);
        const float farZ = static_cast<float>(Add(z, view[11]));
        if (Maximum(result)[2] < farZ) result = SetFarZ(result, farZ);
    }
    if (extendFarZ && worldFarPoint == nullptr) {
        result = SetFarZ(result, static_cast<float>(Add(Maximum(result)[2], 5.0)));
    }
    auto minimum = Minimum(result), maximum = Maximum(result);
    // The double at 00b36298 contains the promoted binary32 coefficient.
    for (std::size_t i = 0; i < 3u; ++i) {
        minimum[i] = static_cast<float>(Add(minimum[i], -Multiply(std::abs(minimum[i]), 0.0001f)));
        maximum[i] = static_cast<float>(Add(maximum[i], Multiply(std::abs(maximum[i]), 0.0001f)));
    }
    return NativeShadowFrame::BoxFromBounds(minimum, maximum);
}

// Shadow_ComputeDepthRangeAndBias, 009abe20. Texture conversion and bias
// precede the view product; subtracting bias after a GPU transform differs.
inline NativeFrustumMath::Matrix ReceiverProjection(const Box &box, const Pose &view,
        float groupBias, std::uint32_t width, std::uint32_t height) {
    using namespace NativeFloat;
    const auto projection = NativeFrustumMath::Projection(true, box, true);
    const float bias = NativeShadowReceiverBias(groupBias, projection[0], projection[5],
            projection[10], width, height);
    NativeFrustumMath::Matrix texture{};
    const std::array<std::uint32_t, 2> dimensions{{width, height}};
    for (std::size_t i = 0; i < 2u; ++i) {
        const auto dimension = dimensions[i], reduced = dimension - 2u;
        const double nativeReduced = (reduced & 0x80000000u) != 0u
                ? RoundMantissa(static_cast<double>(reduced)) : reduced;
        const float storedDimension = static_cast<float>(dimension);
        texture[i * 5u] = static_cast<float>(Divide(Multiply(nativeReduced, -0.5), storedDimension));
        texture[i * 4u + 3u] = static_cast<float>(Add(Divide(0.5, storedDimension), 0.5));
    }
    texture[10] = texture[15] = 1.0f;
    texture[11] = -bias;
    NativeFrustumMath::Matrix biased{};
    // GmMat4::Mult, 008e65b0: four products, unlike pose SetMult.
    for (std::size_t row = 0; row < 4u; ++row) {
        for (std::size_t column = 0; column < 4u; ++column) {
            biased[row * 4u + column] = static_cast<float>(Add(Add(Add(
                    Multiply(texture[row * 4u], projection[column]),
                    Multiply(texture[row * 4u + 1u], projection[4u + column])),
                    Multiply(texture[row * 4u + 2u], projection[8u + column])),
                    Multiply(texture[row * 4u + 3u], projection[12u + column])));
        }
    }
    return NativeShadowFrame::Project(view, biased);
}

} // namespace foreverviewer::NativeShadowVolume
