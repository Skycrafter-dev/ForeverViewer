#include "app/viewer/native_water_coordinates.h"

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iostream>

// Replay a qualified capture camera and body transform through FV's native
// capture math. BODY is a native water-fog cF0..6 buffer (world rows at cF4).
int main(int argc, char **argv) {
    if (argc != 8) return 2;
    NativeCameraView::Pose camera{}, body{};
    std::ifstream source(argv[1]);
    for (auto &value : camera) source >> value;
    if (!source) return 3;
    std::ifstream file(argv[2], std::ios::binary);
    std::array<float, 12> world{};
    file.seekg(64); file.read(reinterpret_cast<char *>(world.data()), sizeof(world));
    if (!file) return 4;
    for (unsigned row = 0; row < 3; ++row) {
        std::copy_n(world.data() + row * 4, 3, body.data() + row * 3);
        body[9 + row] = world[row * 4 + 3];
    }
    const auto flags = std::stoul(argv[3], nullptr, 0);
    const auto rendered = NativeFrustumMath::Perspective(std::stof(argv[5]),
            std::stof(argv[6]), 0.2f, 50000.0f);
    const auto frustum = foreverviewer::NativeWaterCaptureFrustum(rendered, rendered,
            camera, flags, std::stof(argv[4]), 0);
    const auto capture = foreverviewer::BuildNativeWaterCamera(camera);
    const auto projection = NativeFrustumMath::Projection(false, frustum, true, 1u);
    const auto modelView = NativeVisualTransform::Compose(body, capture.view);
    const auto actual = NativeVisualTransform::Project(modelView, projection);
    std::array<float, 16> expected{};
    std::ifstream reference(argv[7], std::ios::binary);
    reference.read(reinterpret_cast<char *>(expected.data()), sizeof(expected));
    if (!reference) return 5;
    float maximum = 0;
    std::cout << std::setprecision(10);
    for (unsigned i = 0; i < 16; ++i) {
        maximum = std::max(maximum, std::abs(actual[i] - expected[i]));
        std::cout << i << ' ' << actual[i] << ' ' << expected[i] << '\n';
    }
    std::cout << "maximum_absolute_difference " << maximum << '\n';
    return 0;
}
