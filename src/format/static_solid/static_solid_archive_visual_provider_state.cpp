#include "format/static_solid/static_solid_archive_visual_provider_state.h"
#include <cstdio>
#include <cstdlib>
#include <stdint.h>

#include "format/archive/archive_binary32.h"
#include "format/static_solid/static_scene_archive_loader.h"
#include "format/static_solid/static_solid_archive_graph.h"
namespace {

constexpr u32 kArchiveVertexHasNormal = 0x20u;
constexpr u32 kArchiveVertexHasColor = 0x40u;
constexpr u32 kArchiveVertexPackedNormal = 0x80u;
constexpr u32 kArchiveVertexPackedColor = 0x100u;
constexpr u32 kArchiveVertexCompactLayout = 0x200u;

u32 ReadU32(const uint8_t *bytes) {
    return TmnfArchiveBinary32::ReadU32LittleEndian(bytes);
}

float ReadF32(const uint8_t *bytes) {
    return TmnfArchiveBinary32::ReadLittleEndian(bytes);
}

void UnpackSnorm10(u32 packed, float *x, float *y, float *z) {
    const int sx = ((int32_t)(packed << 22u)) >> 22;
    const int sy = ((int32_t)(packed << 12u)) >> 22;
    const int sz = ((int32_t)(packed << 2u)) >> 22;
    *x = (float)((double)sx / 511.0);
    *y = (float)((double)sy / 511.0);
    *z = (float)((double)sz / 511.0);
}

void WriteColorFromBgra(float (&color)[4], u32 bgra) {
    const float scale = 1.0f / 255.0f;
    color[0] = (float)((double)((bgra >> 16u) & 0xffu) * (double)scale);
    color[1] = (float)((double)((bgra >> 8u) & 0xffu) * (double)scale);
    color[2] = (float)((double)(bgra & 0xffu) * (double)scale);
    color[3] = (float)((double)((bgra >> 24u) & 0xffu) * (double)scale);
}

} // namespace

CGameCtnReplayStaticSolidVisualVertexFormat
CGameCtnReplayStaticSolidVisualVertexFormat::FromSerializedFlags(
        u32 serializedFlags) {
    const bool compact =
            (serializedFlags & kArchiveVertexCompactLayout) != 0u;
    return CGameCtnReplayStaticSolidVisualVertexFormat(
            !compact || (serializedFlags & kArchiveVertexHasNormal) != 0u,
            !compact || (serializedFlags & kArchiveVertexHasColor) != 0u,
            compact &&
                    (serializedFlags & kArchiveVertexPackedNormal) != 0u,
            compact &&
                    (serializedFlags & kArchiveVertexPackedColor) != 0u);
}

CGameCtnReplayStaticSolidVisualVertexFormat::
CGameCtnReplayStaticSolidVisualVertexFormat(bool newHasNormal,
                                            bool newHasColor,
                                            bool newPackedNormal,
                                            bool newPackedColor)
        : hasNormal(newHasNormal),
          hasColor(newHasColor),
          packedNormal(newPackedNormal),
          packedColor(newPackedColor) {}

u32 CGameCtnReplayStaticSolidVisualVertexFormat::FaceRecordStride() const {
    u32 stride = 12u;
    if (hasNormal) {
        stride += packedNormal ? 4u : 12u;
    }
    if (hasColor) {
        stride += packedColor ? 4u : 16u;
    }
    return stride;
}

int CGameCtnReplayStaticSolidVisualVertexFormat::CopyArchiveVerticesToGx(
        const uint8_t *sourceBytes,
        u32 sourceStride,
        u32 sourceByteCount,
        u32 vertexCount,
        GxVertex *destination) const {
    if (destination == nullptr ||
        sourceBytes == nullptr ||
        vertexCount == 0u ||
        sourceStride == 0u ||
        sourceByteCount < (size_t)vertexCount * (size_t)sourceStride ||
        sourceStride != FaceRecordStride()) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "visual vertex decode rejected destination=%d source=%d "
                         "count=%u stride=%u expected=%u bytes=%u required=%zu "
                         "normal=%d/%d color=%d/%d\n",
                         destination != nullptr,
                         sourceBytes != nullptr,
                         vertexCount,
                         sourceStride,
                         FaceRecordStride(),
                         sourceByteCount,
                         static_cast<size_t>(vertexCount) * sourceStride,
                         hasNormal, packedNormal, hasColor, packedColor);
        }
        return 0;
    }

    for (u32 i = 0; i < vertexCount; i++) {
        const uint8_t *src =
                sourceBytes + (size_t)i * (size_t)sourceStride;
        GxVertex &vertex = destination[i];
        u32 srcOffset = 0u;

        vertex.position.x = ReadF32(src + srcOffset + 0u);
        vertex.position.y = ReadF32(src + srcOffset + 4u);
        vertex.position.z = ReadF32(src + srcOffset + 8u);
        srcOffset += 12u;

        if (hasNormal) {
            if (packedNormal) {
                UnpackSnorm10(ReadU32(src + srcOffset),
                              &vertex.normal.x,
                              &vertex.normal.y,
                              &vertex.normal.z);
                srcOffset += 4u;
            } else {
                vertex.normal = {
                        ReadF32(src + srcOffset),
                        ReadF32(src + srcOffset + 4u),
                        ReadF32(src + srcOffset + 8u)};
                srcOffset += 12u;
            }
        } else {
            vertex.normal.x = 0.0f;
            vertex.normal.y = 1.0f;
            vertex.normal.z = 0.0f;
        }

        if (hasColor) {
            if (packedColor) {
                WriteColorFromBgra(vertex.color, ReadU32(src + srcOffset));
            } else {
                vertex.color[0] = ReadF32(src + srcOffset);
                vertex.color[1] = ReadF32(src + srcOffset + 4u);
                vertex.color[2] = ReadF32(src + srcOffset + 8u);
                vertex.color[3] = ReadF32(src + srcOffset + 12u);
            }
        } else {
            vertex.color[0] = 1.0f;
            vertex.color[1] = 1.0f;
            vertex.color[2] = 1.0f;
            vertex.color[3] = 1.0f;
        }
    }
    return 1;
}

CGameCtnReplayStaticSolidVisualGeometryDefinition
CGameCtnReplayStaticSolidVisualGeometryDefinition::FromArchiveHeader(
        StaticSolidArchiveId payload,
        u32 visualNodeIndex,
        u32 serializedFlags,
        u32 vertexCount,
        const GmBoxAligned &boundingBox) {
    CGameCtnReplayStaticSolidVisualGeometryDefinition geometry;
    geometry.definition.BeginGeometry(
            CGameCtnReplayStaticSolidArchiveNodeIdentity::FromPayloadAndArchiveIndex(
                    payload,
                    visualNodeIndex),
            serializedFlags,
            vertexCount,
            boundingBox);
    geometry.ready = 1;
    return geometry;
}

int CGameCtnReplayStaticSolidVisualGeometryDefinition::IsReady() const {
    return ready != 0;
}

u32 CGameCtnReplayStaticSolidVisualGeometryDefinition::VertexCount() const {
    return definition.VertexCount();
}

u32 CGameCtnReplayStaticSolidVisualGeometryDefinition::SerializedFlags() const {
    return definition.SerializedFlags();
}

u32 CGameCtnReplayStaticSolidVisualGeometryDefinition::FaceRecordStride()
        const {
    return CGameCtnReplayStaticSolidVisualVertexFormat::FromSerializedFlags(
            definition.SerializedFlags()).FaceRecordStride();
}

void CGameCtnReplayStaticSolidVisualGeometryDefinition::BindVertexRecords(
        CGameCtnReplayStaticSolidArchivePayloadSlice vertexRecords) {
    definition.BindVertexRecords(vertexRecords);
}

void CGameCtnReplayStaticSolidVisualGeometryDefinition::MarkSprite() {
    definition.MarkSprite();
}

void CGameCtnReplayStaticSolidVisualGeometryDefinition::BindSpriteParameters(
        u32 flags,
        const GmVec3 &globalDirection,
        const GmVec2 &pivotPoint) {
    definition.BindSpriteParameters(flags, globalDirection, pivotPoint);
}

void CGameCtnReplayStaticSolidVisualGeometryDefinition::BindSpriteAtlasGrid(
        u32 atlasGridU,
        u32 atlasGridV) {
    definition.BindSpriteAtlasGrid(atlasGridU, atlasGridV);
}

bool CGameCtnReplayStaticSolidVisualGeometryDefinition::
        AppendTexCoordStream(
                u32 dimension,
                CGameCtnReplayStaticSolidArchivePayloadSlice records) {
    return definition.AppendTexCoordStream(dimension, records);
}

void CGameCtnReplayStaticSolidVisualGeometryDefinition::BindTangents(
        CGameCtnReplayStaticSolidArchivePayloadSlice tangents,
        CGameCtnReplayStaticSolidArchivePayloadSlice binormals) {
    definition.BindTangents(tangents, binormals);
}

void CGameCtnReplayStaticSolidVisualGeometryDefinition::BindIndexBuffer(
        u32 indexCount,
        CGameCtnReplayStaticSolidArchivePayloadSlice indices) {
    definition.BindIndexBuffer(indexCount, indices);
}

const CGameCtnReplayStaticSolidArchiveVisualGeometryDefinition &
CGameCtnReplayStaticSolidVisualGeometryDefinition::ArchiveDefinition() const {
    return definition;
}

void StaticSolidArchiveVisualState::StartGeometry(
        CGameCtnReplayStaticSolidVisualGeometryDefinition geometry) {
    activeGeometry = geometry;
}

int StaticSolidArchiveVisualState::
        StartGeometryAndCommit(
                StaticSolidArchiveLoadSession *store,
                CGameCtnReplayStaticSolidVisualGeometryDefinition geometry) {
    StartGeometry(geometry);
    return store == nullptr ||
           store->MutableArchiveGraph()
                   .SurfaceGraph()
                   .AddVisualProviderDefinition(activeGeometry.ArchiveDefinition());
}

int StaticSolidArchiveVisualState::HasActiveGeometry()
        const {
    return activeGeometry.IsReady();
}

CGameCtnReplayStaticSolidVisualGeometryDefinition &
StaticSolidArchiveVisualState::ActiveGeometry() {
    return activeGeometry;
}

const CGameCtnReplayStaticSolidVisualGeometryDefinition &
StaticSolidArchiveVisualState::ActiveGeometry() const {
    return activeGeometry;
}

int StaticSolidArchiveVisualState::
        CommitActiveGeometry(StaticSolidArchiveLoadSession *store)
                const {
    return store == nullptr ||
           store->MutableArchiveGraph()
                   .SurfaceGraph()
                   .UpdateVisualProviderDefinition(
                           activeGeometry.ArchiveDefinition());
}
