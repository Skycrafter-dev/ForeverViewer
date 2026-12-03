#include "app/viewer/frame/instance_poses.h"

#include "app/viewer/native_cloud_motion.h"
#include "app/viewer/native_func_tree.h"
#include "app/viewer/native_visual_projection.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/vehicle/vehicle_visual_rig.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>

namespace foreverviewer {

InstancePoses::InstancePoses(const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
                             const StateView &state, float vehicleBodyPitch,
                             std::uint32_t adapterTimeMs, GhostCarPose ghost, CloudField clouds)
    : scene_(scene), state_(state), vehicleBodyPitch_(vehicleBodyPitch),
      adapterTimeMs_(adapterTimeMs), ghost_(ghost), clouds_(clouds) {}

NativeVisualTransform::Pose InstancePoses::ComputeCloudLocalPose(const Instance &instance) const {
    const auto &mesh = scene_.meshes[instance.meshIndex];
    const auto root = NativeCloudMotion::GridRoot(instance.cloudRootIndex);
    auto local = NativeVisualWorldPose(ToMatrix(
            instance.cloudLocalTransform.value_or(instance.worldTransform)));
    const auto localCenter = mesh.boundsCenter.value_or(forevervalidator::Vector3{
            (mesh.boundsMin.x + mesh.boundsMax.x) * 0.5f,
            (mesh.boundsMin.y + mesh.boundsMax.y) * 0.5f,
            (mesh.boundsMin.z + mesh.boundsMax.z) * 0.5f});
    const glm::vec3 &camera = clouds_.cameraPosition;
    const auto translation = NativeCloudMotion::Translation(root,
            {localCenter.x, localCenter.y, localCenter.z},
            {camera.x, camera.y, camera.z}, clouds_.travel, *clouds_.function, clouds_.farDistance);
    std::copy(translation.begin(), translation.end(), local.begin() + 9);
    return local;
}


NativeVisualTransform::Pose InstancePoses::ModelView(const Instance &instance, const glm::mat4 &model,
                                                     const NativeVisualTransform::Pose &camera) const {
    if (instance.dynamicCloud && !instance.dynamicVehicle && instance.meshIndex < scene_.meshes.size()) {
        return NativeCloudMotion::ModelView(NativeCloudMotion::GridRoot(instance.cloudRootIndex),
                CloudLocalPose(instance), camera);
    }
    return NativeVisualTransform::Compose(NativeVisualWorldPose(model), camera);
}



}  // namespace foreverviewer
