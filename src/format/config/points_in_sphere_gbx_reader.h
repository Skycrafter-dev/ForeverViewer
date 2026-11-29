#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace forevervalidator::config {

struct PointsInSphereSampleSet {
    std::uint32_t requestedCount = 0u;
    std::uint32_t actualCount = 0u;
    std::uint32_t maximumCount = 0u;
    std::vector<std::array<float, 3u>> points;
};

// Mirrors CPlugPointsInSphereOpt::GetPointsInSphereCloseCount: select the
// closest archived pack whose count is divisible by countMultiple. Ties keep
// the lower count.
bool DecodePointsInSphereGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        std::uint32_t requestedCount,
        std::uint32_t countMultiple,
        PointsInSphereSampleSet *sampleSet,
        std::string *error = nullptr);

} // namespace forevervalidator::config
