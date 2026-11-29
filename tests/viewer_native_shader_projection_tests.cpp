#include "app/viewer/native_camera_projection.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

int main(int argc, char **argv) {
    const auto frustum = NativeFrustumMath::Perspective(75.0f, 4.0f / 3.0f, 0.2f, 50000.0f);
    const auto original = NativeFrustumMath::Projection(false, frustum, true, 1u);
    const auto gl = foreverviewer::NativeCameraOpenGlProjection(frustum);
    for (std::uint32_t bias = 0u; bias < 32u; ++bias) {
        const std::uint32_t flags = 0x94f78980u | (bias << 2u);
        const auto native = NativeShaderProjection::ApplyDepth(original, flags);
        const auto actual = foreverviewer::NativeShaderOpenGlProjection(gl, flags);
        if (NativeShaderProjection::OverridesDepth(flags) != (bias >= 30u)) return 1;
        if (NativeShaderProjection::IgnoresUserClipPlanes(flags) != (bias >= 30u) ||
            !NativeShaderProjection::IgnoresUserClipPlanes(flags | 0x40000000u)) return 8;
        if (bias < 30u) {
            if (std::memcmp(native.data(), original.data(), sizeof(native)) != 0 ||
                std::memcmp(&actual[0][0], &gl[0][0], sizeof(gl)) != 0) return 2;
        } else {
            const std::array<std::uint32_t, 4> expected{{0u, 0u, bias == 30u ? 0x3f7fffefu : 0u, 0u}};
            if (std::memcmp(native.data() + 8u, expected.data(), sizeof(expected)) != 0) return 3;
        }
        for (std::size_t column = 0u; column < 4u; ++column) {
            for (std::size_t row = 0u; row < 4u; ++row) {
                float value = native[row * 4u + column];
                if (row == 2u) value = static_cast<float>(NativeFloat::Add(
                        NativeFloat::Multiply(value, 2.0), -static_cast<double>(native[12u + column])));
                if (column == 2u) value = -value;
                if (std::memcmp(&value, &actual[column][row], sizeof(value)) != 0) return 4;
            }
        }
    }
    // No state may leak from a sky draw to the following ordinary draw.
    const auto restored = foreverviewer::NativeShaderOpenGlProjection(gl, 0u);
    if (std::memcmp(&restored[0][0], &gl[0][0], sizeof(gl)) != 0) return 5;
    if (argc != 2) return 6;
    std::ifstream input(argv[1]);
    if (!input) return 6;
    const std::string renderer(std::istreambuf_iterator<char>(input), {});
    if (renderer.find("skyViewProjection") != std::string::npos ||
        renderer.find("std::max(farDistance, 100000.0f)") != std::string::npos ||
        renderer.find("NativeShaderOpenGlProjection(") == std::string::npos) return 7;
    std::cout << "Native shader projection depth, all bias selectors, GL transport and renderer routing passed.\n";
}
