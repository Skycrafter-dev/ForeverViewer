#include "app/viewer/native_cloud_visibility.h"
#include "fixtures/native_cloud_visibility_fixtures.h"
#include "fixtures/native_cloud_main_visibility_fixtures.h"
#include "fixtures/native_high_mip_leaf_fixtures.h"
#include "fixtures/native_high_mip_branch_fixtures.h"
#include "fixtures/native_high_mip_descendant_fixtures.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {

namespace V = foreverviewer::NativeCloudVisibility;
namespace F = NativeCloudVisibilityFixtures;

float Real(std::uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

void Check(float value, std::uint32_t expected) {
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    if (bits != expected) throw std::runtime_error("native visibility word differs");
}

void TestArithmetic() {
    for (const auto &row : F::Boxes) {
        V::Box box;
        V::Pose local, parent;
        foreverviewer::NativeWorldFrustum frustum;
        std::transform(row.begin() + 1, row.begin() + 7, box.begin(), Real);
        std::transform(row.begin() + 7, row.begin() + 19, local.begin(), Real);
        std::transform(row.begin() + 19, row.begin() + 31, parent.begin(), Real);
        frustum.orthographic = row[31] != 0;
        std::transform(row.begin() + 32, row.begin() + 38, frustum.values.begin(), Real);
        const auto localBox = V::Transform(box, local);
        const auto cameraBox = V::Transform(localBox, parent);
        for (std::size_t i = 0; i < 6; ++i) {
            Check(localBox[i], row[41 + i]);
            Check(cameraBox[i], row[47 + i]);
        }
        if (V::Intersects(frustum, cameraBox, row[38] != 0) != (row[40] != 0)) {
            throw std::runtime_error("native frustum decision differs");
        }
    }
    for (const auto &row : F::Unions) {
        V::Box box, other;
        std::transform(row.begin() + 1, row.begin() + 7, box.begin(), Real);
        std::transform(row.begin() + 7, row.begin() + 13, other.begin(), Real);
        V::Union(box, other);
        for (std::size_t i = 0; i < 6; ++i) Check(box[i], row[14 + i]);
    }
}

void TestCompleteCloudHierarchy() {
    V::Pose camera;
    foreverviewer::NativeWorldFrustum frustum;
    frustum.orthographic = F::Camera[0][0] != 0;
    std::transform(F::Camera[0].begin() + 1, F::Camera[0].begin() + 7, frustum.values.begin(), Real);
    std::transform(F::Camera[0].begin() + 7, F::Camera[0].end(), camera.begin(), Real);
    std::vector<V::Leaf> leaves;
    for (const auto &row : F::Leaves) {
        V::Leaf leaf;
        leaf.rootIndex = row[0];
        std::transform(row.begin() + 1, row.begin() + 7, leaf.box.begin(), Real);
        std::transform(row.begin() + 7, row.begin() + 19, leaf.local.begin(), Real);
        leaves.push_back(leaf);
    }
    const auto hierarchy = V::Build(leaves);
    for (std::size_t i = 0; i < 6; ++i) Check(hierarchy.box[i], F::Top[0][i]);
    for (std::size_t root = 0; root < V::RootCount; ++root) {
        for (std::size_t i = 0; i < 6; ++i) Check(hierarchy.roots[root][i], F::Roots[root][i]);
    }
    const auto visible = V::Cull(leaves, hierarchy, camera, frustum);
    for (std::size_t i = 0; i < leaves.size(); ++i) {
        if (visible[i] != F::Leaves[i][19]) throw std::runtime_error("native cloud draw set differs");
    }
    if (std::count(visible.begin(), visible.end(), 1u) != 5) {
        throw std::runtime_error("five native LightOcc submissions required");
    }
    if (!V::Cull({}, V::Build({}), camera, frustum).empty()) {
        throw std::runtime_error("empty cloud hierarchy produced submissions");
    }
}

template<std::size_t Count>
void TestHighMipCallbacks(const std::array<std::array<std::uint32_t, 50>, Count> &rows,
        std::size_t expectedVisible) {
    std::size_t visibleCount = 0u;
    for (const auto &row : rows) {
        V::Box box;
        V::Pose parent, camera;
        foreverviewer::NativeWorldFrustum frustum;
        std::transform(row.begin(), row.begin() + 6, box.begin(), Real);
        std::transform(row.begin() + 6, row.begin() + 18, parent.begin(), Real);
        std::transform(row.begin() + 18, row.begin() + 30, camera.begin(), Real);
        frustum.orthographic = row[30] != 0;
        std::transform(row.begin() + 31, row.begin() + 37, frustum.values.begin(), Real);
        const auto parentView = NativeVisualTransform::Compose(parent, camera);
        for (std::size_t i = 0; i < parentView.size(); ++i) Check(parentView[i], row[38 + i]);
        const bool visible = V::Intersects(frustum, V::Transform(box, parentView));
        if (visible != (row[37] != 0)) throw std::runtime_error("native high-MIP box decision differs");
        visibleCount += visible;
    }
    if (visibleCount != expectedVisible) throw std::runtime_error("native high-MIP accepted count differs");
}

void TestDescendantParentChains() {
    std::size_t nonAssociative = 0u;
    for (const auto &row : NativeHighMipDescendantFixtures::Cases) {
        V::Box box;
        V::Pose parent, camera;
        foreverviewer::NativeWorldFrustum frustum;
        std::transform(row.box.begin(), row.box.end(), box.begin(), Real);
        std::transform(row.parent.begin(), row.parent.end(), parent.begin(), Real);
        std::transform(row.camera.begin(), row.camera.end(), camera.begin(), Real);
        std::transform(row.frustum.begin(), row.frustum.end(), frustum.values.begin(), Real);
        auto parentView = NativeVisualTransform::Compose(parent, camera);
        auto flattened = parent;
        for (const auto &bits : row.locals) {
            V::Pose local;
            std::transform(bits.begin(), bits.end(), local.begin(), Real);
            parentView = NativeVisualTransform::Compose(local, parentView);
            flattened = NativeVisualTransform::Compose(local, flattened);
        }
        for (std::size_t i = 0; i < parentView.size(); ++i) Check(parentView[i], row.expectedParentView[i]);
        if (V::Intersects(frustum, V::Transform(box, parentView)) != row.accepted) {
            throw std::runtime_error("native descendant first-box decision differs");
        }
        const auto reassociated = NativeVisualTransform::Compose(flattened, camera);
        nonAssociative += std::memcmp(parentView.data(), reassociated.data(), sizeof(parentView)) != 0;
    }
    if (nonAssociative == 0u) throw std::runtime_error("descendant fixtures must detect flattened parent composition");
}

void TestCapturedSceneCameras() {
    namespace M = NativeCloudMainVisibilityFixtures;
    std::vector<V::Leaf> leaves;
    for (const auto &row : F::Leaves) {
        V::Leaf leaf;
        leaf.rootIndex = row[0];
        std::transform(row.begin() + 1, row.begin() + 7, leaf.box.begin(), Real);
        std::transform(row.begin() + 7, row.begin() + 19, leaf.local.begin(), Real);
        leaves.push_back(leaf);
    }
    const auto hierarchy = V::Build(leaves);
    for (std::size_t sample = 0; sample < M::Cameras.size(); ++sample) {
        const auto &row = M::Cameras[sample];
        foreverviewer::NativeWorldFrustum frustum;
        frustum.orthographic = row[1] != 0;
        std::transform(row.begin() + 2, row.begin() + 8, frustum.values.begin(), Real);
        V::Pose camera;
        std::transform(row.begin() + 8, row.end(), camera.begin(), Real);
        const auto visible = V::Cull(leaves, hierarchy, camera, frustum);
        const auto &expected = M::Visible[sample];
        const auto end = expected.begin() + 1 + expected[0];
        for (std::size_t i = 0; i < visible.size(); ++i) {
            if (static_cast<bool>(visible[i]) !=
                    (std::find(expected.begin() + 1, end, i) != end)) {
                throw std::runtime_error("captured native scene-camera draw set differs");
            }
        }
    }
}

void TestSceneCameraIntegration(const char *path) {
    std::ifstream file(path);
    const std::string source{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    for (const auto *required : {
            "*cloudCullHierarchy, lightCamera.view,",
            "NativeVisualViewPose(view), NativeWorldFrustum{false, cameraFrustum})",
            "NativeDeferredSortDistanceSquared({center.x, center.y, center.z},",
            "instanceModelView(*instance, instanceModel(*instance),",
            "nativeVisibility ? mainCloudVisibility[index] != 0u : !cloudOutsideFrustum(instance)",
            "clouds.resize(visibleCloudCount);"}) {
        if (source.find(required) == std::string::npos) {
            throw std::runtime_error("cloud pass lost its native hierarchy culling");
        }
    }
    for (const auto *required : {
            "for (const auto &branch : scene_->highMipBranches)",
            "NativeVisualWorldPose(ToMatrix(branch.parentTransform)), NativeVisualViewPose(view)",
            "for (const auto &local : branch.parentLocalTransforms)",
            "NativeVisualWorldPose(ToMatrix(local)), parentView)",
            "mainHighMipBranchRejected.begin() + first + branch.instanceCount, 1u)",
            "mainHighMipBranchRejected[&instance - scene_->instances.data()] != 0u"}) {
        if (source.find(required) == std::string::npos) {
            throw std::runtime_error("high-MIP branch rejection lost its native parent-space transport");
        }
    }
    const auto geometryGate = source.find("const auto mainWorldGeometryRejected =");
    const auto outputAlphaLoop = source.find("for (const auto *instance : worldOutputAlpha)", geometryGate);
    const auto outputAlphaPass = source.rfind("nativeWorldPassActive = true;", outputAlphaLoop);
    const auto outputAlphaEnd = source.find("nativeWorldPassActive = false;", outputAlphaPass);
    const auto outputAlphaGate = source.find("if (mainWorldGeometryRejected(*instance)) continue;", outputAlphaPass);
    const auto outputAlphaDraw = source.find("drawInstance(*instance);", outputAlphaPass);
    if (geometryGate == std::string::npos || outputAlphaLoop == std::string::npos ||
        outputAlphaPass == std::string::npos || outputAlphaPass <= geometryGate ||
        outputAlphaEnd == std::string::npos || outputAlphaGate >= outputAlphaDraw ||
        outputAlphaDraw >= outputAlphaEnd ||
        source.find("return mainRealKey(instance) && mainWorldGeometryRejected(instance);") == std::string::npos) {
        throw std::runtime_error("output-alpha and real-key queues must share the preceding native geometry gates");
    }
    const auto specialGate = source.find("worldSpecial412.erase(std::remove_if", geometryGate);
    const auto specialSort = source.find("SortNativeSpecialShaderQueue(worldSpecial412);", specialGate);
    const auto specialDraw = source.find("drawInstance(scene_->instances[entry.instanceIndex]);", specialSort);
    if (specialGate == std::string::npos || specialSort == std::string::npos ||
        specialDraw == std::string::npos || specialDraw >= outputAlphaPass ||
        source.find("return mainWorldGeometryRejected(scene_->instances[entry.instanceIndex]);", specialGate) >= specialSort ||
        source.find("glDepthFunc(static_cast<GLenum>(previousDepthFunction));", specialDraw) >= outputAlphaPass ||
        source.find("glDepthMask(previousDepthWrite);", specialDraw) >= outputAlphaPass) {
        throw std::runtime_error("custom +412 must cull before sorting, precede +415 and restore depth state");
    }
    for (const auto *mode : {"materialModes_[materialIndex] = 9;",
                             "materialModes_[materialIndex] = 43;"}) {
        const auto begin = source.find(mode);
        const auto end = source.find("hasNativeSkyMaterial_ = true;", begin);
        if (begin == std::string::npos || end == std::string::npos ||
            source.find("materialDoubleSided_[materialIndex] = true;", begin) < end) {
            throw std::runtime_error("sky programs must not force two-sided rasterization");
        }
    }
    const auto preparedRequirements = source.find(
            "materialPreparedShaderRequirements_[materialIndex] = effectiveRequirements;");
    const auto culling = source.find(
            "materialDoubleSided_[materialIndex] = NativeWorldDisablesFaceCulling(", preparedRequirements);
    if (preparedRequirements == std::string::npos || culling == std::string::npos ||
        source.find("if (", preparedRequirements) < culling) {
        throw std::runtime_error("all world programs must consume the prepared native culling rule");
    }
    const auto runtimePath = std::filesystem::path(path).parent_path().parent_path().parent_path() /
            "simulation/runtime/replay_simulation_session.cpp";
    std::ifstream runtimeFile(runtimePath);
    const std::string runtime{std::istreambuf_iterator<char>(runtimeFile), std::istreambuf_iterator<char>()};
    if (runtime.find("const auto highMipBranchCount = scene_->highMipBranches.size();") == std::string::npos ||
        runtime.find("scene_->highMipBranches.resize(highMipBranchCount);") == std::string::npos) {
        throw std::runtime_error("retired models must not retain high-MIP branch instance ranges");
    }
    if (runtime.find("highMipChildPose->parentLocals.push_back(") == std::string::npos ||
        runtime.find("highMipPose->rootParent, highMipPose->parentLocals") == std::string::npos) {
        throw std::runtime_error("descendant visibility must retain the ordered native parent-location pushes");
    }
}

} // namespace

int main(int argc, char **argv) {
    try {
        if (argc != 2) throw std::runtime_error("renderer source path required");
        TestArithmetic();
        TestCompleteCloudHierarchy();
        TestHighMipCallbacks(NativeHighMipLeafFixtures::Leaves, 4u);
        TestHighMipCallbacks(NativeHighMipBranchFixtures::Branches, 16u);
        TestDescendantParentChains();
        TestCapturedSceneCameras();
        TestSceneCameraIntegration(argv[1]);
        std::cout << "Native cloud box, frustum and complete hierarchy fixtures pass.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
