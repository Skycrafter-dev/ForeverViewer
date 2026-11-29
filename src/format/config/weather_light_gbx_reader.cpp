#include "format/config/weather_light_gbx_reader.h"

#include <limits>
#include <set>
#include <utility>
#include <vector>

#include "format/archive/archive_binary.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/compression/lzo1x.h"
#include "format/pack/block_info_catalog/blockinfo_archive_stream.h"

namespace forevervalidator::config {
namespace {
constexpr std::uint32_t ManagerClass = 0x08053000u;
constexpr std::uint32_t WeatherClass = 0x05034000u;
constexpr std::uint32_t CloudClass = 0x0503a000u;
constexpr std::uint32_t EndNode = 0xfacade01u;
constexpr std::uint32_t MaximumBodyBytes = 1024u * 1024u;
constexpr std::uint32_t MaximumElements = 4096u;

struct Decoder {
    BlockInfoSizeParseStream stream{};
    const GbxBodyReferenceTable &references;
    std::string_view sourcePath;
    std::set<std::uint32_t> nodes;
    WeatherLightImages images;
    bool hasLights = false;

    bool Image(std::string *path) {
        std::uint32_t node;
        if (!stream.ReadU32(&node)) return false;
        path->clear();
        if (node == UINT32_MAX) return true;
        for (const auto &reference : references.externalReferences) {
            if (reference.nodeIndex == node)
                return references.ResolvePlainPathForReference(
                        sourcePath, reference, path) != 0;
        }
        return false;
    }

    bool Fids(std::uint32_t count) {
        std::string ignored;
        for (std::uint32_t i = 0; i < count; ++i) if (!Image(&ignored)) return false;
        return true;
    }

    bool Node(std::uint32_t requiredClass = 0u) {
        std::uint32_t node;
        if (!stream.ReadU32(&node)) return false;
        if (node == UINT32_MAX || references.IsExternalNode(node))
            return requiredClass == 0u;
        if (node >= references.nodeCount || node == 0u) return false;
        if (!nodes.insert(node).second) return requiredClass == 0u;
        if (nodes.size() > 32u) return false;
        std::uint32_t nodeClass;
        if (!stream.ReadU32(&nodeClass) ||
                (requiredClass != 0u && nodeClass != requiredClass)) return false;
        if (nodeClass == WeatherClass && requiredClass == WeatherClass) return Weather();
        if (nodeClass == CloudClass) return Clouds();
        return false;
    }

    bool Clouds() {
        // CFuncClouds::Chunk: counted pairs, center, then the root's FID
        // array, heights, image references, flags and optional speed.
        std::uint32_t chunk;
        while (stream.ReadU32(&chunk)) {
            if (chunk == EndNode) return true;
            if (chunk == CloudClass + 2u) {
                std::uint32_t count;
                if (!stream.ReadU32(&count) || count > MaximumElements ||
                        !stream.Skip(count * 8u)) return false;
            } else if (chunk == CloudClass + 3u) {
                if (!stream.Skip(12u)) return false;
            } else if (chunk == CloudClass || chunk == CloudClass + 1u ||
                       chunk == CloudClass + 4u) {
                std::uint32_t count;
                if (!stream.ReadU32(&count) || count > MaximumElements) return false;
                if (!Fids(count) || !stream.Skip(8u) || !Fids(2u) ||
                        !stream.Skip(chunk == CloudClass ? 4u : 8u)) return false;
            } else return false;
        }
        return false;
    }

    bool Weather() {
        // CFuncWeather::Chunk (0058a2a0). Walk the archive in order; a light
        // chunk's byte pattern inside another payload is not a reference.
        std::uint32_t chunk;
        while (stream.ReadU32(&chunk)) {
            switch (chunk) {
                case EndNode: return hasLights;
                case WeatherClass + 7u: break;
                case WeatherClass + 6u:
                    if (!stream.Skip(48u)) return false;
                    break;
                case WeatherClass + 0x0du:
                    if (!stream.Skip(72u)) return false;
                    break;
                case WeatherClass + 0x0bu:
                    if (!Fids(6u)) return false;
                    break;
                case WeatherClass + 0x0eu:
                    if (!stream.Skip(56u) || !stream.SkipCMwId() ||
                            !Image(&images.ambient) || !Image(&images.sun) ||
                            !Image(&images.moon) || !Image(&images.sunFlare) ||
                            !Image(&images.moonSprite) ||
                            !stream.ReadF32(&images.sunHalfAngle) ||
                            !stream.ReadF32(&images.moonHalfAngle) ||
                            !stream.Skip(16u) || !Fids(2u)) return false;
                    hasLights = true;
                    break;
                case WeatherClass + 0x0fu:
                    // CSysFidNodRef at weather +0x84, later sampled by
                    // UpdateAsync into GxLightDirectional's +0x80 RGB.
                    if (!Image(&images.doubleSided)) return false;
                    break;
                case WeatherClass + 0x11u:
                case WeatherClass + 0x13u:
                case WeatherClass + 0x14u:
                    if (!Fids(1u)) return false;
                    break;
                case WeatherClass + 0x16u:
                case WeatherClass + 0x17u:
                    if (!Node()) return false;
                    break;
                default: return false;
            }
        }
        return false;
    }

    bool Manager() {
        std::uint32_t chunk;
        bool hasWeather = false;
        while (stream.ReadU32(&chunk)) {
            if (chunk == EndNode) return hasWeather && stream.offset == stream.byteCount;
            if (hasWeather || (chunk != ManagerClass && chunk != ManagerClass + 1u)) return false;
            std::uint32_t version, count;
            if (!stream.ReadU32(&version) || version != 10u ||
                    !stream.ReadU32(&count) || count != 1u ||
                    !Node(WeatherClass)) return false;
            if (chunk == ManagerClass + 1u && !Node()) return false;
            hasWeather = true;
        }
        return false;
    }
};
} // namespace

bool DecodeWeatherLightImagesGbx(
        const std::uint8_t *bytes, std::size_t byteCount,
        std::string_view sourcePath, WeatherLightImages *out) {
    if (bytes == nullptr || out == nullptr || byteCount < 9u ||
            byteCount > std::numeric_limits<std::uint32_t>::max()) return false;
    GbxBodyReferenceTable references;
    std::uint32_t rootClass;
    if (!GbxBodyOffsetReader::TryParseWithReferences(
                bytes, static_cast<std::uint32_t>(byteCount), &rootClass, &references) ||
            rootClass != ManagerClass || references.bodyOffset > byteCount) return false;
    const auto *body = bytes + references.bodyOffset;
    std::size_t size = byteCount - references.bodyOffset;
    std::vector<std::uint8_t> storage;
    if (bytes[7] == 'C') {
        if (size < 8u) return false;
        const auto unpacked = TmnfFormat::ArchiveBinary::ReadU32LE(body);
        const auto packed = TmnfFormat::ArchiveBinary::ReadU32LE(body + 4u);
        if (unpacked == 0u || unpacked > MaximumBodyBytes || packed != size - 8u) return false;
        storage.resize(unpacked);
        std::size_t actual = unpacked;
        if (lzo1x_decompress_safe(body + 8u, packed, storage.data(), &actual) != LZO_E_OK ||
                actual != unpacked) return false;
        body = storage.data(); size = storage.size();
    } else if (bytes[7] != 'U' || size > MaximumBodyBytes) return false;
    Decoder decoder{{}, references, sourcePath, {}, {}, false};
    decoder.stream.bytes = body;
    decoder.stream.byteCount = static_cast<std::uint32_t>(size);
    if (!decoder.Manager()) return false;
    *out = std::move(decoder.images);
    return true;
}
} // namespace forevervalidator::config
