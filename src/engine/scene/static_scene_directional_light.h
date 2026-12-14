#pragma once

#include <array>
#include <cstdint>

struct StaticSceneDirectionalLight {
    bool shadowFarPointEnabled = false;
    std::array<float, 3> shadowFarPoint{};
    // GxLight::Chunk 04001009: Intensity, ShadowIntensity and ShadowColor.
    // The car's projected sun shadow uses them (Bay's sun: 0.6).
    // LensFlareAdd draws the sun's flare from this light while its flags
    // have 0x10, fading to Intensity x FlareIntensity (Alpine, Rally and
    // Speed: 0.5).
    std::uint32_t flags = 0u;
    float intensity = 1.0f;
    float flareIntensity = 1.0f;
    float shadowIntensity = 1.0f;
    std::array<float, 3> shadowColor{1.0f, 1.0f, 1.0f};
};
