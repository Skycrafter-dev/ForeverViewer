#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace forevervalidator::effects {

struct DepthOfFieldConfig {
    bool enabled = true;
    float focusDistance = 10.0f;
    float focalBlur = 3.0f;
    float blurRadius = 2.0f;
    float maximumCircleOfConfusion = 0.5f;
    float effectIntensity = 1.0f;
    std::uint32_t sampleCount = 11u;
    bool useDiscSampling = true;
};

bool DecodeDepthOfFieldGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        DepthOfFieldConfig *config,
        std::string *error);

} // namespace forevervalidator::effects
