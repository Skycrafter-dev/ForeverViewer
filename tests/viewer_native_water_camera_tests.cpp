#include "app/viewer/native_water_camera.h"

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
using namespace foreverviewer;
using Input = std::array<std::uint32_t, 17>;
using Output = std::array<std::uint32_t, 24>;

Output Run(const Input &input) {
    NativeCameraView::Pose world;
    std::array<float, 4> plane;
    std::memcpy(world.data(), input.data() + 1, sizeof world);
    std::memcpy(plane.data(), input.data() + 13, sizeof plane);
    const auto camera = BuildNativeWaterCamera(world, input[0] ? &plane : nullptr);
    Output result;
    std::memcpy(result.data(), camera.world.data(), sizeof camera.world);
    std::memcpy(result.data() + 12, camera.view.data(), sizeof camera.view);
    return result;
}

unsigned cases = 0, checks = 0, mismatches = 0;
void Check(bool value, const char *label) {
    ++checks;
    if (value) return;
    if (++mismatches <= 5) std::cerr << label << " at case " << cases << '\n';
}

void Verify(const Input &input, const Output &expected) {
    const auto result = Run(input);
    for (std::size_t i = 0; i < result.size(); ++i)
        Check(result[i] == expected[i], "Native camera word differs");
    NativeWaterCamera camera;
    std::memcpy(camera.world.data(), result.data(), sizeof camera.world);
    std::memcpy(camera.view.data(), result.data() + 12, sizeof camera.view);
    const auto world = NativeWaterCameraOpenGlWorld(camera);
    const auto view = NativeWaterCameraOpenGlView(camera);
    auto referenceWorld = NativeCameraView::DriverMatrix(camera.world);
    auto referenceView = NativeCameraView::DriverMatrix(camera.view);
    for (unsigned column = 0; column < 4; ++column) for (unsigned row = 0; row < 4; ++row) {
        const float w = column == 2 ? -referenceWorld[column * 4 + row] : referenceWorld[column * 4 + row];
        const float v = row == 2 ? -referenceView[column * 4 + row] : referenceView[column * 4 + row];
        Check(std::memcmp(&world[column * 4 + row], &w, 4) == 0, "OpenGL world-axis transport differs");
        Check(std::memcmp(&view[column * 4 + row], &v, 4) == 0, "OpenGL view-axis transport differs");
    }
    ++cases;
}
} // namespace

int main(int argc, char **argv) {
    if (argc == 4 && std::string(argv[1]) == "--bulk") {
        std::ifstream input(argv[2], std::ios::binary), reference(argv[3], std::ios::binary);
        Input row;
        Output expected;
        if (!input || !reference) return 2;
        while (input.read(reinterpret_cast<char *>(row.data()), sizeof row)) {
            if (!reference.read(reinterpret_cast<char *>(expected.data()), sizeof expected)) return 2;
            Verify(row, expected);
        }
        if (!input.eof() || input.gcount() != 0 || reference.peek() != EOF) return 2;
    } else {
        if (argc != 3) return 2;
        std::ifstream fixture(argv[1]), source(argv[2]);
        if (!fixture || !source) return 2;
        std::string line;
        while (std::getline(fixture, line)) {
            if (line.empty() || line.front() == '#') continue;
            std::istringstream words(line);
            words >> std::hex;
            Input input;
            Output expected;
            for (auto &word : input) if (!(words >> word)) return 2;
            for (auto &word : expected) if (!(words >> word)) return 2;
            Verify(input, expected);
        }
        Check(cases == 128, "Native fixture count differs");
        const std::string renderer(std::istreambuf_iterator<char>(source), {});
        for (const auto *token : {
                "BuildNativeWaterCamera(mainCameraLocation, capture.reflection ? &waterPlane : nullptr)",
                "glm::make_mat4(NativeWaterCameraOpenGlWorld(capture.camera).data())",
                "glm::make_mat4(NativeWaterCameraOpenGlView(capture.camera).data())",
                "capture.viewProjection = capture.projection * capture.view;",
                "capture.projection, glm::make_mat4(NativeWaterCameraOpenGlWorld(capture.camera).data())",
                "waterCaptureView = &captureView;",
                "nativeWaterPassesSupported = nativeMainRasterSupported && epoxy_gl_version() >= 40",
                "postProcess = nativeWaterPassesSupported &&",
                "nativeWaterPasses = nativeWaterPassesSupported && capture.bitmap != nullptr",
                "CapturePasses(admission, nativeWaterPasses)",
                "? *waterCaptureView",
                "drawPlanarScene(capture.camera, capture.view, baseViewProjection,",
                "BuildNativeWaterCamera(mainCameraLocation, reflection ? plane : nullptr)",
                "drawPlanarScene(camera, captureView, captureProjection * captureView,",
                "NativeWorldFrustumPlanes(frustum, &captureCamera.world)",
                "NativeWaterGeometry::CaptureForcesLowMip(render->NativeFlags()[0])",
                "waterCaptureMipLevels.reset()",
                "instanceModelView(instance, model, NativeVisualViewPose(instanceView))"}) {
            Check(renderer.find(token) != std::string::npos, "Displayed water camera route missing");
        }
        Check(renderer.find("glm::inverse(waterReflectionCameraToWorld)") == std::string::npos,
                "General inverse still used for water reflection");
    }
    std::cout << "Native water camera: " << cases << " cases, " << checks << " checks, "
              << mismatches << " mismatches\n";
    return mismatches ? 1 : 0;
}
