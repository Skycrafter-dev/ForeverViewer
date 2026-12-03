#pragma once

// Where each scene instance is this frame.
//
// Most instances stay at their scene transform. The player's car and its
// parts follow the car's pose (vehicle_visual_rig.h), the ghost car its
// sampled pose, clouds drift with the weather around the camera, and
// CFuncTree animations turn their trees on the scene adapter clock.

#include "app/viewer/native_cloud_motion.h"
#include "app/viewer/native_func_tree.h"
#include "app/viewer/native_visual_projection.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/vehicle/vehicle_visual_rig.h"
#include "engine/rendering/native_visual_transform.h"
#include "format/config/cloud_function_gbx_reader.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace foreverviewer {

// The ghost car's pose this frame, when there is one.
struct GhostCarPose {
    bool present = false;
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
};

// The clouds' field this frame: where the weather has moved them, relative
// to the camera they wrap around.
struct CloudField {
    const forevervalidator::config::CloudFunction *function = nullptr;
    float travel = 0.0f;
    glm::vec3 cameraPosition{0.0f};
    float farDistance = 0.0f;
    // Per scene instance, its slot in `poses` (NoSlot: not a cloud of the
    // scene's list), and the slots' local poses made for this frame.
    const std::vector<std::uint32_t> *slots = nullptr;
    const std::vector<NativeVisualTransform::Pose> *poses = nullptr;
    static constexpr std::uint32_t NoSlot = 0xffffffffu;
};

class InstancePoses {
public:
    using Instance = forevervalidator::experimental::PhysicsSandboxRenderInstance;
    using StateView = forevervalidator::experimental::PhysicsSandboxStateView;

    InstancePoses(const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
                  const StateView &state, float vehicleBodyPitch,
                  std::uint32_t adapterTimeMs, GhostCarPose ghost, CloudField clouds);

    // The instance's world model with the car at this frame's state.
    glm::mat4 Model(const Instance &instance) const { return ModelForState(instance, state_); }
    // The instance's world model with the car at `pose` (an earlier or
    // later state the effects draw from).
    glm::mat4 ModelForState(const Instance &instance, const StateView &pose) const;
    // The model-view pose of the instance with world `model` seen from
    // `camera` (clouds compose theirs from their grid root).
    NativeVisualTransform::Pose ModelView(const Instance &instance, const glm::mat4 &model,
                                          const NativeVisualTransform::Pose &camera) const;
    const GhostCarPose &Ghost() const { return ghost_; }
    // An instance's position: its world translation, a vehicle part's
    // moved with its car (the ghost's when it has a pose).
    glm::vec3 Position(const Instance &instance) const;
    // A cloud's local pose (its slot's, computed when it has none).
    NativeVisualTransform::Pose CloudLocalPose(const Instance &instance) const;
    // A cloud's local pose computed now (fills the slots, in parallel).
    NativeVisualTransform::Pose ComputeCloudLocalPose(const Instance &instance) const;

private:
    const forevervalidator::experimental::PhysicsSandboxRenderScene &scene_;
    const StateView &state_;
    float vehicleBodyPitch_;
    std::uint32_t adapterTimeMs_;
    GhostCarPose ghost_;
    CloudField clouds_;
};

inline glm::mat4 InstancePoses::ModelForState(const Instance &instance, const StateView &pose) const {
    glm::mat4 model = ToMatrix(instance.worldTransform);
    if (instance.dynamicVehicle && instance.dynamicVehicleIndex == 1u && ghost_.present) {
        model = glm::translate(glm::mat4(1.0f), ghost_.position) *
                glm::mat4_cast(ghost_.rotation) * model;
    } else if (instance.dynamicVehicle) {
        model = VehiclePartModel(instance, scene_, pose, vehicleBodyPitch_, model);
    } else if (instance.dynamicCloud) {
        if (instance.meshIndex < scene_.meshes.size()) {
            const auto root = NativeCloudMotion::GridRoot(instance.cloudRootIndex);
            const auto world = NativeCloudMotion::World(root, CloudLocalPose(instance));
            model = glm::mat4(1.0f);
            for (std::size_t row = 0; row < 3; ++row) {
                for (std::size_t column = 0; column < 3; ++column) {
                    model[column][row] = world[row * 3 + column];
                }
                model[3][row] = world[9 + row];
            }
        }
    }
    // A CFuncTree's pose this frame relative to rest: parent * local(t) *
    // local(rest)^-1 * parent^-1, on the CFuncPlug clock.
    if (instance.funcTreeAnimation) model = NativeFuncTreeDelta(*instance.funcTreeAnimation, adapterTimeMs_) * model;
    return model;
}

inline NativeVisualTransform::Pose InstancePoses::CloudLocalPose(const Instance &instance) const {
    const auto index = static_cast<std::size_t>(&instance - scene_.instances.data());
    const std::vector<std::uint32_t> &slots = *clouds_.slots;
    const std::uint32_t slot = index < slots.size() ? slots[index] : CloudField::NoSlot;
    return slot != CloudField::NoSlot ? (*clouds_.poses)[slot] : ComputeCloudLocalPose(instance);
}

inline glm::vec3 InstancePoses::Position(const Instance &instance) const {
    glm::vec3 result(instance.worldTransform.translation.x, instance.worldTransform.translation.y,
                     instance.worldTransform.translation.z);
    if (instance.dynamicVehicle) {
        result += instance.dynamicVehicleIndex == 1u && ghost_.present
                ? ghost_.position
                : glm::vec3(state_.car.position.x, state_.car.position.y, state_.car.position.z);
    }
    return result;
}

}  // namespace foreverviewer
