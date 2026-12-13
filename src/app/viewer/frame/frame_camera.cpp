#include "app/viewer/frame/frame_camera.h"

#include "app/viewer/native_camera_projection.h"
#include "app/viewer/native_camera_transform.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>

namespace foreverviewer {

FrameCamera MakeFrameCamera(const RenderCameraOutput &camera, int width, int height) {
    FrameCamera result;
    result.position = glm::vec3(camera.transform.position.x,
                                camera.transform.position.y,
                                camera.transform.position.z);
    result.view = RenderCameraOpenGlView(camera);
    result.nearDistance = camera.lens.nearClipDistance > 0.0f
            ? camera.lens.nearClipDistance : 0.2f;
    result.farDistance = camera.lens.farClipDistance > result.nearDistance
            ? camera.lens.farClipDistance : NativeRaceCameraFarDistance;
    result.fieldOfViewDegrees = std::clamp(camera.lens.fieldOfViewDegrees,
                                           15.0f, 150.0f);
    result.frustum = NativeFrustumMath::Perspective(
            result.fieldOfViewDegrees, static_cast<float>(width) / height,
            result.nearDistance, result.farDistance);
    result.nativeProjection = NativeFrustumMath::Projection(false, result.frustum, true, 1u);
    result.projection = NativeCameraOpenGlProjection(result.nativeProjection);
    result.viewProjection = result.projection * result.view;
    result.cloudFarDistance = std::max(result.farDistance, NativeRaceCameraFarDistance);
    result.cloudFrustum = NativeFrustumMath::Perspective(
            result.fieldOfViewDegrees, static_cast<float>(width) / height,
            result.nearDistance, result.cloudFarDistance);
    result.cloudViewProjection = NativeCameraOpenGlProjection(
            NativeFrustumMath::Projection(false, result.cloudFrustum, true, 1u)) * result.view;
    const auto clipRow = [&](unsigned row) {
        return glm::vec4(result.viewProjection[0][row], result.viewProjection[1][row],
                         result.viewProjection[2][row], result.viewProjection[3][row]);
    };
    result.scenePlanes = {{clipRow(3u) + clipRow(0u), clipRow(3u) - clipRow(0u),
                           clipRow(3u) + clipRow(1u), clipRow(3u) - clipRow(1u),
                           clipRow(3u) + clipRow(2u), clipRow(3u) - clipRow(2u)}};
    for (glm::vec4 &plane : result.scenePlanes) plane /= glm::length(glm::vec3(plane));
    result.nativePose = NativeRenderCameraPose(camera);
    result.worldPlanes = NativeWorldFrustumPlanes(NativeWorldFrustum{false, result.frustum}, &result.nativePose);
    result.cameraToWorld = RenderCameraOpenGlWorld(camera);
    result.right = glm::normalize(glm::vec3(result.cameraToWorld[0]));
    result.up = glm::normalize(glm::vec3(result.cameraToWorld[1]));
    result.forward = glm::normalize(-glm::vec3(result.cameraToWorld[2]));
    return result;
}

VehicleCameraView MakeVehicleCameraView(
        const FrameCamera &scene, const forevervalidator::camera::RaceCameraOutput *vehicleCamera,
        int width, int height) {
    VehicleCameraView result;
    result.view = scene.view;
    result.projection = scene.projection;
    result.farDistance = scene.farDistance;
    result.nativeProjection = scene.nativeProjection;
    result.viewProjection = scene.viewProjection;
    result.position = scene.position;
    result.right = scene.right;
    result.up = scene.up;
    if (vehicleCamera == nullptr) return result;
    result.separate = true;
    const auto &rotation = vehicleCamera->transform.rotation;
    const glm::quat orientation(rotation.w, rotation.x, rotation.y, rotation.z);
    result.position = {vehicleCamera->transform.position.x,
                       vehicleCamera->transform.position.y,
                       vehicleCamera->transform.position.z};
    result.view = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, -1.0f)) *
            glm::mat4_cast(orientation) *
            glm::translate(glm::mat4(1.0f), -result.position);
    const float nearDistance = vehicleCamera->lens.nearClipDistance > 0.0f
            ? vehicleCamera->lens.nearClipDistance : 0.2f;
    const float farDistance = vehicleCamera->lens.farClipDistance > nearDistance
            ? vehicleCamera->lens.farClipDistance : 50000.0f;
    result.farDistance = farDistance;
    const float fieldOfView = std::clamp(vehicleCamera->lens.fieldOfViewDegrees, 15.0f, 150.0f);
    result.nativeProjection = NativeFrustumMath::Projection(false, NativeFrustumMath::Perspective(
            fieldOfView, static_cast<float>(width) / height, nearDistance, farDistance), true, 1u);
    result.projection = NativeCameraOpenGlProjection(result.nativeProjection);
    result.viewProjection = result.projection * result.view;
    const glm::mat4 cameraToWorld = glm::inverse(result.view);
    result.right = glm::normalize(glm::vec3(cameraToWorld[0]));
    result.up = glm::normalize(glm::vec3(cameraToWorld[1]));
    return result;
}

}  // namespace foreverviewer
