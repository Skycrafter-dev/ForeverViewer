#pragma once

#include <array>

struct StaticSceneDirectionalLight {
    bool shadowFarPointEnabled = false;
    std::array<float, 3> shadowFarPoint{};
    // GxLight::Chunk 04001009: Intensity, ShadowIntensity and ShadowColor.
    // The car's projected sun shadow uses them (Bay's sun: 0.6).
    float intensity = 1.0f;
    float shadowIntensity = 1.0f;
    std::array<float, 3> shadowColor{1.0f, 1.0f, 1.0f};
};
