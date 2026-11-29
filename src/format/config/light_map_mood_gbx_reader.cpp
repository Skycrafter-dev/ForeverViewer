#include "format/config/light_map_mood_gbx_reader.h"

#include <cmath>
#include <cstring>
#include <limits>

#include "format/archive/archive_binary.h"
#include "format/archive/tmnf_gbx_body_reader.h"

namespace forevervalidator::config {
namespace {

constexpr std::uint32_t LightMapMoodClass = 0x06023000u;
constexpr std::uint32_t Facade = 0xfacade01u;

void SetError(std::string *error, const char *message) {
    if (error != nullptr) *error = message;
}

bool ReadFloat(const std::uint8_t *bytes, std::size_t size,
               std::size_t *offset, float *value) {
    if (*offset > size || size - *offset < 4u) return false;
    const std::uint32_t bits =
            TmnfFormat::ArchiveBinary::ReadU32LE(bytes + *offset);
    *offset += 4u;
    std::memcpy(value, &bits, sizeof(*value));
    return std::isfinite(*value);
}

} // namespace

bool DecodeLightMapMoodGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        LightMapMood *mood,
        std::string *error) {
    if (bytes == nullptr || mood == nullptr ||
        byteCount > std::numeric_limits<std::uint32_t>::max()) {
        SetError(error, "invalid light-map mood GBX input");
        return false;
    }
    std::uint32_t classId = 0u;
    std::uint32_t bodyOffset = 0u;
    if (!GbxBodyOffsetReader::TryParse(
                bytes, static_cast<std::uint32_t>(byteCount),
                &classId, &bodyOffset) ||
        classId != LightMapMoodClass || bodyOffset > byteCount ||
        byteCount - bodyOffset != 28u ||
        TmnfFormat::ArchiveBinary::ReadU32LE(bytes + bodyOffset) !=
                LightMapMoodClass) {
        SetError(error, "GBX is not a CHmsPackLightMapMood asset");
        return false;
    }
    std::size_t offset = bodyOffset + 4u;
    LightMapMood decoded;
    if (!ReadFloat(bytes, byteCount, &offset, &decoded.ambientRenderScale) ||
        !ReadFloat(bytes, byteCount, &offset,
                   &decoded.directionalRenderScale) ||
        !ReadFloat(bytes, byteCount, &offset, &decoded.ambientMinimum) ||
        !ReadFloat(bytes, byteCount, &offset, &decoded.ambientMaximum) ||
        !ReadFloat(bytes, byteCount, &offset, &decoded.directionalScale) ||
        offset + 4u != byteCount ||
        TmnfFormat::ArchiveBinary::ReadU32LE(bytes + offset) != Facade ||
        decoded.ambientMinimum > decoded.ambientMaximum) {
        SetError(error, "light-map mood GBX has an invalid chunk");
        return false;
    }
    *mood = decoded;
    return true;
}

} // namespace forevervalidator::config
