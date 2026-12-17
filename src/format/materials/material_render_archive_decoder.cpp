#include "format/materials/material_render_archive_decoder.h"
#include "engine/rendering/plug_material.h"

#include "format/materials/dds_image.h"
#include "format/materials/encoded_texture.h"
#include "format/materials/native_bitmap_opacity.h"
#include "engine/rendering/native_bitmap_clear.h"
#include "engine/rendering/native_bitmap_uv.h"
#include "engine/core/classic_buffer.h"
#include "engine/resources/plug_file_text.h"
#include "engine/resources/system_file_name.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <iterator>
#include <map>
#include <tuple>
#include <mutex>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "format/archive/archive_binary.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/mw_id_archive_codec.h"
#include "format/archive/plug_file_gen_archive_codec.h"
#include "format/archive/tmnf_archive_ids.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/materials/material_archive_schema.h"
#include "format/materials/tga_image.h"
#include "format/pack/installed/byte_buffer.h"
#include "format/pack/installed/plug_file_pack.h"

namespace {

constexpr u32 CPlugMaterialCustomClassId = 0x0903a000u;
constexpr u32 CPlugMaterialCustomChunkIntArray = 0x0903a004u;
constexpr u32 CPlugMaterialCustomChunkBitmaps = 0x0903a006u;
constexpr u32 CPlugMaterialCustomChunkGpuFx = 0x0903a00au;
constexpr u32 CPlugMaterialCustomChunkBitmapSkip = 0x0903a00cu;
constexpr u32 CPlugMaterialCustomChunkFlags = 0x0903a00du;
constexpr u32 CPlugMaterialCustomChunkFloats = 0x0903a00fu;
constexpr u32 CPlugMaterialCustomChunkLegacySkip = 0x0903a011u;

constexpr u32 CPlugBitmapChunkImage14 = 0x09011014u;
constexpr u32 CPlugBitmapChunkImage15 = 0x09011015u;
constexpr u32 CPlugBitmapChunkImage18 = 0x09011018u;
constexpr u32 CPlugBitmapChunkFloat19 = 0x09011019u;
constexpr u32 CPlugBitmapChunkFlags1b = 0x0901101bu;
constexpr u32 CPlugBitmapChunkUv1c = 0x0901101cu;
constexpr u32 CPlugBitmapChunkShorts1d = 0x0901101du;
constexpr u32 CPlugBitmapChunkVec2Array1e = 0x0901101eu;
constexpr u32 CPlugBitmapChunkFlags1f = 0x0901101fu;
constexpr u32 CPlugBitmapChunkFloatArray20 = 0x09011020u;
constexpr u32 CPlugBitmapChunkWord21 = 0x09011021u;
constexpr u32 CPlugBitmapChunkImage22 = 0x09011022u;
constexpr u32 CPlugBitmapChunkEmpty23 = 0x09011023u;
constexpr u32 CPlugBitmapChunkFlags24 = 0x09011024u;
constexpr u32 CPlugBitmapChunkUv25 = 0x09011025u;
constexpr u32 CPlugBitmapChunkInt2_28 = 0x09011028u;
constexpr u32 CPlugBitmapChunkWord2e = 0x0901102eu;
constexpr u32 CPlugBitmapChunkEmpty30 = 0x09011030u;

constexpr u32 CPlugBitmapRenderChunkShorts03 = 0x09086003u;
constexpr u32 CPlugBitmapRenderChunkSkip08 = 0x09086008u;
constexpr u32 CPlugBitmapRenderChunkFloat0a = 0x0908600au;
constexpr u32 CPlugBitmapRenderChunkClear0b = 0x0908600bu;
constexpr u32 CPlugBitmapRenderChunkSub0c = 0x0908600cu;
constexpr u32 CPlugBitmapRenderChunkWord0d = 0x0908600du;
constexpr u32 CPlugBitmapRenderChunkWord0e = 0x0908600eu;
constexpr u32 CPlugBitmapRenderWaterChunkState05 = 0x09087005u;
constexpr u32 CPlugBitmapRenderWaterChunkState06 = 0x09087006u;
constexpr u32 CPlugBitmapRenderHemisphereChunkState00 = 0x09058000u;
constexpr u32 CPlugBitmapRenderHemisphereChunkState01 = 0x09058001u;
constexpr u32 CPlugBitmapRenderCameraChunkState00 = 0x09089000u;
constexpr u32 CPlugBitmapRenderCameraChunkState01 = 0x09089001u;
constexpr u32 CPlugBitmapRenderLightFromMapChunkState00 = 0x09021000u;
constexpr u32 CPlugBitmapRenderLightFromMapChunkState01 = 0x09021001u;
constexpr u32 CPlugBitmapRenderLightOccChunkState00 = 0x0909f000u;
constexpr u32 CPlugBitmapRenderSubChunkBitmap00 = 0x09091000u;

constexpr u32 CPlugFileGenClassId = 0x0902f000u;
constexpr u32 CPlugFileVshClassId = 0x09042000u;
constexpr u32 CPlugFilePshClassId = 0x09045000u;
constexpr u32 CPlugFilePHlslClassId = 0x09077000u;
constexpr u32 CPlugBitmapAddressChunkState04 = 0x09012004u;
constexpr u32 CPlugBitmapAddressChunkState07 = 0x09047007u;
constexpr u32 CPlugBitmapAddressChunkState09 = 0x09047009u;
constexpr u32 CPlugBitmapSamplerChunkState08 = 0x0907e008u;
constexpr u32 CPlugShaderChunkLegacyCustom = 0x0900200eu;
constexpr u32 CPlugShaderChunkRequirements = 0x09002016u;
constexpr u32 CPlugShaderGenericChunkMaterial = 0x09004003u;
constexpr u32 CPlugShaderApplyChunkTextureRefs = 0x09026002u;
constexpr u32 CPlugShaderApplyChunkField04 = 0x09026004u;
constexpr u32 CPlugShaderApplyChunkFields08 = 0x09026008u;
constexpr u32 CPlugShaderPassChunkBitmapSamplers = 0x09067006u;
constexpr u32 CPlugShaderPassChunkRenderState = 0x09067007u;
constexpr u32 CPlugShaderPassChunkPipelines = 0x0906700au;
constexpr u32 CPlugShaderWaterFlagsMask = 0x00c00000u;
constexpr u32 CPlugShaderWaterFlagsValue = 0x00800000u;
constexpr u32 SkipBlockMarker = 0x534b4950u;
constexpr u32 MaxArchiveArrayCount = 0x100000u;
constexpr u32 MaxArchiveStringBytes = 0x10000u;

class ArchiveCursor {
public:
    ArchiveCursor(const unsigned char *bytes, u32 byteCount, u32 offset)
            : bytes_(bytes), byteCount_(byteCount), offset_(offset) {}

    bool ReadU32(u32 *out) {
        if (out == nullptr || Remaining() < 4u) {
            return false;
        }
        *out = TmnfFormat::ArchiveBinary::ReadU32LE(bytes_ + offset_);
        offset_ += 4u;
        return true;
    }

    bool ReadU8(unsigned char *out) {
        if (out == nullptr || Remaining() == 0u) {
            return false;
        }
        *out = bytes_[offset_++];
        return true;
    }

    bool ReadU16(std::uint16_t *out) {
        if (out == nullptr || Remaining() < 2u) {
            return false;
        }
        *out = TmnfFormat::ArchiveBinary::ReadU16LE(bytes_ + offset_);
        offset_ += 2u;
        return true;
    }

    bool ReadF32(float *out) {
        u32 bits = 0u;
        if (out == nullptr || !ReadU32(&bits)) {
            return false;
        }
        std::memcpy(out, &bits, sizeof(bits));
        return true;
    }

    bool ReadString(std::string *out, u32 maxByteCount = MaxArchiveStringBytes) {
        u32 byteCount = 0u;
        if (out == nullptr || !ReadU32(&byteCount) ||
            byteCount > maxByteCount || byteCount > Remaining()) {
            return false;
        }
        try {
            out->assign(reinterpret_cast<const char *>(bytes_ + offset_),
                        byteCount);
        } catch (const std::bad_alloc &) {
            return false;
        }
        offset_ += byteCount;
        return true;
    }

    bool Skip(u32 byteCount) {
        if (byteCount > Remaining()) {
            return false;
        }
        offset_ += byteCount;
        return true;
    }

    bool Read(unsigned char *out, u32 byteCount) {
        if (out == nullptr || byteCount > Remaining()) return false;
        std::memcpy(out, bytes_ + offset_, byteCount);
        offset_ += byteCount;
        return true;
    }

    bool SkipCounted(u32 count, u32 stride) {
        return stride != 0u && count <= UINT32_MAX / stride &&
               Skip(count * stride);
    }

    u32 Remaining(void) const {
        return offset_ <= byteCount_ ? byteCount_ - offset_ : 0u;
    }

    u32 Offset(void) const { return offset_; }

    bool PeekU32(u32 *out) const {
        if (out == nullptr || Remaining() < 4u) {
            return false;
        }
        *out = TmnfFormat::ArchiveBinary::ReadU32LE(bytes_ + offset_);
        return true;
    }

private:
    const unsigned char *bytes_ = nullptr;
    u32 byteCount_ = 0u;
    u32 offset_ = 0u;
};

enum class ArchiveIdEncodingMode : u32 {
    Unknown = 0u,
    TextTagged = 1u,
    InlineNames = 2u,
    SharedNames = 3u,
};

class ArchiveIdState {
public:
    bool ReadText(ArchiveCursor &cursor, std::string *out) {
        u32 ignoredWord = UINT32_MAX;
        return ReadValue(cursor, &ignoredWord, out);
    }

    bool ReadValue(ArchiveCursor &cursor, u32 *archiveWordOut,
                   std::string *out) {
        if (archiveWordOut == nullptr || out == nullptr) {
            return false;
        }
        out->clear();
        u32 word = 0u;
        if (!cursor.ReadU32(&word)) {
            return false;
        }
        if (mode_ == ArchiveIdEncodingMode::Unknown &&
            word >= 1u && word <= 3u) {
            mode_ = static_cast<ArchiveIdEncodingMode>(word);
            if (!cursor.ReadU32(&word)) {
                return false;
            }
        }
        *archiveWordOut = word;
        if (mode_ == ArchiveIdEncodingMode::TextTagged) {
            if (word == 0u) {
                return true;
            }
            return word <= 3u && cursor.ReadString(out);
        }

        const TmnfFormat::ArchiveIdentifierWord id =
                TmnfFormat::CMwIdArchiveCodec::ParseWord(word);
        if (!id.IsNamed()) {
            return true;
        }
        if (mode_ == ArchiveIdEncodingMode::SharedNames &&
            id.payload != 0u) {
            if (id.payload > sharedNames_.size()) {
                return false;
            }
            *out = sharedNames_[id.payload - 1u];
            return true;
        }
        if (mode_ == ArchiveIdEncodingMode::Unknown && id.payload != 0u) {
            return false;
        }
        if (mode_ == ArchiveIdEncodingMode::Unknown && id.payload == 0u) {
            mode_ = ArchiveIdEncodingMode::SharedNames;
        }
        if (!cursor.ReadString(out)) {
            return false;
        }
        if (mode_ == ArchiveIdEncodingMode::SharedNames) {
            if (sharedNames_.size() >= MaxArchiveArrayCount) {
                return false;
            }
            try {
                sharedNames_.push_back(*out);
            } catch (const std::bad_alloc &) {
                return false;
            }
        }
        return true;
    }

private:
    ArchiveIdEncodingMode mode_ = ArchiveIdEncodingMode::Unknown;
    std::vector<std::string> sharedNames_;
};

const GbxBodyExternalReference *ExternalReference(
        const GbxBodyReferenceTable &references,
        u32 nodeIndex) {
    for (const GbxBodyExternalReference &reference :
         references.externalReferences) {
        if (reference.nodeIndex == nodeIndex) {
            return &reference;
        }
    }
    return nullptr;
}

bool ReadSizedBlock(ArchiveCursor &cursor, u32 expectedByteCount) {
    u32 marker = 0u;
    u32 byteCount = 0u;
    return cursor.ReadU32(&marker) && marker == SkipBlockMarker &&
           cursor.ReadU32(&byteCount) && byteCount == expectedByteCount &&
           cursor.Skip(byteCount);
}

bool SkipU32Array(ArchiveCursor &cursor) {
    u32 count = 0u;
    return cursor.ReadU32(&count) && count <= MaxArchiveArrayCount &&
           cursor.SkipCounted(count, 4u);
}

struct NodeReference {
    u32 index = UINT32_MAX;
    const GbxBodyExternalReference *external = nullptr;

    bool IsNull(void) const { return index == UINT32_MAX; }
    bool IsExternal(void) const { return external != nullptr; }
};

struct ShaderBitmapAddressDefinition : MaterialRenderTextureApplyDefinition {
    const GbxBodyExternalReference *bitmap = nullptr;
    std::optional<MaterialRenderBitmapDefinition> inlineBitmap;

    bool CanApplyBitmapParameter(void) const {
        // CPlugBitmapSampler::ApplyFidParameters (0085cc00) leaves null
        // samplers and samplers with bit 8 set outside parameter collection.
        return hasBitmapReference && (samplerFlags & 0x100u) == 0u;
    }
};

struct ShaderArchiveState {
    struct InlineShader {};
    struct BitmapRender { MaterialRenderBitmapDefinition definition; };
    struct Program {
        u32 classId = 0u;
        std::string source;
    };
    struct Pass {
        MaterialRenderShaderPassDefinition definition;
        std::array<NodeReference, 2u> programReferences{};
    };
    using Functions = std::vector<MaterialRenderShaderUvFunctionDefinition>;
    using Node = std::variant<std::monostate, InlineShader, Program, Pass,
                              MaterialRenderBitmapDefinition, BitmapRender,
                              MaterialRenderFileGenDefinition,
                              ShaderBitmapAddressDefinition, Functions>;
    // CMwId::Archive (00935910) owns one name table per archive. DoNodPtr
    // (00417e80) writes a node body only at its first pointer reference.
    ArchiveIdState ids;
    std::map<u32, Node> nodes;
};

template <typename T, typename Parse>
bool ReadInternalShaderNode(ShaderArchiveState &state, u32 index, T *out, Parse parse) {
    try {
        const auto [entry, inserted] = state.nodes.try_emplace(index);
        if (inserted) {
            T decoded;
            if (!parse(&decoded)) return false;
            entry->second = std::move(decoded);
        }
        const auto *decoded = std::get_if<T>(&entry->second);
        // A different class or an unfinished recursive reference is invalid.
        if (decoded == nullptr) return false;
        *out = *decoded;
        return true;
    } catch (const std::bad_alloc &) {
        return false;
    }
}

bool ReadNodeReference(ArchiveCursor &cursor,
                       const GbxBodyReferenceTable &references,
                       NodeReference *out) {
    u32 index = 0u;
    if (out == nullptr || !cursor.ReadU32(&index) || index == 0u ||
        (index != UINT32_MAX && index > references.nodeCount)) {
        return false;
    }
    out->index = index;
    out->external = index != UINT32_MAX
            ? ExternalReference(references, index)
            : nullptr;
    return true;
}

bool ParseCPlugFileGen(ArchiveCursor &cursor,
                       MaterialRenderFileGenDefinition *out) {
    TmnfFormat::FileGenArchiveData data;
    if (out == nullptr || !TmnfFormat::ReadFileGenArchive(cursor, &data)) return false;
    MaterialRenderFileGenDefinition result;
    result.archivedVersion = data.archivedVersion;
    result.kind = data.kind;
    result.integerParameters = std::move(data.integerParameters);
    result.vectorParameters = std::move(data.vectorParameters);
    result.floatParameters = std::move(data.floatParameters);
    result.pixelBytes = std::move(data.pixelBytes);
    *out = std::move(result);
    return true;
}

bool ParseCPlugBitmapRenderWater(
        ArchiveCursor &cursor,
        const GbxBodyReferenceTable &references,
        const char *ownerPlainPath,
        MaterialRenderWaterDefinition *out) {
    if (ownerPlainPath == nullptr || out == nullptr) {
        return false;
    }
    MaterialRenderWaterDefinition result;
    for (;;) {
        u32 chunk = 0u;
        if (!cursor.ReadU32(&chunk)) {
            return false;
        }
        if (chunk == CMwNodArchiveFacadeSentinel) {
            *out = result;
            return true;
        }
        switch (chunk) {
        case CPlugBitmapRenderChunkShorts03:
            for (auto &filter : result.visibleFilters) {
                if (!cursor.ReadU16(&filter)) return false;
            }
            break;
        case CPlugBitmapRenderChunkSkip08:
            if (!ReadSizedBlock(cursor, 8u)) {
                return false;
            }
            break;
        case CPlugBitmapRenderChunkFloat0a:
        case CPlugBitmapRenderChunkWord0d:
        case CPlugBitmapRenderChunkWord0e:
            if (!cursor.Skip(4u)) {
                return false;
            }
            break;
        case CPlugBitmapRenderChunkClear0b: {
            NodeReference bitmap;
            u32 clearColor = 0u;
            if (!cursor.ReadU32(&clearColor) || !cursor.Skip(4u) ||
                !ReadNodeReference(cursor, references, &bitmap) ||
                (!bitmap.IsNull() && !bitmap.IsExternal()) ||
                !cursor.ReadF32(&result.clearBitmapUv[0]) ||
                !cursor.ReadF32(&result.clearBitmapUv[1])) {
                return false;
            }
            result.clearColor = clearColor;
            if (bitmap.IsExternal() &&
                !references.ResolvePlainPathForReference(
                        ownerPlainPath, *bitmap.external,
                        &result.clearBitmapPlainPath)) {
                return false;
            }
            break;
        }
        case CPlugBitmapRenderChunkSub0c: {
            NodeReference renderSub;
            if (!ReadNodeReference(cursor, references, &renderSub) ||
                (!renderSub.IsNull() && !renderSub.IsExternal())) {
                return false;
            }
            break;
        }
        case CPlugBitmapRenderWaterChunkState05:
            {
            u32 marker = 0u;
            u32 byteCount = 0u;
            if (!cursor.ReadU32(&marker) || marker != SkipBlockMarker ||
                !cursor.ReadU32(&byteCount) || byteCount != 92u) {
                return false;
            }
            for (float &value : result.frustum) {
                if (!cursor.ReadF32(&value)) return false;
            }
            for (float &value : result.cameraTransform) {
                if (!cursor.ReadF32(&value)) return false;
            }
            if (!cursor.ReadU32(&result.flags) ||
                !cursor.ReadF32(&result.minimumHeight) ||
                !cursor.ReadF32(&result.waveStep) ||
                !cursor.ReadF32(&result.normalScaleX)) {
                return false;
            }
            break;
            }
        case CPlugBitmapRenderWaterChunkState06:
            {
            u32 marker = 0u;
            u32 byteCount = 0u;
            if (!cursor.ReadU32(&marker) || marker != SkipBlockMarker ||
                !cursor.ReadU32(&byteCount) || byteCount != 4u ||
                !cursor.ReadF32(&result.normalScaleY)) {
                return false;
            }
            break;
            }
        default:
            return false;
        }
    }
}

bool ParseCPlugBitmapRenderHemisphere(
        ArchiveCursor &cursor,
        const GbxBodyReferenceTable &references,
        MaterialRenderHemisphereDefinition *out) {
    if (out == nullptr) {
        return false;
    }
    MaterialRenderHemisphereDefinition result;
    for (;;) {
        u32 chunk = 0u;
        if (!cursor.ReadU32(&chunk)) {
            return false;
        }
        if (chunk == CMwNodArchiveFacadeSentinel) {
            *out = result;
            return true;
        }
        switch (chunk) {
        case CPlugBitmapRenderHemisphereChunkState00:
            if (!cursor.ReadU32(&result.layout) ||
                !cursor.ReadF32(&result.radius)) {
                return false;
            }
            break;
        case CPlugBitmapRenderHemisphereChunkState01:
            if (!cursor.ReadU32(&result.layout) ||
                !cursor.ReadF32(&result.radius) ||
                !cursor.ReadF32(&result.underBlend) ||
                !cursor.Skip(24u)) {
                return false;
            }
            break;
        case CPlugBitmapRenderChunkShorts03:
            if (!cursor.Skip(8u)) {
                return false;
            }
            break;
        case CPlugBitmapRenderChunkSkip08:
            if (!ReadSizedBlock(cursor, 8u)) {
                return false;
            }
            break;
        case CPlugBitmapRenderChunkFloat0a:
        case CPlugBitmapRenderChunkWord0d:
        case CPlugBitmapRenderChunkWord0e:
            if (!cursor.Skip(4u)) {
                return false;
            }
            break;
        case CPlugBitmapRenderChunkClear0b: {
            NodeReference bitmap;
            if (!cursor.Skip(8u) ||
                !ReadNodeReference(cursor, references, &bitmap) ||
                (!bitmap.IsNull() && !bitmap.IsExternal()) ||
                !cursor.Skip(8u)) {
                return false;
            }
            break;
        }
        case CPlugBitmapRenderChunkSub0c: {
            NodeReference renderSub;
            if (!ReadNodeReference(cursor, references, &renderSub) ||
                (!renderSub.IsNull() && !renderSub.IsExternal())) {
                return false;
            }
            break;
        }
        default:
            return false;
        }
    }
}

bool ParseCPlugBitmapRenderLightFromMap(
        ArchiveCursor &cursor,
        const GbxBodyReferenceTable &references,
        MaterialRenderLightFromMapDefinition *out) {
    if (out == nullptr) {
        return false;
    }
    MaterialRenderLightFromMapDefinition result;
    for (;;) {
        u32 chunk = 0u;
        if (!cursor.ReadU32(&chunk)) {
            return false;
        }
        if (chunk == CMwNodArchiveFacadeSentinel) {
            *out = result;
            return true;
        }
        switch (chunk) {
        case CPlugBitmapRenderLightFromMapChunkState00:
            break;
        case CPlugBitmapRenderLightFromMapChunkState01:
            if (!cursor.ReadU32(&result.minimumAtlasGrid) ||
                !cursor.ReadU32(&result.maximumAtlasGrid) ||
                !cursor.ReadF32(&result.objectYRange[0]) ||
                !cursor.ReadF32(&result.objectYRange[1]) ||
                !cursor.ReadF32(&result.rgbRange[0]) ||
                !cursor.ReadF32(&result.rgbRange[1]) ||
                !cursor.ReadF32(&result.ambientDiffuseRange[0]) ||
                !cursor.ReadF32(&result.ambientDiffuseRange[1]) ||
                !cursor.ReadF32(&result.dynamicRange[0]) ||
                !cursor.ReadF32(&result.dynamicRange[1])) {
                return false;
            }
            break;
        case CPlugBitmapRenderChunkShorts03:
            for (auto &filter : result.visibleFilters) {
                if (!cursor.ReadU16(&filter)) return false;
            }
            break;
        case CPlugBitmapRenderChunkSkip08:
            if (!ReadSizedBlock(cursor, 8u)) return false;
            break;
        case CPlugBitmapRenderChunkFloat0a:
        case CPlugBitmapRenderChunkWord0d:
        case CPlugBitmapRenderChunkWord0e:
            if (!cursor.Skip(4u)) return false;
            break;
        case CPlugBitmapRenderChunkClear0b: {
            NodeReference bitmap;
            if (!cursor.Skip(8u) ||
                !ReadNodeReference(cursor, references, &bitmap) ||
                (!bitmap.IsNull() && !bitmap.IsExternal()) ||
                !cursor.Skip(8u)) {
                return false;
            }
            break;
        }
        case CPlugBitmapRenderChunkSub0c: {
            NodeReference renderSub;
            if (!ReadNodeReference(cursor, references, &renderSub) ||
                (!renderSub.IsNull() && !renderSub.IsExternal())) {
                return false;
            }
            break;
        }
        default:
            return false;
        }
    }
}

bool ParseCPlugBitmapRenderLightOcc(
        ArchiveCursor &cursor,
        const GbxBodyReferenceTable &references,
        const char *ownerPlainPath,
        MaterialRenderLightOccDefinition *out) {
    if (ownerPlainPath == nullptr || out == nullptr) {
        return false;
    }
    MaterialRenderLightOccDefinition result;
    for (;;) {
        u32 chunk = 0u;
        if (!cursor.ReadU32(&chunk)) {
            return false;
        }
        if (chunk == CMwNodArchiveFacadeSentinel) {
            *out = std::move(result);
            return true;
        }
        switch (chunk) {
        case CPlugBitmapRenderLightOccChunkState00: {
            NodeReference source;
            if (!cursor.ReadF32(&result.projectionExtent) ||
                !cursor.ReadF32(&result.underBlend) ||
                !ReadNodeReference(cursor, references, &source) ||
                (!source.IsNull() && !source.IsExternal())) {
                return false;
            }
            if (source.IsExternal() &&
                !references.ResolvePlainPathForReference(
                        ownerPlainPath, *source.external,
                        &result.sourceBitmapPlainPath)) {
                return false;
            }
            break;
        }
        case CPlugBitmapRenderChunkShorts03:
            if (!cursor.Skip(8u)) return false;
            break;
        case CPlugBitmapRenderChunkSkip08:
            if (!ReadSizedBlock(cursor, 8u)) return false;
            break;
        case CPlugBitmapRenderChunkFloat0a:
        case CPlugBitmapRenderChunkWord0d:
        case CPlugBitmapRenderChunkWord0e:
            if (!cursor.Skip(4u)) return false;
            break;
        case CPlugBitmapRenderChunkClear0b: {
            NodeReference bitmap;
            if (!cursor.Skip(8u) ||
                !ReadNodeReference(cursor, references, &bitmap) ||
                (!bitmap.IsNull() && !bitmap.IsExternal()) ||
                !cursor.Skip(8u)) {
                return false;
            }
            break;
        }
        case CPlugBitmapRenderChunkSub0c: {
            NodeReference renderSub;
            if (!ReadNodeReference(cursor, references, &renderSub) ||
                (!renderSub.IsNull() && !renderSub.IsExternal())) {
                return false;
            }
            break;
        }
        default:
            return false;
        }
    }
}

bool ParseCPlugBitmapRenderSub(
        ArchiveCursor &cursor,
        const GbxBodyReferenceTable &references) {
    for (;;) {
        u32 chunk = 0u;
        if (!cursor.ReadU32(&chunk)) {
            return false;
        }
        if (chunk == CMwNodArchiveFacadeSentinel) {
            return true;
        }
        switch (chunk) {
        case CPlugBitmapRenderChunkShorts03:
            if (!cursor.Skip(8u)) return false;
            break;
        case CPlugBitmapRenderChunkSkip08:
            if (!ReadSizedBlock(cursor, 8u)) return false;
            break;
        case CPlugBitmapRenderChunkFloat0a:
        case CPlugBitmapRenderChunkWord0d:
        case CPlugBitmapRenderChunkWord0e:
            if (!cursor.Skip(4u)) return false;
            break;
        case CPlugBitmapRenderChunkClear0b: {
            NodeReference bitmap;
            if (!cursor.Skip(8u) ||
                !ReadNodeReference(cursor, references, &bitmap) ||
                (!bitmap.IsNull() && !bitmap.IsExternal()) ||
                !cursor.Skip(8u)) {
                return false;
            }
            break;
        }
        case CPlugBitmapRenderChunkSub0c:
        case CPlugBitmapRenderSubChunkBitmap00: {
            NodeReference bitmap;
            if (!ReadNodeReference(cursor, references, &bitmap) ||
                (!bitmap.IsNull() && !bitmap.IsExternal())) {
                return false;
            }
            break;
        }
        default:
            return false;
        }
    }
}

bool ParseCPlugBitmapRenderCamera(
        ArchiveCursor &cursor,
        const GbxBodyReferenceTable &references,
        u32 *cameraFlagsOut,
        u32 *postFlagsOut,
        std::array<std::uint16_t, 4u> *visibleFiltersOut) {
    *cameraFlagsOut = 0u;
    *postFlagsOut = 0x7800u;
    *visibleFiltersOut = {824u, 0u, 824u, 0u};
    for (;;) {
        u32 chunk = 0u;
        if (!cursor.ReadU32(&chunk)) {
            return false;
        }
        if (chunk == CMwNodArchiveFacadeSentinel) {
            return true;
        }
        switch (chunk) {
        case CPlugBitmapRenderChunkShorts03:
            for (auto &filter : *visibleFiltersOut) {
                if (!cursor.ReadU16(&filter)) return false;
            }
            break;
        case CPlugBitmapRenderChunkSkip08:
            if (!ReadSizedBlock(cursor, 8u)) return false;
            break;
        case CPlugBitmapRenderChunkFloat0a:
        case CPlugBitmapRenderCameraChunkState00:
            if (!cursor.Skip(4u)) return false;
            break;
        case CPlugBitmapRenderChunkWord0d:
        case CPlugBitmapRenderChunkWord0e:
            if (!cursor.ReadU32(postFlagsOut)) return false;
            if (chunk == CPlugBitmapRenderChunkWord0d) *postFlagsOut |= 0x7800u;
            break;
        case CPlugBitmapRenderCameraChunkState01: {
            u32 marker = 0u;
            u32 byteCount = 0u;
            if (!cursor.ReadU32(&marker) || marker != SkipBlockMarker ||
                !cursor.ReadU32(&byteCount) || byteCount != 4u ||
                !cursor.ReadU32(cameraFlagsOut)) return false;
            break;
        }
        case CPlugBitmapRenderChunkClear0b: {
            NodeReference bitmap;
            if (!cursor.Skip(8u) ||
                !ReadNodeReference(cursor, references, &bitmap) ||
                (!bitmap.IsNull() && !bitmap.IsExternal()) ||
                !cursor.Skip(8u)) {
                return false;
            }
            break;
        }
        case CPlugBitmapRenderChunkSub0c: {
            NodeReference sub;
            if (!ReadNodeReference(cursor, references, &sub)) {
                return false;
            }
            if (!sub.IsNull() && !sub.IsExternal()) {
                u32 classId = 0u;
                if (!cursor.ReadU32(&classId) ||
                    classId != TMNF_CLASS_CPlugBitmapRenderSub ||
                    !ParseCPlugBitmapRenderSub(cursor, references)) {
                    return false;
                }
            }
            break;
        }
        default:
            return false;
        }
    }
}

bool ParseBitmapNodeReference(ArchiveCursor &cursor,
                              ShaderArchiveState &state,
                              const GbxBodyReferenceTable &references,
                              const GbxBodyExternalReference **externalImageOut,
                              std::optional<MaterialRenderFileGenDefinition> *
                                      fileGenOut) {
    NodeReference image;
    if (externalImageOut == nullptr ||
        fileGenOut == nullptr ||
        !ReadNodeReference(cursor, references, &image)) {
        return false;
    }
    fileGenOut->reset();
    *externalImageOut = image.external;
    if (image.IsNull() || image.IsExternal()) {
        return true;
    }
    MaterialRenderFileGenDefinition fileGen;
    if (!ReadInternalShaderNode(state, image.index, &fileGen,
                [&](MaterialRenderFileGenDefinition *node) {
                    u32 classId = 0u;
                    return cursor.ReadU32(&classId) && classId == CPlugFileGenClassId &&
                           ParseCPlugFileGen(cursor, node);
                })) {
        return false;
    }
    *fileGenOut = std::move(fileGen);
    return true;
}

bool ParseBitmapRenderNodeBody(ArchiveCursor &cursor,
                                    const GbxBodyReferenceTable &references,
                                    const char *ownerPlainPath,
                                    u32 *renderClassIdOut,
                                    std::optional<
                                            MaterialRenderHemisphereDefinition> *
                                            hemisphereOut,
                                    std::optional<
                                            MaterialRenderLightFromMapDefinition> *
                                            lightFromMapOut,
                                    std::optional<MaterialRenderLightOccDefinition> *
                                            lightOccOut,
                                    std::optional<MaterialRenderWaterDefinition> *
                                            waterOut,
                                    std::optional<u32> *cameraFlagsOut,
                                    std::optional<u32> *cameraPostFlagsOut,
                                    std::optional<std::array<std::uint16_t, 4u>> *
                                            cameraVisibleFiltersOut) {
    if (renderClassIdOut == nullptr || hemisphereOut == nullptr ||
        lightFromMapOut == nullptr || lightOccOut == nullptr ||
        waterOut == nullptr || cameraFlagsOut == nullptr ||
        cameraPostFlagsOut == nullptr || cameraVisibleFiltersOut == nullptr ||
        ownerPlainPath == nullptr) {
        return false;
    }
    cameraFlagsOut->reset();
    cameraPostFlagsOut->reset();
    cameraVisibleFiltersOut->reset();
    u32 classId = 0u;
    if (!cursor.ReadU32(&classId)) {
        return false;
    }
    if (classId == TMNF_CLASS_CPlugBitmapRenderWater) {
        MaterialRenderWaterDefinition water;
        if (!ParseCPlugBitmapRenderWater(
                    cursor, references, ownerPlainPath, &water)) {
            return false;
        }
        *waterOut = water;
        hemisphereOut->reset();
        lightFromMapOut->reset();
        lightOccOut->reset();
    } else if (classId == TMNF_CLASS_CPlugBitmapRenderHemisphere) {
        MaterialRenderHemisphereDefinition hemisphere;
        if (!ParseCPlugBitmapRenderHemisphere(
                    cursor, references, &hemisphere)) {
            return false;
        }
        *hemisphereOut = hemisphere;
        lightFromMapOut->reset();
        lightOccOut->reset();
        waterOut->reset();
    } else if (classId == TMNF_CLASS_CPlugBitmapRenderLightFromMap) {
        MaterialRenderLightFromMapDefinition lightFromMap;
        if (!ParseCPlugBitmapRenderLightFromMap(
                    cursor, references, &lightFromMap)) {
            return false;
        }
        *lightFromMapOut = lightFromMap;
        hemisphereOut->reset();
        lightOccOut->reset();
        waterOut->reset();
    } else if (classId == TMNF_CLASS_CPlugBitmapRenderLightOcc) {
        MaterialRenderLightOccDefinition lightOcc;
        if (!ParseCPlugBitmapRenderLightOcc(
                    cursor, references, ownerPlainPath, &lightOcc)) {
            return false;
        }
        *lightOccOut = std::move(lightOcc);
        hemisphereOut->reset();
        lightFromMapOut->reset();
        waterOut->reset();
    } else if (classId == TMNF_CLASS_CPlugBitmapRenderCamera) {
        u32 cameraFlags = 0u;
        u32 postFlags = 0u;
        std::array<std::uint16_t, 4u> visibleFilters{};
        if (!ParseCPlugBitmapRenderCamera(cursor, references, &cameraFlags,
                                         &postFlags, &visibleFilters)) {
            return false;
        }
        *cameraFlagsOut = cameraFlags;
        *cameraPostFlagsOut = postFlags;
        *cameraVisibleFiltersOut = visibleFilters;
        hemisphereOut->reset();
        lightFromMapOut->reset();
        lightOccOut->reset();
        waterOut->reset();
    } else {
        return false;
    }
    *renderClassIdOut = classId;
    return true;
}

bool ReadBitmapRenderNode(ArchiveCursor &cursor, ShaderArchiveState &state,
                          const GbxBodyReferenceTable &references,
                          const char *ownerPlainPath,
                          MaterialRenderBitmapDefinition *out) {
    NodeReference render;
    if (!ReadNodeReference(cursor, references, &render) || render.IsExternal()) return false;
    if (render.IsNull()) return true;
    ShaderArchiveState::BitmapRender archived;
    if (!ReadInternalShaderNode(state, render.index, &archived,
                [&](ShaderArchiveState::BitmapRender *node) {
                    auto &definition = node->definition;
                    return ParseBitmapRenderNodeBody(cursor, references, ownerPlainPath,
                            &definition.renderClassId, &definition.hemisphere,
                            &definition.lightFromMap, &definition.lightOcc,
                            &definition.water, &definition.cameraRenderFlags,
                            &definition.cameraRenderPostFlags,
                            &definition.cameraRenderVisibleFilters);
                })) return false;
    *out = std::move(archived.definition);
    return true;
}

bool ParseCPlugBitmapBody(ArchiveCursor &cursor,
                      ShaderArchiveState &state,
                      const GbxBodyReferenceTable &references,
                      const char *bitmapPlainPath,
                      MaterialRenderBitmapDefinition *out) {
    if (bitmapPlainPath == nullptr || out == nullptr) return false;
    u32 renderClassId = 0u;
    u32 archivedFlags4c = 0u;
    u32 archivedFlags50 = 0u;
    u32 archivedFlags54 = 0x02000a00u;
    float archivedBumpScale = 1.0f;
    float archivedBumpMipScale = 0.5f;
    u32 archivedBitmapBorderColor = 0u;
    float archivedMipMapLowerAlpha = 0.0f;
    std::vector<float> archivedMipAlphaFadeFactors;
    float archivedBitmapMipMapLodBias = 0.0f;
    std::array<float, 5u> archivedUvTransform{1.0f, 1.0f, 0.0f, 0.0f, 0.0f};
    std::string imagePlainPath;
    std::optional<MaterialRenderFileGenDefinition> fileGen;
    std::optional<MaterialRenderHemisphereDefinition> hemisphere;
    std::optional<MaterialRenderLightFromMapDefinition> lightFromMap;
    std::optional<MaterialRenderLightOccDefinition> lightOcc;
    std::optional<MaterialRenderWaterDefinition> water;
    std::optional<u32> cameraFlags;
    std::optional<u32> cameraPostFlags;
    std::optional<std::array<std::uint16_t, 4u>> cameraVisibleFilters;
    for (;;) {
        u32 chunk = 0u;
        if (!cursor.ReadU32(&chunk)) {
            return false;
        }
        if (chunk == CMwNodArchiveFacadeSentinel) {
            out->renderClassId = renderClassId;
            out->archivedFlags4c = archivedFlags4c;
            out->archivedFlags50 = archivedFlags50;
            out->archivedFlags54 = archivedFlags54;
            out->archivedBumpScale = archivedBumpScale;
            out->archivedBumpMipScale = archivedBumpMipScale;
            out->archivedBitmapBorderColor = archivedBitmapBorderColor;
            out->archivedMipMapLowerAlpha = archivedMipMapLowerAlpha;
            out->archivedMipAlphaFadeFactors = std::move(archivedMipAlphaFadeFactors);
            out->archivedBitmapMipMapLodBias = archivedBitmapMipMapLodBias;
            out->archivedUvTransform = archivedUvTransform;
            out->imagePlainPath = std::move(imagePlainPath);
            out->fileGen = std::move(fileGen);
            out->hemisphere = hemisphere;
            out->lightFromMap = lightFromMap;
            out->lightOcc = lightOcc;
            out->water = water;
            out->cameraRenderFlags = cameraFlags;
            out->cameraRenderPostFlags = cameraPostFlags;
            out->cameraRenderVisibleFilters = cameraVisibleFilters;
            return true;
        }
        switch (chunk) {
        case CPlugBitmapChunkFloat19:
            if (!cursor.ReadF32(&archivedBumpMipScale)) {
                return false;
            }
            break;
        case CPlugBitmapChunkFlags1b:
        case CPlugBitmapChunkFlags1f:
        case CPlugBitmapChunkWord21:
        case CPlugBitmapChunkFlags24:
            if (!cursor.ReadU32(&archivedFlags54)) {
                return false;
            }
            // CPlugBitmap::Chunk (00847290) normalizes the loaded word too.
            if (chunk == CPlugBitmapChunkFlags1b)
                archivedFlags54 = (archivedFlags54 & 0x01fffcffu) | 0x02000200u;
            else if (chunk == CPlugBitmapChunkFlags1f)
                archivedFlags54 = (archivedFlags54 & 0x01ffdfffu) | 0x02000000u;
            else if (chunk == CPlugBitmapChunkWord21)
                archivedFlags54 = (archivedFlags54 & 0x01ffffffu) | 0x02000000u;
            else
                archivedFlags54 &= 0x0fffffffu;
            break;
        case CPlugBitmapChunkEmpty23:
            break;
        case CPlugBitmapChunkWord2e:
            if (!cursor.Skip(4u)) {
                return false;
            }
            break;
        case CPlugBitmapChunkUv1c:
            for (float &value : archivedUvTransform)
                if (!cursor.ReadF32(&value)) return false;
            break;
        case CPlugBitmapChunkShorts1d:
            if (!cursor.Skip(4u)) {
                return false;
            }
            break;
        case CPlugBitmapChunkVec2Array1e: {
            u32 count = 0u;
            if (!cursor.ReadU32(&count) || count > MaxArchiveArrayCount ||
                !cursor.SkipCounted(count, 4u)) {
                return false;
            }
            break;
        }
        case CPlugBitmapChunkFloatArray20: {
            u32 count = 0u;
            if (!cursor.ReadU32(&count) || count > MaxArchiveArrayCount || count > cursor.Remaining() / 4u) return false;
            archivedMipAlphaFadeFactors.resize(count);
            for (float &factor : archivedMipAlphaFadeFactors)
                if (!cursor.ReadF32(&factor)) return false;
            break;
        }
        case CPlugBitmapChunkImage14:
        case CPlugBitmapChunkImage15:
        case CPlugBitmapChunkImage18:
        case CPlugBitmapChunkImage22: {
            const GbxBodyExternalReference *externalImage = nullptr;
            std::optional<MaterialRenderFileGenDefinition> candidateFileGen;
            if (!ParseBitmapNodeReference(
                        cursor, state, references, &externalImage,
                        &candidateFileGen) ||
                !cursor.ReadU32(&archivedFlags4c) ||
                !cursor.ReadU32(&archivedFlags50) ||
                !cursor.ReadF32(&archivedMipMapLowerAlpha) ||
                !cursor.ReadF32(&archivedBumpScale) ||
                !cursor.ReadF32(&archivedBitmapMipMapLodBias) ||
                !cursor.ReadU32(&archivedBitmapBorderColor)) {
                return false;
            }
            if (chunk == CPlugBitmapChunkImage14)
                archivedFlags50 = (archivedFlags50 & 0x7ffffffeu) | 1u;
            else if (chunk == CPlugBitmapChunkImage15)
                archivedFlags50 |= 1u;
            if (externalImage != nullptr) {
                std::string resolved;
                if (!references.ResolvePlainPathForReference(
                            bitmapPlainPath, *externalImage, &resolved) ||
                    (!imagePlainPath.empty() &&
                     imagePlainPath != resolved)) {
                    return false;
                }
                imagePlainPath = std::move(resolved);
            }
            if (candidateFileGen) {
                if (fileGen && (fileGen->kind != candidateFileGen->kind ||
                                fileGen->integerParameters !=
                                        candidateFileGen->integerParameters ||
                                fileGen->vectorParameters !=
                                        candidateFileGen->vectorParameters ||
                                fileGen->floatParameters !=
                                        candidateFileGen->floatParameters ||
                                fileGen->pixelBytes != candidateFileGen->pixelBytes)) {
                    return false;
                }
                fileGen = std::move(candidateFileGen);
            }
            // ArchivePixelUpdateOld22 (00847020) selects the payload by the
            // update byte, independently of a null/external/inline image.
            const u32 pixelUpdate = (archivedFlags4c >> 8u) & 0xffu;
            if (pixelUpdate == 4u) {
                MaterialRenderBitmapDefinition candidate;
                if (!ReadBitmapRenderNode(cursor, state, references, bitmapPlainPath, &candidate) ||
                    (renderClassId != 0u && candidate.renderClassId != 0u &&
                     renderClassId != candidate.renderClassId)) return false;
                if (candidate.renderClassId != 0u) renderClassId = candidate.renderClassId;
                if (candidate.hemisphere) hemisphere = candidate.hemisphere;
                if (candidate.lightFromMap) lightFromMap = candidate.lightFromMap;
                if (candidate.lightOcc) lightOcc = std::move(candidate.lightOcc);
                if (candidate.water) water = candidate.water;
                if (candidate.cameraRenderFlags) cameraFlags = candidate.cameraRenderFlags;
                if (candidate.cameraRenderPostFlags) cameraPostFlags = candidate.cameraRenderPostFlags;
                if (candidate.cameraRenderVisibleFilters) cameraVisibleFilters = candidate.cameraRenderVisibleFilters;
            } else if (pixelUpdate == 5u || pixelUpdate == 7u || pixelUpdate == 8u) {
                // These carry shader/specular/palette data, not render nodes.
                return false;
            }
            break;
        }
        case CPlugBitmapChunkUv25:
            if (!cursor.Skip(24u)) {
                return false;
            }
            break;
        case CPlugBitmapChunkInt2_28:
            if (!cursor.Skip(8u)) {
                return false;
            }
            break;
        case CPlugBitmapChunkEmpty30:
            break;
        default:
            return false;
        }
    }
}

bool ParseCPlugBitmap(const unsigned char *bytes, u32 byteCount,
                      const char *bitmapPlainPath, MaterialRenderBitmapDefinition *out) {
    u32 classId = 0u;
    GbxBodyReferenceTable references;
    if (bytes == nullptr || out == nullptr || !GbxBodyOffsetReader::TryParseWithReferences(
                bytes, byteCount, &classId, &references) || classId != TMNF_CLASS_CPlugBitmap)
        return false;
    ArchiveCursor cursor(bytes, byteCount, references.bodyOffset);
    ShaderArchiveState state;
    try {
        auto decoded = *out;
        if (!ParseCPlugBitmapBody(cursor, state, references, bitmapPlainPath, &decoded) ||
            cursor.Remaining() != 0u) return false;
        *out = std::move(decoded);
        return true;
    } catch (const std::bad_alloc &) {
        return false;
    }
}

bool ResolveWaterClearBitmapColor(
        const CPlugFilePack &pack,
        MaterialRenderWaterDefinition *water) {
    if (water == nullptr || water->clearBitmapPlainPath.empty()) {
        return true;
    }
    char bitmapSelectedPath[512]{};
    if (!pack.SelectedPathForPlainRef(
                water->clearBitmapPlainPath.c_str(), bitmapSelectedPath,
                sizeof(bitmapSelectedPath))) {
        return false;
    }
    ByteBuffer bitmapBytes;
    if (!pack.ExtractPathWithStreamFeedbackStrict(
                bitmapSelectedPath, &bitmapBytes) || bitmapBytes.Empty() ||
        bitmapBytes.Size() > UINT32_MAX) {
        return false;
    }
    MaterialRenderBitmapDefinition bitmap;
    if (!ParseCPlugBitmap(
                bitmapBytes.Data(), static_cast<u32>(bitmapBytes.Size()),
                water->clearBitmapPlainPath.c_str(), &bitmap) ||
        bitmap.imagePlainPath.empty()) {
        return false;
    }
    const auto &imagePlainPath = bitmap.imagePlainPath;
    char imageSelectedPath[512]{};
    if (!pack.SelectedPathForPlainRef(
                imagePlainPath.c_str(), imageSelectedPath,
                sizeof(imageSelectedPath))) {
        // The image may be a loose GameData file (Speed's and Rally's
        // WaterFog.tga are): the scene resolves the clear color from it.
        water->clearBitmapImagePlainPath = imagePlainPath;
        water->clearBitmapFlags4c = bitmap.archivedFlags4c;
        water->clearBitmapFlags50 = bitmap.archivedFlags50;
        return false;
    }
    const CPlugFileFidContainer_SFileDesc *descriptor =
            pack.FindFileDescByPath(imageSelectedPath);
    if (descriptor == nullptr ||
        (descriptor->classId != TMNF_CLASS_CPlugFileTga &&
         descriptor->classId != TMNF_CLASS_CPlugFileDds)) {
        return false;
    }
    ByteBuffer imageBytes;
    if (!pack.ExtractPath(imageSelectedPath, &imageBytes)) {
        return false;
    }
    std::optional<TgaFormat::RgbaImage> image =
            descriptor->classId == TMNF_CLASS_CPlugFileDds
            ? DdsFormat::DecodeRgba(imageBytes.Data(), imageBytes.Size())
            : TgaFormat::DecodeRgba(imageBytes.Data(), imageBytes.Size());
    if (!image || image->width == 0u || image->height == 0u) {
        return false;
    }
    water->clearBitmapImagePlainPath = imagePlainPath;
    water->clearBitmapFlags4c = bitmap.archivedFlags4c;
    water->clearBitmapFlags50 = bitmap.archivedFlags50;
    const u32 x = NativeBitmapClear::PixelCoordinate(image->width, water->clearBitmapUv[0]);
    const u32 y = NativeBitmapClear::PixelCoordinate(image->height, water->clearBitmapUv[1]);
    const std::size_t offset =
            (static_cast<std::size_t>(y) * image->width + x) * 4u;
    const auto &pixels = image->pixels;
    water->clearColor =
            static_cast<u32>(pixels[offset + 3u]) << 24u |
            static_cast<u32>(pixels[offset + 0u]) << 16u |
            static_cast<u32>(pixels[offset + 1u]) << 8u |
            static_cast<u32>(pixels[offset + 2u]);
    return true;
}

bool ResolveBitmapImage(const CPlugFilePack &pack, MaterialRenderBitmapDefinition *out);

bool DecodeExternalBitmap(
        const CPlugFilePack &pack,
        const GbxBodyReferenceTable &references,
        const char *ownerPlainPath,
        const GbxBodyExternalReference &reference,
        std::string samplerName,
        MaterialRenderBitmapDefinition *out) {
    if (ownerPlainPath == nullptr || out == nullptr) {
        return false;
    }
    std::string plainPath;
    if (!references.ResolvePlainPathForReference(
                ownerPlainPath, reference, &plainPath)) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr, "bitmap path resolve failure owner=%s ref=%s node=%u\n",
                         ownerPlainPath, reference.name.c_str(),
                         reference.nodeIndex);
        }
        return false;
    }
    char selectedPath[512]{};
    if (!pack.SelectedPathForPlainRef(
                plainPath.c_str(), selectedPath, sizeof(selectedPath))) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr, "bitmap select failure path=%s\n",
                         plainPath.c_str());
        }
        return false;
    }
    const CPlugFileFidContainer_SFileDesc *descriptor =
            pack.FindFileDescByPath(selectedPath);
    if (descriptor == nullptr ||
        descriptor->classId != TMNF_CLASS_CPlugBitmap) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "bitmap descriptor failure path=%s selected_path=%s descriptor=%p class=0x%08x\n",
                         plainPath.c_str(), selectedPath,
                         static_cast<const void *>(descriptor),
                         descriptor != nullptr ? descriptor->classId : 0u);
        }
        return false;
    }
    MaterialRenderBitmapDefinition bitmap;
    bitmap.samplerName = std::move(samplerName);
    bitmap.plainPath = plainPath;
    bitmap.selectedPath = selectedPath;
    bitmap.bitmapClassId = descriptor->classId;
    ByteBuffer bitmapBytes;
    const bool extracted = pack.ExtractPathWithStreamFeedbackStrict(
            selectedPath, &bitmapBytes);
    const bool sized = extracted && !bitmapBytes.Empty() &&
            bitmapBytes.Size() <= UINT32_MAX;
    const bool parsed = sized &&
            ParseCPlugBitmap(bitmapBytes.Data(),
                             static_cast<u32>(bitmapBytes.Size()),
                             plainPath.c_str(), &bitmap);
    if (!extracted || !sized || !parsed) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "bitmap render failure extracted=%d sized=%d parsed=%d path=%s selected_path=%s bytes=%zu\n",
                         extracted, sized, parsed, plainPath.c_str(),
                         selectedPath, bitmapBytes.Size());
        }
        *out = std::move(bitmap);
        return true;
    }
    if (!ResolveBitmapImage(pack, &bitmap)) return false;
    *out = std::move(bitmap);
    return true;
}

namespace {
// Images already resolved, by pack and path: many materials use one texture, and each took a copy of its file.
// Held weakly: an image lives as long as a material uses it, as before.
std::mutex resolvedImagesMutex;
std::map<std::tuple<const void *, std::string, std::string>, std::weak_ptr<const MaterialRenderImageDefinition>>
        resolvedImages;
}  // namespace

bool ResolveBitmapImage(const CPlugFilePack &pack, MaterialRenderBitmapDefinition *out) {
    auto &bitmap = *out;
    const auto &plainPath = bitmap.plainPath;
    std::string imagePlainPath = bitmap.imagePlainPath;
    if (bitmap.lightOcc &&
        std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        std::fprintf(stderr,
                     "bitmap LightOcc path=%s extent=%g underBlend=%g source=%s\n",
                     plainPath.c_str(), bitmap.lightOcc->projectionExtent,
                     bitmap.lightOcc->underBlend,
                     bitmap.lightOcc->sourceBitmapPlainPath.c_str());
    }
    if (bitmap.water &&
        !ResolveWaterClearBitmapColor(pack, &*bitmap.water)) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "water clear bitmap failure path=%s clear=%s\n",
                         plainPath.c_str(),
                         bitmap.water->clearBitmapPlainPath.c_str());
        }
    }
    if (!imagePlainPath.empty()) {
        char imageSelectedPath[512]{};
        if (!pack.SelectedPathForPlainRef(
                    imagePlainPath.c_str(), imageSelectedPath,
                    sizeof(imageSelectedPath))) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr, "image select failure path=%s bitmap=%s\n",
                             imagePlainPath.c_str(), plainPath.c_str());
            std::string candidate = imagePlainPath;
            if (candidate.size() >= 4u) {
                candidate.replace(candidate.size() - 4u, 4u, ".tga");
                char candidateSelected[512]{};
                const bool candidateFound = pack.SelectedPathForPlainRef(
                        candidate.c_str(), candidateSelected,
                        sizeof(candidateSelected));
                std::fprintf(stderr,
                             "image tga candidate found=%d path=%s selected_path=%s\n",
                             candidateFound, candidate.c_str(),
                             candidateSelected);
            }
        }
            return true;
        }
        const auto cacheKey = std::make_tuple(static_cast<const void *>(&pack), imagePlainPath,
                                              std::string(imageSelectedPath));
        {
            const std::lock_guard<std::mutex> lock(resolvedImagesMutex);
            const auto found = resolvedImages.find(cacheKey);
            if (found != resolvedImages.end()) {
                if (auto alive = found->second.lock()) {
                    bitmap.image = std::move(alive);
                    return true;
                }
            }
        }
        const CPlugFileFidContainer_SFileDesc *imageDescriptor =
                pack.FindFileDescByPath(imageSelectedPath);
        if (imageDescriptor != nullptr &&
            (imageDescriptor->classId == TMNF_CLASS_CPlugFileTga ||
             imageDescriptor->classId == TMNF_CLASS_CPlugFileDds)) {
            ByteBuffer imageBytes;
            if (!pack.ExtractPath(imageSelectedPath, &imageBytes)) {
                if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                    std::fprintf(stderr,
                                 "image extract failure path=%s selected_path=%s\n",
                                 imagePlainPath.c_str(), imageSelectedPath);
                }
                return false;
            }
            // The file stays encoded: renderers decode its texels on the
            // GPU. Its acceptance and level sizes are those of
            // DdsFormat::DecodeRgbaMipChain / TgaFormat::DecodeRgba.
            const bool ddsImage = imageDescriptor->classId == TMNF_CLASS_CPlugFileDds;
            const auto kind = ddsImage ? EncodedTexture::Kind::Dds : EncodedTexture::Kind::Tga;
            const auto probed = EncodedTexture::Probe(kind, imageBytes.Data(), imageBytes.Size());
            if (probed) {
                try {
                    auto image =
                            std::make_shared<MaterialRenderImageDefinition>();
                    image->plainPath = std::move(imagePlainPath);
                    image->selectedPath = imageSelectedPath;
                    image->width = static_cast<std::uint16_t>(probed->levels.front().width);
                    image->height = static_cast<std::uint16_t>(probed->levels.front().height);
                    image->nativeBlendFromOpacityEligible =
                            ddsImage
                            ? NativeDdsBlendFromOpacityEligible(
                                      imageBytes.Data(), imageBytes.Size(), 0u)
                            : NativeTgaBlendFromOpacityEligible(
                                      imageBytes.Data(), imageBytes.Size());
                    if (ddsImage) {
                        image->mipLevels.reserve(probed->levels.size());
                        for (std::size_t index = 0u;
                             index < probed->levels.size(); ++index) {
                            MaterialRenderImageDefinition::MipLevel mipLevel;
                            mipLevel.width = static_cast<std::uint16_t>(probed->levels[index].width);
                            mipLevel.height = static_cast<std::uint16_t>(probed->levels[index].height);
                            mipLevel.nativeBlendFromOpacityEligible =
                                    index <= UINT32_MAX
                                    ? NativeDdsBlendFromOpacityEligible(
                                              imageBytes.Data(),
                                              imageBytes.Size(),
                                              static_cast<u32>(index))
                                    : std::nullopt;
                            image->mipLevels.push_back(std::move(mipLevel));
                        }
                    }
                    image->encoded = std::make_shared<const std::vector<std::uint8_t>>(
                            imageBytes.Data(), imageBytes.Data() + imageBytes.Size());
                    image->encodedKind = static_cast<std::uint8_t>(kind);
                    {
                        const std::lock_guard<std::mutex> lock(resolvedImagesMutex);
                        static std::size_t inserted = 0u;
                        if (++inserted % 256u == 0u)  // (now and then: the images no material uses any more)
                            for (auto entry = resolvedImages.begin(); entry != resolvedImages.end();)
                                entry = entry->second.expired() ? resolvedImages.erase(entry) : std::next(entry);
                        resolvedImages[cacheKey] = image;
                    }
                    bitmap.image = std::move(image);
                } catch (const std::bad_alloc &) {
                    return false;
                }
            } else if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                std::fprintf(stderr,
                             "image decode failure path=%s selected_path=%s bytes=%zu\n",
                             imagePlainPath.c_str(), imageSelectedPath,
                             imageBytes.Size());
            }
        } else if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "image descriptor failure path=%s selected_path=%s descriptor=%p class=0x%08x\n",
                         imagePlainPath.c_str(), imageSelectedPath,
                         static_cast<const void *>(imageDescriptor),
                         imageDescriptor != nullptr ? imageDescriptor->classId
                                                    : 0u);
        }
    }
    return true;
}

bool ParseGpuFxArray(ArchiveCursor &cursor, ArchiveIdState &ids,
        std::vector<MaterialRenderGpuFxParameterDefinition> *parameters) {
    u32 count = 0u;
    if (!cursor.ReadU32(&count) || count > MaxArchiveArrayCount) {
        return false;
    }
    for (u32 index = 0u; index < count; ++index) {
        MaterialRenderGpuFxParameterDefinition parameter;
        u32 registerCount = 0u;
        u32 archivedBit1 = 0u;
        if (!ids.ReadText(cursor, &parameter.name) ||
            !cursor.ReadU32(&parameter.componentCount) ||
            !cursor.ReadU32(&registerCount) ||
            !cursor.ReadU32(&archivedBit1) || archivedBit1 > 1u ||
            parameter.componentCount > 4u || registerCount > 1023u) {
            return false;
        }
        try {
            // Archive clears IsDefault (bit 0), independently of bit 1.
            // SGpuFx's allocation zeroes unused float4 components.
            parameter.values.resize(registerCount);
            for (auto &value : parameter.values) {
                for (u32 component = 0u; component < parameter.componentCount; ++component) {
                    if (!cursor.ReadF32(&value[component])) return false;
                }
            }
            if (parameters != nullptr) parameters->push_back(std::move(parameter));
        } catch (const std::bad_alloc &) {
            return false;
        }
    }
    return true;
}

bool ParseCPlugMaterialCustom(
        ArchiveCursor &cursor,
        ArchiveIdState &ids,
        const GbxBodyReferenceTable &references,
        const CPlugFilePack &pack,
        const char *materialPlainPath,
        MaterialRenderDefinition *definition,
        std::vector<MaterialRenderGpuFxParameterDefinition> *gpuFxParameters = nullptr,
        std::map<std::string, bool> *samplerSkipParameters = nullptr) {
    std::map<std::string, std::string> bitmapParameters;
    std::vector<MaterialRenderBitmapDefinition> customBitmaps;
    for (;;) {
        u32 chunk = 0u;
        if (!cursor.ReadU32(&chunk)) {
            return false;
        }
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr, "material custom chunk offset=0x%x id=0x%08x\n",
                         cursor.Offset() - 4u, chunk);
        }
        if (chunk == CMwNodArchiveFacadeSentinel) {
            for (const auto &[sampler, path] : bitmapParameters) {
                if (!definition->InheritShaderBitmapParameter(sampler, path)) {
                    return false;
                }
            }
            for (auto &bitmap : customBitmaps) {
                if (!definition->AppendBitmap(std::move(bitmap))) return false;
            }
            return true;
        }
        switch (chunk) {
        case CPlugMaterialCustomChunkIntArray:
            if (!SkipU32Array(cursor)) {
                return false;
            }
            break;
        case CPlugMaterialCustomChunkBitmaps: {
            u32 count = 0u;
            if (!cursor.ReadU32(&count) || count > MaxArchiveArrayCount) {
                return false;
            }
            for (u32 index = 0u; index < count; ++index) {
                std::string sampler;
                u32 ignored = 0u;
                NodeReference bitmap;
                MaterialRenderBitmapDefinition decodedBitmap;
                std::string bitmapParameterPath;
                const bool readSampler = ids.ReadText(cursor, &sampler);
                const bool readIgnored = readSampler && cursor.ReadU32(&ignored);
                const bool readBitmap = readIgnored &&
                        ReadNodeReference(cursor, references, &bitmap);
                const bool validBitmap = readBitmap && !bitmap.IsNull() &&
                        bitmap.IsExternal();
                if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                    std::fprintf(stderr,
                                 "material bitmap[%u] offset=0x%x sampler=%s ignored=0x%08x node=%u external=%d stages=%d%d%d%d\n",
                                 index, cursor.Offset(), sampler.c_str(), ignored,
                                 bitmap.index, bitmap.IsExternal(), readSampler,
                                 readIgnored, readBitmap, validBitmap);
                }
                if (!readBitmap) {
                    return false;
                }
                if (bitmap.IsNull()) {
                    decodedBitmap.samplerName = sampler;
                } else {
                    if (!validBitmap || !references.ResolvePlainPathForReference(
                                materialPlainPath, *bitmap.external,
                                &bitmapParameterPath)) {
                        return false;
                    }
                    char selectedPath[512]{};
                    if (pack.SelectedPathForPlainRef(bitmapParameterPath.c_str(),
                                selectedPath, sizeof(selectedPath))) {
                        bitmapParameterPath = selectedPath;
                        if (!DecodeExternalBitmap(pack, references,
                                    materialPlainPath, *bitmap.external,
                                    sampler, &decodedBitmap)) {
                            return false;
                        }
                    } else {
                        // ApplyFidParameters (0085cc00) records SBitmap even
                        // for a missing file, but keeps the authored bitmap.
                        decodedBitmap.samplerName = sampler;
                    }
                }
                try {
                    // UpdateFidParameters adds this array in order; AddParam
                    // replaces an earlier parameter with the same sampler.
                    bitmapParameters.insert_or_assign(
                            decodedBitmap.samplerName,
                            std::move(bitmapParameterPath));
                    const auto existing = std::find_if(customBitmaps.begin(), customBitmaps.end(),
                            [&](const auto &value) { return value.samplerName == decodedBitmap.samplerName; });
                    if (existing == customBitmaps.end()) customBitmaps.push_back(std::move(decodedBitmap));
                    else *existing = std::move(decodedBitmap);
                } catch (const std::bad_alloc &) {
                    return false;
                }
            }
            break;
        }
        case CPlugMaterialCustomChunkGpuFx:
            if (!ParseGpuFxArray(cursor, ids, gpuFxParameters) ||
                !ParseGpuFxArray(cursor, ids, gpuFxParameters)) {
                return false;
            }
            break;
        case CPlugMaterialCustomChunkBitmapSkip: {
            u32 count = 0u;
            if (!cursor.ReadU32(&count) || count > MaxArchiveArrayCount) {
                return false;
            }
            for (u32 index = 0u; index < count; ++index) {
                std::string sampler;
                u32 skip = 0u;
                if (!ids.ReadText(cursor, &sampler) ||
                    !cursor.ReadU32(&skip) || skip > 1u) {
                    return false;
                }
                // UpdateFidParameters publishes only enabled skip entries;
                // an archived false value cannot replace an earlier true.
                if (samplerSkipParameters != nullptr && skip != 0u) {
                    try {
                        samplerSkipParameters->insert_or_assign(std::move(sampler), skip != 0u);
                    } catch (const std::bad_alloc &) {
                        return false;
                    }
                }
            }
            break;
        }
        case CPlugMaterialCustomChunkFlags: {
            u32 shaderFlags = 0u;
            u32 shaderApplyFlags = 0u;
            u32 requirementFlags[2]{};
            std::uint16_t visibleAccept = 0u;
            std::uint16_t visibleReject = 0u;
            if (!cursor.ReadU32(&shaderFlags) ||
                !cursor.ReadU32(&shaderApplyFlags) ||
                !cursor.ReadU32(&requirementFlags[0]) ||
                !cursor.ReadU32(&requirementFlags[1]) ||
                ((shaderFlags & 1u) != 0u &&
                 (!cursor.ReadU16(&visibleAccept) ||
                  !cursor.ReadU16(&visibleReject)))) {
                return false;
            }
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                std::fprintf(stderr,
                             "material custom flags shader=0x%08x "
                             "apply=0x%08x requirement=0x%08x,0x%08x "
                             "visible=0x%04x,0x%04x\n",
                             shaderFlags, shaderApplyFlags,
                             requirementFlags[0], requirementFlags[1],
                             visibleAccept, visibleReject);
            }
            definition->InheritShaderFlagsParameter({
                    shaderFlags, shaderApplyFlags,
                    static_cast<u32>(visibleAccept) |
                            (static_cast<u32>(visibleReject) << 16u),
                    requirementFlags[0], requirementFlags[1]});
            if ((shaderFlags & 0x80000000u) == 0u) {
                definition->InheritEffectiveShaderRequirementOverride(
                        shaderFlags, requirementFlags[0]);
                definition->InheritShaderStateSnapshot(
                        requirementFlags[0], requirementFlags[1]);
                definition->InheritShaderVisibleFilter(visibleAccept, visibleReject);
                definition->InheritShaderDepthBiasExtra((shaderFlags & 2u) != 0u);
                // CPlugFileVHlsl::ApplyFidParameters (0087edd0) enables
                // DGbxVGenCodePC3_TransTreeMip from this custom parameter.
                definition->InheritShaderTransTreeMip(
                        (shaderFlags & 0x40u) != 0u &&
                        (requirementFlags[0] & 0x200u) != 0u);
            }
            break;
        }
        case CPlugMaterialCustomChunkFloats: {
            u32 marker = 0u;
            u32 byteCount = 0u;
            if (!cursor.ReadU32(&marker) || marker != SkipBlockMarker ||
                !cursor.ReadU32(&byteCount) || byteCount > cursor.Remaining() ||
                !cursor.Skip(byteCount)) {
                return false;
            }
            break;
        }
        case CPlugMaterialCustomChunkLegacySkip:
            if (!ReadSizedBlock(cursor, 4u)) {
                return false;
            }
            break;
        default:
            return false;
        }
    }
}

bool ReadExternalOrNullNodeReference(
        ArchiveCursor &cursor,
        const GbxBodyReferenceTable &references) {
    NodeReference reference;
    return ReadNodeReference(cursor, references, &reference) &&
           (reference.IsNull() || reference.IsExternal());
}

bool ReadExternalOrNullNodeReferenceArray(
        ArchiveCursor &cursor,
        const GbxBodyReferenceTable &references) {
    u32 count = 0u;
    if (!cursor.ReadU32(&count) || count > MaxArchiveArrayCount) {
        return false;
    }
    for (u32 index = 0u; index < count; ++index) {
        if (!ReadExternalOrNullNodeReference(cursor, references)) {
            return false;
        }
    }
    return true;
}

bool ParseShaderPassGpuPipeline(
        ArchiveCursor &cursor,
        ShaderArchiveState &state,
        const GbxBodyReferenceTable &references,
        const char *shaderPlainPath,
        const char *pipelineName,
        MaterialRenderShaderProgramDefinition *out,
        NodeReference *reference) {
    u32 usesFileReference = 0u;
    NodeReference script;
    if (out == nullptr || !cursor.ReadU32(&usesFileReference) ||
        usesFileReference > 1u ||
        !ReadNodeReference(cursor, references, &script)) {
        return false;
    }
    MaterialRenderShaderProgramDefinition decoded;
    decoded.usesFileReference = usesFileReference != 0u;
    *reference = script;
    const bool inlineProgram = !script.IsNull() && !script.IsExternal();
    if (inlineProgram) {
        ShaderArchiveState::Program program;
        if (usesFileReference != 0u ||
            !ReadInternalShaderNode(state, script.index, &program,
                    [&](ShaderArchiveState::Program *node) {
                        if (!cursor.ReadU32(&node->classId)) return false;
                        switch (node->classId) {
                        case TMNF_CLASS_CPlugFileGPU:
                        case TMNF_CLASS_CPlugFileGPUV:
                        case TMNF_CLASS_CPlugFileGPUP:
                        case TMNF_CLASS_CPlugFileVHlsl:
                        case CPlugFilePHlslClassId:
                        case CPlugFileVshClassId:
                        case CPlugFilePshClassId:
                            // CPlugFileText::Archive (00898f90) writes one
                            // length-prefixed byte string, not facade chunks.
                            return cursor.ReadString(&node->source, cursor.Remaining());
                        default:
                            return false;
                        }
                    })) {
            return false;
        }
        decoded.classId = program.classId;
        decoded.source = std::move(program.source);
    }
    decoded.outputAlphaTextureApplyIndex =
            MaterialRenderOutputAlphaTextureApplyIndex(
                    !script.IsNull(), decoded.classId, decoded.source,
                    inlineProgram);
    if (script.IsNull()) {
        *out = std::move(decoded);
        return true;
    }
    u32 loadFxCount = 0u;
    if (!cursor.ReadU32(&loadFxCount) ||
        loadFxCount > MaxArchiveArrayCount) {
        return false;
    }
    try {
        decoded.loads.reserve(loadFxCount);
    } catch (const std::bad_alloc &) {
        return false;
    }
    for (u32 index = 0u; index < loadFxCount; ++index) {
        MaterialRenderShaderLoadDefinition load;
        if (!state.ids.ReadText(cursor, &load.name)) {
            return false;
        }
        for (u32 &word : load.descriptorWords) {
            if (!cursor.ReadU32(&word)) {
                return false;
            }
        }
        try {
            decoded.loads.push_back(std::move(load));
        } catch (const std::bad_alloc &) {
            return false;
        }
    }
    u32 valueCount = 0u;
    if (!cursor.ReadU32(&valueCount) || valueCount > MaxArchiveArrayCount) {
        return false;
    }
    try {
        decoded.values.resize(valueCount);
    } catch (const std::bad_alloc &) {
        return false;
    }
    for (std::array<float, 4u> &value : decoded.values) {
        for (float &component : value) {
            if (!cursor.ReadF32(&component)) {
                return false;
            }
        }
    }
    if (std::getenv("FOREVERVIEWER_SHADER_LOADS") != nullptr &&
        shaderPlainPath != nullptr && pipelineName != nullptr) {
        std::fprintf(stderr,
                     "shader loads shader=%s stage=%s ids=%zu values=%zu",
                     shaderPlainPath, pipelineName,
                     decoded.loads.size(), decoded.values.size());
        for (const MaterialRenderShaderLoadDefinition &load : decoded.loads) {
            std::fprintf(stderr, " %s=(%08x,%08x,%08x,%08x)",
                         load.name.c_str(), load.descriptorWords[0],
                         load.descriptorWords[1], load.descriptorWords[2],
                         load.descriptorWords[3]);
        }
        for (std::size_t index = 0u; index < decoded.values.size(); ++index) {
            const std::array<float, 4u> &value = decoded.values[index];
            std::fprintf(stderr, " value%zu=(%.9g,%.9g,%.9g,%.9g)", index,
                         value[0], value[1], value[2], value[3]);
        }
        std::fputc('\n', stderr);
    }
    *out = std::move(decoded);
    return true;
}

bool ResolveShaderPassProgram(
        const CPlugFilePack *pack,
        const GbxBodyReferenceTable &references,
        const char *shaderPlainPath,
        const GbxBodyExternalReference *reference,
        MaterialRenderShaderProgramDefinition *program) {
    if (pack == nullptr || reference == nullptr || shaderPlainPath == nullptr) return true;
    if (!references.ResolvePlainPathForReference(shaderPlainPath, *reference,
                                                  &program->plainPath)) return false;
    char selectedPath[512]{};
    if (!pack->SelectedPathForPlainRef(program->plainPath.c_str(), selectedPath,
                                       sizeof(selectedPath))) return false;
    const auto *descriptor = pack->FindFileDescByPath(selectedPath);
    ByteBuffer bytes;
    if (descriptor == nullptr || !pack->ExtractPath(selectedPath, &bytes)) return false;
    try {
        program->selectedPath = selectedPath;
        program->classId = descriptor->classId;
        CClassicBufferMemory buffer;
        buffer.Attach(bytes.Data(), bytes.Size());
        CPlugFileText text;
        // The FID keeps its logical name; the pack descriptor may be a hash.
        if (!bytes.Empty() && !(CSystemFileName::IsExtension(CFastStringInt(program->plainPath.c_str()), ".cry")
                    ? text.ImportFromBufferCry(buffer) : text.ImportFromBuffer(buffer))) return false;
        program->source = text.Text().String();
        program->outputAlphaTextureApplyIndex = MaterialRenderOutputAlphaTextureApplyIndex(
                true, program->classId, program->source, true);
    } catch (const std::bad_alloc &) {
        return false;
    }
    return true;
}

bool ParseCPlugShaderPass(
        ArchiveCursor &cursor,
        ShaderArchiveState &state,
        const GbxBodyReferenceTable &references,
        const char *shaderPlainPath,
        ShaderArchiveState::Pass *out) {
    if (out == nullptr) {
        return false;
    }
    ShaderArchiveState::Pass archived;
    auto &decoded = archived.definition;
    for (;;) {
        u32 chunk = 0u;
        if (!cursor.ReadU32(&chunk)) {
            return false;
        }
        if (chunk == CMwNodArchiveFacadeSentinel) {
            *out = std::move(archived);
            return true;
        }
        switch (chunk) {
        case CPlugShaderPassChunkBitmapSamplers:
            if (!ReadExternalOrNullNodeReferenceArray(
                        cursor, references)) {
                return false;
            }
            break;
        case CPlugShaderPassChunkRenderState:
            if (!cursor.ReadU32(&decoded.renderState)) {
                return false;
            }
            break;
        case CPlugShaderPassChunkPipelines: {
            u32 idCount = 0u;
            if (!cursor.ReadU32(&idCount) ||
                idCount > MaxArchiveArrayCount) {
                return false;
            }
            for (u32 index = 0u; index < idCount; ++index) {
                std::string id;
                if (!state.ids.ReadText(cursor, &id)) {
                    return false;
                }
                try {
                    decoded.parameterIds.push_back(std::move(id));
                } catch (const std::bad_alloc &) {
                    return false;
                }
            }
            if (!ParseShaderPassGpuPipeline(
                        cursor, state, references, shaderPlainPath,
                        "vertex", &decoded.vertexProgram, &archived.programReferences[0]) ||
                !ParseShaderPassGpuPipeline(
                        cursor, state, references, shaderPlainPath,
                        "pixel", &decoded.pixelProgram, &archived.programReferences[1])) {
                return false;
            }
            break;
        }
        default:
            return false;
        }
    }
}

bool ReadShaderPassNodeReferenceArray(
        ArchiveCursor &cursor,
        ShaderArchiveState &state,
        const GbxBodyReferenceTable &references,
        const CPlugFilePack *pack,
        const char *shaderPlainPath,
        std::vector<MaterialRenderShaderPassDefinition> *out,
        bool *complete) {
    if (out == nullptr || complete == nullptr) {
        return false;
    }
    *complete = true;
    u32 count = 0u;
    if (!cursor.ReadU32(&count) || count > MaxArchiveArrayCount) {
        return false;
    }
    for (u32 index = 0u; index < count; ++index) {
        NodeReference pass;
        if (!ReadNodeReference(cursor, references, &pass)) {
            return false;
        }
        if (pass.IsNull() || pass.IsExternal()) {
            *complete = false;
            continue;
        }
        ShaderArchiveState::Pass archived;
        if (!ReadInternalShaderNode(state, pass.index, &archived,
                    [&](ShaderArchiveState::Pass *node) {
                        u32 classId = 0u;
                        // Cache archive state, not pack-dependent program data.
                        return cursor.ReadU32(&classId) && classId == TMNF_CLASS_CPlugShaderPass &&
                               ParseCPlugShaderPass(cursor, state, references,
                                                    shaderPlainPath, node);
                    }) ||
            !ResolveShaderPassProgram(pack, references, shaderPlainPath,
                                      archived.programReferences[0].external, &archived.definition.vertexProgram) ||
            !ResolveShaderPassProgram(pack, references, shaderPlainPath,
                                      archived.programReferences[1].external, &archived.definition.pixelProgram)) {
            return false;
        }
        if (pack != nullptr && shaderPlainPath != nullptr &&
            std::getenv("FOREVERVIEWER_SHADER_PIPELINES") != nullptr) {
            for (unsigned stage = 0u; stage != 2u; ++stage) {
                const auto &program = stage == 0u ? archived.definition.vertexProgram
                                                  : archived.definition.pixelProgram;
                const auto &reference = archived.programReferences[stage];
                std::fprintf(stderr,
                             "shader pipeline shader=%s stage=%s file_ref=%u script=%s node=%u bytes=%zu\n",
                             shaderPlainPath, stage == 0u ? "vertex" : "pixel",
                             static_cast<u32>(program.usesFileReference),
                             !program.plainPath.empty() ? program.plainPath.c_str()
                                     : (reference.IsNull() ? "<null>"
                                             : (reference.IsExternal() ? "<unresolved>" : "<inline>")),
                             reference.index,
                             program.source.size());
            }
        }
        try {
            out->push_back(std::move(archived.definition));
        } catch (const std::bad_alloc &) {
            return false;
        }
    }
    return true;
}

bool ReadFunctionShaderNode(
        ArchiveCursor &cursor, ShaderArchiveState &state,
        const GbxBodyReferenceTable &references, u32 index,
        const char *sourcePlainPath, const char *selectedPath,
        ShaderArchiveState::Functions *out);

bool ParseFunctionShaderNode(
        ArchiveCursor &cursor,
        ShaderArchiveState &state,
        const GbxBodyReferenceTable &references,
        u32 classId,
        const char *sourcePlainPath,
        const char *selectedPath,
        std::vector<MaterialRenderShaderUvFunctionDefinition> *out) {
    std::vector<MaterialRenderShaderUvFunctionDefinition> discarded;
    if (out == nullptr) out = &discarded;
    MaterialRenderShaderUvFunctionDefinition decoded;
    if (sourcePlainPath != nullptr) decoded.sourcePlainPath = sourcePlainPath;
    if (selectedPath != nullptr) decoded.selectedPath = selectedPath;
    decoded.hasLayerBinding = classId == TMNF_CLASS_CFuncShaderLayerUV;
    const auto applySignalDefaults = [&decoded](u32 signalFlags) {
        const u32 oldType = decoded.signalFlags & 0xffu;
        decoded.signalFlags = signalFlags;
        if (oldType != 4u && (signalFlags & 0xffu) == 4u) {
            // CFuncShaderLayerUV::SetSignalType(4), VA005978d0.
            decoded.base = {0.0f, 0.0f};
            decoded.velocity = {1.0f, 1.0f};
            decoded.scale = {1.0f, 1.0f};
        } else if (oldType != 1u && (signalFlags & 0xffu) == 1u) {
            decoded.base = {0.0f, 0.0f};
            decoded.velocity = {1.0f, 1.0f};
            // Signal 1 stores phase offsets, not a type-4 scale vector.
            decoded.scale = {0.0f, 0.0f};
        }
    };
    for (;;) {
        u32 chunk = 0u;
        if (!cursor.ReadU32(&chunk)) {
            return false;
        }
        if (chunk == CMwNodArchiveFacadeSentinel) {
            if (classId == TMNF_CLASS_CFuncShaderLayerUV) {
                try {
                    const auto type = decoded.signalFlags & 0xffu;
                    decoded.decoded = type == 1u || type == 4u;
                    out->push_back(std::move(decoded));
                } catch (const std::bad_alloc &) {
                    return false;
                }
            }
            return true;
        }
        if (chunk >= TMNF_CLASS_CFuncPlug &&
            chunk <= TMNF_CLASS_CFuncPlug + 5u) {
            const u32 version = chunk - TMNF_CLASS_CFuncPlug;
            if (!cursor.ReadF32(&decoded.period)) {
                return false;
            }
            if (version >= 2u && !cursor.ReadF32(&decoded.phase)) return false;
            if (version >= 3u && !cursor.Skip(version == 3u ? 4u : 8u)) return false;
            if (version == 1u) {
                u32 discardedId = 0u;
                std::string discardedName;
                if (!state.ids.ReadValue(cursor, &discardedId, &discardedName)) return false;
            }
            if (version == 5u) {
                if (!state.ids.ReadValue(cursor, &decoded.inputId,
                                   &decoded.inputName)) {
                    return false;
                }
            }
            continue;
        }
        if (classId == TMNF_CLASS_CFuncShaderLayerUV) {
            if (chunk == TMNF_CLASS_CFuncShaderLayerUV + 5u) {
                u32 signalFlags = 0u;
                if (!cursor.ReadString(&decoded.layerName) ||
                    !cursor.ReadU32(&signalFlags)) {
                    return false;
                }
                applySignalDefaults(signalFlags);
                continue;
            }
            if (chunk == TMNF_CLASS_CFuncShaderLayerUV + 0x09u ||
                chunk == TMNF_CLASS_CFuncShaderLayerUV + 0x0au ||
                chunk == TMNF_CLASS_CFuncShaderLayerUV + 0x0du) {
                for (float &value : decoded.base) {
                    if (!cursor.ReadF32(&value)) return false;
                }
                for (float &value : decoded.velocity) {
                    if (!cursor.ReadF32(&value)) return false;
                }
                // 00598600 writes only two vectors for the type-0 chunk.
                // Retain its metadata without marking the animation supported.
                if (chunk != TMNF_CLASS_CFuncShaderLayerUV + 0x09u) {
                    for (float &value : decoded.scale) {
                        if (!cursor.ReadF32(&value)) return false;
                    }
                }
                continue;
            }
            return false;
        }
        if (classId == TMNF_CLASS_CFuncShaders &&
            chunk == TMNF_CLASS_CFuncShaders) {
            u32 count = 0u;
            if (!cursor.ReadU32(&count) || count > MaxArchiveArrayCount) {
                return false;
            }
            for (u32 index = 0u; index < count; ++index) {
                NodeReference child;
                if (!ReadNodeReference(cursor, references, &child)) {
                    return false;
                }
                if (child.IsNull()) {
                    continue;
                }
                if (child.IsExternal()) {
                    MaterialRenderShaderUvFunctionDefinition unresolved;
                    try {
                        if (sourcePlainPath != nullptr) {
                            references.ResolvePlainPathForReference(
                                    sourcePlainPath, *child.external,
                                    &unresolved.sourcePlainPath);
                        }
                        out->push_back(std::move(unresolved));
                    } catch (const std::bad_alloc &) {
                        return false;
                    }
                    continue;
                }
                if (!ReadFunctionShaderNode(
                            cursor, state, references, child.index,
                            sourcePlainPath, selectedPath, out)) {
                    return false;
                }
            }
            continue;
        }
        return false;
    }
}

bool ReadFunctionShaderNode(
        ArchiveCursor &cursor, ShaderArchiveState &state,
        const GbxBodyReferenceTable &references, u32 index,
        const char *sourcePlainPath, const char *selectedPath,
        ShaderArchiveState::Functions *out) {
    ShaderArchiveState::Functions decoded;
    if (!ReadInternalShaderNode(state, index, &decoded,
                [&](ShaderArchiveState::Functions *node) {
                    u32 classId = 0u;
                    return cursor.ReadU32(&classId) &&
                           (classId == TMNF_CLASS_CFuncShaders || classId == TMNF_CLASS_CFuncShaderLayerUV) &&
                           ParseFunctionShaderNode(cursor, state, references, classId,
                                                   sourcePlainPath, selectedPath, node);
                })) return false;
    if (out != nullptr) {
        try {
            out->insert(out->end(), decoded.begin(), decoded.end());
        } catch (const std::bad_alloc &) {
            return false;
        }
    }
    return true;
}

bool ParseLegacyCustomShader(
        ArchiveCursor &cursor,
        ShaderArchiveState &state,
        const GbxBodyReferenceTable &references,
        const CPlugFilePack *pack,
        const char *shaderPlainPath,
        std::vector<MaterialRenderShaderPassDefinition> *out,
        std::vector<MaterialRenderShaderUvFunctionDefinition> *functionsOut,
        bool *passesComplete) {
    std::vector<MaterialRenderShaderPassDefinition> discarded;
    if (out == nullptr) {
        out = &discarded;
    }
    NodeReference functionNode;
    if (!ReadNodeReference(cursor, references, &functionNode)) {
        return false;
    }
    if (functionNode.IsExternal() && pack != nullptr &&
        shaderPlainPath != nullptr && functionsOut != nullptr) {
        std::string functionPlainPath;
        if (references.ResolvePlainPathForReference(
                    shaderPlainPath, *functionNode.external,
                    &functionPlainPath)) {
            MaterialRenderShaderUvFunctionDefinition unresolved;
            std::vector<MaterialRenderShaderUvFunctionDefinition> functions;
            char selectedPath[512]{};
            try {
                unresolved.sourcePlainPath = functionPlainPath;
                if (pack->SelectedPathForPlainRef(
                            functionPlainPath.c_str(), selectedPath,
                            sizeof(selectedPath))) {
                    unresolved.selectedPath = selectedPath;
                }
                if (DecodeShaderUvFunctionsArchive(
                            *pack, functionPlainPath.c_str(), &functions) &&
                    !functions.empty()) {
                    functionsOut->insert(
                            functionsOut->end(),
                            std::make_move_iterator(functions.begin()),
                            std::make_move_iterator(functions.end()));
                } else {
                    functionsOut->push_back(std::move(unresolved));
                }
            } catch (const std::bad_alloc &) {
                return false;
            }
        }
    } else if (!functionNode.IsNull() && !functionNode.IsExternal()) {
        if (!ReadFunctionShaderNode(
                    cursor, state, references, functionNode.index,
                    shaderPlainPath, shaderPlainPath, functionsOut)) {
            return false;
        }
    }
    bool decodedPassesComplete = false;
    if (!ReadShaderPassNodeReferenceArray(
                cursor, state, references, pack, shaderPlainPath, out,
                &decodedPassesComplete) ||
        !ReadExternalOrNullNodeReference(cursor, references)) {
        return false;
    }
    if (!ReadExternalOrNullNodeReferenceArray(cursor, references)) {
        return false;
    }
    if (passesComplete != nullptr) *passesComplete = decodedPassesComplete;
    return true;
}

bool ParseCPlugBitmapAddress(
        ArchiveCursor &cursor,
        ShaderArchiveState &state,
        const GbxBodyReferenceTable &references,
        const char *sourcePlainPath,
        ShaderBitmapAddressDefinition *out) {
    if (out == nullptr) {
        return false;
    }
    u32 chunk = 0u;
    NodeReference bitmap;
    if (!cursor.ReadU32(&chunk) ||
        chunk != CPlugBitmapSamplerChunkState08 ||
        !state.ids.ReadText(cursor, &out->samplerName) ||
        !ReadNodeReference(cursor, references, &bitmap)) {
        return false;
    }
    if (!bitmap.IsNull() && !bitmap.IsExternal()) {
        MaterialRenderBitmapDefinition definition;
        if (!ReadInternalShaderNode(state, bitmap.index, &definition,
                    [&](MaterialRenderBitmapDefinition *node) {
                        return cursor.ReadU32(&node->bitmapClassId) &&
                               node->bitmapClassId == TMNF_CLASS_CPlugBitmap &&
                               ParseCPlugBitmapBody(cursor, state, references, sourcePlainPath, node);
                    })) return false;
        out->inlineBitmap = std::move(definition);
    }
    if (!cursor.ReadU32(&out->samplerFlags) ||
        !cursor.ReadF32(&out->mipMapLodBias)) {
        return false;
    }
    // CPlugBitmapSampler::Chunk 0907E008 archives BGRA if any of U/V/W
    // uses Border, even when the keeper will inherit bitmap defaults.
    const u32 flags = out->samplerFlags;
    if (((flags & 0x18u) == 0x18u || (flags & 0x60u) == 0x60u ||
         (flags & 0x1800u) == 0x1800u) &&
        !cursor.ReadU32(&out->samplerBorderColor)) {
        return false;
    }
    if (!cursor.ReadU32(&chunk) ||
        chunk != CPlugBitmapAddressChunkState07) {
        return false;
    }
    u32 generateUv = 0u;
    u32 texCoordIndex = 0u;
    if (!cursor.ReadU32(&generateUv) ||
        !cursor.ReadU32(&texCoordIndex)) {
        return false;
    }
    unsigned char hasTransform = 0u;
    std::array<float, 6u> transform{};
    std::array<float, 16u> matrix{};
    if (!cursor.ReadU8(&hasTransform) || hasTransform > 3u) {
        return false;
    }
    if ((hasTransform & 1u) != 0u) {
        for (float &value : transform) {
            if (!cursor.ReadF32(&value)) {
                return false;
            }
        }
        out->textureCoordinateTransform = transform;
    }
    if ((hasTransform & 2u) != 0u) {
        for (float &value : matrix) {
            if (!cursor.ReadF32(&value)) {
                return false;
            }
        }
        out->textureCoordinateMatrix = matrix;
    }
    if (
        !cursor.ReadU32(&chunk) ||
        chunk != CPlugBitmapAddressChunkState09 ||
        !cursor.ReadF32(&out->archivedField2c) ||
        !cursor.ReadU32(&chunk) ||
        chunk != CPlugBitmapAddressChunkState04 ||
        !cursor.ReadU32(&out->textureOperation) ||
        !cursor.ReadU32(&chunk) ||
        chunk != CMwNodArchiveFacadeSentinel) {
        return false;
    }
    if (std::getenv("FOREVERVIEWER_BITMAP_ADDRESS") != nullptr) {
        std::fprintf(stderr,
                     "bitmap address sampler=%s generateUv=%u "
                     "texCoord=%u transform=0x%02x "
                     "texOp=%u iso3=(%.9g,%.9g,%.9g,%.9g,%.9g,%.9g)\n",
                     out->samplerName.c_str(), generateUv,
                     texCoordIndex, hasTransform,
                     out->textureOperation,
                     transform[0], transform[1], transform[2],
                     transform[3], transform[4], transform[5]);
    }
    out->generatedUv = generateUv;
    out->textureCoordinateIndex = texCoordIndex;
    // A render/generated resource is still a nonnull sampler input. Keep it
    // distinct from an archived null when deciding whether parameters apply.
    out->bitmap = bitmap.external;
    out->hasBitmapReference = !bitmap.IsNull();
    return true;
}

bool ReadShaderBitmapAddress(
        ArchiveCursor &cursor, ShaderArchiveState &state,
        const GbxBodyReferenceTable &references,
        const char *sourcePlainPath,
        ShaderBitmapAddressDefinition *out) {
    NodeReference address;
    if (!ReadNodeReference(cursor, references, &address) ||
        address.IsNull() || address.IsExternal()) return false;
    return ReadInternalShaderNode(state, address.index, out,
            [&](ShaderBitmapAddressDefinition *node) {
                return cursor.ReadU32(&node->classId) &&
                       node->classId == TMNF_CLASS_CPlugBitmapApply &&
                       ParseCPlugBitmapAddress(cursor, state, references, sourcePlainPath, node);
            });
}

bool SkipInlineCPlugShaderApply(
        ArchiveCursor &cursor,
        ShaderArchiveState &state,
        const GbxBodyReferenceTable &references,
        const char *sourcePlainPath) {
    u32 classId = 0u;
    if (!cursor.ReadU32(&classId) ||
        classId != TMNF_CLASS_CPlugShaderApply) {
        return false;
    }
    for (;;) {
        u32 chunk = 0u;
        if (!cursor.ReadU32(&chunk)) {
            return false;
        }
        if (chunk == CMwNodArchiveFacadeSentinel) {
            return true;
        }
        switch (chunk) {
        case CPlugShaderChunkLegacyCustom:
            if (!ParseLegacyCustomShader(
                        cursor, state, references, nullptr, sourcePlainPath, nullptr,
                        nullptr, nullptr)) {
                return false;
            }
            break;
        case CPlugShaderChunkRequirements: {
            NodeReference requirement;
            if (!cursor.Skip(12u) ||
                !ReadNodeReference(cursor, references, &requirement) ||
                (!requirement.IsNull() && !requirement.IsExternal()) ||
                !cursor.Skip(2u)) {
                return false;
            }
            break;
        }
        case CPlugShaderGenericChunkMaterial:
            if (!cursor.Skip(0x58u)) {
                return false;
            }
            break;
        case CPlugShaderApplyChunkTextureRefs: {
            u32 count = 0u;
            if (!cursor.ReadU32(&count) || count > MaxArchiveArrayCount) {
                return false;
            }
            for (u32 index = 0u; index < count; ++index) {
                ShaderBitmapAddressDefinition ignored;
                if (!ReadShaderBitmapAddress(cursor, state, references, sourcePlainPath, &ignored)) {
                    return false;
                }
            }
            break;
        }
        case CPlugShaderApplyChunkField04:
            if (!cursor.Skip(4u)) {
                return false;
            }
            break;
        case CPlugShaderApplyChunkFields08:
            if (!cursor.Skip(8u)) {
                return false;
            }
            break;
        default:
            return false;
        }
    }
}

struct InlineShaderArchive {
    u32 bodyOffset = 0u;
    u32 endOffset = 0u;
    std::shared_ptr<const ShaderArchiveState> initialState;
};

bool ReadCPlugShaderNodeReference(
        ArchiveCursor &cursor,
        ShaderArchiveState &state,
        const GbxBodyReferenceTable &references,
        const char *sourcePlainPath,
        std::vector<std::optional<InlineShaderArchive>> *internalNodes,
        NodeReference *out,
        std::optional<InlineShaderArchive> *inlineShader) {
    if (internalNodes == nullptr || out == nullptr || inlineShader == nullptr ||
        !ReadNodeReference(cursor, references, out)) {
        return false;
    }
    inlineShader->reset();
    if (out->IsNull() || out->IsExternal()) {
        return true;
    }
    if (out->index >= internalNodes->size()) {
        return false;
    }
    auto &archived = (*internalNodes)[out->index];
    if (archived) {
        *inlineShader = archived;
        return true;
    }
    const u32 begin = cursor.Offset();
    std::shared_ptr<const ShaderArchiveState> initialState;
    try {
        // Shader bodies are retained as spans, but still own their index in
        // the same DoNodPtr table as programs, passes and texture applies.
        if (!state.nodes.try_emplace(out->index, ShaderArchiveState::InlineShader{}).second)
            return false;
        initialState = std::make_shared<const ShaderArchiveState>(state);
    } catch (const std::bad_alloc &) {
        return false;
    }
    if (!SkipInlineCPlugShaderApply(cursor, state, references, sourcePlainPath)) return false;
    // SkipInline validates the class word. Retain the exact body span so
    // aliases and later material parameters can reuse the normal decoder.
    archived = InlineShaderArchive{begin + 4u, cursor.Offset(), std::move(initialState)};
    *inlineShader = archived;
    return true;
}

struct DecodedShaderGraph {
    u32 classId = 0u;
    u32 requirementFlags = 0u;
    u32 archiveFlags = 0u;
    u32 visibleId = 1u;
    u32 applyField = 0x06000001u;
    u32 applyField2 = 0x007f007fu;
    u32 textureOperationConstant = 0x01010101u;
    std::optional<u32> textureApplyCount;
    std::vector<MaterialRenderTextureApplyDefinition> textureApplies;
    bool textureApplySlotsComplete = false;
    bool shaderPassesComplete = false;
    std::optional<MaterialRenderGenericMaterialDefinition> genericMaterial;
    std::vector<MaterialRenderBitmapDefinition> bitmaps;
    std::vector<MaterialRenderShaderPassDefinition> passes;
    std::vector<MaterialRenderShaderUvFunctionDefinition> uvFunctions;
};

bool ParseCPlugShaderApply(
        const unsigned char *bytes,
        u32 byteCount,
        const GbxBodyReferenceTable &references,
        const CPlugFilePack &pack,
        const char *shaderPlainPath,
        const std::vector<MaterialRenderBitmapDefinition> &customBitmaps,
        DecodedShaderGraph *out,
        std::optional<u32> bodyOffset = std::nullopt,
        const ShaderArchiveState *initialState = nullptr) {
    if (bytes == nullptr || shaderPlainPath == nullptr || out == nullptr) {
        return false;
    }
    ArchiveCursor cursor(bytes, byteCount, bodyOffset.value_or(references.bodyOffset));
    ShaderArchiveState state;
    try {
        if (initialState != nullptr) state = *initialState;
    } catch (const std::bad_alloc &) {
        return false;
    }
    bool requirementsParsed = false;
    bool textureRefsParsed = false;
    DecodedShaderGraph decoded;
    bool passMetadataComplete = true;
    struct PartialGraphOutput {
        DecodedShaderGraph *destination;
        DecodedShaderGraph *source;
        bool committed = false;

        void ResolveOutputAlphaTextureApplyIndices() {
            for (MaterialRenderShaderPassDefinition &pass : source->passes) {
                pass.pixelProgram.outputAlphaTextureApplyIndex =
                        MaterialRenderResolveOutputAlphaTextureApplyIndex(
                                pass.pixelProgram.outputAlphaTextureApplyIndex,
                                source->textureApplyCount);
            }
        }

        ~PartialGraphOutput() {
            if (!committed) {
                ResolveOutputAlphaTextureApplyIndices();
                *destination = std::move(*source);
            }
        }

        void Commit() {
            ResolveOutputAlphaTextureApplyIndices();
            *destination = std::move(*source);
            committed = true;
        }
    } partial{out, &decoded};
    for (;;) {
        u32 chunk = 0u;
        if (!cursor.ReadU32(&chunk)) {
            return false;
        }
        if (chunk == CMwNodArchiveFacadeSentinel) {
            if (cursor.Remaining() != 0u || !requirementsParsed ||
                !textureRefsParsed) {
                return false;
            }
            decoded.shaderPassesComplete = passMetadataComplete;
            partial.Commit();
            return true;
        }
        switch (chunk) {
        case CPlugShaderChunkLegacyCustom: {
            bool chunkPassesComplete = false;
            if (!ParseLegacyCustomShader(
                        cursor, state, references, &pack, shaderPlainPath,
                        &decoded.passes, &decoded.uvFunctions,
                        &chunkPassesComplete)) {
                if (std::getenv("FOREVERVIEWER_SHADER_PIPELINES") != nullptr) {
                    std::fprintf(stderr,
                                 "shader graph legacy tail failure shader=%s offset=0x%x passes=%zu\n",
                                 shaderPlainPath, cursor.Offset(),
                                 decoded.passes.size());
                }
                return false;
            }
            passMetadataComplete =
                    passMetadataComplete && chunkPassesComplete;
            break;
        }
        case CPlugShaderChunkRequirements: {
            std::uint16_t visibleId = 0u;
            NodeReference requirementNode;
            if (requirementsParsed ||
                !cursor.ReadU32(&decoded.requirementFlags) ||
                !cursor.ReadU32(&decoded.archiveFlags) ||
                !cursor.Skip(4u) ||
                !ReadNodeReference(cursor, references, &requirementNode) ||
                (!requirementNode.IsNull() &&
                 !requirementNode.IsExternal()) ||
                !cursor.ReadU16(&visibleId)) {
                return false;
            }
            // CPlugShader::Chunk stores this Nat16 at object offset 40.
            // CVisionViewportDx9::RenderVisual applies it against the
            // secondary SPlugVisibleFilter before wrapping the shader.
            decoded.visibleId = visibleId;
            requirementsParsed = true;
            break;
        }
        case CPlugShaderGenericChunkMaterial:
            // CPlugShaderGeneric::SMaterial is 21 floats followed by its
            // packed material flags. The fixed-function material modes below
            // currently consume only the archived CPlugShaderApply state,
            // but validate the complete native payload rather than treating
            // it as an unstructured tail.
            {
                MaterialRenderGenericMaterialDefinition material;
                for (float &value : material.values) {
                    if (!cursor.ReadF32(&value)) return false;
                }
                if (!cursor.ReadU32(&material.flags)) return false;
                // 00857d20 clears reserved SMaterial bits after loading.
                material.flags &= 0x7ffu;
                decoded.genericMaterial = material;
            }
            break;
        case CPlugShaderApplyChunkTextureRefs: {
            u32 count = 0u;
            if (textureRefsParsed || !cursor.ReadU32(&count) ||
                count > MaxArchiveArrayCount) {
                return false;
            }
            decoded.textureApplyCount = count;
            decoded.textureApplies.clear();
            bool slotsComplete = true;
            for (u32 index = 0u; index < count; ++index) {
                ShaderBitmapAddressDefinition shaderBitmap;
                if (!ReadShaderBitmapAddress(cursor, state, references, shaderPlainPath, &shaderBitmap)) {
                    if (std::getenv("FOREVERVIEWER_SHADER_PIPELINES") !=
                        nullptr) {
                        std::fprintf(stderr,
                                     "shader bitmap address failure shader=%s index=%u offset=0x%x class=0x%08x\n",
                                     shaderPlainPath, index,
                                     cursor.Offset(), shaderBitmap.classId);
                    }
                    return false;
                }
                try {
                    // The native keeper consumes the address even when its
                    // bitmap is null, generated or not yet resolved.
                    decoded.textureApplies.push_back(shaderBitmap);
                } catch (const std::bad_alloc &) {
                    return false;
                }
                if (std::getenv("FOREVERVIEWER_SHADER_PIPELINES") !=
                    nullptr) {
                    std::fprintf(stderr,
                                 "shader bitmap shader=%s index=%u sampler=%s offset=0x%x\n",
                                 shaderPlainPath, index,
                                 shaderBitmap.samplerName.c_str(),
                                 cursor.Offset());
                }
                const auto custom = std::find_if(
                        customBitmaps.begin(),
                        customBitmaps.end(),
                        [&shaderBitmap](
                                const MaterialRenderBitmapDefinition &bitmap) {
                            return bitmap.samplerName ==
                                   shaderBitmap.samplerName;
                        });
                MaterialRenderBitmapDefinition bitmap;
                if (shaderBitmap.inlineBitmap) {
                    bitmap = *shaderBitmap.inlineBitmap;
                    bitmap.samplerName = shaderBitmap.samplerName;
                    if (!ResolveBitmapImage(pack, &bitmap)) {
                        slotsComplete = false;
                        continue;
                    }
                } else if (shaderBitmap.bitmap == nullptr ||
                           shaderBitmap.bitmap->IsResource()) {
                    if (!shaderBitmap.CanApplyBitmapParameter() ||
                        custom == customBitmaps.end() || custom->plainPath.empty()) {
                        continue;
                    }
                } else if (!DecodeExternalBitmap(
                                   pack,
                                   references,
                                   shaderPlainPath,
                                   *shaderBitmap.bitmap,
                                   shaderBitmap.samplerName,
                                   &bitmap)) {
                    // Render-target and generated samplers have no ordinary
                    // image payload. Their absence must not discard the
                    // successfully decoded shader passes; the owning custom
                    // material bindings are merged below when available.
                    slotsComplete = false;
                    continue;
                }
                // Native applies custom parameters to the loaded sampler,
                // not merely to a nonnull reference in its archive.
                if (shaderBitmap.CanApplyBitmapParameter() &&
                    custom != customBitmaps.end() && !custom->plainPath.empty()) {
                    bitmap = *custom;
                    bitmap.samplerName = shaderBitmap.samplerName;
                }
                bitmap.shaderTextureApplyIndex = index;
                bitmap.generatedUv = shaderBitmap.generatedUv;
                bitmap.archivedSamplerFlags = shaderBitmap.samplerFlags;
                bitmap.archivedSamplerBorderColor =
                        shaderBitmap.samplerBorderColor;
                bitmap.archivedTextureOperation =
                        shaderBitmap.textureOperation;
                bitmap.archivedMipMapLodBias =
                        shaderBitmap.mipMapLodBias;
                bitmap.textureCoordinateIndex =
                        shaderBitmap.textureCoordinateIndex;
                bitmap.textureCoordinateTransform =
                        shaderBitmap.textureCoordinateTransform;
                bitmap.textureCoordinateMatrix =
                        shaderBitmap.textureCoordinateMatrix;
                if (bitmap.generatedUv) {
                    NativeBitmapUv::Apply(bitmap.archivedFlags54.value_or(0x02000a00u),
                            bitmap.archivedUvTransform, *bitmap.generatedUv,
                            bitmap.textureCoordinateTransform);
                }
                try {
                    decoded.bitmaps.push_back(std::move(bitmap));
                } catch (const std::bad_alloc &) {
                    return false;
                }
            }
            decoded.textureApplySlotsComplete = slotsComplete;
            textureRefsParsed = true;
            break;
        }
        case CPlugShaderApplyChunkField04:
            if (!cursor.ReadU32(&decoded.textureOperationConstant)) {
                return false;
            }
            break;
        case CPlugShaderApplyChunkFields08:
            if (!cursor.ReadU32(&decoded.applyField) ||
                !cursor.ReadU32(&decoded.applyField2)) {
                return false;
            }
            // 00868d50 normalizes these words after both have been read.
            decoded.applyField &= 0x1fffffffu;
            decoded.applyField2 &= 0x007fffffu;
            break;
        default:
            if (std::getenv("FOREVERVIEWER_SHADER_PIPELINES") != nullptr) {
                std::fprintf(stderr,
                             "shader graph unknown chunk shader=%s offset=0x%x chunk=0x%08x passes=%zu\n",
                             shaderPlainPath, cursor.Offset() - 4u, chunk,
                             decoded.passes.size());
            }
            return false;
        }
    }
}

bool DecodeCPlugShaderApply(
        const CPlugFilePack &pack,
        const char *shaderPlainPath,
        const std::vector<MaterialRenderBitmapDefinition> &customBitmaps,
        std::string *selectedPathOut,
        DecodedShaderGraph *out) {
    if (shaderPlainPath == nullptr || selectedPathOut == nullptr ||
        out == nullptr) {
        return false;
    }
    char selectedPath[512]{};
    const CPlugFileFidContainer_SFileDesc *descriptor = nullptr;
    const auto supportedShaderClass = [](u32 classId) {
        return classId == TMNF_CLASS_CPlugShader ||
               classId == TMNF_CLASS_CPlugShaderGeneric ||
               classId == TMNF_CLASS_CPlugShaderApply;
    };
    const bool selected = pack.SelectedPathForPlainRef(
            shaderPlainPath, selectedPath, sizeof(selectedPath));
    descriptor = selected ? pack.FindFileDescByPath(selectedPath) : nullptr;
    if (!selected || descriptor == nullptr ||
        !supportedShaderClass(descriptor->classId)) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "standalone shader selection detail path=%s "
                         "selected=%u selected_path=%s descriptor=%p "
                         "class=0x%08x\n",
                         shaderPlainPath, selected ? 1u : 0u, selectedPath,
                         static_cast<const void *>(descriptor),
                         descriptor != nullptr ? descriptor->classId : 0u);
        }
        return false;
    }
    ByteBuffer shaderBytes;
    u32 classId = 0u;
    GbxBodyReferenceTable references;
    const bool extracted = pack.ExtractPathWithStreamFeedbackStrict(
            selectedPath, &shaderBytes);
    const bool referenced = extracted && !shaderBytes.Empty() &&
            shaderBytes.Size() <= UINT32_MAX &&
            GbxBodyOffsetReader::TryParseWithReferences(
                    shaderBytes.Data(), static_cast<u32>(shaderBytes.Size()),
                    &classId, &references);
    const bool parsed = referenced && supportedShaderClass(classId) &&
            ParseCPlugShaderApply(
                    shaderBytes.Data(), static_cast<u32>(shaderBytes.Size()),
                    references, pack, shaderPlainPath, customBitmaps, out);
    // Partial graphs retain usable legacy metadata, but cannot prove the
    // complete input state for the class-specific OnNodLoaded behavior.
    out->classId = parsed ? classId : 0u;
    if (!extracted ||
        shaderBytes.Empty() || shaderBytes.Size() > UINT32_MAX ||
        !referenced || !supportedShaderClass(classId) || !parsed) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "standalone shader graph detail path=%s "
                         "descriptor=0x%08x extracted=%u bytes=%zu "
                         "referenced=%u class=0x%08x parsed=%u\n",
                         shaderPlainPath,
                         descriptor != nullptr ? descriptor->classId : 0u,
                         extracted ? 1u : 0u, shaderBytes.Size(),
                         referenced ? 1u : 0u, classId,
                         parsed ? 1u : 0u);
        }
        return false;
    }
    try {
        *selectedPathOut = selectedPath;
    } catch (const std::bad_alloc &) {
        return false;
    }
    return true;
}

struct MaterialModelDeviceShader {
    u32 deviceWord = 0u;
    const GbxBodyExternalReference *shader = nullptr;
    std::array<const GbxBodyExternalReference *, 2u> moodShaders{};
    bool activeShaderIsFid = false;
    std::optional<InlineShaderArchive> inlineShader;
};

bool DecodeMaterialModelGraph(
        const CPlugFilePack &pack,
        const char *modelPlainPath,
        const char *modelSelectedPath,
        MaterialRenderDefinition *definition,
        u32 inheritanceDepth = 0u) {
    if (modelPlainPath == nullptr || modelSelectedPath == nullptr ||
        definition == nullptr || inheritanceDepth >= 8u) {
        return false;
    }
    ByteBuffer modelBytes;
    u32 classId = 0u;
    GbxBodyReferenceTable references;
    const bool extracted = pack.ExtractPathWithStreamFeedbackStrict(
            modelSelectedPath, &modelBytes);
    const bool sized = extracted && !modelBytes.Empty() &&
            modelBytes.Size() <= UINT32_MAX;
    const bool referenced = sized &&
            GbxBodyOffsetReader::TryParseWithReferences(
                modelBytes.Data(),
                static_cast<u32>(modelBytes.Size()),
                &classId,
                &references);
    if (!extracted || !sized || !referenced ||
        classId != TMNF_CLASS_CPlugMaterial) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "material model header failure extracted=%d sized=%d referenced=%d class=0x%08x path=%s selected_path=%s bytes=%zu\n",
                         extracted, sized, referenced, classId,
                         modelPlainPath, modelSelectedPath,
                         modelBytes.Size());
        }
        return false;
    }

    ArchiveCursor cursor(modelBytes.Data(),
                         static_cast<u32>(modelBytes.Size()),
                         references.bodyOffset);
    std::vector<MaterialModelDeviceShader> deviceShaders;
    ShaderArchiveState archiveState;
    std::vector<std::optional<InlineShaderArchive>> internalShaderNodes;
    bool deviceSetsParsed = false;
    bool customParsed = false;
    std::string inheritedModelPlainPath;
    std::string inheritedModelSelectedPath;
    try {
        internalShaderNodes.resize(
                static_cast<std::size_t>(references.nodeCount) + 1u);
    } catch (const std::bad_alloc &) {
        return false;
    }
    for (;;) {
        u32 chunk = 0u;
        if (!cursor.ReadU32(&chunk)) {
            return false;
        }
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "material model chunk model=%s offset=0x%x id=0x%08x\n",
                         modelPlainPath, cursor.Offset() - 4u, chunk);
        }
        if (chunk == CMwNodArchiveFacadeSentinel) {
            if (cursor.Remaining() != 0u || !deviceSetsParsed) {
                return false;
            }
            break;
        }
        if (chunk == MaterialArchiveChunkValue(
                             MaterialArchiveChunk::MaterialFxRef) ||
            chunk == MaterialArchiveChunkValue(
                             MaterialArchiveChunk::DiscardedCustomMaterialRef)) {
            if (!ReadExternalOrNullNodeReference(cursor, references)) {
                return false;
            }
            continue;
        }
        if (chunk == MaterialArchiveChunkValue(
                             MaterialArchiveChunk::CustomMaterialRef)) {
            NodeReference custom;
            u32 customClassId = 0u;
            if (customParsed ||
                !ReadNodeReference(cursor, references, &custom)) {
                return false;
            }
            if (custom.IsNull()) {
                customParsed = true;
                continue;
            }
            if (custom.IsExternal() ||
                !cursor.ReadU32(&customClassId) ||
                customClassId != CPlugMaterialCustomClassId ||
                !ParseCPlugMaterialCustom(cursor,
                                          archiveState.ids,
                                          references,
                                          pack,
                                          modelPlainPath,
                                          definition)) {
                return false;
            }
            customParsed = true;
            continue;
        }
        if (chunk == MaterialArchiveChunkValue(
                             MaterialArchiveChunk::
                                     DeviceSetsWithShaderRefsAndFormats)) {
            NodeReference parentModel;
            u32 count = 0u;
            if (deviceSetsParsed ||
                !ReadNodeReference(cursor, references, &parentModel)) {
                return false;
            }
            if (parentModel.IsExternal()) {
                char selectedPath[512]{};
                if (!inheritedModelPlainPath.empty() ||
                    !references.ResolvePlainPathForReference(
                            modelPlainPath,
                            *parentModel.external,
                            &inheritedModelPlainPath) ||
                    !pack.SelectedPathForPlainRef(
                            inheritedModelPlainPath.c_str(),
                            selectedPath,
                            sizeof(selectedPath))) {
                    return false;
                }
                try {
                    inheritedModelSelectedPath = selectedPath;
                } catch (const std::bad_alloc &) {
                    return false;
                }
                deviceSetsParsed = true;
                continue;
            }
            if (!parentModel.IsNull() || !cursor.ReadU32(&count) ||
                count > MaxArchiveArrayCount) {
                return false;
            }
            try {
                deviceShaders.reserve(count);
            } catch (const std::bad_alloc &) {
                return false;
            }
            for (u32 index = 0u; index < count; ++index) {
                MaterialModelDeviceShader entry;
                NodeReference shader;
                u32 activeShaderIsFid = 0u;
                u32 archivedDevice = 0u;
                if (!cursor.ReadU32(&archivedDevice) ||
                    !cursor.ReadU32(&activeShaderIsFid) ||
                    activeShaderIsFid > 1u) {
                    return false;
                }
                if (activeShaderIsFid != 0u) {
                    if (!ReadNodeReference(cursor, references, &shader) ||
                        (!shader.IsNull() && !shader.IsExternal())) {
                        return false;
                    }
                } else if (!ReadCPlugShaderNodeReference(
                                   cursor,
                                   archiveState,
                                   references,
                                   modelPlainPath,
                                   &internalShaderNodes,
                                   &shader, &entry.inlineShader)) {
                    return false;
                }
                for (auto &moodShader : entry.moodShaders) {
                    NodeReference reference;
                    if (!ReadNodeReference(cursor, references, &reference) ||
                        (!reference.IsNull() && !reference.IsExternal())) {
                        return false;
                    }
                    moodShader = reference.external;
                }
                // UPlugRenderDevice::Archive writes Nat16 device, Nat8
                // sub-device, then Nat8 quality. The game compares the
                // in-memory key quality|(subDevice<<8)|(device<<16).
                entry.deviceWord =
                        ((archivedDevice & 0x0000ffffu) << 16u) |
                        ((archivedDevice & 0x00ff0000u) >> 8u) |
                        ((archivedDevice & 0xff000000u) >> 24u);
                entry.shader = shader.external;
                entry.activeShaderIsFid = activeShaderIsFid != 0u;
                deviceShaders.push_back(entry);
            }
            u32 formatCount = 0u;
            if (!cursor.ReadU32(&formatCount) ||
                formatCount > MaxArchiveArrayCount ||
                !cursor.SkipCounted(formatCount, 4u)) {
                return false;
            }
            deviceSetsParsed = true;
            continue;
        }
        if (chunk == MaterialArchiveChunkValue(
                             MaterialArchiveChunk::SurfaceFlags) ||
            chunk == MaterialArchiveChunkValue(
                             MaterialArchiveChunk::FourByteLegacyPayload)) {
            if (!cursor.Skip(4u)) {
                return false;
            }
            continue;
        }
        return false;
    }

    std::vector<MaterialRenderBitmapDefinition> customBitmaps;
    try {
        customBitmaps = definition->Bitmaps();
        definition->SetMaterialModelPaths(
                modelPlainPath, modelSelectedPath);
    } catch (const std::bad_alloc &) {
        return false;
    }
    if (!inheritedModelPlainPath.empty()) {
        return DecodeMaterialModelGraph(
                pack,
                inheritedModelPlainPath.c_str(),
                inheritedModelSelectedPath.c_str(),
                definition,
                inheritanceDepth + 1u);
    }
    if (deviceSetsParsed) {
        // Hardware compatibility inspects every archived device entry, not
        // only the shader selected by the render-quality path below.
        try {
            std::vector<u32> deviceWords;
            deviceWords.reserve(deviceShaders.size());
            for (const auto &entry : deviceShaders) {
                deviceWords.push_back(entry.deviceWord);
            }
            definition->SetArchivedDeviceWords(std::move(deviceWords));
        } catch (const std::bad_alloc &) {
            return false;
        }
    }
    if (deviceShaders.empty()) {
        return !customBitmaps.empty();
    }

    // CPlugMaterial::GetSupportedDeviceMatIndex clears the non-PC2 sub-device
    // before selecting the last archived key not newer than the supported
    // device. The caller owns the active device scope, just as for retained
    // CPlugMaterial selection; an archive decode must not force PC3/VHigh.
    auto device = CPlugMaterial::SupportedDevice();
    if (device.device != PlugRenderDevice_PC2) device.subDevice = 0u;
    const u32 supportedDeviceWord = static_cast<u32>(device.quality) |
            (device.subDevice << 8u) | (static_cast<u32>(device.device) << 16u);
    std::size_t selectedDevice = deviceShaders.size() - 1u;
    while (deviceShaders[selectedDevice].deviceWord > supportedDeviceWord &&
           selectedDevice != 0u) {
        --selectedDevice;
    }
    const MaterialModelDeviceShader &entry = deviceShaders[selectedDevice];
    if (std::getenv("FOREVERVIEWER_TRACE_MATERIAL_DEVICE") != nullptr) {
        std::size_t previous = deviceShaders.size() - 1u;
        while (deviceShaders[previous].deviceWord > 0x00030004u && previous != 0u)
            --previous;
        std::fprintf(stderr, "material-device model=%s key=%08x selected=%08x previous=%08x changed=%d\n",
                modelPlainPath, supportedDeviceWord, entry.deviceWord,
                deviceShaders[previous].deviceWord, previous != selectedDevice);
    }
    const auto decodeShader = [&](const GbxBodyExternalReference *shader,
                                  MaterialRenderDefinition *definition,
                                  std::optional<InlineShaderArchive> inlineShader = std::nullopt) {
        std::string shaderPlainPath;
        std::string shaderSelectedPath;
        DecodedShaderGraph graph;
        const bool resolved = shader != nullptr &&
                references.ResolvePlainPathForReference(
                        modelPlainPath, *shader, &shaderPlainPath);
        bool decoded = false;
        if (inlineShader) {
            decoded = ParseCPlugShaderApply(
                    modelBytes.Data(), inlineShader->endOffset, references,
                    pack, modelPlainPath, customBitmaps, &graph,
                    inlineShader->bodyOffset, inlineShader->initialState.get());
            graph.classId = decoded ? TMNF_CLASS_CPlugShaderApply : 0u;
        } else if (resolved) {
            decoded = DecodeCPlugShaderApply(pack,
                                       shaderPlainPath.c_str(),
                                       customBitmaps,
                                       &shaderSelectedPath,
                                       &graph);
        }
        if (!decoded) {
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                std::fprintf(stderr,
                             "material shader graph failure model=%s shader_ref=%p shader=%s bitmaps=%zu passes=%zu\n",
                             modelPlainPath,
                             static_cast<const void *>(shader),
                             shaderPlainPath.c_str(), graph.bitmaps.size(),
                             graph.passes.size());
            }
            char selectedPath[512]{};
            if (resolved && pack.SelectedPathForPlainRef(
                                    shaderPlainPath.c_str(), selectedPath,
                                    sizeof(selectedPath))) {
                shaderSelectedPath = selectedPath;
            }
            const bool shadowCasterModel =
                    shaderPlainPath.find("ShadowCaster") !=
                    std::string::npos;
            try {
                definition->SetShaderPaths(
                        std::move(shaderPlainPath),
                        std::move(shaderSelectedPath));
            } catch (const std::bad_alloc &) {
                return false;
            }
            definition->SetShaderClassId(graph.classId);
            if (!graph.passes.empty()) {
                definition->SetShaderRequirementFlags(graph.requirementFlags);
                definition->SetShaderFlags(graph.archiveFlags);
                definition->SetShaderVisibleId(graph.visibleId);
                definition->ReplaceShaderPasses(std::move(graph.passes));
            }
            if (!graph.uvFunctions.empty()) {
                definition->ReplaceShaderUvFunctions(
                        std::move(graph.uvFunctions));
            }
            definition->SetShaderApplyState(
                    graph.applyField, graph.applyField2,
                    graph.textureOperationConstant);
            definition->SetShaderTextureApplyMetadata(
                    graph.textureApplyCount,
                    graph.textureApplySlotsComplete);
            definition->ReplaceShaderTextureApplies(
                    std::move(graph.textureApplies));
            definition->SetShaderPassesComplete(
                    graph.shaderPassesComplete);
            if (graph.genericMaterial) {
                definition->SetGenericMaterial(*graph.genericMaterial);
            }
            definition->SetShaderRenderDeviceWord(entry.deviceWord);
            // Shadow-caster-only materials intentionally have no color
            // bitmap or ordinary shader pass. Keep their archived shader
            // identity so the viewer can exclude them from the color pass
            // while retaining the geometry in its shadow pass.
            return !customBitmaps.empty() || shadowCasterModel;
        }
        const bool diagnoseShaderPasses =
                std::getenv("FOREVERVIEWER_SHADER_PIPELINES") != nullptr &&
                shaderPlainPath.find("TDiff_Spec_Nrm TOcc CSpecSoft") !=
                        std::string::npos;
        try {
            definition->SetShaderPaths(
                    std::move(shaderPlainPath),
                    std::move(shaderSelectedPath));
        } catch (const std::bad_alloc &) {
            return false;
        }
        definition->SetShaderClassId(graph.classId);
        definition->SetShaderRequirementFlags(graph.requirementFlags);
        definition->SetShaderFlags(graph.archiveFlags);
        definition->SetShaderVisibleId(graph.visibleId);
        definition->SetShaderApplyState(
                graph.applyField, graph.applyField2,
                graph.textureOperationConstant);
        definition->SetShaderTextureApplyMetadata(
                graph.textureApplyCount,
                graph.textureApplySlotsComplete);
        definition->ReplaceShaderTextureApplies(std::move(graph.textureApplies));
        definition->SetShaderPassesComplete(graph.shaderPassesComplete);
        if (graph.genericMaterial) {
            definition->SetGenericMaterial(*graph.genericMaterial);
        }
        definition->SetShaderRenderDeviceWord(entry.deviceWord);
        if (diagnoseShaderPasses) {
            std::fprintf(stderr,
                         "shader graph passes count=%zu\n",
                         graph.passes.size());
        }
        definition->ReplaceShaderPasses(std::move(graph.passes));
        definition->ReplaceShaderUvFunctions(std::move(graph.uvFunctions));
        for (const MaterialRenderBitmapDefinition &bitmap : customBitmaps) {
            // A null Fid is a parameter, not a texture. ApplyFidParameters
            // (0085cc00) leaves the shader's authored bitmap in place.
            if (bitmap.plainPath.empty()) continue;
            const bool declaredSampler = std::any_of(
                    definition->ShaderTextureApplies().begin(),
                    definition->ShaderTextureApplies().end(),
                    [&bitmap](const MaterialRenderTextureApplyDefinition &address) {
                        return address.samplerName == bitmap.samplerName;
                    });
            const bool alreadyBound = declaredSampler || std::any_of(
                    graph.bitmaps.begin(), graph.bitmaps.end(),
                    [&bitmap](const MaterialRenderBitmapDefinition &bound) {
                        return bound.samplerName == bitmap.samplerName;
                    });
            if (!alreadyBound) {
                try {
                    graph.bitmaps.push_back(bitmap);
                } catch (const std::bad_alloc &) {
                    return false;
                }
            }
        }
        // Legacy additive shaders can archive an empty address list while
        // consuming the custom material's Diffuse bitmap directly.
        definition->ReplaceBitmaps(std::move(graph.bitmaps));
        return true;
    };
    // Archive_DeviceMat writes the cached active shader followed by day and
    // night FIDs. ApplyFidParameters selects the latter pair using IsNight.
    // An inline shader with no FIDs keeps the existing cached-node path.
    if (!entry.activeShaderIsFid && entry.moodShaders[0] == nullptr &&
        entry.moodShaders[1] == nullptr) {
        return decodeShader(entry.shader, definition, entry.inlineShader);
    }
    const auto decodeMood = [&](const GbxBodyExternalReference *shader,
                                MaterialRenderDefinition *destination) {
        if (shader == nullptr) {
            destination->SetShaderDisabled(true);
            return true;
        }
        return decodeShader(shader, destination);
    };
    if (entry.moodShaders[0] != entry.moodShaders[1]) {
        MaterialRenderDefinition night = *definition;
        if (!decodeMood(entry.moodShaders[1], &night)) return false;
        definition->SetNightVariant(std::move(night));
    }
    return decodeMood(entry.moodShaders[0], definition);
}

bool ParseMaterialRoot(
        const unsigned char *bytes,
        u32 byteCount,
        const GbxBodyReferenceTable &references,
        const CPlugFilePack &pack,
        const char *materialPlainPath,
        MaterialRenderDefinition *definition) {
    ArchiveCursor cursor(bytes, byteCount, references.bodyOffset);
    ArchiveIdState ids;
    bool customParsed = false;
    std::vector<MaterialRenderGpuFxParameterDefinition> gpuFxParameters;
    std::map<std::string, bool> samplerSkipParameters;
    std::string modelPlainPath;
    std::string modelSelectedPath;
    for (;;) {
        u32 chunk = 0u;
        if (!cursor.ReadU32(&chunk)) {
            return false;
        }
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr, "material root chunk offset=0x%x id=0x%08x\n",
                         cursor.Offset() - 4u, chunk);
        }
        if (chunk == CMwNodArchiveFacadeSentinel) {
            // GetSupportedShader (00859d20) passes the requesting instance's
            // custom material only when it has a model. Model archive custom
            // arrays are not a second shader-parameter inheritance layer.
            try {
                definition->SetShaderGpuFxParameters(std::move(gpuFxParameters));
                definition->SetShaderSamplerSkipParameters(std::move(samplerSkipParameters));
            } catch (const std::bad_alloc &) {
                return false;
            }
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                std::fprintf(stderr,
                             "material root graph custom=%d model=%s selected_path=%s remaining=%u\n",
                             customParsed, modelPlainPath.c_str(),
                             modelSelectedPath.c_str(), cursor.Remaining());
            }
            const bool graphDecoded =
                    cursor.Remaining() == 0u && customParsed &&
                    !modelPlainPath.empty() &&
                    DecodeMaterialModelGraph(
                            pack,
                            modelPlainPath.c_str(),
                            modelSelectedPath.c_str(),
                            definition);
            return graphDecoded;
        }
        if (chunk == MaterialArchiveChunkValue(
                             MaterialArchiveChunk::MaterialFxRef)) {
            NodeReference materialFx;
            if (!ReadNodeReference(cursor, references, &materialFx) ||
                (!materialFx.IsNull() && !materialFx.IsExternal())) {
                return false;
            }
            continue;
        }
        if (chunk == MaterialArchiveChunkValue(
                             MaterialArchiveChunk::CustomMaterialRef)) {
            NodeReference custom;
            u32 customClassId = 0u;
            if (customParsed ||
                !ReadNodeReference(cursor, references, &custom) ||
                custom.IsNull() || custom.IsExternal() ||
                !cursor.ReadU32(&customClassId) ||
                customClassId != CPlugMaterialCustomClassId ||
                !ParseCPlugMaterialCustom(cursor,
                                          ids,
                                          references,
                                          pack,
                                          materialPlainPath,
                                          definition,
                                          &gpuFxParameters,
                                          &samplerSkipParameters)) {
                return false;
            }
            customParsed = true;
            continue;
        }
        if (chunk == MaterialArchiveChunkValue(
                             MaterialArchiveChunk::
                                     DeviceSetsWithShaderRefsAndFormats)) {
            NodeReference model;
            char selectedPath[512]{};
            if (!modelPlainPath.empty() ||
                !ReadNodeReference(cursor, references, &model) ||
                model.IsNull() || !model.IsExternal() ||
                !references.ResolvePlainPathForReference(
                        materialPlainPath,
                        *model.external,
                        &modelPlainPath) ||
                !pack.SelectedPathForPlainRef(
                        modelPlainPath.c_str(),
                        selectedPath,
                        sizeof(selectedPath))) {
                return false;
            }
            try {
                modelSelectedPath = selectedPath;
            } catch (const std::bad_alloc &) {
                return false;
            }
            continue;
        }
        if (chunk == MaterialArchiveChunkValue(
                             MaterialArchiveChunk::SurfaceFlags) ||
            chunk == MaterialArchiveChunkValue(
                             MaterialArchiveChunk::FourByteLegacyPayload)) {
            if (!cursor.Skip(4u)) {
                return false;
            }
            continue;
        }
        return false;
    }
}

}  // namespace

bool DecodeShaderUvFunctionsGbx(
        const unsigned char *bytes,
        std::size_t byteCount,
        const char *sourcePlainPath,
        const char *selectedPath,
        std::vector<MaterialRenderShaderUvFunctionDefinition> *out) {
    if (bytes == nullptr || out == nullptr || byteCount > UINT32_MAX) {
        return false;
    }
    u32 classId = 0u;
    GbxBodyReferenceTable references;
    if (!GbxBodyOffsetReader::TryParseWithReferences(
                bytes, static_cast<u32>(byteCount), &classId, &references) ||
        (classId != TMNF_CLASS_CFuncShaderLayerUV &&
         classId != TMNF_CLASS_CFuncShaders)) {
        return false;
    }
    ArchiveCursor cursor(bytes, static_cast<u32>(byteCount),
                         references.bodyOffset);
    ShaderArchiveState state;
    std::vector<MaterialRenderShaderUvFunctionDefinition> decoded;
    if (!ParseFunctionShaderNode(
                cursor, state, references, classId,
                sourcePlainPath, selectedPath, &decoded) ||
        cursor.Remaining() != 0u) {
        return false;
    }
    *out = std::move(decoded);
    return true;
}

bool DecodeShaderUvFunctionsArchive(
        const CPlugFilePack &pack,
        const char *functionPlainPath,
        std::vector<MaterialRenderShaderUvFunctionDefinition> *out) {
    if (functionPlainPath == nullptr || functionPlainPath[0] == '\0' ||
        out == nullptr) {
        return false;
    }
    char selectedPath[512]{};
    if (!pack.SelectedPathForPlainRef(
                functionPlainPath, selectedPath, sizeof(selectedPath))) {
        return false;
    }
    const CPlugFileFidContainer_SFileDesc *descriptor =
            pack.FindFileDescByPath(selectedPath);
    if (descriptor == nullptr ||
        (descriptor->classId != TMNF_CLASS_CFuncShaderLayerUV &&
         descriptor->classId != TMNF_CLASS_CFuncShaders)) {
        return false;
    }
    ByteBuffer bytes;
    return pack.ExtractPathWithStreamFeedbackStrict(selectedPath, &bytes) &&
           !bytes.Empty() &&
           DecodeShaderUvFunctionsGbx(
                   bytes.Data(), bytes.Size(), functionPlainPath,
                   selectedPath, out);
}

std::optional<MaterialRenderBitmapDefinition> DecodeBitmapRenderArchive(
        const unsigned char *bytes, u32 byteCount, const char *bitmapPlainPath) {
    MaterialRenderBitmapDefinition bitmap;
    if (!ParseCPlugBitmap(bytes, byteCount, bitmapPlainPath, &bitmap)) {
        return std::nullopt;
    }
    bitmap.bitmapClassId = TMNF_CLASS_CPlugBitmap;
    bitmap.plainPath = bitmapPlainPath;
    return bitmap;
}

std::optional<MaterialRenderDefinition> DecodeShaderRenderArchive(
        const CPlugFilePack &pack,
        const char *shaderPlainPath) {
    if (shaderPlainPath == nullptr || shaderPlainPath[0] == '\0') {
        return std::nullopt;
    }
    std::string selectedPath;
    DecodedShaderGraph graph;
    const std::vector<MaterialRenderBitmapDefinition> customBitmaps;
    if (!DecodeCPlugShaderApply(
                pack, shaderPlainPath, customBitmaps,
                &selectedPath, &graph)) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "standalone particle shader decode failure "
                         "path=%s passes=%zu bitmaps=%zu\n",
                         shaderPlainPath, graph.passes.size(),
                         graph.bitmaps.size());
        }
        return std::nullopt;
    }
    MaterialRenderDefinition definition;
    try {
        definition.SetShaderPaths(shaderPlainPath, std::move(selectedPath));
        definition.SetShaderClassId(graph.classId);
        definition.SetShaderRequirementFlags(graph.requirementFlags);
        definition.SetShaderFlags(graph.archiveFlags);
        definition.SetShaderVisibleId(graph.visibleId);
        definition.SetShaderApplyState(
                graph.applyField, graph.applyField2,
                graph.textureOperationConstant);
        definition.SetShaderTextureApplyMetadata(
                graph.textureApplyCount,
                graph.textureApplySlotsComplete);
        definition.ReplaceShaderTextureApplies(std::move(graph.textureApplies));
        definition.SetShaderPassesComplete(graph.shaderPassesComplete);
        if (graph.genericMaterial) {
            definition.SetGenericMaterial(*graph.genericMaterial);
        }
        definition.ReplaceBitmaps(std::move(graph.bitmaps));
        definition.ReplaceShaderPasses(std::move(graph.passes));
        definition.ReplaceShaderUvFunctions(std::move(graph.uvFunctions));
    } catch (const std::bad_alloc &) {
        return std::nullopt;
    }
    return definition;
}

std::optional<MaterialRenderDefinition> DecodeMaterialRenderArchive(
        const CPlugFilePack &pack,
        const char *materialPlainPath) {
    if (materialPlainPath == nullptr || materialPlainPath[0] == '\0') {
        return std::nullopt;
    }
    char selectedPath[512]{};
    ByteBuffer materialBytes;
    u32 classId = 0u;
    GbxBodyReferenceTable references;
    const bool selected = pack.SelectedPathForPlainRef(
            materialPlainPath, selectedPath, sizeof(selectedPath));
    const bool extracted = selected &&
            pack.ExtractPathWithStreamFeedbackStrict(
                    selectedPath, &materialBytes);
    const bool sized = extracted && !materialBytes.Empty() &&
            materialBytes.Size() <= UINT32_MAX;
    const bool parsed = sized &&
            GbxBodyOffsetReader::TryParseWithReferences(
                    materialBytes.Data(),
                    static_cast<u32>(materialBytes.Size()),
                    &classId,
                    &references);
    if (!selected || !extracted || !sized || !parsed ||
        classId != TMNF_CLASS_CPlugMaterial) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "material render header failure selected=%d extracted=%d sized=%d parsed=%d class=0x%08x path=%s selected_path=%s\n",
                         selected, extracted, sized, parsed, classId,
                         materialPlainPath, selectedPath);
        }
        return std::nullopt;
    }

    MaterialRenderDefinition definition;
    try {
        definition.SetMaterialPaths(materialPlainPath, selectedPath);
    } catch (const std::bad_alloc &) {
        return std::nullopt;
    }
    bool decoded = ParseMaterialRoot(materialBytes.Data(),
                                     static_cast<u32>(materialBytes.Size()),
                                     references,
                                     pack,
                                     materialPlainPath,
                                     &definition);
    if (!decoded) {
        // CPlugMaterial files are used both as material instances (a custom
        // material plus an external model) and directly as the model. The
        // latter starts with the same facade chunks but archives its device
        // shader table inline in 0x0907900d.
        definition = MaterialRenderDefinition();
        try {
            definition.SetMaterialPaths(materialPlainPath, selectedPath);
        } catch (const std::bad_alloc &) {
            return std::nullopt;
        }
        decoded = DecodeMaterialModelGraph(
                pack, materialPlainPath, selectedPath, &definition);
    }
    if (!decoded) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "material render body failure class=0x%08x body=0x%x bytes=%zu path=%s selected_path=%s\n",
                         classId, references.bodyOffset,
                         materialBytes.Size(), materialPlainPath,
                         selectedPath);
            std::fprintf(stderr, "material body words:");
            const u32 wordCount = std::min<u32>(
                    64u,
                    (static_cast<u32>(materialBytes.Size()) -
                     references.bodyOffset) /
                            4u);
            for (u32 index = 0u; index < wordCount; ++index) {
                std::fprintf(
                        stderr,
                        " %08x",
                        TmnfFormat::ArchiveBinary::ReadU32LE(
                                materialBytes.Data() + references.bodyOffset +
                                index * 4u));
            }
            std::fprintf(stderr, "\n");
        }
        return std::nullopt;
    }
    return definition;
}
