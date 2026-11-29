#include "format/config/cloud_function_gbx_reader.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

#include "engine/core/binary32_math.h"
#include "engine/core/native_float.h"
#include "format/archive/archive_binary.h"
#include "format/archive/tmnf_archive_ids.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/compression/lzo1x.h"

namespace forevervalidator::config {
namespace {

using TmnfFormat::ArchiveBinary::ReadU32LE;
constexpr std::uint32_t CloudClass = 0x0503a000u;
constexpr std::uint32_t MaximumElements = 4096u;
constexpr std::uint32_t MaximumBodyBytes = 1024u * 1024u;

struct Cursor {
    const std::uint8_t *bytes;
    std::size_t size;
    std::size_t offset = 0u;

    bool Natural(std::uint32_t *out) {
        if (size - offset < 4u) return false;
        *out = ReadU32LE(bytes + offset);
        offset += 4u;
        return true;
    }

    bool Real(float *out) {
        std::uint32_t bits;
        if (!Natural(&bits)) return false;
        std::memcpy(out, &bits, sizeof(bits));
        return std::isfinite(*out);
    }

    bool ExternalNode(const GbxBodyReferenceTable &references) {
        std::uint32_t node;
        return Natural(&node) &&
                (node == UINT32_MAX || references.IsExternalNode(node));
    }
};

bool ReadRoot(Cursor &cursor, const GbxBodyReferenceTable &references,
              CloudFunction *out) {
    std::uint32_t count;
    if (!cursor.Natural(&count) || count > MaximumElements) return false;
    for (std::uint32_t index = 0u; index < count; ++index) {
        if (!cursor.ExternalNode(references)) return false;
    }
    std::uint32_t flags;
    return cursor.Real(&out->baseHeight) && cursor.Real(&out->farHeight) &&
            cursor.ExternalNode(references) && cursor.ExternalNode(references) &&
            cursor.Natural(&flags);
}

} // namespace

bool DecodeCloudFunctionGbx(
        const std::uint8_t *bytes, std::size_t byteCount, CloudFunction *out) {
    if (bytes == nullptr || out == nullptr || byteCount < 9u ||
        byteCount > std::numeric_limits<std::uint32_t>::max()) return false;
    GbxBodyReferenceTable references;
    std::uint32_t rootClass;
    if (!GbxBodyOffsetReader::TryParseWithReferences(
                bytes, static_cast<std::uint32_t>(byteCount), &rootClass,
                &references) || rootClass != CloudClass ||
        references.bodyOffset > byteCount) return false;
    const std::uint8_t *body = bytes + references.bodyOffset;
    std::size_t bodySize = byteCount - references.bodyOffset;
    std::vector<std::uint8_t> storage;
    if (bytes[7] == 'C') {
        if (bodySize < 8u) return false;
        const std::uint32_t unpacked = ReadU32LE(body);
        const std::uint32_t packed = ReadU32LE(body + 4u);
        if (unpacked == 0u || unpacked > MaximumBodyBytes || packed == 0u ||
            packed != bodySize - 8u) return false;
        storage.resize(unpacked);
        std::size_t produced = unpacked;
        if (lzo1x_decompress_safe(body + 8u, packed, storage.data(), &produced) !=
                    LZO_E_OK || produced != storage.size()) return false;
        body = storage.data();
        bodySize = storage.size();
    } else if (bytes[7] != 'U' || bodySize > MaximumBodyBytes) return false;

    Cursor cursor{body, bodySize};
    CloudFunction decoded;
    bool hasRoot = false;
    while (cursor.offset < cursor.size) {
        std::uint32_t chunk;
        if (!cursor.Natural(&chunk)) return false;
        if (chunk == CMwNodArchiveFacadeSentinel) {
            if (!hasRoot || cursor.offset != cursor.size) return false;
            *out = std::move(decoded);
            return true;
        }
        if (chunk == CloudClass || chunk == CloudClass + 1u ||
            chunk == CloudClass + 4u) {
            if (hasRoot || !ReadRoot(cursor, references, &decoded)) return false;
            hasRoot = true;
            if (chunk != CloudClass) {
                if (!cursor.Real(&decoded.speed)) return false;
                // Chunk 001 archives the old knots representation; 004
                // archives the native world-units/second value directly.
                if (chunk == CloudClass + 1u) decoded.speed *= 1.943840026855469f;
            }
        } else if (chunk == CloudClass + 2u) {
            std::uint32_t count;
            if (!cursor.Natural(&count) || count > MaximumElements) return false;
            decoded.heightPoints.resize(count);
            float previousDistance = 0.0f;
            for (auto &point : decoded.heightPoints) {
                if (!cursor.Real(&point.distance) || !cursor.Real(&point.height) ||
                    point.distance <= previousDistance) return false;
                previousDistance = point.distance;
            }
            // The native archive reader retains only its first two points.
            if (decoded.heightPoints.size() > 2u) decoded.heightPoints.resize(2u);
        } else if (chunk == CloudClass + 3u) {
            std::uint32_t centered;
            if (!cursor.Natural(&centered) || !cursor.Real(&decoded.centerX) ||
                !cursor.Real(&decoded.centerZ)) return false;
            decoded.centered = centered != 0u;
        } else {
            return false;
        }
    }
    return false;
}

float CloudFunctionHeight(
        const CloudFunction &function, float x, float z, float cameraFarDistance) {
    using namespace NativeFloat;
    // CSceneMobilClouds::OnRenderBefore (007d3eb0) supplies the camera's
    // current far plane as the last distance, paired with the archived height.
    float distance;
    if (function.centered) {
        x = static_cast<float>(Add(x, -function.centerX));
        z = static_cast<float>(Add(z, -function.centerZ));
        distance = CIsqrt(static_cast<float>(Add(Multiply(z, z), Multiply(x, x))));
    } else {
        distance = CIsqrt(static_cast<float>(Add(Multiply(x, x), Multiply(z, z))));
    }
    float previousDistance = 0.0f;
    float previousHeight = function.baseHeight;
    for (const auto &point : function.heightPoints) {
        if (point.distance > distance) {
            const float fraction = static_cast<float>(Divide(Add(distance, -previousDistance),
                    Add(point.distance, -previousDistance)));
            return static_cast<float>(Add(previousHeight,
                    Multiply(Add(point.height, -previousHeight), fraction)));
        }
        previousDistance = point.distance;
        previousHeight = point.height;
    }
    const float fraction = static_cast<float>(Divide(Add(distance, -previousDistance),
            Add(cameraFarDistance, -previousDistance)));
    return static_cast<float>(Add(previousHeight,
            Multiply(Add(function.farHeight, -previousHeight), fraction)));
}

} // namespace forevervalidator::config
