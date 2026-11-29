#pragma once

#include "engine/resources/asset_type.h"
#include "engine/core/engine_types.h"

namespace TmnfFormat {

struct AssetTypeArchiveCodec {
    static AssetType Decode(u32 classId) {
        switch (classId) {
        case 0x01001000u: return AssetType::MwNod;
        case 0x03031000u: return AssetType::GameSkin;
        case 0x0301a000u: return AssetType::GameCtnCollector;
        case 0x0301b000u: return AssetType::GameCtnCollectorList;
        case 0x03033000u: return AssetType::GameCtnCollection;
        case 0x03036000u: return AssetType::GameCtnBlockUnitInfo;
        case 0x03038000u: return AssetType::GameCtnDecoration;
        case 0x0303c000u: return AssetType::GameCtnDecorationTerrainModifier;
        case 0x0304e000u: return AssetType::GameCtnBlockInfo;
        case 0x0304f000u: return AssetType::GameCtnBlockInfoFlat;
        case 0x03050000u: return AssetType::GameCtnBlockInfoFrontier;
        case 0x03051000u: return AssetType::GameCtnBlockInfoClassic;
        case 0x03052000u: return AssetType::GameCtnBlockInfoRoad;
        case 0x03053000u: return AssetType::GameCtnBlockInfoClip;
        case 0x03054000u: return AssetType::GameCtnBlockInfoSlope;
        case 0x03055000u: return AssetType::GameCtnBlockInfoPylon;
        case 0x03056000u: return AssetType::GameCtnBlockInfoRectAsym;
        case 0x03057000u: return AssetType::GameCtnBlock;
        case 0x03058000u: return AssetType::GameCtnBlockUnit;
        case 0x03059000u: return AssetType::GameCtnBlockSkin;
        case 0x0305a000u: return AssetType::GameCtnPylonColumn;
        case 0x0305c000u: return AssetType::GameCtnZone;
        case 0x0305d000u: return AssetType::GameCtnZoneFlat;
        case 0x0305e000u: return AssetType::GameCtnZoneFrontier;
        case 0x0305f000u: return AssetType::GameCtnZoneTest;
        case 0x03092000u: return AssetType::GameCtnGhost;
        case 0x03093000u: return AssetType::GameCtnReplayRecord;
        case 0x04001000u: return AssetType::GxLight;
        case 0x04005000u: return AssetType::GxLightAmbient;
        case 0x04007000u: return AssetType::GxLightDirectional;
        case 0x05002000u: return AssetType::FuncKeys;
        case 0x0500b000u: return AssetType::FuncPlug;
        case 0x05010000u: return AssetType::Func;
        case 0x05011000u: return AssetType::FuncShader;
        case 0x05014000u: return AssetType::FuncShaders;
        case 0x05015000u: return AssetType::FuncShaderLayerUV;
        case 0x0501a000u: return AssetType::FuncKeysReal;
        case 0x0501c000u: return AssetType::FuncTree;
        case 0x05030000u: return AssetType::FuncKeysNatural;
        case 0x05031000u: return AssetType::FuncTreeSubVisualSequence;
        case 0x06003000u: return AssetType::HmsItem;
        case 0x06004000u: return AssetType::HmsZone;
        case 0x06005000u: return AssetType::HmsZoneDynamic;
        case 0x06007000u: return AssetType::HmsPoc;
        case 0x06008000u: return AssetType::HmsZoneElem;
        case 0x0600b000u: return AssetType::HmsPocEmitter;
        case 0x0600c000u: return AssetType::HmsLight;
        case 0x0600d000u: return AssetType::HmsSoundSource;
        case 0x08001000u: return AssetType::Motion;
        case 0x08029000u: return AssetType::MotionCmdBase;
        case 0x0802b000u: return AssetType::MotionShader;
        case 0x08034000u: return AssetType::MotionPlayer;
        case 0x08055000u: return AssetType::MotionDayTime;
        case 0x09001000u: return AssetType::PlugAudio;
        case 0x09002000u: return AssetType::PlugShader;
        case 0x09004000u: return AssetType::PlugShaderGeneric;
        case 0x09005000u: return AssetType::PlugSolid;
        case 0x09006000u: return AssetType::PlugVisual;
        case 0x0900b000u: return AssetType::PlugBitmapRenderShadow;
        case 0x0900c000u: return AssetType::PlugSurface;
        case 0x0900f000u: return AssetType::PlugSurfaceGeom;
        case 0x09011000u: return AssetType::PlugBitmap;
        case 0x09015000u: return AssetType::PlugTreeVisualMip;
        case 0x0901a000u: return AssetType::PlugSound;
        case 0x0901e000u: return AssetType::PlugVisualIndexedTriangles;
        case 0x09020000u: return AssetType::PlugFile;
        case 0x09021000u: return AssetType::PlugBitmapRenderLightFromMap;
        case 0x09025000u: return AssetType::PlugFileImg;
        case 0x09023000u: return AssetType::PlugFileTga;
        case 0x09024000u: return AssetType::PlugFileDds;
        case 0x09026000u: return AssetType::PlugShaderApply;
        case 0x0902b000u: return AssetType::Plug;
        case 0x0902c000u: return AssetType::PlugVisual3D;
        case 0x0902f000u: return AssetType::PlugFileGen;
        case 0x0903a000u: return AssetType::PlugMaterialCustom;
        case 0x09040000u: return AssetType::PlugFileGPU;
        case 0x09041000u: return AssetType::PlugFileText;
        case 0x09045000u: return AssetType::PlugFilePsh;
        case 0x0904f000u: return AssetType::PlugTree;
        case 0x09051000u: return AssetType::PlugTreeGenerator;
        case 0x09056000u: return AssetType::PlugVertexStream;
        case 0x09057000u: return AssetType::PlugIndexBuffer;
        case 0x09058000u: return AssetType::PlugBitmapRenderHemisphere;
        case 0x0905b000u: return AssetType::PlugBitmapRenderPortal;
        case 0x0905c000u: return AssetType::PlugBitmapRenderPlaneR;
        case 0x0905f000u: return AssetType::PlugFileBink;
        case 0x09060000u: return AssetType::PlugFileVideo;
        case 0x09062000u: return AssetType::PlugTreeLight;
        case 0x09065000u: return AssetType::PlugSoundVideo;
        case 0x09067000u: return AssetType::PlugShaderPass;
        case 0x09068000u: return AssetType::PlugShaderSprite;
        case 0x0906a000u: return AssetType::PlugVisualIndexed;
        case 0x09074000u: return AssetType::PlugFileVHlsl;
        case 0x09075000u: return AssetType::PlugFileGPUV;
        case 0x09076000u: return AssetType::PlugFileGPUP;
        case 0x09077000u: return AssetType::PlugFilePHlsl;
        case 0x09079000u: return AssetType::PlugMaterial;
        case 0x0907e000u: return AssetType::PlugBitmapSampler;
        case 0x09047000u: return AssetType::PlugBitmapAddress;
        case 0x09012000u: return AssetType::PlugBitmapApply;
        case 0x09080000u: return AssetType::PlugBitmapShader;
        case 0x09084000u: return AssetType::PlugFileZip;
        case 0x09086000u: return AssetType::PlugBitmapRender;
        case 0x09087000u: return AssetType::PlugBitmapRenderWater;
        case 0x09088000u: return AssetType::PlugBitmapRenderCubeMap;
        case 0x09089000u: return AssetType::PlugBitmapRenderCamera;
        case 0x0908a000u: return AssetType::PlugBitmapRenderVDepPlaneY;
        case 0x09090000u: return AssetType::PlugBitmapRenderSolid;
        case 0x09091000u: return AssetType::PlugBitmapRenderSub;
        case 0x09092000u: return AssetType::PlugModel;
        case 0x0909a000u: return AssetType::PlugTreeGenSolid;
        case 0x0909e000u: return AssetType::PlugBitmapRenderOverlay;
        case 0x0909f000u: return AssetType::PlugBitmapRenderLightOcc;
        case 0x090a2000u: return AssetType::PlugDecoratorTree;
        case 0x090a3000u: return AssetType::PlugDecoratorSolid;
        case 0x0a000000u: return AssetType::SceneEngine;
        case 0x0a001000u: return AssetType::Scene;
        case 0x0a003000u: return AssetType::Scene3d;
        case 0x0a004000u: return AssetType::SceneSector;
        case 0x0a005000u: return AssetType::SceneObject;
        case 0x0a009000u: return AssetType::ScenePoc;
        case 0x0a00b000u: return AssetType::SceneLight;
        case 0x0a00e000u: return AssetType::SceneSoundSource;
        case 0x0a011000u: return AssetType::SceneMobil;
        case 0x0a014000u: return AssetType::SceneObjectLink;
        case 0x0a01d000u: return AssetType::PlugBitmapRenderScene3d;
        case 0x0a029000u: return AssetType::SceneVehicleCarTuning;
        case 0x0a02b000u: return AssetType::SceneVehicleCar;
        case 0x0a02e000u: return AssetType::SceneVehicleTuning;
        case 0x0a030000u: return AssetType::SceneVehicleTunings;
        case 0x0a033000u: return AssetType::SceneVehicleEnvironment;
        case 0x0a060000u: return AssetType::SceneVehicle;
        default: return AssetType::Unknown;
        }
    }
};

}  // namespace TmnfFormat
