#include "app/viewer/native_camera_transform.h"
#include "race_camera_test_fixture.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace camera = forevervalidator::camera;

int main(int argc, char **argv) {
    static_assert(sizeof(camera::RaceCameraOutput) == 48u,
                  "Raw viewer transport must not change the public camera output ABI");
    const std::array<std::uint32_t, 12> poseWords{{
            0x00000000u, 0xbe46e40cu, 0xbf7b1ff0u,
            0x00000000u, 0x3f7b1ff0u, 0xbe46e40cu,
            0x3f800000u, 0x00000000u, 0x00000000u,
            0x44767333u, 0x43258290u, 0x441c0000u}};
    NativeCameraView::Pose pose;
    std::memcpy(pose.data(), poseWords.data(), sizeof(pose));
    const std::array<std::uint32_t, 12> viewWords{{
            0x00000000u, 0x00000000u, 0x3f800000u,
            0xbe46e40cu, 0x3f7b1ff0u, 0x00000000u,
            0xbf7b1ff0u, 0xbe46e40cu, 0x00000000u,
            0xc41c0000u, 0x41e8e7d8u, 0x4479cb19u}};
    const auto view = NativeCameraView::Inverse(pose);
    if (std::memcmp(view.data(), viewWords.data(), sizeof(view)) != 0) return 1;
    const std::array<std::uint32_t, 16> driverWords{{
            0x00000000u, 0xbe46e40cu, 0xbf7b1ff0u, 0x00000000u,
            0x00000000u, 0x3f7b1ff0u, 0xbe46e40cu, 0x00000000u,
            0x3f800000u, 0x00000000u, 0x00000000u, 0x00000000u,
            0xc41c0000u, 0x41e8e7d8u, 0x4479cb19u, 0x3f800000u}};
    const auto driver = NativeCameraView::DriverMatrix(view);
    if (std::memcmp(driver.data(), driverWords.data(), sizeof(driver)) != 0) return 2;
    camera::detail::CameraFrame frame;
    frame.transform.rotation = {{pose[0], pose[1], pose[2]},
                                {pose[3], pose[4], pose[5]},
                                {pose[6], pose[7], pose[8]}};
    frame.transform.translation = {pose[9], pose[10], pose[11]};
    const auto native = foreverviewer::NativeRenderCameraOutput(frame);
    const auto publicOutput = camera::detail::ToPublic(frame);
    if (!native.nativeBasis || std::memcmp(native.nativeBasis->data(), pose.data(), 36u) != 0 ||
        std::memcmp(static_cast<const camera::RaceCameraOutput *>(&native),
                    &publicOutput, sizeof(publicOutput)) != 0) return 3;
    auto glWords = driverWords;
    for (std::size_t column = 0u; column < 4u; ++column) glWords[column * 4u + 2u] ^= 0x80000000u;
    const auto gl = foreverviewer::RenderCameraOpenGlView(native);
    if (std::memcmp(&gl[0][0], glWords.data(), sizeof(gl)) != 0) return 4;
    const auto world = foreverviewer::RenderCameraOpenGlWorld(native);
    auto expectedWorld = NativeCameraView::DriverMatrix(pose);
    for (std::size_t row = 0u; row < 4u; ++row) expectedWorld[8u + row] = -expectedWorld[8u + row];
    if (std::memcmp(&world[0][0], expectedWorld.data(), sizeof(world)) != 0) return 5;
    const foreverviewer::RenderCameraOutput legacy(publicOutput);
    const auto &q = publicOutput.transform.rotation;
    const auto expectedLegacy = glm::scale(glm::mat4(1.0f), glm::vec3(1, 1, -1)) *
            glm::mat4_cast(glm::quat(q.w, q.x, q.y, q.z)) *
            glm::translate(glm::mat4(1.0f), -glm::vec3(pose[9], pose[10], pose[11]));
    const auto legacyView = foreverviewer::RenderCameraOpenGlView(legacy);
    if (legacy.nativeBasis || std::memcmp(&legacyView[0][0], &expectedLegacy[0][0], sizeof(legacyView)) != 0) return 6;

    const auto environment = race_camera_test_fixture::BuildEnvironment();
    for (auto profile : {camera::RaceCameraProfile::Race, camera::RaceCameraProfile::Race2,
                         camera::RaceCameraProfile::Race3}) {
        camera::RaceCameraSession apiSession(environment, profile), renderSession(environment, profile);
        camera::RaceCameraQuery query;
        query.vehicle.targetId = 1u;
        query.vehicle.transform.position = {800, 200, 600};
        apiSession.Reset(query.vehicle);
        renderSession.Reset(query.vehicle);
        for (std::uint32_t index = 0u; index < 120u; ++index) {
            query.vehicle.timeMs = index * 17u;
            query.vehicle.transform.position.x += 0.5f;
            const auto expected = apiSession.Evaluate(query);
            const auto raw = camera::detail::RaceCameraSessionAccess::Evaluate(renderSession, query);
            const auto output = foreverviewer::NativeRenderCameraOutput(raw);
            if (!output.nativeBasis || std::memcmp(static_cast<const camera::RaceCameraOutput *>(&output),
                                                   &expected, sizeof(expected)) != 0) return 7;
            const auto renderedPose = foreverviewer::NativeRenderCameraPose(output);
            if (std::memcmp(renderedPose.data(), &raw.transform.rotation, 36u) != 0) return 8;
        }
    }
    if (argc != 3) return 9;
    for (int index = 1; index < argc; ++index) {
        std::ifstream input(argv[index]);
        if (!input) return 9;
        const std::string source(std::istreambuf_iterator<char>(input), {});
        if (source.find("camera::RaceCameraOutput cameraOutput") != std::string::npos ||
            source.find("camera::RaceCameraOutput prestartSeedOutput") != std::string::npos ||
            source.find("optional<camera::RaceCameraOutput> finishCamera") != std::string::npos)
            return 10;
    }
    std::cout << "Native camera basis, inverse, driver transport and public API compatibility passed.\n";
}
