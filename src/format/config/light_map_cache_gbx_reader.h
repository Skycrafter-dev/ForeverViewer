#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace forevervalidator::config {

struct LightMapCacheMetadata {
    std::string challengeId;
    std::string mood;
    std::uint32_t columnCount = 0u;
    std::uint32_t rowCount = 0u;
    std::uint32_t ordinaryBlockCount = 0u;
    std::uint32_t packedGeometryWidth = 0u;
    std::uint32_t packedGeometryHeight = 0u;
    bool ambientDirectionalAsRedGreen = false;
    std::uint32_t ambientSampleCount = 0u;
    std::uint32_t directionalSampleCount = 0u;
    std::uint32_t pointLightSampleCount = 0u;
    float ambientOcclusionPower = 0.0f;
    float directionalOcclusionPower = 0.0f;
    std::uint32_t atlasSize = 0u;
};

bool DecodeLightMapCacheGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        LightMapCacheMetadata *metadata,
        std::string *error);

} // namespace forevervalidator::config
