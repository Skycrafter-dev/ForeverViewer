#pragma once

#include "engine/camera/race_camera_internal.h"
#include "engine/rendering/native_camera_view.h"

#include <array>
#include <cassert>
#include <optional>

namespace foreverviewer {

// Viewer-only transport: retain the public quaternion API for existing
// callers, without discarding the native controller's matrix on the way
// to CHmsCamera::ForceLocation/Run-equivalent rendering.
struct RenderCameraOutput : forevervalidator::camera::RaceCameraOutput {
    std::optional<std::array<float, 9>> nativeBasis;

    RenderCameraOutput() = default;
    RenderCameraOutput(const forevervalidator::camera::RaceCameraOutput &value)
        : forevervalidator::camera::RaceCameraOutput(value) {}
};

inline RenderCameraOutput NativeRenderCameraOutput(
        const forevervalidator::camera::detail::CameraFrame &frame) {
    RenderCameraOutput result(forevervalidator::camera::detail::ToPublic(frame));
    const auto &r = frame.transform.rotation;
    result.nativeBasis = {{r.basisX.x, r.basisX.y, r.basisX.z,
                           r.basisY.x, r.basisY.y, r.basisY.z,
                           r.basisZ.x, r.basisZ.y, r.basisZ.z}};
    return result;
}

inline NativeCameraView::Pose NativeRenderCameraPose(const RenderCameraOutput &camera) {
    assert(camera.nativeBasis.has_value());
    const auto &r = *camera.nativeBasis;
    const auto &p = camera.transform.position;
    return {{r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], p.x, p.y, p.z}};
}

} // namespace foreverviewer
