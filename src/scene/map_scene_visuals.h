#ifndef FOREVERVIEWER_SCENE_MAP_SCENE_VISUALS_H
#define FOREVERVIEWER_SCENE_MAP_SCENE_VISUALS_H

// The presentation parts of a map scene: static scene options (water
// reflection, fixed advertising) and the vehicle and ghost visuals.

#include <optional>

#include <forevervalidator/experimental/physics_sandbox_types.h>
#include "engine/scene/static_scene_build_options.h"
#include "scene/map_scene_preload.h"
#include "scene/scene_assets.h"

namespace forevervalidator::experimental {

// Static scene options shared by replay and caller-authored scenes.
std::optional<PhysicsSandboxError> PrepareSandboxSceneOptions(
        ValidationState &validationState,
        const PhysicsSandboxOptions &options,
        const ReplayIdentity &identity,
        StaticSceneBuildOptions &sceneOptions);

// Installs the presentation vehicle (and optional replay ghost) visuals.
std::optional<PhysicsSandboxError> InstallSandboxVehicleVisuals(
        const PhysicsSandboxOptions &options,
        const PreparedAssets &prepared,
        MapSceneSink &session);

// The map input of a caller-authored scene on its routed collection.
std::optional<PhysicsSandboxError> BuildAuthoredMapInput(
        const PhysicsSandboxAuthoredScene &authored,
        const ReplayAssetRoute &route,
        CGameCtnReplayMapInput *mapInput);

}  // namespace forevervalidator::experimental

#endif
