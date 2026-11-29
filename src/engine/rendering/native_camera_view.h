#pragma once

#include "engine/core/native_float.h"

#include <array>

namespace NativeCameraView {

using Pose = std::array<float, 12>;
using Matrix = std::array<float, 16>;

// CHmsCamera::ForceLocation/Run use GmIso4::SetInverse (008e2570),
// not a general matrix inverse or an orthonormalized quaternion round trip.
inline Pose Inverse(const Pose &pose) {
    using namespace NativeFloat;
    Pose result{{pose[0], pose[3], pose[6],
                 pose[1], pose[4], pose[7],
                 pose[2], pose[5], pose[8], 0.0f, 0.0f, 0.0f}};
    const double x = -static_cast<double>(pose[9]);
    const double y = -static_cast<double>(pose[10]);
    const double z = -static_cast<double>(pose[11]);
    // GmVec3::Mult(GmMat3), 0045bce0: PC24 operations and final stores.
    result[9] = static_cast<float>(Add(Add(
            Multiply(result[1], y), Multiply(result[0], x)), Multiply(result[2], z)));
    result[10] = static_cast<float>(Add(Add(
            Multiply(result[3], x), Multiply(result[4], y)), Multiply(result[5], z)));
    result[11] = static_cast<float>(Add(Add(
            Multiply(result[6], x), Multiply(result[7], y)), Multiply(result[8], z)));
    return result;
}

// ComputeDriverViewMatrix (0095ab40) expands the inverse pose, then
// transposes it for D3D. Its stored bytes also form an OpenGL column-major
// matrix before the existing +Z-to--Z camera-space reflection.
inline Matrix DriverMatrix(const Pose &view) {
    return {{view[0], view[3], view[6], 0.0f,
             view[1], view[4], view[7], 0.0f,
             view[2], view[5], view[8], 0.0f,
             view[9], view[10], view[11], 1.0f}};
}

} // namespace NativeCameraView
