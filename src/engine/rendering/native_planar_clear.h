#pragma once

#include "engine/core/engine_types.h"
#include "engine/core/native_float.h"

#include <array>
#include <cmath>
#include <cstring>

namespace NativePlanarClear {

struct Fog {
    std::array<float, 3> color{};
    float start = 0.0f;
    float end = 0.0f;
    u32 flags = 0u;
};

struct Context {
    Fog fog;
    float cameraHeight = 0.0f;
    float waterHeight = 0.0f;
    float imageSampleU = 0.0f;
    u32 renderQuality = 3u;
    u32 stencilBits = 0u;
};

struct State {
    Fog fog;
    u32 clearMask = 1u;
    u32 clearColor = 0u;
};

inline float LoadFloat(float value) {
    // An x87 load quiets signaling NaNs without changing their payload.
    u32 bits;
    std::memcpy(&bits, &value, sizeof bits);
    if ((bits & 0x7f800000u) == 0x7f800000u && (bits & 0x007fffffu) != 0u)
        bits |= 0x00400000u;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

inline float SelectQuietNaN(float first, float second) {
    u32 a, b;
    std::memcpy(&a, &first, sizeof a);
    std::memcpy(&b, &second, sizeof b);
    // Unlike SSE, x87 selects the larger significand; equal payloads prefer
    // the positive NaN. Both operands have already passed through FLD.
    const u32 magnitudeA = a & 0x7fffffffu, magnitudeB = b & 0x7fffffffu;
    return magnitudeA > magnitudeB || (magnitudeA == magnitudeB && a < b) ? first : second;
}

inline float HeightDifference(float camera, float water) {
    // 009926ae uses FLD camera; FSUB memory-water. A memory SNaN does not
    // replace an already quiet register NaN, and subtraction does not negate
    // a NaN's sign as an add-of-negation implementation would.
    if (std::isnan(camera)) {
        u32 bits;
        std::memcpy(&bits, &water, sizeof bits);
        if (std::isnan(water) && (bits & 0x00400000u) != 0u)
            return SelectQuietNaN(LoadFloat(camera), water);
        return LoadFloat(camera);
    }
    if (std::isnan(water)) return LoadFloat(water);
    return static_cast<float>(NativeFloat::RoundMantissa(
            static_cast<double>(camera) - static_cast<double>(water)));
}

inline float FogEnd(float distance, float height) {
    // 009926da..009926ef loads both operands before FADDP.
    if (std::isnan(distance) && std::isnan(height))
        return SelectQuietNaN(LoadFloat(distance), LoadFloat(height));
    if (std::isnan(distance)) return LoadFloat(distance);
    if (std::isnan(height)) return LoadFloat(height);
    return static_cast<float>(NativeFloat::Add(distance, height));
}

inline u32 PackColor(const std::array<float, 3> &rgb, float alpha = 1.0f) {
    const auto byte = [](float value) -> u32 {
        // GxBGRAColor::Set (005607b0): PC24 multiply, truncating FISTP
        // dword, then the low byte. This operation does not saturate.
        const double scaled = NativeFloat::Multiply(value, 255.0);
        if (!std::isfinite(scaled) || scaled < -2147483648.0 ||
                scaled >= 2147483648.0) return 0u;
        return static_cast<u32>(static_cast<std::int32_t>(scaled)) & 255u;
    };
    return (byte(alpha) << 24u) | (byte(rgb[0]) << 16u) |
            (byte(rgb[1]) << 8u) | byte(rgb[2]);
}

inline std::array<float, 3> UnpackFogColor(u32 color) {
    // TexRender_Water_PlaneR multiplies by a binary32 reciprocal. Replacing
    // this with division changes the fog state handed to the capture.
    constexpr float inverse = 0x1.010102p-8f;
    return {static_cast<float>(NativeFloat::Multiply((color >> 16u) & 255u, inverse)),
            static_cast<float>(NativeFloat::Multiply((color >> 8u) & 255u, inverse)),
            static_cast<float>(NativeFloat::Multiply(color & 255u, inverse))};
}

} // namespace NativePlanarClear
