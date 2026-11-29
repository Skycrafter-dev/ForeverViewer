#include "app/viewer/native_normalization_cube.h"
#include "fixtures/native_normalization_cube_fixtures.h"

#include <iostream>
#include <stdexcept>

int main() {
    try {
        for (const auto &fixture : NativeNormalizationCubeFixtures) {
            std::uint64_t fingerprint = 14695981039346656037ull;
            for (unsigned face = 0; face < 6; ++face) {
                for (unsigned y = 0; y < fixture.size; ++y) {
                    for (unsigned x = 0; x < fixture.size; ++x) {
                        const auto normal = foreverviewer::NativeCubeNormal(face, x, y, fixture.size);
                        for (const auto component : normal)
                            fingerprint = (fingerprint ^ component) * 1099511628211ull;
                        fingerprint = (fingerprint ^ foreverviewer::NativeCubePack(normal)) * 1099511628211ull;
                    }
                }
            }
            if (fingerprint != fixture.fingerprint)
                throw std::runtime_error("Native normalization cube surface differs");
        }
        // DXVK's conversion treats XYZ as signed, clamps -512, and leaves A unsigned.
        for (unsigned bits = 0; bits < 1024; ++bits) {
            for (unsigned alpha = 0; alpha < 4; ++alpha) {
                const auto unpacked = foreverviewer::NativeCubeUnpack(
                        bits | (bits << 10u) | (bits << 20u) | (alpha << 30u));
                const int signedValue = bits >= 512u ? static_cast<int>(bits) - 1024 : static_cast<int>(bits);
                const float expected = std::max(-1.0f, static_cast<float>(signedValue) / 511.0f);
                if (unpacked != std::array<float, 4>{{expected, expected, expected, static_cast<float>(alpha) / 3.0f}})
                    throw std::runtime_error("Native signed normalization cube conversion differs");
            }
        }
        std::cout << "Native normalization cube generation, packing and signed conversion passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
