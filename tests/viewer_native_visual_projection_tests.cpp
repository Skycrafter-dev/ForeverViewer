#include "app/viewer/native_visual_projection.h"
#include "app/viewer/native_untextured_vertex_material.h"
#include "fixtures/native_high_mip_visual_pose_fixtures.h"
#include "fixtures/native_water_pose_fixtures.h"
#include "forevervalidator/experimental/physics_sandbox.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

template<std::size_t N>
std::array<float, N> Floats(const std::array<std::uint32_t, N> &words) {
    std::array<float, N> result;
    std::memcpy(result.data(), words.data(), sizeof result);
    return result;
}

glm::mat4 Matrix(const NativeVisualTransform::Pose &pose, bool view) {
    glm::mat4 result(1.0f);
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) result[column][row] = pose[row * 3 + column];
        result[3][row] = pose[9 + row];
    }
    if (view) for (int column = 0; column < 4; ++column) result[column][2] = -result[column][2];
    return result;
}

int main(int argc, char **argv) {
    using namespace foreverviewer;
    for (std::uint32_t quality = 0u; quality < 8u; ++quality) {
        for (const std::uint32_t shaderClass : {0u, 0x09002000u, 0x09003000u, 0x09004000u, 0x09026000u}) {
            for (const bool complete : {false, true}) {
                for (const bool vertexPresent : {false, true}) {
                    const bool expected = quality >= 3u &&
                            (shaderClass == 0x09004000u || shaderClass == 0x09026000u) &&
                            complete && !vertexPresent;
                    if (NativeGeneratedVisualProjection(shaderClass, quality, complete, vertexPresent) != expected)
                        return 9;
                }
            }
        }
    }
    forevervalidator::experimental::PhysicsSandboxRenderMaterial fixed;
    fixed.shaderClassId = 0x09026000u;
    fixed.shaderPassesComplete = true;
    fixed.shaderTextureApplyCount = 0u;
    fixed.shaderTextureApplySlotsComplete = true;
    fixed.hasGenericMaterial = true;
    // Original generated media material. No invented path is needed to
    // select the unlit COLOR0 program; default lit helpers stay excluded.
    fixed.genericMaterialFlags = 0xau;
    if (!NativeUntexturedVertexColorMaterial(fixed)) return 11;
    for (std::uint32_t flags = 0u; flags < 128u; ++flags) {
        fixed.genericMaterialFlags = flags;
        if (NativeUntexturedVertexColorMaterial(fixed) != ((flags & 0x25u) == 0u)) return 11;
    }
    fixed.genericMaterialFlags = 0xau;
    const auto untextured = fixed;
    for (unsigned missing = 0u; missing < 9u; ++missing) {
        auto invalid = untextured;
        if (missing == 0u) invalid.shaderClassId = 0u;
        if (missing == 1u) invalid.hasGenericMaterial = false;
        if (missing == 2u) invalid.shaderTextureApplyCount.reset();
        if (missing == 3u) invalid.shaderTextureApplyCount = 1u;
        if (missing == 4u) invalid.shaderTextureApplySlotsComplete = false;
        if (missing == 5u) invalid.shaderTextureApplies.resize(1u);
        if (missing == 6u) invalid.bitmaps.resize(1u);
        if (missing == 7u) invalid.shaderPassesComplete = false;
        if (missing == 8u) invalid.shaderPasses.resize(1u);
        if (NativeUntexturedVertexColorMaterial(invalid)) return 11;
    }
    auto generic = untextured;
    generic.shaderClassId = 0x09004000u;
    if (!NativeUntexturedVertexColorMaterial(generic)) return 11;
    if (!NativeMaterialUsesVisualProjection(fixed, 3u) || NativeMaterialUsesVisualProjection(fixed, 2u)) return 10;
    fixed.shaderPasses.resize(1u);
    fixed.shaderPasses.front().pixelProgram.source = "pixel-only";
    if (!NativeMaterialUsesVisualProjection(fixed, 3u)) return 10;
    auto &vertex = fixed.shaderPasses.front().vertexProgram;
    vertex.classId = 1u;
    if (NativeMaterialUsesVisualProjection(fixed, 3u)) return 10;
    vertex.classId = 0u;
    vertex.usesFileReference = true;
    if (NativeMaterialUsesVisualProjection(fixed, 3u)) return 10;
    vertex.usesFileReference = false;
    vertex.selectedPath = "unresolved-vertex";
    if (NativeMaterialUsesVisualProjection(fixed, 3u)) return 10;
    vertex.selectedPath.clear();
    fixed.shaderPassesComplete = false;
    if (NativeMaterialUsesVisualProjection(fixed, 3u)) return 10;
    vertex.source = "authored-vertex";
    fixed.shaderClassId = 0u;
    if (!NativeMaterialUsesVisualProjection(fixed, 0u)) return 10;
    for (const auto &fixture : NativeHighMipVisualPoseFixtures::Cases) {
        auto modelView = NativeVisualTransform::Compose(Floats(fixture.parent), Floats(fixture.camera));
        auto flattened = Floats(fixture.parent);
        for (const auto &local : fixture.locals) {
            modelView = NativeVisualTransform::Compose(Floats(local), modelView);
            flattened = NativeVisualTransform::Compose(Floats(local), flattened);
        }
        flattened = NativeVisualTransform::Compose(flattened, Floats(fixture.camera));
        const auto expectedView = Floats(fixture.expected);
        if (std::memcmp(modelView.data(), expectedView.data(), sizeof modelView) != 0 ||
                std::memcmp(flattened.data(), expectedView.data(), sizeof flattened) == 0) return 8;
    }
    for (const auto &fixture : native_water_pose_fixtures::kFixtures) {
        auto modelView = NativeVisualTransform::Compose(Floats(fixture.parent), Floats(fixture.camera));
        for (const auto &local : fixture.locals)
            modelView = NativeVisualTransform::Compose(Floats(local), modelView);
        const auto expectedView = Floats(fixture.expected);
        if (std::memcmp(modelView.data(), expectedView.data(), sizeof modelView) != 0) return 12;
    }
    // Native RACE LoadContext 103: TSelfI TDiffA PX2, reflected-water camera.
    const auto world = Floats<12>({{
        0x00000000u,0x00000000u,0x3f800000u,0x00000000u,0x3f800000u,0x00000000u,
        0xbf800000u,0x00000000u,0x00000000u,0x43ec0000u,0x42f00000u,0x433ae5eeu}});
    const auto camera = Floats<12>({{
        0x00000000u,0x00000000u,0x3f800000u,0xbe46e40cu,0xbf7b1ff0u,0x00000000u,
        0xbf7b1ff0u,0x3e46e40cu,0x00000000u,0xc41c0000u,0x42333be8u,0x44790435u}});
    const auto projection = Floats<16>({{
        0xbf6e4dd6u,0x80000000u,0x00000000u,0x80000000u,
        0x00000000u,0x3f9ede8eu,0x80000000u,0x00000000u,
        0x00000000u,0x00000000u,0x3f800021u,0xbe4ccd02u,
        0x00000000u,0x00000000u,0x3f800000u,0x00000000u}});
    const auto expected = Floats<16>({{
        0x3f6e4dd6u,0x00000000u,0x00000000u,0x43cb7191u,
        0x00000000u,0xbf9bd807u,0xbe76db4fu,0xc34c4638u,
        0x00000000u,0x3e46e43fu,0xbf7b2031u,0x440b0a82u,
        0x00000000u,0x3e46e40cu,0xbf7b1ff0u,0x440b172bu}});
    const auto modelView = NativeVisualTransform::Compose(world, camera);
    const auto native = NativeVisualTransform::Project(modelView, projection);
    if (std::memcmp(native.data(), expected.data(), sizeof native) != 0) return 1;
    const auto view = Matrix(camera, true), model = Matrix(world, false);
    const auto roundTrip = NativeVisualViewPose(view);
    if (std::memcmp(roundTrip.data(), camera.data(), sizeof camera) != 0) return 2;
    for (std::uint32_t bias = 0; bias < 32; ++bias) {
        for (const bool packed : {false, true}) {
            const auto gl = NativeVisualClipMatrix(projection, view, model, bias << 2, packed);
            const auto retained = NativeVisualClipMatrix(projection, packed ? camera : modelView, bias << 2);
            if (std::memcmp(&gl, &retained, sizeof gl) != 0) return 7;
            const auto wanted = NativeVisualTransform::Project(packed ? camera : modelView,
                    NativeShaderProjection::ApplyDepth(projection, bias << 2));
            for (std::size_t r = 0; r < 4; ++r) for (std::size_t c = 0; c < 4; ++c) {
                if (std::memcmp(&gl[c][r], &wanted[r * 4 + c], sizeof(float)) != 0) return 3;
            }
        }
    }
    if (NativeVisualProjectionCoordinates(true, false, false, false, false) != 1 ||
        NativeVisualProjectionCoordinates(true, false, false, true, true) != 2 ||
        NativeVisualProjectionCoordinates(true, false, false, true, false) != 0 ||
        NativeVisualProjectionCoordinates(true, true, false, false, false) != 0 ||
        NativeVisualProjectionCoordinates(true, false, true, false, false) != 0 ||
        NativeVisualProjectionCoordinates(false, false, false, false, false) != 0) return 4;
    if (NativeVisualProjectionCoordinates(true, false, false, true, false, false, true) != 3 ||
        NativeVisualProjectionCoordinates(false, false, false, true, false, false, true) != 0 ||
        NativeVisualProjectionCoordinates(true, false, true, true, false, false, true) != 0 ||
        NativeVisualProjectionCoordinates(true, true, false, true, false, false, true) != 0) return 4;
    if (argc != 2) return 5;
    std::ifstream input(argv[1]);
    if (!input) return 5;
    const std::string renderer(std::istreambuf_iterator<char>(input), {});
    for (const auto *token : {
        "gl_Position = uVisualProjection * visualPosition;",
        "gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;",
        "dot(uNativeFogPlane, visualPosition)",
        "NativeVisualClipMatrix(instanceNativeProjection, visualModelView, projectionRequirements)",
        "glUniformMatrix4fv(visualProjectionLocation_, 1, GL_FALSE,",
        "setUniform1i(visualProjectionCoordinatesLocation_, visualCoordinates);",
        "NativeMaterialUsesVisualProjection(material, systemDisplay.shaderQuality)",
        "const bool programmable = materialUsesVisualProjection_[instance.materialIndex];",
        "const bool nativeScenePass = mainSceneColorPass || waterCaptureViewProjection != nullptr;",
        "if (nativeScenePass && instance.staticVisionCorpus && instance.highMipVisualPose &&",
        "const auto &pose = *instance.highMipVisualPose;",
        "NativeVisualWorldPose(ToMatrix(pose.parentTransform)), NativeVisualViewPose(instanceView)",
        "for (const auto &local : pose.localTransforms)",
        "NativeVisualWorldPose(ToMatrix(local)), visualModelView)",
        "glUniform1i(visualProjectionCoordinatesLocation_, 0);"}) {
        if (renderer.find(token) == std::string::npos) return 6;
    }
    std::cout << "Native visual composition, captured matrix, bias, packed coordinates and shader transport passed.\n";
}
