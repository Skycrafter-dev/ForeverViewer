#pragma once

#include "engine/core/native_float.h"

#include <array>
#include <cstddef>

namespace NativeVisualTransform {

using Pose = std::array<float, 12>;
using Matrix = std::array<float, 16>;

// GmIso4::SetMult (008e2750): parent * local, with PC24 arithmetic and
// a binary32 store per result. Poses contain nine row-major basis values.
inline Pose Compose(const Pose &local, const Pose &parent) {
    using namespace NativeFloat;
    Pose result{};
    if (Binary32Exact(local.data(), local.size()) &&
        Binary32Exact(parent.data(), parent.size())) {
        for (std::size_t row = 0; row < 3; ++row) {
            for (std::size_t column = 0; column < 3; ++column) {
                result[row * 3 + column] =
                        (parent[row * 3] * local[column] +
                         parent[row * 3 + 1] * local[3 + column]) +
                        parent[row * 3 + 2] * local[6 + column];
            }
            result[9 + row] = ((parent[row * 3 + 1] * local[10] +
                                parent[row * 3] * local[9]) +
                               parent[row * 3 + 2] * local[11]) +
                    parent[9 + row];
        }
        return result;
    }
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t column = 0; column < 3; ++column) {
            result[row * 3 + column] = static_cast<float>(Add(Add(
                    Multiply(parent[row * 3], local[column]),
                    Multiply(parent[row * 3 + 1], local[3 + column])),
                    Multiply(parent[row * 3 + 2], local[6 + column])));
        }
        result[9 + row] = static_cast<float>(Add(Add(Add(
                Multiply(parent[row * 3 + 1], local[10]),
                Multiply(parent[row * 3], local[9])),
                Multiply(parent[row * 3 + 2], local[11])), parent[9 + row]));
    }
    return result;
}

// LoadContext (0096e300) expands the retained model-view using GmMat4::Set
// (008e6470), then left-multiplies the active projection with Mult (008e65b0).
// Neither (projection * camera) * world nor two GPU products are equivalent.
inline Matrix Project(const Pose &modelView, const Matrix &projection) {
    using namespace NativeFloat;
    const Matrix visual{{
            modelView[0], modelView[1], modelView[2], modelView[9],
            modelView[3], modelView[4], modelView[5], modelView[10],
            modelView[6], modelView[7], modelView[8], modelView[11],
            0.0f, 0.0f, 0.0f, 1.0f}};
    Matrix result{};
    if (Binary32Exact(modelView.data(), modelView.size()) &&
        Binary32Exact(projection.data(), projection.size())) {
        for (std::size_t row = 0; row < 4; ++row) {
            for (std::size_t column = 0; column < 4; ++column) {
                result[row * 4 + column] =
                        ((projection[row * 4] * visual[column] +
                          projection[row * 4 + 1] * visual[4 + column]) +
                         projection[row * 4 + 2] * visual[8 + column]) +
                        projection[row * 4 + 3] * visual[12 + column];
            }
        }
        return result;
    }
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t column = 0; column < 4; ++column) {
            result[row * 4 + column] = static_cast<float>(Add(Add(Add(
                    Multiply(projection[row * 4], visual[column]),
                    Multiply(projection[row * 4 + 1], visual[4 + column])),
                    Multiply(projection[row * 4 + 2], visual[8 + column])),
                    Multiply(projection[row * 4 + 3], visual[12 + column])));
        }
    }
    return result;
}

} // namespace NativeVisualTransform
