#include "app/viewer/native_vehicle_shadow.h"
#include "app/viewer/native_vehicle_raster.h"

#include <cmath>
#include <cstring>
#include <iostream>

namespace {

bool TestRetainedVehicleBoxTransport() {
    // Desert RACE tree 0x239ad758, after native SetTree (00855190).
    const std::uint32_t bits[]{0xbba02400u, 0x3f615a9au, 0x3ce38dc0u,
            0x3f8563f6u, 0x3f64062eu, 0x4021c71cu};
    float values[6];
    std::memcpy(values, bits, sizeof values);
    forevervalidator::experimental::PhysicsSandboxRenderInstance instance;
    instance.vehicleShadowBoundsCenter = {values[0], values[1], values[2]};
    instance.vehicleShadowBoundsHalfExtents = {values[3], values[4], values[5]};
    instance.vehicleShadowBoundsMin = {
            values[0] - values[3], values[1] - values[4], values[2] - values[5]};
    instance.vehicleShadowBoundsMax = {
            values[0] + values[3], values[1] + values[4], values[2] + values[5]};
    instance.hasVehicleShadowBounds = true;
    const auto legacy = foreverviewer::NativeVehicleShadowLocalBox(instance);
    std::uint32_t legacyZ;
    std::memcpy(&legacyZ, &legacy.center.z, sizeof legacyZ);
    if (legacyZ == bits[2]) return false;
    instance.hasVehicleShadowAlignedBounds = true;
    const auto retained = foreverviewer::NativeVehicleShadowLocalBox(instance);
    const float actual[]{retained.center.x, retained.center.y, retained.center.z,
            retained.half.x, retained.half.y, retained.half.z};
    if (std::memcmp(actual, bits, sizeof bits) != 0) return false;
    instance.hasVehicleShadowAlignedBounds = false;
    instance.vehicleShadowBoundsMin = {-2.0f, -4.0f, -6.0f};
    instance.vehicleShadowBoundsMax = {4.0f, 8.0f, 12.0f};
    const auto fallback = foreverviewer::NativeVehicleShadowLocalBox(instance);
    return fallback.center == glm::vec3(1.0f, 2.0f, 3.0f) &&
            fallback.half == glm::vec3(3.0f, 6.0f, 9.0f);
}

bool Near(float actual, float expected, float tolerance,
          const char *message) {
    if (std::fabs(actual - expected) <= tolerance) return true;
    std::cerr << message << ": got " << actual << ", expected "
              << expected << '\n';
    return false;
}

bool TestBlurExpansionUsesTextureAndBorder() {
    constexpr auto opaqueVehicleViewport =
            foreverviewer::NativeOpaqueVehicleViewportOriginScale();
    constexpr auto vehicleMaterialViewport =
            foreverviewer::NativeMaterialViewportOriginScale(true);
    constexpr auto worldMaterialViewport =
            foreverviewer::NativeMaterialViewportOriginScale(false);
    constexpr auto screenMaterialViewport =
            foreverviewer::NativeMaterialViewportOriginScale(false, true);
    return Near(opaqueVehicleViewport.x, 1.0f, 1.0e-7f,
                "shared opaque vehicle viewport X origin changed") &&
           Near(opaqueVehicleViewport.y, 1.0f, 1.0e-7f,
                "shared opaque vehicle viewport Y origin changed") &&
           Near(vehicleMaterialViewport.x, 1.0f, 1.0e-7f,
                "vehicle material viewport X dispatch changed") &&
           Near(vehicleMaterialViewport.y, 1.0f, 1.0e-7f,
                "vehicle material viewport Y dispatch changed") &&
           Near(worldMaterialViewport.x, 63.0f / 64.0f, 1.0e-7f,
                "world material viewport X dispatch changed") &&
           Near(worldMaterialViewport.y, 63.0f / 64.0f, 1.0e-7f,
                "world material viewport Y dispatch changed") &&
           Near(screenMaterialViewport.x, 1.0f, 1.0e-7f,
                "screen material viewport X dispatch changed") &&
           Near(screenMaterialViewport.y, 1.0f, 1.0e-7f,
                "screen material viewport Y dispatch changed") &&
           Near(foreverviewer::NativeVehicleCommonViewportOriginScale,
                63.0f / 64.0f, 1.0e-7f,
                "common vehicle viewport origin changed") &&
           foreverviewer::NativeDirectionalVehicleShadowTextureSize == 512u &&
           foreverviewer::NativeDirectionalVehicleShadowViewportInset == 1u &&
           foreverviewer::NativeDirectionalVehicleShadowTextureSize -
                           2u * foreverviewer::
                                   NativeDirectionalVehicleShadowViewportInset ==
                   510u &&
           foreverviewer::NativeDirectionalVehicleShadowRasterBorder == 2u &&
           foreverviewer::NativeDirectionalVehicleShadowBlurBorder == 5u &&
           Near(foreverviewer::NativeShadowBlurScale(
                        foreverviewer::NativeDirectionalVehicleShadowTextureSize,
                        foreverviewer::NativeDirectionalVehicleShadowTextureSize,
                        foreverviewer::
                                NativeDirectionalVehicleShadowBlurBorder),
                512.0f / 507.0f, 1.0e-7f,
                "captured quality-four blur expansion changed") &&
           Near(foreverviewer::NativeShadowBlurScale(64u, 64u, 5u),
                64.0f / 59.0f, 1.0e-7f,
                "64-square shadow blur expansion changed") &&
           Near(foreverviewer::NativeShadowBlurScale(128u, 64u, 3u),
                128.0f / 61.0f, 1.0e-7f,
                "non-square shadow blur expansion changed") &&
           Near(foreverviewer::NativeShadowBlurScale(8u, 7u, 7u),
                2.0f, 1.0e-7f,
                "small shadow interior was not clamped to four pixels");
}

bool TestVehicleProjectorQualityBoundary() {
    const glm::vec4 stadiumProjector =
            foreverviewer::NativeVehicleProjectorUvScaleOffset(
                    {0.0f, 0.0f}, {2.0f, 3.0f});
    const glm::vec3 suspendedProjector =
            foreverviewer::NativeVehicleProjectorSuspensionTranslation(
                    -0.1375f);
    return foreverviewer::NativeDirectionalVehicleShadowSurfaceAttenuation &&
           Near(suspendedProjector.x, 0.0f, 1.0e-7f,
                "projector acquired an X correction") &&
           Near(suspendedProjector.y, 0.1375f, 1.0e-7f,
                "projector suspension translation changed") &&
           Near(suspendedProjector.z, 0.0f, 1.0e-7f,
                "projector retained a depth-strip correction") &&
           Near(stadiumProjector.x, -255.0f / 1024.0f, 1.0e-7f,
                "projector U row retained a vehicle-specific remap") &&
           Near(stadiumProjector.y, -85.0f / 512.0f, 1.0e-7f,
                "projector V row retained a vehicle-specific remap") &&
           Near(stadiumProjector.z, 0.5f + 0.5f / 512.0f, 1.0e-7f,
                "projector U inset changed") &&
           Near(stadiumProjector.w, 0.5f + 0.5f / 512.0f, 1.0e-7f,
                "projector V inset changed") &&
           Near(foreverviewer::NativeVehicleShadowReceiverDiffuse(
                        0.083900549f),
                0.74829835f, 1.0e-7f,
                "native receiver sun-facing diffuse changed") &&
           Near(foreverviewer::NativeVehicleShadowReceiverDiffuse(-0.25f),
                1.0f, 1.0e-7f,
                "native receiver back-facing diffuse changed") &&
           Near(foreverviewer::NativeVehicleShadowReceiverTextureBlend(
                        0.3f, 0.1f, 0.25f, true),
                0.65f, 1.0e-7f,
                "native diffuse add stage changed") &&
           Near(foreverviewer::NativeVehicleShadowReceiverTextureBlend(
                        0.3f, 0.1f, 0.25f, false),
                0.4f, 1.0e-7f,
                "normal-free texture-factor stage changed") &&
           Near(foreverviewer::NativeVehicleShadowReceiverTextureBlend(
                        0.8f, 0.4f, 0.5f, true),
                1.0f, 1.0e-7f,
                "native receiver add did not saturate") &&
           Near(foreverviewer::NativeDirectionalVehicleShadowFactor,
                0.8f, 1.0e-7f,
                "captured directional shadow factor changed") &&
           Near(foreverviewer::NativeDirectionalVehicleShadowClearAlpha,
                0.0f, 1.0e-7f,
                "captured directional shadow clear alpha changed") &&
           !foreverviewer::UsesVehicleContactShadowProjector(0u) &&
           foreverviewer::UsesVehicleContactShadowProjector(1u) &&
           foreverviewer::UsesVehicleContactShadowProjector(4u) &&
           foreverviewer::UsesVehicleContactShadowProjector(5u) &&
           !foreverviewer::UsesVehicleContactShadowProjector(6u) &&
           !foreverviewer::UsesDirectionalVehicleShadowProjector(0u) &&
           !foreverviewer::UsesDirectionalVehicleShadowProjector(1u) &&
           foreverviewer::UsesDirectionalVehicleShadowProjector(2u) &&
           foreverviewer::UsesDirectionalVehicleShadowProjector(4u) &&
           foreverviewer::UsesDirectionalVehicleShadowProjector(5u) &&
           !foreverviewer::DirectionalVehicleShadowNeedsShadowRecords(4u) &&
           foreverviewer::DirectionalVehicleShadowNeedsShadowRecords(5u) &&
           !foreverviewer::UsesDirectionalVehicleShadowProjector(6u) &&
           foreverviewer::NativeDirectionalVehicleShadowLayerCount(0u) ==
                   0u &&
           foreverviewer::NativeDirectionalVehicleShadowLayerCount(1u) ==
                   0u &&
           foreverviewer::NativeDirectionalVehicleShadowLayerCount(2u) ==
                   1u &&
           foreverviewer::NativeDirectionalVehicleShadowLayerCount(3u) ==
                   1u &&
           foreverviewer::NativeDirectionalVehicleShadowLayerCount(4u) ==
                   2u &&
           foreverviewer::NativeDirectionalVehicleShadowLayerCount(5u) ==
                   1u &&
           foreverviewer::NativeDirectionalVehicleShadowLayerCount(6u) ==
                   0u &&
           !foreverviewer::UsesPositionalVehicleShadowProjectors(0u) &&
           !foreverviewer::UsesPositionalVehicleShadowProjectors(1u) &&
           foreverviewer::UsesPositionalVehicleShadowProjectors(2u) &&
           foreverviewer::UsesPositionalVehicleShadowProjectors(3u) &&
           foreverviewer::UsesPositionalVehicleShadowProjectors(4u) &&
           foreverviewer::UsesPositionalVehicleShadowProjectors(5u) &&
           !foreverviewer::UsesFadedPositionalVehicleShadowProjectors(3u) &&
           foreverviewer::UsesFadedPositionalVehicleShadowProjectors(4u);
}

bool TestDirectionalLayersUseDistinctNativeCasterBoxes() {
    const int liveTree = 17;
    const int collisionCorpus = 29;
    return &foreverviewer::NativeDirectionalVehicleShadowLayerCaster(
                   liveTree, collisionCorpus, 2u, 0u) == &liveTree &&
           &foreverviewer::NativeDirectionalVehicleShadowLayerCaster(
                   liveTree, collisionCorpus, 2u, 1u) == &collisionCorpus &&
           &foreverviewer::NativeDirectionalVehicleShadowLayerCaster(
                   liveTree, collisionCorpus, 1u, 0u) == &collisionCorpus;
}

bool TestDirectionalCorpusRetainsAuthoredBox() {
    const int authoredCorpus = 23;
    const int suspendedCorpus = 31;
    return &foreverviewer::NativeDirectionalVehicleShadowCorpusCaster(
                   authoredCorpus, suspendedCorpus) == &authoredCorpus;
}

bool TestNativeContactShadowPresentation() {
    const glm::mat4 retained(1.0f);
    const glm::mat4 later(2.0f);
    const auto &pose = foreverviewer::NativeVehicleContactShadowSample(
            retained, &later);
    const auto &camera = foreverviewer::NativeVehicleContactShadowSample(
            retained, &later);
    if (&pose != &retained || &camera != &retained ||
        &foreverviewer::NativeVehicleContactShadowSample<glm::mat4>(
                retained, nullptr) != &retained) {
        std::cerr << "contact volume inherited the later effect presentation\n";
        return false;
    }
    const auto depth = foreverviewer::NativeVehicleContactShadowDepthScaleOffset(
            0.125f, 0.625f);
    const auto shifted = foreverviewer::NativeVehicleContactShadowDepthScaleOffset(
            3.0f, 2.0f, 256u);
    return Near(depth.x, 0.8f, 1.0e-7f,
                "contact fade lost the archived depth range") &&
           Near(depth.y, 0.4029296875f, 1.0e-7f,
                "contact fade retained a fitted origin or wheel lift") &&
           Near(-0.5f * depth.x + depth.y, 1.5f / 512.0f, 1.0e-7f,
                "contact NearZ missed the ramp guard") &&
           Near(0.75f * depth.x + depth.y, 1.0f + 1.5f / 512.0f, 1.0e-7f,
                "contact FarZ did not reach the white ramp endpoint") &&
           Near(3.0f * shifted.x + shifted.y, 0.5f + 1.5f / 256.0f, 1.0e-7f,
                "contact fade assumed a centered frustum or fixed ramp width");
}

bool TestNativeContactShadowFadePlane() {
    // A01 14.800 s: event 2219 retains the 14.790 s corpus transform.
    const glm::mat4 vehicle(
            {-0.998237729f, 0.039467201f, 0.044316839f, 0.0f},
            {0.039476536f, 0.999220312f, -0.000664845f, 0.0f},
            {-0.044308525f, 0.001085802f, -0.999017417f, 0.0f},
            {979.666625977f, 24.037799835f, 449.592498779f, 1.0f});
    const glm::mat4 archivedFrame(
            {1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f},
            {0.0f, -1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f});
    const auto local = glm::inverse(vehicle * archivedFrame);
    const auto depth = foreverviewer::NativeVehicleContactShadowDepthScaleOffset(
            0.125f, 0.625f);
    const glm::vec4 plane = glm::vec4(
            local[0][2], local[1][2], local[2][2], local[3][2]) * depth.x +
            glm::vec4(0.0f, 0.0f, 0.0f, depth.y);
    const glm::vec4 native(
            -0.03158123046f, -0.7993762493f, 0.00053187611f, 50.3181266785f);
    for (int component = 0; component < 4; ++component) {
        if (!Near(plane[component], native[component], 2.0e-5f,
                  "contact volume differs from native cF7")) return false;
    }
    return true;
}

bool TestNativeGroundEffectCameraSample() {
    const int sceneSample = 11;
    const int synchronousSample = 29;
    return &foreverviewer::NativeVehicleGroundEffectCameraSample(
                   sceneSample, &synchronousSample) ==
                   &synchronousSample &&
            &foreverviewer::NativeVehicleGroundEffectCameraSample<int>(
                    sceneSample, nullptr) == &sceneSample &&
            !foreverviewer::VehicleGroundEffectCanReuseSceneDepth(true) &&
            foreverviewer::VehicleGroundEffectCanReuseSceneDepth(false);
}

bool TestNativeReceiverFootprintSelection() {
    const glm::mat4 projector(1.0f);
    return foreverviewer::NativeVehicleShadowReceiverIntersectsFootprint(
                   {{0.0f, 0.0f, 0.0f}, {0.25f, 0.25f, 0.25f}},
                   projector) &&
            foreverviewer::NativeVehicleShadowReceiverIntersectsFootprint(
                    {{1.1f, 0.0f, 0.0f}, {0.2f, 0.25f, 0.25f}},
                    projector) &&
            !foreverviewer::NativeVehicleShadowReceiverIntersectsFootprint(
                    {{1.3f, 0.0f, 0.0f}, {0.2f, 0.25f, 0.25f}},
                    projector) &&
            !foreverviewer::NativeVehicleShadowReceiverIntersectsFootprint(
                    {{0.0f, -1.4f, 0.0f}, {0.25f, 0.25f, 0.25f}},
                    projector) &&
            foreverviewer::NativeVehicleShadowReceiverIntersectsFootprint(
                    {{0.0f, 0.0f, 4.0f}, {0.25f, 0.25f, 0.25f}},
                    projector);
}

bool TestReceiverCameraClipSelection() {
    const glm::mat4 clip(1.0f);
    return foreverviewer::ShadowBoxIntersectsClipVolume(
                   {{0.0f, 0.0f, 0.0f}, {0.25f, 0.25f, 0.25f}}, clip) &&
            foreverviewer::ShadowBoxIntersectsClipVolume(
                   {{1.1f, 0.0f, 0.0f}, {0.2f, 0.25f, 0.25f}}, clip) &&
            !foreverviewer::ShadowBoxIntersectsClipVolume(
                    {{1.3f, 0.0f, 0.0f}, {0.2f, 0.25f, 0.25f}}, clip) &&
            !foreverviewer::ShadowBoxIntersectsClipVolume(
                    {{0.0f, 0.0f, 4.0f}, {0.25f, 0.25f, 0.25f}}, clip) &&
            foreverviewer::ShadowBoxIntersectsClipVolume(
                    {{0.0f, 0.0f, 1.1f}, {0.25f, 0.25f, 0.2f}}, clip);
}

bool TestNativeVehicleMaterialCameraSample() {
    const glm::vec3 scenePosition{1.0f, 2.0f, 3.0f};
    const glm::vec3 synchronousPosition{4.0f, 5.0f, 6.0f};
    const glm::vec3 up{0.0f, 1.0f, 0.0f};
    const glm::mat3 hemi = foreverviewer::NativeVehicleHemiWorldToEye(
            {0.0f, 0.0f, 0.0f}, up, {0.0f, 0.0f, 2.0f});
    const glm::vec3 corpusCenter =
            foreverviewer::NativeVehicleHemiCorpusCenter(
                    {-1.0f, -2.0f, -3.0f}, {1.0f, 4.0f, 3.0f},
                    {-2.0f, -1.0f, -4.0f}, {2.0f, 3.0f, 4.0f},
                    true, true);
    const glm::vec3 collisionCenter =
            foreverviewer::NativeVehicleHemiCorpusCenter(
                    {-1.0f, -2.0f, -3.0f}, {1.0f, 4.0f, 3.0f},
                    {}, {}, true, false);
    const glm::vec3 visualCenter =
            foreverviewer::NativeVehicleHemiCorpusCenter(
                    {}, {}, {-2.0f, -1.0f, -4.0f}, {2.0f, 3.0f, 4.0f},
                    false, true);
    const glm::vec3 emptyCenter =
            foreverviewer::NativeVehicleHemiCorpusCenter(
                    {}, {}, {}, {}, false, false);
    const glm::vec3 solidCenter =
            foreverviewer::NativeVehicleHemiCorpusCenter(
                    {-1.0f, -2.0f, -3.0f}, {1.0f, 4.0f, 3.0f},
                    {-2.0f, -1.0f, -4.0f}, {2.0f, 3.0f, 4.0f},
                    true, true, true,
                    {2.38418579e-07f, 0.601160944f, 0.0937180519f});
    // B05 local RACE, 0 ms: PS cb2 rows 16..18 at native car draw 3959.
    const glm::vec3 worldCenter = glm::vec3(267.200012f, 26.2099991f, 432.0f) +
            glm::vec3(solidCenter.z, solidCenter.y, -solidCenter.x);
    const glm::mat3 nativeHemi = foreverviewer::NativeVehicleHemiWorldToEye(
            {262.200012f, 29.5099983f, 432.0f}, up, worldCenter);
    return &foreverviewer::NativeVehicleMaterialCameraSample(
                   scenePosition, &synchronousPosition) ==
                   &scenePosition &&
           &foreverviewer::NativeVehicleMaterialCameraSample<glm::vec3>(
                   scenePosition, nullptr) == &scenePosition &&
           Near(hemi[0][0], 1.0f, 1.0e-7f,
                "hemisphere camera right changed") &&
           Near(hemi[1][1], 1.0f, 1.0e-7f,
                "hemisphere camera up changed") &&
           Near(hemi[2][2], 1.0f, 1.0e-7f,
                "hemisphere camera forward changed") &&
           Near(solidCenter.y, 0.601160944f, 1.0e-7f,
                "hemisphere must prefer stored solid box over live children") &&
           Near(nativeHemi[0][2], 0.883632660f, 2.0e-6f,
                "native B05 hemisphere forward X mismatch") &&
           Near(nativeHemi[1][2], -0.468180954f, 2.0e-6f,
                "native B05 hemisphere forward Y mismatch") &&
           Near(nativeHemi[2][2], 0.0f, 1.0e-7f,
                "native B05 hemisphere forward Z mismatch") &&
           Near(corpusCenter.x, 0.0f, 1.0e-7f,
                "hemisphere corpus center X changed") &&
           Near(corpusCenter.y, 1.0f, 1.0e-7f,
                "hemisphere corpus center Y changed") &&
           Near(corpusCenter.z, 0.0f, 1.0e-7f,
                "hemisphere corpus center Z changed") &&
           Near(collisionCenter.y, 1.0f, 1.0e-7f,
                "hemisphere collision fallback changed") &&
           Near(visualCenter.y, 1.0f, 1.0e-7f,
                "hemisphere visual fallback changed") &&
           Near(glm::dot(emptyCenter, emptyCenter), 0.0f, 1.0e-7f,
                "hemisphere empty fallback changed");
}

bool TestNativeA01VehicleBoxAt90Milliseconds() {
    glm::mat4 owner(1.0f);
    owner[0] = {7.30629909e-05f, 4.79914015e-05f,
                -0.99999994f, 0.0f};
    owner[1] = {-0.00225304952f, 0.999997497f,
                4.78267903e-05f, 0.0f};
    owner[2] = {0.999997437f, 0.00225304579f,
                7.31945038e-05f, 0.0f};
    owner[3] = {171.255402f, 90.0969467f, 688.0f, 1.0f};
    const foreverviewer::NativeShadowBox local{
            {2.38418579e-07f, 0.601160944f, 0.0937180519f},
            {1.0671773f, 0.614972413f, 2.05237103f}};
    const auto world = foreverviewer::TransformNativeShadowBox(local, owner);
    return Near(world.center.x, 171.347763f, 3.0e-5f,
                "native world caster center X changed") &&
           Near(world.center.y, 90.6983185f, 3.0e-5f,
                "native world caster center Y changed") &&
           Near(world.center.z, 688.000061f, 7.0e-5f,
                "native world caster center Z changed") &&
           Near(world.half.x, 2.05382943f, 3.0e-6f,
                "native world caster half X changed") &&
           Near(world.half.y, 0.619646132f, 3.0e-6f,
                "native world caster half Y changed") &&
           Near(world.half.z, 1.06735682f, 3.0e-6f,
                "native world caster half Z changed");
}

bool TestLiveTreeSuppliesCenterAndExtent() {
    const foreverviewer::NativeShadowBox local{
            {1.0f, 2.0f, -1.0f}, {3.0f, 3.0f, 2.0f}};
    glm::mat4 owner(1.0f);
    owner[0] = {0.0f, 0.0f, -1.0f, 0.0f};
    owner[2] = {1.0f, 0.0f, 0.0f, 0.0f};
    owner[3] = {100.0f, 200.0f, 300.0f, 1.0f};
    const glm::vec3 liveMinimum{641.159f, 45.3327f, 687.869f};
    const glm::vec3 liveMaximum{645.690f, 48.4841f, 690.398f};
    const auto fitted = foreverviewer::NativeVehicleShadowBoxFromLiveTree(
            local, owner, liveMinimum, liveMaximum);
    return Near(fitted.center.x, 643.4245f, 1.0e-4f,
                "live tree shadow center X changed") &&
           Near(fitted.center.y, 46.9084f, 1.0e-4f,
                "live tree shadow center Y changed") &&
           Near(fitted.center.z, 689.1335f, 1.0e-4f,
                "live tree shadow center Z changed") &&
           Near(fitted.half.x, 2.0f, 1.0e-7f,
                "live tree shadow half X changed") &&
           Near(fitted.half.y, 3.0f, 1.0e-7f,
                "live tree shadow half Y changed") &&
           Near(fitted.half.z, 3.0f, 1.0e-7f,
                "live tree shadow half Z changed");
}

bool TestDirectionalReceiverCenterCache() {
    foreverviewer::NativeVehicleShadowCenterHistory history;
    glm::vec3 resolved{0.0f};
    for (std::uint64_t time = 9600u; time <= 9710u; time += 10u) {
        resolved = history.Observe(time, {static_cast<float>(time), 2.0f,
                                          3.0f});
    }
    if (!Near(resolved.x, 9660.0f, 1.0e-5f,
              "directional receiver center cache changed")) {
        return false;
    }
    const glm::vec3 sameTimePaint = history.Observe(
            9710u, {9711.0f, 2.0f, 3.0f});
    if (!Near(sameTimePaint.x, 9660.0f, 1.0e-5f,
              "target paint replaced the runtime shadow cache")) {
        return false;
    }
    const glm::vec3 jumped = history.Observe(
            10000u, {4.0f, 5.0f, 6.0f});
    if (!Near(jumped.x, 4.0f, 1.0e-5f,
              "shadow history gap retained a stale center")) {
        return false;
    }
    const glm::vec3 reset = history.Observe(
            100u, {7.0f, 8.0f, 9.0f});
    return Near(reset.x, 7.0f, 1.0e-5f,
                "backward shadow time did not reset center cache");
}

bool TestNativeA01VehicleVolumeAt10050Milliseconds() {
    glm::mat4 worldToShadow(1.0f);
    worldToShadow[0] = {0.100342579f, -0.0834771022f,
                        -0.991444886f, 0.0f};
    worldToShadow[1] = {0.0f, 0.996474147f,
                        -0.0839005485f, 0.0f};
    worldToShadow[2] = {0.994952977f, 0.00841879752f,
                        0.0999887809f, 0.0f};
    worldToShadow[3] = {-792.857727f, -57.3931808f,
                        375.333588f, 1.0f};
    const foreverviewer::NativeShadowBox caster{
            {446.888916f, 88.6815109f, 751.810181f},
            {2.34822226f, 0.958398938f, 1.50534129f}};
    const foreverviewer::NativeShadowBox receiver{
            {512.0f, 128.0f, 512.0f},
            {1024.0f, 512.0f, 1024.0f}};
    const auto frustum = foreverviewer::ComputeNativeVehicleShadowFrustum(
            caster, receiver, worldToShadow,
            foreverviewer::NativeDirectionalVehicleShadowTextureSize,
            foreverviewer::NativeDirectionalVehicleShadowTextureSize,
            foreverviewer::NativeDirectionalVehicleShadowBlurBorder);
    return Near(frustum.center.x, 0.0f, 8.0e-5f,
                "native frustum center X changed") &&
           Near(frustum.center.y, 0.0f, 8.0e-5f,
                "native frustum center Y changed") &&
           Near(frustum.half.x, 1.75063992f, 5.0e-6f,
                "native frustum half X changed") &&
           Near(frustum.half.y, 1.17530978f, 5.0e-6f,
                "native frustum half Y changed") &&
           Near(frustum.minimum.z, -2.584595f, 2.0e-4f,
                "native asymmetric near bound changed") &&
           Near(frustum.maximum.z, 1068.86084f, 2.0e-4f,
                "native receiver far bound changed") &&
           Near(frustum.center.z, 533.138123f, 2.0e-4f,
                "native asymmetric depth center changed") &&
           Near(frustum.half.z, 535.722717f, 2.0e-4f,
                "native asymmetric depth half changed");
}

} // namespace

int main() {
    if (!TestRetainedVehicleBoxTransport()) {
        std::cerr << "retained vehicle shadow-box transport changed\n";
        return 1;
    }
    constexpr auto projectorSampler =
            foreverviewer::NativeVehicleProjectorSampler();
    if (!projectorSampler.clampU || !projectorSampler.clampV ||
        !projectorSampler.linearMinification ||
        !projectorSampler.linearMagnification ||
        projectorSampler.linearMipInterpolation) {
        std::fprintf(stderr,
                     "contact projector sampler escaped captured state\n");
        return 1;
    }
    if (foreverviewer::NativeDirectionalVehicleShadowDistanceRampByte(0u) !=
                    255u ||
        foreverviewer::NativeDirectionalVehicleShadowDistanceRampByte(1u) !=
                    0u ||
        foreverviewer::NativeDirectionalVehicleShadowDistanceRampByte(256u) !=
                    74u ||
        foreverviewer::NativeDirectionalVehicleShadowDistanceRampByte(510u) !=
                    254u ||
        foreverviewer::NativeDirectionalVehicleShadowDistanceRampByte(511u) !=
                    255u ||
        foreverviewer::NativeDirectionalVehicleShadowDistanceRampByte(999u) !=
                    255u ||
        foreverviewer::NativeDirectionalVehicleShadowDistanceRampAlphaByte(
                0u) != 0u ||
        foreverviewer::NativeDirectionalVehicleShadowDistanceRampAlphaByte(
                1u) != 255u) {
        std::fprintf(stderr, "native receiver distance-ramp bytes changed\n");
        return 1;
    }
    // Native receivers' planes (vertex constant GbxVisualToShadow1I) and
    // projector rows (GbxVisualPrShadow1) on world-space receivers: Stadium
    // and Snow, with the caster's authored centers.
    struct FadeCase {
        glm::vec3 light, center;
        glm::vec2 uRow;
        glm::vec4 plane;
    };
    const FadeCase cases[] = {
            {{0.991445f, 0.0839005f, -0.0999888f}, {720.0f, 74.8112f, 404.706f},
             {-0.0230247f, -0.228303f}, {-0.0483073f, -0.00408798f, 0.00487187f, 33.183f}},
            {{0.992115f, 0.0838641f, -0.0931405f}, {1359.99f, 113.704f, 628.822f},
             {-0.016965f, -0.180708f}, {-0.038171f, -0.00322662f, 0.00358353f, 50.0953f}}};
    for (const FadeCase &fade : cases) {
        // The projector's half width from its u row (u spans 0..1).
        const float halfWidth = 0.5f / glm::length(fade.uRow);
        const glm::vec4 plane = foreverviewer::NativeDirectionalVehicleShadowDistanceFadePlane(
                fade.light, foreverviewer::NativeShadowBox{fade.center, glm::vec3(1.0f)}, halfWidth);
        // The fade at the center, and its scale, against the native plane's.
        const float nativeAtCenter = glm::dot(glm::vec3(fade.plane), fade.center) + fade.plane.w;
        const float atCenter = glm::dot(glm::vec3(plane), fade.center) + plane.w;
        if (!Near(glm::length(glm::vec3(plane)) / glm::length(glm::vec3(fade.plane)), 1.0f, 2.0e-3f,
                  "fade plane scale") ||
            !Near(atCenter, nativeAtCenter, 2.0e-3f, "fade at the caster center") ||
            !Near(glm::dot(glm::normalize(glm::vec3(plane)), glm::normalize(glm::vec3(fade.plane))), 1.0f,
                  1.0e-5f, "fade plane direction")) {
            std::fprintf(stderr, "native distance-fade plane changed\n");
            return 1;
        }
    }
    return TestVehicleProjectorQualityBoundary() &&
                   TestDirectionalCorpusRetainsAuthoredBox() &&
                   TestDirectionalLayersUseDistinctNativeCasterBoxes() &&
                   TestNativeContactShadowPresentation() &&
                   TestNativeContactShadowFadePlane() &&
                   TestNativeGroundEffectCameraSample() &&
                   TestNativeReceiverFootprintSelection() &&
                   TestReceiverCameraClipSelection() &&
                   TestNativeVehicleMaterialCameraSample() &&
                   TestBlurExpansionUsesTextureAndBorder() &&
                   TestNativeA01VehicleBoxAt90Milliseconds() &&
                   TestLiveTreeSuppliesCenterAndExtent() &&
                   TestDirectionalReceiverCenterCache() &&
                   TestNativeA01VehicleVolumeAt10050Milliseconds()
            ? 0 : 1;
}
