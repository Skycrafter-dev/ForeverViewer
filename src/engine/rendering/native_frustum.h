#pragma once

#include "engine/core/native_float.h"

#include <array>
#include <cmath>

namespace NativeFrustumMath {

// Perspective: left, bottom, near, right, top, far.
// Orthographic: center XYZ followed by half extents XYZ.
using Values = std::array<float, 6>;
using Matrix = std::array<float, 16>;

// GmFrustum::Set/SetFovY/SetFovX, 008df0b0/008df120/008df150. The half angle stores
// only after FMUL pi, FDIV 180 and FMUL 0.5, with PC24 at every operation.
inline float PerspectiveSlope(float fovDegrees) {
    using namespace NativeFloat;
    const float halfAngle = static_cast<float>(Multiply(Divide(
            Multiply(fovDegrees, 3.1415927410125732421875), 180.0), 0.5));
    return static_cast<float>(std::tan(static_cast<double>(halfAngle)));
}

inline Values Perspective(float verticalFovDegrees, float aspect, float nearZ, float farZ) {
    const float halfY = PerspectiveSlope(verticalFovDegrees);
    const float halfX = static_cast<float>(NativeFloat::Multiply(halfY, aspect));
    return {{-halfX, -halfY, nearZ, halfX, halfY, farZ}};
}

inline Values PerspectiveHorizontal(float horizontalFovDegrees, float aspect, float nearZ, float farZ) {
    const float halfX = PerspectiveSlope(horizontalFovDegrees);
    const float halfY = static_cast<float>(NativeFloat::Divide(halfX, aspect));
    return {{-halfX, -halfY, nearZ, halfX, halfY, farZ}};
}

// CHmsCamera::GetFov, 0053ee80, and GmFrustum::GetFovY, 0053eac0.
// Render-camera forced aspect recovers this value from the stored frustum;
// it cannot reuse the original lens angle after the tan/atan round trip.
inline float FieldOfView(const Values &values, bool horizontal = false) {
    using namespace NativeFloat;
    const std::size_t side = horizontal ? 0u : 1u;
    const float halfSpan = static_cast<float>(Multiply(
            Add(values[side + 3u], -static_cast<double>(values[side])), 0.5));
    const float angle = static_cast<float>(std::atan(static_cast<double>(halfSpan)));
    return static_cast<float>(Multiply(Divide(
            Add(angle, angle), 3.1415927410125732421875), 180.0));
}

// TexRender_Water_PlaneR, 00991e30: each side is expanded from the stored
// span, not by dividing an already rounded projection matrix coefficient.
inline Values ExpandPerspective(Values values, float waveStep) {
    using namespace NativeFloat;
    const float width = static_cast<float>(Add(values[3], -static_cast<double>(values[0])));
    const float height = static_cast<float>(Add(values[4], -static_cast<double>(values[1])));
    const float halfWave = static_cast<float>(Multiply(waveStep, 0.5));
    const float x = static_cast<float>(Multiply(halfWave, width));
    const float y = static_cast<float>(Multiply(halfWave, height));
    values[0] = static_cast<float>(Add(values[0], -static_cast<double>(x)));
    values[1] = static_cast<float>(Add(values[1], -static_cast<double>(y)));
    values[3] = static_cast<float>(Add(x, values[3]));
    values[4] = static_cast<float>(Add(y, values[4]));
    return values;
}

// GmMat4::SetFrustumProjection, 008e7210, and the row flips from
// CVisionViewportDx9::ComputeProjection, 0095b020. Native row-major layout.
inline Matrix Projection(bool orthographic, const Values &v, bool zeroToOne,
                         std::uint32_t flipAxes = 0u) {
    using namespace NativeFloat;
    Matrix result{};
    if (orthographic) {
        const float width = static_cast<float>(Multiply(v[3], 2.0));
        const float height = static_cast<float>(Multiply(v[4], 2.0));
        const float depth = static_cast<float>(Multiply(v[5], 2.0));
        result[0] = static_cast<float>(Divide(2.0, width));
        result[5] = static_cast<float>(Divide(2.0, height));
        result[10] = static_cast<float>(Divide(zeroToOne ? 1.0 : 2.0, depth));
        result[3] = static_cast<float>(Multiply(-static_cast<double>(result[0]), v[0]));
        result[7] = static_cast<float>(Multiply(-static_cast<double>(result[5]), v[1]));
        result[11] = static_cast<float>(Multiply(-static_cast<double>(result[10]), v[2]));
        if (zeroToOne) result[11] = static_cast<float>(Add(result[11], 0.5));
        result[15] = 1.0f;
    } else {
        const float width = static_cast<float>(Add(v[3], -static_cast<double>(v[0])));
        const float height = static_cast<float>(Add(v[4], -static_cast<double>(v[1])));
        result[0] = static_cast<float>(Divide(2.0, width));
        result[5] = static_cast<float>(Divide(2.0, height));
        result[2] = static_cast<float>(-Divide(Add(v[0], v[3]), width));
        result[6] = static_cast<float>(-Divide(Add(v[1], v[4]), height));
        const double depth = Add(v[5], -static_cast<double>(v[2]));
        if (zeroToOne) {
            result[10] = static_cast<float>(Divide(v[5], depth));
            result[11] = static_cast<float>(Multiply(v[2], -static_cast<double>(result[10])));
        } else {
            const float inverse = static_cast<float>(Divide(1.0, depth));
            result[10] = static_cast<float>(Multiply(Add(v[5], v[2]), inverse));
            result[11] = static_cast<float>(Multiply(inverse, Multiply(v[2], Multiply(v[5], -2.0))));
        }
        result[14] = 1.0f;
    }
    for (std::size_t row = 0u; row < 2u; ++row) {
        if ((flipAxes & (1u << row)) != 0u) {
            for (std::size_t column = 0u; column < 4u; ++column)
                result[row * 4u + column] = -result[row * 4u + column];
        }
    }
    return result;
}

} // namespace NativeFrustumMath
