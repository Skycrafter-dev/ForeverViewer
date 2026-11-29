#include "app/viewer/native_deferred_occlusion.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {

std::uint32_t Bits(float value) {
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

void Require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

std::array<foreverviewer::NativeDeferredVector, 10> Rows(
        const foreverviewer::NativeDeferredOcclusionConstants &constants) {
    return {{constants.vertex[0], constants.vertex[1], constants.vertex[2],
             constants.vertex[3], constants.pixel[0], constants.pixel[1],
             constants.pixel[2], constants.pixel[3], constants.vertex[4],
             constants.radiusPerPixel}};
}

void CheckRows(const foreverviewer::NativeDeferredOcclusionConstants &constants,
               const std::array<std::uint32_t, 40> &expected) {
    const auto rows = Rows(constants);
    for (std::size_t i = 0; i < expected.size(); ++i)
        Require(Bits(rows[i / 4u][i % 4u]) == expected[i], "Native camera/AO constant changed");
}

} // namespace

int main() {
    using namespace foreverviewer;
    try {
        // Original executable, native-deferred-parameters-proof cases 2/203.
        CheckRows(BuildNativeDeferredOcclusionConstants(
                {{1, 4, 5, 50, 10, 20, 25}}, 1, 1, false, false, 0.024f), {{
                0x443b8000u, 0x43bb8000u, 0x42960000u, 0u,
                0xc3e10000u, 0u, 0u, 0u, 0u, 0x448ca000u, 0u, 0u,
                0x41c80000u, 0x42960000u, 0x3c5a740eu, 0x42480000u,
                0x41c80000u, 0x42960000u, 0x3c5a740eu, 0x42480000u,
                0x3d4ccccdu, 0x3ccccccdu, 0x3f800000u, 0u,
                0x3f800000u, 0x3f800000u, 0u, 0u,
                0x3cc49ba6u, 0u, 0u, 0x3f800000u,
                0u, 0u, 0u, 0x3f800000u, 0x3f800000u, 0u, 0u, 0x3f800000u}});
        CheckRows(BuildNativeDeferredOcclusionConstants(
                NativeDeferredPerspectiveFrustum(150.0f, 3440.0f / 1440.0f, 0.2f, 50000.0f),
                3440, 1440, true, true, 0.024f), {{
                0x48d9a99cu, 0xc8363aa7u, 0x47435000u, 0u,
                0xc959a99cu, 0u, 0u, 0u, 0u, 0x48b63aa7u, 0u, 0u,
                0x3e4ccccdu, 0x47435000u, 0x37a7c5acu, 0x47434fcdu,
                0x3e4ccccdu, 0x47435000u, 0x37a7c5acu, 0x47434fcdu,
                0xbd65b6a1u, 0xbe09309fu, 0x3f800000u, 0u,
                0x3f000987u, 0x3f0016c1u, 0u, 0u,
                0x3db77016u, 0u, 0u, 0x3f800000u,
                0u, 0u, 0u, 0x3f800000u, 0x3b29d990u, 0u, 0u, 0x3f800000u}});

        const auto asymmetric = BuildNativeDeferredOcclusionConstants(
                {{0, -0.2f, -0.1f, 0.05f, 0.3f, 0.4f, 100}},
                1280, 960, false, true, 0.024f, {{0.125f, -0.25f}});
        Require(asymmetric.vertex[4] == NativeDeferredVector{{0.125f, -0.25f, 0, 1}},
                "Random texture phase lost");
        Require(asymmetric.vertex[3] == asymmetric.pixel[0], "Vertex/pixel Z ranges diverged");
        const auto unflipped = BuildNativeDeferredOcclusionConstants(
                {{0, -0.2f, -0.1f, 0.05f, 0.3f, 0.4f, 100}},
                1280, 960, false, false, 0.024f);
        Require(asymmetric.pixel[1][0] == unflipped.pixel[1][0] &&
                asymmetric.pixel[1][1] == -unflipped.pixel[1][1], "Projection flip changed axes");
        Require(asymmetric.pixel[2][1] != unflipped.pixel[2][1], "Asymmetric projection offset ignored flip");

        const std::array<std::uint32_t, 8> gauss15{{0x3dad359au, 0x3daac6c5u,
                0x3da3ae44u, 0x3d9880eeu, 0x3d8a204cu, 0x3d733a87u, 0x3d502dc6u, 0x3d2d359au}};
        const std::array<std::uint32_t, 11> gauss21{{0x3d756e8bu, 0x3d73bc8au,
                0x3d6eb870u, 0x3d6696b9u, 0x3d5baae9u, 0x3d4e61fbu, 0x3d3f3b55u,
                0x3d2ec0edu, 0x3d1d7f2du, 0x3d0bfd67u, 0x3cf56e8bu}};
        for (const unsigned taps : {15u, 21u}) {
            const auto weights = NativeDeferredGaussianWeights(taps);
            Require(weights == NativeDeferredGaussianWeights(taps - 1u), "Even tap normalization changed");
            for (std::size_t i = 0; i < weights.size(); ++i) {
                Require(Bits(weights[i]) == Bits(weights[weights.size() - 1u - i]), "Gaussian symmetry changed");
                const auto offset = i < taps / 2u ? taps / 2u - i : i - taps / 2u;
                Require(Bits(weights[i]) == (taps == 15u ? gauss15[offset] : gauss21[offset]),
                        "Native Gaussian weight changed");
            }
            const auto horizontal = BuildNativeDeferredBlurConstants(taps, 1280, 960, 50000, 0.1f, 1.5f, false);
            const auto vertical = BuildNativeDeferredBlurConstants(taps, 1280, 960, 50000, 0.1f, 1.5f, true);
            const std::size_t samples = (taps + 1u) / 2u;
            const std::size_t scaleRow = samples / 2u;
            const std::size_t dimensions = scaleRow + (samples + 3u) / 4u;
            Require(horizontal.size() == dimensions + 3u, "Shader specialization size changed");
            for (std::size_t i = 0; i < samples; ++i) {
                Require(horizontal[scaleRow + i / 4u][i % 4u] == weights[taps / 2u + i],
                        "Gaussian was not uploaded center-out");
                if (i == 0u) continue;
                const auto pair = i - 1u;
                const auto u = (pair & 1u) == 0u ? 0u : 3u;
                const auto v = (pair & 1u) == 0u ? 1u : 2u;
                Require(horizontal[pair / 2u][u] == static_cast<float>(i) / 1280.0f &&
                        horizontal[pair / 2u][v] == 0.0f && vertical[pair / 2u][u] == 0.0f &&
                        vertical[pair / 2u][v] == static_cast<float>(i) / 960.0f, "UV/VU pair layout changed");
            }
            Require(horizontal[dimensions] == NativeDeferredVector{{1280, 960, 0.5f, 1}}, "Blur dimensions changed");
            Require(horizontal[dimensions + 1u][0] == 1.0f && vertical[dimensions + 1u][0] == 1.5f,
                    "Power applied before the vertical pass");
            Require(horizontal.back() == NativeDeferredVector{{500000, 0, 0, 1}}, "Depth delta ratio changed");
        }
        Require(NativeDeferredGaussianWeights(0).empty() && NativeDeferredGaussianWeights(1).empty(),
                "Native no-blur path changed");
        Require(BuildNativeDeferredBlurConstants(0, 1280, 960, 50000, 0.1f, 3, false).empty(),
                "No-blur path allocated a shader block");
        std::cout << "Native deferred AO camera, Gaussian and blur binding tests passed.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
