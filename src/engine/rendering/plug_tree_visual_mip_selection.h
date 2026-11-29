#pragma once

#include <cstdint>
#include <vector>

#include "engine/core/gm_types.h"

float PackedPlugTreeVisualMipMinimumDepth(
        const GmVec3 &center,
        const GmVec3 &halfExtents,
        const GmVec4 &nearPlane);

std::uint32_t SelectPlugTreeVisualMipLevel(
        const std::vector<float> &levelFarDistances,
        float minimumDepth,
        float scaleZ = 1.0f,
        float frustumHalfHeight = 1.0f);

float PlugTreeVisualMipAlpha(float scaledDepth, float firstFarDistance);
