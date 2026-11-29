#include "app/viewer/native_cloud_motion.h"
#include "fixtures/native_cloud_motion_fixtures.h"
#include "fixtures/native_cloud_model_view_fixtures.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {

float Real(std::uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

void Check(float value, std::uint32_t expected, std::size_t row, std::size_t column) {
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    if (bits != expected) {
        std::cerr << "row=" << row << " column=" << column << " expected="
                  << std::hex << expected << " actual=" << bits << '\n';
        throw std::runtime_error("native cloud placement word differs");
    }
}

void TestPlacements() {
    using namespace foreverviewer::NativeCloudMotion;
    std::size_t number = 0;
    for (const auto &row : NativeCloudMotionFixtures::Placements) {
        forevervalidator::config::CloudFunction function;
        function.centered = row[3] != 0u;
        function.speed = Real(row[23]);
        function.baseHeight = Real(row[29]);
        function.farHeight = Real(row[30]);
        function.centerX = Real(row[31]);
        function.centerZ = Real(row[32]);
        for (std::uint32_t i = 0; i < row[4]; ++i) {
            function.heightPoints.push_back({Real(row[33 + i * 2]), Real(row[34 + i * 2])});
        }
        Pose root;
        Vector center, camera;
        std::transform(row.begin() + 5, row.begin() + 17, root.begin(), Real);
        std::transform(row.begin() + 17, row.begin() + 20, center.begin(), Real);
        std::transform(row.begin() + 20, row.begin() + 23, camera.begin(), Real);
        const auto actual = Translation(root, center, camera,
                Travel(row[1], function.speed, Real(row[24])), function,
                Real(row[28]), row[2] != 0u, {Real(row[26]), Real(row[27])});
        for (std::size_t axis = 0; axis < 3; ++axis) Check(actual[axis], row[37 + axis], number, axis);
        Pose local{{1, 0, 0, 0, 1, 0, 0, 0, 1, actual[0], actual[1], actual[2]}};
        const auto world = World(root, local);
        for (std::size_t word = 0; word < world.size(); ++word) Check(world[word], row[40 + word], number, word);
        ++number;
    }
    for (std::size_t i = 0; i < NativeCloudMotionFixtures::Grid.size(); ++i) {
        const auto actual = GridRoot(static_cast<std::uint32_t>(i));
        for (std::size_t word = 0; word < actual.size(); ++word) {
            Check(actual[word], NativeCloudMotionFixtures::Grid[i][word], i, word);
        }
    }
}

void TestRetainedModelViews() {
    using namespace foreverviewer::NativeCloudMotion;
    std::size_t number = 0;
    std::size_t flattenedDifferences = 0;
    for (const auto &row : NativeCloudModelViewFixtures::Cases) {
        Pose root, local, camera;
        std::transform(row.begin(), row.begin() + 12, root.begin(), Real);
        std::transform(row.begin() + 12, row.begin() + 24, local.begin(), Real);
        std::transform(row.begin() + 24, row.begin() + 36, camera.begin(), Real);
        const auto world = World(root, local);
        const auto view = ModelView(root, local, camera);
        const auto flattened = NativeVisualTransform::Compose(world, camera);
        for (std::size_t word = 0; word < 12; ++word) {
            Check(world[word], row[36 + word], number, word);
            Check(view[word], row[48 + word], number, word);
            flattenedDifferences += std::memcmp(&view[word], &flattened[word], sizeof(float)) != 0;
        }
        ++number;
    }
    if (flattenedDifferences == 0) throw std::runtime_error("fixtures do not exercise retained rounding");
}

void TestBindings(const char *path) {
    std::ifstream input(path);
    const std::string source{std::istreambuf_iterator<char>(input), {}};
    if (!input || source.find("NativeCloudMotion::Travel(cloudMotionTimeMs, cloudFunction_.speed)") == std::string::npos ||
        source.find("cloudMotionTimeMs = presentationAdapterTimeMs") == std::string::npos ||
        source.find("mesh.boundsCenter.value_or") == std::string::npos ||
        source.find("instance.cloudLocalTransform.value_or") == std::string::npos ||
        source.find("wrappedCloudCoordinate") != std::string::npos) {
        throw std::runtime_error("cloud placement lost its native input bindings");
    }
    for (const auto *token : {
        "NativeCloudMotion::ModelView(NativeCloudMotion::GridRoot(instance.cloudRootIndex)",
        "instanceModelView(instance, model, NativeVisualViewPose(instanceView))",
        "instanceModelView(*instance, model, lightCamera.view)",
        "NativeSpriteGeometry::Initialize(visualModelView, 1u,",
        "NativeVisualClipMatrix(instanceNativeProjection, visualModelView, projectionRequirements)"}) {
        if (source.find(token) == std::string::npos) {
            throw std::runtime_error("cloud preparation/projection lost the retained model-view binding");
        }
    }
}

} // namespace

int main(int argc, char **argv) {
    try {
        if (argc != 2) throw std::runtime_error("renderer source argument required");
        TestPlacements();
        TestRetainedModelViews();
        TestBindings(argv[1]);
        std::cout << "Native cloud placements, 64 grid roots and retained model-views match original instructions.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
