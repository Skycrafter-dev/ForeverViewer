#pragma once

#include <cstdint>
#include <string>

#include "engine/core/gm_types.h"

enum class CPlugLightType : std::uint8_t {
    None,
    Ball,
    Spot,
    Frustum,
};

struct CPlugLightDefinition {
    CPlugLightType type = CPlugLightType::None;
    std::uint32_t gxClassId = 0u;
    std::uint32_t flags = 0u;
    std::uint32_t plugFlags = 0u;
    GmVec3 baseColor{1.0f, 1.0f, 1.0f};
    GmVec3 color{1.0f, 1.0f, 1.0f};
    GmVec3 specularColor{1.0f, 1.0f, 1.0f};
    GmVec3 shadowColor{1.0f, 1.0f, 1.0f};
    float radius = 0.0f;
    float specularRadius = 0.0f;
    float shadowRadius = 0.0f;
    float imageRadius = 0.0f;
    float interactionBoundsRadius = 0.0f;
    float innerAngleDegrees = 0.0f;
    float outerAngleDegrees = 0.0f;
    // The spot's shadow cone (GxLightSpot after the flare angle): the
    // projected shadows' selection and fade read it, not the light's.
    float shadowInnerAngleDegrees = 0.0f;
    float shadowOuterAngleDegrees = 0.0f;
    float falloff = 1.0f;
    float intensity = 1.0f;
    float diffuseMultiplier = 1.0f;
    float shadowIntensity = 1.0f;
    float flareIntensity = 1.0f;
    float flareSize = 0.0f;
    float flareZBias = 0.0f;
    float flareMaximumDistance = 0.0f;
    float flareFacingCosine = -1.0f;
    // GxLightSpot +0x9c: the flare angle in degrees (0 for other types).
    float flareAngleDegrees = 0.0f;
    bool frustumOrthographic = false;
    GmVec3 frustumCenter{};
    GmVec3 frustumHalfExtents{};
    std::uint32_t frustumFlags = 0u;
    std::string flareBitmapPath;
    std::string projectorBitmapPath;
    std::string plainPath;
    std::string selectedPath;
    std::uint32_t attenuationFlags = 0u;
    float attenuationLinear = 0.0f;
    float attenuationQuadratic = 0.0f;
    GmVec3 ambientColor{};

    bool IsValid() const {
        return type != CPlugLightType::None && radius > 0.0f;
    }
};
