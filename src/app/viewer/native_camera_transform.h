#pragma once

#include "app/viewer/render_camera.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace foreverviewer {

inline glm::mat4 RenderCameraOpenGlView(const RenderCameraOutput &camera) {
    if (!camera.nativeBasis) {
        const auto &r = camera.transform.rotation;
        const auto &p = camera.transform.position;
        return glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, -1.0f)) *
                glm::mat4_cast(glm::quat(r.w, r.x, r.y, r.z)) *
                glm::translate(glm::mat4(1.0f), -glm::vec3(p.x, p.y, p.z));
    }
    const auto view = NativeCameraView::DriverMatrix(
            NativeCameraView::Inverse(NativeRenderCameraPose(camera)));
    glm::mat4 result(0.0f);
    for (std::size_t column = 0u; column < 4u; ++column) {
        for (std::size_t row = 0u; row < 4u; ++row) {
            const float value = view[column * 4u + row];
            result[column][row] = row == 2u ? -value : value;
        }
    }
    return result;
}

inline glm::mat4 RenderCameraOpenGlWorld(const RenderCameraOutput &camera) {
    if (!camera.nativeBasis) return glm::inverse(RenderCameraOpenGlView(camera));
    // The native camera stack retains the original pose alongside its
    // transpose-based inverse. A general inverse of that inverse changes it.
    const auto world = NativeCameraView::DriverMatrix(NativeRenderCameraPose(camera));
    glm::mat4 result(0.0f);
    for (std::size_t column = 0u; column < 4u; ++column) {
        for (std::size_t row = 0u; row < 4u; ++row) {
            const float value = world[column * 4u + row];
            result[column][row] = column == 2u ? -value : value;
        }
    }
    return result;
}

} // namespace foreverviewer
