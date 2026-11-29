#include "format/static_solid/static_solid_archive_chunk_dispatcher.h"
#include <cstring>
#include "format/static_solid/static_solid_archive_decode_progress.h"
#include "format/camera/race_camera_archive_reader.h"
#include "engine/game/game_ctn_block_info.h"
#include "format/vehicle_tuning/archive_ids.h"
#include "format/static_solid/static_solid_archive_animation_motion_reader.h"
#include "format/static_solid/static_solid_archive_animation_motion_chunk_ids.h"
#include "format/static_solid/static_solid_archive_blockinfo_reader.h"
#include "format/static_solid/static_solid_archive_bitmap_reader.h"
#include "format/static_solid/static_solid_archive_byte_stream.h"
#include "format/static_solid/static_solid_archive_control_reader.h"
#include "format/static_solid/static_solid_archive_cmwid_state.h"
#include "format/static_solid/static_solid_archive_decorator_tree_reader.h"
#include "format/static_solid/static_solid_archive_hms_reader.h"
#include "format/static_solid/static_solid_archive_material_reader.h"
#include "format/static_solid/static_solid_archive_scene_reader.h"
#include "format/static_solid/static_solid_archive_shader_reader.h"
#include "format/static_solid/static_solid_archive_solid_reader.h"
#include "format/static_solid/static_solid_archive_tree_reader.h"
#include "format/static_solid/static_solid_archive_vehicle_tuning_reader.h"
#include "format/static_solid/static_solid_archive_vehicle_struct_reader.h"
#include "format/static_solid/static_solid_archive_particle_reader.h"
#include "format/static_solid/static_solid_archive_visual_surface_reader.h"
#include "format/static_solid/static_solid_archive_weather_reader.h"
#include "format/archive/tmnf_archive_ids.h"
enum class StaticSolidArchiveNodeFamily {
  Unsupported,
  BlockInfo,
  VisualSurface,
  VehicleTuning,
  VehicleStruct,
  Particle,
  AnimationMotion,
  Control,
  Scene,
  Hms,
  Solid,
  Tree,
  Material,
  Bitmap,
  Shader,
  DecoratorTree,
  GameInterface,
};

constexpr u32 CPlugPointsInSphereOptClassId = 0x09066000u;

static StaticSolidArchiveNodeFamily
classify_static_solid_archive_node_family(u32 classId, u32 chunkId) {
  if (classId == TMNF_CLASS_CGameInterface) {
    return StaticSolidArchiveNodeFamily::GameInterface;
  }
  if (classId == TMNF_CLASS_CGameCtnBlockUnitInfo ||
      classId == TMNF_CLASS_CGameCtnBlockInfo ||
      classId == TMNF_CLASS_CGameCtnBlockInfoFlat ||
      classId == TMNF_CLASS_CGameCtnBlockInfoFrontier ||
      classId == TMNF_CLASS_CGameCtnBlockInfoClassic ||
      classId == TMNF_CLASS_CGameCtnBlockInfoRoad ||
      classId == TMNF_CLASS_CGameCtnBlockInfoClip ||
      classId == TMNF_CLASS_CGameCtnBlockInfoSlope ||
      classId == TMNF_CLASS_CGameCtnBlockInfoPylon ||
      classId == TMNF_CLASS_CGameCtnBlockInfoRectAsym ||
      classId == TMNF_CLASS_CGameCtnBlock) {
    return StaticSolidArchiveNodeFamily::BlockInfo;
  }
  if (classId == TMNF_CLASS_GxLightPoint ||
      classId == TMNF_CLASS_GxLightBall ||
      classId == TMNF_CLASS_GxLightSpot ||
      classId == TMNF_CLASS_GxLightFrustum ||
      classId == TMNF_CLASS_GxLightAmbient ||
      classId == TMNF_CLASS_GxLightDirectional ||
      classId == TMNF_CLASS_CPlugVisualIndexedTriangles ||
      classId == TMNF_CLASS_CPlugVisualSprite ||
      classId == TMNF_CLASS_CPlugVisualGrid ||
      classId == TMNF_CLASS_CPlugSurface ||
      classId == TMNF_CLASS_CPlugSurfaceGeom ||
      classId == TMNF_CLASS_CPlugIndexBuffer ||
      classId == TMNF_CLASS_CPlugDecoratorSolid) {
    return StaticSolidArchiveNodeFamily::VisualSurface;
  }
  if (classId == ArchiveChunkIdValue(FunctionCurveChunkId::Root) ||
      classId == ArchiveChunkIdValue(VehicleTuningContainerChunkId::Root) ||
      classId == ArchiveChunkIdValue(VehicleTuningChunkId::Root)) {
    return StaticSolidArchiveNodeFamily::VehicleTuning;
  }
  if (classId == TMNF_CLASS_CSceneVehicleStruct ||
      classId == TMNF_CLASS_CSceneVehicleMaterialGroup ||
      classId == TMNF_CLASS_CSceneVehicleEmitter) {
    return StaticSolidArchiveNodeFamily::VehicleStruct;
  }
  if (classId == TMNF_CLASS_CFuncEnvelope ||
      classId == TMNF_CLASS_CFuncColorGradient ||
      classId == TMNF_CLASS_CMotionParticleType ||
      classId == TMNF_CLASS_CMotionParticleEmitterModel) {
    return StaticSolidArchiveNodeFamily::Particle;
  }
  if (classId == TMNF_CLASS_CFuncKeysNatural ||
      classId == TMNF_CLASS_CFuncShaders ||
      classId == TMNF_CLASS_CFuncShaderLayerUV ||
      classId == TMNF_CLASS_CFuncSkel ||
      classId == TMNF_CLASS_CFuncKeysSkel ||
      classId == TMNF_CLASS_CFuncTreeSubVisualSequence ||
      IsCFuncTreeTransformClass(classId) ||
      classId == TMNF_CLASS_CMotions ||
      classId == TMNF_CLASS_CMotionPlayer ||
      classId == TMNF_CLASS_CMotionSkel ||
      classId == TMNF_CLASS_CMotionEmitterLeaves ||
      classId == TMNF_CLASS_CMotionManagerLeaves ||
      classId == TMNF_CLASS_CMotionWeather ||
      classId == TMNF_CLASS_CMotionDayTime ||
      classId == TMNF_CLASS_CMotionCmdBase ||
      classId == TMNF_CLASS_CMotionShader) {
    return StaticSolidArchiveNodeFamily::AnimationMotion;
  }
  if (classId == TMNF_CLASS_CScenePoc || classId == TMNF_CLASS_CScene3d ||
      classId == TMNF_CLASS_CSceneSector || classId == TMNF_CLASS_CSceneLight ||
      classId == TMNF_CLASS_CSceneSoundSource ||
      classId == TMNF_CLASS_CSceneMobil ||
      classId == TMNF_CLASS_CSceneMobilLeaves ||
      classId == TMNF_CLASS_CSceneVehicleCar ||
      classId == TMNF_CLASS_CSceneVehicleEnvironment ||
      classId == TMNF_CLASS_CSceneObjectLink ||
      classId == TMNF_CLASS_CSceneFxNod ||
      classId == TMNF_CLASS_CSceneTrafficGraph) {
    return StaticSolidArchiveNodeFamily::Scene;
  }
  if (classId == TMNF_CLASS_CControlFrame ||
      classId == TMNF_CLASS_CMwRefBuffer ||
      classId == TMNF_CLASS_CControlIconIndex ||
      classId == TMNF_CLASS_CGameControlCardGeneric ||
      classId == TMNF_CLASS_CGameControlGridCard ||
      classId == TMNF_CLASS_CGameControlCardManager ||
      classId == TMNF_CLASS_CGameControlDataType ||
      classId == TMNF_CLASS_CGameControlGrid ||
      classId == TMNF_CLASS_CControlGrid ||
      classId == TMNF_CLASS_CControlLayout ||
      classId == TMNF_CLASS_CControlButton ||
      classId == TMNF_CLASS_CControlUiRange ||
      classId == TMNF_CLASS_CControlContainer ||
      classId == TMNF_CLASS_CControlBase ||
      classId == TMNF_CLASS_CControlLabel ||
      classId == TMNF_CLASS_CControlEntry ||
      classId == TMNF_CLASS_CControlText ||
      classId == TMNF_CLASS_CControlQuad ||
      classId == TMNF_CLASS_CControlStyle ||
      classId == TMNF_CLASS_CControlStyleSheet ||
      classId == TMNF_CLASS_CFuncEnum ||
      classId == TMNF_CLASS_CPlugFontBitmap) {
    return StaticSolidArchiveNodeFamily::Control;
  }
  if (classId == TMNF_CLASS_CHmsItem || classId == TMNF_CLASS_CHmsZone ||
      classId == TMNF_CLASS_CHmsZoneDynamic ||
      classId == TMNF_CLASS_CHmsSoundSource ||
      classId == TMNF_CLASS_CHmsLight) {
    return StaticSolidArchiveNodeFamily::Hms;
  }
  if (classId == TMNF_CLASS_CPlugLight) {
    return StaticSolidArchiveNodeFamily::VisualSurface;
  }
  if (classId == TMNF_CLASS_CPlugSolid) {
    return StaticSolidArchiveNodeFamily::Solid;
  }
  if (classId == TMNF_CLASS_CPlugTree ||
      classId == TMNF_CLASS_CPlugTreeVisualMip ||
      classId == TMNF_CLASS_CPlugTreeLight) {
    return StaticSolidArchiveNodeFamily::Tree;
  }
  if (classId == TMNF_CLASS_CPlugMaterial ||
      classId == TMNF_CLASS_CPlugMaterialCustom) {
    return StaticSolidArchiveNodeFamily::Material;
  }
  if (classId == TMNF_CLASS_CPlugBitmap ||
      classId == TMNF_CLASS_CPlugBitmapRenderLightOcc ||
      classId == TMNF_CLASS_CPlugBitmapRenderLightFromMap ||
      classId == TMNF_CLASS_CPlugBitmapRenderCamera ||
      classId == TMNF_CLASS_CPlugBitmapRenderSub ||
      classId == TMNF_CLASS_CPlugBitmapRenderHemisphere ||
      classId == TMNF_CLASS_CPlugBitmapRenderWater) {
    return StaticSolidArchiveNodeFamily::Bitmap;
  }
  if (classId == TMNF_CLASS_CPlugShaderApply ||
      classId == TMNF_CLASS_CPlugShaderPass ||
      classId == TMNF_CLASS_CPlugBitmapApply) {
    return StaticSolidArchiveNodeFamily::Shader;
  }
  if (classId == TMNF_CLASS_CPlugDecoratorTree &&
      chunkId >= TMNF_CLASS_CPlugDecoratorTree && chunkId <= 0x090a2009u) {
    return StaticSolidArchiveNodeFamily::DecoratorTree;
  }
  return StaticSolidArchiveNodeFamily::Unsupported;
}

namespace {

// A CFuncTree transform's chunks: CFuncPlug's (CFuncPlug::Chunk 00586790:
// period, phase, two flags, an id) and its class's own (CFuncTreeRotate::
// Chunk 00596190, CFuncTreeTranslate 0059a8f0, CFuncTreeBend 00595e50,
// CFuncTreeElevator 00594830). Rotate and translate values are kept by
// function node for the trees that use them.
int ReadFuncTreeTransformChunk(
    const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
    u32 classId, u32 chunkId) {
  CGameCtnReplayStaticSolidArchiveByteStream *byteStream = context.byteStream;
  if (byteStream == nullptr || context.cmwIdState == nullptr) return 0;
  const auto readFloats = [&](float *out, u32 count) {
    for (u32 index = 0u; index < count; ++index) {
      u32 word = 0u;
      if (!byteStream->ReadU32(&word)) return 0;
      if (out != nullptr) std::memcpy(&out[index], &word, sizeof(float));
    }
    return 1;
  };
  CPlugTreeFuncTransform *transform = nullptr;
  if ((classId == TMNF_CLASS_CFuncTreeRotate || classId == TMNF_CLASS_CFuncTreeTranslate) &&
      context.materialStore != nullptr) {
    transform = context.materialStore->MutableArchiveGraph().TreeGraph().MutableFuncTransform(
        CGameCtnReplayStaticSolidArchiveNodeIdentity::FromPayloadAndLocalNode(
            context.payload, context.currentArchiveNode),
        classId == TMNF_CLASS_CFuncTreeRotate ? CPlugTreeFuncTransform::Kind::Rotate
                                              : CPlugTreeFuncTransform::Kind::Translate);
  }
  float values[6]{};
  switch (chunkId) {
  case 0x0500b000u:
    if (!readFloats(values, 1u)) return 0;
    if (transform != nullptr) transform->period = values[0];
    return 1;
  case 0x0500b001u:
    if (!readFloats(values, 1u)) return 0;
    if (transform != nullptr) transform->period = values[0];
    return context.cmwIdState->ReadSkip(*byteStream);
  case 0x0500b002u:
  case 0x0500b003u:
  case 0x0500b004u:
  case 0x0500b005u:
    if (!readFloats(values, 2u)) return 0;
    if (transform != nullptr) {
      transform->period = values[0];
      transform->phase = values[1];
    }
    if (chunkId >= 0x0500b003u && !byteStream->Skip(4u)) return 0;
    if (chunkId >= 0x0500b004u && !byteStream->Skip(4u)) return 0;
    return chunkId != 0x0500b005u || context.cmwIdState->ReadSkip(*byteStream);
  default:
    break;
  }
  switch (classId) {
  case TMNF_CLASS_CFuncTreeRotate:
    if (chunkId != 0x0501e000u && chunkId != 0x0501e001u) return 0;
    if (!readFloats(values, chunkId == 0x0501e000u ? 3u : 5u)) return 0;
    if (transform != nullptr) {
      std::memcpy(transform->rotateAxis, values, sizeof(transform->rotateAxis));
      if (chunkId == 0x0501e001u) {
        transform->angleStart = values[3];
        transform->angleEnd = values[4];
      }
    }
    return 1;
  case TMNF_CLASS_CFuncTreeTranslate:
    if (chunkId == 0x0500d000u) {
      if (!readFloats(values, 6u)) return 0;
      if (transform != nullptr) {
        std::memcpy(transform->translateFrom, values, sizeof(transform->translateFrom));
        std::memcpy(transform->translateTo, values + 3, sizeof(transform->translateTo));
      }
      return 1;
    }
    if (chunkId == 0x0500d001u) {
      u32 flags = 0u;
      if (!byteStream->ReadU32(&flags)) return 0;
      if (transform != nullptr) transform->translateFlags = flags;
      return 1;
    }
    return 0;
  case TMNF_CLASS_CFuncTreeBend:
    return chunkId == 0x0501f000u ? byteStream->Skip(4u) : 0;
  case TMNF_CLASS_CFuncTreeElevator:
    if (chunkId == 0x05032000u) return byteStream->Skip(12u);
    if (chunkId == 0x05032001u) return byteStream->Skip(24u);
    return 0;
  default:
    return 0;
  }
}

}  // namespace

int CGameCtnReplayStaticSolidArchiveChunkDispatcher::ParseChunk(
    const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
    u32 classId, u32 chunkId) {
  if (chunkId == 0xffffffffu) {
    return 1;
  }
  if (RaceCameraArchiveReader::IsCameraClass(classId)) {
    return RaceCameraArchiveReader::ParseChunk(context, classId, chunkId);
  }
  if (classId == TMNF_CLASS_CMotionManagerWeathers ||
      classId == TMNF_CLASS_CFuncWeather || classId == TMNF_CLASS_CFuncClouds) {
    return ParseWeatherArchiveChunk(context, classId, chunkId);
  }
  if (classId == TMNF_CLASS_CGameControlCardGeneric) {
    return CGameCtnReplayStaticSolidArchiveControlReader::ParseControlChunk(
        context, classId, chunkId);
  }
  if ((classId == TMNF_CLASS_CGameNod ||
       classId == TMNF_CLASS_CGameAdvertising) &&
      chunkId == TMNF_CLASS_CGameNod) {
    return context.byteStream != nullptr && context.cmwIdState != nullptr &&
           context.cmwIdState->ReadSkip(*context.byteStream);
  }
  if (classId == TMNF_CLASS_CGameAdvertising) {
    if (context.byteStream == nullptr) {
      return 0;
    }
    switch (chunkId) {
    case 0x0303d000u:
      return context.byteStream->ReadStringSkip() &&
             context.byteStream->ReadStringSkip();
    case 0x0303d001u:
    case 0x0303d002u: {
      u32 count = 0u;
      if (context.nodeRefs == nullptr ||
          !context.byteStream->ReadU32(&count) || count > 1000000u) {
        return 0;
      }
      for (u32 index = 0u; index < count; ++index) {
        if (!context.nodeRefs->ReadFidRef(nullptr)) {
          return 0;
        }
      }
      return 1;
    }
    case 0x0303d003u:
      return context.byteStream->Skip(4u);
    case 0x0303d004u:
      return context.byteStream->ReadStringSkip();
    case 0x0303d005u:
      return context.nodeRefs != nullptr &&
             context.nodeRefs->ReadFidRef(nullptr);
    default:
      break;
    }
  }
  if (classId == TMNF_CLASS_CGameCtnDecorationMood) {
    if (context.byteStream == nullptr) {
      return 0;
    }
    switch (chunkId) {
    case 0x0303a000u:
    case 0x0303a002u:
      return context.byteStream->Skip(20u);
    case 0x0303a001u:
      return context.nodeRefs != nullptr && context.byteStream->Skip(4u) &&
             context.nodeRefs->ReadNodPtr(nullptr) &&
             context.byteStream->ReadStringSkip();
    case 0x0303a003u: {
      u32 ignored = 0u;
      return context.byteStream->ReadBool(&ignored);
    }
    case 0x0303a004u:
      return context.nodeRefs != nullptr &&
             context.nodeRefs->ReadFidRef(nullptr);
    case 0x0303a005u:
      return context.nodeRefs != nullptr &&
             context.nodeRefs->ReadNodPtr(nullptr);
    default:
      break;
    }
  }
  if (classId == TMNF_CLASS_CHmsAmbientOcc &&
      chunkId == TMNF_CLASS_CHmsAmbientOcc) {
    return context.byteStream != nullptr && context.byteStream->Skip(24u);
  }
  if (chunkId == TMNF_CGameCtnCollectorChunk_0301A006) {
    // CGameCtnCollector::Chunk_Crypted: page name id.
    u32 ignored = 0u;
    return context.byteStream != nullptr &&
           context.byteStream->ReadU32(&ignored);
  }
  if (chunkId == TMNF_CGameCtnCollectorChunk_0301A007) {
    // Six archived collector reals. This inherited chunk also appears in
    // decoration roots, not only in block-info archives.
    return context.byteStream != nullptr && context.byteStream->Skip(24u);
  }
  if (chunkId == TMNF_CGameCtnCollectorChunk_LoadableNodRefAndId) {
    u32 hasLoadableRef = 0u;
    if (context.byteStream == nullptr || context.nodeRefs == nullptr ||
        context.cmwIdState == nullptr ||
        !context.byteStream->ReadStringSkip() ||
        !context.byteStream->ReadBool(&hasLoadableRef)) {
      return 0;
    }
    if (hasLoadableRef != 0u &&
        !context.nodeRefs->ReadNodPtr(nullptr)) {
      return 0;
    }
    return context.cmwIdState->ReadSkip(*context.byteStream);
  }
  if (chunkId == TMNF_CGameCtnCollectorChunk_CMwId0301A00A) {
    return context.byteStream != nullptr && context.cmwIdState != nullptr &&
           context.cmwIdState->ReadSkip(*context.byteStream);
  }
  if (chunkId == TMNF_CGameCtnCollectorChunk_SGameCtnIdentifier) {
    return context.byteStream != nullptr && context.cmwIdState != nullptr &&
           context.cmwIdState->ReadSkip(*context.byteStream) &&
           context.cmwIdState->ReadSkip(*context.byteStream) &&
           context.cmwIdState->ReadSkip(*context.byteStream);
  }
  if (classId == TMNF_CLASS_CGameSkin && chunkId == 0x03031003u) {
    return context.byteStream != nullptr &&
           context.byteStream->ReadStringSkip() &&
           context.byteStream->ReadStringSkip();
  }
  if (classId == TMNF_CLASS_CGameSkin && chunkId == 0x03031004u) {
    if (context.byteStream == nullptr || context.nodeRefs == nullptr) {
      return 0;
    }
    unsigned char version = 0u;
    unsigned char count = 0u;
    if (!context.byteStream->Read(&version, 1u) ||
        !context.byteStream->ReadStringSkip() ||
        !context.byteStream->ReadStringSkip() ||
        !context.byteStream->ReadStringSkip() ||
        !context.byteStream->Read(&count, 1u)) {
      return 0;
    }
    for (u32 index = 0u; index < count; ++index) {
      u32 usesFid = 0u;
      if (!context.byteStream->Skip(4u) ||
          !context.byteStream->ReadStringSkip()) {
        return 0;
      }
      if (version < 3u) {
        if (!context.byteStream->ReadStringSkip()) {
          return 0;
        }
      } else if (!context.byteStream->ReadBool(&usesFid) ||
                 (usesFid != 0u
                          ? !context.nodeRefs->ReadFidRef(nullptr)
                          : !context.byteStream->ReadStringSkip())) {
        return 0;
      }
      u32 enabled = 0u;
      if (!context.byteStream->ReadBool(&enabled)) {
        return 0;
      }
    }
    return version < 4u || context.byteStream->ReadStringSkip();
  }
  if (classId == TMNF_CLASS_CGameCtnDecorationTerrainModifier &&
      chunkId == TMNF_CLASS_CGameCtnDecorationTerrainModifier) {
    return context.nodeRefs != nullptr && context.byteStream != nullptr &&
           context.nodeRefs->ReadNodPtr(nullptr) &&
           context.byteStream->ReadStringSkip();
  }
  if (classId == TMNF_CLASS_CGameCtnDecorationTerrainModifier &&
      chunkId == TMNF_CLASS_CGameCtnDecorationTerrainModifier + 1u) {
    CMwId ignored;
    return context.cmwIdState != nullptr && context.byteStream != nullptr &&
           context.cmwIdState->ReadId(*context.byteStream, &ignored);
  }
  if (classId == TMNF_CLASS_CGameCtnDecorationSize &&
      chunkId == TMNF_CLASS_CGameCtnDecorationSize) {
    // Four archived size reals followed by the obsolete fifth real.
    return context.byteStream != nullptr && context.byteStream->Skip(20u);
  }
  if (classId == CPlugPointsInSphereOptClassId &&
      chunkId == CPlugPointsInSphereOptClassId) {
    u32 packCount = 0u;
    u32 pointCount = 0u;
    return context.byteStream != nullptr &&
           context.byteStream->ReadU32(&packCount) &&
           packCount <= 1000000u &&
           context.byteStream->SkipCounted(packCount, 8u) &&
           context.byteStream->ReadU32(&pointCount) &&
           pointCount <= 10000000u &&
           context.byteStream->SkipCounted(pointCount, 12u);
  }
  if ((classId == TMNF_CLASS_CGameCtnZoneFlat ||
       classId == TMNF_CLASS_CGameCtnZoneFrontier) &&
      chunkId == 0x0305c003u) {
    // CGameCtnZone::Chunk 0x0305c003 stores the zone height, the zone and
    // base-zone CMwIds, then the zone type. Consume the inherited record so
    // the subclass descriptor chunks that follow remain visible to the
    // archive walker.
    u32 ignored = 0u;
    return context.byteStream != nullptr && context.cmwIdState != nullptr &&
           context.byteStream->ReadU32(&ignored) &&
           context.cmwIdState->ReadSkip(*context.byteStream) &&
           context.cmwIdState->ReadSkip(*context.byteStream) &&
           context.byteStream->ReadU32(&ignored);
  }
  if (IsCFuncTreeTransformClass(classId)) {
    return ReadFuncTreeTransformChunk(context, classId, chunkId);
  }
  switch (classify_static_solid_archive_node_family(classId, chunkId)) {
  case StaticSolidArchiveNodeFamily::BlockInfo:
    return CGameCtnReplayStaticSolidArchiveBlockInfoReader::ParseBlockInfoChunk(
        context.byteStream, context.cmwIdState, classId, chunkId,
        context.nodeRefs);
  case StaticSolidArchiveNodeFamily::VisualSurface:
    return CGameCtnReplayStaticSolidArchiveVisualSurfaceReader::
        ParseVisualSurfaceChunk(context, classId, chunkId);
  case StaticSolidArchiveNodeFamily::VehicleTuning:
    return CGameCtnReplayStaticSolidArchiveVehicleTuningReader::
        ParseVehicleTuningChunk(context.byteStream, context.cmwIdState, classId,
                                chunkId, context.nodeRefs,
                                context.feedbackSink);
  case StaticSolidArchiveNodeFamily::VehicleStruct:
    return CGameCtnReplayStaticSolidArchiveVehicleStructReader::ParseChunk(
        context, classId, chunkId);
  case StaticSolidArchiveNodeFamily::Particle:
    return CGameCtnReplayStaticSolidArchiveParticleReader::ParseChunk(
        context, classId, chunkId);
  case StaticSolidArchiveNodeFamily::AnimationMotion:
    return CGameCtnReplayStaticSolidArchiveAnimationMotionReader::
        ParseAnimationMotionChunk(context.byteStream, context.cmwIdState,
                                  classId, chunkId, context.nodeRefs,
                                  context.embeddedNodeParser,
                                  context.animationMotionState,
                                  context.currentArchiveNode);
  case StaticSolidArchiveNodeFamily::Control:
    return CGameCtnReplayStaticSolidArchiveControlReader::ParseControlChunk(
        context, classId, chunkId);
  case StaticSolidArchiveNodeFamily::Scene:
    return CGameCtnReplayStaticSolidArchiveSceneReader::ParseSceneChunk(
        context, classId, chunkId);
  case StaticSolidArchiveNodeFamily::Hms:
    return CGameCtnReplayStaticSolidArchiveHmsReader::ParseHmsChunk(
        context.byteStream, context.archiveModels, context.archiveNodeGraph,
        context.currentArchiveNode, classId, chunkId, context.nodeRefs);
  case StaticSolidArchiveNodeFamily::Solid:
    return CGameCtnReplayStaticSolidArchiveSolidReader::ParseCPlugSolidChunk(
        context, chunkId);
  case StaticSolidArchiveNodeFamily::Tree:
    return CGameCtnReplayStaticSolidArchiveTreeReader::ParseTreeChunk(
        context, classId, chunkId);
  case StaticSolidArchiveNodeFamily::Material:
    return CGameCtnReplayStaticSolidArchiveMaterialReader::
        ParseCPlugMaterialChunk(
            context.byteStream, context.cmwIdState, classId,
            context.archiveNodeGraph, context.externalFolders,
            context.materialStore, context.payload,
            context.currentArchiveNode.Index(), chunkId, context.nodeRefs);
  case StaticSolidArchiveNodeFamily::Bitmap:
    if (classId == TMNF_CLASS_CPlugBitmap) {
      return CGameCtnReplayStaticSolidArchiveBitmapReader::
          ParseCPlugBitmapChunk(context.byteStream, chunkId, context.nodeRefs);
    }
    if (classId == TMNF_CLASS_CPlugBitmapRenderHemisphere) {
      return CGameCtnReplayStaticSolidArchiveBitmapReader::
          ParseCPlugBitmapRenderHemisphereChunk(
              context.byteStream, chunkId, context.nodeRefs,
              context.feedbackSink);
    }
    if (classId == TMNF_CLASS_CPlugBitmapRenderLightOcc) {
      return CGameCtnReplayStaticSolidArchiveBitmapReader::
          ParseCPlugBitmapRenderLightOccChunk(
              context.byteStream, chunkId, context.nodeRefs,
              context.feedbackSink);
    }
    if (classId == TMNF_CLASS_CPlugBitmapRenderLightFromMap) {
      return CGameCtnReplayStaticSolidArchiveBitmapReader::
          ParseCPlugBitmapRenderLightFromMapChunk(
              context.byteStream, chunkId, context.nodeRefs,
              context.feedbackSink);
    }
    if (classId == TMNF_CLASS_CPlugBitmapRenderCamera) {
      return CGameCtnReplayStaticSolidArchiveBitmapReader::
          ParseCPlugBitmapRenderCameraChunk(
              context.byteStream, chunkId, context.nodeRefs,
              context.feedbackSink);
    }
    if (classId == TMNF_CLASS_CPlugBitmapRenderSub) {
      return CGameCtnReplayStaticSolidArchiveBitmapReader::
          ParseCPlugBitmapRenderSubChunk(
              context.byteStream, chunkId, context.nodeRefs,
              context.feedbackSink);
    }
    return CGameCtnReplayStaticSolidArchiveBitmapReader::
        ParseCPlugBitmapRenderWaterChunk(
            context.byteStream, chunkId, context.nodeRefs,
            context.feedbackSink);
  case StaticSolidArchiveNodeFamily::Shader:
    return CGameCtnReplayStaticSolidArchiveShaderReader::
        ParseCPlugShaderChunk(context.byteStream, context.cmwIdState,
                             classId, chunkId, context.payload,
                             context.currentArchiveNode,
                             context.materialStore, context.nodeRefs);
  case StaticSolidArchiveNodeFamily::DecoratorTree:
    return CGameCtnReplayStaticSolidArchiveDecoratorTreeReader::
        ParseCPlugDecoratorTreeChunk(context, chunkId);
  case StaticSolidArchiveNodeFamily::GameInterface: {
    if (context.byteStream == nullptr || context.nodeRefs == nullptr) {
      return 0;
    }
    const auto readFid = [&]() {
      return context.nodeRefs->ReadFidRef(nullptr);
    };
    const auto readNod = [&]() {
      return context.nodeRefs->ReadNodPtr(nullptr);
    };
    const auto readOptionalFid = [&]() {
      u32 present = 0u;
      return context.byteStream->ReadBool(&present) &&
             (present == 0u || readFid());
    };
    if (chunkId == TMNF_CLASS_CGameInterface) {
      if (context.cmwIdState == nullptr) {
        return 0;
      }
      u32 count = 0u;
      if (!context.byteStream->ReadU32(&count) || count > 1024u) {
        return 0;
      }
      for (u32 index = 0u; index < count; ++index) {
        if (!context.cmwIdState->ReadSkip(*context.byteStream) ||
            !readNod()) {
          return 0;
        }
      }
      if (!context.byteStream->ReadU32(&count) || count > 1024u) {
        return 0;
      }
      for (u32 index = 0u; index < count; ++index) {
        if (!context.cmwIdState->ReadSkip(*context.byteStream) ||
            !readNod()) {
          return 0;
        }
      }
      return 1;
    }
    switch (chunkId) {
    case 0x0302d003u:
    case 0x0302d004u:
    case 0x0302d005u:
    case 0x0302d007u:
    case 0x0302d028u:
    case 0x0302d02cu:
      return readOptionalFid();
    case 0x0302d008u:
      return readFid() && readFid();
    case 0x0302d009u:
      for (u32 index = 0u; index < 8u; ++index) {
        if (!readNod()) {
          return 0;
        }
      }
      return readOptionalFid();
    case 0x0302d00fu:
    case 0x0302d019u:
    case 0x0302d01cu:
    case 0x0302d01du:
    case 0x0302d01eu:
    case 0x0302d01fu:
      return readFid() && readFid();
    case 0x0302d010u:
    case 0x0302d012u:
    case 0x0302d021u:
    case 0x0302d023u:
    case 0x0302d026u:
    case 0x0302d027u:
    case 0x0302d02bu:
      return readFid();
    case 0x0302d02du: {
      ArchiveNodeReference reference = ArchiveNodeReference::Invalid();
      if (!context.nodeRefs->ReadFidRef(&reference)) {
        return 0;
      }
      if (context.decodeProgress != nullptr) {
        context.decodeProgress->RecordGameInterfaceSceneFxReference(
            context.currentArchiveNode, reference);
      }
      return 1;
    }
    case 0x0302d015u:
      return readFid() && readFid() && readFid() && readFid();
    case 0x0302d016u:
    case 0x0302d018u:
    case 0x0302d01au:
      return readNod();
    case 0x0302d017u: {
      u32 count = 0u;
      if (!context.byteStream->ReadU32(&count) || count > 1024u) {
        return 0;
      }
      for (u32 index = 0u; index < count; ++index) {
        if (!readFid()) {
          return 0;
        }
      }
      return 1;
    }
    case 0x0302d01bu:
    case 0x0302d020u:
    case 0x0302d022u:
      return context.byteStream->ReadStringSkip();
    case 0x0302d025u:
      return 1;
    case 0x0302d029u:
      for (u32 index = 0u; index < 7u; ++index) {
        if (!readFid()) {
          return 0;
        }
      }
      return 1;
    case 0x0302d02au:
      return readNod() && context.byteStream->ReadStringSkip() &&
             context.byteStream->ReadStringSkip();
    default:
      return 0;
    }
  }
  case StaticSolidArchiveNodeFamily::Unsupported:
    return 0;
  }
  return 0;
}
