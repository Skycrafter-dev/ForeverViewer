#include "format/config/points_in_sphere_gbx_reader.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

#include "format/archive/archive_binary.h"
#include "format/archive/tmnf_gbx_body_reader.h"

namespace forevervalidator::config {
namespace {

using TmnfFormat::ArchiveBinary::ReadU32LE;

constexpr std::uint32_t PointsInSphereClass = 0x09066000u;
constexpr std::uint32_t Facade = 0xfacade01u;
constexpr std::uint32_t MaximumPackCount = 65536u;
constexpr std::uint32_t MaximumPointCount = 1000000u;

struct Pack {
    std::uint32_t count = 0u;
    std::uint32_t offset = 0u;
};

void SetError(std::string *error, const char *message) {
    if (error != nullptr) *error = message;
}

bool ReadFloat(const std::uint8_t *bytes, std::size_t byteCount,
               std::size_t offset, float *value) {
    if (value == nullptr || offset > byteCount || byteCount - offset < 4u) {
        return false;
    }
    const std::uint32_t bits = ReadU32LE(bytes + offset);
    std::memcpy(value, &bits, sizeof(*value));
    return std::isfinite(*value);
}

} // namespace

bool DecodePointsInSphereGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        std::uint32_t requestedCount,
        std::uint32_t countMultiple,
        PointsInSphereSampleSet *sampleSet,
        std::string *error) {
    if (bytes == nullptr || sampleSet == nullptr || requestedCount == 0u ||
        countMultiple == 0u ||
        byteCount > std::numeric_limits<std::uint32_t>::max()) {
        SetError(error, "invalid points-in-sphere GBX input");
        return false;
    }

    std::uint32_t classId = 0u;
    GbxBodyReferenceTable references;
    if (!GbxBodyOffsetReader::TryParseWithReferences(
                bytes, static_cast<std::uint32_t>(byteCount),
                &classId, &references) || classId != PointsInSphereClass ||
        !references.externalReferences.empty() ||
        references.bodyOffset > byteCount ||
        byteCount - references.bodyOffset < 16u) {
        SetError(error, "GBX is not a CPlugPointsInSphereOpt asset");
        return false;
    }

    std::size_t offset = references.bodyOffset;
    auto readU32 = [&](std::uint32_t *value) {
        if (value == nullptr || offset > byteCount || byteCount - offset < 4u) {
            return false;
        }
        *value = ReadU32LE(bytes + offset);
        offset += 4u;
        return true;
    };

    std::uint32_t chunkId = 0u;
    std::uint32_t packCount = 0u;
    if (!readU32(&chunkId) || chunkId != PointsInSphereClass ||
        !readU32(&packCount) || packCount == 0u ||
        packCount > MaximumPackCount ||
        packCount > (byteCount - offset) / 8u) {
        SetError(error, "points-in-sphere GBX has an invalid pack table");
        return false;
    }

    std::vector<Pack> packs(packCount);
    std::uint32_t previousCount = 0u;
    for (Pack &pack : packs) {
        if (!readU32(&pack.count) || !readU32(&pack.offset) ||
            pack.count == 0u || pack.count <= previousCount) {
            SetError(error, "points-in-sphere pack table is not ordered");
            return false;
        }
        previousCount = pack.count;
    }

    std::uint32_t pointCount = 0u;
    if (!readU32(&pointCount) || pointCount == 0u ||
        pointCount > MaximumPointCount ||
        pointCount > (byteCount - offset) / 12u) {
        SetError(error, "points-in-sphere GBX has an invalid point array");
        return false;
    }
    const std::size_t pointOffset = offset;
    const std::size_t pointBytes = static_cast<std::size_t>(pointCount) * 12u;
    offset += pointBytes;
    if (offset > byteCount || byteCount - offset != 4u ||
        ReadU32LE(bytes + offset) != Facade) {
        SetError(error, "points-in-sphere GBX body has unexpected trailing data");
        return false;
    }

    const Pack *selected = nullptr;
    std::uint32_t selectedDistance = std::numeric_limits<std::uint32_t>::max();
    for (const Pack &pack : packs) {
        if (pack.count % countMultiple != 0u ||
            pack.offset > pointCount || pack.count > pointCount - pack.offset) {
            continue;
        }
        const std::uint32_t distance = pack.count >= requestedCount
                ? pack.count - requestedCount
                : requestedCount - pack.count;
        if (selected == nullptr || distance < selectedDistance) {
            selected = &pack;
            selectedDistance = distance;
        }
    }
    if (selected == nullptr) {
        SetError(error, "points-in-sphere GBX has no compatible sample pack");
        return false;
    }

    PointsInSphereSampleSet decoded;
    decoded.requestedCount = requestedCount;
    decoded.actualCount = selected->count;
    decoded.maximumCount = packs.back().count;
    decoded.points.resize(selected->count);
    for (std::uint32_t index = 0u; index < selected->count; ++index) {
        const std::size_t source = pointOffset +
                static_cast<std::size_t>(selected->offset + index) * 12u;
        auto &point = decoded.points[index];
        if (!ReadFloat(bytes, byteCount, source + 0u, &point[0]) ||
            !ReadFloat(bytes, byteCount, source + 4u, &point[1]) ||
            !ReadFloat(bytes, byteCount, source + 8u, &point[2])) {
            SetError(error, "points-in-sphere GBX contains a non-finite point");
            return false;
        }
        const float lengthSquared = point[0] * point[0] +
                point[1] * point[1] + point[2] * point[2];
        if (lengthSquared < 0.99f || lengthSquared > 1.01f) {
            SetError(error, "points-in-sphere GBX contains a non-unit point");
            return false;
        }
    }

    *sampleSet = std::move(decoded);
    return true;
}

} // namespace forevervalidator::config
