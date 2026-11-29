#include "app/viewer/native_camera_projection.h"

#include <cstring>
#include <iostream>

namespace {

std::uint32_t Bits(float value) {
    std::uint32_t result;
    std::memcpy(&result, &value, sizeof(result));
    return result;
}

} // namespace

int main() {
    const auto frustum = NativeFrustumMath::Perspective(75.0f, 4.0f / 3.0f, 0.2f, 50000.0f);
    // Island RACE main frustum and driver projection, original 008df120/0095b020.
    const std::array<std::uint32_t, 6> expectedFrustum{{
            0xbf82f508u, 0xbf446f8cu, 0x3e4ccccdu, 0x3f82f508u, 0x3f446f8cu, 0x47435000u}};
    if (std::memcmp(frustum.data(), expectedFrustum.data(), sizeof(frustum)) != 0) return 1;
    const auto matrix = NativeFrustumMath::Projection(false, frustum, true, 1u);
    const std::array<std::uint32_t, 16> expectedMatrix{{
            0xbf7a3820u, 0x80000000u, 0x00000000u, 0x80000000u,
            0x00000000u, 0x3fa6d016u, 0x80000000u, 0x00000000u,
            0x00000000u, 0x00000000u, 0x3f800021u, 0xbe4ccd02u,
            0x00000000u, 0x00000000u, 0x3f800000u, 0x00000000u}};
    if (std::memcmp(matrix.data(), expectedMatrix.data(), sizeof(matrix)) != 0) return 2;
    const auto wide = NativeFrustumMath::ExpandPerspective(frustum, 0.05f);
    if (Bits(wide[3]) != 0x3f898148u || Bits(wide[4]) != 0x3f4e41edu ||
        wide[0] != -wide[3] || wide[1] != -wide[4] ||
        wide[2] != frustum[2] || wide[5] != frustum[5]) return 3;
    const auto gl = foreverviewer::NativeCameraOpenGlProjection(frustum);
    auto transported = matrix;
    for (std::size_t column = 0u; column < 4u; ++column) {
        transported[8u + column] = 2.0f * matrix[8u + column] - matrix[12u + column];
        if (Bits((transported[8u + column] + matrix[12u + column]) * 0.5f) !=
            Bits(matrix[8u + column])) return 7;
    }
    for (std::size_t row = 0u; row < 4u; ++row) {
        for (std::size_t column = 0u; column < 4u; ++column) {
            const auto expected = Bits(transported[4u * row + column]) ^
                    (column == 2u ? 0x80000000u : 0u);
            if (Bits(gl[column][row]) != expected) return 4;
        }
    }
    if (Bits(transported[10]) != 0x3f800042u || Bits(transported[11]) != 0xbecccd02u) return 5;
    const auto box = NativeFrustumMath::Projection(true, {{2, 3, 4, 5, 6, 7}}, true);
    if (box[14] != 0 || box[15] != 1 || box[3] != -box[0] * 2 || box[7] != -box[5] * 3) return 6;
    std::cout << "Native lens, water expansion, projection and OpenGL camera adapter passed.\n";
}
