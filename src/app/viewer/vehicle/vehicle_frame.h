#pragma once

// The player's car this frame, as the passes around it read it: its
// transforms (the drawn state, the effects' state and the flares' state),
// the boxes of its parts (visual, effects, collision corpus, directional
// shadow) in car space, and where its lights and hemisphere probe sit.

#include "app/viewer/frame/instance_poses.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace foreverviewer {

struct VehicleFrame {
    // Car to world at the drawn state, and back.
    glm::mat4 toWorld{1.0f};
    glm::mat4 worldToLocal{1.0f};
    // Car to world at the state the effects (particles, marks) draw from,
    // and at the flares' state.
    glm::mat4 effectToWorld{1.0f};
    glm::mat4 flareToWorld{1.0f};
    // Whether the car has visual parts drawn at the active level of
    // detail, and their box at the effects' state, in car and world space.
    bool hasBounds = false;
    glm::vec3 effectLocalBoundsMin{0.0f}, effectLocalBoundsMax{0.0f};
    glm::vec3 effectWorldBoundsMin{0.0f}, effectWorldBoundsMax{0.0f};
    // The collision corpus's box (wheels at their suspension offsets).
    bool hasCollisionBounds = false;
    glm::vec3 collisionBoundsMin{0.0f}, collisionBoundsMax{0.0f};
    // The corpus at rest, which the directional shadow frames.
    bool hasDirectionalShadowBounds = false;
    glm::vec3 directionalShadowBoundsMin{0.0f}, directionalShadowBoundsMax{0.0f};
    // The LightFromMap camera's box in car space (ComputeCamera_DovObjectY).
    glm::vec3 lightFromMapLocalCenter{0.0f}, lightFromMapLocalHalf{0.0f};
    // The box local lights test, its center in the world, and where the
    // hemisphere lighting probe sits.
    glm::vec3 lightLocalHalf{0.0f};
    glm::vec3 lightPosition{0.0f};
    // The light box's center in the car's frame, and in the world for the
    // ghost car (posed: its own pose's, else the car's).
    glm::vec3 lightLocalCenter{0.0f};
    // The hemisphere's corpus center in the car's frame (hemiPosition's).
    glm::vec3 hemiLocalCenter{0.0f};
    glm::vec3 ghostLightPosition{0.0f};
    glm::vec3 hemiPosition{0.0f};
};

// The car of `state` (with its parts posed by `poses`), the effects drawn
// at `effectsState` and the flares at `flareCar` (the effects' car when
// null). `vehicleInstances` are the scene's car parts; those of
// `activeVehicleLod` bound it. printBounds prints the boxes.
VehicleFrame MakeVehicleFrame(const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
                              const std::vector<std::uint32_t> &vehicleInstances, std::uint32_t activeVehicleLod,
                              const forevervalidator::experimental::PhysicsSandboxStateView &state,
                              const forevervalidator::experimental::PhysicsSandboxStateView &effectsState,
                              const forevervalidator::experimental::PhysicsSandboxCarState *flareCar,
                              const InstancePoses &poses, bool printBounds);

}  // namespace foreverviewer
