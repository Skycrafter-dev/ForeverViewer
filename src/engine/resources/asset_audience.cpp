#include "engine/resources/asset_audience.h"
#include <algorithm>
#include <utility>

#include "engine/game/game_ctn_block_info.h"
#include "engine/game/game_ctn_decoration.h"
#include "engine/rendering/plug_shader.h"
#include "engine/resources/system_fid.h"
namespace {

AssetType ParentType(AssetType type) {
    // Native CMwClassInfo ancestry, collapsed to the represented AssetTypes.
    switch (type) {
    case AssetType::GameSkin:
    case AssetType::GameCtnCollector:
    case AssetType::GameCtnCollectorList:
    case AssetType::GameCtnCollection:
    case AssetType::GameCtnBlockUnitInfo:
    case AssetType::GameCtnDecorationTerrainModifier:
    case AssetType::GameCtnBlock:
    case AssetType::GameCtnBlockUnit:
    case AssetType::GameCtnBlockSkin:
    case AssetType::GameCtnPylonColumn:
    case AssetType::GameCtnZone:
    case AssetType::GameCtnGhost:
    case AssetType::GameCtnReplayRecord:
    case AssetType::GxLight:
    case AssetType::Func:
    case AssetType::HmsItem:
    case AssetType::HmsZone:
    case AssetType::HmsZoneElem:
    case AssetType::Motion:
    case AssetType::MotionCmdBase:
    case AssetType::MotionShader:
    case AssetType::Plug:
    case AssetType::PlugDecoratorTree:
    case AssetType::PlugDecoratorSolid:
    case AssetType::SceneEngine:
    case AssetType::Scene:
    case AssetType::SceneSector:
    case AssetType::SceneObject:
    case AssetType::SceneObjectLink:
    case AssetType::SceneVehicleTuning:
    case AssetType::SceneVehicleTunings:
    case AssetType::SceneVehicleEnvironment:
        return AssetType::MwNod;
    case AssetType::GameCtnDecoration:
    case AssetType::GameCtnBlockInfo:
        return AssetType::GameCtnCollector;
    case AssetType::GameCtnBlockInfoFlat:
    case AssetType::GameCtnBlockInfoFrontier:
    case AssetType::GameCtnBlockInfoClassic:
    case AssetType::GameCtnBlockInfoRoad:
    case AssetType::GameCtnBlockInfoClip:
    case AssetType::GameCtnBlockInfoSlope:
    case AssetType::GameCtnBlockInfoPylon:
    case AssetType::GameCtnBlockInfoRectAsym:
        return AssetType::GameCtnBlockInfo;
    case AssetType::GameCtnZoneFlat:
    case AssetType::GameCtnZoneFrontier:
    case AssetType::GameCtnZoneTest:
        return AssetType::GameCtnZone;
    case AssetType::GxLightAmbient:
    case AssetType::GxLightDirectional:
        return AssetType::GxLight;
    case AssetType::FuncKeysReal:
    case AssetType::FuncKeysNatural:
        return AssetType::FuncKeys;
    case AssetType::FuncKeys:
    case AssetType::FuncPlug:
        return AssetType::Func;
    case AssetType::FuncTree:
    case AssetType::FuncShader:
        return AssetType::FuncPlug;
    case AssetType::FuncShaders:
    case AssetType::FuncShaderLayerUV:
        return AssetType::FuncShader;
    case AssetType::FuncTreeSubVisualSequence:
        return AssetType::FuncTree;
    case AssetType::HmsZoneDynamic:
        return AssetType::HmsZone;
    case AssetType::HmsPoc:
        return AssetType::HmsZoneElem;
    case AssetType::HmsPocEmitter:
        return AssetType::HmsPoc;
    case AssetType::HmsLight:
    case AssetType::HmsSoundSource:
        return AssetType::HmsPocEmitter;
    case AssetType::MotionPlayer:
    case AssetType::MotionDayTime:
        return AssetType::Motion;
    case AssetType::PlugAudio:
    case AssetType::PlugShader:
    case AssetType::PlugSolid:
    case AssetType::PlugVisual:
    case AssetType::PlugSurface:
    case AssetType::PlugSurfaceGeom:
    case AssetType::PlugBitmap:
    case AssetType::PlugFile:
    case AssetType::PlugMaterialCustom:
    case AssetType::PlugTree:
    case AssetType::PlugTreeGenerator:
    case AssetType::PlugVertexStream:
    case AssetType::PlugIndexBuffer:
    case AssetType::PlugShaderPass:
    case AssetType::PlugMaterial:
    case AssetType::PlugBitmapSampler:
    case AssetType::PlugBitmapShader:
    case AssetType::PlugBitmapRender:
        return AssetType::Plug;
    case AssetType::PlugShaderGeneric:
        return AssetType::PlugShader;
    case AssetType::PlugBitmapAddress:
        return AssetType::PlugBitmapSampler;
    case AssetType::PlugBitmapApply:
        return AssetType::PlugBitmapAddress;
    case AssetType::PlugBitmapRenderShadow:
    case AssetType::PlugBitmapRenderLightFromMap:
    case AssetType::PlugBitmapRenderHemisphere:
    case AssetType::PlugBitmapRenderPortal:
    case AssetType::PlugBitmapRenderPlaneR:
    case AssetType::PlugBitmapRenderWater:
    case AssetType::PlugBitmapRenderCubeMap:
    case AssetType::PlugBitmapRenderCamera:
    case AssetType::PlugBitmapRenderVDepPlaneY:
    case AssetType::PlugBitmapRenderSolid:
    case AssetType::PlugBitmapRenderSub:
    case AssetType::PlugBitmapRenderOverlay:
    case AssetType::PlugBitmapRenderLightOcc:
        return AssetType::PlugBitmapRender;
    case AssetType::PlugTreeVisualMip:
    case AssetType::PlugTreeLight:
        return AssetType::PlugTree;
    case AssetType::PlugSound:
        return AssetType::PlugAudio;
    case AssetType::PlugVisualIndexedTriangles:
        return AssetType::PlugVisualIndexed;
    case AssetType::PlugFileImg:
    case AssetType::PlugFileText:
    case AssetType::PlugFileZip:
        return AssetType::PlugFile;
    case AssetType::PlugFileGPU:
        return AssetType::PlugFileText;
    case AssetType::PlugShaderApply:
        return AssetType::PlugShaderGeneric;
    case AssetType::PlugVisual3D:
        return AssetType::PlugVisual;
    case AssetType::PlugFileGen:
    case AssetType::PlugFileVideo:
    case AssetType::PlugFileTga:
    case AssetType::PlugFileDds:
        return AssetType::PlugFileImg;
    case AssetType::PlugFileBink:
        return AssetType::PlugFileVideo;
    case AssetType::PlugSoundVideo:
        return AssetType::PlugSound;
    case AssetType::PlugShaderSprite:
        return AssetType::PlugShaderApply;
    case AssetType::PlugVisualIndexed:
        return AssetType::PlugVisual3D;
    case AssetType::PlugFileVHlsl:
        return AssetType::PlugFileGPUV;
    case AssetType::PlugFilePHlsl:
    case AssetType::PlugFilePsh:
        return AssetType::PlugFileGPUP;
    case AssetType::PlugFileGPUV:
    case AssetType::PlugFileGPUP:
        return AssetType::PlugFileGPU;
    case AssetType::PlugModel:
    case AssetType::PlugTreeGenSolid:
        return AssetType::PlugTreeGenerator;
    case AssetType::Scene3d:
        return AssetType::Scene;
    case AssetType::ScenePoc:
    case AssetType::SceneMobil:
        return AssetType::SceneObject;
    case AssetType::SceneLight:
    case AssetType::SceneSoundSource:
        return AssetType::ScenePoc;
    case AssetType::PlugBitmapRenderScene3d:
        return AssetType::PlugBitmapRenderCamera;
    case AssetType::SceneVehicleCarTuning:
        return AssetType::SceneVehicleTuning;
    case AssetType::SceneVehicleCar:
        return AssetType::SceneVehicle;
    case AssetType::SceneVehicle:
        return AssetType::SceneMobil;
    case AssetType::Unknown:
    case AssetType::MwNod:
        return AssetType::Unknown;
    }
    return AssetType::Unknown;
}

bool TypeMatches(AssetType candidate, AssetType accepted) {
    if (candidate == accepted) {
        return true;
    }
    for (candidate = ParentType(candidate); candidate != AssetType::Unknown;
         candidate = ParentType(candidate)) {
        if (candidate == accepted) {
            return true;
        }
    }
    return false;
}

bool LoadedNodeMatches(const CMwNod *node, AssetType accepted) {
    if (node == nullptr) {
        return false;
    }
    if (accepted == AssetType::PlugShader) {
        return dynamic_cast<const CPlugShader *>(node) != nullptr;
    }
    if (accepted == AssetType::PlugShaderPass) {
        return dynamic_cast<const CPlugShaderPass *>(node) != nullptr;
    }
    if (accepted == AssetType::PlugBitmapSampler) {
        return dynamic_cast<const CPlugBitmapSampler *>(node) != nullptr;
    }
    if (accepted == AssetType::PlugBitmapAddress) {
        return dynamic_cast<const CPlugBitmapAddress *>(node) != nullptr;
    }
    if (accepted == AssetType::PlugBitmapApply) {
        return dynamic_cast<const CPlugBitmapApply *>(node) != nullptr;
    }
    if (accepted == AssetType::GameCtnDecoration) {
        return dynamic_cast<const CGameCtnDecoration *>(node) != nullptr;
    }
    if (accepted == AssetType::GameCtnBlockInfo) {
        return dynamic_cast<const CGameCtnBlockInfo *>(node) != nullptr;
    }
    return false;
}

}  // namespace

AssetAudience::AssetAudience(AssetType acceptedType)
        : acceptedTypes_{acceptedType} {}

AssetAudience::AssetAudience(
        std::initializer_list<AssetType> acceptedTypes)
        : acceptedTypes_(acceptedTypes) {}

AssetAudience::AssetAudience(std::vector<AssetType> acceptedTypes)
        : acceptedTypes_(std::move(acceptedTypes)) {}

AssetAudience::AssetAudience(
        bool acceptsAny,
        std::vector<AssetType> acceptedTypes)
        : acceptsAny_(acceptsAny),
          acceptedTypes_(std::move(acceptedTypes)) {}

AssetAudience AssetAudience::Any(void) {
    return AssetAudience(true, {});
}

bool AssetAudience::Accepts(AssetType type) const {
    return acceptsAny_ || std::any_of(
            acceptedTypes_.begin(),
            acceptedTypes_.end(),
            [type](AssetType accepted) {
                return TypeMatches(type, accepted);
            });
}

bool AssetAudience::Accepts(CSystemFid &fid) const {
    if (acceptsAny_) {
        return true;
    }
    const CMwNod *node = fid.LoadedNode();
    if (std::any_of(
                acceptedTypes_.begin(),
                acceptedTypes_.end(),
                [node](AssetType accepted) {
                    return LoadedNodeMatches(node, accepted);
                })) {
        return true;
    }
    return Accepts(fid.GetAssetType());
}

bool AssetAudience::Overlaps(const AssetAudience &other) const {
    if (acceptsAny_) {
        return other.acceptsAny_ || !other.acceptedTypes_.empty();
    }
    if (other.acceptsAny_) {
        return !acceptedTypes_.empty();
    }
    for (AssetType left : acceptedTypes_) {
        for (AssetType right : other.acceptedTypes_) {
            if (TypeMatches(left, right) || TypeMatches(right, left)) {
                return true;
            }
        }
    }
    return false;
}

bool AssetAudience::MatchesParameterTargets(const AssetAudience &targets) const {
    // DoesMatch(vector) treats an empty target list as an unfiltered query.
    return acceptsAny_ || targets.acceptsAny_ || targets.acceptedTypes_.empty() ||
           std::any_of(targets.acceptedTypes_.begin(), targets.acceptedTypes_.end(),
                       [this](AssetType target) { return Accepts(target); });
}

bool AssetAudience::IsAny(void) const {
    return acceptsAny_;
}

bool AssetAudience::IsExactly(AssetType type) const {
    return !acceptsAny_ && acceptedTypes_.size() == 1u &&
           acceptedTypes_.front() == type;
}

AssetAudience AnyAssetAudience(void) {
    return AssetAudience::Any();
}

AssetAudience ShaderParameterAudience(void) {
    return AssetAudience(AssetType::PlugShader);
}

AssetAudience ShaderAndPassParameterAudience(void) {
    return AssetAudience({
        AssetType::PlugShader,
        AssetType::PlugShaderPass,
    });
}

AssetAudience InterfaceLabelParameterAudience(void) {
    return AssetAudience({
        AssetType::PlugShader,
        AssetType::PlugShaderPass,
        AssetType::MwNod,
        AssetType::Scene3d,
    });
}

AssetAudience BitmapParameterAudience(void) {
    return AssetAudience({
        AssetType::PlugShader,
        AssetType::PlugBitmapSampler,
    });
}

AssetAudience ShaderFlagsParameterAudience(void) {
    return AssetAudience({
        AssetType::PlugShader,
        AssetType::PlugShaderPass,
        AssetType::PlugFileVHlsl,
    });
}

AssetAudience SceneEngineAudience(void) {
    return AssetAudience(AssetType::SceneEngine);
}

AssetAudience DecorationAudience(void) {
    return AssetAudience(AssetType::GameCtnDecoration);
}

AssetAudience BlockInfoAudience(void) {
    return AssetAudience(AssetType::GameCtnBlockInfo);
}
