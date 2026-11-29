#include "format/effects/depth_of_field_gbx_reader.h"

#include <cmath>
#include <cstring>
#include <limits>

#include "format/archive/archive_binary.h"
#include "format/archive/tmnf_gbx_body_reader.h"

namespace forevervalidator::effects {
namespace {

using TmnfFormat::ArchiveBinary::ReadU32LE;

constexpr std::uint32_t DepthOfFieldClass = 0x0a077000u;
constexpr std::uint32_t SceneFxEnabledChunk = 0x0a072002u;
constexpr std::uint32_t DepthOfFieldV3Chunk = 0x0a077003u;
constexpr std::uint32_t DepthOfFieldShaderChunk = 0x0a077004u;
constexpr std::uint32_t Facade = 0xfacade01u;
constexpr std::size_t DepthOfFieldV3PayloadSize = 52u;

struct Cursor {
    const std::uint8_t *bytes = nullptr;
    std::size_t size = 0u;
    std::size_t offset = 0u;

    bool ReadU32(std::uint32_t *value) {
        if (value == nullptr || offset > size || size - offset < 4u) {
            return false;
        }
        *value = ReadU32LE(bytes + offset);
        offset += 4u;
        return true;
    }

    bool ReadF32(float *value) {
        std::uint32_t bits = 0u;
        if (value == nullptr || !ReadU32(&bits)) {
            return false;
        }
        std::memcpy(value, &bits, sizeof(*value));
        return std::isfinite(*value);
    }
};

void SetError(std::string *error, const char *message) {
    if (error != nullptr) {
        *error = message;
    }
}

} // namespace

bool DecodeDepthOfFieldGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        DepthOfFieldConfig *config,
        std::string *error) {
    if (bytes == nullptr || config == nullptr ||
        byteCount > std::numeric_limits<std::uint32_t>::max()) {
        SetError(error, "invalid depth-of-field GBX input");
        return false;
    }

    std::uint32_t classId = 0u;
    std::uint32_t bodyOffset = 0u;
    if (!GbxBodyOffsetReader::TryParse(
                bytes, static_cast<std::uint32_t>(byteCount),
                &classId, &bodyOffset) || classId != DepthOfFieldClass) {
        SetError(error, "GBX is not a CSceneFxDepthOfField asset");
        return false;
    }

    Cursor cursor{bytes, byteCount, bodyOffset};
    DepthOfFieldConfig decoded;
    std::uint32_t chunkId = 0u;
    std::uint32_t enabled = 0u;
    if (!cursor.ReadU32(&chunkId) || chunkId != SceneFxEnabledChunk ||
        !cursor.ReadU32(&enabled) || enabled > 1u) {
        SetError(error, "depth-of-field GBX is missing its SceneFx chunk");
        return false;
    }
    decoded.enabled = enabled != 0u;

    if (!cursor.ReadU32(&chunkId) || chunkId != DepthOfFieldV3Chunk ||
        cursor.offset > byteCount ||
        byteCount - cursor.offset < DepthOfFieldV3PayloadSize) {
        SetError(error, "depth-of-field GBX is missing its version 3 chunk");
        return false;
    }

    float maximumCircleOfConfusion = 0.0f;
    std::uint32_t horizontalPassCount = 0u;
    std::uint32_t horizontalSampleCount = 0u;
    std::uint32_t verticalPassCount = 0u;
    std::uint32_t verticalSampleCount = 0u;
    std::uint32_t useDiscSampling = 0u;
    float blurRadius = 0.0f;
    float nearLimitScale = 0.0f;
    std::uint32_t sampleCount = 0u;
    std::uint32_t sampleLayout = 0u;
    float blurScale = 0.0f;
    float nearBlurBalance = 0.0f;
    if (!cursor.ReadF32(&decoded.focusDistance) ||
        !cursor.ReadF32(&maximumCircleOfConfusion) ||
        !cursor.ReadU32(&horizontalPassCount) ||
        !cursor.ReadU32(&horizontalSampleCount) ||
        !cursor.ReadU32(&verticalPassCount) ||
        !cursor.ReadU32(&verticalSampleCount) ||
        !cursor.ReadF32(&nearBlurBalance) ||
        !cursor.ReadU32(&useDiscSampling) ||
        !cursor.ReadF32(&blurRadius) ||
        !cursor.ReadF32(&nearLimitScale) ||
        !cursor.ReadU32(&sampleCount) ||
        !cursor.ReadU32(&sampleLayout) ||
        !cursor.ReadF32(&blurScale)) {
        SetError(error, "depth-of-field GBX has a truncated version 3 chunk");
        return false;
    }

    if (decoded.focusDistance <= 0.0f ||
        maximumCircleOfConfusion < 0.0f ||
        nearBlurBalance < 0.0f ||
        useDiscSampling > 1u || blurRadius <= 0.0f ||
        nearLimitScale <= 0.0f || sampleCount == 0u ||
        sampleCount > 256u || horizontalPassCount > 64u ||
        horizontalSampleCount > 64u || verticalPassCount > 64u ||
        verticalSampleCount > 64u || sampleLayout > 64u ||
        blurScale <= 0.0f) {
        SetError(error, "depth-of-field GBX contains invalid effect values");
        return false;
    }
    decoded.maximumCircleOfConfusion = maximumCircleOfConfusion;
    decoded.blurRadius = blurRadius;
    decoded.sampleCount = sampleCount;
    decoded.useDiscSampling = useDiscSampling != 0u;

    std::uint32_t shaderReference = 0u;
    if (!cursor.ReadU32(&chunkId) || chunkId != DepthOfFieldShaderChunk ||
        !cursor.ReadU32(&shaderReference) || shaderReference == 0u ||
        !cursor.ReadU32(&chunkId) || chunkId != Facade ||
        cursor.offset != byteCount) {
        SetError(error, "depth-of-field GBX has an invalid shader reference");
        return false;
    }

    *config = decoded;
    return true;
}

} // namespace forevervalidator::effects
