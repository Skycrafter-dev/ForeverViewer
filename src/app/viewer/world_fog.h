#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "engine/core/native_float.h"

namespace foreverviewer {

inline constexpr bool NativeWorldUsesVertexFog(std::uint32_t flags) {
    return ((flags >> 1u) & 3u) == 3u;
}

inline constexpr bool NativeWorldShaderFogEnabled(std::uint32_t requirementFlags) {
    // SetFogEnable (0086d070) and Undirty (00970d99) use bit 13 of +0x1c,
    // not the separate +0x20 shader/shadow-receiver flags word.
    return (requirementFlags & 0x2000u) != 0u;
}

inline std::array<float, 4> NativeWorldFogPlane(
        const std::array<float, 4> &viewDepthPlane,
        float start, float end) {
    using namespace NativeFloat;
    // FogCacheUpdateInternal (0097f320) keeps the x87 exponent through the
    // subtraction/division, then stores binary32. There is no range clamp.
    const float inverseRange = static_cast<float>(Divide(1.0,
            Add(end, -static_cast<double>(start))));
    // GPU_LoadCstFloats, load 137/138 (009bbd16), stores each component.
    return {static_cast<float>(Multiply(-inverseRange, viewDepthPlane[0])),
            static_cast<float>(Multiply(-inverseRange, viewDepthPlane[1])),
            static_cast<float>(Multiply(-inverseRange, viewDepthPlane[2])),
            static_cast<float>(Multiply(inverseRange,
                    Add(end, -static_cast<double>(viewDepthPlane[3]))))};
}

inline std::uint32_t NativeWorldFogPackedColor(const std::array<float, 3> &color) {
    const auto channel = [](float value) -> std::uint32_t {
        // GetDx9Color(GmVec3, 1), 009696b0: PC24 multiply, FISTP qword
        // with RC=truncate, then MOVZX of the low byte. Do not clamp.
        const double scaled = NativeFloat::Multiply(value, 255.0);
        if (!std::isfinite(scaled) || scaled < -9223372036854775808.0 ||
                scaled >= 9223372036854775808.0) return 0u;
        return static_cast<std::uint32_t>(static_cast<std::int64_t>(scaled)) & 0xffu;
    };
    return 0xff000000u | (channel(color[0]) << 16u) |
            (channel(color[1]) << 8u) | channel(color[2]);
}

inline std::array<float, 3> NativeWorldFogColor(const std::array<float, 3> &color) {
    const auto packed = NativeWorldFogPackedColor(color);
    // D3DRS_FOGCOLOR is an integer colour, not the original authored FLOAT3.
    return {static_cast<float>(NativeFloat::Divide((packed >> 16u) & 0xffu, 255.0)),
            static_cast<float>(NativeFloat::Divide((packed >> 8u) & 0xffu, 255.0)),
            static_cast<float>(NativeFloat::Divide(packed & 0xffu, 255.0))};
}

}  // namespace foreverviewer
