#pragma once

#include "engine/rendering/native_camera_view.h"

#include <array>

namespace foreverviewer {

struct NativeWaterCamera {
    NativeCameraView::Pose world{}, view{};
};

// TexRender_Water_PlaneR (00991e30) copies the camera pose, reflects it
// with GmIso4::SymmetryPlane (008e2cf0), then calls SetInverse (008e2570).
// Keep the doubled plane distance's binary32 store before each subtraction.
inline NativeWaterCamera BuildNativeWaterCamera(NativeCameraView::Pose world,
        const std::array<float, 4> *reflectionPlane = nullptr) {
    using namespace NativeFloat;
    if (reflectionPlane) {
        const auto &plane = *reflectionPlane;
        for (std::size_t column = 0; column < 3; ++column) {
            // 008e2d28 adds X and Y before 008e2d37 adds Z; the
            // decompiler's displayed Z + X + Y expression reassociates it.
            const double distance = Add(Multiply(plane[2], world[6 + column]),
                    Add(Multiply(plane[0], world[column]), Multiply(world[3 + column], plane[1])));
            const float twice = static_cast<float>(Add(distance, distance));
            for (std::size_t row = 0; row < 3; ++row)
                world[row * 3 + column] = static_cast<float>(Add(world[row * 3 + column],
                        -Multiply(plane[row], twice)));
        }
        const double distance = Add(Add(Add(Multiply(world[9], plane[0]),
                Multiply(world[10], plane[1])), Multiply(world[11], plane[2])), plane[3]);
        const float twice = static_cast<float>(Add(distance, distance));
        for (std::size_t row = 0; row < 3; ++row)
            world[9 + row] = static_cast<float>(Add(world[9 + row], -Multiply(plane[row], twice)));
    }
    return {world, NativeCameraView::Inverse(world)};
}

inline NativeCameraView::Matrix NativeWaterCameraOpenGlWorld(const NativeWaterCamera &camera) {
    auto result = NativeCameraView::DriverMatrix(camera.world);
    for (std::size_t row = 0; row < 4; ++row) result[8 + row] = -result[8 + row];
    return result;
}

inline NativeCameraView::Matrix NativeWaterCameraOpenGlView(const NativeWaterCamera &camera) {
    auto result = NativeCameraView::DriverMatrix(camera.view);
    for (std::size_t column = 0; column < 4; ++column) result[column * 4 + 2] = -result[column * 4 + 2];
    return result;
}

} // namespace foreverviewer
