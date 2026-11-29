#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace forevervalidator::config {

struct LightMapMood {
    float ambientRenderScale = 2.0f;
    float directionalRenderScale = 2.0f;
    float ambientMinimum = 0.35f;
    float ambientMaximum = 1.0f;
    float directionalScale = 1.0f;
};

bool DecodeLightMapMoodGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        LightMapMood *mood,
        std::string *error);

} // namespace forevervalidator::config
