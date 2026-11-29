#pragma once

#include <array>
#include <cmath>
#include "engine/core/native_float.h"

namespace foreverviewer {
namespace render_geometry_detail {

using NativeFloat::RoundMantissa;
using NativeFloat::Multiply;
using NativeFloat::Add;

} // namespace render_geometry_detail

// GmVec3::SetMult(GmIso4), 0045bba0. The matrix has three native rows,
// followed by translation. Requires nearest rounding and gradual underflow.
inline std::array<float, 3> NativeRenderTransformPoint(
        const std::array<float, 3> &point,
        const std::array<float, 12> &matrix) {
    using namespace render_geometry_detail;
    const auto &m = matrix;
    if (NativeFloat::Binary32Exact(point.data(), point.size()) &&
        NativeFloat::Binary32Exact(m.data(), m.size())) {
        return {{
                ((m[1] * point[1] + m[0] * point[0]) + m[2] * point[2]) + m[9],
                ((m[3] * point[0] + m[4] * point[1]) + m[5] * point[2]) + m[10],
                ((m[6] * point[0] + m[7] * point[1]) + m[8] * point[2]) + m[11]}};
    }
    return {{
            static_cast<float>(Add(Add(Add(
                    Multiply(m[1], point[1]), Multiply(m[0], point[0])),
                    Multiply(m[2], point[2])), m[9])),
            static_cast<float>(Add(Add(Add(
                    Multiply(m[3], point[0]), Multiply(m[4], point[1])),
                    Multiply(m[5], point[2])), m[10])),
            static_cast<float>(Add(Add(Add(
                    Multiply(m[6], point[0]), Multiply(m[7], point[1])),
                    Multiply(m[8], point[2])), m[11]))}};
}

// GmBoxAligned::SetMult, 008e5230. Transform the stored center/half directly;
// transforming reconstructed min/max corners loses the local box's precision.
inline std::array<float, 6> NativeRenderTransformBox(
        const std::array<float, 6> &box,
        const std::array<float, 12> &matrix) {
    using namespace render_geometry_detail;
    const auto center = NativeRenderTransformPoint(
            {{box[0], box[1], box[2]}}, matrix);
    std::array<float, 6> result{{center[0], center[1], center[2]}};
    if (NativeFloat::Binary32Exact(box.data() + 3, 3) &&
        NativeFloat::Binary32Exact(matrix.data(), 9)) {
        for (std::size_t row = 0; row < 3; ++row) {
            result[3 + row] = (std::fabs(matrix[3 * row + 1]) * box[4] +
                               std::fabs(matrix[3 * row]) * box[3]) +
                    std::fabs(matrix[3 * row + 2]) * box[5];
        }
        return result;
    }
    for (std::size_t row = 0; row < 3; ++row) {
        result[3 + row] = static_cast<float>(Add(Add(
                Multiply(std::fabs(matrix[3 * row + 1]), box[4]),
                Multiply(std::fabs(matrix[3 * row]), box[3])),
                Multiply(std::fabs(matrix[3 * row + 2]), box[5])));
    }
    return result;
}

// GmVec4::PlaneEqMult, 00547880. The transformed normal and its translation
// dot product each reach a binary32 store before the distance subtraction.
inline std::array<float, 4> NativeRenderTransformPlane(
        const std::array<float, 4> &plane,
        const std::array<float, 12> &matrix) {
    using namespace render_geometry_detail;
    const auto &m = matrix;
    std::array<float, 4> result{{
            static_cast<float>(Add(Add(Multiply(m[1], plane[1]), Multiply(m[0], plane[0])),
                                   Multiply(m[2], plane[2]))),
            static_cast<float>(Add(Add(Multiply(m[3], plane[0]), Multiply(m[4], plane[1])),
                                   Multiply(m[5], plane[2]))),
            static_cast<float>(Add(Add(Multiply(m[6], plane[0]), Multiply(m[7], plane[1])),
                                   Multiply(m[8], plane[2]))), 0.0f}};
    const float translation = static_cast<float>(Add(Add(
            Multiply(result[0], m[9]), Multiply(result[1], m[10])), Multiply(result[2], m[11])));
    result[3] = static_cast<float>(Add(plane[3], -static_cast<double>(translation)));
    return result;
}

} // namespace foreverviewer
