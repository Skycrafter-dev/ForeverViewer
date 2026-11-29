#pragma once

#include "engine/rendering/native_visual_transform.h"

#include <glm/glm.hpp>

namespace foreverviewer {

struct NativeWaterEyeContext {
    glm::vec3 eyeInVisual;
    glm::mat3 visualToWorld;
};

inline bool NativeWaterUsesVertexEye(int materialMode, int visualCoordinates) {
    return (materialMode == 20 || materialMode == 30 || materialMode == 33) &&
            visualCoordinates >= 1 && visualCoordinates <= 3;
}

inline NativeWaterEyeContext MakeNativeWaterEyeContext(
        const NativeVisualTransform::Pose &world, const glm::vec3 &eye) {
    using namespace NativeFloat;
    NativeWaterEyeContext result;
    for (std::size_t row = 0; row < 3; ++row) {
        // LoadContext's NUScaleSetInverse (008e2640) transposes and scales
        // each row, then stores the transformed negative translation.
        const float x = world[row], y = world[3 + row], z = world[6 + row];
        const float squared = static_cast<float>(Add(Add(
                Multiply(y, y), Multiply(x, x)), Multiply(z, z)));
        const float scale = static_cast<float>(Divide(1.0, squared));
        const float ix = static_cast<float>(Multiply(x, scale));
        const float iy = static_cast<float>(Multiply(y, scale));
        const float iz = static_cast<float>(Multiply(z, scale));
        const auto product = [&](float px, float py, float pz) {
            return Add(row == 0
                    ? Add(Multiply(iy, py), Multiply(ix, px))
                    : Add(Multiply(ix, px), Multiply(iy, py)), Multiply(iz, pz));
        };
        const float translation = static_cast<float>(product(
                -world[9], -world[10], -world[11]));
        // GPU_LoadCstFloats case 35 uses SetMult (0045bba0). Subtracting
        // world translation from the eye first changes its rounding path.
        result.eyeInVisual[row] = static_cast<float>(Add(
                product(eye.x, eye.y, eye.z), translation));
        for (std::size_t column = 0; column < 3; ++column)
            result.visualToWorld[column][row] = world[row * 3 + column];
    }
    return result;
}

} // namespace foreverviewer
