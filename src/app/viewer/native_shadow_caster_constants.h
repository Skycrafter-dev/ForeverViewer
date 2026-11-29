#pragma once

#include "native_directional_shadow.h"
#include "engine/core/native_float.h"
#include "engine/rendering/native_frustum.h"
#include "engine/rendering/native_visual_transform.h"

#include <array>
#include <cstring>
#include <optional>

namespace foreverviewer {

// Shadow_ComputeDepthRangeAndBias (009abe20), RedAsZ branch. The optional
// SetNearZ (0080c910) applies to the volume's copied frustum, not the active
// clipping stack. Reconstructing the endpoints includes binary32 stores.
inline std::array<float, 4> BuildNativeShadowCasterDepthPlane(
        bool orthographic, NativeFrustumMath::Values frustum,
        std::optional<float> nearOverride = std::nullopt) {
    using namespace NativeFloat;
    if (nearOverride) {
        if (orthographic) {
            const float farZ = static_cast<float>(Add(frustum[2], frustum[5]));
            const float sum = static_cast<float>(Add(*nearOverride, farZ));
            const float span = static_cast<float>(Add(farZ, -static_cast<double>(*nearOverride)));
            frustum[2] = static_cast<float>(Multiply(sum, 0.5));
            frustum[5] = static_cast<float>(Multiply(span, 0.5));
        } else frustum[2] = *nearOverride;
    }
    const float nearZ = orthographic
            ? static_cast<float>(Add(frustum[2], -static_cast<double>(frustum[5]))) : frustum[2];
    const float farZ = orthographic
            ? static_cast<float>(Add(frustum[2], frustum[5])) : frustum[5];
    const float scale = static_cast<float>(Divide(1.0, Add(farZ, -static_cast<double>(nearZ))));
    return {0.0f, 0.0f, scale, static_cast<float>(Multiply(scale, -static_cast<double>(nearZ)))};
}

// GPU_LoadCstFloats (009b8ca0), loads 0 and 9. LoadContext supplies the first
// four rows; GmVec4::SetLeftMult (009ab890) transforms the custom depth plane.
// Use the retained model-view and active projection, not a recomposed camera
// or a projection with depth/axis overrides applied for a second time.
inline std::array<std::array<float, 4>, 5> BuildNativeShadowCasterVertexConstants(
        const NativeVisualTransform::Pose &modelView,
        const NativeVisualTransform::Matrix &activeProjection,
        const std::array<float, 4> &cameraDepthPlane) {
    using namespace NativeFloat;
    const auto projected = NativeVisualTransform::Project(modelView, activeProjection);
    std::array<std::array<float, 4>, 5> result{};
    for (std::size_t row = 0; row < 4; ++row)
        for (std::size_t column = 0; column < 4; ++column)
            result[row][column] = projected[row * 4 + column];
    const auto &m = modelView;
    const auto &p = cameraDepthPlane;
    result[4] = {{
            static_cast<float>(Add(Add(Multiply(m[0], p[0]), Multiply(p[1], m[3])), Multiply(p[2], m[6]))),
            static_cast<float>(Add(Add(Multiply(m[4], p[1]), Multiply(m[1], p[0])), Multiply(m[7], p[2]))),
            static_cast<float>(Add(Add(Multiply(m[5], p[1]), Multiply(m[2], p[0])), Multiply(m[8], p[2]))),
            static_cast<float>(Add(Add(Add(Multiply(m[10], p[1]), Multiply(m[9], p[0])),
                                      Multiply(m[11], p[2])), p[3]))}};
    return result;
}

// GPU_LoadCstFloats (009b8ca0), load 125 / ShadowBiasConstSlope.
// The caller resolves viewport -> active shadow volume -> shadow group.
// A missing volume or group takes the fallback, not collection defaults.
inline std::array<float, 4> BuildNativeShadowCasterPixelConstants(
        const NativeDirectionalShadowBiasSettings *group = nullptr) {
    if (!group) return {1.0e-5f, 1.0f, 0.0f, 1.0f};
    // FLD/FST also quiets a signaling NaN in the otherwise unmodified bias.
    std::uint32_t bits;
    std::memcpy(&bits, &group->receiver, sizeof(bits));
    if ((bits & 0x7fffffffu) > 0x7f800000u) bits |= 0x00400000u;
    float receiver;
    std::memcpy(&receiver, &bits, sizeof(receiver));
    return {receiver,
            static_cast<float>(NativeFloat::Multiply(group->slope, 1.5)), 0.0f, 1.0f};
}

} // namespace foreverviewer
