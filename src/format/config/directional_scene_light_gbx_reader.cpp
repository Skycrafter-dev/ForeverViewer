#include "format/config/directional_scene_light_gbx_reader.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

#include "format/archive/archive_binary.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/compression/lzo1x.h"

namespace forevervalidator::config {
namespace {

using TmnfFormat::ArchiveBinary::ReadU32LE;

constexpr std::uint32_t AngularLimitsChunk = 0x04007005u;
constexpr std::size_t MaximumBodyBytes = 1024u * 1024u;

void SetError(std::string *error, const char *message) {
    if (error != nullptr) *error = message;
}

bool ReadFiniteFloat(const std::uint8_t *bytes, float *value) {
    const std::uint32_t bits = ReadU32LE(bytes);
    std::memcpy(value, &bits, sizeof(*value));
    return std::isfinite(*value);
}

} // namespace

bool DecodeDirectionalSceneLightGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        DirectionalSceneLight *light,
        std::string *error) {
    if (bytes == nullptr || light == nullptr ||
        byteCount > std::numeric_limits<std::uint32_t>::max()) {
        SetError(error, "invalid directional scene-light GBX input");
        return false;
    }

    std::uint32_t classId = 0u;
    GbxBodyReferenceTable references;
    if (!GbxBodyOffsetReader::TryParseWithReferences(
                bytes, static_cast<std::uint32_t>(byteCount),
                &classId, &references) ||
        classId != TMNF_CLASS_CSceneLight || references.bodyOffset > byteCount) {
        SetError(error, "GBX is not a CSceneLight asset");
        return false;
    }

    const std::uint8_t *body = nullptr;
    std::size_t bodySize = 0u;
    std::vector<std::uint8_t> decompressed;
    if (byteCount < 8u) {
        SetError(error, "directional scene-light GBX header is truncated");
        return false;
    }
    if (bytes[7] == 'U') {
        body = bytes + references.bodyOffset;
        bodySize = byteCount - references.bodyOffset;
    } else if (bytes[7] == 'C') {
        if (byteCount - references.bodyOffset < 8u) {
            SetError(error, "compressed directional scene-light body is truncated");
            return false;
        }
        const std::uint32_t unpacked = ReadU32LE(bytes + references.bodyOffset);
        const std::uint32_t packed = ReadU32LE(bytes + references.bodyOffset + 4u);
        const std::size_t packedOffset = references.bodyOffset + 8u;
        if (unpacked == 0u || unpacked > MaximumBodyBytes || packed == 0u ||
            packed > byteCount - packedOffset ||
            packedOffset + packed != byteCount) {
            SetError(error, "compressed directional scene-light sizes are invalid");
            return false;
        }
        decompressed.resize(unpacked);
        std::size_t produced = decompressed.size();
        if (lzo1x_decompress_safe(
                    bytes + packedOffset, packed, decompressed.data(),
                    &produced) != LZO_E_OK || produced != decompressed.size()) {
            SetError(error, "directional scene-light body decompression failed");
            return false;
        }
        body = decompressed.data();
        bodySize = decompressed.size();
    } else {
        SetError(error, "directional scene-light GBX body encoding is unsupported");
        return false;
    }

    std::size_t angularOffset = bodySize;
    for (std::size_t offset = 0u; offset + 12u <= bodySize; ++offset) {
        if (ReadU32LE(body + offset) != AngularLimitsChunk) continue;
        if (angularOffset != bodySize) {
            SetError(error, "directional scene-light has duplicate angular chunks");
            return false;
        }
        angularOffset = offset;
    }
    DirectionalSceneLight decoded;
    if (angularOffset == bodySize ||
        !ReadFiniteFloat(body + angularOffset + 4u,
                         &decoded.halfAngleDegrees) ||
        !ReadFiniteFloat(body + angularOffset + 8u,
                         &decoded.secondaryAngleDegrees) ||
        decoded.halfAngleDegrees < 0.0f || decoded.halfAngleDegrees > 180.0f ||
        decoded.secondaryAngleDegrees < 0.0f ||
        decoded.secondaryAngleDegrees > 180.0f) {
        SetError(error, "directional scene-light angular chunk is invalid");
        return false;
    }
    *light = decoded;
    return true;
}

} // namespace forevervalidator::config
