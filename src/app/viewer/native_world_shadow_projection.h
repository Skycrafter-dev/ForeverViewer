#pragma once

#include "native_shadow_caster_constants.h"
#include "native_shadow_volume.h"

#include <optional>

namespace foreverviewer::NativeWorldShadowProjection {

using NativeShadowFrame::Box;
using NativeShadowFrame::Pose;
using NativeShadowFrame::Vector;
using NativeFrustumMath::Matrix;

struct Target {
    std::uint32_t width = 0, height = 0, depthBits = 0;
};

struct CameraIntersection {
    bool orthographic = false, clipCasterZ = false;
    NativeFrustumMath::Values frustum{};
    Pose world{}, view{};
};

struct Input {
    Pose view{};
    Box casters{};
    std::optional<Box> receivers;
    std::optional<Vector> farPoint;
    std::optional<CameraIntersection> camera;
    std::optional<Target> colorTarget, depthTarget;
    std::uint32_t groupFlags = 0, graphicsApiVersion = 9, flipAxes = 0;
    std::int32_t cascadeIndex = -1;
    float groupBias = 1.0f, shadeSlope = 1.0f;
    std::uint32_t renderHeight = 1;
};

struct State {
    std::uint32_t flags = 0;
    float nearOverride = 0.0f;
    bool orthographic = true;
    NativeFrustumMath::Values frustum{};
    Matrix receiver{}, activeProjection{};
    std::array<float, 4> worldDepthPlane{}, cameraDepthPlane{};
};

// SShadowCameraInter's frustum always goes through GetVertices4AtZ, including
// its orthographic representation. Only its Z interval is decoded first.
inline std::array<Vector, 8> ReceiverCorners(const Input &input, const Target &target, bool expandBorder) {
    using namespace NativeFloat;
    const auto &camera = *input.camera;
    auto frustum = camera.frustum;
    frustum[2] = camera.orthographic ? static_cast<float>(Add(camera.frustum[2], -camera.frustum[5])) : camera.frustum[2];
    frustum[5] = camera.orthographic ? static_cast<float>(Add(camera.frustum[2], camera.frustum[5])) : camera.frustum[5];
    if (camera.clipCasterZ) {
        auto casters = input.casters;
        // Border expansion also precedes clipping in camera space.
        if (expandBorder) {
            const auto denominator = std::max<std::int32_t>(
                static_cast<std::int32_t>(std::min(target.width, target.height) - ((input.groupFlags >> 24u) & 63u)), 4);
            const auto numerator = std::max(target.width, target.height);
            const double nativeNumerator = numerator & 0x80000000u ? RoundMantissa(numerator) : numerator;
            const float scale = static_cast<float>(Divide(nativeNumerator, denominator));
            for (std::size_t i = 3u; i < 6u; ++i) casters[i] = static_cast<float>(Multiply(casters[i], scale));
        }
        const auto bounds = NativeRenderTransformBox(casters, camera.view);
        const float nearZ = static_cast<float>(Add(bounds[2], -bounds[5]));
        const float farZ = static_cast<float>(Add(bounds[2], bounds[5]));
        if (frustum[2] < nearZ) frustum[2] = nearZ;
        if (frustum[5] > farZ) frustum[5] = farZ;
    }
    return NativeShadowFrame::ReceiverCorners(input.view, camera.world, frustum);
}

// Shadow_ComputeWorldPrVolume (009acb70) and Shadow_ComputeDepthRangeAndBias
// (009abe20), directional/no-corpus path. The caller supplies the selected
// world receiver bound (ordinary or packed-octree), not an already fitted box.
// No target preserves all state. Near overrides affect the receiver/depth
// copy only, never the active clipping projection used by caster geometry.
inline bool ComputeDirectional(const Input &input, State &state) {
    using namespace NativeFloat;
    if (!input.colorTarget && !input.depthTarget) return false;
    const auto &target = input.colorTarget ? *input.colorTarget : *input.depthTarget;
    std::optional<std::array<Vector, 8>> corners;
    if (input.camera) corners = ReceiverCorners(input, target, (state.flags & 0x80u) != 0);
    state.frustum = NativeShadowVolume::Directional(input.casters, input.view,
            input.receivers ? &*input.receivers : nullptr, corners ? &*corners : nullptr,
            target.width, target.height, (state.flags & 0x80u) != 0, input.groupFlags >> 24u,
            input.farPoint ? &*input.farPoint : nullptr, (state.flags & 8u) != 0,
            &state.flags, &state.nearOverride);
    state.orthographic = true;
    state.activeProjection = NativeFrustumMath::Projection(true, state.frustum, true, input.flipAxes);
    auto depthFrustum = state.frustum;
    if (state.flags & 0x10000u) {
        auto minimum = NativeShadowVolume::Minimum(depthFrustum);
        minimum[2] = state.nearOverride;
        depthFrustum = NativeShadowFrame::BoxFromBounds(minimum, NativeShadowVolume::Maximum(depthFrustum));
    }
    auto projection = NativeFrustumMath::Projection(true, depthFrustum, true);
    const bool linearDepth = (state.flags & 3u) == 2u;
    if (linearDepth) {
        state.cameraDepthPlane = BuildNativeShadowCasterDepthPlane(true, depthFrustum);
        state.worldDepthPlane = BuildNativeShadowCasterVertexConstants(
                input.view, state.activeProjection, state.cameraDepthPlane)[4];
        std::copy(state.cameraDepthPlane.begin(), state.cameraDepthPlane.end(), projection.begin() + 8);
    }
    float depthScale = 1.0f;
    if (input.depthTarget && input.graphicsApiVersion < 9u)
        depthScale = static_cast<float>((1u << (input.depthTarget->depthBits & 31u)) - 1u);
    const float bias = NativeShadowReceiverBias(input.groupBias, projection[0], projection[5], projection[10],
            target.width, target.height, linearDepth && input.cascadeIndex != -1, depthScale);
    Matrix texture{};
    const std::array<std::uint32_t, 2> dimensions{{target.width, target.height}};
    for (std::size_t i = 0; i < 2u; ++i) {
        const auto reduced = dimensions[i] - 2u;
        const double nativeReduced = reduced & 0x80000000u ? RoundMantissa(reduced) : reduced;
        const float dimension = static_cast<float>(dimensions[i]);
        texture[i * 5u] = static_cast<float>(Divide(Multiply(nativeReduced, -0.5), dimension));
        texture[i * 4u + 3u] = static_cast<float>(Add(Divide(0.5, dimension), 0.5));
    }
    texture[10] = depthScale; texture[11] = -bias; texture[15] = 1.0f;
    Matrix biased{};
    for (std::size_t row = 0; row < 4u; ++row) {
        for (std::size_t column = 0; column < 4u; ++column)
            biased[row * 4u + column] = static_cast<float>(Add(Add(Add(
                    Multiply(texture[row * 4u], projection[column]),
                    Multiply(texture[row * 4u + 1u], projection[4u + column])),
                    Multiply(texture[row * 4u + 2u], projection[8u + column])),
                    Multiply(texture[row * 4u + 3u], projection[12u + column])));
    }
    state.receiver = NativeShadowFrame::Project(input.view, biased);
    if (!(state.flags & 8u)) {
        std::array<float, 4> shade{};
        if (input.casters[3] >= 0.0f) {
            const float extent = std::max({input.casters[3], input.casters[4], input.casters[5]});
            const float scale = static_cast<float>(Divide(0.2f, extent));
            const float nearZ = static_cast<float>(Add(state.frustum[2], -state.frustum[5]));
            shade = {{input.view[6], input.view[7], input.view[8],
                      static_cast<float>(Add(input.view[11], -static_cast<double>(nearZ)))}};
            const float slope = static_cast<float>(Multiply(input.shadeSlope, scale));
            for (float &value : shade) value = static_cast<float>(Multiply(value, slope));
        }
        const double height = input.renderHeight & 0x80000000u ? RoundMantissa(input.renderHeight) : input.renderHeight;
        shade[3] = static_cast<float>(Add(Divide(1.5, height), shade[3]));
        std::copy(shade.begin(), shade.end(), state.receiver.begin() + 8);
    }
    return true;
}

} // namespace foreverviewer::NativeWorldShadowProjection
