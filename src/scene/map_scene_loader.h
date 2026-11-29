#ifndef FOREVERVIEWER_SCENE_MAP_SCENE_LOADER_H
#define FOREVERVIEWER_SCENE_MAP_SCENE_LOADER_H

// Loads a map's render scene from installed assets without the simulation:
// the same scene the physics sandbox builds for the map, nothing stepped.

#include <array>
#include <memory>
#include <string>
#include <vector>

#include <forevervalidator/experimental/physics_sandbox_types.h>

namespace forevervalidator::experimental {

struct MapSceneView {
    PhysicsSandboxRenderSceneHandle renderScene;
    std::string mapName;
    std::string mapAuthor;
    // The decoration's resolved mood (Day, Night, ...).
    std::string mapMood;
    MapEnvironment environment = MapEnvironment::Unknown;
    VehicleModel vehicle = VehicleModel::Unknown;
    std::vector<PhysicsSandboxCollisionTriangle> collisionTriangles;
    std::vector<PhysicsSandboxCheckpointTrigger> checkpointTriggers;
    // Wheel suspension offset of the car at rest (VehicleInitFromSolid
    // rests each wheel at its rest damper absorb).
    float wheelRestOffsetY = 0.0f;
    // Where the race puts the car (the first start line's spawn); none for
    // a scene without a start.
    bool hasStart = false;
    Vector3 startPosition{};
    // Quaternion x, y, z, w.
    std::array<float, 4> startRotation{{0.0f, 0.0f, 0.0f, 1.0f}};
};

// The state a renderer starts from for this scene: the car at rest at its
// start (the origin without one), as the sandbox reports it before racing.
PhysicsSandboxStateView RestingStateView(const MapSceneView &scene);

class MapSceneLoader {
public:
    MapSceneLoader(MapSceneLoader &&) noexcept;
    MapSceneLoader &operator=(MapSceneLoader &&) noexcept;
    ~MapSceneLoader();

    // Presentation options apply as in the sandbox (game data, water
    // reflection, fixed advertising, vehicle and ghost visuals); simulation
    // options are ignored. Packs stay cached across loads.
    static PhysicsSandboxResult<MapSceneLoader> Create(
            AssetSource source, const PhysicsSandboxOptions &options) noexcept;

    // A Challenge.Gbx, or a replay with its map.
    PhysicsSandboxResult<MapSceneView> LoadMap(
            ByteView bytes, const ReplayIdentity &identity) noexcept;
    PhysicsSandboxResult<MapSceneView> LoadAuthored(
            const PhysicsSandboxAuthoredScene &scene) noexcept;

private:
    struct Impl;
    explicit MapSceneLoader(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace forevervalidator::experimental

#endif
