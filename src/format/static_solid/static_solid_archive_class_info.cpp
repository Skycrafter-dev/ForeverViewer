#include "format/static_solid/static_solid_archive_class_info.h"
#include "format/camera/race_camera_archive_reader.h"
#include "engine/game/game_ctn_block_info.h"
#include "engine/game/game_skin.h"
#include <limits>
#include <optional>

#include "format/archive/scene_vehicle_car_archive_schema.h"
#include "format/vehicle_tuning/archive_ids.h"
#include "format/archive/archive_class_ids.h"
#include "format/pack/block_info_catalog/blockinfo_archive_chunk_ids.h"
#include "format/pack/block_info_catalog/blockunitinfo_archive_chunk_ids.h"
#include "format/materials/material_archive_schema.h"
#include "format/archive/scene_archive_chunk_ids.h"
#include "format/archive/scene_object_archive_chunk_ids.h"
#include "format/archive/scene_object_link_archive_chunk_ids.h"
#include "format/archive/scene_sector_archive_chunk_ids.h"
#include "format/archive/scene_traffic_graph_archive_chunk_ids.h"
#include "format/archive/scene_vehicle_environment_archive_chunk_ids.h"
#include "format/static_solid/static_solid_archive_animation_motion_chunk_ids.h"
#include "format/static_solid/static_solid_archive_decorator_tree_chunk_ids.h"
#include "format/static_solid/static_solid_archive_hms_chunk_ids.h"
#include "format/static_solid/static_solid_archive_solid_chunk_ids.h"
#include "format/static_solid/static_solid_archive_shader_chunk_ids.h"
#include "format/static_solid/static_solid_archive_tree_chunk_ids.h"
#include "format/static_solid/static_solid_archive_visual_surface_chunk_ids.h"
#include "format/vehicle_tuning/default_vehicle_archive_schema.h"
#include "format/archive/tmnf_archive_ids.h"
namespace {

constexpr u32 CGameCtnZoneChunkCryptedFeedbackClassId = 0x2401c000u;
// CMwDeprecated::UnWrapClassId(CGameCtnCollector) in TMUF 2.11.26.
constexpr u32 CGameCtnCollectorChunkCryptedFeedbackClassId = 0x2400a000u;
constexpr u32 CPlugPointsInSphereOptClassId = 0x09066000u;

std::optional<u32> DecorationMoodChunkInfo(u32 classId, u32 chunkId) {
  if (classId != TMNF_CLASS_CGameCtnDecorationMood) {
    return std::nullopt;
  }
  switch (chunkId) {
  case 0x0303a000u:
  case 0x0303a001u:
  case 0x0303a002u:
  case 0x0303a004u:
  case 0x0303a005u:
    return 3u;
  case 0x0303a003u:
    return 1u;
  default:
    return std::nullopt;
  }
}

std::optional<u32> GameInterfaceChunkInfo(u32 classId, u32 chunkId) {
  if (classId == TMNF_CLASS_CGameSkin && chunkId == 0x03031004u) {
    return 3u;
  }
  if (classId != TMNF_CLASS_CGameInterface) {
    return std::nullopt;
  }
  switch (chunkId) {
  case 0x0302d000u:
  case 0x0302d003u:
  case 0x0302d004u:
  case 0x0302d005u:
  case 0x0302d007u:
  case 0x0302d008u:
  case 0x0302d009u:
  case 0x0302d00fu:
  case 0x0302d010u:
  case 0x0302d012u:
  case 0x0302d015u:
  case 0x0302d016u:
  case 0x0302d018u:
  case 0x0302d019u:
  case 0x0302d01au:
  case 0x0302d01bu:
  case 0x0302d01cu:
  case 0x0302d01du:
  case 0x0302d01eu:
  case 0x0302d01fu:
  case 0x0302d020u:
  case 0x0302d021u:
  case 0x0302d022u:
  case 0x0302d023u:
  case 0x0302d025u:
  case 0x0302d026u:
  case 0x0302d027u:
  case 0x0302d028u:
  case 0x0302d029u:
  case 0x0302d02au:
  case 0x0302d02bu:
  case 0x0302d02cu:
  case 0x0302d02du:
    return 3u;
  case 0x0302d001u:
  case 0x0302d002u:
  case 0x0302d006u:
  case 0x0302d00au:
  case 0x0302d00bu:
  case 0x0302d00cu:
  case 0x0302d00du:
  case 0x0302d00eu:
  case 0x0302d011u:
  case 0x0302d013u:
  case 0x0302d014u:
  case 0x0302d017u:
  case 0x0302d024u:
    return 1u;
  default:
    return std::nullopt;
  }
}

}  // namespace

int CGameCtnReplayStaticSolidArchiveClassInfo::IsUnknownClassId(u32 classId) {
  return classId == std::numeric_limits<u32>::max();
}

int CGameCtnReplayStaticSolidArchiveClassInfo::IsZipFileClass(u32 classId) {
  return classId == TMNF_CLASS_CPlugFileZip ? 1 : 0;
}

int CGameCtnReplayStaticSolidArchiveClassInfo::IsTextFileClass(u32 classId) {
  switch (classId) {
  case TMNF_CLASS_CPlugFileText:
  case TMNF_CLASS_CPlugFileGPU:
  case TMNF_CLASS_CPlugFileGPUV:
  case TMNF_CLASS_CPlugFileGPUP:
  case TMNF_CLASS_CPlugFileVHlsl:
  case TMNF_CLASS_CPlugFilePHlsl:
  case TMNF_CLASS_CPlugFileVsh:
  case TMNF_CLASS_CPlugFilePsh:
    return 1;
  default:
    return 0;
  }
}

int CGameCtnReplayStaticSolidArchiveClassInfo::IsBlockInfoClass(u32 classId) {
  return IsCGameCtnBlockInfoArchiveClass(classId);
}

u32 CGameCtnReplayStaticSolidArchiveClassInfo::FeedbackClassId(u32 classId) {
  if (RaceCameraArchiveReader::IsCameraClass(classId)) {
    return RaceCameraArchiveReader::FeedbackClassId(classId);
  }
  /*
   * Inline node records identify the feedback base class before their chunk
   * stream. Map each concrete archive class to that required base class.
   */
  switch (classId) {
  case TMNF_CLASS_CGameAdvertising:
    return TMNF_CLASS_CGameNod;
  case TMNF_CLASS_CGameCtnBlockInfo:
  case TMNF_CLASS_CGameCtnBlockInfoFlat:
  case TMNF_CLASS_CGameCtnBlockInfoFrontier:
  case TMNF_CLASS_CGameCtnBlockInfoClassic:
  case TMNF_CLASS_CGameCtnBlockInfoRoad:
  case TMNF_CLASS_CGameCtnBlockInfoClip:
  case TMNF_CLASS_CGameCtnBlockInfoSlope:
  case TMNF_CLASS_CGameCtnBlockInfoPylon:
  case TMNF_CLASS_CGameCtnBlockInfoRectAsym:
  case TMNF_CLASS_CGameCtnBlock:
    return 0x24005000u;
  case TMNF_CLASS_CGameCtnZoneFlat:
  case TMNF_CLASS_CGameCtnZoneFrontier:
    return CGameCtnZoneChunkCryptedFeedbackClassId;
  case TMNF_CLASS_CGameCtnDecoration:
    return CGameCtnCollectorChunkCryptedFeedbackClassId;
  case TMNF_CLASS_CGameSkin:
  case TMNF_CLASS_CGameNod:
  case TMNF_CLASS_CGameInterface:
  case TMNF_CLASS_CGameCtnDecorationMood:
  case TMNF_CLASS_CGameCtnDecorationTerrainModifier:
  case TMNF_CLASS_CGameCtnBlockUnitInfo:
  case TMNF_CLASS_CSceneVehicleEnvironment:
  case TMNF_CLASS_CSceneVehicleStruct:
  case TMNF_CLASS_CSceneVehicleMaterialGroup:
  case TMNF_CLASS_CSceneVehicleEmitter:
  case TMNF_CLASS_CSceneSector:
  case TMNF_CLASS_CSceneTrafficGraph:
  case TMNF_CLASS_CSceneFxNod:
  case TMNF_CLASS_CHmsItem:
  case TMNF_CLASS_CHmsAmbientOcc:
  case TMNF_CLASS_CSceneObjectLink:
  case CPlugPointsInSphereOptClassId:
    return TMNF_CLASS_CMwNod;
  case TMNF_CLASS_GxLightAmbient:
  case TMNF_CLASS_GxLightDirectional:
    return TMNF_CLASS_GxLight;
  case TMNF_CLASS_GxLightPoint:
    return TMNF_CLASS_GxLight;
  case TMNF_CLASS_GxLightBall:
    return TMNF_CLASS_GxLightPoint;
  case TMNF_CLASS_GxLightSpot:
    return TMNF_CLASS_GxLightBall;
  case TMNF_CLASS_GxLightFrustum:
    return TMNF_CLASS_GxLightBall;
  case TMNF_CLASS_CFuncKeysNatural:
    return TMNF_CLASS_CFuncKeys;
  case TMNF_CLASS_CFuncSkel:
    return TMNF_CLASS_CMwNod;
  case TMNF_CLASS_CFuncKeysSkel:
    return TMNF_CLASS_CFuncKeys;
  case TMNF_CLASS_CFuncTreeSubVisualSequence:
  case TMNF_CLASS_CFuncTreeTranslate:
  case TMNF_CLASS_CFuncTreeRotate:
  case TMNF_CLASS_CFuncTreeBend:
  case TMNF_CLASS_CFuncTreeElevator:
    return TMNF_CLASS_CFuncTree;
  case TMNF_CLASS_CFuncShaders:
    return TMNF_CLASS_CFuncShader;
  case TMNF_CLASS_CFuncShaderLayerUV:
    return TMNF_CLASS_CFuncShader;
  case ArchiveChunkIdValue(FunctionCurveChunkId::Root):
    return TMNF_CLASS_CFuncKeys;
  case ArchiveChunkIdValue(VehicleTuningContainerChunkId::Root):
    return TMNF_CLASS_CMwNod;
  case ArchiveChunkIdValue(VehicleTuningChunkId::Root):
    return ArchiveChunkIdValue(VehicleTuningBaseChunkId::Base);
  case TMNF_CLASS_CControlFrame:
    return TMNF_CLASS_CControlContainer;
  case TMNF_CLASS_CControlGrid:
    return TMNF_CLASS_CControlContainer;
  case TMNF_CLASS_CControlLayout:
    return TMNF_CLASS_CMwNod;
  case TMNF_CLASS_CGameControlGrid:
    return TMNF_CLASS_CControlGrid;
  case TMNF_CLASS_CGameControlGridCard:
    // Like CGameControlCardGeneric, embedded legacy grid-card templates
    // enter the crypted stream through their CControlFrame specialization.
    return TMNF_CLASS_CControlFrame;
  case TMNF_CLASS_CGameControlCardManager:
  case TMNF_CLASS_CGameControlDataType:
    return TMNF_CLASS_CMwNod;
  case TMNF_CLASS_CGameControlCardGeneric:
    // CGameControlCard's legacy archive path serializes the embedded model
    // through the CControlFrame specialization before entering the crypted
    // stream, rather than using its direct CControlContainer ancestry.
    return TMNF_CLASS_CControlFrame;
  case TMNF_CLASS_CScene3d:
    return TMNF_CLASS_CScene;
  case TMNF_CLASS_CSceneMobil:
    return TMNF_CLASS_CSceneObject;
  case TMNF_CLASS_CSceneMobilLeaves:
    return TMNF_CLASS_CSceneMobil;
  case TMNF_CLASS_CSceneLight:
    return TMNF_CLASS_CScenePoc;
  case TMNF_CLASS_CSceneVehicleCar:
    return TMNF_CLASS_CSceneVehicle;
  case TMNF_CLASS_CSceneSoundSource:
    return TMNF_CLASS_CScenePoc;
  case TMNF_CLASS_CMotionPlayer:
  case TMNF_CLASS_CMotions:
    return TMNF_CLASS_CMotion;
  case TMNF_CLASS_CMotionWeather:
    return TMNF_CLASS_CMotionManaged;
  case TMNF_CLASS_CMotionEmitterLeaves:
    return TMNF_CLASS_CMotionEmitterLeaves;
  case TMNF_CLASS_CMotionManagerLeaves:
  case TMNF_CLASS_CMotionManagerWeathers:
    return TMNF_CLASS_CMotionManager;
  case TMNF_CLASS_CMotionSkel:
    return TMNF_CLASS_CMotionSkelSimple;
  case TMNF_CLASS_CMotionParticleType:
  case TMNF_CLASS_CMotionParticleEmitterModel:
    return TMNF_CLASS_CMwNod;
  case TMNF_CLASS_CMwRefBuffer:
  case TMNF_CLASS_CControlIconIndex:
    return TMNF_CLASS_CMwNod;
  case TMNF_CLASS_CFuncEnvelope:
  case TMNF_CLASS_CFuncColorGradient:
  case TMNF_CLASS_CFuncWeather:
  case TMNF_CLASS_CFuncClouds:
    return TMNF_CLASS_CFunc;
  case TMNF_CLASS_CFuncEnum:
    return TMNF_CLASS_CFunc;
  case TMNF_CLASS_CMotionCmdBase:
    return TMNF_CLASS_CMwCmd;
  case TMNF_CLASS_CMotionShader:
    return TMNF_CLASS_CMotionTrack;
  case TMNF_CLASS_CControlEntry:
    // CMwNod::Archive applies CMwDeprecated::UnWrapClassId to the registered
    // parent and then explicitly remaps CControlText to CControlBase before
    // feeding the crypted buffer.
    return TMNF_CLASS_CControlBase;
  case TMNF_CLASS_CControlButton:
    return TMNF_CLASS_CControlText;
  case TMNF_CLASS_CControlUiRange:
    return TMNF_CLASS_CControlBase;
  case TMNF_CLASS_CControlLabel:
    return TMNF_CLASS_CControlBase;
  case TMNF_CLASS_CControlQuad:
    return TMNF_CLASS_CControlBase;
  case TMNF_CLASS_CControlText:
    return TMNF_CLASS_CControlBase;
  case TMNF_CLASS_CControlStyle:
  case TMNF_CLASS_CControlStyleSheet:
    return TMNF_CLASS_CPlug;
  case TMNF_CLASS_CPlugFontBitmap:
    return TMNF_CLASS_CPlugFont;
  case TMNF_CLASS_CHmsZone:
  case TMNF_CLASS_CHmsZoneDynamic:
    return TMNF_CLASS_CHmsZone;
  case TMNF_CLASS_CHmsLight:
  case TMNF_CLASS_CHmsSoundSource:
    return TMNF_CLASS_CHmsPocEmitter;
  case TMNF_CLASS_CPlugSolid:
    return TMNF_CLASS_CPlug;
  case TMNF_CLASS_CPlugLight:
    return TMNF_CLASS_CPlug;
  case TMNF_CLASS_CPlugVisualIndexedTriangles:
    return TMNF_CLASS_CPlugVisualIndexed;
  case TMNF_CLASS_CPlugVisualSprite:
  case TMNF_CLASS_CPlugVisualGrid:
    return TMNF_CLASS_CPlugVisual3D;
  case TMNF_CLASS_CPlugTreeLight:
    return TMNF_CLASS_CPlugTree;
  case TMNF_CLASS_CPlugSurface:
    return TMNF_CLASS_CPlug;
  case TMNF_CLASS_CPlugSurfaceGeom:
    return TMNF_CLASS_CPlug;
  case TMNF_CLASS_CPlugIndexBuffer:
    return TMNF_CLASS_CPlug;
  case TMNF_CLASS_CPlugVertexStream:
    return TMNF_CLASS_CPlug;
  case TMNF_CLASS_CPlugMaterial:
    return TMNF_CLASS_CPlug;
  case TMNF_CLASS_CPlugMaterialCustom:
    return TMNF_CLASS_CPlug;
  case TMNF_CLASS_CPlugBitmap:
    return TMNF_CLASS_CPlug;
  case TMNF_CLASS_CPlugBitmapRenderHemisphere:
  case TMNF_CLASS_CPlugBitmapRenderLightOcc:
  case TMNF_CLASS_CPlugBitmapRenderLightFromMap:
  case TMNF_CLASS_CPlugBitmapRenderWater:
  case TMNF_CLASS_CPlugBitmapRenderCamera:
  case TMNF_CLASS_CPlugBitmapRenderSub:
    return TMNF_CLASS_CPlugBitmapRender;
  case TMNF_CLASS_CPlugShaderApply:
    return TMNF_CLASS_CPlugShaderGeneric;
  case TMNF_CLASS_CPlugShaderPass:
    return TMNF_CLASS_CPlug;
  case TMNF_CLASS_CPlugBitmapApply:
    return TMNF_CLASS_CPlugBitmapAddress;
  case TMNF_CLASS_CPlugTree:
    return TMNF_CLASS_CPlug;
  case TMNF_CLASS_CPlugTreeVisualMip:
    return TMNF_CLASS_CPlugTree;
  default:
    return 0u;
  }
}

int CGameCtnReplayStaticSolidArchiveClassInfo::IsKnownNodeClass(u32 classId) {
  classId = TMNF_CPlugTreeCanonicalChunkIdFromArchiveWord(classId);
  if (IsTextFileClass(classId)) return 1;
  switch (classId) {
  case TMNF_CLASS_CGameCtnBlockUnitInfo:
  case TMNF_CLASS_CGameCtnBlockInfo:
  case TMNF_CLASS_CGameCtnBlockInfoFlat:
  case TMNF_CLASS_CGameCtnBlockInfoFrontier:
  case TMNF_CLASS_CGameCtnBlockInfoClassic:
  case TMNF_CLASS_CGameCtnBlockInfoRoad:
  case TMNF_CLASS_CGameCtnBlockInfoClip:
  case TMNF_CLASS_CGameCtnBlockInfoSlope:
  case TMNF_CLASS_CGameCtnBlockInfoPylon:
  case TMNF_CLASS_CGameCtnBlockInfoRectAsym:
  case TMNF_CLASS_CGameCtnBlock:
  case TMNF_CLASS_GxLightAmbient:
  case TMNF_CLASS_GxLightDirectional:
  case TMNF_CLASS_GxLightPoint:
  case TMNF_CLASS_GxLightBall:
  case TMNF_CLASS_GxLightSpot:
  case TMNF_CLASS_GxLightFrustum:
  case TMNF_CLASS_CFuncKeysNatural:
  case TMNF_CLASS_CFuncEnum:
  case TMNF_CLASS_CFuncSkel:
  case TMNF_CLASS_CFuncKeysSkel:
  case TMNF_CLASS_CFuncTreeSubVisualSequence:
  case TMNF_CLASS_CFuncTreeTranslate:
  case TMNF_CLASS_CFuncTreeRotate:
  case TMNF_CLASS_CFuncTreeBend:
  case TMNF_CLASS_CFuncTreeElevator:
  case TMNF_CLASS_CFuncShaders:
  case TMNF_CLASS_CFuncShaderLayerUV:
  case ArchiveChunkIdValue(FunctionCurveChunkId::Root):
  case TMNF_CLASS_CScenePoc:
  case TMNF_CLASS_CSceneLight:
  case TMNF_CLASS_CSceneSoundSource:
  case TMNF_CLASS_CSceneMobil:
  case TMNF_CLASS_CSceneMobilLeaves:
  case TMNF_CLASS_CSceneObjectLink:
  case TMNF_CLASS_CSceneVehicleCar:
  case TMNF_CLASS_CScene3d:
  case TMNF_CLASS_CSceneSector:
  case TMNF_CLASS_CSceneTrafficGraph:
  case TMNF_CLASS_CSceneFxNod:
  case ArchiveChunkIdValue(VehicleTuningChunkId::Root):
  case ArchiveChunkIdValue(VehicleTuningContainerChunkId::Root):
  case TMNF_CLASS_CSceneVehicleEnvironment:
  case TMNF_CLASS_CSceneVehicleStruct:
  case TMNF_CLASS_CSceneVehicleMaterialGroup:
  case TMNF_CLASS_CSceneVehicleEmitter:
  case TMNF_CLASS_CMotionCmdBase:
  case TMNF_CLASS_CMotions:
  case TMNF_CLASS_CMotionShader:
  case TMNF_CLASS_CMotionPlayer:
  case TMNF_CLASS_CMotionEmitterLeaves:
  case TMNF_CLASS_CMotionManagerLeaves:
  case TMNF_CLASS_CMotionManagerWeathers:
  case TMNF_CLASS_CMotionWeather:
  case TMNF_CLASS_CMotionDayTime:
  case TMNF_CLASS_CMotionSkel:
  case TMNF_CLASS_CMotionParticleType:
  case TMNF_CLASS_CMotionParticleEmitterModel:
  case TMNF_CLASS_CFuncEnvelope:
  case TMNF_CLASS_CFuncColorGradient:
  case TMNF_CLASS_CFuncWeather:
  case TMNF_CLASS_CFuncClouds:
  case TMNF_CLASS_CHmsZone:
  case TMNF_CLASS_CHmsZoneDynamic:
  case TMNF_CLASS_CHmsItem:
  case TMNF_CLASS_CHmsLight:
  case TMNF_CLASS_CHmsSoundSource:
  case TMNF_CLASS_CPlugSolid:
  case TMNF_CLASS_CPlugLight:
  case TMNF_CLASS_CPlugVisualIndexedTriangles:
  case TMNF_CLASS_CPlugVisualSprite:
  case TMNF_CLASS_CPlugVisualGrid:
  case TMNF_CLASS_CPlugTree:
  case TMNF_CLASS_CPlugTreeLight:
  case TMNF_CLASS_CPlugSurface:
  case TMNF_CLASS_CPlugSurfaceGeom:
  case TMNF_CLASS_CPlugIndexBuffer:
  case TMNF_CLASS_CPlugMaterial:
  case TMNF_CLASS_CPlugMaterialCustom:
  case TMNF_CLASS_CPlugBitmap:
  case TMNF_CLASS_CPlugFileGen:
  case TMNF_CLASS_CPlugBitmapRenderHemisphere:
  case TMNF_CLASS_CPlugBitmapRenderLightOcc:
  case TMNF_CLASS_CPlugBitmapRenderLightFromMap:
  case TMNF_CLASS_CPlugBitmapRenderWater:
  case TMNF_CLASS_CPlugBitmapRenderCamera:
  case TMNF_CLASS_CPlugBitmapRenderSub:
  case TMNF_CLASS_CPlugTreeVisualMip:
  case TMNF_CLASS_CPlugDecoratorTree:
  case TMNF_CLASS_CPlugDecoratorSolid:
  case TMNF_CLASS_CControlQuad:
  case TMNF_CLASS_CControlGrid:
  case TMNF_CLASS_CControlLayout:
  case TMNF_CLASS_CGameControlGrid:
  case TMNF_CLASS_CGameControlGridCard:
  case TMNF_CLASS_CGameControlCardManager:
  case TMNF_CLASS_CGameControlDataType:
  case TMNF_CLASS_CPlugFontBitmap:
    return 1;
  default:
    return FeedbackClassId(classId) != 0u;
  }
}

int CGameCtnReplayStaticSolidArchiveClassInfo::WordIsSceneObjectLinkChunk(
    u32 word) {
  return IsCSceneObjectLinkArchiveChunk(word) ||
         word == CMwNodArchiveFacadeSentinel;
}

namespace {

std::optional<u32> BlockChunkInfo(u32 classId, u32 chunkId) {
  if (classId == TMNF_CLASS_CGameCtnBlockUnitInfo) {
    if (IsCGameCtnBlockUnitInfoInfo3Chunk(chunkId)) {
      return 3u;
    }
    if (IsCGameCtnBlockUnitInfoSkippedChunk(chunkId)) {
      return 0x13u;
    }
    return 0u;
  }
  if (IsCGameCtnBlockInfoArchiveClass(classId)) {
    switch (chunkId) {
    case TMNF_CGameCtnCollectorChunk_0301A006:
    case TMNF_CGameCtnCollectorChunk_0301A007:
    case TMNF_CGameCtnCollectorChunk_LoadableNodRefAndId:
    case TMNF_CGameCtnCollectorChunk_CMwId0301A00A:
    case TMNF_CGameCtnCollectorChunk_SGameCtnIdentifier:
      return 3u;
    default:
      if (IsCGameCtnBlockInfoInfo1Chunk(chunkId)) {
        return 1u;
      }
      if (IsCGameCtnBlockInfoInfo3Chunk(chunkId)) {
        return 3u;
      }
      if (chunkId == TMNF_CLASS_CGameCtnBlockInfoRoad) {
        return classId == TMNF_CLASS_CGameCtnBlockInfoRoad ? 3u : 0u;
      }
      if (chunkId ==
          ArchiveChunkIdValue(CGameCtnBlockInfoClipArchiveChunkId::Id)) {
        return classId == TMNF_CLASS_CGameCtnBlockInfoClip ? 3u : 0u;
      }
      if (chunkId == TMNF_CLASS_CGameCtnBlockInfoPylon) {
        return classId == TMNF_CLASS_CGameCtnBlockInfoPylon ? 3u : 0u;
      }
      return 0u;
    }
  }
  return std::nullopt;
}

std::optional<u32> LightCurveAndTuningChunkInfo(u32 classId, u32 chunkId) {
  if (classId == TMNF_CLASS_GxLightPoint) {
    if (IsGxLightPointInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsGxLightPointInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_GxLightBall) {
    if (IsGxLightBallInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsGxLightBallInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_GxLightSpot) {
    if (IsGxLightSpotInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsGxLightSpotInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_GxLightFrustum) {
    if (IsGxLightFrustumInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsGxLightFrustumInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_GxLightAmbient) {
    if (IsGxLightInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsGxLightAmbientInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_GxLightDirectional) {
    if (IsGxLightDirectionalInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsGxLightDirectionalInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == ArchiveChunkIdValue(FunctionCurveChunkId::Root)) {
    if (IsCFuncKeysInfo1Chunk(chunkId) ||
        chunkId == ArchiveChunkIdValue(FunctionCurveChunkId::Root)) {
      return 1u;
    }
    if (IsCFuncKeysInfo3Chunk(chunkId) ||
        chunkId == ArchiveChunkIdValue(FunctionCurveChunkId::YValuesAndMode)) {
      return 3u;
    }
    return 0u;
  }
  if (classId == ArchiveChunkIdValue(VehicleTuningContainerChunkId::Root)) {
    return chunkId == ArchiveChunkIdValue(VehicleTuningContainerChunkId::Root)
               ? 3u
               : 0u;
  }
  if (classId == ArchiveChunkIdValue(VehicleTuningChunkId::Root)) {
    if (chunkId == ArchiveChunkIdValue(VehicleTuningBaseChunkId::Base)) {
      return 3u;
    }
    if (chunkId < ArchiveChunkIdValue(VehicleTuningChunkId::Root) ||
        chunkId > 0x0a029069u) {
      return 0u;
    }
    switch (chunkId) {
    case 0x0a029003u:
    case 0x0a029006u:
    case 0x0a029008u:
    case 0x0a02900au:
    case 0x0a02900cu:
    case 0x0a02900fu:
    case 0x0a029011u:
    case 0x0a029012u:
    case 0x0a029015u:
    case 0x0a029016u:
    case 0x0a02901cu:
    case 0x0a029021u:
    case 0x0a029022u:
    case 0x0a029025u:
    case 0x0a02902fu:
    case 0x0a029045u:
    case 0x0a029048u:
    case 0x0a02904au:
    case 0x0a02904bu:
    case 0x0a02904cu:
    case 0x0a029050u:
    case 0x0a029054u:
    case 0x0a029055u:
    case 0x0a02905eu:
    case 0x0a029066u:
    case 0x0a029067u:
    case 0x0a029069u:
      return 1u;
    default:
      return 3u;
    }
  }
  if (IsCFuncTreeTransformClass(classId)) {
    return CFuncTreeTransformChunkInfo(classId, chunkId);
  }
  if (classId == TMNF_CLASS_CFuncKeysNatural ||
      classId == TMNF_CLASS_CFuncTreeSubVisualSequence) {
    if (IsCFuncKeysInfo1Chunk(chunkId)) {
      return 1u;
    }
    if (IsCFuncKeysInfo3Chunk(chunkId)) {
      return 3u;
    }
    if (classId == TMNF_CLASS_CFuncKeysNatural) {
      return IsCFuncKeysNaturalInfo3Chunk(chunkId) ? 3u : 0u;
    }
    if (IsCFuncTreeSubVisualSequenceInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCFuncTreeSubVisualSequenceInfo3Chunk(chunkId) ? 3u : 0u;
  }
  return std::nullopt;
}

std::optional<u32> SceneChunkInfo(u32 classId, u32 chunkId) {
  if (classId == TMNF_CLASS_CSceneVehicleStruct) {
    switch (chunkId) {
    case ArchiveChunkIdValue(CSceneVehicleStructArchiveChunkId::Root):
    case 0x0a039001u:
    case 0x0a039002u:
    case 0x0a039003u:
    case 0x0a039004u:
    case 0x0a039007u:
    case 0x0a039008u:
    case 0x0a03900bu:
    case 0x0a03900cu:
    case 0x0a03900du:
    case 0x0a03900eu:
    case 0x0a039011u:
      return 1u;
    case ArchiveChunkIdValue(
            CSceneVehicleStructArchiveChunkId::SimulationWheelBuffer):
    case ArchiveChunkIdValue(
            CSceneVehicleStructArchiveChunkId::VisualVehicleCount):
    case ArchiveChunkIdValue(CSceneVehicleStructArchiveChunkId::VisualArms):
    case ArchiveChunkIdValue(CSceneVehicleStructArchiveChunkId::VisualLights):
    case ArchiveChunkIdValue(CSceneVehicleStructArchiveChunkId::VisualWheels):
    case ArchiveChunkIdValue(CSceneVehicleStructArchiveChunkId::VisualIds):
    case ArchiveChunkIdValue(
            CSceneVehicleStructArchiveChunkId::VehicleMaterialGroups):
    case ArchiveChunkIdValue(
            CSceneVehicleStructArchiveChunkId::FeedbackCurves):
    case ArchiveChunkIdValue(
            CSceneVehicleStructArchiveChunkId::VehicleEmitters):
      return 3u;
    default:
      return 0u;
    }
  }
  if (classId == TMNF_CLASS_CSceneVehicleMaterialGroup) {
    return chunkId == ArchiveChunkIdValue(
                              CSceneVehicleMaterialGroupArchiveChunkId::Root)
            ? 3u
            : 0u;
  }
  if (classId == TMNF_CLASS_CSceneVehicleEmitter) {
    switch (chunkId) {
    case ArchiveChunkIdValue(CSceneVehicleEmitterArchiveChunkId::Root):
    case 0x0a010001u:
      return 1u;
    case ArchiveChunkIdValue(CSceneVehicleEmitterArchiveChunkId::Chunk002):
    case ArchiveChunkIdValue(CSceneVehicleEmitterArchiveChunkId::Chunk003):
    case ArchiveChunkIdValue(CSceneVehicleEmitterArchiveChunkId::Chunk004):
    case ArchiveChunkIdValue(CSceneVehicleEmitterArchiveChunkId::Chunk005):
      return 3u;
    default:
      return 0u;
    }
  }
  if (classId == TMNF_CLASS_CSceneFxNod) {
    return chunkId == 0x0a03a000u || chunkId == 0x0a03a001u ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CSceneSector) {
    if (IsCSceneSectorInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCSceneSectorInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CSceneTrafficGraph) {
    if (IsCSceneTrafficGraphInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCSceneTrafficGraphInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CScene3d) {
    if (IsCSceneInfo1Chunk(chunkId) || IsCScene3dInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCSceneInfo3Chunk(chunkId) || IsCScene3dInfo3Chunk(chunkId) ? 3u
                                                                        : 0u;
  }
  if (classId == TMNF_CLASS_CScenePoc || classId == TMNF_CLASS_CSceneLight ||
      classId == TMNF_CLASS_CSceneSoundSource ||
      classId == TMNF_CLASS_CSceneMobil ||
      classId == TMNF_CLASS_CSceneMobilLeaves ||
      classId == TMNF_CLASS_CSceneVehicleCar) {
    if (IsCSceneObjectInfo1Chunk(chunkId)) {
      return 1u;
    }
    if (IsCSceneObjectInfo3Chunk(chunkId)) {
      return 3u;
    }
    if (classId == TMNF_CLASS_CScenePoc || classId == TMNF_CLASS_CSceneLight ||
        classId == TMNF_CLASS_CSceneSoundSource) {
      return chunkId == TMNF_CLASS_CScenePoc ||
                     (classId == TMNF_CLASS_CSceneLight &&
                      chunkId == TMNF_CLASS_CSceneLight) ||
                     (classId == TMNF_CLASS_CSceneSoundSource &&
                      chunkId == TMNF_CLASS_CSceneSoundSource)
                 ? 3u
                 : 0u;
    }
    if (classId == TMNF_CLASS_CSceneMobil) {
      if (IsCSceneMobilInfo1Chunk(chunkId)) {
        return 1u;
      }
      return IsCSceneMobilInfo3Chunk(chunkId) ? 3u : 0u;
    }
    if (classId == TMNF_CLASS_CSceneMobilLeaves) {
      if (IsCSceneMobilInfo1Chunk(chunkId) ||
          IsCSceneMobilLeavesInfo1Chunk(chunkId)) {
        return 1u;
      }
      return IsCSceneMobilInfo3Chunk(chunkId) ||
                     IsCSceneMobilLeavesInfo3Chunk(chunkId)
              ? 3u
              : 0u;
    }
    if (IsCSceneMobilInfo1Chunk(chunkId)) {
      return 1u;
    }
    if (IsCSceneMobilInfo3Chunk(chunkId)) {
      return 3u;
    }
    if (chunkId == TMNF_CLASS_CSceneVehicle ||
        IsCSceneVehicleCarInfo3Chunk(chunkId)) {
      return 3u;
    }
    return IsCSceneVehicleCarInfo1Chunk(chunkId) ? 1u : 0u;
  }
  if (classId == TMNF_CLASS_CSceneVehicleEnvironment) {
    if (IsCSceneVehicleEnvironmentInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCSceneVehicleEnvironmentInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CSceneObjectLink) {
    if (IsCSceneObjectLinkInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCSceneObjectLinkInfo3Chunk(chunkId) ? 3u : 0u;
  }
  return std::nullopt;
}

std::optional<u32> ControlChunkInfo(u32 classId, u32 chunkId) {
  if (classId == TMNF_CLASS_CGameControlCardManager) {
    if (chunkId == classId) return 1u;
    return chunkId == classId + 1u ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CGameControlDataType) {
    if (chunkId == classId) return 1u;
    return chunkId == classId + 1u ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CControlLayout) {
    if (chunkId == classId) return 1u;
    return chunkId == classId + 1u ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CPlugFontBitmap) {
    if (chunkId >= TMNF_CLASS_CPlugFontBitmap &&
        chunkId <= TMNF_CLASS_CPlugFontBitmap + 3u) return 1u;
    if (chunkId >= TMNF_CLASS_CPlugFontBitmap + 4u &&
        chunkId <= TMNF_CLASS_CPlugFontBitmap + 7u) return 3u;
    return 0u;
  }
  if (classId == TMNF_CLASS_CControlStyleSheet) {
    if (chunkId < classId || chunkId > classId + 5u) return 0u;
    return chunkId == classId || chunkId == classId + 1u ||
                   chunkId == classId + 4u
            ? 1u
            : 3u;
  }
  if (classId == TMNF_CLASS_CFuncEnum) {
    if (chunkId < classId || chunkId > classId + 7u) return 0u;
    return chunkId <= classId + 4u ? 1u : 3u;
  }
  if (classId == TMNF_CLASS_CMwRefBuffer) {
    return chunkId == classId ? 1u : 0u;
  }
  if (classId == TMNF_CLASS_CControlIconIndex) {
    if (chunkId < classId || chunkId > classId + 2u) return 0u;
    return chunkId == classId + 2u ? 3u : 1u;
  }
  if (classId != TMNF_CLASS_CControlBase &&
      classId != TMNF_CLASS_CGameControlCardGeneric &&
      classId != TMNF_CLASS_CControlContainer &&
      classId != TMNF_CLASS_CControlFrame &&
      classId != TMNF_CLASS_CControlGrid &&
      classId != TMNF_CLASS_CControlLayout &&
      classId != TMNF_CLASS_CGameControlGrid &&
      classId != TMNF_CLASS_CGameControlGridCard &&
      classId != TMNF_CLASS_CGameControlCardManager &&
      classId != TMNF_CLASS_CGameControlDataType &&
      classId != TMNF_CLASS_CControlButton &&
      classId != TMNF_CLASS_CControlUiRange &&
      classId != TMNF_CLASS_CControlLabel &&
      classId != TMNF_CLASS_CControlEntry &&
      classId != TMNF_CLASS_CControlText &&
      classId != TMNF_CLASS_CControlQuad &&
      classId != TMNF_CLASS_CControlStyle &&
      classId != TMNF_CLASS_CControlStyleSheet &&
      classId != TMNF_CLASS_CFuncEnum &&
      classId != TMNF_CLASS_CMwRefBuffer &&
      classId != TMNF_CLASS_CControlIconIndex) {
    return std::nullopt;
  }
  if (classId == TMNF_CLASS_CGameControlGridCard &&
      chunkId >= TMNF_CLASS_CGameControlGridCard &&
      chunkId <= TMNF_CLASS_CGameControlGridCard + 4u) {
    return chunkId == TMNF_CLASS_CGameControlGridCard + 4u ? 3u : 1u;
  }
  if ((classId == TMNF_CLASS_CGameControlGridCard ||
       classId == TMNF_CLASS_CGameControlGrid) &&
      chunkId >= TMNF_CLASS_CGameControlGrid &&
      chunkId <= TMNF_CLASS_CGameControlGrid + 5u) {
    return chunkId == TMNF_CLASS_CGameControlGrid + 4u ? 1u : 3u;
  }
  if ((classId == TMNF_CLASS_CGameControlGridCard ||
       classId == TMNF_CLASS_CGameControlGrid ||
       classId == TMNF_CLASS_CControlGrid) &&
      chunkId >= TMNF_CLASS_CControlGrid &&
      chunkId <= TMNF_CLASS_CControlGrid + 5u) {
    return chunkId == TMNF_CLASS_CControlGrid ||
                   chunkId == TMNF_CLASS_CControlGrid + 2u
            ? 1u
            : 3u;
  }
  if (classId == TMNF_CLASS_CControlButton && chunkId == 0x0a004423u) {
    // Legacy CardPosition/BaseNod1 payload; see the control reader.
    return 1u;
  }
  if (classId == TMNF_CLASS_CGameControlCardGeneric &&
      chunkId >= classId && chunkId <= classId + 4u) {
    return chunkId == classId || chunkId == classId + 4u ? 3u : 1u;
  }
  if (classId == TMNF_CLASS_CGameControlCardGeneric &&
      chunkId >= 0x0309a000u && chunkId <= 0x0309a002u) {
    return chunkId == 0x0309a002u ? 3u : 1u;
  }
  if (classId == TMNF_CLASS_CControlUiRange && chunkId == classId) return 3u;
  if (classId == TMNF_CLASS_CControlButton) {
    if ((chunkId >= classId && chunkId <= classId + 4u) ||
        chunkId == classId + 6u || chunkId == classId + 7u ||
        chunkId == classId + 9u || chunkId == classId + 10u ||
        chunkId == 0x07008000u || chunkId == 0x07008001u) return 1u;
    if (chunkId == classId + 5u || chunkId == classId + 8u ||
        chunkId == classId + 11u || chunkId == classId + 12u) return 3u;
  }
  if (classId == TMNF_CLASS_CControlStyle) {
    if (chunkId < TMNF_CLASS_CControlStyle ||
        chunkId > TMNF_CLASS_CControlStyle + 0x1eu) return 0u;
    switch (chunkId - TMNF_CLASS_CControlStyle) {
    case 1u: case 2u: case 3u: case 5u: case 6u: case 7u: case 8u:
    case 10u: case 15u: case 17u: case 18u: case 19u: case 25u: case 26u:
      return 1u;
    default:
      return 3u;
    }
  }
  if (classId == TMNF_CLASS_CControlLabel) {
    if (chunkId == TMNF_CLASS_CControlText) return 3u;
    if (chunkId >= TMNF_CLASS_CControlLabel &&
        chunkId <= TMNF_CLASS_CControlLabel + 6u) return 1u;
    if (chunkId == TMNF_CLASS_CControlLabel + 7u) return 3u;
  }
  if (classId == TMNF_CLASS_CControlQuad) {
    if (chunkId >= TMNF_CLASS_CControlQuad &&
        chunkId <= TMNF_CLASS_CControlQuad + 3u) return 1u;
    if (chunkId >= TMNF_CLASS_CControlQuad + 4u &&
        chunkId <= TMNF_CLASS_CControlQuad + 6u) return 3u;
  }
  if (IsCSceneObjectInfo1Chunk(chunkId)) return 1u;
  if (IsCSceneObjectInfo3Chunk(chunkId)) return 3u;
  if (IsCSceneMobilInfo1Chunk(chunkId)) return 1u;
  if (IsCSceneMobilInfo3Chunk(chunkId)) return 3u;
  if (chunkId >= 0x07001000u && chunkId <= 0x0700100bu) return 1u;
  if (chunkId >= 0x0700100cu && chunkId <= 0x07001010u) return 3u;
  if (classId == TMNF_CLASS_CControlBase) return 0u;
  if (classId == TMNF_CLASS_CControlQuad) return 0u;
  if (classId == TMNF_CLASS_CControlText ||
      classId == TMNF_CLASS_CControlButton ||
      classId == TMNF_CLASS_CControlEntry) {
    if (chunkId == TMNF_CLASS_CControlText) return 3u;
    if (classId == TMNF_CLASS_CControlText ||
        classId == TMNF_CLASS_CControlButton) return 0u;
    if (chunkId >= TMNF_CLASS_CControlEntry &&
        chunkId <= TMNF_CLASS_CControlEntry + 7u) return 1u;
    if (chunkId >= TMNF_CLASS_CControlEntry + 8u &&
        chunkId <= TMNF_CLASS_CControlEntry + 10u) return 3u;
    return 0u;
  }
  if (chunkId >= 0x07002000u && chunkId <= 0x07002004u) return 1u;
  if (chunkId == 0x07002005u || chunkId == 0x07002006u) return 3u;
  if (classId == TMNF_CLASS_CControlContainer) return 0u;
  return chunkId == TMNF_CLASS_CControlFrame ? 1u : 0u;
}

std::optional<u32> MotionChunkInfo(u32 classId, u32 chunkId) {
  // Native GetChunkInfo: 00571ca0, 00589180 and 00592940.
  if (classId == TMNF_CLASS_CMotionManagerWeathers) {
    if (chunkId == classId) return 1u;
    return chunkId == classId + 1u ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CFuncWeather) {
    if (chunkId < classId || chunkId > classId + 0x17u) return 0u;
    const u32 index = chunkId - classId;
    return index == 7u || index == 0xbu || index == 0xdu ||
                   index == 0xeu || index == 0xfu || index == 0x11u ||
                   index == 0x13u || index == 0x14u || index == 0x16u ||
                   index == 0x17u ? 3u : 1u;
  }
  if (classId == TMNF_CLASS_CFuncClouds) {
    if (chunkId < classId || chunkId > classId + 4u) return 0u;
    return chunkId <= classId + 1u ? 1u : 3u;
  }
  if (classId == TMNF_CLASS_CFuncEnvelope ||
      classId == TMNF_CLASS_CFuncColorGradient ||
      classId == TMNF_CLASS_CMotionParticleEmitterModel) {
    return chunkId == classId ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CMotionParticleType) {
    if (chunkId < TMNF_CLASS_CMotionParticleType ||
        chunkId > TMNF_CLASS_CMotionParticleType + 0x23u) return 0u;
    if (chunkId <= TMNF_CLASS_CMotionParticleType + 0x10u ||
        chunkId == TMNF_CLASS_CMotionParticleType + 0x12u ||
        chunkId == TMNF_CLASS_CMotionParticleType + 0x14u) return 1u;
    return 3u;
  }
  if (classId == TMNF_CLASS_CFuncShaders) {
    if (chunkId == TMNF_CLASS_CFuncPlug + 5u ||
        chunkId == TMNF_CLASS_CFuncShaders) {
      return 3u;
    }
    return 0u;
  }
  if (classId == TMNF_CLASS_CFuncShaderLayerUV) {
    if (chunkId == TMNF_CLASS_CFuncPlug + 5u) return 3u;
    if (chunkId < TMNF_CLASS_CFuncShaderLayerUV ||
        chunkId > TMNF_CLASS_CFuncShaderLayerUV + 0x16u) return 0u;
    return chunkId == TMNF_CLASS_CFuncShaderLayerUV + 5u ? 3u : 1u;
  }
  if (classId == TMNF_CLASS_CFuncSkel) {
    if (IsCFuncSkelInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCFuncSkelInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CFuncKeysSkel) {
    if (IsCFuncKeysSkelInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCFuncKeysSkelInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CMotions) {
    if (IsCMotionsInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCMotionsInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CMotionSkel) {
    return IsCMotionSkelInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CMotionPlayer) {
    if (IsCMotionPlayerInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCMotionPlayerInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CMotionEmitterLeaves) {
    if (IsCMotionEmitterLeavesInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCMotionEmitterLeavesInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CMotionManagerLeaves) {
    return IsCMotionManagerLeavesInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CMotionDayTime) {
    return IsCMotionDayTimeInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CMotionWeather) {
    if (IsCMotionWeatherInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCMotionWeatherInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CMotionCmdBase) {
    if (IsCMotionCmdBaseInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCMotionCmdBaseInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CMotionShader) {
    return IsCMotionShaderInfo3Chunk(chunkId) ? 3u : 0u;
  }
  return std::nullopt;
}

std::optional<u32> HmsChunkInfo(u32 classId, u32 chunkId) {
  if (classId == TMNF_CLASS_CHmsAmbientOcc) {
    return chunkId == TMNF_CLASS_CHmsAmbientOcc ? 3u : 0u;
  }
  if (IsCHmsZoneArchiveClass(classId)) {
    if (IsCHmsZoneInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCHmsZoneInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CHmsLight) {
    if (IsCHmsLightInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCHmsLightInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CHmsItem) {
    if (IsCHmsItemInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCHmsItemInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CHmsSoundSource) {
    if (IsCHmsSoundSourceInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCHmsSoundSourceInfo3Chunk(chunkId) ? 3u : 0u;
  }
  return std::nullopt;
}

std::optional<u32> PlugChunkInfo(u32 classId, u32 chunkId) {
  if (classId == CPlugPointsInSphereOptClassId) {
    return chunkId == CPlugPointsInSphereOptClassId ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CPlugLight) {
    if (chunkId == TMNF_CLASS_CPlugLight ||
        chunkId == TMNF_CLASS_CPlugLight + 1u) {
      return 1u;
    }
    return chunkId == TMNF_CLASS_CPlugLight + 2u ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CPlugSolid) {
    if (IsCPlugSolidRequiredPayloadChunk(chunkId)) {
      return 3u;
    }
    return IsCPlugSolidOptionalPayloadChunk(chunkId) ? 1u : 0u;
  }
  if (classId == TMNF_CLASS_CPlugTreeLight) {
    if (IsCPlugTreeLightBaseArchiveChunk(chunkId)) {
      return 1u;
    }
    if (chunkId ==
        ArchiveChunkIdValue(CPlugTreeLightArchiveChunkId::LightRef)) {
      return 3u;
    }
  }
  if (classId == TMNF_CLASS_CPlugTreeVisualMip) {
    if (IsCPlugTreeVisualMipBaseArchiveChunk(chunkId)) {
      return 1u;
    }
    if (chunkId ==
        ArchiveChunkIdValue(CPlugTreeVisualMipArchiveChunkId::ChildLinks)) {
      return 3u;
    }
  }
  if (classId == TMNF_CLASS_CPlugTree ||
      classId == TMNF_CLASS_CPlugTreeVisualMip ||
      classId == TMNF_CLASS_CPlugTreeLight) {
    if (IsCPlugTreeOptionalPayloadChunk(chunkId)) {
      return 1u;
    }
    return IsCPlugTreeRequiredPayloadChunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CPlugVisualIndexedTriangles ||
      classId == TMNF_CLASS_CPlugVisualSprite) {
    if (IsCPlugVisualInfo1Chunk(chunkId) ||
        IsCPlugVisual3DInfo1Chunk(chunkId)) {
      return 1u;
    }
    if (IsCPlugVisualInfo3Chunk(chunkId) ||
        IsCPlugVisual3DInfo3Chunk(chunkId)) {
      return 3u;
    }
    if (classId == TMNF_CLASS_CPlugVisualIndexedTriangles &&
        (chunkId == TMNF_CLASS_CPlugSurface ||
         chunkId == ArchiveChunkIdValue(
                            CPlugVisualIndexedArchiveChunkId::IndexBuffer))) {
      return 3u;
    }
    if (classId == TMNF_CLASS_CPlugVisualSprite &&
        IsCPlugVisualSpriteInfo3Chunk(chunkId)) {
      return 3u;
    }
    return 0u;
  }
  if (classId == TMNF_CLASS_CPlugVisualGrid) {
    if (IsCPlugVisualInfo1Chunk(chunkId) ||
        IsCPlugVisual3DInfo1Chunk(chunkId)) {
      return 1u;
    }
    if (IsCPlugVisualInfo3Chunk(chunkId) ||
        IsCPlugVisual3DInfo3Chunk(chunkId) ||
        IsCPlugVisualGridInfo3Chunk(chunkId)) {
      return 3u;
    }
    return 0u;
  }
  if (classId == TMNF_CLASS_CPlugSurface) {
    return chunkId == TMNF_CLASS_CPlugSurface ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CPlugSurfaceGeom) {
    if (IsCPlugSurfaceGeomInfo1Chunk(chunkId)) {
      return 1u;
    }
    return IsCPlugSurfaceGeomInfo3Chunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CPlugIndexBuffer) {
    return chunkId == TMNF_CLASS_CPlugIndexBuffer ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CPlugMaterial) {
    if (IsRequiredMaterialPayloadChunk(chunkId)) {
      return 3u;
    }
    return IsOptionalMaterialPayloadChunk(chunkId) ? 1u : 0u;
  }
  if (classId == TMNF_CLASS_CPlugMaterialCustom) {
    switch (chunkId) {
    case 0x0903a004u:
    case 0x0903a006u:
    case 0x0903a00au:
    case 0x0903a00cu:
    case 0x0903a00du:
    case 0x0903a00fu:
    case 0x0903a011u:
      return 3u;
    default:
      return 0u;
    }
  }
  if (classId == TMNF_CLASS_CPlugBitmap) {
    switch (chunkId) {
    case 0x09011014u:
    case 0x09011015u:
    case 0x09011018u:
    case 0x09011019u:
    case 0x0901101bu:
    case 0x0901101cu:
    case 0x0901101du:
    case 0x0901101eu:
    case 0x0901101fu:
    case 0x09011020u:
    case 0x09011021u:
    case 0x09011022u:
    case 0x09011023u:
    case 0x09011024u:
    case 0x09011025u:
    case 0x09011028u:
    case 0x0901102eu:
    case 0x09011030u:
      return 3u;
    default:
      return 0u;
    }
  }
  if (classId == TMNF_CLASS_CPlugBitmapRenderWater) {
    switch (chunkId) {
    case 0x09086003u:
    case 0x09086008u:
    case 0x0908600au:
    case 0x0908600bu:
    case 0x0908600cu:
    case 0x0908600du:
    case 0x0908600eu:
    case 0x09087005u:
    case 0x09087006u:
      return 3u;
    default:
      return 0u;
    }
  }
  if (classId == TMNF_CLASS_CPlugBitmapRenderLightFromMap) {
    switch (chunkId) {
    case 0x09021000u:
    case 0x09021001u:
    case 0x09086003u:
    case 0x09086008u:
    case 0x0908600au:
    case 0x0908600bu:
    case 0x0908600cu:
    case 0x0908600du:
    case 0x0908600eu:
      return 3u;
    default:
      return 0u;
    }
  }
  if (classId == TMNF_CLASS_CPlugBitmapRenderLightOcc) {
    switch (chunkId) {
    case 0x0909f000u:
    case 0x09086003u:
    case 0x09086008u:
    case 0x0908600au:
    case 0x0908600bu:
    case 0x0908600cu:
    case 0x0908600du:
    case 0x0908600eu:
      return 3u;
    default:
      return 0u;
    }
  }
  if (classId == TMNF_CLASS_CPlugBitmapRenderHemisphere) {
    switch (chunkId) {
    case 0x09058000u:
    case 0x09058001u:
    case 0x09086003u:
    case 0x09086008u:
    case 0x0908600au:
    case 0x0908600bu:
    case 0x0908600cu:
    case 0x0908600du:
    case 0x0908600eu:
      return 3u;
    default:
      return 0u;
    }
  }
  if (classId == TMNF_CLASS_CPlugBitmapRenderCamera) {
    switch (chunkId) {
    case 0x09086003u:
    case 0x09086008u:
    case 0x0908600au:
    case 0x0908600bu:
    case 0x0908600cu:
    case 0x0908600du:
    case 0x0908600eu:
    case 0x09089000u:
      return 3u;
    case 0x09089001u:
      return 0x13u;
    default:
      return 0u;
    }
  }
  if (classId == TMNF_CLASS_CPlugBitmapRenderSub) {
    switch (chunkId) {
    case 0x09086003u:
    case 0x09086008u:
    case 0x0908600au:
    case 0x0908600bu:
    case 0x0908600cu:
    case 0x0908600du:
    case 0x0908600eu:
    case 0x09091000u:
      return 3u;
    default:
      return 0u;
    }
  }
  if (classId == TMNF_CLASS_CPlugShaderApply) {
    if (IsCPlugShaderRequiredPayloadChunk(chunkId) ||
        IsCPlugShaderGenericRequiredPayloadChunk(chunkId) ||
        IsCPlugShaderApplyRequiredPayloadChunk(chunkId)) {
      return 3u;
    }
    return 0u;
  }
  if (classId == TMNF_CLASS_CPlugShaderPass) {
    return IsCPlugShaderPassRequiredPayloadChunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CPlugBitmapApply) {
    return IsCPlugBitmapApplyRequiredPayloadChunk(chunkId) ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CPlugDecoratorSolid) {
    return chunkId == TMNF_CLASS_CPlugDecoratorSolid ? 3u : 0u;
  }
  if (classId == TMNF_CLASS_CPlugDecoratorTree) {
    return IsCPlugDecoratorTreeArchiveChunk(chunkId) ? 3u : 0u;
  }
  return std::nullopt;
}

} // namespace

u32 CGameCtnReplayStaticSolidArchiveClassInfo::ChunkInfo(u32 classId,
                                                         u32 chunkId) {
  if (chunkId == 0xffffffffu) {
    return 0xffffffffu;
  }
  if ((classId == TMNF_CLASS_CGameNod ||
       classId == TMNF_CLASS_CGameAdvertising) &&
      chunkId == TMNF_CLASS_CGameNod) {
    return 3u;
  }
  if (classId == TMNF_CLASS_CGameAdvertising) {
    switch (chunkId) {
    case 0x0303d000u:
    case 0x0303d002u:
      return 1u;
    case 0x0303d001u:
    case 0x0303d003u:
    case 0x0303d004u:
      return 3u;
    case 0x0303d005u:
      return 7u;
    default:
      break;
    }
  }
  if (RaceCameraArchiveReader::IsCameraClass(classId)) {
    return RaceCameraArchiveReader::ChunkInfo(classId, chunkId);
  }
  if (const std::optional<u32> info =
          DecorationMoodChunkInfo(classId, chunkId)) {
    return *info;
  }
  if (const std::optional<u32> info =
          GameInterfaceChunkInfo(classId, chunkId)) {
    return *info;
  }
  if (chunkId == TMNF_CGameCtnCollectorChunk_0301A006 ||
      chunkId == TMNF_CGameCtnCollectorChunk_0301A007 ||
      chunkId == TMNF_CGameCtnCollectorChunk_LoadableNodRefAndId ||
      chunkId == TMNF_CGameCtnCollectorChunk_CMwId0301A00A ||
      chunkId == TMNF_CGameCtnCollectorChunk_SGameCtnIdentifier ||
      (classId == TMNF_CLASS_CGameSkin && chunkId == 0x03031003u) ||
      (classId == TMNF_CLASS_CGameCtnDecorationTerrainModifier &&
       (chunkId == TMNF_CLASS_CGameCtnDecorationTerrainModifier ||
        chunkId == TMNF_CLASS_CGameCtnDecorationTerrainModifier + 1u)) ||
      (classId == TMNF_CLASS_CGameCtnDecorationSize &&
       chunkId == TMNF_CLASS_CGameCtnDecorationSize) ||
      ((classId == TMNF_CLASS_CGameCtnZoneFlat ||
        classId == TMNF_CLASS_CGameCtnZoneFrontier) &&
       chunkId == 0x0305c003u)) {
    return 3u;
  }
  if (const std::optional<u32> info = BlockChunkInfo(classId, chunkId)) {
    return *info;
  }
  if (const std::optional<u32> info =
          LightCurveAndTuningChunkInfo(classId, chunkId)) {
    return *info;
  }
  if (const std::optional<u32> info = ControlChunkInfo(classId, chunkId)) {
    return *info;
  }
  if (const std::optional<u32> info = SceneChunkInfo(classId, chunkId)) {
    return *info;
  }
  if (const std::optional<u32> info = MotionChunkInfo(classId, chunkId)) {
    return *info;
  }
  if (const std::optional<u32> info = HmsChunkInfo(classId, chunkId)) {
    return *info;
  }
  if (const std::optional<u32> info = PlugChunkInfo(classId, chunkId)) {
    return *info;
  }
  return 0u;
}
