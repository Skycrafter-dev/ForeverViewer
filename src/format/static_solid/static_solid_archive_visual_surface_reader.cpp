#include "format/static_solid/static_solid_archive_visual_surface_reader.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include "format/static_solid/static_solid_archive_byte_stream.h"
#include "format/static_solid/static_solid_archive_chunk_dispatcher.h"
#include "format/static_solid/static_solid_archive_cmwid_state.h"
#include "format/static_solid/static_solid_archive_node_graph.h"
#include "format/static_solid/static_solid_archive_surface_geom_reader.h"
#include "format/static_solid/static_solid_archive_surface_reader.h"
#include "format/static_solid/static_solid_archive_visual_provider_reader.h"
#include "format/static_solid/static_solid_archive_visual_provider_state.h"
#include "format/static_solid/static_solid_archive_visual_surface_chunk_ids.h"
namespace {

struct CGameCtnReplayStaticSolidSkippedNodeRefs {
  static int
  ReadSingle(CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs);
  static int
  ReadFastBuffer(CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
                 CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs);
};

struct GxLightArchiveParser {
  int Read(const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
           u32 classId, u32 chunkId);
};

class CGameCtnReplayStaticSolidVisualSurfaceParser {
public:
  explicit CGameCtnReplayStaticSolidVisualSurfaceParser(
      const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context);

  int Read(CGameCtnReplayStaticSolidArchiveByteStream *byteStream, u32 classId,
           u32 chunkId);

private:
  int ReadCountedByteRecords(
      CGameCtnReplayStaticSolidArchiveByteStream *byteStream, u32 recordSize);
  int ReadVisualSurfaceBase(
      CGameCtnReplayStaticSolidArchiveByteStream *byteStream);

  const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context_;
};

class CGameCtnReplayStaticSolidSurfaceGeomParser {
public:
  explicit CGameCtnReplayStaticSolidSurfaceGeomParser(
      const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context);

  int Read(CGameCtnReplayStaticSolidArchiveByteStream *byteStream, u32 chunkId);

private:
  const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context_;
};

struct CGameCtnReplayStaticSolidIndexBufferParser {
  int Read(CGameCtnReplayStaticSolidArchiveByteStream *byteStream, u32 chunkId);
};

int CGameCtnReplayStaticSolidSkippedNodeRefs::ReadSingle(
    CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
  return nodeRefs != nullptr && nodeRefs->ReadNodPtr(nullptr);
}

int CGameCtnReplayStaticSolidSkippedNodeRefs::ReadFastBuffer(
    CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
    CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
  if (byteStream == nullptr || nodeRefs == nullptr) {
    return 0;
  }
  constexpr u32 kMaxArchivedRefCount = 0x100000u;
  u32 reservedWord = 0u;
  u32 count = 0u;
  if (!byteStream->ReadU32(&reservedWord) || !byteStream->ReadU32(&count) ||
      count > kMaxArchivedRefCount) {
    return 0;
  }
  for (u32 i = 0u; i < count; i++) {
    if (!ReadSingle(nodeRefs)) {
      return 0;
    }
  }
  return 1;
}

int GxLightArchiveParser::Read(
    const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
    u32 classId, u32 chunkId) {
  CGameCtnReplayStaticSolidArchiveByteStream *byteStream = context.byteStream;
  if (byteStream == nullptr) {
    return 0;
  }
  switch (chunkId) {
  case TMNF_CLASS_GxLight:
  case ArchiveChunkIdValue(GxLightArchiveChunkId::LegacyBaseState1):
  case ArchiveChunkIdValue(GxLightArchiveChunkId::LegacyBaseState2):
  case ArchiveChunkIdValue(GxLightArchiveChunkId::LegacyBaseState3):
  case ArchiveChunkIdValue(GxLightArchiveChunkId::LegacyBaseState4):
  case ArchiveChunkIdValue(GxLightArchiveChunkId::LegacyBaseState5):
  case ArchiveChunkIdValue(GxLightArchiveChunkId::LegacyBaseState6):
  case ArchiveChunkIdValue(GxLightArchiveChunkId::LegacyBaseState7):
  case ArchiveChunkIdValue(GxLightArchiveChunkId::LegacyBaseState8):
    return 1;
  case ArchiveChunkIdValue(GxLightArchiveChunkId::FullLightState):
    {
      std::array<float, 3> baseRgb{};
      u32 flags = 0u;
      float intensity = 0.0f;
      float shadowIntensity = 1.0f;
      float flareIntensity = 1.0f;
      std::array<float, 3> shadowColor{};
      // Color, flags, Intensity, three multipliers, ShadowIntensity,
      // FlareIntensity, ShadowColor.
      if (!byteStream->ReadF32(&baseRgb[0]) ||
          !byteStream->ReadF32(&baseRgb[1]) ||
          !byteStream->ReadF32(&baseRgb[2]) ||
          !byteStream->ReadU32(&flags) ||
          !byteStream->ReadF32(&intensity) || !byteStream->Skip(12u) ||
          !byteStream->ReadF32(&shadowIntensity) || !byteStream->ReadF32(&flareIntensity) ||
          !byteStream->ReadF32(&shadowColor[0]) ||
          !byteStream->ReadF32(&shadowColor[1]) ||
          !byteStream->ReadF32(&shadowColor[2])) {
        return 0;
      }
      if (classId == TMNF_CLASS_GxLightDirectional &&
          context.archiveNodeGraph != nullptr) {
        StaticSceneDirectionalLight definition;
        if (const auto *known = context.archiveNodeGraph->GxLightDirectionalForNode(
                    context.currentArchiveNode)) {
          definition = *known;
        }
        definition.flags = flags;
        definition.intensity = intensity;
        definition.flareIntensity = flareIntensity;
        definition.shadowIntensity = shadowIntensity;
        definition.shadowColor = shadowColor;
        if (!context.archiveNodeGraph->RememberGxLightDirectional(
                context.currentArchiveNode, definition)) {
          return 0;
        }
      }
      return context.archiveNodeGraph == nullptr ||
             context.archiveNodeGraph->RememberGxLightIntensityRgb(
                 context.currentArchiveNode,
                 {baseRgb[0] * intensity, baseRgb[1] * intensity,
                  baseRgb[2] * intensity});
    }
  case ArchiveChunkIdValue(GxLightPointArchiveChunkId::RadiusAndImageRadius):
    return byteStream->Skip(8u);
  case ArchiveChunkIdValue(GxLightBallArchiveChunkId::FullState):
    return byteStream->Skip(44u);
  case ArchiveChunkIdValue(GxLightSpotArchiveChunkId::Root):
    return byteStream->Skip(12u);
  case ArchiveChunkIdValue(GxLightSpotArchiveChunkId::LegacyState):
    return byteStream->Skip(16u);
  case ArchiveChunkIdValue(GxLightSpotArchiveChunkId::FullState):
    return byteStream->Skip(28u);
  case ArchiveChunkIdValue(GxLightFrustumArchiveChunkId::Root):
    return byteStream->Skip(36u);
  case ArchiveChunkIdValue(GxLightFrustumArchiveChunkId::LegacyState1):
  case ArchiveChunkIdValue(GxLightFrustumArchiveChunkId::LegacyState2):
  case ArchiveChunkIdValue(GxLightFrustumArchiveChunkId::LegacyState4):
  case ArchiveChunkIdValue(GxLightFrustumArchiveChunkId::State):
  case ArchiveChunkIdValue(GxLightFrustumArchiveChunkId::FullState):
    return byteStream->Skip(32u);
  case ArchiveChunkIdValue(GxLightFrustumArchiveChunkId::LegacyState3):
    return byteStream->Skip(40u);
  case TMNF_CLASS_GxLightAmbient:
    if (classId != TMNF_CLASS_GxLightAmbient) {
      return 0;
    } else {
      CGameCtnReplayStaticSolidArchiveNodeGraph::
          GxLightAmbientArchiveDefinition definition;
      return byteStream->ReadF32(&definition.heightMin) &&
             byteStream->ReadF32(&definition.heightMax) &&
             (context.archiveNodeGraph == nullptr ||
              context.archiveNodeGraph->RememberGxLightAmbient(
                  context.currentArchiveNode, definition));
    }
  case TMNF_CLASS_GxLightDirectional:
    return classId == TMNF_CLASS_GxLightDirectional && byteStream->Skip(12u);
  case ArchiveChunkIdValue(GxLightDirectionalArchiveChunkId::EnabledVector):
  case ArchiveChunkIdValue(
      GxLightDirectionalArchiveChunkId::EnabledVectorAndAngles):
    {
      StaticSceneDirectionalLight definition;
      if (context.archiveNodeGraph != nullptr) {
        if (const auto *known = context.archiveNodeGraph->GxLightDirectionalForNode(
                    context.currentArchiveNode)) {
          definition = *known;
        }
      }
      u32 enabled = 0u;
      if (classId != TMNF_CLASS_GxLightDirectional ||
          !byteStream->ReadU32(&enabled) ||
          !byteStream->ReadF32(&definition.shadowFarPoint[0]) ||
          !byteStream->ReadF32(&definition.shadowFarPoint[1]) ||
          !byteStream->ReadF32(&definition.shadowFarPoint[2]) ||
          (chunkId == ArchiveChunkIdValue(
              GxLightDirectionalArchiveChunkId::EnabledVectorAndAngles) &&
           !byteStream->Skip(8u))) {
        return 0;
      }
      definition.shadowFarPointEnabled = enabled != 0u;
      return context.archiveNodeGraph == nullptr ||
             context.archiveNodeGraph->RememberGxLightDirectional(
                 context.currentArchiveNode, definition);
    }
  case ArchiveChunkIdValue(GxLightDirectionalArchiveChunkId::DirectionVector):
    return classId == TMNF_CLASS_GxLightDirectional && byteStream->Skip(12u);
  case ArchiveChunkIdValue(GxLightDirectionalArchiveChunkId::DirectionColor):
    return classId == TMNF_CLASS_GxLightDirectional && byteStream->Skip(16u);
  case ArchiveChunkIdValue(GxLightDirectionalArchiveChunkId::AngularLimits):
    return classId == TMNF_CLASS_GxLightDirectional && byteStream->Skip(8u);
  default:
    return 0;
  }
}

CGameCtnReplayStaticSolidVisualSurfaceParser::
    CGameCtnReplayStaticSolidVisualSurfaceParser(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context)
    : context_(context) {}

int CGameCtnReplayStaticSolidVisualSurfaceParser::ReadCountedByteRecords(
    CGameCtnReplayStaticSolidArchiveByteStream *byteStream, u32 recordSize) {
  if (byteStream == nullptr) {
    return 0;
  }
  constexpr u32 kMaxRecordCount = 0x100000u;
  u32 count = 0u;
  if (!byteStream->ReadU32(&count) || count > kMaxRecordCount) {
    return 0;
  }
  return byteStream->SkipCounted(count, recordSize);
}

int CGameCtnReplayStaticSolidVisualSurfaceParser::ReadVisualSurfaceBase(
    CGameCtnReplayStaticSolidArchiveByteStream *byteStream) {
  return context_.cmwIdState != nullptr &&
         context_.cmwIdState->ReadSkip(*byteStream) &&
         CGameCtnReplayStaticSolidSkippedNodeRefs::ReadFastBuffer(
             byteStream, context_.nodeRefs);
}

int CGameCtnReplayStaticSolidVisualSurfaceParser::Read(
    CGameCtnReplayStaticSolidArchiveByteStream *byteStream, u32 classId,
    u32 chunkId) {
  if (byteStream == nullptr || context_.cmwIdState == nullptr ||
      context_.nodeRefs == nullptr) {
    return 0;
  }
  switch (chunkId) {
  case TMNF_CLASS_CPlugVisual:
  case ArchiveChunkIdValue(CPlugVisualArchiveChunkId::LegacyEmpty2):
  case ArchiveChunkIdValue(CPlugVisualArchiveChunkId::GeometryHeader):
  case ArchiveChunkIdValue(CPlugVisualArchiveChunkId::LegacyEmpty7):
  case ArchiveChunkIdValue(CPlugVisualArchiveChunkId::LegacyEmpty8):
  case ArchiveChunkIdValue(CPlugVisualArchiveChunkId::LegacyEmptyA):
  case ArchiveChunkIdValue(CPlugVisualArchiveChunkId::LegacyEmptyC):
  case ArchiveChunkIdValue(CPlugVisualArchiveChunkId::LegacyEmptyD):
  case TMNF_CLASS_CPlugVisual3D:
  case ArchiveChunkIdValue(CPlugVisual3DArchiveChunkId::VertexStream):
  case ArchiveChunkIdValue(
      CPlugVisual3DArchiveChunkId::VertexStreamAndTangents):
    return 1;
  case ArchiveChunkIdValue(CPlugVisualArchiveChunkId::Identifier):
    return context_.cmwIdState->ReadSkip(*byteStream);
  case ArchiveChunkIdValue(CPlugVisualArchiveChunkId::FuncVisualRef):
    return CGameCtnReplayStaticSolidSkippedNodeRefs::ReadSingle(
        context_.nodeRefs);
  case ArchiveChunkIdValue(CPlugVisualArchiveChunkId::Vec3Array):
    return ReadCountedByteRecords(byteStream, 12u);
  case ArchiveChunkIdValue(CPlugVisualArchiveChunkId::LegacyWord6):
  case ArchiveChunkIdValue(CPlugVisualArchiveChunkId::LegacyWord9):
    return byteStream->Skip(4u);
  case ArchiveChunkIdValue(CPlugVisualArchiveChunkId::Record32Array):
    {
      // CPlugVisual chunk 0x0900600b serializes two starts, then an aligned
      // box. Runtime SSplit adds two transient words that are not archived.
      u32 count = 0u;
      if (!byteStream->ReadU32(&count) || count > 0x100000u ||
          !byteStream->SkipCounted(count, 32u)) return 0;
      if (context_.visualProviderState != nullptr &&
          context_.visualProviderState->HasActiveGeometry()) {
        context_.visualProviderState->ActiveGeometry().BindSplitRecords(
            CGameCtnReplayStaticSolidArchivePayloadSlice::FromRecords(
                byteStream->Offset() - count * 32u, count, 32u));
        return context_.visualProviderState->CommitActiveGeometry(
                context_.materialStore);
      }
      return 1;
    }
  case ArchiveChunkIdValue(CPlugVisualArchiveChunkId::VisualGeometryProvider):
    return StaticSolidArchiveVisualReader::ParseVisualGeometryProvider(
        byteStream, context_.visualProviderState, context_.materialStore,
        context_.payload, context_.currentArchiveNode);
  case TMNF_CLASS_CPlugSurface:
    return ReadVisualSurfaceBase(byteStream);
  case ArchiveChunkIdValue(CPlugVisual3DArchiveChunkId::MaterialRef):
    {
      u32 materialNodeIndex = ArchiveNodeReference::InvalidIndex;
      if (!context_.nodeRefs->ReadNodPtr(&materialNodeIndex)) {
        return 0;
      }
      if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr &&
          context_.archiveNodeGraph != nullptr) {
        const auto *node = context_.archiveNodeGraph->FindNode(
            ArchiveNodeReference::FromIndex(materialNodeIndex));
        std::fprintf(stderr,
                     "visual material ref visual=%u material=%u class=0x%08x "
                     "external=%d name=%s\n",
                     context_.currentArchiveNode.Index(), materialNodeIndex,
                     node != nullptr ? node->ClassId() : 0u,
                     node != nullptr ? node->IsExternal() : 0,
                     node != nullptr ? node->Name().c_str() : "");
      }
      return 1;
    }
  case ArchiveChunkIdValue(CPlugVisual3DArchiveChunkId::FaceStream):
    return StaticSolidArchiveVisualReader::ParseVisual3dFaceStream(
        byteStream, context_.visualProviderState, context_.materialStore,
        classId);
  case ArchiveChunkIdValue(CPlugVisualIndexedArchiveChunkId::IndexBuffer):
    return StaticSolidArchiveVisualReader::ParseVisualIndexBuffer(
        byteStream, context_.feedback, context_.decodeProgress,
        context_.materialStore, context_.visualProviderState);
  case ArchiveChunkIdValue(CPlugVisualSpriteArchiveChunkId::SpriteParameters): {
    u32 flags = 0u;
    GmVec3 globalDirection{};
    GmVec2 pivotPoint{};
    if (context_.visualProviderState == nullptr ||
        !context_.visualProviderState->HasActiveGeometry() ||
        !byteStream->ReadU32(&flags) ||
        !byteStream->ReadF32(&globalDirection.x) ||
        !byteStream->ReadF32(&globalDirection.y) ||
        !byteStream->ReadF32(&globalDirection.z) ||
        !byteStream->ReadF32(&pivotPoint.x) ||
        !byteStream->ReadF32(&pivotPoint.y)) {
      return 0;
    }
    context_.visualProviderState->ActiveGeometry().BindSpriteParameters(
        flags, globalDirection, pivotPoint);
    return context_.visualProviderState->CommitActiveGeometry(
        context_.materialStore);
  }
  case ArchiveChunkIdValue(CPlugVisualSpriteArchiveChunkId::AtlasGrid): {
    u32 atlasGridU = 0u;
    u32 atlasGridV = 0u;
    if (context_.visualProviderState == nullptr ||
        !context_.visualProviderState->HasActiveGeometry() ||
        !byteStream->ReadU16(&atlasGridU) ||
        !byteStream->ReadU16(&atlasGridV)) {
      return 0;
    }
    context_.visualProviderState->ActiveGeometry().BindSpriteAtlasGrid(
        atlasGridU, atlasGridV);
    return context_.visualProviderState->CommitActiveGeometry(
        context_.materialStore);
  }
  default:
    return 0;
  }
}

CGameCtnReplayStaticSolidSurfaceGeomParser::
    CGameCtnReplayStaticSolidSurfaceGeomParser(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context)
    : context_(context) {}

int CGameCtnReplayStaticSolidSurfaceGeomParser::Read(
    CGameCtnReplayStaticSolidArchiveByteStream *byteStream, u32 chunkId) {
  if (byteStream == nullptr || context_.cmwIdState == nullptr) {
    return 0;
  }
  switch (chunkId) {
  case TMNF_CLASS_CPlugSurfaceGeom:
    return 1;
  case TMNF_CLASS_CPlugSurface:
    return context_.cmwIdState->ReadSkip(*byteStream);
  case ArchiveChunkIdValue(CPlugSurfaceArchiveChunkId::LegacyWord):
    return byteStream->Skip(4u);
  case ArchiveChunkIdValue(CPlugSurfaceGeomArchiveChunkId::IdentifierAndBox):
    return context_.cmwIdState->ReadSkip(*byteStream) && byteStream->Skip(24u);
  case ArchiveChunkIdValue(CPlugSurfaceGeomArchiveChunkId::SurfaceGeometry):
    return CGameCtnReplayStaticSolidArchiveSurfaceGeomReader::
        ParseSurfaceGeometry(context_);
  default:
    return 0;
  }
}

int CGameCtnReplayStaticSolidIndexBufferParser::Read(
    CGameCtnReplayStaticSolidArchiveByteStream *byteStream, u32 chunkId) {
  if (byteStream == nullptr || chunkId != TMNF_CLASS_CPlugIndexBuffer) {
    return 0;
  }
  u32 indexCount = 0u;
  return byteStream->Skip(4u) && byteStream->ReadU32(&indexCount) &&
         byteStream->SkipCounted(indexCount, 2u);
}

} // namespace

int CPlugVisualGridArchivePayload::Chunk(
    CGameCtnReplayStaticSolidArchiveByteStream *byteStream, u32 chunkId) {
  return byteStream != nullptr && IsCPlugVisualGridInfo3Chunk(chunkId) &&
         byteStream->ReadU32(&nbPointX) && byteStream->ReadU32(&nbPointZ) &&
         byteStream->ReadF32(&rangeX) && byteStream->ReadF32(&rangeZ);
}

int CGameCtnReplayStaticSolidArchiveVisualSurfaceReader::
    ParseVisualSurfaceChunk(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
        u32 classId, u32 chunkId) {
  if (classId == TMNF_CLASS_GxLightPoint ||
      classId == TMNF_CLASS_GxLightBall ||
      classId == TMNF_CLASS_GxLightSpot ||
      classId == TMNF_CLASS_GxLightFrustum ||
      classId == TMNF_CLASS_GxLightAmbient ||
      classId == TMNF_CLASS_GxLightDirectional) {
    GxLightArchiveParser lightParser;
    return lightParser.Read(context, classId, chunkId);
  }
  if (classId == TMNF_CLASS_CPlugLight) {
    if (chunkId == TMNF_CLASS_CPlugLight ||
        chunkId == TMNF_CLASS_CPlugLight + 1u ||
        chunkId == TMNF_CLASS_CPlugLight + 2u) {
      for (u32 index = 0u; index < 4u; ++index) {
        if (!CGameCtnReplayStaticSolidSkippedNodeRefs::ReadSingle(
                    context.nodeRefs)) {
          return 0;
        }
      }
      return chunkId == TMNF_CLASS_CPlugLight
              ? 1 : context.byteStream->Skip(4u);
    }
    return 0;
  }
  if (classId == TMNF_CLASS_CPlugVisualGrid &&
      IsCPlugVisualGridInfo3Chunk(chunkId)) {
    CPlugVisualGridArchivePayload grid;
    return grid.Chunk(context.byteStream, chunkId);
  }
  if (classId == TMNF_CLASS_CPlugVisualIndexedTriangles ||
      classId == TMNF_CLASS_CPlugVisualSprite ||
      classId == TMNF_CLASS_CPlugVisualGrid) {
    CGameCtnReplayStaticSolidVisualSurfaceParser visualParser(context);
    return visualParser.Read(context.byteStream, classId, chunkId);
  }
  if (classId == TMNF_CLASS_CPlugSurface &&
      chunkId == TMNF_CLASS_CPlugSurface) {
    return CGameCtnReplayStaticSolidArchiveSurfaceReader::
        ParseSurfaceDefinition(context.byteStream, context.archiveNodeGraph,
                               context.externalFolders,
                               context.materialStore, context.payload,
                               context.currentArchiveNode.Index(),
                               context.nodeRefs);
  }
  if (classId == TMNF_CLASS_CPlugSurfaceGeom) {
    CGameCtnReplayStaticSolidSurfaceGeomParser surfaceGeomParser(context);
    return surfaceGeomParser.Read(context.byteStream, chunkId);
  }
  if (classId == TMNF_CLASS_CPlugIndexBuffer) {
    CGameCtnReplayStaticSolidIndexBufferParser indexBufferParser;
    return indexBufferParser.Read(context.byteStream, chunkId);
  }
  if (classId == TMNF_CLASS_CPlugDecoratorSolid &&
      chunkId == TMNF_CLASS_CPlugDecoratorSolid) {
    return CGameCtnReplayStaticSolidSkippedNodeRefs::ReadFastBuffer(
        context.byteStream, context.nodeRefs);
  }
  return 0;
}
