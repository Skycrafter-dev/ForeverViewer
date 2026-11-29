#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace forevervalidator::config {

struct DirectionalSceneLight {
    float halfAngleDegrees = 0.75f;
    float secondaryAngleDegrees = 0.0f;
};

bool DecodeDirectionalSceneLightGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        DirectionalSceneLight *light,
        std::string *error = nullptr);

} // namespace forevervalidator::config
