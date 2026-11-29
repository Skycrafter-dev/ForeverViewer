#pragma once

#include "engine/rendering/native_visual_transform.h"

#include <cmath>

namespace NativeShaderTransform {
using Pose = NativeVisualTransform::Pose;

// LoadContext's NUScaleSetInverse (008e2640), not a general matrix inverse.
// Translation is stored before SetMult transforms the eye, even with scales.
inline Pose Inverse(const Pose &world) {
    using namespace NativeFloat;
    Pose inverse{};
    for (std::size_t row = 0; row < 3; ++row) {
        const float x = world[row], y = world[3 + row], z = world[6 + row];
        const float squared = static_cast<float>(Add(Add(Multiply(y, y), Multiply(x, x)), Multiply(z, z)));
        const float scale = static_cast<float>(Divide(1.0, squared));
        const float ix = inverse[row * 3] = static_cast<float>(Multiply(x, scale));
        const float iy = inverse[row * 3 + 1] = static_cast<float>(Multiply(y, scale));
        const float iz = inverse[row * 3 + 2] = static_cast<float>(Multiply(z, scale));
        inverse[9 + row] = static_cast<float>(Add(row == 0
                ? Add(Multiply(iy, -world[10]), Multiply(ix, -world[9]))
                : Add(Multiply(ix, -world[9]), Multiply(iy, -world[10])), Multiply(iz, -world[11])));
    }
    return inverse;
}

// SetMult (0045bba0) / Mult (0045bce0), with a separate translation tail.
inline std::array<float, 3> Transform(const Pose &pose, const std::array<float, 3> &point,
                                    bool translate) {
    using namespace NativeFloat;
    std::array<float, 3> result{};
    for (std::size_t row = 0; row < 3; ++row) {
        const auto x = Multiply(pose[row * 3], point[0]);
        const auto y = Multiply(pose[row * 3 + 1], point[1]);
        const auto dot = Add(row == 0 ? Add(y, x) : Add(x, y), Multiply(pose[row * 3 + 2], point[2]));
        result[row] = static_cast<float>(translate ? Add(dot, pose[9 + row]) : dot);
    }
    return result;
}

inline std::array<float, 3> Normalize(std::array<float, 3> direction) {
    using namespace NativeFloat;
    const float squared = static_cast<float>(Add(Add(Multiply(direction[1], direction[1]),
            Multiply(direction[0], direction[0])), Multiply(direction[2], direction[2])));
    if (squared > 9.99999944e-11f) {
        const float length = static_cast<float>(std::sqrt(static_cast<double>(squared)));
        const float scale = static_cast<float>(Divide(1.0, length));
        for (auto &component : direction) component = static_cast<float>(Multiply(scale, component));
    }
    return direction;
}

// GPU_LoadCstFloats case 55 uses MultTranspose (008e06b0); UV generator
// 17 uses SetMult (008e08a0) with the transposed light's last row negated.
inline Pose LightProjection(const Pose &world, const Pose &light, bool flipDepth = false) {
    using namespace NativeFloat;
    Pose result{};
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t column = 0; column < 3; ++column) {
            const bool negate = flipDepth && row == 2;
            const auto x = Multiply(negate ? -light[row] : light[row], world[column]);
            const auto y = Multiply(negate ? -light[3 + row] : light[3 + row], world[3 + column]);
            const auto z = Multiply(negate ? -light[6 + row] : light[6 + row], world[6 + column]);
            // 008e078d adds X+Y before 008e0799 adds Z. The decompiler's
            // unparenthesized expression incorrectly suggests Z+X before Y.
            result[row * 3 + column] = static_cast<float>(Add(Add(x, y), z));
        }
    }
    return result;
}
} // namespace NativeShaderTransform
