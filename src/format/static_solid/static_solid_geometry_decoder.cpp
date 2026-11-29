#include "format/static_solid/static_solid_geometry_decoder.h"
#include <stdint.h>
#include <utility>

#include "format/static_solid/static_scene_archive_loader.h"
#include "format/static_solid/static_solid_archive_visual_provider_state.h"
#include "format/archive/archive_binary32.h"
namespace {

float ReadF32(const uint8_t *bytes) {
    return TmnfArchiveBinary32::ReadLittleEndian(bytes);
}

GmVec3 UnpackSnorm10(const uint8_t *bytes) {
    const u32 packed =
            TmnfArchiveBinary32::ReadU32LittleEndian(bytes);
    const int sx = (static_cast<int32_t>(packed << 22u)) >> 22;
    const int sy = (static_cast<int32_t>(packed << 12u)) >> 22;
    const int sz = (static_cast<int32_t>(packed << 2u)) >> 22;
    return {
            static_cast<float>(static_cast<double>(sx) / 511.0),
            static_cast<float>(static_cast<double>(sy) / 511.0),
            static_cast<float>(static_cast<double>(sz) / 511.0)};
}

void WriteColorFromBgra(float (&color)[4], u32 bgra) {
    constexpr float scale = 1.0f / 255.0f;
    color[0] = static_cast<float>(
            static_cast<double>((bgra >> 16u) & 0xffu) * scale);
    color[1] = static_cast<float>(
            static_cast<double>((bgra >> 8u) & 0xffu) * scale);
    color[2] = static_cast<float>(
            static_cast<double>(bgra & 0xffu) * scale);
    color[3] = static_cast<float>(
            static_cast<double>((bgra >> 24u) & 0xffu) * scale);
}

}  // namespace

bool DecodeStaticSolidTexCoordStream(
        const uint8_t *bytes,
        u32 recordCount,
        u32 dimension,
        u32 recordStride,
        GxTexCoordSet *destination) {
    if (bytes == nullptr || destination == nullptr ||
        dimension < 2u || dimension > 4u ||
        recordStride != dimension * sizeof(float)) {
        return false;
    }
    GxTexCoordSet decoded = GxTexCoordSet::Create(
            static_cast<GxTexCoordDimension>(dimension - 2u),
            recordCount);
    for (u32 vertex = 0u; vertex < recordCount; ++vertex) {
        const uint8_t *source =
                bytes + static_cast<size_t>(vertex) * recordStride;
        GxTexCoord4 coordinate{
                ReadF32(source),
                ReadF32(source + 4u),
                0.0f,
                1.0f};
        if (dimension >= 3u) {
            coordinate.w = ReadF32(source + 8u);
        }
        if (dimension >= 4u) {
            coordinate.q = ReadF32(source + 12u);
        }
        decoded.SetCoordinate(vertex, coordinate);
    }
    *destination = std::move(decoded);
    return true;
}

StaticSolidDecodedPayloads::
        StaticSolidDecodedPayloads(
                StaticSolidArchiveLoadSession &archive)
        : store(archive) {}

StaticSolidArchiveDecodedBytes
StaticSolidDecodedPayloads::Slice(
        StaticSolidArchiveId payload,
        CGameCtnReplayStaticSolidArchivePayloadSlice slice) const {
    if (!slice.HasRecords()) {
        return StaticSolidArchiveDecodedBytes::Empty();
    }
    if (!payload.IsValid()) {
        return StaticSolidArchiveDecodedBytes::Missing();
    }
    return store.DecodedPayloadBytes(payload,
                                     slice.ByteOffset(),
                                     slice.ByteCount());
}

StaticSolidDecodedVisualGeometry
StaticSolidDecodedVisualGeometry::FromArchiveDefinition(
        const CGameCtnReplayStaticSolidArchiveVisualGeometryDefinition &definition,
        const StaticSolidDecodedPayloads
                &decodedPayloads) {
    StaticSolidDecodedVisualGeometry geometry;
    geometry.BindBox(definition.BoundingBox());
    geometry.splitCount = definition.SplitCount();
    const auto splitRecords = definition.SplitRecords();
    const auto splitBytes = decodedPayloads.Slice(
            definition.VisualProvider().Payload(), splitRecords);
    if (splitBytes.IsAvailable() && splitRecords.RecordStride() == 32u &&
        splitRecords.RecordCount() == geometry.splitCount) {
        geometry.splits.reserve(geometry.splitCount);
        for (u32 index = 0u; index < geometry.splitCount; ++index) {
            const uint8_t *source = splitBytes.Bytes() +
                    static_cast<size_t>(index) * 32u;
            StaticSolidVisualSplit split;
            split.indexStart = TmnfArchiveBinary32::ReadU32LittleEndian(source);
            split.vertexStart = TmnfArchiveBinary32::ReadU32LittleEndian(source + 4u);
            split.bounds.center = {ReadF32(source + 8u), ReadF32(source + 12u),
                                   ReadF32(source + 16u)};
            split.bounds.halfExtents = {ReadF32(source + 20u), ReadF32(source + 24u),
                                        ReadF32(source + 28u)};
            geometry.splits.push_back(split);
        }
    }
    geometry.sprite = definition.IsSprite();
    geometry.spriteDefinition = definition.SpriteDefinition();

    const CGameCtnReplayStaticSolidArchivePayloadSlice vertexRecords =
            definition.VertexRecords();
    const CGameCtnReplayStaticSolidArchivePayloadSlice indexRecords =
            definition.Indices();
    const StaticSolidArchiveDecodedBytes vertexBytes =
            decodedPayloads.Slice(
            definition.VisualProvider().Payload(),
            vertexRecords);
    const StaticSolidArchiveDecodedBytes indexBytes =
            decodedPayloads.Slice(
            definition.VisualProvider().Payload(),
            indexRecords);
    geometry.BindVertexStream(definition.SerializedFlags(),
                              definition.VertexCount(),
                              definition.VertexCount(),
                              vertexBytes.IsAvailable()
                                      ? vertexBytes.Bytes()
                                      : nullptr,
                              vertexRecords);
    geometry.BindIndexBuffer(definition.IndexCount(),
                             indexBytes.IsAvailable()
                                     ? indexBytes.Bytes()
                                     : nullptr,
                             indexRecords);

    for (const auto &stream : definition.TexCoordStreams()) {
        const StaticSolidArchiveDecodedBytes bytes =
                decodedPayloads.Slice(
                        definition.VisualProvider().Payload(),
                        stream.records);
        if (!bytes.IsAvailable()) {
            continue;
        }
        GxTexCoordSet set;
        if (DecodeStaticSolidTexCoordStream(
                    bytes.Bytes(),
                    definition.VertexCount(),
                    stream.dimension,
                    stream.records.RecordStride(),
                    &set)) {
            geometry.texCoordSets.push_back(std::move(set));
        }
    }

    const auto decodeVectors =
            [&](CGameCtnReplayStaticSolidArchivePayloadSlice records,
                std::vector<GmVec3> &destination) {
        const StaticSolidArchiveDecodedBytes bytes =
                decodedPayloads.Slice(
                        definition.VisualProvider().Payload(), records);
        if (!bytes.IsAvailable() ||
            (records.RecordStride() != 4u &&
             records.RecordStride() != 12u)) {
            return;
        }
        destination.reserve(records.RecordCount());
        for (u32 index = 0u; index < records.RecordCount(); ++index) {
            const uint8_t *source = bytes.Bytes() +
                    static_cast<size_t>(index) * records.RecordStride();
            destination.push_back(records.RecordStride() == 4u
                    ? UnpackSnorm10(source)
                    : GmVec3{ReadF32(source), ReadF32(source + 4u),
                             ReadF32(source + 8u)});
        }
    };
    decodeVectors(definition.Tangents(), geometry.tangents);
    decodeVectors(definition.Binormals(), geometry.binormals);
    return geometry;
}

void StaticSolidDecodedVisualGeometry::BindBox(
        const GmBoxAligned &newBoundingBox) {
    boundingBox = newBoundingBox;
}

void StaticSolidDecodedVisualGeometry::BindVertexStream(
        u32 newSerializedFlags,
        u32 newVertexCount,
        u32 newTexCoordVertexCount,
        const uint8_t *newVertexRecordBytes,
        CGameCtnReplayStaticSolidArchivePayloadSlice newVertexRecords) {
    serializedFlags = newSerializedFlags;
    vertexCount = newVertexCount;
    texCoordVertexCount = newTexCoordVertexCount;
    vertexRecordBytes = newVertexRecordBytes;
    vertexRecords = newVertexRecords;
}

void StaticSolidDecodedVisualGeometry::BindIndexBuffer(
        u32 newIndexCount,
        const uint8_t *newIndexBytes,
        CGameCtnReplayStaticSolidArchivePayloadSlice newIndices) {
    indexCount = newIndexCount;
    indexBytes = newIndexBytes;
    indices = newIndices;
}

u32 StaticSolidDecodedVisualGeometry::VertexCount() const {
    return vertexCount;
}

u32 StaticSolidDecodedVisualGeometry::TexCoordVertexCount()
        const {
    return texCoordVertexCount;
}

u32 StaticSolidDecodedVisualGeometry::IndexCount() const {
    return indexCount;
}

int StaticSolidDecodedVisualGeometry::CopyVerticesToGx(
        GxVertex *destination) const {
    if (sprite) {
        const u32 stride = vertexRecords.RecordStride();
        const bool supportedLayout =
                (serializedFlags == 0x3b0u && stride == 24u) ||
                (serializedFlags == 0x3f0u && stride == 28u);
        if (destination == nullptr || vertexRecordBytes == nullptr ||
            !supportedLayout ||
            vertexRecords.ByteCount() <
                    static_cast<size_t>(vertexCount) * stride) {
            return 0;
        }
        for (u32 index = 0u; index < vertexCount; ++index) {
            const uint8_t *source = vertexRecordBytes +
                    static_cast<size_t>(index) * stride;
            GxVertex &vertex = destination[index];
            vertex.position = {
                    ReadF32(source), ReadF32(source + 4u),
                    ReadF32(source + 8u)};
            vertex.normal = {
                    ReadF32(source + 12u), ReadF32(source + 16u),
                    ReadF32(source + 20u)};
            vertex.color[0] = 1.0f;
            vertex.color[1] = 1.0f;
            vertex.color[2] = 1.0f;
            vertex.color[3] = 1.0f;
            if (stride == 28u) {
                WriteColorFromBgra(
                        vertex.color,
                        TmnfArchiveBinary32::ReadU32LittleEndian(source + 24u));
            }
        }
        return 1;
    }
    return CGameCtnReplayStaticSolidVisualVertexFormat::FromSerializedFlags(
            serializedFlags)
            .CopyArchiveVerticesToGx(vertexRecordBytes,
                                     vertexRecords.RecordStride(),
                                     vertexRecords.ByteCount(),
                                     vertexCount,
                                     destination);
}

bool StaticSolidDecodedVisualGeometry::IsSprite() const {
    return sprite;
}

u32 StaticSolidDecodedVisualGeometry::SpriteRecordStride() const {
    return sprite ? vertexRecords.RecordStride() : 0u;
}

const StaticSolidArchiveSpriteDefinition &
StaticSolidDecodedVisualGeometry::SpriteDefinition() const {
    return spriteDefinition;
}

void StaticSolidDecodedVisualGeometry::CopyIndicesTo(
        uint16_t *destination) const {
    if (destination == nullptr ||
        indexBytes == nullptr ||
        !indices.HasRecords()) {
        return;
    }
    if (indices.ByteCount() <
        static_cast<size_t>(indexCount) * sizeof(uint16_t)) {
        return;
    }
    for (u32 index = 0u; index < indexCount; index++) {
        const uint8_t *source =
                indexBytes + static_cast<size_t>(index) * sizeof(uint16_t);
        destination[index] = static_cast<uint16_t>(
                static_cast<uint16_t>(source[0]) |
                static_cast<uint16_t>(source[1]) << 8u);
    }
}

const GmBoxAligned &
StaticSolidDecodedVisualGeometry::BoundingBox() const {
    return boundingBox;
}

const std::vector<GxTexCoordSet> &
StaticSolidDecodedVisualGeometry::TexCoordSets() const {
    return texCoordSets;
}

const std::vector<GmVec3> &
StaticSolidDecodedVisualGeometry::Tangents() const {
    return tangents;
}

const std::vector<GmVec3> &
StaticSolidDecodedVisualGeometry::Binormals() const {
    return binormals;
}

void StaticSolidArchiveVisual::InstallGeometry(
        StaticSolidDecodedVisualGeometry newGeometry) {
    std::vector<GxVertex> ownedVertices(newGeometry.VertexCount());
    std::vector<uint16_t> ownedIndices(newGeometry.IndexCount());
    if (!ownedVertices.empty() &&
        !newGeometry.CopyVerticesToGx(ownedVertices.data())) {
        ownedVertices.clear();
    }
    if (!ownedIndices.empty()) {
        newGeometry.CopyIndicesTo(ownedIndices.data());
    }
    SetOwnedGeometry(std::move(ownedVertices), std::move(ownedIndices));
    // SChunkFlags::ConvertToFlags (0085d2d0) preserves geometry-static bit 3.
    SetGeometryStatic(newGeometry.IsGeometryStatic());
    RemoveTexCoordSetAll();
    for (const GxTexCoordSet &source : newGeometry.TexCoordSets()) {
        GxTexCoordSet copy = source;
        AddTexCoordSet(copy);
    }
    tangents = newGeometry.Tangents();
    binormals = newGeometry.Binormals();
    archiveTexCoordVertexCount = newGeometry.TexCoordVertexCount();
    SetNativeSplits(newGeometry.SplitCount(), newGeometry.Splits());
    // Visual archive chunks never serialize the optional +76 face-cull data.
    SetNativeFaceCullDisabled(true);
    archiveSprite = newGeometry.IsSprite();
    archiveSpriteRecordStride = newGeometry.SpriteRecordStride();
    archiveSpriteDefinition = newGeometry.SpriteDefinition();
    SetBoundingBox(newGeometry.BoundingBox());
    // Native refreshes a tree's local-box provider before VPacker consumes
    // it. StaticSolidArchiveVisual used to override that refresh with a
    // no-op, leaving the common zero archive placeholder as a point box.
    ComputeBoundingBox(0xffffffffu, 0xffffffffu);
}

void StaticSolidArchiveVisual::ConfigureGeometry(
        StaticSolidDecodedVisualGeometry newGeometry) {
    InstallGeometry(newGeometry);
}

u32 StaticSolidArchiveVisual::TexCoordVertexCount() const {
    return archiveTexCoordVertexCount;
}

void StaticSolidArchiveVisual::ComputeBoundingBox(
        unsigned long flags,
        unsigned long subVisual) {
    // Sprite positions are centers, not their expanded geometry. Native cloud
    // shading uses the authored box, including the archived sprite expansion.
    if (archiveSprite) {
        return;
    }
    CPlugVisual3D::ComputeBoundingBox(flags, subVisual);
}

CPlugVisual *
StaticSolidArchiveVisual::Visual() {
    return this;
}

bool StaticSolidArchiveVisual::IsSprite() const {
    return archiveSprite;
}

u32 StaticSolidArchiveVisual::SpriteRecordStride() const {
    return archiveSprite ? archiveSpriteRecordStride : 0u;
}

const StaticSolidArchiveSpriteDefinition &
StaticSolidArchiveVisual::SpriteDefinition() const {
    return archiveSpriteDefinition;
}
