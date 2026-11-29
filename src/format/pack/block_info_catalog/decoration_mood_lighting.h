#pragma once

#include <array>
#include <cstddef>
#include <string>

#include "format/archive/archive_node_reference.h"

struct DecorationMoodLighting {
    float solarInclinationDegrees = 48.0f;
    float remappedTime = 0.5f;
};

struct DecorationMoodDirectionalState {
    float direction[3]{0.0f, 1.0f, 0.0f};
    float imageSampleU = 0.5f;
    float initialFlareParameter = 0.0f;
    unsigned int phase = 0u;
};

struct DecorationMoodSkinRemap {
    ArchiveNodeReference skinReference = ArchiveNodeReference::Invalid();
    std::string replacementFolder;
};

struct DecorationWeatherFog {
    float color[3]{0.0f, 0.0f, 0.0f};
    float start = 0.0f;
    float end = 0.0f;
    float density = 1.0f;
    unsigned int flags = 0u;
};

struct DecorationWeatherFogCycle {
    DecorationWeatherFog night;
    DecorationWeatherFog day;
};

bool DecodeDecorationMoodLightingGbx(
        const unsigned char *bytes,
        std::size_t byteCount,
        DecorationMoodLighting *out);

bool DecodeDecorationMoodSkinRemapGbx(
        const unsigned char *bytes,
        std::size_t byteCount,
        DecorationMoodSkinRemap *out);

bool ComputeDecorationMoodDirectionalState(
        const DecorationMoodLighting &lighting,
        DecorationMoodDirectionalState *out);

bool DecorationMoodDirectionalLightCastsShadows(
        const std::array<float, 3> &sun,
        const std::array<float, 3> &moon);

bool DecodeDecorationWeatherFogGbx(
        const unsigned char *bytes,
        std::size_t byteCount,
        DecorationWeatherFogCycle *out);

bool ComputeDecorationWeatherFog(
        const DecorationWeatherFogCycle &cycle,
        float imageSampleU,
        DecorationWeatherFog *out);
