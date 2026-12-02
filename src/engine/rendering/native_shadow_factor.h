#pragma once

#include <cstdint>

#include "engine/core/gm_types.h"

inline constexpr bool NativeWorldShadowMapsEnabled(std::uint32_t shadowQuality) {
    // InitShadows_Default enables group 1 at High; both depth/float target
    // capability checks independently enforce the same quality threshold.
    return shadowQuality >= 3u && shadowQuality <= 5u;
}

inline constexpr bool NativeLightIsShadowGenerator(std::uint32_t flags) {
    return (flags & 4u) != 0u;
}

struct NativeShadowLightSample {
    GmVec3 position{};
    GmVec3 direction{};
    GmVec3 color{1.0f, 1.0f, 1.0f};
    GmVec3 shadowColor{1.0f, 1.0f, 1.0f};
    float radius = 0.0f;
    float innerCosine = 1.0f;
    float outerCosine = -1.0f;
    float intensity = 1.0f;
    float shadowIntensity = 1.0f;
    bool spot = false;
};

// The caster's shadow strength (CHmsItemShadow +0x14): for the car, the
// decoration mood's +0x3c (Coast Sunset 0.49, Bay Sunset 0.5, Night 0.404).

GmVec3 ComputeNativePositionalShadowFactor(
        const NativeShadowLightSample &light,
        const GmVec3 &casterCenter,
        float casterShadowMultiplier);

// 009ad7e0 for a directional light: no distance or cone term. The color is
// the light's runtime RGB (the sampled weather image times Intensity).
GmVec3 ComputeNativeDirectionalShadowFactor(
        const GmVec3 &lightColor, float shadowIntensity,
        const GmVec3 &shadowColor, float casterShadowMultiplier);
