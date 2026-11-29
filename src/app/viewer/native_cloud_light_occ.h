#pragma once

#include "engine/rendering/native_camera_view.h"
#include "engine/rendering/native_frustum.h"
#include "engine/rendering/native_visual_transform.h"

#include <array>
#include <cmath>

namespace foreverviewer::NativeCloudLightOcc {

using Vector = std::array<float, 3>;
using Rotation = std::array<float, 9>;

namespace Detail {
inline Vector Cross(const Vector &a, const Vector &b) {
    using namespace NativeFloat;
    return {{static_cast<float>(Add(Multiply(a[1], b[2]), -Multiply(a[2], b[1]))),
             static_cast<float>(Add(Multiply(a[2], b[0]), -Multiply(a[0], b[2]))),
             static_cast<float>(Add(Multiply(a[0], b[1]), -Multiply(a[1], b[0])))}};
}

inline float Squared(const Vector &v, unsigned a, unsigned b, unsigned c) {
    using namespace NativeFloat;
    return static_cast<float>(Add(Add(Multiply(v[a], v[a]),
            Multiply(v[b], v[b])), Multiply(v[c], v[c])));
}

inline void Normalize(Vector &v, float squared) {
    if (squared > 9.99999944e-11f) {
        const float root = static_cast<float>(std::sqrt(static_cast<double>(squared)));
        const float reciprocal = static_cast<float>(NativeFloat::Divide(1.0, root));
        for (float &value : v) {
            value = static_cast<float>(NativeFloat::Multiply(value, reciprocal));
        }
    }
}
} // namespace Detail

// GmMat3::SetDOV(-towardLight, 0), 008e17c0/008e1250. The forward
// normalization sums X,Y,Z; its decompiled expression reorders the x87 stack.
inline Rotation LightOrientation(const Vector &towardLight) {
    Vector forward{{-towardLight[0], -towardLight[1], -towardLight[2]}};
    Vector up{{0.0f, 1.0f, 0.0f}};
    Vector side = Detail::Cross(up, forward);
    if (Detail::Squared(side, 1, 0, 2) < 9.99999944e-11f) {
        up = {{1.0f, 0.0f, 0.0f}};
    }
    side = Detail::Cross(up, forward);
    Detail::Normalize(side, Detail::Squared(side, 1, 0, 2));
    Detail::Normalize(forward, Detail::Squared(forward, 0, 1, 2));
    up = Detail::Cross(forward, side);
    return {{side[0], up[0], forward[0], side[1], up[1], forward[1],
             side[2], up[2], forward[2]}};
}

// TexRender_RenderTexture case 11, 0099770a..00997770: transpose the
// retained light basis, negate rows X/Z, transpose back and copy the scene
// camera position. SetInverse constructs the resulting light camera view.
inline NativeCameraView::Pose View(const Rotation &light, const Vector &eye) {
    const NativeCameraView::Pose world{{
            -light[0], light[1], -light[2], -light[3], light[4], -light[5],
            -light[6], light[7], -light[8], eye[0], eye[1], eye[2]}};
    return NativeCameraView::Inverse(world);
}

struct Camera {
    NativeCameraView::Pose view;
    NativeFrustumMath::Values frustum;
    NativeFrustumMath::Matrix projection;
};

inline Camera MakeCamera(const Rotation &light, const Vector &eye,
                         float extentDegrees, const NativeFrustumMath::Values &source) {
    Camera result;
    result.view = View(light, eye);
    // 009977a4..00997803 takes near/far from the scene camera, not constants.
    result.frustum = NativeFrustumMath::Perspective(extentDegrees, 1.0f, source[2], source[5]);
    result.projection = NativeFrustumMath::Projection(false, result.frustum, true, 3u);
    return result;
}

inline NativeVisualTransform::Matrix WorldProjection(const Camera &camera) {
    // TexRender_RenderTexture case 11 (00996f10) stores Set(view) followed
    // by Mult(projection) at CPlugBitmapRenderLightOcc+108.
    return NativeVisualTransform::Project(camera.view, camera.projection);
}

inline std::array<std::array<float, 4>, 3> ProjectionRows(
        const NativeVisualTransform::Pose &world,
        const NativeVisualTransform::Matrix &worldProjection) {
    // GPU_LoadCstFloats definition 179 composes the visual on the CPU,
    // then stores half(W+X), half(W-Y), W. Do not reassociate on the GPU.
    const auto projection = NativeVisualTransform::Project(world, worldProjection);
    std::array<std::array<float, 4>, 3> result;
    for (std::size_t column = 0; column < 4; ++column) {
        const float x = static_cast<float>(NativeFloat::Add(projection[12 + column], projection[column]));
        const float y = static_cast<float>(NativeFloat::Add(projection[12 + column], -projection[4 + column]));
        result[0][column] = static_cast<float>(NativeFloat::Multiply(x, 0.5));
        result[1][column] = static_cast<float>(NativeFloat::Multiply(y, 0.5));
        result[2][column] = projection[12 + column];
    }
    return result;
}

} // namespace foreverviewer::NativeCloudLightOcc
