#include "app/viewer/native_directional_shadow.h"
#include "app/viewer/native_shadow_cascades.h"
#include "app/viewer/native_shadow_volume.h"
#include "app/viewer/scene_animation_clock.h"
#include "fixtures/native_shadow_far_point_fixtures.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <glm/gtc/matrix_transform.hpp>

namespace {

bool Near(float a, float b) {
    return std::abs(a - b) < 1e-6f;
}

template <class Value, std::size_t N>
bool StoredWords(const Value &value, const std::array<std::uint32_t, N> &expected) {
    static_assert(sizeof(value) == sizeof(expected));
    std::array<std::uint32_t, N> actual{};
    std::memcpy(actual.data(), &value, sizeof(value));
    return actual == expected;
}

bool TestNativeFrameInstructions() {
    namespace N = foreverviewer::NativeShadowFrame;
    // Original 008e17c0/008e2570 and 009b1955..009b1ad2, PC24.
    const auto base = N::BaseView({{1.0f, 3.0f, -4.0f}}, {{7.0f, 11.0f, 13.0f}});
    const auto cascade = N::CascadeView(base, {{0.8f, 0.0f, -0.6f}}, {{0.0f, 1.0f, 0.0f}});
    if (!StoredWords(base, std::array<std::uint32_t, 12>{{
                0x3f7b0756u, 0xbdf0fcceu, 0x3e20a889u, 0x80000000u,
                0x3f4ccccdu, 0x3f19999au, 0xbe48d2abu, 0xbf169e00u,
                0x3f48d2abu, 0xc0f37f70u, 0xc184cccdu, 0xc0169e00u}}) ||
        !StoredWords(cascade, std::array<std::uint32_t, 12>{{
                0xbe121ec1u, 0x3f4f00e7u, 0x3f121ec2u, 0xbf785b42u,
                0x00000000u, 0xbe785b42u, 0xbe48d2abu, 0xbf169e00u,
                0x3f48d2abu, 0x00000000u, 0x00000000u, 0x00000000u}})) {
        std::cerr << "native shadow frame selection/normalization changed\n";
        return false;
    }
    const N::Pose pose{{0.8f, 0.0f, 0.6f, 0.0f, 1.0f, 0.0f, -0.6f, 0.0f, 0.8f,
                        3.0f, 6.0f, 9.0f}};
    const auto box = foreverviewer::NativeRenderTransformBox(
            {{3.25f, -7.5f, 1e-7f, 200.25f, 100.125f, 4.75f}}, pose);
    const NativeFrustumMath::Values frustum{{-1.1f, -0.6f, 0.3f, 1.2f, 0.8f, 140.3f}};
    const auto corners = N::ReceiverCorners(cascade, pose, frustum);
    const auto projected = N::Project(pose, NativeFrustumMath::Projection(true, frustum, true));
    if (!StoredWords(box, std::array<std::uint32_t, 6>{{
                0x40b33334u, 0xbfc00000u, 0x40e1999au, 0x43230ccdu, 0x42c84000u, 0x42f7e667u}}) ||
        !StoredWords(corners, std::array<std::uint32_t, 24>{{
                0x411ad522u, 0xc0a3c68du, 0x405a17fcu, 0x4115ca99u,
                0xc0b1b2f6u, 0x403e6150u, 0x41204432u, 0xc0a3c68du,
                0x404a4765u, 0x411b39aau, 0xc0b1b2f6u, 0x402e90b9u,
                0x428007ebu, 0xc1854d31u, 0x435cdc7eu, 0xc2a6aa82u,
                0xc35c260cu, 0x4192cd2eu, 0x435ed798u, 0xc1854d31u,
                0x42d29886u, 0x4296fcc4u, 0xc35c260cu, 0xc2c26d2au}}) ||
        !StoredWords(projected, std::array<std::uint32_t, 16>{{
                0x3f2aaaabu, 0x00000000u, 0x3f000000u, 0x405aaaabu,
                0x00000000u, 0x3fa00000u, 0x00000000u, 0x41040000u,
                0xbb0c224eu, 0x00000000u, 0x3b3ad867u, 0x3f07eff2u,
                0x00000000u, 0x00000000u, 0x00000000u, 0x3f800000u}})) {
        std::cerr << "native shadow box/corner/projection arithmetic changed\n";
        return false;
    }
    // Squared cross-product lengths tie after PC24 rounding. Comparing
    // abs(X) with abs(Y) instead would select the other stable frame.
    const auto tie = N::StableOrientation({{std::nextafter(1.0f, 2.0f), 1.0f, 10000.0f}});
    return tie[0] > 0.99f && tie[1] == 0.0f;
}

bool TestNativeVolumeInstructions() {
    namespace N = foreverviewer::NativeShadowFrame;
    namespace V = foreverviewer::NativeShadowVolume;
    const N::Pose view{{0.8f, 0.0f, 0.6f, 0.0f, 1.0f, 0.0f, -0.6f, 0.0f, 0.8f,
                        3.0f, 6.0f, 9.0f}};
    const N::Box casters{{3.25f, -7.5f, 1e-7f, 200.25f, 100.125f, 4.75f}};
    const N::Box receivers{{75.3f, 4.7f, 89.1f, 300.2f, 100.3f, 55.7f}};
    const auto corners = N::ReceiverCorners(view, view,
            {{-1.1f, -0.6f, 0.3f, 1.2f, 0.8f, 140.3f}});
    // Complete 009acb70 and 009abe20 bodies, PC24. Both SetFarZ calls
    // reconstruct every axis; receiver bias is composed before the view.
    const std::array<std::array<std::uint32_t, 6>, 2> boxes{{
        {{0x40b337d0u, 0xbfc004e0u, 0x4293e512u, 0x432310fau, 0x42c84520u, 0x433edbedu}},
        {{0x42b3a950u, 0x415394c4u, 0x4293e512u, 0x429dac20u, 0x42aad274u, 0x433edbedu}}}};
    const std::array<std::array<std::uint32_t, 16>, 2> projections{{
        {{0xbb208209u, 0x00000000u, 0xbaf0c30eu, 0x3f02235du,
          0x00000000u, 0xbba35d0bu, 0x00000000u, 0x3eed0e34u,
          0xbace0636u, 0x00000000u, 0x3b095979u, 0x3ea86848u,
          0x00000000u, 0x00000000u, 0x00000000u, 0x3f800000u}},
        {{0xbba5ffb9u, 0x00000000u, 0xbb78ff96u, 0x3f866e0du,
          0x00000000u, 0xbbbf868du, 0x00000000u, 0x3f0ae8b1u,
          0xbace0636u, 0x00000000u, 0x3b095979u, 0x3ea8a29cu,
          0x00000000u, 0x00000000u, 0x00000000u, 0x3f800000u}}}};
    for (std::size_t i = 0; i < 2u; ++i) {
        const auto box = V::Directional(casters, view, &receivers, i == 0u ? nullptr : &corners);
        if (!StoredWords(box, boxes[i]) ||
            !StoredWords(V::ReceiverProjection(box, view, 0.2f, 1280u, 1280u), projections[i])) {
            std::cerr << "native volume/receiver projection instruction order changed\n";
            return false;
        }
    }
    return true;
}

bool TestNativeShadowFarPoint() {
    using namespace foreverviewer;
    struct Input {
        NativeShadowFrame::Pose view;
        NativeShadowFrame::Box caster, receiver;
        NativeShadowFrame::Pose camera;
        NativeFrustumMath::Values frustum;
        float bias;
        std::uint32_t flags, width, height, groupFlags, hasReceiver, hasCamera, hasFarPoint;
        NativeShadowFrame::Vector farPoint;
    };
    struct Output {
        NativeShadowFrame::Box box;
        NativeFrustumMath::Matrix receiver, caster;
    };
    static_assert(sizeof(Input) == 212u);
    for (const auto &fixture : NativeShadowFarPointFixtures::Cases) {
        Input input{};
        std::memcpy(&input, fixture.input.data(), sizeof(input));
        const auto corners = NativeShadowFrame::ReceiverCorners(input.view, input.camera, input.frustum);
        Output output{};
        output.box = NativeShadowVolume::Directional(input.caster, input.view,
                input.hasReceiver ? &input.receiver : nullptr, input.hasCamera ? &corners : nullptr,
                input.width, input.height, (input.flags & 0x80u) != 0u, input.groupFlags >> 24u,
                input.hasFarPoint ? &input.farPoint : nullptr);
        output.receiver = NativeShadowVolume::ReceiverProjection(
                output.box, input.view, input.bias, input.width, input.height);
        output.caster = NativeShadowFrame::Project(input.view,
                NativeFrustumMath::Projection(true, output.box, true, 1u));
        if (!StoredWords(output, fixture.output)) {
            std::cerr << "native directional shadow far-point instructions changed\n";
            return false;
        }
    }
    return true;
}

bool TestNativeCascadeProducers() {
    using namespace foreverviewer;
    const auto splits = BuildNativePssmSplits();
    // Original 0055d370 instructions, x87 PC24, constructor defaults.
    const std::array<std::uint32_t, 20> expected{{
        0x42600000, 0x430c0000, 0xbe800000, 0x420c0000,
        0x41cacccd, 0x42700000, 0xbf1b26ca, 0x4211745d,
        0x41126666, 0x41d80000, 0xbf969697, 0x41fe1e1f,
        0x406ccccd, 0x41200000, 0xc0555555, 0x42055555,
        0x00000000, 0x40800000, 0xc0a00000, 0x41a00000}};
    std::array<std::uint32_t, 20> actual{};
    static_assert(sizeof(splits.values) == sizeof(actual));
    std::memcpy(actual.data(), splits.values.data(), sizeof(actual));
    if (splits.count != 5u || actual != expected) {
        std::cerr << "native PSSM split producer lost stored scale/offset arithmetic\n";
        return false;
    }
    for (const auto count : {0u, 1u, 2u, 3u, 6u, 7u, 0xffffffffu}) {
        NativePssmSettings settings;
        settings.shadowCount = count;
        const auto result = BuildNativePssmSplits(settings);
        const auto expectedCount = count == 3u ? 2u : count == 6u || count == 7u ? 5u : 1u;
        if (result.count != expectedCount ||
            result.values[0].farDistance != settings.distances[expectedCount - 1u]) return false;
    }
    // 009b1b71 uses >=, not >. Adjacent half extents straddle the boundary.
    const std::array<float, 3> half{{std::nextafter(32.0f, 0.0f), 32.0f,
                                    std::nextafter(32.0f, 100.0f)}};
    for (std::size_t i = 0; i < half.size(); ++i) {
        const auto texels = NativeShadowTexelsPerMeter({{half[i], half[i]}}, 512u, 512u);
        if (NativePssmSplitIsActive(texels, 112u, 4.0f) != (i != 0u)) {
            std::cerr << "native cascade density threshold changed\n";
            return false;
        }
    }
    const float bias = NativeShadowReceiverBias(
            0.2f, 0.05714285746216774f, 0.125f, 0.001f, 512u, 512u);
    std::uint32_t word;
    std::memcpy(&word, &bias, sizeof(word));
    if (word != 0x38c8b439u) {
        std::cerr << "native receiver bias lost projection-space rounding\n";
        return false;
    }
    return true;
}

bool TestNativeCasterFaceCulling() {
    using foreverviewer::NativeDirectionalShadowDisablesFaceCulling;
    for (std::uint32_t bit = 0; bit < 32u; ++bit) {
        const std::uint32_t unrelated = (1u << bit) & ~0x400u;
        if (NativeDirectionalShadowDisablesFaceCulling(unrelated) ||
            !NativeDirectionalShadowDisablesFaceCulling(unrelated | 0x400u)) {
            std::cerr << "forced caster culling did not follow requirement bit 10\n";
            return false;
        }
    }
    return !NativeDirectionalShadowDisablesFaceCulling(0xb003f800u) &&
            NativeDirectionalShadowDisablesFaceCulling(0xb0038480u) &&
            NativeDirectionalShadowDisablesFaceCulling(0x800b8d80u);
}

bool TestStadiumFlagShadowPoseTiming() {
    using foreverviewer::StadiumWarpFlagAnimationTiming;
    const auto first = StadiumWarpFlagAnimationTiming(
            "Stadium\\Media\\Material\\StadiumWarpFlagX.Material.Gbx");
    const auto last = StadiumWarpFlagAnimationTiming(
            "Stadium\\Media\\Material\\StadiumWarpFlagA.Material.Gbx");
    const auto middle = StadiumWarpFlagAnimationTiming(
            "Stadium\\Media\\Material\\StadiumWarpFlagM.Material.Gbx");
    const auto unrelated = StadiumWarpFlagAnimationTiming(
            "Stadium\\Media\\Material\\Other.Material.Gbx");
    if (!Near(first.period, 15.3887997f) ||
        !Near(first.initialPhase, 0.897000015f) ||
        !Near(last.period, 9.33228779f) ||
        !Near(last.initialPhase, 0.792400002f) ||
        !Near(middle.period, 10.0799999f) ||
        !Near(middle.initialPhase, 0.0f) ||
        !Near(unrelated.period, 1.0f) ||
        !Near(unrelated.initialPhase, 0.0f)) {
        std::cerr << "Stadium flag shadow timing differs from visible flag timing\n";
        return false;
    }
    return true;
}

bool TestNativeCollectionBiasPolicy() {
    using foreverviewer::NativeDefaultDirectionalShadowBias;
    using foreverviewer::NativeDirectionalShadowD16BiasUnits;
    using foreverviewer::NativeDirectionalShadowReceiverBias;
    const auto direct = NativeDirectionalShadowD16BiasUnits(
            "NVIDIA Corporation", "NVIDIA GeForce RTX 5060/PCIe/SSE2");
    const auto zink = NativeDirectionalShadowD16BiasUnits(
            "Mesa", "zink Vulkan 1.4(NVIDIA GeForce RTX 5060 (NVIDIA_PROPRIETARY))");
    if (!direct || !zink || *direct != 0.32767999172210693f ||
        *zink != 0.16383999586105347f || *zink * 2.0f != *direct ||
        NativeDirectionalShadowD16BiasUnits("Mesa", "llvmpipe") ||
        NativeDirectionalShadowD16BiasUnits("Mesa", "zink RADV") ||
        NativeDirectionalShadowD16BiasUnits("NVIDIA Corporation", "unknown")) {
        std::cerr << "D16 depth bias lost the native backend conversion\n";
        return false;
    }
    const auto stadium = NativeDefaultDirectionalShadowBias("Stadium");
    // ChallengeCreateSceneGraph sets group +36/+40 to 0.2/0.5. Native
    // B05 D16 draws 437,1077,1686,2047,2340 all capture slope bias 0.5.
    if (!Near(stadium.receiver, 0.2f) || !Near(stadium.slope, 0.5f) ||
        !Near(stadium.extra, 2.0f)) {
        std::cerr << "Stadium directional shadow group lost native bias policy\n";
        return false;
    }
    for (const auto collection : {"Alpine", "Speed", "Rally", "Island",
                                  "Bay", "Coast", "Highlands", ""}) {
        const auto defaults = NativeDefaultDirectionalShadowBias(collection);
        if (!Near(defaults.receiver, 1.0f) || !Near(defaults.slope, 0.75f) ||
            !Near(defaults.extra, 2.0f)) {
            std::cerr << "non-Stadium directional shadow defaults changed\n";
            return false;
        }
    }
    for (const float textureSize : {1280.0f, 4096.0f}) {
        const float bias = NativeDirectionalShadowReceiverBias(
                stadium.receiver, 24.0f, 1500.0f, textureSize);
        if (!Near(bias * textureSize * 1500.0f / 24.0f, 1.4f) ||
            !Near(NativeDirectionalShadowReceiverBias(
                          1.0f, 24.0f, 1500.0f, textureSize), bias * 5.0f) ||
            !Near(NativeDirectionalShadowReceiverBias(
                          0.0f, 24.0f, 1500.0f, textureSize), 0.0f)) {
            std::cerr << "receiver bias no longer follows native group scaling\n";
            return false;
        }
    }
    return true;
}

bool TestNativeExtraCasterBias() {
    const glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(7, 11, 13)) *
            glm::rotate(glm::mat4(1.0f), 0.7f, glm::vec3(0, 1, 0));
    for (const auto direction : {glm::vec3(1, 0, 0), glm::vec3(0, 1, 0),
                                glm::vec3(0, 0, -1),
                                glm::normalize(glm::vec3(2, 3, -4))}) {
        for (const auto flags : {0u, 0xffffu, 0x10000u, 0xffffffffu}) {
            for (const float bias : {0.0f, 2.0f, 3.5f}) {
                const auto actual = foreverviewer::NativeDirectionalShadowCasterModel(
                        model, direction, flags, bias);
                for (int column = 0; column != 4; ++column) {
                    const auto expected = model[column] -
                            (column == 3 && (flags & 0x10000u) != 0u
                                ? glm::vec4(direction * bias, 0.0f) : glm::vec4(0));
                    for (int row = 0; row != 4; ++row) {
                        if (!Near(actual[column][row], expected[row])) {
                            std::cerr << "extra caster bias lost flag, world space, or sign\n";
                            return false;
                        }
                    }
                }
            }
        }
    }
    return true;
}

bool TestClipDepthAndTextureOrigin() {
    const glm::mat4 projection = glm::mat4(1.0f);
    const glm::mat4 caster =
            foreverviewer::NativeDirectionalShadowCasterProjection(projection);
    for (float depth : {0.0f, 0.125f, 0.5f, 0.875f, 1.0f}) {
        const glm::vec4 nativeClip(-0.25f, 0.75f, depth, 1.0f);
        const glm::vec4 glClip = caster * nativeClip;
        const float storedDepth = 0.5f * (glClip.z / glClip.w + 1.0f);
        const float storedY = 0.5f * (glClip.y / glClip.w + 1.0f);
        if (!Near(storedDepth, depth) || !Near(storedY, 0.125f) ||
            !Near(glClip.x, nativeClip.x) || !Near(glClip.w, nativeClip.w)) {
            std::cerr << "caster and receiver depth/origin conventions differ\n";
            return false;
        }
    }
    return true;
}

bool TestNativeViewportFootprint() {
    using foreverviewer::NativeDirectionalShadowRasterProjection;
    using foreverviewer::NativeDirectionalShadowTextureProjection;
    for (const float size : {1280.0f, 4096.0f}) {
        const auto raster = NativeDirectionalShadowRasterProjection(
                glm::mat4(1.0f), size);
        const auto texture = NativeDirectionalShadowTextureProjection(
                glm::mat4(1.0f), size);
        for (const float w : {1.0f, 2.0f}) {
            for (const float x : {-1.0f, 0.0f, 1.0f}) {
                for (const float y : {-1.0f, 0.0f, 1.0f}) {
                    const glm::vec4 clip(x * w, y * w, 0.3f * w, w);
                    const auto gl = raster * clip;
                    const auto uv = texture * clip;
                    // Captured native viewport: x=1.5, y=N-0.5,
                    // width=N-2, height=-(N-2), depth=[0,1].
                    const float expectedX = 1.5f +
                            (size - 2.0f) * (x + 1.0f) * 0.5f;
                    const float expectedY = size - 0.5f -
                            (size - 2.0f) * (y + 1.0f) * 0.5f;
                    const float glX = 1.0f +
                            (size - 2.0f) * (gl.x / gl.w + 1.0f) * 0.5f;
                    const float glY = 1.0f +
                            (size - 2.0f) * (gl.y / gl.w + 1.0f) * 0.5f;
                    if (std::abs(glX - expectedX) > 0.0005f ||
                        std::abs(glY - expectedY) > 0.0005f ||
                        std::abs(uv.x / uv.w * size - expectedX) > 0.0005f ||
                        std::abs(uv.y / uv.w * size - expectedY) > 0.0005f ||
                        !Near(uv.z / uv.w, 0.3f) ||
                        !Near(0.5f * (gl.z / gl.w + 1.0f), 0.3f)) {
                        std::cerr << "shadow caster/receiver lost native viewport footprint\n";
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

bool TestNativePssmAxisSelection() {
    const glm::vec3 sun = glm::normalize(glm::vec3(0.2f, 0.9f, -0.38f));
    const glm::vec3 right(1.0f, 0.0f, 0.0f);
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    const auto view = foreverviewer::NativePssmShadowLightView(sun, right, up);
    const glm::vec3 expectedX = -glm::normalize(right - sun * glm::dot(right, sun));
    for (std::size_t column = 0; column < 3; ++column) {
        if (!Near(view[column][0], expectedX[column]) ||
            !Near(view[column][2], -sun[column])) {
            std::cerr << "PSSM did not choose the least-aligned camera axis\n";
            return false;
        }
    }
    return Near(view[3][0], 0.0f) && Near(view[3][1], 0.0f) &&
            Near(view[3][2], 0.0f) && Near(view[3][3], 1.0f);
}

bool TestNativeBaseShadowFrame() {
    using namespace foreverviewer;
    const glm::vec3 center(512.0f, 103.999053955f, 512.0f);
    const glm::vec3 half(1724.392578125f, 195.000732422f, 1249.391845703f);
    const NativeDirectionalShadowBounds casters{center - half, center + half};
    const NativeDirectionalShadowBounds grid{{0.0f, -128.0f, 0.0f}, {1024.0f, 384.0f, 1024.0f}};
    const std::vector<NativeShadowVpackerObject> objects{
            casters, NativeDirectionalShadowBounds{center - glm::vec3(1.0f), center + glm::vec3(1.0f)}};
    const auto receivers = NativeShadowVpackerAllBounds(objects, &grid, {2u, 3u, 2u});
    if (!receivers || receivers->minimum.y != -384.0f || receivers->maximum.y != 640.0f) {
        std::cerr << "base shadow lost the native loose-octree far receiver bounds\n";
        return false;
    }
    const auto view = NativeBaseShadowLightView(
            {0.284015536f, 0.641575575f, -0.712541938f}, center);
    const auto bounds = NativeBaseShadowVolume(casters, receivers, view);
    // In-process Shadow_ComputeDepthRangeAndBias input at native B05 start.
    const glm::vec3 expectedMin(-1954.338256836f, -981.018127441f, -1505.256713867f);
    const glm::vec3 expectedMax(1954.338256836f, 981.018127441f, 1698.256469727f);
    for (unsigned axis = 0u; axis < 3u; ++axis) {
        if (std::abs(bounds.minimum[axis] - expectedMin[axis]) > 0.001f ||
            std::abs(bounds.maximum[axis] - expectedMax[axis]) > 0.001f) {
            std::cerr << "base shadow volume differs from native capture\n";
            return false;
        }
    }
    auto projection = glm::ortho(bounds.minimum.x, bounds.maximum.x,
            bounds.minimum.y, bounds.maximum.y, -bounds.maximum.z, -bounds.minimum.z);
    for (unsigned column = 0u; column < 4u; ++column) {
        projection[column][1] = -projection[column][1];
        projection[column][2] *= -0.5f;
    }
    projection[3][2] += 0.5f;
    auto texture = NativeDirectionalShadowTextureProjection(projection * view, 4096.0f);
    const glm::vec3 extent = bounds.maximum - bounds.minimum;
    texture[3][2] -= NativeDirectionalShadowReceiverBias(
            0.2f, std::max(extent.x, extent.y), extent.z, 4096.0f);
    const std::array<float, 12> expectedRows{
            -0.000245185685344f, 0.000048597186833f, -0.000053972646128f, 0.648237109184f,
            0.0f, -0.000378577155061f, -0.000340872356901f, 0.714020371437f,
            -0.000088657521701f, -0.000200272494112f, 0.000222425165703f, 0.421798944473f};
    for (unsigned row = 0u; row < 3u; ++row) {
        for (unsigned column = 0u; column < 4u; ++column) {
            if (std::abs(texture[column][row] - expectedRows[row * 4u + column]) > 2e-7f) {
                std::cerr << "base world-to-shadow matrix differs from captured native state\n";
                return false;
            }
        }
    }
    const auto otherAxis = NativeBaseShadowLightView({-0.8f, -0.1f, -0.6f}, center);
    const glm::vec3 x(otherAxis[0][0], otherAxis[1][0], otherAxis[2][0]);
    const auto vertical = NativeBaseShadowLightView({0.0f, -1.0f, 0.0f}, center);
    if (glm::length(x - glm::vec3(-0.6f, 0.0f, 0.8f)) > 1e-6f ||
        !Near(vertical[0][0], -1.0f) || !Near(vertical[2][1], 1.0f)) {
        std::cerr << "base light frame lost a native stable-axis branch\n";
        return false;
    }
    return true;
}

bool TestNativeShadowVpackerBounds() {
    using namespace foreverviewer;
    const NativeDirectionalShadowBounds grid{{0, 0, 0}, {1024, 512, 1024}};
    const glm::uvec3 levels{2u, 3u, 2u};
    const NativeDirectionalShadowBounds outside{{-3000, -100, -2000}, {-2000, 100, -1000}};
    const std::vector<NativeShadowVpackerObject> rootOnly{outside};
    const auto root = NativeShadowVpackerAllBounds(rootOnly, &grid, levels);
    if (!root || root->minimum != outside.minimum || root->maximum != outside.maximum ||
        NativeShadowVpackerAllBounds({}, &grid, levels)) {
        std::cerr << "empty/root-only VPacker acquired a nonexistent packed box\n";
        return false;
    }
    const NativeDirectionalShadowBounds lowEdge{{0, 255, 511}, {0, 257, 513}};
    const NativeDirectionalShadowBounds highEdge{{1024, 255, 511}, {1024, 257, 513}};
    const NativeDirectionalShadowBounds tooLarge{{-4096, -4096, -4096}, {4096, 4096, 4096}};
    const auto grouped = NativeShadowVpackerAllBounds(
            {NativeShadowVpackerObject{lowEdge, tooLarge}}, &grid, levels);
    if (!grouped || grouped->minimum != tooLarge.minimum ||
        grouped->maximum != tooLarge.maximum) {
        std::cerr << "MIP packing must use the group box, not member bounds\n";
        return false;
    }
    if (NativeShadowVpackerAllBounds(
                {NativeShadowVpackerObject{lowEdge, std::nullopt, false}}, &grid, levels)) {
        std::cerr << "standalone packed MIP incorrectly incremented the physical-object count\n";
        return false;
    }
    if (!NativeShadowVpackerObjectIsPacked(lowEdge, grid, levels) ||
        NativeShadowVpackerObjectIsPacked(highEdge, grid, levels) ||
        NativeShadowVpackerObjectIsPacked(tooLarge, grid, levels)) {
        std::cerr << "native VPacker nearest-even boundary or root level changed\n";
        return false;
    }
    const auto view = NativeBaseShadowLightView({0, 0, -1}, {0, 0, 0});
    const NativeDirectionalShadowBounds casters{{-1, -2, -3}, {1, 2, 3}};
    const NativeDirectionalShadowBounds receivers{{-100, -200, -300}, {100, 200, 30}};
    const auto clipped = NativeBaseShadowVolume(casters, receivers, view);
    if (!Near(clipped.minimum.x, -1.0001f) || !Near(clipped.minimum.y, -2.0002f) ||
        !Near(clipped.minimum.z, -3.0003f) || std::abs(clipped.maximum.z - 35.0035f) > 1e-5f) {
        std::cerr << "base receiver bounds must extend only far Z\n";
        return false;
    }
    return true;
}

bool TestNativePssmCapturedBounds() {
    // Native B05 RACE camera and decoded global caster bounds. Expected
    // light-space bounds come from resolve draw 3918's captured matrices.
    const glm::vec3 sun(0.28401554f, 0.64157557f, -0.71254192f);
    const glm::vec3 right(0.0f, 0.0f, -1.0f);
    const glm::vec3 up(0.194229305f, 0.980956078f, 0.0f);
    const glm::vec3 forward(0.980956078f, -0.194229305f, 0.0f);
    const glm::vec3 position(262.200012207f, 29.509998322f, 432.0f);
    const auto view = foreverviewer::NativePssmShadowLightView(sun, right, up);
    const foreverviewer::NativeDirectionalShadowBounds casters{
            {-1212.3927f, -91.0016632f, -737.391846f},
            {2236.39258f, 298.999786f, 1761.39197f}};
    const std::array<float, 5> distances{140.0f, 60.0f, 27.0f, 10.0f, 4.0f};
    const std::array<glm::vec3, 5> expectedMin{{
            {-465.074731f, 379.804440f, -1352.559032f},
            {-377.121224f, 356.472612f, -1352.558957f},
            {-340.840499f, 344.140569f, -1352.558942f},
            {-322.150363f, 339.991873f, -1352.559020f},
            {-315.553868f, 337.175257f, -1352.558890f}}};
    const std::array<glm::vec3, 5> expectedMax{{
            {-116.224845f, 504.443701f, 373.710452f},
            {-227.294306f, 408.949718f, 285.680623f},
            {-273.110522f, 369.558384f, 249.368412f},
            {-296.712745f, 349.265981f, 230.662077f},
            {-305.042943f, 342.103907f, 224.059901f}}};
    const float tangent = std::tan(glm::radians(75.0f) * 0.5f);
    for (std::size_t split = 0; split < distances.size(); ++split) {
        const float far = distances[split];
        const float next = split + 1 < distances.size() ? distances[split + 1] : 0.0f;
        const float near = std::max(0.0f, next - (far - next) * 0.05f);
        foreverviewer::NativeDirectionalShadowBounds receivers{
                glm::vec3(1e10f), glm::vec3(-1e10f)};
        for (const float distance : {near + 0.2f, far + 0.2f}) {
            for (const float x : {-1.0f, 1.0f}) {
                for (const float y : {-1.0f, 1.0f}) {
                    const glm::vec3 corner = position + forward * distance +
                            right * (x * tangent * distance * 1280.0f / 960.0f) +
                            up * (y * tangent * distance);
                    const glm::vec3 light = glm::vec3(view * glm::vec4(corner, 1.0f));
                    receivers.minimum = glm::min(receivers.minimum, light);
                    receivers.maximum = glm::max(receivers.maximum, light);
                }
            }
        }
        const auto volume = foreverviewer::NativePssmShadowVolume(casters, receivers, view);
        for (std::size_t axis = 0; axis < 3; ++axis) {
            if (std::abs(volume.minimum[axis] - expectedMin[split][axis]) > 0.001f ||
                std::abs(volume.maximum[axis] - expectedMax[split][axis]) > 0.001f) {
                std::cerr << "PSSM volume differs from captured native bounds\n";
                return false;
            }
        }
    }
    return true;
}

bool TestHomogeneousProjection() {
    const glm::mat4 native(
            glm::vec4(0.4f, -0.2f, 0.1f, 0.05f),
            glm::vec4(-0.1f, 0.3f, 0.2f, 0.02f),
            glm::vec4(0.2f, 0.1f, -0.15f, 0.03f),
            glm::vec4(0.1f, -0.3f, 0.5f, 1.0f));
    const auto caster =
            foreverviewer::NativeDirectionalShadowCasterProjection(native);
    for (const glm::vec4 point : std::array<glm::vec4, 3>{
                 glm::vec4(0, 0, 0, 1), glm::vec4(1, 2, -1, 1),
                 glm::vec4(-1, 1, 2, 1)}) {
        const auto expected = native * point;
        const auto actual = caster * point;
        if (!Near(actual.x, expected.x) || !Near(actual.y, -expected.y) ||
            !Near(actual.w, expected.w) ||
            !Near(0.5f * (actual.z / actual.w + 1.0f),
                  expected.z / expected.w)) {
            std::cerr << "clip conversion lost a projection row or homogeneous W\n";
            return false;
        }
    }
    // Matrix conversion must not mutate the receiver's native coordinates.
    return Near(native[3][2], 0.5f) && Near(native[3][1], -0.3f);
}

} // namespace

int main() {
    // Original Shadow_RenderCaster producer and RenderVisual, exhaustively
    // replayed for all Nat16 IDs on both sides of the zone-state threshold.
    for (std::uint32_t id = 0u; id <= 0xffffu; ++id) {
        const bool acceptedByAtLeastOneNativeState =
                (id & 0x300u) == 0u && (id & 0x18u) == 0u;
        if (foreverviewer::NativeShadowShaderUnconditionallyRejected(id) ==
                    acceptedByAtLeastOneNativeState ||
            foreverviewer::NativeShadowShaderUnconditionallyRejected(id | 0xffff0000u) ==
                    acceptedByAtLeastOneNativeState) return 1;
    }
    if (foreverviewer::NativeShadowShaderUnconditionallyRejected(0x20u) ||
        !foreverviewer::NativeShadowShaderUnconditionallyRejected(0x0cu)) return 1;
    for (const std::uint32_t mode : {0u, 0x80000000u, 0xffffffffu})
        if (foreverviewer::NativeShadowReceiversIncludeOutside(mode)) return 1;
    for (const std::uint32_t mode : {1u, 2u, 7u, 0x7fffffffu})
        if (!foreverviewer::NativeShadowReceiversIncludeOutside(mode)) return 1;
    for (const std::uint32_t mode : {0u, 1u, 0x80000000u, 0xffffffffu})
        if (!foreverviewer::NativeDirectionalShadowPssmSkipsOutside(mode)) return 1;
    for (const std::uint32_t mode : {2u, 7u, 0x7fffffffu})
        if (foreverviewer::NativeDirectionalShadowPssmSkipsOutside(mode)) return 1;
    for (std::uint32_t level = 0u; level < 8u; ++level) {
        if (foreverviewer::NativeDirectionalShadowWorldMipLevel(false, level) != 0u ||
            foreverviewer::NativeDirectionalShadowWorldMipLevel(true, level) != level) return 1;
    }
    return TestNativeFrameInstructions() && TestNativeVolumeInstructions() && TestNativeShadowFarPoint() &&
                    TestNativeCascadeProducers() && TestNativeCasterFaceCulling() && TestStadiumFlagShadowPoseTiming() &&
                    TestNativeCollectionBiasPolicy() && TestNativeExtraCasterBias() &&
                    TestClipDepthAndTextureOrigin() &&
                    TestNativeViewportFootprint() && TestNativePssmAxisSelection() &&
                    TestNativePssmCapturedBounds() && TestNativeBaseShadowFrame() &&
                    TestNativeShadowVpackerBounds() && TestHomogeneousProjection()
            ? 0 : 1;
}
