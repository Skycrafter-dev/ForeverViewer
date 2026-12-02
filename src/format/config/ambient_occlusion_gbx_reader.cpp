#include "format/config/ambient_occlusion_gbx_reader.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "format/archive/archive_binary.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/tmnf_archive_ids.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/compression/lzo1x.h"

namespace forevervalidator::config {
namespace {

using TmnfFormat::ArchiveBinary::ReadU32LE;
constexpr std::size_t MaximumBodyBytes = 1024u * 1024u;

struct Reader {
    const std::uint8_t *bytes = nullptr;
    std::size_t size = 0u;
    std::size_t offset = 0u;
    std::vector<std::uint8_t> storage;
    GbxBodyReferenceTable references;

    bool Open(const std::uint8_t *data, std::size_t count,
              std::uint32_t expectedClass) {
        if (data == nullptr || count < 9u ||
            count > std::numeric_limits<std::uint32_t>::max()) return false;
        std::uint32_t rootClass = 0u;
        if (!GbxBodyOffsetReader::TryParseWithReferences(
                    data, static_cast<std::uint32_t>(count), &rootClass,
                    &references) || rootClass != expectedClass ||
            references.bodyOffset > count) return false;
        bytes = data + references.bodyOffset;
        size = count - references.bodyOffset;
        if (data[7] == 'C') {
            if (size < 8u) return false;
            const auto unpacked = ReadU32LE(bytes);
            const auto packed = ReadU32LE(bytes + 4u);
            if (unpacked == 0u || unpacked > MaximumBodyBytes || packed == 0u ||
                packed != size - 8u) return false;
            storage.resize(unpacked);
            std::size_t produced = storage.size();
            if (lzo1x_decompress_safe(bytes + 8u, packed, storage.data(), &produced) !=
                        LZO_E_OK || produced != storage.size()) return false;
            bytes = storage.data();
            size = storage.size();
        } else if (data[7] != 'U' || size > MaximumBodyBytes) {
            return false;
        }
        return true;
    }

    bool Skip(std::size_t count) {
        if (count > size - offset) return false;
        offset += count;
        return true;
    }

    bool Natural(std::uint32_t *out) {
        if (size - offset < 4u) return false;
        *out = ReadU32LE(bytes + offset);
        offset += 4u;
        return true;
    }

    bool Real(float *out) {
        std::uint32_t bits = 0u;
        if (!Natural(&bits)) return false;
        std::memcpy(out, &bits, sizeof(bits));
        return std::isfinite(*out);
    }

    bool StringSkip() {
        std::uint32_t length = 0u;
        return Natural(&length) && Skip(length);
    }

    bool ExternalOrNullNodeSkip() {
        std::uint32_t node = 0u;
        return Natural(&node) &&
                (node == UINT32_MAX || references.IsExternalNode(node));
    }

    bool ReferencePath(std::uint32_t node, std::string_view logicalPath,
                       std::string *out) const {
        out->clear();
        if (node == UINT32_MAX) return true;
        for (const auto &reference : references.externalReferences) {
            if (reference.nodeIndex != node) continue;
            // useFile selects FID versus loaded-node ownership, not path presence.
            return !reference.IsResource() &&
                    references.ResolvePlainPathForReference(
                            logicalPath, reference, out);
        }
        return false;
    }
};

bool ReadAmbientBody(Reader &reader, AmbientOcclusionSettings *out) {
    AmbientOcclusionSettings result;
    for (;;) {
        std::uint32_t chunk = 0u;
        if (!reader.Natural(&chunk)) return false;
        if (chunk == CMwNodArchiveFacadeSentinel) {
            *out = result;
            return true;
        }
        if (chunk != TMNF_CLASS_CHmsAmbientOcc ||
            !reader.Real(&result.radius) || !reader.Real(&result.power) ||
            !reader.Natural(&result.blurTapCount)) return false;
        for (auto &channel : result.midGray) {
            if (!reader.Real(&channel)) return false;
        }
    }
}

} // namespace

bool DecodeAmbientOcclusionGbx(
        const std::uint8_t *bytes, std::size_t byteCount,
        AmbientOcclusionSettings *out) {
    if (out == nullptr) return false;
    Reader reader;
    AmbientOcclusionSettings result;
    if (!reader.Open(bytes, byteCount, TMNF_CLASS_CHmsAmbientOcc) ||
        !ReadAmbientBody(reader, &result) || reader.offset != reader.size) return false;
    *out = result;
    return true;
}

bool DecodeDecorationMoodAmbientSettingsGbx(
        const std::uint8_t *bytes, std::size_t byteCount,
        std::string_view logicalPath, DecorationMoodAmbientSettings *out) {
    if (out == nullptr) return false;
    Reader reader;
    if (!reader.Open(bytes, byteCount, TMNF_CLASS_CGameCtnDecorationMood)) return false;
    DecorationMoodAmbientSettings result;
    std::unordered_map<std::uint32_t, AmbientOcclusionSettings> inlineNodes;
    for (;;) {
        std::uint32_t chunk = 0u;
        if (!reader.Natural(&chunk)) return false;
        switch (chunk) {
        case CMwNodArchiveFacadeSentinel:
            if (reader.offset != reader.size) return false;
            *out = std::move(result);
            return true;
        case 0x0303a000u:
            if (!reader.Skip(20u)) return false;
            break;
        case 0x0303a002u: {
            // ShadowCountCarHuman, ShadowCountCarOpponent, ShadowCarIntensity,
            // ShadowScene, BackgroundIsLocallyLighted.
            std::uint32_t count = 0u, strengthBits = 0u, lightOutside = 0u;
            if (!reader.Natural(&count) || !reader.Skip(4u) || !reader.Natural(&strengthBits) ||
                    !reader.Skip(4u) || !reader.Natural(&lightOutside)) return false;
            result.vehicleShadowCount = count;
            std::memcpy(&result.vehicleShadowStrength, &strengthBits, sizeof(float));
            result.lightOutsideVpacker = lightOutside != 0u;
            break;
        }
        case 0x0303a001u:
            if (!reader.Skip(4u) || !reader.ExternalOrNullNodeSkip() ||
                !reader.StringSkip()) return false;
            break;
        case 0x0303a003u:
            if (!reader.Skip(4u)) return false;
            break;
        case 0x0303a004u: {
            std::uint32_t node = 0u;
            if (!reader.Natural(&node) ||
                !reader.ReferencePath(node, logicalPath, &result.lightMapPackPath)) return false;
            break;
        }
        case 0x0303a005u: {
            std::uint32_t node = 0u;
            if (!reader.Natural(&node)) return false;
            result.parameters = {};
            result.ambientPath.clear();
            if (node == UINT32_MAX) break;
            if (reader.references.IsExternalNode(node)) {
                if (!reader.ReferencePath(node, logicalPath, &result.ambientPath)) return false;
            } else if (const auto found = inlineNodes.find(node); found != inlineNodes.end()) {
                result.parameters = found->second;
            } else {
                std::uint32_t classId = 0u;
                if (node == 0u || node > reader.references.nodeCount ||
                    !reader.Natural(&classId) || classId != TMNF_CLASS_CHmsAmbientOcc ||
                    !ReadAmbientBody(reader, &result.parameters)) return false;
                inlineNodes.emplace(node, result.parameters);
            }
            break;
        }
        default:
            return false;
        }
    }
}

} // namespace forevervalidator::config
