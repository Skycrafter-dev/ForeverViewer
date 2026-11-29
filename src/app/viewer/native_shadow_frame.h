#pragma once

#include "engine/rendering/native_camera_view.h"
#include "engine/rendering/native_frustum.h"
#include "engine/rendering/native_visual_transform.h"
#include "native_render_geometry.h"

#include <array>
#include <cmath>

namespace foreverviewer::NativeShadowFrame {

using Vector = std::array<float, 3>;
using Rotation = std::array<float, 9>;
using Pose = NativeCameraView::Pose;
using Box = std::array<float, 6>;

namespace Detail {

inline Vector Cross(const Vector &a, const Vector &b) {
    using namespace NativeFloat;
    return {{static_cast<float>(Add(Multiply(a[1], b[2]), -Multiply(a[2], b[1]))),
             static_cast<float>(Add(Multiply(a[2], b[0]), -Multiply(a[0], b[2]))),
             static_cast<float>(Add(Multiply(a[0], b[1]), -Multiply(a[1], b[0])))}};
}

inline float Dot(const Vector &a, const Vector &b) {
    using namespace NativeFloat;
    return static_cast<float>(Add(Add(Multiply(a[1], b[1]),
            Multiply(a[0], b[0])), Multiply(a[2], b[2])));
}

inline void Normalize(Vector &v) {
    const float squared = Dot(v, v);
    if (squared > 9.99999944e-11f) {
        const float root = static_cast<float>(std::sqrt(static_cast<double>(squared)));
        const float inverse = static_cast<float>(NativeFloat::Divide(1.0, root));
        for (float &value : v)
            value = static_cast<float>(NativeFloat::Multiply(value, inverse));
    }
}

} // namespace Detail

// GmMat3::SetDOV(..., 1), 008e17c0. Select using the stored cross-product
// squared lengths before normalization, not the absolute normalized X/Y.
inline Rotation StableOrientation(const Vector &direction) {
    Vector forward = direction;
    const Vector upY{{0.0f, 1.0f, 0.0f}}, upX{{1.0f, 0.0f, 0.0f}};
    Vector side = Detail::Cross(upY, forward);
    Vector other = Detail::Cross(upX, forward);
    Vector up{};
    if (Detail::Dot(other, other) < Detail::Dot(side, side)) {
        Detail::Normalize(side);
        Detail::Normalize(forward);
        up = Detail::Cross(forward, side);
    } else {
        up = Detail::Cross(forward, upX);
        Detail::Normalize(up);
        Detail::Normalize(forward);
        side = Detail::Cross(up, forward);
    }
    return {{side[0], up[0], forward[0], side[1], up[1], forward[1],
             side[2], up[2], forward[2]}};
}

inline Pose BaseView(const Vector &directionToLight, const Vector &center) {
    const auto rotation = StableOrientation({{-directionToLight[0],
            -directionToLight[1], -directionToLight[2]}});
    Pose world{};
    for (std::size_t i = 0; i < rotation.size(); ++i) world[i] = rotation[i];
    for (std::size_t i = 0; i < center.size(); ++i) world[9u + i] = center[i];
    return NativeCameraView::Inverse(world);
}

// UpdateViewDependantShadows (009b1955..009b1ad2). Retain the base light
// frame and camera axes; neither input is normalized again here.
inline Pose CascadeView(const Pose &baseView, const Vector &cameraRight,
                        const Vector &cameraUp) {
    using namespace NativeFloat;
    const Vector x{{baseView[0], baseView[1], baseView[2]}};
    const Vector y{{baseView[3], baseView[4], baseView[5]}};
    const Vector z{{baseView[6], baseView[7], baseView[8]}};
    const auto &axis = std::abs(Detail::Dot(cameraUp, z)) < std::abs(Detail::Dot(cameraRight, z))
            ? cameraUp : cameraRight;
    float a = Detail::Dot(axis, x), b = Detail::Dot(axis, y);
    const float squared = static_cast<float>(Add(Multiply(b, b), Multiply(a, a)));
    if (squared > 9.99999944e-11f) {
        const float root = static_cast<float>(std::sqrt(static_cast<double>(squared)));
        const float inverse = static_cast<float>(Divide(1.0, root));
        a = static_cast<float>(Multiply(a, inverse));
        b = static_cast<float>(Multiply(b, inverse));
    }
    // SetMult's rotation uses the same instructions as GmIso4::SetMult.
    auto result = NativeVisualTransform::Compose(baseView,
            {{a, b, 0.0f, -b, a, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f}});
    result[9] = result[10] = result[11] = 0.0f;
    return result;
}

// Shadow_ComputeWorldPrVolume composes camera-to-light once, then runs
// GetVertices4AtZ (008df9d0) and GmVec3::Mult (0045bc60) for all eight corners.
inline std::array<Vector, 8> ReceiverCorners(const Pose &view, const Pose &cameraWorld,
                                           const NativeFrustumMath::Values &frustum) {
    using namespace NativeFloat;
    const auto cameraToLight = NativeVisualTransform::Compose(cameraWorld, view);
    std::array<Vector, 8> result{};
    for (std::size_t i = 0; i < result.size(); ++i) {
        const float z = frustum[i < 4u ? 2u : 5u];
        const Vector corner{{static_cast<float>(Multiply(frustum[(i & 1u) ? 3u : 0u], z)),
                static_cast<float>(Multiply(frustum[(i & 2u) ? 4u : 1u], z)), z}};
        result[i] = NativeRenderTransformPoint(corner, cameraToLight);
    }
    return result;
}

inline Box BoxFromBounds(const Vector &minimum, const Vector &maximum) {
    using namespace NativeFloat;
    Box result{};
    for (std::size_t i = 0; i < 3u; ++i) {
        const float sum = static_cast<float>(Add(maximum[i], minimum[i]));
        const float span = static_cast<float>(Add(maximum[i], -static_cast<double>(minimum[i])));
        result[i] = static_cast<float>(Multiply(sum, 0.5));
        result[i + 3u] = static_cast<float>(Multiply(span, 0.5));
    }
    return result;
}

// GmMat4::SetMult(GmIso4, GmMat4), 008e6b80. Unlike the generic 4x4
// product, basis columns have no fourth +0 and translation stores its dot
// product before adding the projection's translation.
inline NativeFrustumMath::Matrix Project(const Pose &view,
                                        const NativeFrustumMath::Matrix &projection) {
    using namespace NativeFloat;
    NativeFrustumMath::Matrix result{};
    for (std::size_t row = 0; row < 4u; ++row) {
        for (std::size_t column = 0; column < 3u; ++column) {
            result[row * 4u + column] = static_cast<float>(Add(Add(
                    Multiply(projection[row * 4u], view[column]),
                    Multiply(projection[row * 4u + 1u], view[3u + column])),
                    Multiply(projection[row * 4u + 2u], view[6u + column])));
        }
        const float dot = static_cast<float>(Add(Add(
                Multiply(projection[row * 4u], view[9]),
                Multiply(projection[row * 4u + 1u], view[10])),
                Multiply(projection[row * 4u + 2u], view[11])));
        result[row * 4u + 3u] = static_cast<float>(Add(dot, projection[row * 4u + 3u]));
    }
    return result;
}

} // namespace foreverviewer::NativeShadowFrame
