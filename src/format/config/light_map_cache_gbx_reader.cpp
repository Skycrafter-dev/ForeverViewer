#include "format/config/light_map_cache_gbx_reader.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

#include "format/archive/archive_binary.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/compression/lzo1x.h"

namespace forevervalidator::config {
namespace {

using TmnfFormat::ArchiveBinary::ReadU32LE;

constexpr std::uint32_t LightMapCacheClass = 0x06022000u;
constexpr std::uint32_t LightMapCacheV3Chunk = 0x06022007u;
constexpr std::uint32_t InlineIdString = 0x80000000u;
constexpr std::uint32_t Facade = 0xfacade01u;
constexpr std::size_t MaximumBodyBytes = 1024u * 1024u;
constexpr std::size_t MaximumStringBytes = 4096u;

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

    bool ReadString(std::string *value) {
        std::uint32_t count = 0u;
        if (value == nullptr || !ReadU32(&count) ||
            count > MaximumStringBytes || count > size - offset) {
            return false;
        }
        value->assign(reinterpret_cast<const char *>(bytes + offset), count);
        offset += count;
        return true;
    }
};

void SetError(std::string *error, const char *message) {
    if (error != nullptr) {
        *error = message;
    }
}

} // namespace

bool DecodeLightMapCacheGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        LightMapCacheMetadata *metadata,
        std::string *error) {
    if (bytes == nullptr || metadata == nullptr ||
        byteCount > std::numeric_limits<std::uint32_t>::max()) {
        SetError(error, "invalid light-map cache GBX input");
        return false;
    }

    std::uint32_t classId = 0u;
    GbxBodyReferenceTable references;
    if (!GbxBodyOffsetReader::TryParseWithReferences(
                bytes, static_cast<std::uint32_t>(byteCount),
                &classId, &references) || classId != LightMapCacheClass ||
        references.bodyOffset > byteCount ||
        byteCount - references.bodyOffset < 8u) {
        SetError(error, "GBX is not a CHmsPackLightMapCache asset");
        return false;
    }

    const std::uint32_t uncompressedSize =
            ReadU32LE(bytes + references.bodyOffset);
    const std::uint32_t compressedSize =
            ReadU32LE(bytes + references.bodyOffset + 4u);
    const std::size_t compressedOffset = references.bodyOffset + 8u;
    if (uncompressedSize == 0u || uncompressedSize > MaximumBodyBytes ||
        compressedSize > byteCount - compressedOffset ||
        compressedOffset + compressedSize != byteCount) {
        SetError(error, "light-map cache GBX has invalid body sizes");
        return false;
    }
    std::vector<std::uint8_t> body(uncompressedSize);
    std::size_t outputSize = body.size();
    if (lzo1x_decompress_safe(
                bytes + compressedOffset, compressedSize,
                body.data(), &outputSize) != LZO_E_OK ||
        outputSize != body.size()) {
        SetError(error, "light-map cache GBX body decompression failed");
        return false;
    }

    Cursor cursor{body.data(), body.size(), 0u};
    LightMapCacheMetadata decoded;
    std::uint32_t chunk = 0u;
    std::uint32_t version = 0u;
    std::uint32_t idEncoding = 0u;
    float archivedScale = 0.0f;
    std::uint32_t enabled = 0u;
    std::uint32_t packedMasks = 0u;
    std::uint32_t imageCount = 0u;
    if (!cursor.ReadU32(&chunk) || chunk != LightMapCacheV3Chunk ||
        !cursor.ReadU32(&version) || version != 3u ||
        !cursor.ReadU32(&idEncoding) || idEncoding != InlineIdString ||
        !cursor.ReadString(&decoded.challengeId) ||
        !cursor.ReadF32(&archivedScale) || archivedScale <= 0.0f ||
        !cursor.ReadString(&decoded.mood) ||
        !cursor.ReadU32(&enabled) || enabled > 1u ||
        !cursor.ReadU32(&decoded.columnCount) ||
        !cursor.ReadU32(&decoded.rowCount) ||
        !cursor.ReadU32(&decoded.ordinaryBlockCount) ||
        !cursor.ReadU32(&decoded.packedGeometryWidth) ||
        !cursor.ReadU32(&decoded.packedGeometryHeight) ||
        !cursor.ReadU32(&packedMasks) || packedMasks > 1u ||
        !cursor.ReadU32(&decoded.ambientSampleCount) ||
        !cursor.ReadU32(&decoded.directionalSampleCount) ||
        !cursor.ReadU32(&decoded.pointLightSampleCount) ||
        !cursor.ReadF32(&decoded.ambientOcclusionPower) ||
        !cursor.ReadF32(&decoded.directionalOcclusionPower) ||
        !cursor.ReadU32(&imageCount) || imageCount == 0u ||
        !cursor.ReadU32(&version) || version == 0u ||
        !cursor.ReadU32(&decoded.atlasSize) || decoded.atlasSize == 0u ||
        !cursor.ReadU32(&chunk) || chunk != Facade ||
        cursor.offset != body.size() || decoded.columnCount == 0u ||
        decoded.rowCount == 0u) {
        SetError(error, "light-map cache GBX has an invalid version 3 chunk");
        return false;
    }

    decoded.ambientDirectionalAsRedGreen = packedMasks != 0u;

    *metadata = std::move(decoded);
    return true;
}

} // namespace forevervalidator::config
