#pragma once

// The player's car as its visual tree moves: the pose of each animated part
// (body, wheels, guards, arms, pilot head) away from its rest transform, as
// CSceneVehicleCar::VisualUpdateAsync's visual handlers set it.

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <glm/glm.hpp>

#include <cstdint>

namespace foreverviewer {

// The body's turbo shake: a small random X rotation while turbo is active
// (0 otherwise), drawn from the MSVCRT rand() recurrence in `randomState`,
// which it advances.
float VehicleTurboBodyPitch(const forevervalidator::experimental::PhysicsSandboxStateView &effectsState,
                            std::uint32_t &randomState);

// A visual handler's target transform at `pose`: its local rest transform
// animated by the wheel, body or head it follows.
glm::mat4 VehicleTargetTransform(const forevervalidator::experimental::PhysicsSandboxStateView &pose,
                                 forevervalidator::experimental::PhysicsSandboxVehicleVisualTarget target,
                                 std::uint32_t wheelIndex,
                                 const forevervalidator::experimental::PhysicsSandboxTransform &localRestTransform,
                                 bool followsSurfaceRotation, bool absoluteTransform, float bodyPitch);

// An arm endpoint's transform at `pose`: its rest transform moved with the
// target its driver follows.
glm::mat4 VehicleEndpointTransform(const forevervalidator::experimental::PhysicsSandboxStateView &pose,
                                   const forevervalidator::experimental::PhysicsSandboxTransform &endpointRest,
                                   const forevervalidator::experimental::PhysicsSandboxVehicleVisualDriver &driver,
                                   float bodyPitch);

// A part of the car's tree at `pose`: its world `model` at rest, animated
// (arm or handler target) and placed at the car's position.
glm::mat4 VehiclePartModel(const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                           const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
                           const forevervalidator::experimental::PhysicsSandboxStateView &pose,
                           float bodyPitch, glm::mat4 model);

}  // namespace foreverviewer
