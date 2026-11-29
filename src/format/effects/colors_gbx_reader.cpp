#include "format/effects/colors_gbx_reader.h"

#include <cmath>
#include <cstring>
#include <limits>

#include "format/archive/archive_binary.h"
#include "format/archive/tmnf_gbx_body_reader.h"

namespace forevervalidator::effects {
namespace {

using TmnfFormat::ArchiveBinary::ReadU32LE;

constexpr std::uint32_t ColorsClass = 0x0a034000u;
constexpr std::uint32_t SceneFxEnabledChunk = 0x0a072002u;
constexpr std::uint32_t TileChunk = 0x0a034002u;
constexpr std::uint32_t MaterialChunk = 0x0a034005u;
constexpr std::uint32_t DynamicsV8Chunk = 0x0a034008u;
constexpr std::uint32_t ParametersChunk = 0x0a034009u;
constexpr std::uint32_t WeightChunk = 0x0a03400au;
constexpr std::uint32_t Facade = 0xfacade01u;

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

    bool Skip(std::size_t count) {
        if (offset > size || count > size - offset) {
            return false;
        }
        offset += count;
        return true;
    }
};

void SetError(std::string *error, const char *message) {
    if (error != nullptr) {
        *error = message;
    }
}

bool ReadParameter(Cursor *cursor, ColorsParameter *parameter) {
    if (cursor == nullptr || parameter == nullptr) {
        return false;
    }
    for (float &value : parameter->values) {
        if (!cursor->ReadF32(&value)) {
            return false;
        }
    }
    return true;
}

const GbxBodyExternalReference *FindExternalReference(
        const GbxBodyReferenceTable &references,
        std::uint32_t archiveNodeIndex) {
    for (const GbxBodyExternalReference &reference :
         references.externalReferences) {
        if (reference.nodeIndex == archiveNodeIndex) {
            return &reference;
        }
    }
    return nullptr;
}

bool ResolveMaterialReference(
        const GbxBodyReferenceTable &references,
        std::string_view sourceLogicalPath,
        std::uint32_t archiveNodeIndex,
        ColorsMaterialReference *out) {
    if (out == nullptr || archiveNodeIndex == 0u ||
        (archiveNodeIndex != 0xffffffffu &&
         archiveNodeIndex > references.nodeCount)) {
        return false;
    }
    out->archiveNodeIndex = archiveNodeIndex;
    if (archiveNodeIndex == 0xffffffffu) {
        return true;
    }
    const GbxBodyExternalReference *reference =
            FindExternalReference(references, archiveNodeIndex);
    if (reference == nullptr) {
        return true;
    }
    if (reference->IsResource() ||
        !references.PlainPathForReference(*reference, &out->declaredPath)) {
        return false;
    }
    return sourceLogicalPath.empty() ||
           references.ResolvePlainPathForReference(
                   sourceLogicalPath, *reference, &out->resolvedPlainPath);
}

} // namespace

bool DecodeColorsGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        std::string_view sourceLogicalPath,
        ColorsConfig *config,
        std::string *error) {
    if (bytes == nullptr || config == nullptr ||
        byteCount > std::numeric_limits<std::uint32_t>::max()) {
        SetError(error, "invalid Colors GBX input");
        return false;
    }

    std::uint32_t classId = 0u;
    GbxBodyReferenceTable references;
    if (!GbxBodyOffsetReader::TryParseWithReferences(
                bytes, static_cast<std::uint32_t>(byteCount),
                &classId, &references) || classId != ColorsClass) {
        SetError(error, "GBX is not a CSceneFxColors asset");
        return false;
    }

    Cursor cursor{bytes, byteCount, references.bodyOffset};
    ColorsConfig decoded;
    std::uint32_t chunkId = 0u;
    std::uint32_t value = 0u;
    if (!cursor.ReadU32(&chunkId) || chunkId != SceneFxEnabledChunk ||
        !cursor.ReadU32(&value) || value > 1u) {
        SetError(error, "Colors GBX is missing its SceneFx chunk");
        return false;
    }
    decoded.enabled = value != 0u;

    if (!cursor.ReadU32(&chunkId) || chunkId != TileChunk ||
        !cursor.ReadU32(&value) || value == 0u) {
        SetError(error, "Colors GBX is missing its tile chunk");
        return false;
    }
    for (float &component : decoded.cameraVerticalInput) {
        if (!cursor.ReadF32(&component)) {
            SetError(error, "Colors GBX has a truncated tile chunk");
            return false;
        }
    }
    for (float &component : decoded.tileWeightRange) {
        if (!cursor.ReadF32(&component)) {
            SetError(error, "Colors GBX has a truncated tile chunk");
            return false;
        }
    }
    for (auto &range : decoded.tileChannelRanges) {
        for (float &component : range) {
            if (!cursor.ReadF32(&component)) {
                SetError(error, "Colors GBX has a truncated tile chunk");
                return false;
            }
        }
    }

    std::uint32_t secondMaterialReference = 0u;
    if (!cursor.ReadU32(&chunkId) || chunkId != MaterialChunk ||
        !cursor.ReadU32(&value) || value == 0u ||
        !cursor.ReadU32(&secondMaterialReference) ||
        !ResolveMaterialReference(
                references, sourceLogicalPath, value,
                &decoded.materialReferences[0]) ||
        !ResolveMaterialReference(
                references, sourceLogicalPath, secondMaterialReference,
                &decoded.materialReferences[1])) {
        SetError(error, "Colors GBX has an invalid material chunk");
        return false;
    }

    if (!cursor.ReadU32(&chunkId) || chunkId != DynamicsV8Chunk) {
        SetError(error, "Colors GBX is missing its version 8 dynamics chunk");
        return false;
    }
    // The game's Chunk_Crypted archive transport replaces the first three
    // serialized reals with its feedback prefix. The constructor values are
    // the values restored by the native reader for this version.
    if (!cursor.Skip(3u * sizeof(float))) {
        SetError(error, "Colors GBX has a truncated dynamics prefix");
        return false;
    }
    for (std::size_t index = 3u; index < decoded.dynamics.size(); ++index) {
        if (!cursor.ReadF32(&decoded.dynamics[index])) {
            SetError(error, "Colors GBX has truncated dynamics values");
            return false;
        }
    }
    if (!ReadParameter(&cursor, &decoded.directionParameterA) ||
        !ReadParameter(&cursor, &decoded.directionParameterB)) {
        SetError(error, "Colors GBX has truncated direction parameters");
        return false;
    }

    if (!cursor.ReadU32(&chunkId) || chunkId != ParametersChunk) {
        SetError(error, "Colors GBX is missing its parameter chunk");
        return false;
    }
    for (ColorsParameter &parameter : decoded.archivedParameters) {
        if (!ReadParameter(&cursor, &parameter)) {
            SetError(error, "Colors GBX has truncated archived parameters");
            return false;
        }
    }

    if (!cursor.ReadU32(&chunkId) || chunkId != WeightChunk ||
        !cursor.ReadF32(&decoded.tileWeight) ||
        !cursor.ReadF32(&decoded.timelineWeight) ||
        !cursor.ReadU32(&chunkId) || chunkId != Facade ||
        cursor.offset != byteCount) {
        SetError(error, "Colors GBX has an invalid final chunk");
        return false;
    }
    if (decoded.tileWeightRange[1] < 0.0f ||
        decoded.tileWeight < 0.0f || decoded.timelineWeight < 0.0f ||
        decoded.timelineWeight > 1.0f) {
        SetError(error, "Colors GBX contains invalid effect values");
        return false;
    }

    *config = decoded;
    if (error != nullptr) {
        error->clear();
    }
    return true;
}

bool DecodeColorsGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        ColorsConfig *config,
        std::string *error) {
    return DecodeColorsGbx(
            bytes, byteCount, std::string_view{}, config, error);
}

} // namespace forevervalidator::effects
