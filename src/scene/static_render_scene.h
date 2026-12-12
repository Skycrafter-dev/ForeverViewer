#ifndef FOREVERVIEWER_SCENE_STATIC_RENDER_SCENE_H
#define FOREVERVIEWER_SCENE_STATIC_RENDER_SCENE_H

// Render scenes from a map's static scene models, vehicle visuals and
// clouds, plus the plain geometry read from the same models (collision
// triangles, checkpoint triggers). No simulation state is involved.

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <forevervalidator/experimental/physics_sandbox_types.h>
#include "engine/core/gm_types.h"
#include "engine/game/replay_vehicle_collision_definition.h"
#include "engine/physics/dynamics/hms_item.h"
#include "engine/game/replay_vehicle_source_definition.h"
#include "engine/resources/static_solid_asset.h"
#include "engine/scene/static_scene_model.h"

struct ReplayStaticCollisionTriangle {
    GmVec3 a{};
    GmVec3 b{};
    GmVec3 c{};
};

// A checkpoint's or the finish's trigger as placed on the track: the world
// box around its collision surfaces.
struct ReplayCheckpointTrigger {
    GmVec3 min{};
    GmVec3 max{};
    std::string blockName;
    std::uint64_t placement = 0u;
};

// What CHmsItem::ApplyBlockMobilDefaults gives an item without corpuses,
// without building one (an item belongs to the physics).
CHmsItem::Properties BlockMobilDefaultItemProperties();

bool BuildCheckpointTriggers(const StaticSceneModelCollection &models,
                             std::vector<ReplayCheckpointTrigger> &triggers);
bool BuildStaticCollisionTriangles(
        const StaticSceneModelCollection &models,
        std::vector<ReplayStaticCollisionTriangle> &triangles);
// One model's collision triangles in the world.
void AppendModelCollisionTriangles(
        const StaticSceneModel &model,
        std::vector<ReplayStaticCollisionTriangle> &triangles);

// Reads a loose GameData file by its game path ("Vehicles\\Media\\...");
// false when it is absent. Empty: no loose files.
using GameDataReader = std::function<bool(std::string_view gamePath,
                                          std::vector<std::uint8_t> *bytes)>;
// Loose files from a GameData folder on disk; empty `directory`: none.
GameDataReader GameDataFolderReader(std::string directory);

forevervalidator::experimental::PhysicsSandboxRenderSceneHandle
BuildStaticRenderScene(
        const StaticSceneModelCollection &models,
        const GameDataReader &readGameData,
        const GmNat3 &mapSize,
        float squareSize,
        float squareHeight,
        bool collectionGeometryWaterPlanes,
        std::uint32_t collectionPrelightMode,
        std::uint32_t collectionShadowReceiverMode,
        const std::array<float, 2> &collectionPrelightRange,
        bool materialMoodIsNight);

// The scene with the map's underground probe.
forevervalidator::experimental::PhysicsSandboxRenderSceneHandle
AttachUndergroundProbe(
        forevervalidator::experimental::PhysicsSandboxRenderSceneHandle source,
        forevervalidator::experimental::PhysicsSandboxUndergroundProbe probe);

std::vector<forevervalidator::experimental::PhysicsSandboxVehicleCorpusShape>
BuildVehicleCorpusShapes(const VehicleCollisionModelDefinition &definition);

class CPlugMaterial;

// Appends extend the scene in place when the caller holds its only
// reference; a shared scene is copied first.
forevervalidator::experimental::PhysicsSandboxRenderSceneHandle
AppendVehicleRenderScene(
        forevervalidator::experimental::PhysicsSandboxRenderSceneHandle source,
        const StaticSolidPrototype &prototype,
        const GmBoxAligned &collisionBounds,
        const std::vector<
                forevervalidator::experimental::PhysicsSandboxVehicleCorpusShape>
                &corpusShapes,
        const std::vector<VehicleVisualVehicleDefinition> &vehicleVisuals,
        const std::vector<VehicleParticleMaterialGroupDefinition>
                &particleMaterialGroups,
        const std::vector<VehicleParticleEmitterDefinition> &particleEmitters,
        const std::vector<VehicleParticleModelAssetDefinition> &particleModels,
        const GameDataReader &readGameData,
        std::uint32_t vehicleIndex,
        bool materialMoodIsNight,
        const std::vector<std::string> &openAirMaterialPaths = {},
        const std::vector<std::shared_ptr<CPlugMaterial>> &undergroundMaterials = {});

forevervalidator::experimental::PhysicsSandboxRenderSceneHandle
AppendCloudRenderScene(
        forevervalidator::experimental::PhysicsSandboxRenderSceneHandle source,
        const std::vector<StaticSolidPrototype> &prototypes,
        const GameDataReader &readGameData,
        bool materialMoodIsNight);

void ClassifyPhysicsSandboxRenderLayers(
        forevervalidator::experimental::PhysicsSandboxRenderScene &scene);

#endif
