#include "app/viewer/standalone_lightmap_baker.h"
#include "app/viewer/native_world_grid_bounds.h"
#include "app/viewer/native_packed_geometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace sandbox = forevervalidator::experimental;

namespace {

bool Check(bool condition, const char *message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}

sandbox::PhysicsSandboxRenderMesh HorizontalQuad(
        float y, float halfExtent, bool upward) {
    sandbox::PhysicsSandboxRenderMesh mesh;
    mesh.hasNormals = true;
    mesh.hasUv0 = true;
    mesh.vertices.resize(4u);
    mesh.vertices[0].position = {-halfExtent, y, -halfExtent};
    mesh.vertices[1].position = { halfExtent, y, -halfExtent};
    mesh.vertices[2].position = { halfExtent, y,  halfExtent};
    mesh.vertices[3].position = {-halfExtent, y,  halfExtent};
    for (auto &vertex : mesh.vertices) {
        vertex.normal = {0.0f, upward ? 1.0f : -1.0f, 0.0f};
    }
    mesh.vertices[0].uv0 = {0.0f, 0.0f};
    mesh.vertices[1].uv0 = {1.0f, 0.0f};
    mesh.vertices[2].uv0 = {1.0f, 1.0f};
    mesh.vertices[3].uv0 = {0.0f, 1.0f};
    mesh.indices = upward
            ? std::vector<std::uint32_t>{0u, 2u, 1u, 0u, 3u, 2u}
            : std::vector<std::uint32_t>{0u, 1u, 2u, 0u, 2u, 3u};
    mesh.boundsMin = {-halfExtent, y, -halfExtent};
    mesh.boundsMax = { halfExtent, y,  halfExtent};
    return mesh;
}

sandbox::PhysicsSandboxRenderScene ReceiverScene(bool roof) {
    sandbox::PhysicsSandboxRenderScene scene;

    sandbox::PhysicsSandboxRenderMaterial receiver;
    sandbox::PhysicsSandboxMaterialBitmap preLight;
    preLight.samplerName = "PreLightGen";
    preLight.textureCoordinateIndex = 0u;
    receiver.bitmaps.push_back(preLight);
    scene.materials.push_back(receiver);
    sandbox::PhysicsSandboxRenderMaterial roofMaterial;
    roofMaterial.shaderRequirementFlags = 0x400u;
    scene.materials.push_back(roofMaterial);

    scene.meshes.push_back(HorizontalQuad(0.0f, 1.0f, true));
    if (roof) scene.meshes.push_back(HorizontalQuad(0.2f, 4.0f, false));

    // Native reserves a fixed 6x10 packed-geometry area. Fifty-one ordinary
    // blocks produce an 11x11 allocation whose partitions exercise the x87
    // round-to-nearest behavior rather than landing on exact boundaries.
    for (std::uint64_t identity = 1u; identity <= 51u; ++identity) {
        sandbox::PhysicsSandboxPreLightCorpus corpus;
        corpus.identity = identity;
        corpus.lightMapBlockCount = 1u;
        corpus.boundsMin = {-1.0f, 0.0f, -1.0f};
        corpus.boundsMax = { 1.0f, 0.0f,  1.0f};
        scene.preLightCorpuses.push_back(corpus);
    }
    sandbox::PhysicsSandboxPreLightCorpus warp;
    warp.identity = 52u;
    warp.lightMapBlockCount = 1u;
    warp.provenance.sceneObjectId = "Warp";
    scene.preLightCorpuses.push_back(warp);

    sandbox::PhysicsSandboxRenderInstance receiverInstance;
    receiverInstance.corpusIdentity = 31u;
    receiverInstance.meshIndex = 0u;
    receiverInstance.materialIndex = 0u;
    receiverInstance.visible = true;
    receiverInstance.castsShadows = true;
    receiverInstance.staticVisionCorpus = true;
    receiverInstance.occluderForLightMap = true;
    receiverInstance.renderLayer = sandbox::PhysicsSandboxRenderLayer::World;
    scene.instances.push_back(receiverInstance);

    if (roof) {
        sandbox::PhysicsSandboxRenderInstance roofInstance;
        roofInstance.meshIndex = 1u;
        roofInstance.materialIndex = 1u;
        roofInstance.visible = true;
        roofInstance.castsShadows = true;
        roofInstance.staticVisionCorpus = true;
        roofInstance.occluderForLightMap = true;
        roofInstance.renderLayer = sandbox::PhysicsSandboxRenderLayer::World;
        scene.instances.push_back(roofInstance);
    }
    return scene;
}

void ConfigureAlpha01Roof(
        sandbox::PhysicsSandboxRenderScene *scene, bool generatedTexCoord,
        bool outputAlpha = false, std::uint8_t alphaValue = 255u) {
    if (scene == nullptr || scene->materials.size() < 2u) return;
    auto &material = scene->materials[1u];
    material.shaderRequirementFlags |= 0x80u;
    if (outputAlpha) material.shaderRequirementFlags |= 0x100u;
    sandbox::PhysicsSandboxMaterialBitmap alpha;
    alpha.samplerName = "Diffuse";
    alpha.generatedUv = generatedTexCoord ? 0x000f8010u : 0u;
    alpha.textureCoordinateIndex = generatedTexCoord
            ? UINT32_MAX : 0u;
    alpha.textureIndex = 0u;
    material.bitmaps = {alpha};

    sandbox::PhysicsSandboxRenderTexture texture;
    texture.width = 1u;
    texture.height = 1u;
    texture.rgbaPixels = {255u, 255u, 255u, alphaValue};
    scene->textures = {texture};
}

std::vector<std::array<std::uint8_t, 2u>> CoveredValues(
        const foreverviewer::StandaloneLightMapBakeResult &result) {
    std::vector<std::array<std::uint8_t, 2u>> values;
    for (std::size_t texel = 0u;
         texel < result.coverageMask.size(); ++texel) {
        if (result.coverageMask[texel] == 0u) continue;
        const std::size_t index = texel * 4u;
        values.push_back({result.rgbaPixels[index + 0u],
                          result.rgbaPixels[index + 1u]});
    }
    return values;
}

bool TestSampleCounts() {
    return Check(
            foreverviewer::StandaloneLightMapAmbientSampleCount(0u) == 0u &&
            foreverviewer::StandaloneLightMapAmbientSampleCount(1u) == 256u &&
            foreverviewer::StandaloneLightMapAmbientSampleCount(2u) == 256u &&
            foreverviewer::StandaloneLightMapAmbientSampleCount(3u) == 256u &&
            foreverviewer::StandaloneLightMapAmbientSampleCount(4u) == 256u,
            "standalone packed light-map sample count is wrong");
}

bool TestNativeSpotSampleGridUsesX87Rounding() {
    return Check(
            foreverviewer::StandaloneLightMapSpotSampleGridSideForTesting(4u) ==
                            3u &&
            foreverviewer::StandaloneLightMapSpotSampleGridSideForTesting(9u) ==
                            5u &&
            foreverviewer::StandaloneLightMapSpotSampleGridSideForTesting(25u) ==
                            7u,
            "native spot sample grid did not use x87 round-to-nearest");
}

bool TestNativeSpotSamplePositionUsesX87Transform() {
    forevervalidator::experimental::PhysicsSandboxRenderLight light;
    light.imageRadius = 50.0f;
    light.position = {
            0x1.1d54aap+10f, 0x1.f53258p+7f, 0x1.2eac78p+6f};
    light.worldTransform.basisX = {
            0x1.491b54p-1f, -0x1.000002p-26f, 0x1.88371ap-1f};
    light.worldTransform.basisY = {
            -0x1.0c4a7ep-2f, 0x1.e11f66p-1f, 0x1.c23ea2p-3f};
    light.worldTransform.basisZ = {
            -0x1.708fcap-1f, -0x1.5e3a86p-2f, 0x1.35425ap-1f};
    light.worldTransform.translation = light.position;

    const auto position = foreverviewer::
            StandaloneLightMapSpotSamplePositionForTesting(
                    light, 7u, 3u, 4u);
    constexpr std::array<float, 3u> Expected{
            0x1.1c3d32p+10f, 0x1.0a4288p+8f, 0x1.3d5482p+6f};
    if (!Check(position == Expected,
               "spot sample position lost native transform stages")) {
        return false;
    }

    const auto positiveX = foreverviewer::
            StandaloneLightMapSpotSamplePositionForTesting(
                    light, 7u, 6u, 3u);
    if (!Check(
                positiveX == std::array<float, 3u>{
                        0x1.255d94p+10f, 0x1.f53258p+7f,
                        0x1.c7e200p+6f},
                "spot sample rotation was not spilled before translation")) {
        return false;
    }

    light.position = {
            0x1.1d3668p+10f, 0x1.f53258p+7f, 0x1.da2a6ep+9f};
    light.worldTransform.basisX = {
            -0x1.491b9ap-1f, -0x1.2bdbdcp-25f, 0x1.8836dcp-1f};
    light.worldTransform.basisY = {
            -0x1.0c4a56p-2f, 0x1.e11f64p-1f, -0x1.c23ef4p-3f};
    light.worldTransform.translation = light.position;
    const auto diagonal = foreverviewer::
            StandaloneLightMapSpotSamplePositionForTesting(
                    light, 7u, 5u, 1u);
    return Check(
            diagonal == std::array<float, 3u>{
                    0x1.1a0a10p+10f, 0x1.b68cecp+7f,
                    0x1.ea98e4p+9f},
            "spot sample affine add did not use binary32 stages");
}

bool TestNativeSlopeTextureUsesL16Values() {
    constexpr float InverseL16Maximum = 1.0f / 65535.0f;
    return Check(
            foreverviewer::StandaloneLightMapSlopeMipLevelForTesting(0u) ==
                            0.0f &&
            std::abs(foreverviewer::
                             StandaloneLightMapSlopeMipLevelForTesting(1u) -
                     63.0f * InverseL16Maximum) < 1.0e-9f &&
            std::abs(foreverviewer::
                             StandaloneLightMapSlopeMipLevelForTesting(7u) -
                     4095.0f * InverseL16Maximum) < 1.0e-8f &&
            foreverviewer::StandaloneLightMapSlopeMipLevelForTesting(11u) ==
                            1.0f,
            "native slope texture values were not decoded as L16");
}

bool TestSingleSampleLocalLightBypassesG16Accumulation() {
    // PlatformD1's StadiumspotStadePodium light lands immediately above the
    // blue A8 threshold at atlas texel (810, 777). Passing it through the
    // multisample G16R16 target first lands immediately below that threshold.
    constexpr float CapturedValue = 0.0589462f;
    const float direct = foreverviewer::
            StandaloneLightMapLocalLightAccumulationForTesting(
                    CapturedValue, 1u);
    const float multisample = foreverviewer::
            StandaloneLightMapLocalLightAccumulationForTesting(
                    CapturedValue, 49u);
    return Check(
            direct == CapturedValue && multisample != CapturedValue / 49.0f,
            "single-sample local light was stored in the G16 accumulation target");
}

bool TestAccumulationUnorm16RoundsTiesToEven() {
    constexpr float Maximum = 65535.0f;
    constexpr float InverseMaximum = 1.0f / Maximum;
    constexpr float Even = 11420.0f;
    constexpr float Odd = 11421.0f;
    const float evenTie = foreverviewer::
            StandaloneLightMapAccumulationUnorm16ForTesting(
                    (Even + 0.5f) / Maximum);
    const float oddTie = foreverviewer::
            StandaloneLightMapAccumulationUnorm16ForTesting(
                    (Odd + 0.5f) / Maximum);
    return Check(
            evenTie == Even * InverseMaximum &&
                    oddTie == (Odd + 1.0f) * InverseMaximum,
            "G16 accumulation did not round exact ties to even");
}

bool TestAccumulationUnorm16UsesMesaReciprocalExpansion() {
    // PlatformD1 atlas texel (1660, 1805), WarpStands sample 5. Native and
    // product shader values are both exactly 0x1.02c8f8p-4, but Mesa expands
    // the prior 433 G16 units by multiplying with a pre-rounded 1/65535.
    // Division is one ULP higher and incorrectly rounds the result to 518.
    constexpr float InverseMaximum = 1.0f / 65535.0f;
    const float previous = foreverviewer::
            StandaloneLightMapAccumulationUnorm16ForTesting(
                    433.0f * InverseMaximum);
    const float accumulated = foreverviewer::
            StandaloneLightMapAccumulationUnorm16ForTesting(
                    previous + 0x1.02c8f8p-4f * (1.0f / 49.0f));
    return Check(
            previous == 433.0f * InverseMaximum &&
                    accumulated == 517.0f * InverseMaximum,
            "G16 texture fetch did not use Mesa reciprocal expansion");
}

bool TestLocalLightUsesNativeAdditiveA8Blend() {
    // PlatformD1 captures distinguish the two directions in which MapAccum's
    // POW approximation moves an ideal half-byte result. The A8 conversion
    // must retain both rather than imposing one global tie rule.
    if (!Check(
                foreverviewer::StandaloneLightMapMapAccumA8ForTesting(
                        60u, 7967u, 1.5f) == 107u &&
                foreverviewer::StandaloneLightMapMapAccumA8ForTesting(
                        61u, 12079u, 1.5f) == 131u,
                "MapAccum POW did not reproduce captured half-byte results")) {
        return false;
    }
    constexpr std::uint16_t Accumulation = 12079u;
    constexpr std::array<std::uint8_t, 3u> Destination{{61u, 55u, 69u}};
    constexpr std::array<float, 3u> Color{{
            0x1.8p+0f, 0x1.79f9fcp+0f, 0x1.69696cp+0f}};
    constexpr std::array<std::uint8_t, 3u> Expected{{131u, 124u, 135u}};
    for (std::size_t channel = 0u; channel < Destination.size(); ++channel) {
        if (!Check(
                    foreverviewer::StandaloneLightMapMapAccumA8ForTesting(
                            Destination[channel], Accumulation,
                            Color[channel]) ==
                            Expected[channel],
                    "local light did not use native additive A8 blending")) {
            return false;
        }
    }
    return true;
}

bool TestLocalLightNormalizesWithShaderReciprocal() {
    // Two PlatformD1 receivers at multisample index 35. The shader's rsq/mul
    // sequence rounds both contributions down, while component-wise division
    // rounds them up into the next G16 value.
    constexpr std::array<std::array<float, 3u>, 2u> ToLight{{
            {{0x1.27ca26p+8f, 0x1.919eacp+9f, 0x1.0fa49p+10f}},
            {{-0x1.6650cp+7f, 0x1.919eacp+9f, 0x1.0a91f4p+10f}}}};
    constexpr std::array<std::array<float, 3u>, 2u> Expected{{
            {{0x1.b5f1bap-3f, 0x1.29515ep-1f, 0x1.92315p-1f}},
            {{-0x1.10680ep-3f, 0x1.31540ap-1f, 0x1.9550dp-1f}}}};
    for (std::size_t index = 0u; index < ToLight.size(); ++index) {
        if (!Check(
                    foreverviewer::
                                    StandaloneLightMapLocalLightIncomingForTesting(
                                            ToLight[index]) == Expected[index],
                    "local light did not preserve the pixel shader rsq/mul stages")) {
            return false;
        }
    }
    return true;
}

bool TestLocalLightUsesShaderDp3AndStagedAttenuation() {
    // PlatformD1 atlas texel (2010, 32), WarpStands sample 7. The native
    // ps_2_0 DP3 and staged MAD land just below a G16 half-unit boundary;
    // scalar dot products and division land just above it.
    constexpr std::array<float, 3u> ToLight{{
            0x1.7abcap+8f, 0x1.919d84p+9f, -0x1.f111f8p+9f}};
    constexpr std::array<float, 3u> Normal{{0.0f, 1.0f, 0.0f}};
    constexpr std::array<float, 3u> Direction{{
            0.0f, -1.0f, 0x1.1d511p-14f}};
    constexpr float Value = 0x1.86795ep-4f;
    const float actual = foreverviewer::
            StandaloneLightMapLocalLightValueForTesting(
                    ToLight, Normal, Direction, 2000.0f,
                    0x1.59e6f4p-1f, 0x1.25abdp-1f);
    return Check(
            actual == Value,
            "local light did not preserve the ps_2_0 DP3/MAD stages");
}

bool TestLocalLightUsesNativeNormalDotOrder() {
    // PlatformD1 atlas texel (1462, 937), StadiumspotBig sample 39. Native's
    // Y/Z/X normal DP3 is one ULP above X/Z/Y and advances the G16 target by
    // 690 rather than 689 units.
    constexpr std::array<float, 3u> ToLight{{
            0x1.33712ap+9f, 0x1.c7fd08p+6f, -0x1.8ecac4p+8f}};
    constexpr std::array<float, 3u> Normal{{
            0x1.c3d0ap-3f, 0x1.1d34c8p-1f, -0x1.8a183cp-1f}};
    constexpr std::array<float, 3u> Direction{{
            -0x1.708fcap-1f, -0x1.5e3a86p-2f, 0x1.35425ap-1f}};
    const float value = foreverviewer::
            StandaloneLightMapLocalLightValueForTesting(
                    ToLight, Normal, Direction, 0x1.77p+10f,
                    0x1.ee8dd4p-1f, 0x1.a367e4p-1f);
    const float accumulated = foreverviewer::
            StandaloneLightMapAccumulationUnorm16ForTesting(
                    25100.0f * (1.0f / 65535.0f) +
                    value * (1.0f / 49.0f));
    return Check(
            value == 0x1.07f3dep-1f &&
                    accumulated == 25790.0f * (1.0f / 65535.0f),
            "local light lost native normal DP3 reduction order");
}

bool TestLocalLightUsesNativeDistanceReductionOrder() {
    // PlatformD1 atlas texel (299, 2042), WarpStands sample 44. The native
    // accumulation shader reduces the distance DP3 as (Y^2 + Z^2) + X^2 and
    // advances the G16 target from 7020 to 7424 units. X/Z-first reduction
    // lands one unit lower.
    constexpr std::array<float, 3u> ToLight{{
            -0x1.8e3ed4p+8f, 0x1.919ef6p+9f, 0x1.a91af4p+9f}};
    constexpr std::array<float, 3u> Normal{{0.0f, 1.0f, 0.0f}};
    constexpr std::array<float, 3u> Direction{{
            -0x1.696512p-37f, -1.0f, -0x1.1d511p-14f}};
    const float value = foreverviewer::
            StandaloneLightMapLocalLightValueForTesting(
                    ToLight, Normal, Direction, 2000.0f,
                    0x1.59e6f4p-1f, 0x1.25abdp-1f);
    const float accumulated = foreverviewer::
            StandaloneLightMapAccumulationUnorm16ForTesting(
                    7020.0f * (1.0f / 65535.0f) +
                    value * (1.0f / 49.0f));
    return Check(
            value == 0x1.34ef5p-2f &&
                    accumulated == 7424.0f * (1.0f / 65535.0f),
            "local light lost native distance DP3 reduction order");
}

bool TestLocalLightDistanceReductionAvoidsFmaRegression() {
    // PlatformD1 atlas texel (166, 2024), StadiumspotBig sample 24. A fused
    // distance DP3 happens to match the other sample but crosses the opposite
    // G16 boundary here. The native staged reduction advances the target from
    // 1056 to 1110 units.
    constexpr std::array<float, 3u> ToLight{{
            0x1.30b0f8p+8f, 0x1.e33258p+7f, -0x1.c3a3b4p+9f}};
    constexpr std::array<float, 3u> Normal{{0.0f, 1.0f, 0.0f}};
    constexpr std::array<float, 3u> Direction{{
            -0x1.708fcap-1f, -0x1.5e3a86p-2f, 0x1.35425ap-1f}};
    const float value = foreverviewer::
            StandaloneLightMapLocalLightValueForTesting(
                    ToLight, Normal, Direction, 0x1.77p+10f,
                    0x1.ee8dd4p-1f, 0x1.a367e4p-1f);
    const float accumulated = foreverviewer::
            StandaloneLightMapAccumulationUnorm16ForTesting(
                    1056.0f * (1.0f / 65535.0f) +
                    value * (1.0f / 49.0f));
    return Check(
            value == 0x1.4dd168p-5f &&
                    accumulated == 1110.0f * (1.0f / 65535.0f),
            "local light distance DP3 regressed a non-fused boundary");
}

bool TestSampledLocalLightUsesNativeConeDotOrder() {
    // PlatformD1 atlas texel (330, 583), StadiumspotBig sample 30. The sampled
    // shader reduces its cone DP3 Y/Z/X; X/Z/Y crosses the G16 boundary and
    // leaves the final red channel one byte high.
    constexpr std::array<float, 3u> ToLight{{
            0x1.fe3e38p+8f, 0x1.014288p+8f, -0x1.aadeacp+7f}};
    constexpr std::array<float, 3u> Normal{{0.0f, 1.0f, 0.0f}};
    constexpr std::array<float, 3u> Direction{{
            -0x1.708fcap-1f, -0x1.5e3a86p-2f, 0x1.35425ap-1f}};
    const float value = foreverviewer::
            StandaloneLightMapLocalLightValueForTesting(
                    ToLight, Normal, Direction, 0x1.77p+10f,
                    0x1.ee8dd4p-1f, 0x1.a367e4p-1f);
    return Check(
            value == 0x1.545338p-2f,
            "sampled local light lost native cone DP3 reduction order");
}

bool TestDirectLocalLightPreservesShaderMultiplyOrder() {
    // PlatformD1 atlas texel (1983, 1872), StadePodium sample 0. The direct
    // A8 shader computes (diffuse * color) * cone using the raw transform
    // direction. The captured result adds 21 blue bytes on each duplicate.
    constexpr std::array<float, 3u> ToLight{{
            -0x1.786e58p+7f - 0x1.30d79ap+6f,
            0x1.de6e8p+6f - 0x1.2p+3f,
            0x1.cf725p+9f - 0x1.d46bcap+9f}};
    constexpr std::array<float, 3u> Normal{{0.0f, 1.0f, 0.0f}};
    constexpr std::array<float, 3u> Direction{{
            0x1.eca8p-2f, -0x1.abeef2p-1f, -0x1.0ed8d8p-2f}};
    constexpr float Inner = 0x1.a367e4p-1f;
    constexpr float Outer = 0x1.6a09e6p-1f;
    constexpr float Blue = 0x1.2187fp-1f;
    const float source = foreverviewer::
            StandaloneLightMapDirectLocalLightSourceForTesting(
                    ToLight, Normal, Direction, 700.0f, Inner, Outer, Blue);
    return Check(
            foreverviewer::StandaloneLightMapAdditiveA8ForTesting(
                    77u, source) == 98u,
            "direct local light did not preserve shader multiplication");
}

bool TestDirectLocalLightUsesNativeDotOrder() {
    // PlatformD1 atlas texel (108, 178), StadePodium sample 0. The direct A8
    // shader reduces its distance and cone DP3 instructions Y/Z/X. Other
    // scalar orders lose one green byte on each duplicate light.
    constexpr std::array<float, 3u> ToLight{{
            -0x1.39e38ep+8f, 0x1.ba6e82p+6f, 0x1.0802ap+6f}};
    constexpr std::array<float, 3u> Normal{{0.0f, 1.0f, 0.0f}};
    constexpr std::array<float, 3u> Direction{{
            0x1.10fc1ep-1f, -0x1.abeefp-1f, -0x1.0c3822p-3f}};
    const float source = foreverviewer::
            StandaloneLightMapDirectLocalLightSourceForTesting(
                    ToLight, Normal, Direction, 0x1.5ep+9f,
                    0x1.a367e4p-1f, 0x1.6a09e6p-1f, 1.0f);
    return Check(
            source == 0x1.7f6902p-3f,
            "direct local light lost native DP3 reduction order");
}

bool TestDirectLocalLightMatchesCapturedBlueSource() {
    // PlatformD1 atlas texel (1081, 1730), StadePodium sample 0. This capture
    // distinguishes Y/Z/X distance and cone reductions from the X/Z/Y order
    // used by the shader's normal DP3.
    constexpr std::array<float, 3u> ToLight{{
            -0x1.2d3d5cp+8f, 0x1.ba6e78p+6f, -0x1.11455p+6f}};
    constexpr std::array<float, 3u> Normal{{0.0f, 1.0f, 0.0f}};
    constexpr std::array<float, 3u> Direction{{
            0x1.10fc1ep-1f, -0x1.abeefp-1f, -0x1.0c3822p-3f}};
    const float source = foreverviewer::
            StandaloneLightMapDirectLocalLightSourceForTesting(
                    ToLight, Normal, Direction, 0x1.5ep+9f,
                    0x1.a367e4p-1f, 0x1.6a09e6p-1f, 0x1.2187fp-1f);
    return Check(
            source == 0x1.919156p-5f,
            "direct local light source differs from native shader capture");
}

bool TestRasterVertexNormalUsesShort4N() {
    // PlatformD1 receiver triangle 636 at atlas texel (915, 1120). The source
    // normals are truncated into the native SHORT4N vertex stream before the
    // light-map shader interpolates them.
    constexpr std::array<std::array<float, 3u>, 3u> Source{{
            {{0.0f, 0x1.abd5eap-1f, 0x1.178bc6p-1f}},
            {{0.0f, 0x1.d8ec76p-2f, 0x1.c5e2f2p-1f}},
            {{0x1.d8ec76p-3f, 0x1.d4ea76p-2f, 0x1.b6db6ep-1f}}}};
    constexpr std::array<std::array<float, 3u>, 3u> Expected{{
            {{0.0f, 0x1.abd358p-1f, 0x1.178a3p-1f}},
            {{0.0f, 0x1.d8ebb2p-2f, 0x1.c5df8cp-1f}},
            {{0x1.d8e3b2p-3f, 0x1.d4e3aap-2f, 0x1.b6db6ep-1f}}}};
    for (std::size_t index = 0u; index < Source.size(); ++index) {
        if (!Check(
                    foreverviewer::
                            StandaloneLightMapRasterVertexNormalForTesting(
                                    Source[index]) == Expected[index],
                    "receiver normal did not pass through native SHORT4N packing")) {
            return false;
        }
    }
    return true;
}

bool TestRasterVertexNormalUsesMesaReciprocalExpansion() {
    // PlatformD1 atlas texel (1537, 1957), Warp local-light sample 39. Mesa's
    // SSE vertex fetch multiplies SHORT4N values by a pre-rounded reciprocal.
    // Division differs for the third negative Y component and moves the
    // interpolated normal across the native G16 accumulation boundary.
    constexpr std::array<std::array<float, 2u>, 3u> Window{{
            {{0x1.806e7cp+10f, 0x1.e9b0b4p+10f}},
            {{0x1.806e7cp+10f, 0x1.e933dcp+10f}},
            {{0x1.805198p+10f, 0x1.e933dcp+10f}}}};
    constexpr std::array<float, 3u> SourceY{{
            -0x1.acd55ap-2f, -0x1.aed55ep-2f, -0x1.088412p-2f}};
    std::array<std::array<float, 3u>, 3u> expanded{};
    for (std::size_t vertex = 0u; vertex < expanded.size(); ++vertex) {
        expanded[vertex] = foreverviewer::
                StandaloneLightMapRasterVertexNormalForTesting(
                        {{0.0f, SourceY[vertex], 0.0f}});
    }
    if (!Check(
                expanded[2u][1u] == -0x1.08821p-2f,
                "SHORT4N fetch divided instead of multiplying by Mesa's "
                "reciprocal")) {
        return false;
    }
    const auto normal = foreverviewer::
            StandaloneLightMapLlvmPipeAffineVec3ForTesting(
                    Window, expanded, 1537, 1957);
    return Check(
            normal == std::array<float, 3u>{0.0f, -0x1.5ab1ep-2f, 0.0f},
            "SHORT4N reciprocal expansion did not match native normal "
            "interpolation");
}

bool TestRasterVertexNormalUsesClassicDeclaration() {
    constexpr std::array<float, 3u> Source{
            0.0f, 0x1.abd5eap-1f, 0x1.178bc6p-1f};
    const auto compressed = foreverviewer::
            StandaloneLightMapRasterVertexNormalForTesting(Source, 2u);
    const auto separateStream = foreverviewer::
            StandaloneLightMapRasterVertexNormalForTesting(Source, 0u);
    return Check(compressed == std::array<float, 3u>{
                         0.0f, 427.0f / 511.0f, 279.0f / 511.0f} &&
                         separateStream == Source &&
                         compressed != foreverviewer::
                                 StandaloneLightMapRasterVertexNormalForTesting(Source, 1u),
                 "receiver normal ignored classic DEC3N / separate FLOAT3 declarations");
}

bool TestProjectionMipSelectionSurvivesStaticCasterPrefilter() {
    return Check(foreverviewer::StandaloneLightMapProjectionMipFilteringForTesting() ==
                         std::array<float, 6u>{1.0f, 2.0f, 3.0f, 6.0f, 3.0f, 6.0f},
                 "static caster prefilter suppressed projection-specific MIP selection");
}

bool TestShadowDepthMemoizationIsBitExact() {
    std::vector<std::array<std::uint32_t, 2u>> samples;
    for (std::uint32_t index = 0u; index < 10000u; ++index) {
        const auto key = (index / 64u) % 32u + ((index / 17u) % 4u) * 32768u;
        samples.push_back({key, 0x3e000000u + key});
    }
    for (const auto threads : {1u, 4u}) {
        std::uint64_t computed = 0u;
        const auto result = foreverviewer::StandaloneLightMapDepthCacheForTesting(
                samples, threads, &computed);
        if (!Check(computed < samples.size(), "shadow cache never reused a computed depth"))
            return false;
        for (std::size_t i = 0u; i < samples.size(); ++i) {
            if (!Check(result[i] == samples[i][1],
                       "shadow depth cache changed bits across collisions or concurrent access"))
                return false;
        }
    }
    return true;
}

bool TestDirectReceiverUsesLlvmPipeRectanglePlanes() {
    // PlatformD1 atlas texel (1649, 281), direct local-light draw 223. The
    // A8 target enables llvmpipe's rectangle path, which recognizes this
    // adjacent triangle pair and builds one shared plane from (TL, BR, BL).
    // Building the equivalent plane from the first triangle changes a0 by
    // one ULP and leaves the direct-light green channel one byte too low.
    constexpr std::array<std::array<float, 2u>, 6u> Window{{
            {{0x1.9c7bc2p+10f, 0x1.1ee99p+8f}},
            {{0x1.9c4bf4p+10f, 0x1.1ee99p+8f}},
            {{0x1.9c4bf4p+10f, 0x1.ea20dp+7f}},
            {{0x1.9c4bf4p+10f, 0x1.ea20dp+7f}},
            {{0x1.9c7bc2p+10f, 0x1.ea20dp+7f}},
            {{0x1.9c7bc2p+10f, 0x1.1ee99p+8f}}}};
    constexpr std::array<std::array<float, 3u>, 6u> Normal{{
            {{0x1.08821p-2f, 0x1.edf3dcp-1f, 0.0f}},
            {{-0x1.d8e3b2p-3f, 0x1.f1f7e4p-1f, 0.0f}},
            {{-0x1.d8e3b2p-3f, 0x1.f1f7e4p-1f, 0.0f}},
            {{-0x1.d8e3b2p-3f, 0x1.f1f7e4p-1f, 0.0f}},
            {{0x1.08821p-2f, 0x1.edf3dcp-1f, 0.0f}},
            {{0x1.08821p-2f, 0x1.edf3dcp-1f, 0.0f}}}};
    const auto normal = foreverviewer::
            StandaloneLightMapLlvmPipeRectangleAffineVec3ForTesting(
                    Window, Normal, 1649, 281);
    if (!Check(
                normal == std::array<float, 3u>{
                                  -0x1.a7744p-6f, 0x1.f048ep-1f, 0.0f},
                "direct receiver did not preserve llvmpipe rectangle planes")) {
        return false;
    }

    constexpr std::array<float, 3u> Position{{
            0x1.563faep+2f, 0x1.15ea8ep+4f, 0x1.0846fap+7f}};
    constexpr std::array<float, 3u> LightPosition{{
            -0x1.777c4p+7f, 0x1.de6e8p+6f, 0x1.846da8p+6f}};
    constexpr std::array<float, 3u> Direction{{
            0x1.e0e376p-2f, -0x1.abeefp-1f, 0x1.233aacp-2f}};
    const std::array<float, 3u> toLight{{
            LightPosition[0u] - Position[0u],
            LightPosition[1u] - Position[1u],
            LightPosition[2u] - Position[2u]}};
    const auto directByte = [&](float color) {
        const float source = foreverviewer::
                StandaloneLightMapDirectLocalLightSourceForTesting(
                        toLight, normal, Direction, 700.0f,
                        0x1.a367e4p-1f, 0x1.6a09e6p-1f, color);
        return foreverviewer::StandaloneLightMapAdditiveA8ForTesting(
                0u, source);
    };
    return Check(
            directByte(0x1.666666p-1f) == 76u &&
                    directByte(0x1.5c8fc4p-1f) == 74u &&
                    directByte(0x1.2187fp-1f) == 61u,
            "rectangle interpolants did not reproduce the native direct "
            "source bytes");
}

bool TestNativeSlopeTextureUsesHardwareLodApproximation() {
    constexpr float LevelOne = 63.0f / 65535.0f;
    const float low = foreverviewer::
            StandaloneLightMapSlopeMipSampleForTesting(1.10196078f);
    const float high = foreverviewer::
            StandaloneLightMapSlopeMipSampleForTesting(1.60000002f);
    // Captured with a controlled D3D9 L16 mip-chain probe on the same native
    // rendering path. Exact log2 would instead produce 0.1400 and 0.6781.
    return Check(
            std::abs(low / LevelOne - 0.107157171f) < 2.0e-6f &&
                    std::abs(high / LevelOne - 0.640005052f) < 1.0e-5f,
            "native slope sampler did not reproduce hardware LOD selection");
}

bool TestNativeSlopeTextureUsesPixelQuadDerivatives() {
    // Base-depth values from the native 2x2 fragment quad containing
    // PlatformD1 shadow texel (1003, 250).
    const float sample = foreverviewer::
            StandaloneLightMapSlopeMipSampleFromQuadForTesting(
                    0.37636977434158325f, 0.37673071026802063f,
                    0.37688246369361877f);
    if (!Check(
            std::abs(sample - 0.00010343250323785469f) < 2.0e-7f,
            "native slope sampler used an infinitesimal derivative instead "
            "of the D3D pixel quad")) {
        return false;
    }

    struct CapturedPerspectiveQuad {
        std::array<float, 3u> depth;
        float slope;
    };
    constexpr std::array<CapturedPerspectiveQuad, 3u> PerspectiveQuads{{
            {{{0x1.a4b486p-2f, 0x1.a4a838p-2f, 0x1.a439fcp-2f}},
             0x1.5386bp-18f},
            {{{0x1.00a4dap-1f, 0x1.0032c4p-1f, 0x1.00b9cp-1f}},
             0x1.b96b7p-11f},
            {{{0x1.06d2d2p-1f, 0x1.0730dcp-1f, 0x1.06e3fcp-1f}},
             0x1.2be27p-11f}}};
    for (const CapturedPerspectiveQuad &quad : PerspectiveQuads) {
        const float slope = foreverviewer::
                StandaloneLightMapSlopeMipSampleFromQuadForTesting(
                        quad.depth[0u], quad.depth[1u], quad.depth[2u]);
        if (!Check(
                    slope == quad.slope,
                    "perspective slope sampler changed captured llvmpipe "
                    "coordinate staging")) {
            return false;
        }
    }

    // Captured from PlatformD1 directional sample 10 at shadow texel
    // (1161, 1035). The quad-aligned derivatives raise the R32F caster color
    // just above the receiver; the analytic triangle slope leaves it equal.
    constexpr std::array<float, 3u> DepthPlane{
            0x1.96da2p-4f, 0x1.3ad7d8p-11f, -0x1.b0cc44p-14f};
    const float directionalBias = foreverviewer::
            StandaloneLightMapOrthographicSlopeBiasForTesting(
                    DepthPlane, 1161, 1035);
    return Check(
            directionalBias == 0x1.50826ep-12f &&
                    0x1.61242ep-1f + directionalBias == 0x1.614e3ep-1f,
            "directional shadow slope did not use its fragment quad");
}

bool TestOrthographicTextureBiasFoldsBeforeViewRows() {
    // Captured from PlatformD1 directional sample 14. Applying the texture
    // bias after the projection matrix rounds c0.w four ULPs high and moves
    // this receiver from x=1190.999878 to the neighboring shadow texel.
    constexpr std::array<float, 3u> Center{
            0x1p+9f, 0x1.5f437ep+6f, 0x1.000002p+9f};
    constexpr std::array<float, 3u> Side{
            0x1.2ee0c4p-3f, -0.0f, -0x1.fa5eb6p-1f};
    constexpr std::array<float, 3u> Up{
            0x1.4d382p-1f, 0x1.818548p-1f, 0x1.8e9ee6p-4f};
    constexpr std::array<float, 3u> Dov{
            0x1.7d480ap-1f, -0x1.50ec92p-1f, 0x1.c81dbap-4f};
    const auto rows = foreverviewer::
            StandaloneLightMapOrthographicTextureRowsForTesting(
                    Center, Side, Up, Dov,
                    0x1.6b4424p+9f, 0x1.2f3cp+9f,
                    -0x1.868f28p+10f, 0x1.d319d2p-12f,
                    0x1.5bfb08p-11f);
    constexpr std::array<std::array<float, 4u>, 3u> Expected{{
            {{-0x1.aa784cp-14f, 0.0f, 0x1.647fcep-11f,
              0x1.a21e7p-3f}},
            {{-0x1.190a1ap-11f, -0x1.45269cp-11f,
              -0x1.503312p-14f, 0x1.bd8a98p-1f}},
            {{0x1.5bd87p-12f, -0x1.3360c4p-12f,
              0x1.a01e1ep-15f, 0x1.0d2f5p-1f}}}};
    if (!Check(rows == Expected,
               "orthographic texture rows changed captured float staging")) {
        return false;
    }
    constexpr std::array<float, 3u> Receiver{
            0x1.58039ap+9f, 0x1.b9a9bcp+6f, 0x1.48f144p+9f};
    const float projectedX =
            (((Receiver[0u] * rows[0u][0u] +
               Receiver[1u] * rows[0u][1u]) +
              Receiver[2u] * rows[0u][2u]) + rows[0u][3u]) *
            2048.0f;
    return Check(
            projectedX == 0x1.29bffep+10f &&
                    static_cast<int>(std::floor(projectedX)) == 1190,
            "orthographic texture bias selected the neighboring shadow texel");
}

bool TestPerspectiveReceiverBiasUsesHomogeneousDepth() {
    // Captured from the final StadiumspotBig sample on Nadeo PlatformD1.
    // The native sampling shader evaluates to 0.40199995 at this receiver;
    // treating the bias as a constant produces the false-shadowed 0.402615.
    const float depth = foreverviewer::
            StandaloneLightMapPerspectiveReceiverDepthForTesting(
                    715.90069580078125f, 44.315578460693359f,
                    0.00059950153809040785f,
                    0.0000008609342345089f);
    return Check(
            std::abs(depth - 0.40199995040893555f) < 1.0e-7f,
            "perspective receiver bias did not scale homogeneous depth");
}

bool TestSpotReceiverDepthUsesComposedShaderRow() {
    // PlatformD1 StadiumspotBig sample 31: the native c2 constant followed by
    // dp4 is one ULP below the stored shadow depth. Re-expanding the matrix
    // into light-space Z rounds up to equality and incorrectly blocks it.
    const float depth = foreverviewer::
            StandaloneLightMapSpotReceiverShaderDepthForTesting(
                    {{0x1.2p+8f, 0x1.f0c9ecp+3f, 0x1.cdff88p+7f}},
                    {{-0x1.c1eeeep+6f, 0x1.0a4288p+8f,
                      0x1.3d5484p+6f}},
                    {{0x1.708f92p-1f, -0x1.5e3a86p-2f,
                      0x1.3542ap-1f}},
                    0x1.0cd3fep+5f, 0x1.384e4cp-11f,
                    0x1.cb4594p-21f);
    return Check(
            depth == 0x1.072154p-2f,
            "spot receiver depth did not preserve composed shader dp4");
}

bool TestNativeShadowViewportLeavesClampBorderClear() {
    return Check(
            !foreverviewer::
                    StandaloneLightMapShadowViewportContainsForTesting(0, 1) &&
            !foreverviewer::
                    StandaloneLightMapShadowViewportContainsForTesting(2047, 1) &&
            !foreverviewer::
                    StandaloneLightMapShadowViewportContainsForTesting(1, 0) &&
            !foreverviewer::
                    StandaloneLightMapShadowViewportContainsForTesting(1, 2047) &&
            foreverviewer::
                    StandaloneLightMapShadowViewportContainsForTesting(1, 1) &&
            foreverviewer::
                    StandaloneLightMapShadowViewportContainsForTesting(2046, 2046),
            "native shadow viewport did not preserve its one-texel border");
}

bool TestShadowTextureBiasUsesResolvedSize() {
    constexpr std::array<std::array<float, 4u>, 4u> Rows{{
            {{1.0f, 0.0f, 0.0f, 0.0f}},
            {{0.0f, 1.0f, 0.0f, 0.0f}},
            {{0.0f, 0.0f, 1.0f, 0.0f}},
            {{0.0f, 0.0f, 0.0f, 1.0f}}}};
    for (const auto size : {2048u, 4096u, 8192u}) {
        const auto center = foreverviewer::
                StandaloneLightMapPerspectiveShadowTexturePixelForTesting(
                        {0.0f, 0.0f, 0.0f}, Rows, size);
        const auto edge = foreverviewer::
                StandaloneLightMapPerspectiveShadowTexturePixelForTesting(
                        {1.0f, 1.0f, 0.0f}, Rows, size);
        if (!Check(center == std::array<float, 2>{
                           size * 0.5f + 0.5f, size * 0.5f + 0.5f} &&
                           edge == std::array<float, 2>{size - 0.5f, 1.5f},
                   "shadow texture bias retained the old fixed 2048 dimensions"))
            return false;
    }
    return true;
}

bool TestNativeReceiverRasterUsesTopLeftEdges() {
    using Triangle = std::array<std::array<float, 2u>, 3u>;
    const Triangle excluded{{
            {2.5f, 0.0f}, {2.5f, 4.0f}, {1.5f, 4.0f}}};
    const Triangle included{{
            {2.5f, 4.0f}, {2.5f, 0.0f}, {3.5f, -1.0f}}};
    return Check(
            !foreverviewer::StandaloneLightMapRasterCoversForTesting(
                    excluded, 2, 2) &&
                    foreverviewer::StandaloneLightMapRasterCoversForTesting(
                            included, 2, 2),
            "native receiver raster covered both sides of a shared edge");
}

bool TestNativeDirectionalFramePreservesTopLeftOrientation() {
    using Triangle = std::array<std::array<float, 3u>, 3u>;
    // PlatformD1 directional sample 6. The tube edge lands 0.00122 pixels
    // left of the sample center in the native shadow target. Installing the
    // opposite transverse frame rotates it onto D3D9's excluded right edge;
    // the algebraically equivalent 180-degree frame wrongly makes it a left
    // edge and shadows atlas texel (221,1209).
    constexpr Triangle TubeEdge{{
            {{0x1.0749f8p+9f, 0x1.2p+6f, 0x1.08p+9f}},
            {{0x1.07625cp+9f, 0x1.2p+6f, 0x1.085b04p+9f}},
            {{0x1.07625cp+9f, 0x1.1p+7f, 0x1.085b04p+9f}}}};
    constexpr std::array<float, 3u> Center{
            0x1p+9f, 0x1.5f437ep+6f, 0x1.000002p+9f};
    constexpr std::array<float, 3u> Dov{
            0x1.50ec92p-1f, -0x1.c81dbap-4f, 0x1.7d480ap-1f};
    return Check(
            !foreverviewer::
                    StandaloneLightMapDirectionalRasterCoversForTesting(
                            TubeEdge, Center, Dov,
                            0x1.e5c368p+9f, 0x1.755f96p+7f,
                            -0x1.05158p+11f, 0x1.e462eep+9f,
                            1024, 915),
            "native directional frame changed right-edge ownership");
}

bool TestOrthographicRasterUsesShaderProjectedEdges() {
    using Triangle = std::array<std::array<float, 3u>, 3u>;
    // PlatformD1 directional sample 14. The shadow pixel lies just across
    // the analytic ray/triangle edge, but D3D9's projected 1/256-subpixel
    // raster assigns it to this adjacent platform triangle.
    constexpr Triangle PlatformEdge{{
            {{0x1.4ep+8f, 0x1.6c2718p+5f, 0x1.c00002p+7f}},
            {{0x1.4ep+8f, 0x1.6c271ap+5f, 0x1.ap+7f}},
            {{0x1.4cp+8f, 0x1.6774bap+5f, 0x1.ap+7f}}}};
    constexpr std::array<float, 3u> Center{
            0x1p+9f, 0x1.5f437ep+6f, 0x1.000002p+9f};
    constexpr std::array<float, 3u> Dov{
            0x1.7d480ap-1f, -0x1.50ec92p-1f, 0x1.c81dbap-4f};
    return Check(
            foreverviewer::StandaloneLightMapDirectionalRasterCoversForTesting(
                    PlatformEdge, Center, Dov,
                    0x1.6b4424p+9f, 0x1.2f3cp+9f,
                    -0x1.868f28p+10f, 0x1.554fbep+9f,
                    655, 1321),
            "orthographic raster rejected a shader-projected shared edge");
}

bool TestShadowRasterClipsBeforeViewportTransform() {
    using Triangle = std::array<std::array<float, 3u>, 3u>;
    using ShaderRows = std::array<std::array<float, 4u>, 4u>;
    // PlatformD1 directional sample 0, source triangle 190. Two vertices are
    // far below the shadow viewport. Mesa clips their D3D9 shader positions
    // before viewport conversion, moving the generated edge above texel 1490;
    // projecting the original triangle directly incorrectly covers it.
    constexpr Triangle Source190{{
            {{-0x1.82c518p+9f, -0x1.62abd6p+2f, 0x1.221544p+7f}},
            {{-0x1.82b994p+9f, 0x1.89983cp+7f, 0x1.21c57ap+7f}},
            {{-0x1.82f6bcp+9f, 0x1.89983cp+7f, 0x1.201dcep+7f}}}};
    constexpr ShaderRows CapturedRows{{
            {{-0x1.2ae67p-11f, 0.0f, 0x1.e3a16ep-11f, 0.0f}},
            {{0.0f, 0x1.989e6ap-7f, 0.0f, -0x1.2ad718p-1f}},
            {{0x1.20977ep-12f, 0.0f, 0x1.64b812p-13f,
              0x1.5fccdp-1f}},
            {{0.0f, 0.0f, 0.0f, 1.0f}}}};
    return Check(
            !foreverviewer::StandaloneLightMapD3DClipRasterCoversForTesting(
                    Source190, CapturedRows, 1612, 1490) &&
                    foreverviewer::
                            StandaloneLightMapD3DClipRasterCoversForTesting(
                                    Source190, CapturedRows, 1612, 1493),
            "shadow raster did not preserve pre-viewport frustum clipping");
}

bool TestPerspectiveRasterClipsAtNearPlane() {
    using Triangle = std::array<std::array<float, 3u>, 3u>;
    const Triangle crossingNearPlane{{
            {0.0f, 1.0f, 2.0f},
            {-2.0f, -1.0f, 0.5f},
            {2.0f, -1.0f, 0.5f}}};
    return Check(
            foreverviewer::
                    StandaloneLightMapPerspectiveRasterCoversForTesting(
                            crossingNearPlane, 1.0f, 10.0f, 1024, 1024),
            "perspective shadow raster discarded a near-clipped caster");
}

bool TestPerspectiveRasterKeepsSnappedNearEdge() {
    using Triangle = std::array<std::array<float, 3u>, 3u>;
    using ShaderRows = std::array<std::array<float, 4u>, 4u>;
    // PlatformD1 StadiumspotGlass sample 24, native shadow 1141 draw 3,
    // primitive 7. Fixed-point coverage keeps this clipped polygon, although
    // the unsnapped center ray intersects a few ULPs before the near plane.
    constexpr Triangle ClippedControlInterior{{
            {{0x1.7a453ep+4f, 0x1.8p+2f, 0x1.7d4966p+3f}},
            {{0x1.c9ff2cp+4f, 0x1.caa726p+2f, 0x1.16c0bcp+3f}},
            {{0x1.a64598p+4f, 0x1.fffffp-1f, 0x1.3ffa06p+3f}}}};
    constexpr ShaderRows CapturedRows{{
            {{0x1.513924p-2f, 0x1.adee6p-9f,
              0x1.e583ccp-2f, -0x1.afebcap+3f}},
            {{0x1.4ad29p-4f, 0x1.230c18p-1f,
              -0x1.ebeef2p-5f, -0x1.3a2fc8p+2f}},
            {{0x1.9e7b2ap-1f, -0x1.622784p-3f,
              -0x1.1f566p-1f, -0x1.b50a0ep+3f}},
            {{0x1.9e708ep-1f, -0x1.621e72p-3f,
              -0x1.1f4f04p-1f, -0x1.b4e2p+3f}}}};
    constexpr float Distance = 0x1.125ecp-8f;
    constexpr float NearDistance = 0x1.14be3cp-8f;
    constexpr float FarDistance = 0x1.51e384p+5f;
    return Check(
            foreverviewer::StandaloneLightMapD3DClipRasterCoversForTesting(
                    ClippedControlInterior, CapturedRows, 1283, 1315) &&
                    Distance < NearDistance &&
                    foreverviewer::
                            StandaloneLightMapShadowRasterDistanceAcceptedForTesting(
                                    true, Distance,
                                    NearDistance, FarDistance) &&
                    !foreverviewer::
                            StandaloneLightMapShadowRasterDistanceAcceptedForTesting(
                                    false, Distance,
                                    NearDistance, FarDistance),
            "perspective raster reapplied an analytic near-plane test");
}

bool TestPerspectiveDepthBiasSelectsShadowWinner() {
    using Triangle = std::array<std::array<float, 3u>, 3u>;
    const std::vector<Triangle> triangles{
            {{{{-1.0f, -1.0f, 4.0f}},
              {{1.0f, -1.0f, 6.0f}},
              {{0.0f, 1.0f, 5.0f}}}},
            {{{{-1.0f, -1.0f, 5.001f}},
              {{1.0f, -1.0f, 5.001f}},
              {{0.0f, 1.0f, 5.001f}}}}};
    float rawDistance = 0.0f;
    const std::uint32_t winner = foreverviewer::
            StandaloneLightMapPerspectiveShadowWinnerForTesting(
                    triangles, 1.0f, 10.0f, 1024, 1024,
                    &rawDistance);
    return Check(
            winner == 1u && std::abs(rawDistance - 5.001f) < 1.0e-5f,
            "perspective D24 slope bias did not select the native winner");
}

bool TestPerspectiveEqualDepthPreservesSubmissionOrder() {
    using Triangle = std::array<std::array<float, 3u>, 3u>;
    // D3D9's LESS depth function leaves the first submitted primitive in an
    // equal D24 tie. VPacker group sorting is tested separately below.
    const Triangle surface{{
            {{-1.0f, -1.0f, 4.0f}},
            {{1.0f, -1.0f, 4.0f}},
            {{0.0f, 1.0f, 4.0f}}}};
    const std::vector<Triangle> triangles{surface, surface};
    const std::uint32_t winner = foreverviewer::
            StandaloneLightMapPerspectiveShadowWinnerForTesting(
                    triangles, 1.0f, 10.0f, 1024, 1024, nullptr);
    return Check(
            winner == 0u,
            "perspective equal-depth tie did not preserve native submission order");
}

bool TestLlvmPipeD24PolygonOffsetPreservesAdjacentWinner() {
    using Triangle = std::array<std::array<float, 3u>, 3u>;
    using ShaderRows = std::array<std::array<float, 4u>, 4u>;
    // Native PlatformD1 shadow stage 5082. At the first texel the glow and
    // receiver tie; at the adjacent receiver sample Mesa's independently
    // calculated polygon-offset gradient makes the receiver one D24 unit
    // nearer. Reusing the attribute depth-plane gradient loses that bit.
    constexpr ShaderRows Rows{{
            {{0x1.029d26p-1f, -0x1.2d6c2p+0f, -0x1.e72828p-3f,
              0x1.73d68ap+5f}},
            {{-0x1.1586c2p-1f, -0x1.d08a9cp-2f, 0x1.184088p+0f,
              -0x1.30f132p+8f}},
            {{0x1.a4ec1cp-1f, 0x1.feadaep-3f, 0x1.0625c2p-1f,
              -0x1.7f8972p+9f}},
            {{0x1.a4e156p-1f, 0x1.fea09ap-3f, 0x1.061f0cp-1f,
              -0x1.7f7f04p+9f}}}};
    constexpr Triangle Glow{{
            {{538.322876f, 142.055740f, 595.808594f}},
            {{539.469360f, 143.403137f, 595.808533f}},
            {{536.980713f, 145.268524f, 592.698364f}}}};
    constexpr Triangle ReceiverFirst{{
            {{536.849365f, 144.198135f, 593.245911f}},
            {{538.358337f, 142.873276f, 595.253906f}},
            {{538.673645f, 143.244125f, 595.253906f}}}};
    constexpr Triangle ReceiverAdjacent{{
            {{538.673645f, 143.244125f, 595.253906f}},
            {{537.121155f, 144.517670f, 593.245911f}},
            {{536.849365f, 144.198135f, 593.245911f}}}};
    const auto depth = [&](const Triangle &triangle, int x, int y) {
        return foreverviewer::
                StandaloneLightMapLlvmPipeBiasedD24ForTesting(
                        triangle, Rows, x, y);
    };
    const std::uint32_t glowFirst = depth(Glow, 1544, 1708);
    const std::uint32_t receiverFirst =
            depth(ReceiverFirst, 1544, 1708);
    const std::uint32_t glowAdjacent = depth(Glow, 1524, 1787);
    const std::uint32_t receiverAdjacent =
            depth(ReceiverAdjacent, 1524, 1787);
    constexpr Triangle G4800Glow{{
            {{236.191406f, 65.9442749f, 645.677124f}},
            {{236.191467f, 64.5968781f, 644.53064f}},
            {{239.301636f, 62.7314949f, 647.019287f}}}};
    constexpr Triangle G4800Self{{
            {{238.754074f, 63.8018723f, 647.150635f}},
            {{236.746063f, 65.1267395f, 645.641724f}},
            {{236.746063f, 64.7558746f, 645.326355f}}}};
    constexpr ShaderRows G4800NativeRows{{
            {{0x1.e72818p-3f, 0x1.3f4c0ap+0f, -0x1.2c00f6p-2f,
              0x1.c1d248p+5f}},
            {{-0x1.184088p+0f, 0x1.69198cp-2f, 0x1.39a4c2p-1f,
              -0x1.54dc58p+7f}},
            {{-0x1.0625c2p-1f, -0x1.a519a6p-4f, -0x1.b4b278p-1f,
              0x1.5b7846p+9f}},
            {{-0x1.061f0cp-1f, -0x1.a50edep-4f, -0x1.b4a74ap-1f,
              0x1.5b6ff2p+9f}}}};
    const std::uint32_t g4800Glow =
            foreverviewer::StandaloneLightMapLlvmPipeBiasedD24ForTesting(
                    G4800Glow, G4800NativeRows, 1286, 1733);
    const std::uint32_t g4800Self =
            foreverviewer::StandaloneLightMapLlvmPipeBiasedD24ForTesting(
                    G4800Self, G4800NativeRows, 1286, 1733);
    return Check(
            glowFirst == 0x00fff34fu && receiverFirst == 0x00fff34fu &&
                    glowAdjacent == 0x00fff25fu &&
                    receiverAdjacent == 0x00fff25eu &&
                    g4800Glow == 0x00fff5a2u &&
                    g4800Self == 0x00fff5a2u,
            "llvmpipe D24 polygon offset lost the adjacent native winner");
}

bool TestPerspectiveDepthUsesShaderInterpolation() {
    using Triangle = std::array<std::array<float, 3u>, 3u>;
    // Native PlatformD1 shadow 5007 at (1319, 1735). Float cancellation in
    // the D3D vertex shader makes the receiver triangle nearer in D24 even
    // though its linear shadow color depth is greater than the glow layer.
    const Triangle glow{{
            {{627.808594f, 121.944275f, 634.322876f}},
            {{627.808533f, 120.596878f, 635.469360f}},
            {{624.698364f, 118.731491f, 632.980713f}}}};
    const Triangle receiver{{
            {{626.739990f, 121.466507f, 634.743958f}},
            {{627.253906f, 121.126740f, 634.358276f}},
            {{625.245911f, 119.801872f, 632.849365f}}}};
    constexpr std::array<float, 3u> Position{
            626.718079f, 121.732971f, 615.584167f};
    constexpr std::array<float, 3u> Side{
            0.182541877f, -0.957147241f, -0.224828094f};
    constexpr std::array<float, 3u> Up{
            0.840103388f, 0.270614535f, -0.470100045f};
    constexpr std::array<float, 3u> AuthoredDov{
            0.511955619f, -0.102797382f, 0.852838814f};
    const float glowDepth = foreverviewer::
            StandaloneLightMapPerspectiveRasterDepthForTesting(
                    glow, Position, Side, Up, AuthoredDov,
                    0.767403722f, 0.00447675213f, 44.7764816f,
                    1319, 1735);
    const float receiverDepth = foreverviewer::
            StandaloneLightMapPerspectiveRasterDepthForTesting(
                    receiver, Position, Side, Up, AuthoredDov,
                    0.767403722f, 0.00447675213f, 44.7764816f,
                    1319, 1735);

    sandbox::PhysicsSandboxRenderLight light;
    light.direction = {0.511955678f, -0.102797389f, 0.852838874f};
    light.worldTransform.basisZ = {
            AuthoredDov[0u], AuthoredDov[1u], AuthoredDov[2u]};
    const auto preserved = foreverviewer::
            StandaloneLightMapPreservedSpotDovForTesting(light);
    return Check(
            receiverDepth < glowDepth &&
                    std::abs(glowDepth - 0.99982375f) < 2.0e-6f &&
                    std::abs(receiverDepth - 0.99982041f) < 2.0e-6f &&
                    preserved == AuthoredDov,
            "perspective shadow depth bypassed native shader rounding");
}

bool TestPerspectiveDepthComposesObjectTransformBeforeShaderDp4() {
    using Triangle = std::array<std::array<float, 3u>, 3u>;
    // Native PlatformD1 shadow 5018 at (964, 1267). The two adjacent CP
    // meshes share a large translated object matrix. Native composes that
    // matrix with WorldToClip before the vertex shader dp4; projecting their
    // already-rounded world vertices reverses the D24 winner.
    const Triangle self{{
            {{29.3888111f, 4.68061399f, 9.62810516f}},
            {{29.3891392f, 5.30392504f, 9.17930222f}},
            {{29.6030769f, 4.71328259f, 8.35918427f}}}};
    const Triangle blocker{{
            {{29.4480495f, 3.77408814f, 7.13700342f}},
            {{29.4480515f, 3.24137592f, 7.52065897f}},
            {{28.9993496f, 4.83570814f, 9.73441887f}}}};
    sandbox::PhysicsSandboxTransform transform;
    transform.basisX = {0.0f, 0.0f, 1.0f};
    transform.basisY = {0.0f, 1.0f, 0.0f};
    transform.basisZ = {-1.0f, 0.0f, 0.0f};
    transform.translation = {864.0f, 112.0f, 608.0f};
    constexpr std::array<float, 3u> Position{
            853.096f, 118.132f, 611.705f};
    constexpr std::array<float, 3u> Side{
            0.806552f, -0.590162f, -0.03439f};
    constexpr std::array<float, 3u> Up{
            0.577452f, 0.79893f, -0.168105f};
    constexpr std::array<float, 3u> Dov{
            0.127552f, 0.116751f, 0.984936f};
    const float selfDepth = foreverviewer::
            StandaloneLightMapPerspectiveTransformedRasterDepthForTesting(
                    self, transform, Position, Side, Up, Dov,
                    0.767404f, 0.00351055f, 35.1125f, 964, 1267);
    const float blockerDepth = foreverviewer::
            StandaloneLightMapPerspectiveTransformedRasterDepthForTesting(
                    blocker, transform, Position, Side, Up, Dov,
                    0.767404f, 0.00351055f, 35.1125f, 964, 1267);
    return Check(
            blockerDepth < selfDepth &&
                    std::abs(selfDepth - 0.999961406f) < 3.0e-6f &&
                    std::abs(blockerDepth - 0.999959486f) < 3.0e-6f,
            "perspective shadow depth projected rounded world vertices");
}

bool TestPerspectiveDepthClipsBeforeTriangleSetup() {
    using Triangle = std::array<std::array<float, 3u>, 3u>;
    using ShaderRows = std::array<std::array<float, 4u>, 4u>;
    // PlatformD1 StadiumspotGlass sample 0, shadow draw 5, primitive 34.
    // Vertex 0 lies just behind the near plane. Native Mesa clips the
    // homogeneous position and t0.x before setup, producing a nearer D24
    // value and replacing draw 4 at shadow texel (1116,1951). Setting up the
    // original triangle instead yields 0x1.ff5c82p-1 / 0x1.280ecp-4.
    constexpr Triangle Local{{
            {{0x1.fffe2p+1f, 0x1p+0f, 0x1.ffe7p+1f}},
            {{0x1.fffeacp+0f, 0x1.ffffbcp-1f, 0x1.fff32cp+1f}},
            {{0x1.fffe8p+0f, 0x1.ffffb6p-1f, 0x1.c0017p+4f}}}};
    sandbox::PhysicsSandboxTransform transform;
    transform.translation = {0x1.4p+7f, 0x1p+4f, 0x1.8p+7f};
    constexpr std::array<float, 3u> Position{
            0x1.46dd94p+7f, 0x1.42bf4ep+4f, 0x1.8bdc5ep+7f};
    constexpr std::array<float, 3u> Side{
            -0x1.f14778p-9f, -0x1.745e7ep-8f, 0x1.fffcfp-1f};
    constexpr std::array<float, 3u> Up{
            -0x1.64e724p-3f, 0x1.f828b8p-1f, 0x1.4529c6p-8f};
    constexpr std::array<float, 3u> Dov{
            -0x1.f84856p-1f, -0x1.621e6ep-3f,
            -0x1.2e82fap-8f};
    constexpr float Slope = 0x1.bb730ap+0f;
    constexpr float NearZ = 0x1.514e0cp-9f;
    constexpr float FarZ = 0x1.9bd4dap+4f;
    const float rasterDepth = foreverviewer::
            StandaloneLightMapPerspectiveTransformedRasterDepthForTesting(
                    Local, transform, Position, Side, Up, Dov,
                    Slope, NearZ, FarZ, 1116, 1951);
    constexpr ShaderRows Rows{{
            {{0x1.1f1356p-9f, 0x1.adee8ap-9f,
              -0x1.27911ep-1f, 0x1.b37e7p+1f}},
            {{-0x1.9c1322p-4f, 0x1.230c18p-1f,
              0x1.776db4p-9f, -0x1.058298p+1f}},
            {{-0x1.f8554p-1f, -0x1.62278p-3f,
              -0x1.2e8ab8p-8f, 0x1.082a1ap+2f}},
            {{-0x1.f84856p-1f, -0x1.621e6ep-3f,
              -0x1.2e82fap-8f, 0x1.084d8p+2f}}}};
    const float colorDepth = foreverviewer::
            StandaloneLightMapPerspectiveShadowColorDepthForTesting(
                    Local, Rows, NearZ, FarZ, 1116, 1951);
    if (rasterDepth != 0x1.ff5642p-1f ||
        colorDepth != 0x1.252c2ep-4f) {
        std::cerr << std::hexfloat << "rasterDepth=" << rasterDepth
                  << " colorDepth=" << colorDepth << std::defaultfloat
                  << '\n';
    }
    return Check(
            rasterDepth == 0x1.ff5642p-1f &&
                    colorDepth == 0x1.252c2ep-4f,
            "perspective shadow setup bypassed homogeneous clipping");
}

bool TestClippedPerspectiveSlopeUsesHelperLanes() {
    using ClipVertices = std::array<std::array<float, 5u>, 3u>;
    // PlatformD1 StadiumspotInflatableRadiosity local 180, caster instance
    // 6670 at shadow texel (1257,1151). The covered fragment is on a clipped
    // edge, so one derivative lane lies outside the polygon. llvmpipe still
    // runs that lane as a pixel-shader helper and extrapolates the clipped
    // attribute plane. Treating it as uncovered zeroes the slope term,
    // producing 0x1.29cceep-3 and falsely shadowing atlas (1294,1559).
    constexpr ClipVertices Vertices{{
            {{0x1.7649p-1f, -0x1.40dfe2p+0f, 0x1.57c1c2p+2f,
              0x1.57e132p+2f, 0x1.bfd8dep-3f}},
            {{0x1.8c29cp-1f, 0x1.94519ap+0f, -0x1.e09bd4p+0f,
              -0x1.dfee96p+0f, -0x1.3911aap-4f}},
            {{0x1.1bc3p+0f, 0x1.fc1c98p+0f, -0x1.a6229ap+0f,
              -0x1.a576d6p+0f, -0x1.12faa8p-4f}}}};
    const float depth = foreverviewer::
            StandaloneLightMapClippedPerspectiveShadowWithSlopeForTesting(
                    Vertices, 1257, 1151);
    if (depth != 0x1.30169ep-3f) {
        std::cerr << std::hexfloat << "clippedSlopeDepth=" << depth
                  << std::defaultfloat << '\n';
    }
    return Check(
            depth == 0x1.30169ep-3f && depth > 0x1.2b348cp-3f,
            "clipped perspective slope omitted pixel-shader helper lanes");
}

bool TestPerspectiveShadowColorUsesAttributePlanes() {
    using Triangle = std::array<std::array<float, 3u>, 3u>;
    using ShaderRows = std::array<std::array<float, 4u>, 4u>;
    // Native PlatformD1 shadow 5018 at (1031,1305), draw 1, primitive 25.
    // The R32F color is perspective-correct t0.x, sampled at the integer
    // llvmpipe fragment coordinate. Recomputing view Z from the ray produces
    // 0x1.3d628cp-1 instead of the captured 0x1.3d6264p-1.
    constexpr Triangle Local{{
            {{27.772428512573242f, 7.128740310668945f,
              11.795001029968262f}},
            {{27.772432327270508f, 6.596026420593262f,
              12.1786527633667f}},
            {{28.407567977905273f, 6.801819324493408f,
              12.466012001037598f}}}};
    constexpr ShaderRows Rows{{
            {{0x1.624baap-4f, 0x1.89bf42p-1f,
              0x1.0c6464p+0f, -0x1.449142p+4f}},
            {{-0x1.fd7296p-3f, 0x1.0a8462p+0f,
              -0x1.7c82fp-1f, 0x1.7ea594p+1f}},
            {{0x1.f5590ap-1f, 0x1.de421p-4f,
              -0x1.551fdcp-3f, -0x1.008724p+2f}},
            {{0x1.f54c34p-1f, 0x1.de35d2p-4f,
              -0x1.55172p-3f, -0x1.0046p+2f}}}};
    const float depth = foreverviewer::
            StandaloneLightMapPerspectiveShadowColorDepthForTesting(
                    Local, Rows, 0x1.d48c9cp-9f, 0x1.1e0976p+5f,
                    1031, 1305);
    if (!Check(
                depth == 0x1.3d6264p-1f,
                "perspective shadow color bypassed llvmpipe attribute planes")) {
        return false;
    }

    // PlatformD1 StadiumPlatformAuventAlpha, shadow 404 draw 9 primitive 35.
    // Its union clipmask is zero, so Mesa sends the original vertex order
    // directly to setup. The native UV is exactly on the staged UNORM8
    // alpha-test boundary.
    constexpr Triangle UnclippedWorld{{
            {{0x1.0dddd8p+5f, 0x1.051b4p+5f, 0x1.8c3f0ep+9f}},
            {{0x1.1669f8p+5f, 0x1.08p+5f, 0x1.8c3f0ep+9f}},
            {{0x1.05c788p+5f, 0x1.3a511cp+5f, 0x1.8c3f0ep+9f}}}};
    constexpr ShaderRows UnclippedRows{{
            {{0x1.d5f754p-1f, 0x1.6d91bcp-26f,
              0x1.180ae8p+0f, -0x1.c4f3c8p+9f}},
            {{0x1.7f1eecp-2f, 0x1.5785d2p+0f,
              -0x1.4179d2p-2f, 0x1.55da34p+2f}},
            {{0x1.76bdb6p-1f, -0x1.6419c6p-2f,
              -0x1.3a71c2p-1f, 0x1.6b5b4ap+9f}},
            {{0x1.708fcap-1f, -0x1.5e3a8ap-2f,
              -0x1.35426p-1f, 0x1.737d1cp+9f}}}};
    constexpr std::array<std::array<float, 2u>, 3u> UnclippedUv{{
            {{0x1.f6777cp-1f, 0x1.aea4fep-1f}},
            {{0x1.f67778p-1f, 0x1.682274p-1f}},
            {{0x1.d19912p-3f, 0x1.96008cp-1f}}}};
    const auto unclippedUv = foreverviewer::
            StandaloneLightMapClippedPerspectiveUvForTesting(
                    UnclippedWorld, UnclippedRows, UnclippedUv, 995, 1708);
    if (!Check(
                unclippedUv[0u] == 0x1.b477c0p-1f &&
                        unclippedUv[1u] == 0x1.9335c0p-1f,
                "unclipped perspective alpha rotated the setup vertices")) {
        std::cerr << std::hexfloat << "unclippedUv=" << unclippedUv[0u]
                  << ',' << unclippedUv[1u] << std::defaultfloat << '\n';
        return false;
    }

    // PlatformD1 StadiumspotGlass sample 27, draw 4, primitive 26. The
    // triangle crosses the clip volume. Mesa clips the vertex-shader depth
    // attribute before constructing the perspective planes; using the three
    // original vertices produces 0x1.212196p-3 instead.
    constexpr Triangle ClippedLocal{{
            {{0x1.5822p-5f, 0x1.85b55cp+0f, 0.0f}},
            {{0x1.5822p-5f, 0x1.85b55cp+0f, 0x1p+5f}},
            {{0x1.e2496ep-1f, 0x1.fffffap+0f, 0x1p+5f}}}};
    constexpr std::array<std::array<float, 4u>, 5u> ClippedRows{{
            {{0x1.1f1356p-9f, 0x1.adee8ap-9f,
              -0x1.27911ep-1f, 0x1.6d8918p+2f}},
            {{-0x1.9c1322p-4f, 0x1.230c18p-1f,
              0x1.776db4p-9f, -0x1.994e1cp+1f}},
            {{-0x1.f8554p-1f, -0x1.62278p-3f,
              -0x1.2e8ab8p-8f, 0x1.07f89p+2f}},
            {{-0x1.f84856p-1f, -0x1.621e6ep-3f,
              -0x1.2e82fap-8f, 0x1.081a4p+2f}},
            {{-0x1.46ca64p-5f, -0x1.caf5b4p-8f,
              -0x1.8812dap-13f, 0x1.56169cp-3f}}}};
    const float clippedDepth = foreverviewer::
            StandaloneLightMapClippedPerspectiveScalarForTesting(
                    ClippedLocal, ClippedRows, 690, 1684);
    if (!Check(
                clippedDepth == 0x1.212192p-3f,
                "perspective shadow color did not clip its attribute")) {
        std::cerr << std::hexfloat << "clippedDepth=" << clippedDepth
                  << std::defaultfloat << '\n';
        return false;
    }
    // PlatformD1 StadiumspotGlass sample 26, shadow 3062, draw 5,
    // primitive 4. Wined3D selects GL's first-vertex convention, so Mesa keeps
    // polygon vertex 0 first when it emits the clipped fan. The resulting UV
    // lies exactly on the staged UNORM8 alpha-test boundary.
    constexpr Triangle Draw5Local{{
            {{0x1.e2497p-1f, 0x1.80003cp+1f, 0.0f}},
            {{0x1.e24968p-1f, 0x1.80003cp+1f, 0x1p+5f}},
            {{0x1.e2496ep-1f, 0x1.fffffap+0f, 0x1p+5f}}}};
    constexpr ShaderRows Draw5Rows{{
            {{0x1.1f1356p-9f, 0x1.adee8ap-9f,
              -0x1.27911ep-1f, 0x1.54e778p+2f}},
            {{-0x1.9c1322p-4f, 0x1.230c18p-1f,
              0x1.776db4p-9f, -0x1.994de8p+1f}},
            {{-0x1.f8554p-1f, -0x1.62278p-3f,
              -0x1.2e8ab8p-8f, 0x1.07f99p+2f}},
            {{-0x1.f84856p-1f, -0x1.621e6ep-3f,
              -0x1.2e82fap-8f, 0x1.081b4p+2f}}}};
    constexpr std::array<std::array<float, 2u>, 3u> Draw5Uv{{
            {{0x1.8000ecp+2f, 0x1.bc1f9p-4f}},
            {{0x1.8000b2p+1f, 0x1.bc1f4p-4f}},
            {{0x1.7ffec8p+1f, 0x1.0e9abp-9f}}}};
    const auto clippedUv = foreverviewer::
            StandaloneLightMapClippedPerspectiveUvForTesting(
                    Draw5Local, Draw5Rows, Draw5Uv, 690, 1684);
    if (!Check(
                clippedUv[0u] == 0x1.3f6b26p+2f &&
                        clippedUv[1u] == 0x1.35d9bp-4f,
                "perspective shadow alpha did not clip its UV attribute")) {
        std::cerr << std::hexfloat << "clippedUv=" << clippedUv[0u] << ','
                  << clippedUv[1u] << std::defaultfloat << '\n';
        return false;
    }

    // PlatformD1 WarpStands sample 39, draw 175, primitive 101. Its caster
    // lies two ULPs in front of the receiver. The captured fitted near plane
    // is one ULP above the value produced by prematurely re-adding retained
    // VPacker objects, making this a precise regression for the R32F row.
    constexpr Triangle WarpWorld{{
            {{208.0f, 48.0f, 0x1.e0ac22p+9f}},
            {{208.0f, 40.0f, 0x1.e0ac22p+9f}},
            {{224.0f, 0x1.400002p+5f, 0x1.e0ac22p+9f}}}};
    constexpr ShaderRows WarpRows{{
            {{0x1.4e45a4p+0f, -0x1.fad9bap-9f,
              0x1.305e10p-5f, -0x1.5941dep+9f}},
            {{0x1.93e9ap-4f, 0x1.f07e52p+1f,
              -0x1.83b174p+1f, 0x1.2bb144p+11f}},
            {{0x1.12ad64p-4f, -0x1.7cfe44p+0f,
              -0x1.07a5c0p+1f, 0x1.3f850cp+11f}},
            {{0x1.b03754p-6f, -0x1.2bc11ap-1f,
              -0x1.9edc34p-1f, 0x1.e9f004p+10f}}}};
    const float warpDepth = foreverviewer::
            StandaloneLightMapPerspectiveShadowColorDepthForTesting(
                    WarpWorld, WarpRows,
                    0x1.dd1902p+9f, 0x1.893fp+10f, 697, 1319);
    if (warpDepth != 0x1.591cf4p-2f) {
        std::cerr << std::hexfloat << "warpDepth=" << warpDepth
                  << std::defaultfloat << '\n';
    }
    return Check(
            warpDepth == 0x1.591cf4p-2f,
            "perspective shadow color lost the captured fitted depth row");
}

bool TestPerspectiveCoverageComposesObjectTransformBeforeShaderDp4() {
    using Triangle = std::array<std::array<float, 3u>, 3u>;
    // PlatformD1 shadow 4922, draw 26, source triangle 4. Projecting its
    // rounded world vertices places (745,1072) barely inside, while the native
    // vertex shader's object-to-clip dp4 places it just outside the top-left
    // edge. The farther receiver surface therefore remains visible.
    const Triangle blocker{{
            {{3.99757719f, 2.86102295e-06f, 5.85341072f}},
            {{1.47347713f, 2.86102295e-06f, 6.38419342f}},
            {{1.47347713f, 8.00000191f, 6.38419342f}}}};
    sandbox::PhysicsSandboxTransform transform;
    transform.basisX = {-1.0f, 0.0f, 0.0f};
    transform.basisY = {0.0f, 1.0f, 0.0f};
    transform.basisZ = {0.0f, 0.0f, -1.0f};
    transform.translation = {576.0f, 24.0f, 672.0f};
    constexpr std::array<float, 3u> Position{
            566.103149f, 7.18831015f, 671.874817f};
    constexpr std::array<float, 3u> Side{
            0.999976695f, 0.00636623194f, 0.00248037628f};
    constexpr std::array<float, 3u> Up{
            0.00496329973f, -0.422039807f, -0.906563699f};
    constexpr std::array<float, 3u> Dov{
            -0.00461451942f, 0.9059816f, -0.423291892f};
    if (!Check(
                !foreverviewer::
                        StandaloneLightMapPerspectiveTransformedRasterCoversForTesting(
                                blocker, transform, Position, Side, Up, Dov,
                                1.73222423f, 0.00665782299f, 66.5915527f,
                                745, 1072),
                "perspective coverage projected rounded world vertices")) {
        return false;
    }

    // The symmetric PlatformD1 light is the complementary edge case. Native
    // shadow 4862 draw 11 covers the same texel with this rotated instance;
    // multiplying object-to-view before projection reproduces its captured
    // shader constants and positive fixed-point edge value.
    transform.basisX = {0.0f, 0.0f, -1.0f};
    transform.basisY = {0.0f, 1.0f, 0.0f};
    transform.basisZ = {1.0f, 0.0f, 0.0f};
    transform.translation = {256.0f, 24.0f, 640.0f};
    constexpr std::array<float, 3u> SymmetricPosition{
            256.125214f, 7.18831015f, 630.103149f};
    constexpr std::array<float, 3u> SymmetricSide{
            -0.00248037628f, 0.00636623194f, 0.999976695f};
    constexpr std::array<float, 3u> SymmetricUp{
            0.906563699f, -0.422039807f, 0.00496329973f};
    constexpr std::array<float, 3u> SymmetricDov{
            0.423291892f, 0.9059816f, -0.00461451942f};
    return Check(
            foreverviewer::
                    StandaloneLightMapPerspectiveTransformedRasterCoversForTesting(
                            blocker, transform, SymmetricPosition,
                            SymmetricSide, SymmetricUp, SymmetricDov,
                            0x1.bb730ap+0f, 0x1.b453aap-8f,
                            0x1.0a5db4p+6f, 745, 1072),
            "perspective coverage did not preserve staged local shader rows");
}

bool TestNativeSpotProjectionUsesAlignedFloatStages() {
    constexpr std::array<float, 3u> Position{
            -147.009735f, 219.275238f, 93.8749847f};
    constexpr std::array<float, 3u> Side{
            0.642788827f, -3.49081617e-08f, -0.766043425f};
    constexpr std::array<float, 3u> Up{
            0.262002319f, 0.939692736f, 0.219846711f};
    constexpr std::array<float, 3u> Dov{
            0.719845355f, -0.342020124f, 0.604023933f};
    constexpr std::array<float, 3u> LightCenter{
            593.841736f, -200.974487f, 807.806335f};
    constexpr std::array<float, 3u> LightHalf{
            740.851501f, 808.478394f, 713.931335f};
    constexpr std::array<float, 3u> ReceiverCenter{
            512.0f, 88.2954254f, 512.000061f};
    constexpr std::array<float, 3u> ReceiverHalf{
            745.831055f, 79.7045746f, 623.009705f};
    constexpr float Cosine = 0x1.a367e4p-1f;

    const float tangent = foreverviewer::
            StandaloneLightMapNativeSpotTangentForTesting(Cosine);
    const float inflatableTangent = foreverviewer::
            StandaloneLightMapNativeSpotTangentForTesting(0.5f);
    const float cpTangent = foreverviewer::
            StandaloneLightMapNativeSpotTangentForTesting(
                    0x1.963268p-1f);
    const auto depthRange = foreverviewer::
            StandaloneLightMapAlignedSpotDepthRangeForTesting(
                    Position, Dov, LightCenter, LightHalf,
                    ReceiverCenter, ReceiverHalf);
    const auto rows = foreverviewer::
            StandaloneLightMapPerspectiveShaderRowsForTesting(
                    Position, Side, Up, Dov,
                    0x1.668acep-1f, depthRange[0u], depthRange[1u]);
    const std::array<std::array<float, 4u>, 4u> expectedRows{{
            {{-0x1.d5f7b8p-1f, 0x1.ac332ap-25f,
              0x1.180abcp+0f, -0x1.db43b0p+7f}},
            {{0x1.7f1eb6p-2f, 0x1.5785d4p+0f,
              0x1.417a0ep-2f, -0x1.0cb61ap+8f}},
            {{0x1.745fc6p-1f, -0x1.61da2ap-2f,
              0x1.3875c2p-1f, 0x1.aebddcp+6f}},
            {{0x1.708f92p-1f, -0x1.5e3a86p-2f,
              0x1.3542a0p-1f, 0x1.f078eap+6f}}}};
    if (!Check(tangent == 0x1.6681a0p-1f &&
                       inflatableTangent == 0x1.bb67b0p+0f &&
                       cpTangent == 0x1.88df14p-1f &&
                       depthRange[0u] == 0x1.189112p+4f &&
                       depthRange[1u] == 0x1.ac178ep+10f &&
                       rows == expectedRows,
               "spot projection did not preserve native aligned float stages")) {
        std::cerr << std::hexfloat << "tangent=" << tangent
                  << " range=" << depthRange[0u] << ',' << depthRange[1u]
                  << " rows=";
        for (const auto &row : rows) {
            for (float value : row) std::cerr << value << ',';
        }
        std::cerr << std::defaultfloat << '\n';
        return false;
    }

    // PlatformD1 shadow stage 3531, packed draw 10. The large world-space
    // translation makes extended dot-product accumulation move the depth
    // rows by one ULP and incorrectly lets the Glow mesh win the D24 test.
    constexpr std::array<float, 3u> CpPosition{
            361.177673f, 31.8185806f, 58.6025543f};
    constexpr std::array<float, 3u> CpSide{
            -0.806552052f, -0.590162158f, 0.0343884304f};
    constexpr std::array<float, 3u> CpUp{
            -0.577452302f, 0.798930526f, 0.168103963f};
    constexpr std::array<float, 3u> CpDov{
            -0x1.0538cep-3f, 0x1.de35c6p-4f, -0x1.f849a0p-1f};
    const auto cpRows = foreverviewer::
            StandaloneLightMapPerspectiveShaderRowsForTesting(
                    CpPosition, CpSide, CpUp, CpDov,
                    0x1.88e922p-1f, 0x1.e4ebdap-9f,
                    0x1.28081cp+5f);
    const std::array<std::array<float, 4u>, 4u> expectedCpRows{{
            {{0x1.0d0f44p+0f, 0x1.89bf48p-1f,
              -0x1.6f1850p-5f, -0x1.91724cp+8f}},
            {{-0x1.814472p-1f, 0x1.0a8462p+0f,
              0x1.c0a028p-3f, 0x1.c3a0eep+7f}},
            {{-0x1.053f7ep-3f, 0x1.de4204p-4f,
              -0x1.f8568ap-1f, 0x1.90514ep+6f}},
            {{-0x1.0538cep-3f, 0x1.de35c6p-4f,
              -0x1.f849a0p-1f, 0x1.904ad8p+6f}}}};
    if (!Check(cpRows == expectedCpRows,
               "spot projection did not preserve native binary32 view translation")) {
        std::cerr << std::hexfloat << "CP rows=";
        for (const auto &row : cpRows) {
            for (float value : row) std::cerr << value << ',';
        }
        std::cerr << std::defaultfloat << '\n';
        return false;
    }

    // PlatformD1 shadow stage 4800. The clipped CP volume touches the near
    // clamp, making the float box transform and separately rounded depth-row
    // products observable in both the shader constants and the D24 winner.
    constexpr std::array<float, 3u> G4800Position{
            237.281921f, 65.7329712f, 664.415833f};
    constexpr std::array<float, 3u> G4800Side{
            -0.182541877f, -0.957147241f, 0.224828094f};
    constexpr std::array<float, 3u> G4800Up{
            -0.840103388f, 0.270614535f, 0.470100045f};
    constexpr std::array<float, 3u> G4800Dov{
            -0x1.061f0cp-1f, -0x1.a50edep-4f, -0x1.b4a74ap-1f};
    constexpr std::array<float, 3u> G4800LightCenter{
            224.284744f, 63.1232224f, 648.415833f};
    constexpr std::array<float, 3u> G4800LightHalf{
            16.7338715f, 19.3771667f, 16.0f};
    constexpr std::array<float, 3u> G4800ReceiverCenter{
            236.679642f, 40.4999619f, 768.0f};
    constexpr std::array<float, 3u> G4800ReceiverHalf{
            275.320374f, 31.5000381f, 256.000122f};
    const auto g4800Range = foreverviewer::
            StandaloneLightMapAlignedSpotDepthRangeForTesting(
                    G4800Position, G4800Dov,
                    G4800LightCenter, G4800LightHalf,
                    G4800ReceiverCenter, G4800ReceiverHalf);
    const auto g4800Rows = foreverviewer::
            StandaloneLightMapPerspectiveShaderRowsForTesting(
                    G4800Position, G4800Side, G4800Up, G4800Dov,
                    0x1.88e922p-1f, g4800Range[0u], g4800Range[1u]);
    const std::array<std::array<float, 4u>, 4u> expectedG4800Rows{{
            {{0x1.e72818p-3f, 0x1.3f4c0ap+0f,
              -0x1.2c00f6p-2f, 0x1.c1d248p+5f}},
            {{-0x1.184088p+0f, 0x1.69198cp-2f,
              0x1.39a4c2p-1f, -0x1.54dc58p+7f}},
            {{-0x1.0625c2p-1f, -0x1.a519a6p-4f,
              -0x1.b4b278p-1f, 0x1.5b7846p+9f}},
            {{-0x1.061f0cp-1f, -0x1.a50edep-4f,
              -0x1.b4a74ap-1f, 0x1.5b6ff2p+9f}}}};
    if (!Check(g4800Range[0u] == 0x1.256370p-8f &&
                       g4800Range[1u] == 0x1.663638p+5f &&
                       g4800Rows == expectedG4800Rows,
               "near-clamped spot projection lost native float stages")) {
        return false;
    }

    using Triangle = std::array<std::array<float, 3u>, 3u>;
    const Triangle source620{{
            {{369.908752441406f, 90.3310699462891f, 632.041015625f}},
            {{369.908752441406f, 89.2571258544922f, 633.257141113281f}},
            {{369.828643798828f, 89.3497467041016f, 633.349731445313f}}}};
    const Triangle source88{{
            {{368.731964111328f, 89.5157165527344f, 631.811706542969f}},
            {{368.731964111328f, 89.2343978881836f, 632.142333984375f}},
            {{370.739990234375f, 90.7405319213867f, 633.470336914063f}}}};
    const float source620Depth = foreverviewer::
            StandaloneLightMapPerspectiveBiasedRasterDepthForTesting(
                    source620, Position, Side, Up, Dov,
                    0x1.668acep-1f, depthRange[0u], depthRange[1u],
                    1183, 764);
    const float source88Depth = foreverviewer::
            StandaloneLightMapPerspectiveBiasedRasterDepthForTesting(
                    source88, Position, Side, Up, Dov,
                    0x1.668acep-1f, depthRange[0u], depthRange[1u],
                    1183, 764);
    const bool nativeWinner = source620Depth < source88Depth;
    if (!Check(source620Depth == 0x1.f91568p-1f &&
                       source88Depth == 0x1.f9156ap-1f && nativeWinner,
               "spot projection did not reproduce the native D24 winner")) {
        std::cerr << std::hexfloat << "depths=" << source620Depth << ','
                  << source88Depth << std::defaultfloat << '\n';
        return false;
    }
    return true;
}

bool TestNativeFittedSpotProjectionUsesCapturedFloatStages() {
    // PlatformD1 WarpStands sample 47. These values were captured at
    // GmFrustum::Set(GmBoxOriented), before its 0.01% expansion.
    constexpr std::array<float, 3u> Center{
            0x1p+9f, 0x1.be86fap+5f, 0x1.487ec4p+8f};
    constexpr std::array<float, 3u> Half{
            0x1.74ea6p+9f, 0x1.8178fep+5f, 0x1.b7813cp+8f};
    constexpr std::array<float, 3u> Position{
            0x1.215556p+9f, 0x1.961ef6p+9f, -0x1.8bp+9f};
    constexpr std::array<float, 3u> RelativeCenter{
            -0x1.0aaabp+6f, -0x1.7a3686p+9f, 0x1.179fbp+10f};
    constexpr std::array<float, 3u> Side{
            0x1.ff17cap-1f, -0.0f, 0x1.e76904p-5f};
    constexpr std::array<float, 3u> Up{
            -0x1.10b7dp-5f, 0x1.a85a46p-1f, 0x1.1df814p-1f};
    constexpr std::array<float, 3u> Dov{
            -0x1.93f8e8p-5f, -0x1.1e7a02p-1f, 0x1.a799d2p-1f};
    constexpr std::array<float, 6u> ExpectedFit{
            -0x1.8b53a8p-1f, 0x1.8dd11cp-1f,
            -0x1.44ae2p-2f, 0x1.70429cp-3f,
            0x1.ce45fcp+9f, 0x1.bcd14ap+10f};

    const auto normalized = foreverviewer::
            StandaloneLightMapNativeNormalizeForTesting(RelativeCenter);
    const auto frame = foreverviewer::
            StandaloneLightMapNativeDovFrameForTesting(RelativeCenter);
    const auto fit = foreverviewer::
            StandaloneLightMapAlignedPerspectiveFitForTesting(
                    Center, Half, Position, Side, Up, Dov);
    const auto secondNormalized = foreverviewer::
            StandaloneLightMapNativeNormalizeForTesting(
                    {-0x1.0aaaap+5f, -0x1.7a363cp+9f,
                     0x1.ffea0ep+9f});
    constexpr std::array<float, 3u> SecondDov{
            -0x1.ace1e6p-6f, -0x1.302416p-1f, 0x1.9ba88ep-1f};
    constexpr std::array<float, 9u> ExpectedFrame{
            -Side[0u], 0.0f, -Side[2u],
            -Up[0u], -Up[1u], -Up[2u],
            Dov[0u], Dov[1u], Dov[2u]};
    return Check(
            normalized == Dov && frame == ExpectedFrame &&
                    secondNormalized == SecondDov &&
                    fit == ExpectedFit,
            "fitted spot projection lost captured native float stages");
}

bool TestPerspectiveShadowSamplingUsesComposedTextureMatrix() {
    // PlatformD1 shadow sample 280 lands just below shadow texel 1198 after
    // WorldPw01Shadow is composed and the shader executes its dp4. Computing
    // the equivalent light-space slope directly rounds it just above 1198.
    constexpr std::array<float, 3u> Receiver{
            856.110352f, 84.1639938f, 615.915527f};
    constexpr std::array<std::array<float, 4u>, 4u> ProjectionRows{{
            {{0x1.d5f7b2p-1f, 0x1.ac332ap-25f,
              -0x1.180abep+0f, -0x1.0ccbfcp+5f}},
            {{-0x1.7f1eb6p-2f, 0x1.5785d0p+0f,
              -0x1.417a08p-2f, 0x1.cbaf78p+8f}},
            {{-0x1.73335ap-1f, -0x1.60bcaep-2f,
              -0x1.3779a6p-1f, 0x1.7185e2p+10f}},
            {{-0x1.708f96p-1f, -0x1.5e3a86p-2f,
              -0x1.35429cp-1f, 0x1.71f0a8p+10f}}}};
    const auto pixel = foreverviewer::
            StandaloneLightMapPerspectiveShadowTexturePixelForTesting(
                    Receiver, ProjectionRows);
    return Check(
            pixel[0u] == 0x1.2b7ffcp+10f &&
                    pixel[1u] == 0x1.bf1296p+9f &&
                    static_cast<int>(std::floor(pixel[0u])) == 1197 &&
                    static_cast<int>(std::floor(pixel[1u])) == 894,
            "perspective shadow lookup did not preserve the composed "
            "texture-matrix dp4 boundary");
}

bool TestPerspectiveShadowTextureBiasFoldsBeforeAxisProducts() {
    // PlatformD1 atlas texel (99, 1275), StadiumspotBig sample 24. Native
    // folds the texture-bias coefficients into the projection matrix before
    // multiplying the authored axes. Rounding the clip matrix first selects
    // shadow texel 445 instead of native texel 444 for an entire sample
    // column.
    constexpr std::array<float, 3u> Receiver{
            0x1.ac5224p+9f, 0x1.13cbb6p+6f, 0x1.38402ep+9f};
    constexpr std::array<float, 3u> Position{
            0x1.1d54aap+10f, 0x1.f53258p+7f, 0x1.2eac78p+6f};
    constexpr std::array<float, 3u> Side{
            0x1.491b54p-1f, -0x1.000002p-26f, 0x1.88371ap-1f};
    constexpr std::array<float, 3u> Up{
            -0x1.0c4a7ep-2f, 0x1.e11f66p-1f, 0x1.c23ea2p-3f};
    constexpr std::array<float, 3u> Dov{
            -0x1.708fcap-1f, -0x1.5e3a86p-2f, 0x1.35425ap-1f};
    const auto pixel = foreverviewer::
            StandaloneLightMapPerspectiveNativeTexturePixelForTesting(
                    Receiver, Position, Side, Up, Dov, 0x1.668acep-1f);
    return Check(
            pixel[0u] == 0x1.bcfff4p+8f &&
                    pixel[1u] == 0x1.e24a3ap+9f &&
                    static_cast<int>(std::floor(pixel[0u])) == 444,
            "perspective texture bias was rounded after axis products");
}

bool TestLightMapReceiverUsesLlvmPipeAttributePlanes() {
    // PlatformD1 atlas texel (833, 1274), native accumulation draw 2076.
    // RasterLmPosNrm emits affine world-position interpolants. Mesa builds
    // float planes relative to the pixel origin and evaluates them with FMAs;
    // ordinary barycentrics put later spot samples in shadow texel 1198
    // instead of the native texel 1197.
    constexpr std::array<std::array<float, 2u>, 3u> Window{{
            {{0x1.a0e64p+9f, 0x1.3fd8c2p+10f}},
            {{0x1.a0b61p+9f, 0x1.3fd8c2p+10f}},
            {{0x1.a0b61p+9f, 0x1.3d4c8p+10f}}}};
    constexpr std::array<std::array<float, 3u>, 3u> World{{
            {{0x1.ac4482p+9f, 0x1.6p+6f, 0x1.33ccccp+9f}},
            {{0x1.acp+9f, 0x1.6p+6f, 0x1.33ffbp+9f}},
            {{0x1.acp+9f, 0x1.4p+6f, 0x1.33ffbp+9f}}}};
    const auto receiver = foreverviewer::
            StandaloneLightMapLlvmPipeAffineVec3ForTesting(
                    Window, World, 833, 1274);
    return Check(
            receiver == std::array<float, 3u>{
                                0x1.ac0e2p+9f,
                                0x1.50a7f4p+6f,
                                0x1.33f534p+9f},
            "light-map receiver did not preserve llvmpipe attribute planes");
}

bool TestLightMapReceiverPreservesVertexShaderAtlasStaging() {
    // PlatformD1 atlas texel (1503, 1440), native accumulation draw 1516.
    // Collapsing the D3D9 clip-space correction and Wine position fix into
    // (uv * scale + translate) * atlas rounds X one ULP lower here.
    constexpr std::array<float, 2u> SourceUv{
            0x1.d3063cp-2f, 0x1.30b638p-8f};
    constexpr std::array<float, 4u> Mapping{
            38.0f / 2048.0f, 42.0f / 2048.0f,
            1485.0f / 2048.0f, 1433.0f / 2048.0f};
    const auto window = foreverviewer::
            StandaloneLightMapRasterPositionForTesting(
                    SourceUv, Mapping, 2048.0f);
    return Check(
            window == std::array<float, 2u>{
                              0x1.77953p+10f, 0x1.664c8p+10f},
            "light-map receiver collapsed the native atlas vertex stages");
}

bool TestPackedReceiverPreconvertsAtlasCoordinates() {
    // PlatformD1 atlas texel (2010, 739), native accumulation draw 2159.
    // TreePacked stores atlas coordinates in its vertex stream and uses an
    // identity receiver shader mapping. Combining those stages rounds Y one
    // ULP lower and point-samples the adjacent shadow texel.
    constexpr std::array<float, 2u> SourceUv{
            0x1.05f8cp+1f, 0x1.8d5984p-6f};
    constexpr std::array<float, 4u> Mapping{
            0x1.3aaaaap-6f, 0x1.5p-6f,
            0x1.e24p-1f, 0x1.708p-2f};
    const auto window = foreverviewer::
            StandaloneLightMapRasterPositionForTesting(
                    SourceUv, Mapping, 2048.0f, true);
    return Check(
            window == std::array<float, 2u>{
                              0x1.f6601cp+10f, 0x1.710262p+9f},
            "packed receiver skipped native UV preconversion");
}

bool TestNativeShadowSortUsesLightSpaceGroupCenter() {
    // PlatformD1 native shadows 4800 and 5082. The same receiver/Glow D24
    // tie is resolved in opposite directions because Shadow_RenderCaster
    // stably sorts delayed visual groups by their light-space center distance.
    constexpr std::array<float, 3u> G4800Position{
            237.281921f, 65.7329712f, 664.415833f};
    constexpr std::array<float, 3u> G4800Side{
            -0.182541877f, -0.957147241f, 0.224828094f};
    constexpr std::array<float, 3u> G4800Up{
            -0.840103388f, 0.270614535f, 0.470100045f};
    constexpr std::array<float, 3u> G4800Dov{
            -0.511955619f, -0.102797382f, -0.852838814f};
    constexpr std::array<float, 3u> G4800Self{
            203.114639f, 50.7335815f, 656.0f};
    constexpr std::array<float, 3u> G4800Glow{
            202.834198f, 50.4739952f, 656.0f};
    const auto distance = [](const auto &center, const auto &position,
                             const auto &side, const auto &up,
                             const auto &dov) {
        return foreverviewer::
                StandaloneLightMapNativeShadowSortDistanceForTesting(
                        center, position, side, up, dov);
    };
    const float g4800Self = distance(
            G4800Self, G4800Position, G4800Side, G4800Up, G4800Dov);
    const float g4800Glow = distance(
            G4800Glow, G4800Position, G4800Side, G4800Up, G4800Dov);

    constexpr std::array<float, 3u> G5082Position{
            519.527832f, 142.199936f, 594.718079f};
    constexpr std::array<float, 3u> G5082Side{
            0.402333379f, -0.91390264f, -0.059320569f};
    constexpr std::array<float, 3u> G5082Up{
            -0.418798953f, -0.241350353f, 0.875363588f};
    constexpr std::array<float, 3u> G5082Dov{
            -0.814300537f, -0.327343076f, -0.47992605f};
    constexpr std::array<float, 3u> G5082Self{
            528.0f, 144.0f, 593.99292f};
    constexpr std::array<float, 3u> G5082Glow{
            528.0f, 144.0f, 594.253479f};
    const float g5082Self = distance(
            G5082Self, G5082Position, G5082Side, G5082Up, G5082Dov);
    const float g5082Glow = distance(
            G5082Glow, G5082Position, G5082Side, G5082Up, G5082Dov);
    return Check(
            g4800Self < g4800Glow && g5082Glow < g5082Self,
            "native shadow sorting ignored the delayed visual group center");
}

bool TestPerspectiveAlphaUsesPixelQuadDerivatives() {
    // Native PlatformD1 shadow 223 draw 8 primitive 72. The forced Alpha01
    // shader samples this 1024-square DXT3 texture using the native hardware
    // LOD approximation; treating the triangle as affine at the frustum
    // midpoint instead changes the alpha-test result.
    const std::array<std::array<float, 3u>, 3u> positions{{
            {{105.7670135f, 164.5717468f, 240.2553253f}},
            {{105.7842178f, 165.1675873f, 239.3477631f}},
            {{111.0417633f, 164.5634003f, 234.2194672f}}}};
    const std::array<std::array<float, 2u>, 3u> uv{{
            {{2.99989343f, 0.0f}},
            {{2.99989343f, 0.10920978f}},
            {{2.25378013f, 0.10920975f}}}};
    const float mipLevel = foreverviewer::
            StandaloneLightMapPerspectiveMipLevelForTesting(
                    positions, uv, 1024u, 1024u, 554, 313);
    const std::array<std::array<int, 2u>, 3u> sameQuad{{
            {{554, 312}}, {{555, 312}}, {{555, 313}}}};
    const bool quadSharesLod = std::all_of(
            sameQuad.begin(), sameQuad.end(), [&](const auto &pixel) {
                return foreverviewer::
                        StandaloneLightMapPerspectiveMipLevelForTesting(
                                positions, uv, 1024u, 1024u,
                                pixel[0u], pixel[1u]) == mipLevel;
            });
    if (!Check(
                std::abs(mipLevel - 4.7975f) < 0.002f && quadSharesLod,
                "perspective Alpha01 mip level did not reproduce native pixel-quad sampling")) {
        std::cerr << "mipLevel=" << mipLevel << '\n';
        return false;
    }
    return true;
}

bool TestPerspectiveAlphaUsesLlvmPipeAttributePlanes() {
    // Native PlatformD1 shadow 4778 draw 9 primitive 11. These are the D3D9
    // clip-space positions before Wine's position fixup and the original
    // RoadGrid UV vertices. The 32-bit llvmpipe attribute plane differs by
    // enough ULPs from analytic barycentrics to change alpha-test edges.
    const std::array<std::array<float, 3u>, 3u> clipPositions{{
            {{0x1.79624p+3f, 0x1.8ead78p+0f, 0x1.c30594p+3f}},
            {{0x1.6240dp+3f, -0x1.a0457p+0f, 0x1.9e8ddcp+4f}},
            {{0x1.38e23cp+3f, -0x1.2dac5p+1f, 0x1.859ff4p+4f}}}};
    const std::array<std::array<float, 2u>, 3u> uv{{
            {{6.68846797943f, 0.0195118784904f}},
            {{-0.615888595581f, 0.019511424005f}},
            {{0.209482997656f, 0.844882845879f}}}};
    const std::array<float, 2u> interpolated = foreverviewer::
            StandaloneLightMapLlvmPipePerspectiveUvForTesting(
                    clipPositions, uv, 1798, 949);
    return Check(
            interpolated[0u] == 0x1.7a9d2cp+2f &&
                    interpolated[1u] == 0x1.7d0342p-4f,
            "perspective alpha UV did not reproduce the native llvmpipe attribute plane");
}

bool TestPerspectiveAlphaUsesFourTapAnisotropy() {
    sandbox::PhysicsSandboxRenderTexture texture;
    texture.width = 64u;
    texture.height = 64u;
    texture.rgbaPixels.assign(64u * 64u * 4u, 0u);
    for (std::uint32_t level = 0u; level < 7u; ++level) {
        const std::uint32_t extent = std::max(1u, 64u >> level);
        sandbox::PhysicsSandboxRenderTexture::MipLevel mip;
        mip.width = extent;
        mip.height = extent;
        mip.rgbaPixels.assign(
                static_cast<std::size_t>(extent) * extent * 4u, 255u);
        const std::uint8_t alpha = level >= 4u ? 255u : 0u;
        for (std::size_t pixel = 3u;
             pixel < mip.rgbaPixels.size(); pixel += 4u) {
            mip.rgbaPixels[pixel] = alpha;
        }
        texture.mipLevels.push_back(std::move(mip));
    }
    const float alpha = foreverviewer::
            StandaloneLightMapAnisotropicAlphaForTesting(
                    texture, {0.5f, 0.5f},
                    {0.25f, 0.0f}, {-0.24f, 0.02f});
    return Check(
            alpha == 0.0f &&
                    foreverviewer::StandaloneLightMapSampleAlphaForTesting(
                            texture, {0.5f, 0.5f}, 4.0f) == 255u,
            "perspective Alpha01 shadow did not use native four-tap anisotropy");
}

bool TestPreservedSpotFrameKeepsBothAuthoredAxes() {
    sandbox::PhysicsSandboxRenderLight light;
    light.worldTransform.basisX = {2.0f, 0.0f, 0.0f};
    light.worldTransform.basisY = {0.25f, 3.0f, 0.0f};
    const auto axes = foreverviewer::
            StandaloneLightMapPreservedSpotAxesForTesting(light);
    return Check(
            std::abs(axes[0u][0u] - 2.0f) < 1.0e-7f &&
                    std::abs(axes[0u][1u]) < 1.0e-7f &&
                    std::abs(axes[1u][0u] - 0.25f) < 1.0e-7f &&
                    std::abs(axes[1u][1u] - 3.0f) < 1.0e-7f,
            "preserved spot frame changed an authored axis");
}

bool TestSpotRayUsesReciprocalAuthoredFrame() {
    sandbox::PhysicsSandboxRenderLight light;
    light.worldTransform.basisX = {1.0f, 0.05f, 0.02f};
    light.worldTransform.basisY = {0.03f, 1.0f, 0.04f};
    const std::array<float, 3u> dov{{0.01f, 0.02f, 1.0f}};
    constexpr float SampleX = 0.25f;
    constexpr float SampleY = -0.4f;
    const auto slopes = foreverviewer::
            StandaloneLightMapSpotRaySlopesForTesting(
                    light, dov, SampleX, SampleY);
    return Check(
            std::abs(slopes[0u] - SampleX) < 1.0e-6f &&
                    std::abs(slopes[1u] - SampleY) < 1.0e-6f,
            "spot ray treated the preserved authored frame as orthogonal");
}

bool TestNativeWorldLightTreeRegistration() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.hasVpackerBounds = true;
    scene.vpackerBoundsMin = {0.0f, -512.0f, -512.0f};
    scene.vpackerBoundsMax = {1024.0f, 512.0f, 512.0f};
    scene.vpackerLevelX = 2u;
    scene.instances.resize(1u);
    sandbox::PhysicsSandboxVpackerObject object;
    object.hasAlignedBounds = true;
    object.boundsCenter = {128.0f, 0.0f, 0.0f};
    object.boundsHalfExtents = {1.0f, 1.0f, 1.0f};
    object.sourceInstanceIndex = 0u;
    scene.vpackerObjects.push_back(object);
    scene.lights.resize(8u);
    const std::array<float, 8u> x{{896.0f, 128.0f, 512.0f, -512.0f, 128.0f, 128.0f, 128.0f, 128.0f}};
    for (std::size_t i = 0u; i < x.size(); ++i) {
        auto &light = scene.lights[i];
        light.position = {x[i], 0.0f, 0.0f};
        light.flags = 1u;
        light.radius = i == 2u ? 256.0f : 8.0f;
    }
    scene.lights[4u].flags = 8u;
    scene.lights[4u].radius = 0.0f;
    scene.lights[4u].specularRadius = 32.0f;
    scene.lights[5u].nightOnly = true;
    scene.lights[6u].type = sandbox::PhysicsSandboxRenderLightType::Frustum;
    scene.lights[7u].flags = 0u;
    scene.lights[7u].radius = 0.0f;
    const auto built = foreverviewer::BuildNativeVpackerLightTree(scene, false);
    if (!Check(built.has_value(), "supported VPacker scene did not build a light tree")) return false;
    const auto &tree = *built;
    const auto result = foreverviewer::NativeGatherWorldLights(
            tree, {{512.0f, 0.0f, 0.0f, 2048.0f, 2048.0f, 2048.0f}}, 1u);
    const auto cells = foreverviewer::BuildNativeVpackerMipRefreshCells(scene);
    return Check(result.balls == std::vector<std::uint32_t>{3u, 2u, 1u, 0u} && result.spots.empty() &&
                         tree.cells[0u].balls == std::vector<std::uint32_t>{1u, 4u, 7u} &&
                         tree.cells[6u].lightBounds == std::array<float, 6u>{{500.0f, 0.0f, 0.0f, 404.0f, 256.0f, 256.0f}} &&
                         tree.overflow.balls == std::vector<std::uint32_t>{3u} &&
                         cells.size() == 1u && cells[0u].key == std::array<std::uint32_t, 4u>{{2u, 0u, 0u, 0u}},
                 "VPacker light tree lost registration flags, overflow, or child aggregates");
}

bool TestSpotReceiverCullTracksExactPackedInstances() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.hasVpackerBounds = true;
    scene.vpackerBoundsMin = {-16.0f, -16.0f, -16.0f};
    scene.vpackerBoundsMax = {16.0f, 16.0f, 16.0f};
    scene.vpackerLevelX = 1u;
    scene.vpackerLevelY = 1u;
    scene.vpackerLevelZ = 1u;
    scene.instances.resize(2u);
    scene.instances[0].corpusIdentity = 7u;
    scene.instances[1].corpusIdentity = 7u;

    sandbox::PhysicsSandboxVpackerObject accepted;
    accepted.boundsMin = {-1.0f, -1.0f, 3.0f};
    accepted.boundsMax = {1.0f, 1.0f, 5.0f};
    accepted.boundsCenter = {0.0f, 0.0f, 4.0f};
    accepted.boundsHalfExtents = {1.0f, 1.0f, 1.0f};
    accepted.hasAlignedBounds = true;
    accepted.shaderVisibleId = 0x1000u;
    accepted.sourceInstanceIndex = 0u;
    scene.vpackerObjects.push_back(accepted);

    sandbox::PhysicsSandboxVpackerObject rejected = accepted;
    rejected.boundsMin = {11.0f, -1.0f, 3.0f};
    rejected.boundsMax = {13.0f, 1.0f, 5.0f};
    rejected.boundsCenter = {12.0f, 0.0f, 4.0f};
    rejected.sourceInstanceIndex = 1u;
    scene.vpackerObjects.push_back(rejected);

    sandbox::PhysicsSandboxRenderLight light;
    light.direction = {0.0f, 0.0f, 1.0f};
    light.outerCosine = 0.9f;
    light.radius = 10.0f;
    const auto selected =
            foreverviewer::StandaloneLightMapSpotReceiverInstancesForTesting(
                    scene, light, {0.0f, 0.0f, 0.0f});
    if (!Check(selected == std::vector<std::uint32_t>{0u},
               "spot receiver cull leaked across a shared corpus")) {
        return false;
    }

    scene.vpackerObjects.clear();
    accepted.packable = true;
    accepted.packingShaderIndex = 3u;
    accepted.packingVertexCount = 3u;
    accepted.incrementsPackedShadowCount = false;
    rejected = accepted;
    rejected.boundsMin = {-1.0f, -1.0f, 5.0f};
    rejected.boundsMax = {1.0f, 1.0f, 7.0f};
    rejected.boundsCenter = {0.0f, 0.0f, 6.0f};
    rejected.sourceInstanceIndex = 1u;
    scene.vpackerObjects.push_back(accepted);
    scene.vpackerObjects.push_back(rejected);
    if (!Check(
                foreverviewer::
                        StandaloneLightMapPackedReceiverInstancesForTesting(
                                scene) ==
                        std::vector<std::uint32_t>{0u, 1u},
                "merged VPacker members did not use packed receiver UVs")) {
        return false;
    }
    const auto mipOnlyPacked =
            foreverviewer::StandaloneLightMapSpotReceiverInstancesForTesting(
                    scene, light, {0.0f, 0.0f, 0.0f});
    if (!Check(mipOnlyPacked.empty(),
               "all-MIP packed visual contributed spot receiver bounds")) {
        return false;
    }
    scene.vpackerObjects.pop_back();
    return Check(
            foreverviewer::
                    StandaloneLightMapPackedReceiverInstancesForTesting(
                            scene).empty(),
            "lone packable object used packed receiver UVs");
}

bool TestVpackerPackedPointTransform() {
    const auto fromBits = [](std::uint32_t word) {
        float value;
        std::memcpy(&value, &word, sizeof value);
        return value;
    };
    // Island RACE source instance 7699, including its unrounded rotation.
    sandbox::PhysicsSandboxRenderScene scene;
    scene.hasVpackerBounds = true;
    scene.vpackerBoundsMin = {-16.0f, -16.0f, -16.0f};
    scene.vpackerBoundsMax = {16.0f, 16.0f, 16.0f};
    scene.vpackerLevelX = scene.vpackerLevelY = scene.vpackerLevelZ = 1u;
    scene.meshes.resize(1u);
    scene.meshes[0].vertices.resize(1u);
    scene.meshes[0].vertices[0].position = {
            fromBits(0xbe27a530u), 1.0f, fromBits(0x3e27a52du)};
    scene.instances.resize(2u);
    for (std::uint32_t index = 0u; index < 2u; ++index) {
        auto &instance = scene.instances[index];
        instance.meshIndex = 0u;
        instance.worldTransform.basisX = {
                fromBits(0xbf3504f7u), 0.0f, fromBits(0x3f3504f7u)};
        instance.worldTransform.basisY = {0.0f, 1.0f, 0.0f};
        instance.worldTransform.basisZ = {
                fromBits(0xbf3504f7u), 0.0f, fromBits(0xbf3504f7u)};
        instance.worldTransform.translation = {
                fromBits(0x44f762e2u), fromBits(0x42b3e475u), fromBits(0x448762bbu)};
        sandbox::PhysicsSandboxVpackerObject object;
        object.boundsMin = {-1.0f, -1.0f, 3.0f};
        object.boundsMax = {1.0f, 1.0f, 5.0f};
        object.boundsCenter = {0.0f, 0.0f, 4.0f};
        object.boundsHalfExtents = {1.0f, 1.0f, 1.0f};
        object.hasAlignedBounds = true;
        object.packingShaderIndex = 3u;
        object.packingShaderFlags = 0x10000u + index;
        object.packingVertexCount = 1u;
        object.packable = true;
        object.sourceInstanceIndex = index;
        scene.vpackerObjects.push_back(object);
    }
    const auto groups = foreverviewer::NativeVpackerPackedPrelightGroups(scene);
    const auto stream = foreverviewer::BuildNativePackedWorldPositions(scene, groups);
    if (!Check(groups.size() == 1u, "native packed fixture did not merge")) return false;
    const auto providers = foreverviewer::BuildNativeVpackerWorldPlaneCullScene(scene);
    if (!Check(providers.has_value(), "packed physical provider was rejected")) return false;
    bool foundPacked = false;
    for (const auto &cell : providers->cells) {
        for (const auto &object : cell) {
            if (object.packed) {
                foundPacked = true;
                if (!Check(object.sourceShaderFlags == 0x10001u && object.visual && !object.visual->world,
                           "mode-zero packed provider lost its incoming shader or unlocated frame")) return false;
            }
        }
    }
    if (!Check(foundPacked, "mode-zero provider was treated as an ordinary tree")) return false;
    auto ordinaryScene = scene;
    ordinaryScene.vpackerObjects.resize(1u);
    ordinaryScene.meshes[0].boundsCenter = forevervalidator::Vector3{0, 0, 0};
    const auto ordinaryProviders = foreverviewer::BuildNativeVpackerWorldPlaneCullScene(ordinaryScene);
    if (!Check(ordinaryProviders.has_value(), "ordinary physical provider was rejected")) return false;
    bool foundOrdinary = false;
    for (const auto &cell : ordinaryProviders->cells) {
        for (const auto &object : cell) {
            foundOrdinary = true;
            if (!Check(!object.packed && object.sourceShaderFlags == 0x10000u &&
                       object.visual && object.visual->world &&
                       (*object.visual->world)[0] == fromBits(0xbf3504f7u) &&
                       (*object.visual->world)[9] == fromBits(0x44f762e2u),
                       "ordinary physical provider lost its located frame or original shader")) return false;
        }
    }
    if (!Check(foundOrdinary, "ordinary physical source was dropped")) return false;
    const std::array<float, 3u> expected{{fromBits(0x44f762e2u),
            fromBits(0x42b5e475u), fromBits(0x44875b52u)}};
    if (!Check(stream.positions == std::vector<std::array<float, 3u>>{expected, expected} &&
                       stream.instanceOffsets == std::vector<std::size_t>{0u, 1u},
               "packed world-position stream differs from native CPU output")) return false;
    auto incomplete = groups;
    incomplete[0].vertexCount += 1u;
    auto planeRelative = groups;
    planeRelative[0].packingMode = 2u;
    if (!Check(foreverviewer::BuildNativePackedWorldPositions(scene, incomplete).positions.empty() &&
                       foreverviewer::BuildNativePackedWorldPositions(scene, planeRelative).positions.empty(),
               "unproven packed geometry was treated as an identity stream")) return false;
    scene.instances[0].dynamicVehicle = true;
    scene.instances[1].dynamicCloud = true;
    if (!Check(foreverviewer::BuildNativePackedWorldPositions(scene, groups).positions.empty(),
               "moving model was replaced by a static packed stream")) return false;
    using foreverviewer::NativePackedWorldPositionCanReplaceModelTransform;
    if (!Check(NativePackedWorldPositionCanReplaceModelTransform(false, 38) &&
                       !NativePackedWorldPositionCanReplaceModelTransform(true, 0) &&
                       !NativePackedWorldPositionCanReplaceModelTransform(false, 22) &&
                       !NativePackedWorldPositionCanReplaceModelTransform(false, 37),
               "position-deforming shaders were given an undeformed override")) return false;
    return Check(groups.size() == 1u &&
                         groups[0].center == std::array<float, 3u>{{
                                 fromBits(0x44f762e2u), fromBits(0x42b5e475u),
                                 fromBits(0x44875b52u)}} &&
                         groups[0].halfExtents == std::array<float, 3u>{{0.0f, 0.0f, 0.0f}},
                 "packed geometry used translation-first or shader DP4 arithmetic");
}

bool TestVpackerPackedPrelightCompleteness() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.meshes.resize(1u);
    scene.meshes[0].vertices.resize(3u);
    scene.instances.resize(1u);
    foreverviewer::NativeVpackerPackedPrelightGroup group;
    group.sourceInstanceIndices = {0u};
    group.vertexCount = 3u;
    if (!Check(foreverviewer::NativePackedPrelightGroupComplete(scene, group),
               "complete single-source packed prelight was rejected")) return false;
    for (unsigned invalid = 0; invalid < 5; ++invalid) {
        auto other = scene;
        auto unsupported = group;
        if (invalid == 0u) unsupported.packingMode = 2u;
        if (invalid == 1u) unsupported.sourceInstanceIndices.clear();
        if (invalid == 2u) unsupported.sourceInstanceIndices[0] = 1u;
        if (invalid == 3u) other.instances[0].meshIndex = 1u;
        if (invalid == 4u) unsupported.vertexCount = 4u;
        if (!Check(!foreverviewer::NativePackedPrelightGroupComplete(other, unsupported),
                   "incomplete or located packed prelight was admitted")) return false;
    }
    scene.instances.emplace_back();
    group.sourceInstanceIndices.push_back(1u);
    group.vertexCount = 6u;
    return Check(foreverviewer::NativePackedPrelightGroupComplete(scene, group),
                 "complete multi-source packed prelight was rejected");
}

bool TestVpackerPackedSpriteCenters() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.meshes.resize(1u);
    auto &mesh = scene.meshes[0];
    mesh.sprite = true;
    mesh.spriteRecordStride = 28u;
    mesh.vertices.resize(4u);
    for (auto &vertex : mesh.vertices) vertex.position = {1, 2, 3};
    scene.instances.resize(2u);
    scene.instances[0].meshIndex = scene.instances[1].meshIndex = 0u;
    scene.instances[0].worldTransform.translation = {10, 20, 30};
    scene.instances[1].worldTransform.translation = {-10, -20, -30};
    std::vector<foreverviewer::NativeVpackerPackedPrelightGroup> groups(1u);
    groups[0].sourceInstanceIndices = {1u, 0u};
    groups[0].vertexCount = 2u;
    const auto stream = foreverviewer::BuildNativePackedSpriteCenters(scene, groups);
    if (!Check(stream.positions == std::vector<std::array<float, 3>>{{-9, -18, -27}, {11, 22, 33}} &&
               stream.instanceOffsets == std::vector<std::size_t>{1u, 0u},
               "sprite merge lost physical point counts or source split order")) return false;
    for (unsigned invalid = 0; invalid < 6; ++invalid) {
        auto other = scene;
        auto unsupported = groups;
        if (invalid == 0u) unsupported[0].packingMode = 2u;
        if (invalid == 1u) unsupported[0].vertexCount = 8u;
        if (invalid == 2u) other.meshes[0].sprite = false;
        if (invalid == 3u) other.meshes[0].spriteRecordStride = 24u;
        if (invalid == 4u) other.meshes[0].vertices.pop_back();
        if (invalid == 5u) other.instances[1].dynamicVehicle = true;
        if (!Check(foreverviewer::BuildNativePackedSpriteCenters(other, unsupported).positions.empty(),
                   "incomplete or unproved sprite merge was admitted")) return false;
    }
    return true;
}

bool TestVpackerRetainsLocalPackingFrame() {
    const auto fromBits = [](std::uint32_t bits) {
        float value;
        std::memcpy(&value, &bits, sizeof value);
        return value;
    };
    // Original SetMerge/AddMerge + GmBoxAligned::SetMult outputs. Flattening
    // these vertices first discards the sub-ULP height of the local box.
    const std::array<std::array<std::uint32_t, 12>, 3> poses{{
        {{0x3f800000, 0, 0, 0, 0x3f800000, 0, 0x80000000, 0, 0x3f800000,
          0x44000000, 0x42780000, 0x44540000}},
        {{0x248d3132, 0, 0x3f800000, 0, 0x3f800000, 0, 0xbf800000, 0, 0x248d3132,
          0x44080000, 0x42780000, 0x44540000}},
        {{0xbf800000, 0, 0x250d3132, 0, 0x3f800000, 0, 0xa50d3132, 0, 0xbf800000,
          0x44100000, 0x42780000, 0x44540000}}
    }};
    for (int removedSource : {-1, 0, 1}) {
        sandbox::PhysicsSandboxRenderScene scene;
        scene.hasVpackerBounds = true;
        scene.vpackerBoundsMin = {-1024, -1024, -1024};
        scene.vpackerBoundsMax = {1024, 1024, 1024};
        scene.meshes.resize(1u);
        scene.meshes[0].vertices.resize(2u);
        scene.meshes[0].vertices[0].position = {-0.5f, fromBits(0xb5800000), -1.0f};
        scene.meshes[0].vertices[1].position = {0.5f, fromBits(0x36000000), 1.0f};
        scene.instances.resize(3u);
        for (std::uint32_t i = 0; i < 3; ++i) {
            auto &instance = scene.instances[i];
            instance.meshIndex = 0;
            std::array<float, 12> p{};
            for (std::size_t j = 0; j < p.size(); ++j) p[j] = fromBits(poses[i][j]);
            instance.worldTransform.basisX = {p[0], p[3], p[6]};
            instance.worldTransform.basisY = {p[1], p[4], p[7]};
            instance.worldTransform.basisZ = {p[2], p[5], p[8]};
            instance.worldTransform.translation = {p[9], p[10], p[11]};
            sandbox::PhysicsSandboxVpackerRegistration registration;
            registration.added = i * 2u;
            registration.meshIndex = 0;
            registration.worldTransform = instance.worldTransform;
            registration.sourceInstanceIndices = {i};
            auto &object = registration.object;
            object.boundsMin = {-1, -1, -1};
            object.boundsMax = {1, 1, 1};
            object.hasAlignedBounds = true;
            object.boundsHalfExtents = {1, 1, 1};
            object.packingShaderIndex = 1;
            object.packingMode = 2;
            object.packingShaderFlags = 0x10000u + i;
            object.packingPlaneY = {0, 1, 0, -62};
            object.packingVertexCount = 2;
            object.sourceInstanceIndex = i;
            object.packable = true;
            if (static_cast<int>(i) == removedSource) registration.removed = 3u;
            scene.vpackerHistory.push_back(registration);
        }
        const auto groups = foreverviewer::NativeVpackerPackedPrelightGroups(scene);
        if (!Check(groups.size() == 1 && groups[0].packingMode == 2 &&
                   groups[0].vertexCount == (removedSource >= 0 ? 4u : 6u) &&
                   groups[0].center == std::array<float, 3>{{544, 62, 848}} &&
                   groups[0].halfExtents == std::array<float, 3>{{
                           32.5f, fromBits(0x35c00000), 1.0f}},
                   "mode-2 packing lost its retained local frame or local bounds")) return false;
        const auto stream = foreverviewer::BuildNativePackedVisualPositions(scene, groups);
        const std::array<std::array<std::uint32_t, 3>, 6> expected{{
                {{0x3f800000, 0xb5800000, 0xc2020000}}, {{0xbf800000, 0x36000000, 0xc1fc0000}},
                {{0xbf000000, 0xb5800000, 0xbf800000}}, {{0x3f000000, 0x36000000, 0x3f800000}},
                {{0xbf800000, 0xb5800000, 0x42020000}}, {{0x3f800000, 0x36000000, 0x41fc0000}}
        }};
        if (!Check(groups[0].frame.has_value(), "complete plane-relative sources lost their merge transforms")) return false;
        for (std::size_t i = 0; i < 3; ++i) {
            if (static_cast<int>(i) == removedSource) {
                if (!Check(stream.instanceOffsets[i] == foreverviewer::NativePackedVisualPositions::Missing,
                           "removed packing source retained a draw stream")) return false;
                continue;
            }
            const auto offset = stream.instanceOffsets[i];
            if (!Check(offset != foreverviewer::NativePackedVisualPositions::Missing &&
                       stream.instanceFrames[i] == groups[0].frame->location,
                       "packed source lost its retained frame")) return false;
            for (std::size_t point = 0; point < 2; ++point) {
                if (!Check(std::memcmp(stream.positions[offset + point].data(), expected[i * 2 + point].data(), 12u) == 0,
                           "plane-relative vertex differs from original SetMerge/AddMerge")) return false;
            }
        }
        if (removedSource == -1) {
            auto incomplete = groups;
            incomplete[0].frame->sourceTransforms.pop_back();
            if (!Check(foreverviewer::BuildNativePackedVisualPositions(scene, incomplete).positions.empty(),
                       "incomplete plane-relative transforms enabled projection")) return false;
            auto moving = scene;
            moving.instances[0].dynamicVehicle = true;
            if (!Check(foreverviewer::BuildNativePackedVisualPositions(moving, groups).positions.empty(),
                       "plane-relative packing replaced a moving model")) return false;
            auto ambiguous = scene;
            ambiguous.vpackerHistory[0].sourceInstanceIndices.push_back(2u);
            const auto unsupported = foreverviewer::NativeVpackerPackedPrelightGroups(ambiguous);
            if (!Check(unsupported.size() == 1u && !unsupported[0].frame &&
                       foreverviewer::BuildNativePackedVisualPositions(ambiguous, unsupported).positions.empty(),
                       "multi-instance registration used an unproven packed mapping")) return false;
        }
        const auto providers = foreverviewer::BuildNativeVpackerWorldPlaneCullScene(scene);
        if (!Check(providers && providers->cells.back().size() == 1u &&
                           providers->cells.back()[0].packed &&
                           providers->cells.back()[0].sourceShaderFlags == 0x10001u &&
                           providers->cells.back()[0].visual && providers->cells.back()[0].visual->world &&
                           providers->cells.back()[0].visual->center[1] == fromBits(0x35000000) &&
                           (*providers->cells.back()[0].visual->world)[0] == fromBits(poses[1][0]) &&
                           (*providers->cells.back()[0].visual->world)[9] == 544.0f &&
                           (*providers->cells.back()[0].visual->world)[10] == 62.0f,
                   "mode-2 delayed provider flattened its local box or changed its retained location"))
            return false;
    }
    return true;
}

bool TestVpackerMatchesRetainedPlane() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.hasVpackerBounds = true;
    scene.vpackerBoundsMin = {-16, -16, -16};
    scene.vpackerBoundsMax = {16, 16, 16};
    scene.meshes.resize(1);
    scene.meshes[0].vertices.resize(1);
    scene.instances.resize(3);
    for (std::uint32_t i = 0; i < 3; ++i) {
        const float height = static_cast<float>(i) * 0.0625f;
        scene.instances[i].meshIndex = 0;
        scene.instances[i].worldTransform.translation.y = height;
        sandbox::PhysicsSandboxVpackerObject object;
        object.boundsMin = {-1, -1, -1};
        object.boundsMax = {1, 1, 1};
        object.packingShaderIndex = 1;
        object.packingMode = 2;
        object.packingPlaneY = {0, 1, 0, -height};
        object.packingVertexCount = 1;
        object.sourceInstanceIndex = i;
        object.packable = true;
        scene.vpackerObjects.push_back(object);
    }
    const auto groups = foreverviewer::NativeVpackerPackedPrelightGroups(scene);
    // Native GetPlaneEq/PlaneEqIsNearlyEqual accepts 0 -> 1 and 1 -> 2,
    // but rejects 0 -> 2. The packed location belongs to source 1.
    return Check(groups.size() == 1 && groups[0].sourceInstanceIndices.size() == 3 &&
                         groups[0].center == std::array<float, 3>{{0, 0.0625f, 0}} &&
                         groups[0].halfExtents == std::array<float, 3>{{0, 0.0625f, 0}},
                 "mode-2 matching used the older source plane instead of its retained frame");
}

bool TestVpackerRetainsPackedSingletonAndBounds() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.hasVpackerBounds = true;
    scene.vpackerBoundsMin = {-16.0f, -16.0f, -16.0f};
    scene.vpackerBoundsMax = {16.0f, 16.0f, 16.0f};
    scene.vpackerLevelX = scene.vpackerLevelY = scene.vpackerLevelZ = 1u;
    scene.instances.resize(1u);
    scene.meshes.resize(2u);
    scene.meshes[0].vertices.resize(1u);
    scene.meshes[0].vertices[0].position = {2.0f, 0.0f, 4.0f};
    scene.meshes[1].vertices.resize(1u);
    scene.meshes[1].vertices[0].position = {6.0f, 0.0f, 4.0f};
    scene.instances[0].meshIndex = 1u;
    sandbox::PhysicsSandboxVpackerObject object;
    object.boundsMin = {1.0f, -1.0f, 3.0f};
    object.boundsMax = {7.0f, 1.0f, 5.0f};
    object.packingShaderIndex = 3u;
    object.packingVertexCount = 1u;
    object.packingTriangleIndexCount = 3u;
    object.packable = true;
    object.sourceInstanceIndex = 0u;
    scene.vpackerObjects.push_back(object);
    for (std::uint32_t i = 0u; i < 2u; ++i) {
        sandbox::PhysicsSandboxVpackerRegistration record;
        record.object = object;
        record.added = i;
        record.meshIndex = i;
        if (i == 0u) {
            record.removed = 2u;
            record.object.sourceInstanceIndex = UINT32_MAX;
        } else {
            record.sourceInstanceIndices = {0u};
        }
        scene.vpackerHistory.push_back(record);
    }
    const auto groups = foreverviewer::NativeVpackerPackedPrelightGroups(scene);
    if (!Check(groups.size() == 1u && groups[0].vertexCount == 1u &&
                       groups[0].sourceInstanceIndices == std::vector<std::uint32_t>{0u} &&
                       groups[0].center == std::array<float, 3u>{{4.0f, 0.0f, 4.0f}} &&
                       groups[0].halfExtents == std::array<float, 3u>{{2.0f, 0.0f, 0.0f}},
               "partial removal downgraded the packed visual or recomputed its bounds")) return false;
    const auto positions = foreverviewer::BuildNativePackedWorldPositions(scene, groups);
    if (!Check(positions.positions == std::vector<std::array<float, 3u>>{{{6.0f, 0.0f, 4.0f}}} &&
                       positions.instanceOffsets == std::vector<std::size_t>{0u},
               "retained singleton lost its CPU-transformed position stream")) return false;
    scene.vpackerHistory[1].removed = 3u;
    if (!Check(foreverviewer::NativeVpackerPackedPrelightGroups(scene).empty(),
               "removing the last source retained an empty packed visual")) return false;
    scene.vpackerHistory[1].removed.reset();
    scene.vpackerHistory[1].object.packingVertexCount = 0u;
    scene.vpackerHistory[1].object.packingTriangleIndexCount = 0u;
    if (!Check(foreverviewer::NativeVpackerPackedPrelightGroups(scene).empty(),
               "whole-stream removal used source count instead of geometry counts")) return false;
    scene.vpackerHistory[1].object.packingTriangleIndexCount = 3u;
    const auto indexOnly = foreverviewer::NativeVpackerPackedPrelightGroups(scene);
    if (!Check(indexOnly.size() == 1u && indexOnly[0].vertexCount == 0u,
               "whole-stream removal ignored a remaining triangle-index range")) return false;
    scene.vpackerHistory.clear();
    return Check(foreverviewer::NativeVpackerPackedPrelightGroups(scene).empty(),
                 "ordinary singleton was forced into a packed visual without history");
}

bool TestVpackerPackedSourceSplitOrder() {
    const auto checkOrder = [](std::uint32_t count, std::uint32_t mipMask,
                                  std::uint32_t missingMask,
                                  const std::vector<std::uint32_t> &expected) {
        sandbox::PhysicsSandboxRenderScene scene;
        scene.hasVpackerBounds = true;
        scene.vpackerBoundsMin = {-16.0f, -16.0f, -16.0f};
        scene.vpackerBoundsMax = {16.0f, 16.0f, 16.0f};
        scene.vpackerLevelX = scene.vpackerLevelY = scene.vpackerLevelZ = 1u;
        scene.instances.resize(count);
        for (std::uint32_t index = 0u; index < count; ++index) {
            sandbox::PhysicsSandboxVpackerObject object;
            object.boundsMin = {-1.0f, -1.0f, 3.0f};
            object.boundsMax = {1.0f, 1.0f, 5.0f};
            object.boundsCenter = {0.0f, 0.0f, 4.0f};
            object.boundsHalfExtents = {1.0f, 1.0f, 1.0f};
            object.hasAlignedBounds = true;
            object.packingShaderIndex = 3u;
            object.packingVertexCount = 3u;
            object.packable = true;
            object.incrementsPackedShadowCount =
                    (mipMask & (1u << index)) == 0u;
            object.sourceInstanceIndex = (missingMask & (1u << index)) != 0u
                    ? UINT32_MAX : index;
            scene.vpackerObjects.push_back(object);
        }
        const auto groups = foreverviewer::NativeVpackerPackedPrelightGroups(scene);
        return Check(groups.size() == 1u &&
                             groups[0].vertexCount == count * 3u &&
                             groups[0].sourceInstanceIndices == expected,
                     "packed source order differs from native MIP split insertion");
    };
    return checkOrder(4u, 0u, 0u, {0u, 1u, 2u, 3u}) &&
           checkOrder(4u, 15u, 0u, {1u, 0u, 2u, 3u}) &&
           checkOrder(2u, 1u, 0u, {1u, 0u}) &&
           checkOrder(2u, 2u, 0u, {0u, 1u}) &&
           checkOrder(7u, 75u, 0u, {2u, 4u, 5u, 1u, 0u, 3u, 6u}) &&
           checkOrder(6u, 27u, 5u, {5u, 1u, 3u, 4u});
}

bool TestVpackerFirstPackedOverflowRemainsOrdinary() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.hasVpackerBounds = true;
    scene.vpackerBoundsMin = {-16.0f, -16.0f, -16.0f};
    scene.vpackerBoundsMax = {16.0f, 16.0f, 16.0f};
    scene.vpackerLevelX = 1u;
    scene.vpackerLevelY = 1u;
    scene.vpackerLevelZ = 1u;
    scene.instances.resize(4u);

    sandbox::PhysicsSandboxVpackerObject object;
    object.boundsMin = {-1.0f, -1.0f, 3.0f};
    object.boundsMax = {1.0f, 1.0f, 5.0f};
    object.boundsCenter = {0.0f, 0.0f, 4.0f};
    object.boundsHalfExtents = {1.0f, 1.0f, 1.0f};
    object.hasAlignedBounds = true;
    object.packingShaderIndex = 3u;
    object.packingMode = 0u;
    object.packable = true;

    for (std::uint32_t index = 0u; index < 4u; ++index) {
        object.packingVertexCount = index < 2u ? 32000u : 2000u;
        object.sourceInstanceIndex = index;
        scene.vpackerObjects.push_back(object);
    }

    const auto groups = foreverviewer::NativeVpackerPackedPrelightGroups(scene);
    if (!Check(groups.size() == 1u &&
                       groups[0].sourceInstanceIndices ==
                               std::vector<std::uint32_t>{0u, 1u} &&
                       groups[0].vertexCount == 64000u &&
                       groups[0].packingMode == 0u &&
                       groups[0].center == std::array<float, 3u>{0.0f, 0.0f, 4.0f} &&
                       groups[0].halfExtents == std::array<float, 3u>{1.0f, 1.0f, 1.0f},
               "packed prelight group lost its native merged bounds or members")) {
        return false;
    }
    const auto providers = foreverviewer::BuildNativeVpackerWorldPlaneCullScene(scene);
    if (!Check(providers.has_value(), "exact packed fixture did not produce a cull scene")) return false;
    const auto objects = foreverviewer::CollectNativeWorldPlaneObjects(*providers, {});
    if (!Check(objects.size() == 3u && objects[0]->visual && !objects[0]->visual->world &&
                       objects[0]->nativeFaceCullDisabled &&
                       !objects[1]->nativeFaceCullDisabled && !objects[2]->nativeFaceCullDisabled &&
                       objects[0]->visual->center == groups[0].center &&
                       objects[0]->sourceInstanceIndices == groups[0].sourceInstanceIndices,
               "mode-zero delayed provider lost its identity location or packed-before-ordinary order"))
        return false;
    return Check(
            foreverviewer::NativeVpackerPackedInstanceIndices(scene) ==
                    std::vector<std::uint32_t>{0u, 1u},
            "VPacker overflow searched ordinary objects after its first "
            "compatible packed match");
}

bool TestVpackerPackedMipSubmissionBindings() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.hasVpackerBounds = true;
    scene.vpackerBoundsMin = {-16, -16, -16};
    scene.vpackerBoundsMax = {16, 16, 16};
    scene.vpackerLevelX = scene.vpackerLevelY = scene.vpackerLevelZ = 1u;
    scene.instances.resize(7u);
    scene.meshes.resize(1u);
    scene.meshes[0].vertices.resize(3u);
    scene.meshes[0].indices = {0, 1, 2};
    scene.mipSelectors.resize(7u);
    for (auto &selector : scene.mipSelectors) selector.levelFarDistances = {10, 20};
    for (std::uint32_t i = 0; i < 7u; ++i) {
        scene.instances[i].meshIndex = 0u;
        sandbox::PhysicsSandboxVpackerRegistration registration;
        auto &object = registration.object;
        object.boundsMin = {-1, -1, 3};
        object.boundsMax = {1, 1, 5};
        object.boundsCenter = {0, 0, 4};
        object.boundsHalfExtents = {1, 1, 1};
        object.hasAlignedBounds = true;
        object.packable = true;
        object.packingShaderIndex = 0u;
        object.packingVertexCount = object.packingTriangleIndexCount = 3u;
        object.incrementsPackedShadowCount = (75u & (1u << i)) == 0u;
        object.mipSelectorIndex = object.incrementsPackedShadowCount ? UINT32_MAX : i;
        object.sourceInstanceIndex = i;
        registration.added = i;
        registration.meshIndex = 0u;
        registration.sourceInstanceIndices = {i};
        scene.vpackerHistory.push_back(registration);
    }
    const auto verify = [&](bool supported, const std::vector<std::uint32_t> &expected) {
        const auto world = foreverviewer::BuildNativeVpackerWorldPlaneCullScene(scene);
        if (!world) return false;
        const auto objects = foreverviewer::CollectNativeWorldPlaneObjects(*world, {});
        if (objects.size() != 1u || objects[0]->sourceInstanceIndices != expected ||
                objects[0]->packedSubmission.has_value() != supported) return false;
        if (!supported) return true;
        const auto &submission = *objects[0]->packedSubmission;
        if (submission.nonMipSplitCount != 3u || submission.splitMips.size() != expected.size()) return false;
        for (std::size_t i = 0; i < expected.size(); ++i)
            if (submission.splitMips[i].selectorIndex != (i < 3u ? UINT32_MAX : expected[i]) ||
                    submission.splitMips[i].lastLevel != (i < 3u ? 0u : 1u)) return false;
        return true;
    };
    const std::vector<std::uint32_t> initial{2, 4, 5, 1, 0, 3, 6};
    if (!Check(verify(true, initial), "packed split MIP parents lost native insertion order")) return false;
    scene.vpackerHistory[3].removed = 10u;
    scene.vpackerHistory[3].removalOrder = 0u;
    const std::vector<std::uint32_t> retained{2, 4, 5, 1, 0, 6};
    if (!Check(verify(true, retained), "packed split MIP parents lost partial removal")) return false;
    scene.vpackerHistory[6].meshIndex = UINT32_MAX;
    if (!Check(verify(false, retained), "unresolved packed geometry fabricated a split binding")) return false;
    scene.vpackerHistory[6].meshIndex = 0u;

    auto &mesh = scene.meshes[0];
    mesh.sprite = true;
    mesh.vertices.resize(12u);
    mesh.indices.clear();
    for (std::uint32_t base = 0; base < 12u; base += 4u)
        for (const auto corner : {0u, 1u, 2u, 0u, 2u, 3u}) mesh.indices.push_back(base + corner);
    for (auto &registration : scene.vpackerHistory) registration.object.packingTriangleIndexCount = 0u;
    if (!Check(verify(true, retained), "native sprite points were compared with expanded quad counts")) return false;
    mesh.sprite = false;
    if (!Check(verify(false, retained), "triangle provider accepted sprite point topology")) return false;
    mesh.sprite = true;
    mesh.vertices.pop_back();
    if (!Check(verify(false, retained), "partial sprite quad fabricated a split binding")) return false;
    mesh.vertices.resize(12u);
    mesh.indices.pop_back();
    if (!Check(verify(false, retained), "partial sprite index list fabricated a split binding")) return false;
    mesh.indices.push_back(11u);
    scene.vpackerHistory[0].object.packingTriangleIndexCount = 3u;
    if (!Check(verify(false, retained), "sprite provider accepted native triangle indices")) return false;
    scene.vpackerHistory[0].object.packingTriangleIndexCount = 0u;
    return Check(verify(true, retained), "valid sprite split transport did not recover after rejected topology");
}

sandbox::PhysicsSandboxRenderScene NativeMipRefreshScene(
        float firstThreshold, float secondThreshold) {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.instances.resize(2u);
    scene.instances[0u].mipBindings.push_back({0u, 1u});
    scene.instances[1u].mipBindings.push_back({1u, 1u});
    scene.mipSelectors.resize(2u);
    scene.mipSelectors[0u].levelFarDistances =
            {firstThreshold, 1000.0f};
    scene.mipSelectors[1u].levelFarDistances =
            {secondThreshold, 1000.0f};

    const auto addPhysical = [&](std::uint32_t instanceIndex) {
        sandbox::PhysicsSandboxVpackerObject object;
        object.boundsMin = {-3.0f, -4.0f, 0.0f};
        object.boundsMax = {3.0f, 4.0f, 0.0f};
        object.boundsCenter = {0.0f, 0.0f, 0.0f};
        object.boundsHalfExtents = {3.0f, 4.0f, 0.0f};
        object.hasAlignedBounds = true;
        object.incrementsPackedShadowCount = false;
        object.sourceInstanceIndex = instanceIndex;
        scene.vpackerObjects.push_back(object);

        sandbox::PhysicsSandboxVpackerObject record = object;
        record.mipRecord = true;
        record.mipSelectorIndex = instanceIndex;
        record.sourceInstanceIndex = UINT32_MAX;
        scene.vpackerObjects.push_back(record);
    };
    addPhysical(0u);
    addPhysical(1u);
    return scene;
}

bool TestNativeWorldGridBoundsLifetime() {
    foreverviewer::NativeWorldGridBounds grid({{2u, 0u, 0u}});
    const foreverviewer::NativeWorldGridKey first{{2u, 0u, 0u, 0u}};
    const foreverviewer::NativeWorldGridKey second{{2u, 1u, 0u, 0u}};
    const foreverviewer::NativeWorldGridKey parent{{3u, 0u, 0u, 0u}};
    grid.AddObject(first, {{1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f}}, false);
    grid.AddObject(parent, {{4.0f, 0.0f, 0.0f, 2.0f, 1.0f, 1.0f}}, false);
    if (!Check(grid.Find(parent)->bounds == foreverviewer::NativeWorldGridBox{
                    {3.0f, 0.0f, 0.0f, 3.0f, 1.0f, 1.0f}},
               "new parent omitted existing descendants")) return false;
    grid.AddObject(second, {{7.0f, 0.0f, 0.0f, 1.0f, 2.0f, 1.0f}}, false);
    grid.RemoveObject(second);
    if (!Check(grid.Find(parent)->bounds == foreverviewer::NativeWorldGridBox{
                    {4.0f, 0.0f, 0.0f, 4.0f, 2.0f, 1.0f}} && !grid.Find(second),
               "removal shrank surviving parent bounds")) return false;
    grid.RemoveObject(parent);
    if (!Check(grid.Find(parent) && !grid.Find(parent)->objects,
               "parent removal discarded its branch sentinel")) return false;
    grid.AddObject(parent, {{4.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f}}, false);
    if (!Check(grid.Find(parent)->bounds == foreverviewer::NativeWorldGridBox{
                    {2.5f, 0.0f, 0.0f, 2.5f, 1.0f, 1.0f}},
               "recreated parent retained deleted cell bounds")) return false;
    grid.AddDirectMip(second, {{20.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f}});
    grid.AddObject(second, {{7.0f, 0.0f, 0.0f, 1.0f, 2.0f, 1.0f}}, false);
    return Check(grid.Find(second)->bounds == foreverviewer::NativeWorldGridBox{
                         {7.0f, 0.0f, 0.0f, 1.0f, 2.0f, 1.0f}},
                 "first physical registration failed to replace a direct-only cell box");
}

bool TestNativeVpackerCellBoundsRetainRetiredDescendants() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.hasVpackerBounds = true;
    scene.vpackerBoundsMin = {-16.0f, -16.0f, -16.0f};
    scene.vpackerBoundsMax = {16.0f, 16.0f, 16.0f};
    scene.vpackerLevelX = 2u;
    sandbox::PhysicsSandboxVpackerRegistration leaf, parent;
    leaf.object.hasAlignedBounds = parent.object.hasAlignedBounds = true;
    leaf.object.boundsCenter = {-15.0f, 0.0f, 0.0f};
    leaf.object.boundsHalfExtents = {0.5f, 0.5f, 0.5f};
    parent.object.boundsCenter = {-8.0f, 0.0f, 0.0f};
    parent.object.boundsHalfExtents = {5.0f, 1.0f, 1.0f};
    leaf.added = 1u;
    parent.added = 2u;
    leaf.removed = 3u;
    scene.vpackerHistory = {leaf, parent};
    scene.vpackerObjects = {parent.object};
    const auto cells = foreverviewer::BuildNativeVpackerMipRefreshCells(scene);
    if (!Check(cells.size() == 1u && cells[0].supported && cells[0].hasNativeBounds &&
                       cells[0].center == std::array<float, 3>{{-9.25f, 0.0f, 0.0f}} &&
                       cells[0].halfExtents == std::array<float, 3>{{6.25f, 1.0f, 1.0f}},
               "production cell bounds were rebuilt only from surviving sources")) return false;
    scene.lights.emplace_back();
    scene.lights.back().position = leaf.object.boundsCenter;
    scene.lights.back().flags = 1u;
    scene.lights.back().radius = 0.5f;
    const auto unknownLightHistory = foreverviewer::BuildNativeVpackerMipRefreshCells(scene);
    if (!Check(unknownLightHistory[0].supported && !unknownLightHistory[0].hasNativeBounds,
               "untransported light/removal lifetime was guessed")) return false;
    scene.lights.back().position = {};
    scene.lights.back().radius = 6.0f;
    scene.lights.back().nightOnly = true;
    const auto day = foreverviewer::BuildNativeVpackerMipRefreshCells(scene);
    scene.nightLightsEnabled = true;
    const auto night = foreverviewer::BuildNativeVpackerMipRefreshCells(scene);
    return Check(day[0].hasNativeBounds && night[0].supported && !night[0].hasNativeBounds,
                 "night-only ancestor light was ignored or changed legacy membership");
}

bool TestNativeWorldGridVisibilityLifetime() {
    foreverviewer::NativeWorldGridBounds grid({{2u, 0u, 0u}});
    const foreverviewer::NativeWorldGridKey first{{2u, 0u, 0u, 0u}};
    const foreverviewer::NativeWorldGridKey second{{2u, 1u, 0u, 0u}};
    const foreverviewer::NativeWorldGridKey parent{{3u, 0u, 0u, 0u}};
    const foreverviewer::NativeWorldGridKey root{{4u, 0u, 0u, 0u}};
    const foreverviewer::NativeWorldGridBox box{{0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f}};
    grid.AddObject(first, box, false, 1u);
    grid.AddObject(second, box, false, 4u);
    grid.AddDirectMip(parent, box);
    grid.RemoveObject(first);
    if (!Check(grid.Find(parent)->visibilityFlags == 5u,
               "direct parent omitted descendants or removal shrank its mask")) return false;
    grid.AddObject(parent, box, true, 64u);
    if (!Check(grid.Find(parent)->visibilityFlags == 69u,
               "first physical member reset a surviving direct cell mask")) return false;
    grid.RemoveObject(parent);
    grid.AddDirectMip(parent, box);
    if (!Check(grid.Find(parent)->visibilityFlags == 4u,
               "recreated parent retained its deleted mask")) return false;
    grid.AddObject(root, box, false, 128u);
    grid.AddObject(second, box, false, 16u);
    grid.AddObject({{1u, 0u, 0u, 0u}}, box, false, 0xffffu);
    grid.RemoveObject(second);
    if (!Check(grid.Find(second)->visibilityFlags == 20u &&
                       grid.Find(parent)->visibilityFlags == 20u &&
                       grid.Find(root)->visibilityFlags == 148u,
               "mask propagation, surviving-cell retention or outside isolation differs")) return false;
    const auto scene = grid.MakeCullScene({{0.0f, 0.0f, 0.0f, 16.0f, 16.0f, 16.0f}});
    return Check(scene.cells.size() == 7u && scene.levels.size() == 3u &&
                         scene.levels[0].cellSize == std::array<float, 3>{{8.0f, 32.0f, 32.0f}} &&
                         scene.levels[0].cellCenterOrigin == std::array<float, 3>{{-12.0f, 0.0f, 0.0f}} &&
                         scene.levels[1].firstCell == 4u && scene.levels[2].firstCell == 6u &&
                         scene.levels[0].childShifts == std::array<std::uint32_t, 3>{{1u, 0u, 0u}} &&
                         scene.cells[0].kind == foreverviewer::NativeWorldCullCell::Kind::Empty &&
                         scene.cells[1].visibilityFlags == 20u && scene.cells[6].visibilityFlags == 148u &&
                         scene.outsideCell && scene.outsideCell->visibilityFlags == 0xffffu,
                 "dense cull grid lost native dimensions, empty slots or masks");
}

bool TestNativeVpackerShadowReceiverBounds() {
    using namespace foreverviewer;
    NativeWorldGridBounds grid({{1u, 0u, 0u}});
    const NativeWorldGridKey inside{{2u, 0u, 0u, 0u}}, outside{{1u, 0u, 0u, 0u}};
    const NativeWorldGridBox bounds{{10, 20, 30, 16, 8, 4}};
    const NativeWorldGridBox box{{-100, 20, 30, 2, 1, 1}};
    if (!Check(!grid.MakeCullScene(bounds).shadowAllBounds,
               "empty octree returned shadow receivers")) return false;
    grid.AddDirectMip(inside, box);
    if (!Check(!grid.MakeCullScene(bounds).shadowPackedBounds,
               "direct MIP incorrectly incremented the physical receiver count")) return false;
    grid.AddObject(inside, box, true);
    auto scene = grid.MakeCullScene(bounds);
    if (!Check(scene.packedObjectCount == 1u && scene.shadowPackedBounds ==
                       std::optional<NativeWorldCullBox>{{{10, 20, 30, 32, 16, 8}}},
               "physical low-MIP receiver was excluded or loose extents changed")) return false;
    grid.AddObject(outside, box, false);
    grid.AddObject(outside, {{0, 20, 30, 1, 1, 1}}, false);
    grid.RemoveObject(outside);
    scene = grid.MakeCullScene(bounds);
    if (!Check(scene.packedObjectCount == 1u && scene.shadowAllBounds ==
                       std::optional<NativeWorldCullBox>{{{-30, 20, 30, 72, 16, 8}}},
               "outside receivers were filtered, recounted or shrunk on removal")) return false;
    grid.RemoveObject(inside);
    scene = grid.MakeCullScene(bounds);
    if (!Check(!scene.shadowPackedBounds && scene.shadowAllBounds && scene.outsideCell &&
                       *scene.shadowAllBounds == scene.outsideCell->bounds,
               "outside-only receivers did not directly copy the retained cell")) return false;
    grid.RemoveObject(outside);
    if (!Check(!grid.MakeCullScene(bounds).shadowAllBounds,
               "deleted outside cell retained receivers")) return false;
    grid.AddLight(outside, box, 0u, false);
    scene = grid.MakeCullScene(bounds);
    return Check(scene.shadowAllBounds && (*scene.shadowAllBounds)[3] == -1.0f,
                 "light-only outside cell was silently replaced with light bounds");
}

bool TestNativeVpackerWorldGridRetainsDirectCells() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.hasVpackerBounds = true;
    scene.vpackerBoundsMin = {-16.0f, -16.0f, -16.0f};
    scene.vpackerBoundsMax = {16.0f, 16.0f, 16.0f};
    scene.vpackerLevelX = 2u;
    sandbox::PhysicsSandboxVpackerRegistration leaf, direct;
    leaf.object.hasAlignedBounds = true;
    leaf.object.boundsCenter = {-15.0f, 0.0f, 0.0f};
    leaf.object.boundsHalfExtents = {0.5f, 0.5f, 0.5f};
    leaf.object.shaderVisibleId = 1u;
    leaf.added = 1u;
    direct.object.mipRecord = direct.object.hasNativeMipRecord = direct.object.directMipRecord = true;
    direct.object.mipRecordBoundsCenter = {-8.0f, 0.0f, 0.0f};
    direct.object.mipRecordBoundsHalfExtents = {5.0f, 1.0f, 1.0f};
    direct.object.shaderVisibleId = 64u;
    direct.added = 2u;
    direct.removed = 3u;
    scene.vpackerHistory = {leaf, direct};
    scene.vpackerObjects = {leaf.object};
    const auto grid = foreverviewer::BuildNativeVpackerWorldCullScene(scene);
    const auto lights = foreverviewer::BuildNativeVpackerLightTree(scene, false);
    if (!Check(grid && grid->cells.size() == 7u &&
                       grid->cells[4].kind == foreverviewer::NativeWorldCullCell::Kind::Objects &&
                       grid->cells[4].visibilityFlags == 1u &&
                       grid->cells[6].kind == foreverviewer::NativeWorldCullCell::Kind::Branch &&
                       lights && lights->cells[4].state == 2u && lights->cells[6].state == 1u,
               "production cull/light grid dropped a retired direct-MIP cell or added its shader mask"))
        return false;
    scene.instances.resize(2u);
    scene.vpackerHistory[0].sourceInstanceIndices = {0u};
    const auto planeScene = foreverviewer::BuildNativeVpackerWorldPlaneCullScene(scene);
    std::array<foreverviewer::NativeWorldCullPlane, 6> planes{};
    planes[0] = {{-1, 0, 0, 0, 1, 0, 0}};
    if (!Check(planeScene && foreverviewer::NativeWorldPlaneVisibility(*planeScene, planes) ==
                       std::vector<std::uint8_t>{0u, 1u},
               "production plane gate lost a registration or culled an unknown source")) return false;
    if (!Check(!planeScene->shadowCasterStates,
               "missing caster byte silently selected a shadow submission path")) return false;
    scene.vpackerHistory[0].shadowTexCastedCount = 1u;
    const auto casterStates = [&](std::array<std::uint32_t, 2> expected) {
        const auto state = foreverviewer::BuildNativeVpackerWorldPlaneCullScene(scene);
        return state && state->shadowCasterStates && *state->shadowCasterStates == expected;
    };
    if (!Check(casterStates({{1u, 1u}}), "direct MIP entered caster state")) return false;
    auto retired = leaf;
    retired.added = 3u;
    retired.removed = 4u;
    retired.object.boundsCenter = {100.0f, 0.0f, 0.0f};
    retired.shadowTexCastedCount = 0u;
    scene.vpackerHistory.push_back(retired);
    if (!Check(casterStates({{2u, 1u}}), "outside retired caster lost its state contribution")) return false;
    auto mixed = retired;
    mixed.object.boundsCenter = {-15.0f, 0.0f, 0.0f};
    scene.vpackerHistory.push_back(mixed);
    if (!Check(casterStates({{2u, 1u}}), "mixed-cell corpus entered inside-only state")) return false;
    scene.vpackerHistory.back().corpusOrder = 1u;
    if (!Check(casterStates({{2u, 2u}}), "separate inside corpus was merged by lifetime")) return false;
    scene.vpackerHistory.resize(2u);
    scene.meshes.resize(1u);
    scene.meshes[0].boundsCenter = forevervalidator::Vector3{1, 2, 3};
    scene.vpackerHistory[0].meshIndex = 0u;
    scene.vpackerHistory[0].worldTransform.translation = {4, 5, 6};
    const auto located = foreverviewer::BuildNativeVpackerWorldPlaneCullScene(scene);
    if (!Check(located.has_value(), "ordinary fixture lost its native cull scene")) return false;
    const auto locatedObjects = foreverviewer::CollectNativeWorldPlaneObjects(*located, {});
    if (!Check(locatedObjects.size() == 1u, "ordinary fixture lost its physical registration")) return false;
    const auto &visual = locatedObjects[0]->visual;
    if (!Check(visual && visual->center == std::array<float, 3>{{1, 2, 3}} &&
                       visual->world && (*visual->world)[9] == 4.0f &&
                       (*visual->world)[10] == 5.0f && (*visual->world)[11] == 6.0f,
               "ordinary delayed provider used its culling box instead of its retained local visual"))
        return false;
    if (!Check(!locatedObjects[0]->ordinarySplits,
               "missing archive split count became a known empty range")) return false;
    if (!Check(!locatedObjects[0]->nativeFaceCullDisabled,
               "unknown visual lifecycle became a disabled face cone")) return false;
    if (!Check(locatedObjects[0]->ordinaryMipBinding &&
                       locatedObjects[0]->ordinaryMipBinding->selectorIndex == UINT32_MAX,
               "ordinary no-parent registration was lost")) return false;
    scene.vpackerHistory[0].object.incrementsPackedShadowCount = false;
    const auto missingParent = foreverviewer::BuildNativeVpackerWorldPlaneCullScene(scene);
    if (!Check(missingParent && !foreverviewer::CollectNativeWorldPlaneObjects(*missingParent, {})[0]->ordinaryMipBinding,
               "lost historical MIP parent became known no-parent")) return false;
    scene.vpackerHistory[0].object.mipSelectorIndex = 0u;
    scene.mipSelectors.resize(1u);
    scene.mipSelectors[0].levelFarDistances = {10.0f, 100.0f};
    const auto withParent = foreverviewer::BuildNativeVpackerWorldPlaneCullScene(scene);
    if (!Check(withParent.has_value(), "ordinary parent lost the physical scene")) return false;
    const auto parent = foreverviewer::CollectNativeWorldPlaneObjects(*withParent, {})[0]->ordinaryMipBinding;
    if (!Check(parent && parent->selectorIndex == 0u && parent->lastLevel == 1u,
               "ordinary physical MIP parent was not retained")) return false;
    scene.vpackerHistory[0].object.mipSelectorIndex = UINT32_MAX;
    scene.vpackerHistory[0].object.incrementsPackedShadowCount = true;
    scene.mipSelectors.clear();
    scene.meshes[0].nativeFaceCullDisabled = true;
    const auto archived = foreverviewer::BuildNativeVpackerWorldPlaneCullScene(scene);
    if (!Check(archived.has_value(), "archive provenance lost the physical scene")) return false;
    const auto archivedObjects = foreverviewer::CollectNativeWorldPlaneObjects(*archived, {});
    if (!Check(archivedObjects.size() == 1u && archivedObjects[0]->nativeFaceCullDisabled,
               "ordinary archive visual lost its known absent face-cull data")) return false;
    const auto splitRange = [&]() -> std::optional<foreverviewer::NativeWorldSplitRange> {
        const auto world = foreverviewer::BuildNativeVpackerWorldPlaneCullScene(scene);
        if (!world) return std::nullopt;
        const auto objects = foreverviewer::CollectNativeWorldPlaneObjects(*world, {});
        return objects.size() == 1u ? objects[0]->ordinarySplits : std::nullopt;
    };
    for (const std::uint32_t count : {0u, 1u, 3u, 65535u, 65536u, 65537u}) {
        scene.meshes[0].nativeVertexPrelightSplitCount = count;
        scene.meshes[0].nativeVisualSplits.resize(count);
        const auto range = splitRange();
        if (!Check(range && range->first == 0u && range->count == static_cast<std::uint16_t>(count),
                   "ordinary tree did not retain native WORD split count")) return false;
    }
    scene.meshes[0].nativeVisualSplits.clear();
    if (!Check(!splitRange(), "incomplete split metadata was accepted")) return false;
    scene.meshes[0].nativeVertexPrelightSplitCount = 0u;
    scene.meshes[0].subVisualCount = 2u;
    if (!Check(!splitRange(), "animated subvisual state became an ordinary split range")) return false;
    scene.meshes[0].subVisualCount = 1u;
    scene.lights.emplace_back();
    scene.lights.back().position = {-7.0f, 0.0f, 0.0f};
    scene.lights.back().flags = 1u;
    scene.lights.back().radius = 0.25f;
    if (!Check(!foreverviewer::BuildNativeVpackerWorldCullScene(scene),
               "missing light-only lifetime silently became a complete native cull scene")) return false;
    if (!Check(!foreverviewer::BuildNativeVpackerWorldPlaneCullScene(scene),
               "unsupported grid lifetime silently enabled renderer plane rejection")) return false;
    scene.lights.clear();
    scene.vpackerHistory[1].object.hasNativeMipRecord = false;
    return Check(!foreverviewer::BuildNativeVpackerWorldCullScene(scene),
                 "untransported retired selector silently became native cull state");
}

bool TestNativeWorldGridLightLifetime() {
    foreverviewer::NativeWorldGridBounds grid({{2u, 0u, 0u}});
    const foreverviewer::NativeWorldGridKey leaf{{2u, 0u, 0u, 0u}};
    const foreverviewer::NativeWorldGridKey parent{{3u, 0u, 0u, 0u}};
    const foreverviewer::NativeWorldGridBox object{{-15.0f, 0.0f, 0.0f, 0.5f, 0.5f, 0.5f}};
    const foreverviewer::NativeWorldGridBox light{{-12.0f, 0.0f, 0.0f, 2.0f, 2.0f, 2.0f}};
    grid.AddObject(leaf, object, false, 65u);
    grid.AddLight(leaf, light, 0u, false);
    grid.AddLight(leaf, light, 1u, false);
    grid.AddLight(leaf, light, 2u, false);
    grid.RemoveLight(leaf, 0u, false);
    grid.RemoveObject(leaf);
    if (!Check(grid.Find(leaf)->objects && grid.Find(leaf)->physicalCount == 0u &&
                       grid.Find(leaf)->ballLights == std::vector<std::uint32_t>{2u, 1u} &&
                       grid.Find(leaf)->bounds == object && grid.Find(leaf)->visibilityFlags == 65u,
               "light removal used stable erase or the last physical removal deleted a lit cell")) return false;
    grid.AddLight(parent, light, 3u, true);
    if (!Check(grid.Find(parent)->bounds == object && grid.Find(parent)->visibilityFlags == 65u &&
                       grid.Find(parent)->lightBounds == light,
               "light-only ancestor failed to inherit descendant object/light state")) return false;
    grid.RemoveLight(leaf, 1u, false);
    grid.RemoveLight(leaf, 2u, false);
    grid.RemoveLight(parent, 3u, true);
    if (!Check(grid.Find(leaf)->objects && grid.Find(parent)->objects &&
                       grid.Find(parent)->spotLights.empty() && grid.Find(parent)->bounds == object,
               "last light removal deleted its cell or shrank retained bounds")) return false;
    grid.AddObject(leaf, object, false, 1u);
    grid.RemoveObject(leaf);
    return Check(!grid.Find(leaf) && grid.Find(parent)->objects,
                 "later physical removal failed to delete the unlit leaf or removed its allocated parent");
}

bool TestNativeVpackerLightHistory() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.hasVpackerBounds = scene.hasVpackerLightHistory = true;
    scene.vpackerBoundsMin = {-16.0f, -16.0f, -16.0f};
    scene.vpackerBoundsMax = {16.0f, 16.0f, 16.0f};
    scene.vpackerLevelX = 2u;
    sandbox::PhysicsSandboxVpackerRegistration object;
    object.added = 1u;
    object.removed = 3u;
    object.object.hasAlignedBounds = true;
    object.object.boundsCenter = {-15.0f, 0.0f, 0.0f};
    object.object.boundsHalfExtents = {0.5f, 0.5f, 0.5f};
    object.object.shaderVisibleId = 65u;
    scene.vpackerHistory = {object};
    sandbox::PhysicsSandboxVpackerLightRegistration light;
    light.added = 2u;
    light.removed = 4u;
    light.light.position = {-15.0f, 0.0f, 0.0f};
    light.light.radius = 0.5f;
    light.light.flags = 1u;
    scene.vpackerLightHistory = {light};
    const auto grid = foreverviewer::BuildNativeVpackerWorldCullScene(scene);
    const auto tree = foreverviewer::BuildNativeVpackerLightTree(scene, false);
    if (!Check(grid && grid->cells[0].kind == foreverviewer::NativeWorldCullCell::Kind::Objects &&
                       grid->cells[0].visibilityFlags == 65u && tree && tree->cells[0].state == 2u &&
                       tree->cells[0].balls.empty() && tree->cells[0].lightBounds[0] == -15.0f,
               "retired light history failed to retain a native allocated cell")) return false;
    scene.vpackerLightHistory[0].removed = object.removed;
    const auto simultaneous = foreverviewer::BuildNativeVpackerWorldCullScene(scene);
    if (!Check(simultaneous && simultaneous->cells[0].kind == foreverviewer::NativeWorldCullCell::Kind::Objects,
               "light removal ran before solid removal for the same mobil lifetime")) return false;
    scene.vpackerHistory.clear();
    scene.vpackerLightHistory.clear();
    for (std::uint32_t i = 0u; i < 3u; ++i) {
        light.added = i + 1u;
        light.removed.reset();
        light.sourceLightIndex = i;
        scene.lights.push_back(light.light);
        scene.vpackerLightHistory.push_back(light);
    }
    scene.vpackerLightHistory[0].removed = 4u;
    const auto reordered = foreverviewer::BuildNativeVpackerLightTree(scene, false);
    return Check(reordered && reordered->cells[0].balls == std::vector<std::uint32_t>{2u, 1u},
                 "production light candidates lost native ReplaceByLastAt order");
}

bool TestNativeVpackerRetiredDirectMipBounds() {
    sandbox::PhysicsSandboxRenderScene scene;
    sandbox::PhysicsSandboxVpackerRegistration direct, physical;
    physical.object.hasAlignedBounds = true;
    physical.object.boundsHalfExtents = {1.0f, 1.0f, 1.0f};
    physical.added = 1u;
    direct.object.mipRecord = true;
    direct.object.hasNativeMipRecord = true;
    direct.object.directMipRecord = true;
    direct.object.mipRecordBoundsCenter = {10.0f, 0.0f, 0.0f};
    direct.object.mipRecordBoundsHalfExtents = {2.0f, 1.0f, 1.0f};
    direct.added = 2u;
    direct.removed = 3u;
    scene.vpackerObjects = {physical.object};
    scene.vpackerHistory = {direct, physical};
    const auto cells = foreverviewer::BuildNativeVpackerMipRefreshCells(scene);
    if (!Check(cells.size() == 1u && cells[0].supported && cells[0].hasNativeBounds &&
                         cells[0].center == std::array<float, 3>{{5.5f, 0.0f, 0.0f}} &&
                         cells[0].halfExtents == std::array<float, 3>{{6.5f, 1.0f, 1.0f}},
               "retired direct MIP lost its native registration bounds")) return false;
    direct.removed.reset();
    direct.added = physical.added;
    direct.corpusOrder = 1u;
    physical.corpusOrder = 2u;
    direct.object.mipSelectorIndex = 0u;
    direct.object.hasAlignedBounds = true;
    scene.mipSelectors.resize(1u);
    scene.mipSelectors[0].hasAlignedBounds = true;
    scene.mipSelectors[0].boundsCenter = direct.object.mipRecordBoundsCenter;
    scene.mipSelectors[0].boundsHalfExtents = direct.object.mipRecordBoundsHalfExtents;
    scene.mipSelectors[0].levelFarDistances = {10.0f, 1000.0f};
    scene.vpackerObjects = {direct.object, physical.object};
    scene.vpackerHistory = {direct, physical};
    const auto separated = foreverviewer::BuildNativeVpackerMipRefreshCells(scene);
    return Check(separated.size() == 1u && separated[0].hasNativeBounds &&
                         separated[0].center == std::array<float, 3>{{0.0f, 0.0f, 0.0f}} &&
                         separated[0].halfExtents == std::array<float, 3>{{1.0f, 1.0f, 1.0f}},
                 "direct-MIP phase escaped its own AddNewSolid corpus boundary");
}

bool TestNativeVpackerWorldMipRuntime() {
    auto scene = NativeMipRefreshScene(5.0f, 20.0f);
    scene.hasVpackerBounds = true;
    scene.vpackerBoundsMin = {-16.0f, -16.0f, -16.0f};
    scene.vpackerBoundsMax = {16.0f, 16.0f, 16.0f};
    for (auto &object : scene.vpackerObjects)
        if (object.mipRecord) object.hasNativeMipRecord = true;
    auto grid = foreverviewer::BuildNativeVpackerWorldCullScene(scene);
    auto cells = foreverviewer::BuildNativeVpackerMipRefreshCells(scene);
    if (!Check(grid.has_value() && cells.size() == 1, "missing MIP runtime grid")) return false;
    auto runtime = foreverviewer::BuildNativeVpackerWorldMipRuntime(scene, *grid, cells);
    if (!Check(runtime && runtime->registered == std::vector<bool>{true, true} &&
                    runtime->selectors[0].children == std::vector<std::uint32_t>{0, 1} &&
                    runtime->selectors[0].distribution == std::vector<std::uint32_t>{0} &&
                    runtime->selectors[0].distributionStart == 5 &&
                    runtime->selectors[0].inverseDistributionSpan == 100000,
               "two-child MIP distribution was not transported")) return false;
    const auto original = cells;
    cells[0].hasNativeBounds = false;
    if (!Check(!foreverviewer::BuildNativeVpackerWorldMipRuntime(scene, *grid, cells),
               "guessed cell bounds enabled native MIP runtime")) return false;
    cells = original;
    cells[0].records.push_back(cells[0].records.front());
    if (!Check(!foreverviewer::BuildNativeVpackerWorldMipRuntime(scene, *grid, cells),
               "repeated selector accepted by frame-level MIP projection")) return false;
    cells = original;
    cells[0].key = {UINT32_MAX, 0, 0, 0};
    if (!Check(!foreverviewer::BuildNativeVpackerWorldMipRuntime(scene, *grid, cells),
               "invalid cell index enabled native MIP runtime")) return false;
    cells = original;
    cells[0].center[0] += 1;
    if (!Check(!foreverviewer::BuildNativeVpackerWorldMipRuntime(scene, *grid, cells),
               "different cell bounds enabled native MIP runtime")) return false;
    scene.mipSelectors[0].levelFarDistances.push_back(2000);
    return Check(!foreverviewer::BuildNativeVpackerWorldMipRuntime(scene, *grid, original),
                 "unsupported distribution silently enabled native MIP runtime");
}

bool TestNativeVpackerHighMipProviderOrder() {
    auto scene = NativeMipRefreshScene(5.0f, 20.0f);
    scene.hasVpackerBounds = true;
    scene.vpackerBoundsMin = {-16.0f, -16.0f, -16.0f};
    scene.vpackerBoundsMax = {16.0f, 16.0f, 16.0f};
    for (auto &object : scene.vpackerObjects)
        if (object.mipRecord) object.hasNativeMipRecord = true;
    scene.meshes.resize(1u);
    scene.meshes[0].boundsCenter = forevervalidator::Vector3{1, 2, 3};
    scene.meshes[0].nativeVertexPrelightSplitCount = 3u;
    scene.meshes[0].nativeVisualSplits.resize(3u);
    scene.meshes[0].nativeFaceCullDisabled = true;
    scene.instances.resize(8u);
    for (std::uint32_t i = 2u; i < scene.instances.size(); ++i) {
        auto &instance = scene.instances[i];
        instance.meshIndex = 0u;
        instance.staticVisionCorpus = true;
        instance.highMipLeaf.emplace();
        instance.worldTransform.translation = {4, 5, 6};
    }
    scene.instances[2].mipBindings = {{1u, 0u}};
    scene.instances[3].mipBindings = {{0u, 0u}};
    scene.instances[4].mipBindings = {{0u, 1u}};
    scene.instances[5].mipBindings = {{0u, 0u}, {1u, 0u}};
    scene.instances[5].highMipVisualPose.emplace();
    scene.instances[6].mipBindings = scene.instances[7].mipBindings = {{0u, 0u}};
    scene.instances[6].highMipLeaf.reset();
    scene.instances[7].highMipLeaf.reset();
    auto &pose = scene.instances[6].highMipVisualPose.emplace();
    pose.parentTransform.translation = {8, 9, 10};
    pose.localTransforms.resize(1u);
    pose.localTransforms[0].translation = {1, 2, 3};
    const auto verify = [&](const auto &providers, bool outside) {
        if (!providers) return false;
        std::vector<std::uint32_t> highSources;
        for (const auto &cells : providers->highMipCells)
            for (const auto &tree : cells) highSources.push_back(tree.object.sourceInstanceIndices.front());
        for (const auto &tree : providers->highMipOutside)
            highSources.push_back(tree.object.sourceInstanceIndices.front());
        if (highSources != std::vector<std::uint32_t>{3u, 6u, 2u} ||
            (providers->highMipOutside.size() == 3u) != outside) return false;
        const std::vector<std::uint32_t> levels{0u, 0u};
        const auto objects = foreverviewer::CollectNativeWorldPlaneObjects(*providers, {}, &levels);
        return objects.size() == 5u && objects[0]->sourceInstanceIndices == std::vector<std::uint32_t>{3u} &&
                objects[1]->sourceInstanceIndices == std::vector<std::uint32_t>{6u} &&
                objects[2]->sourceInstanceIndices == std::vector<std::uint32_t>{2u} &&
                !objects[0]->nativeFaceCullDisabled && !objects[1]->nativeFaceCullDisabled &&
                !objects[2]->nativeFaceCullDisabled &&
                objects[0]->ordinarySplits && objects[0]->ordinarySplits->first == 0u &&
                objects[0]->ordinarySplits->count == 3u &&
                objects[1]->ordinarySplits && objects[1]->ordinarySplits->first == 0u &&
                objects[1]->ordinarySplits->count == 3u &&
                objects[2]->ordinarySplits && objects[2]->ordinarySplits->first == 0u &&
                objects[2]->ordinarySplits->count == 3u &&
                objects[0]->visual && objects[0]->visual->center == std::array<float, 3>{1, 2, 3} &&
                objects[0]->visual->world && (*objects[0]->visual->world)[9] == 4.0f &&
                objects[0]->visual->localTransforms.empty() &&
                objects[1]->visual && objects[1]->visual->world && (*objects[1]->visual->world)[9] == 8.0f &&
                objects[1]->visual->localTransforms.size() == 1u &&
                objects[1]->visual->localTransforms[0][9] == 1.0f;
    };
    if (!Check(verify(foreverviewer::BuildNativeVpackerWorldPlaneCullScene(scene), false),
               "high callbacks followed source indices instead of cell MIP records")) return false;
    scene.vpackerBoundsMin = {64.0f, 64.0f, 64.0f};
    scene.vpackerBoundsMax = {96.0f, 96.0f, 96.0f};
    return Check(verify(foreverviewer::BuildNativeVpackerWorldPlaneCullScene(scene), true),
                 "overflow high callbacks lost their record order or visual pose");
}

bool TestNativeVpackerPrelightCellMembership() {
    auto scene = NativeMipRefreshScene(5.0f, 20.0f);
    scene.instances.resize(5u);
    scene.instances[2u].mipBindings.push_back({0u, 0u});
    scene.instances[3u].mipBindings.push_back({1u, 0u});
    scene.instances[4u].mipBindings.push_back({0u, 1u});
    auto cells = foreverviewer::BuildNativeVpackerMipRefreshCells(scene);
    const auto members = foreverviewer::NativeVpackerPrelightInstanceCells(scene, cells);
    if (!Check(members == std::vector<std::uint32_t>{0u, 0u, 0u, 0u, UINT32_MAX},
               "prelight omitted high MIP members or repeated the unregistered last level"))
        return false;
    cells.push_back(cells.front());
    cells.back().key = {2u, 0u, 0u, 0u};
    const auto ambiguous = foreverviewer::NativeVpackerPrelightInstanceCells(scene, cells);
    if (!Check(ambiguous[2u] == UINT32_MAX && ambiguous[3u] == UINT32_MAX,
               "ambiguous prelight cell ownership was accepted")) return false;
    cells.resize(1u);
    cells.front().supported = false;
    const auto unsupported = foreverviewer::NativeVpackerPrelightInstanceCells(scene, cells);
    return Check(std::all_of(unsupported.begin(), unsupported.end(),
                            [](auto cell) { return cell == UINT32_MAX; }),
                 "unproven cell registration supplied prelight candidates");
}

bool TestNativeVpackerMipRefreshIncludesLowDirectRecords() {
    auto scene = NativeMipRefreshScene(5.0f, 20.0f);
    const auto cells =
            foreverviewer::BuildNativeVpackerMipRefreshCells(scene);
    const auto refreshed =
            foreverviewer::NativeVpackerFreshMipSelectorIndices(
                    cells, {0.0f, 0.0f, 0.0f, -15.0f}, 1.0f, 1.0f);
    return Check(
            cells.size() == 1u && cells[0u].supported &&
                    cells[0u].center ==
                            std::array<float, 3u>{0.0f, 0.0f, 0.0f} &&
                    cells[0u].halfExtents ==
                            std::array<float, 3u>{3.0f, 4.0f, 0.0f} &&
                    cells[0u].lowMipThreshold == 20.0f &&
                    refreshed == std::vector<std::uint32_t>{0u, 1u},
            "CellAreAllMipLow did not refresh every direct record when the "
            "cell broad test failed");
}

bool TestNativeVpackerMipRefreshUsesExplicitPhysicalParent() {
    auto scene = NativeMipRefreshScene(10.0f, 10.0f);
    scene.vpackerObjects.resize(1u);
    scene.instances.clear();
    scene.mipSelectors.resize(1u);
    auto &physical = scene.vpackerObjects.front();
    physical.mipSelectorIndex = 0u;
    physical.sourceInstanceIndex = UINT32_MAX;
    physical.hasPackingBounds = true;
    physical.hasAlignedPackingBounds = true;
    physical.packingBoundsCenter = {
            0x1.81b346p+9f, 0x1.4e9d64p+7f, 0x1.5p+8f};
    physical.packingBoundsHalfExtents = {
            0x1.d4068p+1f, 0x1.d3ac86p+2f, 0x1.d0e2dcp+3f};
    scene.mipSelectors[0u].hasAlignedBounds = true;
    scene.mipSelectors[0u].boundsCenter = {100.0f, 200.0f, 300.0f};
    scene.mipSelectors[0u].boundsHalfExtents = {50.0f, 60.0f, 70.0f};

    const auto cells =
            foreverviewer::BuildNativeVpackerMipRefreshCells(scene);
    const foreverviewer::NativeVpackerMipRefreshRecord expectedRecord{
            0u,
            {0x1.81b346p+9f, 0x1.4e9d64p+7f, 0x1.5p+8f},
            {0x1.d4068p+1f, 0x1.d3ac86p+2f, 0x1.d0e2dcp+3f}};
    const float squaredY = expectedRecord.halfExtents[1u] *
            expectedRecord.halfExtents[1u];
    const float squaredX = expectedRecord.halfExtents[0u] *
            expectedRecord.halfExtents[0u];
    const float squaredZ = expectedRecord.halfExtents[2u] *
            expectedRecord.halfExtents[2u];
    const float recordRadius =
            std::sqrt((squaredY + squaredX) + squaredZ);
    return Check(
            cells.size() == 1u && cells[0u].supported &&
                    cells[0u].selectorIndices ==
                            std::vector<std::uint32_t>{0u} &&
                    cells[0u].records.size() == 1u &&
                    cells[0u].records[0u].selectorIndex ==
                            expectedRecord.selectorIndex &&
                    cells[0u].records[0u].center ==
                            expectedRecord.center &&
                    cells[0u].records[0u].halfExtents ==
                            expectedRecord.halfExtents &&
                    recordRadius == 0x1.0ab00ep+4f &&
                    foreverviewer::NativeVpackerFreshMipSelectorIndices(
                            cells, {0.0f, 0.0f, 0.0f, -10.0f},
                            1.0f, 1.0f) ==
                            std::vector<std::uint32_t>{0u},
            "physical VPacker member ignored its explicit native MIP parent");
}

bool TestNativeVpackerMipRefreshSupportsDirectEmptyRecord() {
    auto scene = NativeMipRefreshScene(10.0f, 10.0f);
    auto directRecord = scene.vpackerObjects[1u];
    // Rally selector 18. AddNewSolid passes this aligned SetMult result to
    // AddTreeMip. Reconstructing it through min/max changes center.z and
    // half.y, so the transported logical record is deliberately different.
    directRecord.boundsMin = {
            -0x1.faa6p-3f, 0x1.fffffcp+4f, -0x1.989dcp-2f};
    directRecord.boundsMax = {
            0x1.02a0b6p+5f, 0x1.084c76p+5f, 0x1.02a846p+5f};
    directRecord.boundsCenter = {
            0x1.00a61p+4f, 0x1.04263ap+5f, 0x1.feee14p+3f};
    directRecord.boundsHalfExtents = {
            0x1.049b5cp+4f, 0x1.098fp-1f, 0x1.05d982p+4f};
    scene.vpackerObjects = {directRecord};
    scene.instances.clear();
    scene.mipSelectors.resize(1u);
    scene.mipSelectors[0u].hasAlignedBounds = true;
    scene.mipSelectors[0u].boundsCenter = {
            0x1.00a61p+4f, 0x1.04263ap+5f, 0x1.feee16p+3f};
    scene.mipSelectors[0u].boundsHalfExtents = {
            0x1.049b5cp+4f, 0x1.098f18p-1f, 0x1.05d982p+4f};

    const auto cells =
            foreverviewer::BuildNativeVpackerMipRefreshCells(scene);
    scene.mipSelectors[0u].hasAlignedBounds = false;
    const auto fallbackCells =
            foreverviewer::BuildNativeVpackerMipRefreshCells(scene);
    return Check(
            cells.size() == 1u && cells[0u].supported &&
                    cells[0u].center ==
                            std::array<float, 3u>{
                                    0x1.00a61p+4f, 0x1.04263ap+5f,
                                    0x1.feee16p+3f} &&
                    cells[0u].halfExtents ==
                            std::array<float, 3u>{
                                    0x1.049b5cp+4f, 0x1.098f18p-1f,
                                    0x1.05d982p+4f} &&
                    cells[0u].selectorIndices ==
                            std::vector<std::uint32_t>{0u} &&
                    cells[0u].records.size() == 1u &&
                    cells[0u].records[0u].selectorIndex == 0u &&
                    cells[0u].records[0u].center ==
                            std::array<float, 3u>{
                                    0x1.00a61p+4f, 0x1.04263ap+5f,
                                    0x1.feee16p+3f} &&
                    cells[0u].records[0u].halfExtents ==
                            std::array<float, 3u>{
                                    0x1.049b5cp+4f, 0x1.098f18p-1f,
                                    0x1.05d982p+4f} &&
                    foreverviewer::NativeVpackerFreshMipSelectorIndices(
                            cells, {0.0f, 0.0f, 0.0f, -10.0f},
                            1.0f, 1.0f) ==
                            std::vector<std::uint32_t>{0u} &&
                    fallbackCells.size() == 1u &&
                    !fallbackCells[0u].supported,
            "empty low MIP tree lost its direct native AddTreeMip record");
}

bool TestNativeVpackerMipRefreshUsesNativeCellLevelRounding() {
    auto scene = NativeMipRefreshScene(5.0f, 20.0f);
    scene.hasVpackerBounds = true;
    scene.vpackerBoundsMin = {-8.0f, -8.0f, -8.0f};
    scene.vpackerBoundsMax = {8.0f, 8.0f, 8.0f};
    scene.vpackerLevelX = 1u;

    for (std::uint32_t selectorIndex = 0u; selectorIndex < 2u;
         ++selectorIndex) {
        auto &physical = scene.vpackerObjects[selectorIndex * 2u];
        const float centerX = selectorIndex == 0u ? -3.0f : 3.0f;
        physical.boundsMin = {centerX - 5.0f, 0.0f, 0.0f};
        physical.boundsMax = {centerX + 5.0f, 0.0f, 0.0f};
        physical.boundsCenter = {centerX, 0.0f, 0.0f};
        physical.boundsHalfExtents = {5.0f, 0.0f, 0.0f};
        scene.vpackerObjects[selectorIndex * 2u + 1u] = physical;
        scene.vpackerObjects[selectorIndex * 2u + 1u].mipRecord = true;
        scene.vpackerObjects[selectorIndex * 2u + 1u].mipSelectorIndex =
                selectorIndex;
        scene.vpackerObjects[selectorIndex * 2u + 1u]
                .sourceInstanceIndex = UINT32_MAX;
    }

    const auto cells =
            foreverviewer::BuildNativeVpackerMipRefreshCells(scene);
    return Check(
            cells.size() == 1u && cells[0u].supported &&
                    cells[0u].center ==
                            std::array<float, 3u>{0.0f, 0.0f, 0.0f} &&
                    cells[0u].halfExtents ==
                            std::array<float, 3u>{8.0f, 0.0f, 0.0f} &&
                    foreverviewer::NativeVpackerFreshMipSelectorIndices(
                            cells, {0.0f, 0.0f, 0.0f, -18.0f},
                            1.0f, 1.0f) ==
                            std::vector<std::uint32_t>{0u, 1u},
            "VPacker cell assignment truncated the native stored-log/FISTP "
            "level result");
}

bool TestNativeVpackerMipRefreshRepeatsDuplicateRecordUnion() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.instances.resize(2u);
    scene.mipSelectors.resize(1u);
    scene.mipSelectors[0u].levelFarDistances = {10.0f, 1000.0f};
    const std::array<forevervalidator::Vector3, 2u> centers{{
            {0x1.7c0cfep+9f, -0x1.9d482p+9f, 0x1.a76854p+7f},
            {-0x1.a69804p+5f, -0x1.9aa75ep+9f, 0x1.b296ap+9f}}};
    const std::array<forevervalidator::Vector3, 2u> halves{{
            {0x1.0af2dp+3f, 0x1.0cff3p+1f, 0x1.18d0fp-3f},
            {0x1.4e7ce4p+5f, 0x1.7c7a2ep+1f, 0x1.84d14p-2f}}};
    for (std::uint32_t index = 0u; index < 2u; ++index) {
        scene.instances[index].mipBindings.push_back({0u, 1u});
        sandbox::PhysicsSandboxVpackerObject object;
        object.boundsCenter = centers[index];
        object.boundsHalfExtents = halves[index];
        object.boundsMin = {centers[index].x - halves[index].x,
                            centers[index].y - halves[index].y,
                            centers[index].z - halves[index].z};
        object.boundsMax = {centers[index].x + halves[index].x,
                            centers[index].y + halves[index].y,
                            centers[index].z + halves[index].z};
        object.hasAlignedBounds = true;
        object.incrementsPackedShadowCount = false;
        object.sourceInstanceIndex = index;
        scene.vpackerObjects.push_back(object);
    }
    auto record = scene.vpackerObjects.front();
    record.mipRecord = true;
    record.mipSelectorIndex = 0u;
    record.sourceInstanceIndex = UINT32_MAX;
    scene.vpackerObjects.push_back(record);

    const auto cells =
            foreverviewer::BuildNativeVpackerMipRefreshCells(scene);
    return Check(
            cells.size() == 1u && cells[0u].supported &&
                    cells[0u].center == std::array<float, 3u>{
                            0x1.50e77cp+8f, -0x1.9bc002p+9f,
                            0x1.0e47ep+9f} &&
                    cells[0u].halfExtents == std::array<float, 3u>{
                            0x1.af8a18p+8f, 0x1.4a8fp+2f,
                            0x1.48feb4p+8f} &&
                    cells[0u].records.size() == 1u &&
                    cells[0u].records[0u].selectorIndex == 0u &&
                    cells[0u].records[0u].center ==
                            std::array<float, 3u>{
                                    centers[0u].x, centers[0u].y,
                                    centers[0u].z} &&
                    cells[0u].records[0u].halfExtents ==
                            std::array<float, 3u>{
                                    halves[0u].x, halves[0u].y,
                                    halves[0u].z},
            "duplicate AddTreeMip registration did not repeat the native "
            "insertion-order aligned-box union");
}

bool TestNativeVpackerMipRefreshUsesInclusiveBroadBoundary() {
    auto scene = NativeMipRefreshScene(5.0f, 10.0f);
    const auto atBoundary =
            foreverviewer::NativeVpackerFreshMipSelectorIndices(
                    scene, {0.0f, 0.0f, 0.0f, -15.0f}, 2.0f, 0.5f);
    const auto belowBoundary =
            foreverviewer::NativeVpackerFreshMipSelectorIndices(
                    scene,
                    {0.0f, 0.0f, 0.0f,
                     std::nextafter(-15.0f, 0.0f)},
                    1.0f, 1.0f);
    return Check(
            atBoundary.empty() &&
                    belowBoundary == std::vector<std::uint32_t>{0u, 1u},
            "CellAreAllMipLow broad threshold did not use native inclusive "
            "float comparison");
}

bool TestNativeVpackerMipRefreshUsesPackingCellAggregate() {
    auto scene = NativeMipRefreshScene(10.0f, 10.0f);
    scene.vpackerObjects.erase(scene.vpackerObjects.begin() + 2u,
                               scene.vpackerObjects.end());
    scene.instances.resize(1u);
    scene.mipSelectors.resize(1u);

    sandbox::PhysicsSandboxVpackerObject ordinary;
    ordinary.boundsMin = {-1.0f, -1.0f, 0.0f};
    ordinary.boundsMax = {1.0f, 1.0f, 0.0f};
    ordinary.hasPackingBounds = true;
    ordinary.packingBoundsMin = {-12.0f, -16.0f, 0.0f};
    ordinary.packingBoundsMax = {12.0f, 16.0f, 0.0f};
    ordinary.packingBoundsCenter = {0.0f, 0.0f, 0.0f};
    ordinary.packingBoundsHalfExtents = {12.0f, 16.0f, 0.0f};
    ordinary.hasAlignedPackingBounds = true;
    scene.vpackerObjects.insert(scene.vpackerObjects.begin(), ordinary);

    return Check(
            foreverviewer::NativeVpackerFreshMipSelectorIndices(
                    scene, {0.0f, 0.0f, 0.0f, -25.0f}, 1.0f, 1.0f) ==
                    std::vector<std::uint32_t>{0u},
            "CellAreAllMipLow used object extrema instead of the native "
            "packing-box cell aggregate");
}

bool TestNativeVpackerMipRefreshRejectsUnprovenRegistration() {
    auto scene = NativeMipRefreshScene(10.0f, 10.0f);
    scene.vpackerObjects.erase(scene.vpackerObjects.begin() + 2u,
                               scene.vpackerObjects.end());
    auto secondRecord = scene.vpackerObjects.back();
    secondRecord.mipSelectorIndex = 1u;
    scene.vpackerObjects.push_back(secondRecord);
    scene.instances[0u].mipBindings.push_back({1u, 1u});
    const auto ambiguous =
            foreverviewer::NativeVpackerFreshMipSelectorIndices(
                    scene, {0.0f, 0.0f, 0.0f, -10.0f}, 1.0f, 1.0f);

    sandbox::PhysicsSandboxRenderScene syntheticOnly;
    syntheticOnly.mipSelectors.resize(1u);
    syntheticOnly.mipSelectors[0u].levelFarDistances = {10.0f, 1000.0f};
    sandbox::PhysicsSandboxVpackerObject record;
    record.mipRecord = true;
    record.mipSelectorIndex = 0u;
    record.boundsMin = {-1.0f, -1.0f, -1.0f};
    record.boundsMax = {1.0f, 1.0f, 1.0f};
    syntheticOnly.vpackerObjects.push_back(record);
    const auto unsupported =
            foreverviewer::NativeVpackerFreshMipSelectorIndices(
                    syntheticOnly, {0.0f, 0.0f, 0.0f, -10.0f},
                    1.0f, 1.0f);
    return Check(
            ambiguous.empty() && unsupported.empty() &&
                    !foreverviewer::BuildNativeVpackerLightTree(scene, false) &&
                    !foreverviewer::BuildNativeVpackerLightTree(syntheticOnly, false),
            "fresh MIP selectors were invented without a unique transported "
            "native AddTreeMip registration");
}

bool TestSpotReceiverAccumulationAddsEachObjectOnce() {
    sandbox::PhysicsSandboxRenderScene scene;
    sandbox::PhysicsSandboxVpackerObject first;
    first.boundsMin = {-1.0f, 0x1.c6806ap+1f, 1000.0f};
    first.boundsMax = {1.0f, 0x1.c08676p+6f, 1002.0f};
    first.shaderVisibleId = 0x1000u;
    sandbox::PhysicsSandboxVpackerObject second = first;
    second.boundsMin.y = 0x1.b662f6p-1f;
    second.boundsMax.y = 0x1.019ef0p+7f;
    scene.vpackerObjects = {first, second};

    sandbox::PhysicsSandboxRenderLight light;
    light.direction = {0.0f, 0.0f, 1.0f};
    light.outerCosine = 0.9f;
    light.radius = 2000.0f;
    const auto bounds = foreverviewer::
            StandaloneLightMapAccumulatedSpotReceiverBoundsForTesting(
                    scene, light, {{{0.0f, 0.0f, 0.0f}},
                                   {{0.0f, 0.0f, 0.0f}}});
    return Check(
            bounds.size() == 2u && bounds[0u] == bounds[1u] &&
                    bounds[0u][1u] == 0x1.035552p+6f &&
                    bounds[0u][4u] == 0x1.ffd11ap+5f,
            "retained spot receiver objects were accumulated more than once");
}

bool TestVpackerShadowBoundsUseNativeTraversalOrder() {
    sandbox::PhysicsSandboxRenderScene scene;
    const auto addObject = [&](float minimumY, float maximumY, bool mip) {
        sandbox::PhysicsSandboxVpackerObject object;
        object.boundsMin = {0.0f, minimumY, 0.0f};
        object.boundsMax = {1.0f, maximumY, 1.0f};
        object.shaderVisibleId = 0x1000u;
        object.mipRecord = mip;
        scene.vpackerObjects.push_back(object);
    };
    // Source registration interleaves ordinary and MIP objects. Native's
    // cell traversal visits ordinary objects before MIP records; repeated
    // GmBoxAligned::Union recentering makes that order float-observable.
    addObject(0x1.a67218p+2f, 0x1.402976p+4f, false);
    addObject(-0x1.f7606ap+1f, 0x1.f4adc8p+2f, true);
    addObject(0x1.e992b8p+2f, 0x1.893378p+4f, false);
    addObject(0x1.b0d9cp-4f, 0x1.7c798p+3f, true);

    const auto bounds = foreverviewer::
            StandaloneLightMapVpackerShadowBoundsForTesting(scene);
    return Check(
            bounds == std::array<float, 6u>{
                    0.5f, 0x1.4a476cp+3f, 0.5f,
                    0.5f, 0x1.c81f84p+3f, 0.5f},
            "AllTreesHq shadow bounds ignored native cell traversal order");
}

bool TestPackedGeometryBoundsUseVertexExtrema() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.hasVpackerBounds = true;
    scene.vpackerBoundsMin = {0.0f, 0.0f, 0.0f};
    scene.vpackerBoundsMax = {1024.0f, 256.0f, 1024.0f};
    scene.vpackerLevelX = 1u;
    scene.vpackerLevelY = 1u;
    scene.vpackerLevelZ = 1u;

    const auto addSource = [&scene](
                                   const forevervalidator::Vector3
                                           &boundsMinimum,
                                   const forevervalidator::Vector3
                                           &boundsMaximum,
                                   const forevervalidator::Vector3
                                           &boundsCenter,
                                   const forevervalidator::Vector3
                                           &boundsHalf,
                                   const forevervalidator::Vector3
                                           &geometryMinimum,
                                   const forevervalidator::Vector3
                                           &geometryMaximum) {
        sandbox::PhysicsSandboxRenderMesh mesh;
        mesh.vertices.resize(2u);
        mesh.vertices[0u].position = geometryMinimum;
        mesh.vertices[1u].position = geometryMaximum;
        scene.meshes.push_back(std::move(mesh));

        sandbox::PhysicsSandboxRenderInstance instance;
        instance.meshIndex = static_cast<std::uint32_t>(
                scene.meshes.size() - 1u);
        scene.instances.push_back(instance);

        sandbox::PhysicsSandboxVpackerObject object;
        object.boundsMin = boundsMinimum;
        object.boundsMax = boundsMaximum;
        object.boundsCenter = boundsCenter;
        object.boundsHalfExtents = boundsHalf;
        object.hasAlignedBounds = true;
        object.packingShaderIndex = 7u;
        object.packingVertexCount = 3u;
        object.packable = true;
        object.sourceInstanceIndex = static_cast<std::uint32_t>(
                scene.instances.size() - 1u);
        scene.vpackerObjects.push_back(object);
    };

    addSource(
            {0x1.fffffep+8f, 0x1.1c700ep+6f, 0x1.fffffep+7f},
            {0x1.1p+9f, 0x1.3ffffep+6f, 0x1.200002p+8f},
            {0x1.08p+9f, 0x1.2e3806p+6f, 0x1.1p+8f},
            {0x1.000014p+4f, 0x1.1c7f7cp+2f, 0x1.000014p+4f},
            {0x1.fffffep+8f, 0x1.1c700ep+6f, 0x1.fffffep+7f},
            {0x1.1p+9f, 0x1.3ffffep+6f, 0x1.200002p+8f});
    addSource(
            {0x1.fffffep+8f, 0x1.554d4cp+6f, 0x1.2bce76p+8f},
            {0x1.1p+9f, 0x1.7d52cp+6f, 0x1.34318ap+8f},
            {0x1.08p+9f, 0x1.695006p+6f, 0x1.3p+8f},
            {0x1.000014p+4f, 0x1.402b94p+2f, 0x1.0c626p+2f},
            {0x1p+9f, 0x1.554d4cp+6f, 0x1.2bce76p+8f},
            {0x1.1p+9f, 0x1.7d52cp+6f, 0x1.343188p+8f});
    addSource(
            {0x1.fffffep+8f, 0x1.7eb8aep+6f, 0x1.3ffffep+8f},
            {0x1.1p+9f, 0x1.9ffffep+6f, 0x1.600002p+8f},
            {0x1.08p+9f, 0x1.8f5c56p+6f, 0x1.5p+8f},
            {0x1.000012p+4f, 0x1.0a3a74p+2f, 0x1.000014p+4f},
            {0x1.fffffep+8f, 0x1.7eb8aep+6f, 0x1.4p+8f},
            {0x1.1p+9f, 0x1.9ffffcp+6f, 0x1.600002p+8f});

    const auto packed = foreverviewer::
            StandaloneLightMapPackedBoundsForTesting(scene);
    const std::vector<std::array<float, 6u>> expected{{
            {0x1.08p+9f, 0x1.5e3806p+6f, 0x1.3p+8f,
             0x1.00001p+4f, 0x1.071fd8p+4f, 0x1.800008p+5f}}};
    return Check(
            packed == expected,
            "packed visual bounds did not use staged vertex extrema");
}

bool TestNativePackingMapping() {
    auto scene = ReceiverScene(false);
    sandbox::PhysicsSandboxRenderInstance packedInstance;
    packedInstance.corpusIdentity = 52u;
    packedInstance.meshIndex = 0u;
    packedInstance.materialIndex = 0u;
    scene.instances.push_back(packedInstance);
    const auto mappings = foreverviewer::BuildPreLightMappings(scene, 160u);
    if (!Check(mappings.size() == scene.instances.size(),
               "prelight mapping count is wrong")) {
        return false;
    }
    const auto &mapping = mappings[0];
    if (!Check(
            mapping[0] > 0.0f && mapping[1] > 0.0f &&
            mapping[2] >= 0.0f && mapping[2] < 1.0f &&
            mapping[3] >= 0.0f && mapping[3] < 1.0f,
            "native prelight packer did not allocate the receiver")) {
        return false;
    }
    const auto &packedMapping = mappings[1];
    return Check(
            std::abs(packedMapping[0] - 0.5375f) < 1.0e-6f &&
            std::abs(packedMapping[1] - 0.8875f) < 1.0e-6f &&
            std::abs(packedMapping[2] - 0.00625f) < 1.0e-6f &&
            std::abs(packedMapping[3] - 0.00625f) < 1.0e-6f,
            "native packed geometry mapping was divided by its block span");
}

bool TestNativePackingRejectsInvalidFootprint() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.instances.emplace_back();
    sandbox::PhysicsSandboxPreLightCorpus corpus;
    corpus.identity = 1u;
    corpus.lightMapBlockCount = 1u;
    corpus.provenance.sceneObjectId = "Warp";
    scene.preLightCorpuses.push_back(corpus);
    scene.instances[0].corpusIdentity = 1u;
    const auto invalid = foreverviewer::BuildPreLightMappings(scene, 2048u);
    if (!Check(invalid.empty(), "packed 6x10 footprint indexed an 8x8 grid")) return false;
    scene.preLightCorpuses[0].lightMapBlockCount = 2u;
    const auto ordinary = foreverviewer::BuildPreLightMappings(scene, 2048u);
    if (!Check(ordinary.size() == 1u && ordinary[0][0] > 0.0f && ordinary[0][1] > 0.0f,
            "non-single-block Warp was incorrectly treated as packed")) return false;
    scene.preLightCorpuses.clear();
    const auto empty = foreverviewer::BuildPreLightMappings(scene, 2048u);
    return Check(empty.size() == 1u && empty[0] == std::array<float, 4>{},
            "empty scene acquired a phantom packed allocation");
}

bool TestNativePackingAlignmentTracksAtlasMipCount() {
    const auto scene = ReceiverScene(false);
    // The receiver is the first span at (6,6) of the 11x11 grid. Reset's
    // 4/8/16/32-pixel partition boundaries scale together, but its one-pixel
    // gutter does not. In particular the native 8k width is 752, not 744.
    struct Fixture { std::uint32_t size, start, width; };
    for (const auto fixture : {Fixture{2048u, 1116u, 188u},
                              Fixture{4096u, 2232u, 376u},
                              Fixture{8192u, 4464u, 752u},
                              Fixture{16384u, 8928u, 1504u}}) {
        const auto mappings = foreverviewer::BuildPreLightMappings(scene, fixture.size);
        const float size = static_cast<float>(fixture.size);
        const std::array<float, 4> expected{
                (fixture.width - 2u) / size, (fixture.width - 2u) / size,
                (fixture.start + 1u) / size, (fixture.start + 1u) / size};
        if (!Check(mappings.size() == 1u && mappings[0] == expected,
                "native atlas alignment did not track its mip level count")) return false;
    }
    return true;
}

bool TestNativePackingColumnCountUsesX87Rounding() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.meshes.push_back(HorizontalQuad(0.0f, 1.0f, true));
    for (std::uint64_t identity = 1u; identity <= 2481u; ++identity) {
        sandbox::PhysicsSandboxPreLightCorpus corpus;
        corpus.identity = identity;
        corpus.lightMapBlockCount = 1u;
        corpus.boundsMin = {-1.0f, 0.0f, -1.0f};
        corpus.boundsMax = {1.0f, 0.0f, 1.0f};
        scene.preLightCorpuses.push_back(corpus);
    }
    sandbox::PhysicsSandboxPreLightCorpus packedCorpus;
    packedCorpus.identity = 2482u;
    packedCorpus.lightMapBlockCount = 1u;
    packedCorpus.provenance.sceneObjectId = "Warp";
    scene.preLightCorpuses.push_back(packedCorpus);

    sandbox::PhysicsSandboxRenderInstance instance;
    instance.corpusIdentity = 1u;
    instance.meshIndex = 0u;
    scene.instances.push_back(instance);

    const auto mappings = foreverviewer::BuildPreLightMappings(scene, 2048u);
    return Check(
            mappings.size() == 1u &&
                    std::abs(mappings[0][2] - 241.0f / 2048.0f) < 1.0e-7f,
            "native packer truncated its x87-rounded column count");
}

bool TestNativePackingSortPreservesAlignedBoxCenter() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.meshes.push_back(HorizontalQuad(0.0f, 1.0f, true));
    for (std::uint64_t identity = 3u; identity <= 51u; ++identity) {
        sandbox::PhysicsSandboxPreLightCorpus corpus;
        corpus.identity = identity;
        corpus.lightMapBlockCount = 1u;
        corpus.boundsMin = {-1.0f, 0.0f, -1.0f};
        corpus.boundsMax = {1.0f, 0.0f, 1.0f};
        scene.preLightCorpuses.push_back(corpus);
    }
    sandbox::PhysicsSandboxPreLightCorpus rounded;
    rounded.identity = 1u;
    rounded.lightMapBlockCount = 1u;
    rounded.boundsMin = {-1.0f, 0.0f, 16.177784f};
    rounded.boundsMax = {1.0f, 0.0f, 79.82222f};
    rounded.boundsCenter = {0.0f, 0.0f,
                            std::nextafter(48.0f, 49.0f)};
    rounded.boundsHalfExtents = {1.0f, 0.0f, 31.82222f};
    rounded.hasAlignedBounds = true;
    scene.preLightCorpuses.push_back(rounded);

    sandbox::PhysicsSandboxPreLightCorpus exact = rounded;
    exact.identity = 2u;
    exact.boundsMin.z = 32.0f;
    exact.boundsMax.z = 64.0f;
    exact.boundsCenter.z = 48.0f;
    exact.boundsHalfExtents.z = 16.0f;
    scene.preLightCorpuses.push_back(exact);
    sandbox::PhysicsSandboxPreLightCorpus warp;
    warp.identity = 52u;
    warp.lightMapBlockCount = 1u;
    warp.provenance.sceneObjectId = "Warp";
    scene.preLightCorpuses.push_back(warp);

    for (std::uint64_t identity : {1u, 2u}) {
        sandbox::PhysicsSandboxRenderInstance instance;
        instance.corpusIdentity = identity;
        instance.meshIndex = 0u;
        scene.instances.push_back(instance);
    }
    const auto mappings = foreverviewer::BuildPreLightMappings(scene, 160u);
    return Check(
            mappings.size() == 2u &&
                    mappings[1u][2u] > mappings[0u][2u] &&
                    mappings[0u][3u] > mappings[1u][3u],
            "native packer reconstructed its stable-sort center from min/max");
}

bool TestRasterDepthBiasSelectsShadowWinner() {
    using Triangle = std::array<std::array<float, 3u>, 3u>;
    const std::vector<Triangle> triangles{
            Triangle{{
                    {-1.0f, -1.0f, 0.3f},
                    { 1.0f, -1.0f, 0.7f},
                    { 0.0f,  1.0f, 0.5f}}},
            Triangle{{
                    {-1.0f, -1.0f, 0.51f},
                    { 1.0f, -1.0f, 0.51f},
                    { 0.0f,  1.0f, 0.51f}}}};
    float rawDistance = 0.0f;
    const std::uint32_t winner =
            foreverviewer::StandaloneLightMapBiasedShadowWinnerForTesting(
                    triangles, &rawDistance);
    return Check(
            winner == 1u && std::abs(rawDistance - 0.51f) < 1.0e-6f,
            "fixed-function depth bias did not select the farther flat caster");
}

bool TestSpotMipUsesPerspectiveFrustumHeight() {
    // Captured from Warp sample 48 on Nadeo PlatformD1. The native caster is
    // the quality-0 StadiumControlRoadGlass tree. Without the perspective
    // half-height scale this distance incorrectly selects quality 1.
    return Check(
            foreverviewer::StandaloneLightMapSpotMipLevelForTesting(
                    {96.0f, 4096.0f}, 214.12528f,
                    -0.18431498f, 0.33412096f) == 0u,
            "spot shadow MIP selection ignored its perspective frustum height");
}

bool TestSpotMipUsesAlignedBoxBoundingSphere() {
    // PlatformD1 atlas (313,148), WarpStands samples 42 and 43. Native
    // CellAreAllMipLow keeps sample 42 on quality 1, but sample 43 crosses
    // to quality 0. Projecting the aligned box onto the light DOV instead of
    // subtracting AddTreeMip's bounding-sphere radius leaves both at quality
    // 1 and makes samples 43 and 47 incorrectly illuminate the receiver.
    constexpr std::array<float, 3u> HalfExtents{
            0x1p+4f, 0x1.1c6f9p+3f, 0x1.ffffe8p+3f};
    const std::vector<float> farDistances{0x1.8p+5f, 0x1p+12f};
    const std::uint32_t outer = foreverviewer::
            StandaloneLightMapSpotMipLevelFromAlignedBoundsForTesting(
                    farDistances, 0x1.1d9048p+10f, HalfExtents,
                    0x1.c665cep+9f,
                    -0x1.097062p-2f, 0x1.097062p-2f);
    const std::uint32_t inner = foreverviewer::
            StandaloneLightMapSpotMipLevelFromAlignedBoundsForTesting(
                    farDistances, 0x1.1d118cp+10f, HalfExtents,
                    0x1.ce3a22p+9f,
                    -0x1.fcdc7cp-3f, 0x1.fcdc7cp-3f);
    return Check(
            outer == 1u && inner == 0u,
            "spot shadow MIP selection did not use the native aligned-box "
            "bounding sphere");
}

bool TestShadowAlphaUsesNativeDdsRowOrder() {
    sandbox::PhysicsSandboxRenderTexture texture;
    texture.width = 1u;
    texture.height = 2u;
    texture.rgbaPixels = {
            255u, 255u, 255u, 0u,
            255u, 255u, 255u, 255u};
    sandbox::PhysicsSandboxRenderTexture tieTexture;
    tieTexture.width = 1u;
    tieTexture.height = 2u;
    tieTexture.rgbaPixels = {
            255u, 255u, 255u, 85u,
            255u, 255u, 255u, 0u};
    // Addressing happens in native top-down space, then maps into the
    // bottom-up decoded rows. Reversing the row endpoints changes 42.5 from
    // 42 to 43 because Gallivm rounds the signed lerp delta to nearest-even.
    return Check(
            foreverviewer::StandaloneLightMapSampleAlphaForTesting(
                    texture, {0.5f, 0.25f}, 0.0f) == 255u &&
            foreverviewer::StandaloneLightMapSampleAlphaForTesting(
                    texture, {0.5f, 0.75f}, 0.0f) == 0u &&
            foreverviewer::StandaloneLightMapSampleAlphaForTesting(
                    tieTexture, {0.5f, 0.5f}, 0.0f) == 42u,
            "shadow alpha sampling did not mirror native DDS row order");
}

bool TestShadowAlphaUsesNativeClampAddressing() {
    sandbox::PhysicsSandboxRenderTexture texture;
    texture.width = 1u;
    texture.height = 4u;
    // The native D3D upload reverses these CPU-side DDS rows. PlatformD1's
    // WarpStands sample 22 filters beyond the last GPU row at a coarse mip;
    // its CLAMP sampler keeps alpha 62 instead of wrapping into alpha 10.
    texture.rgbaPixels = {
            255u, 255u, 255u, 62u,
            255u, 255u, 255u, 30u,
            255u, 255u, 255u, 20u,
            255u, 255u, 255u, 10u};
    return Check(
            foreverviewer::StandaloneLightMapSampleAddressedAlphaForTesting(
                    texture, {0.5f, 0.95f}, 0.0f, {2u, 2u}) == 62u &&
            foreverviewer::StandaloneLightMapSampleAlphaForTesting(
                    texture, {0.5f, 0.95f}, 0.0f) != 62u,
            "shadow alpha ignored the native clamp sampler address");
}

bool TestShadowAlphaQuantizesFilteredUnorm() {
    sandbox::PhysicsSandboxRenderTexture texture;
    texture.width = 2u;
    texture.height = 1u;
    texture.rgbaPixels = {
            255u, 255u, 255u, 50u,
            255u, 255u, 255u, 51u};
    // Gallivm rounds each normalized 8-bit lerp to nearest-even before the
    // next spatial or mip interpolation stage.
    sandbox::PhysicsSandboxRenderTexture mipTexture;
    mipTexture.width = 1u;
    mipTexture.height = 1u;
    mipTexture.rgbaPixels = {255u, 255u, 255u, 50u};
    for (const std::uint8_t alpha : {50u, 51u}) {
        sandbox::PhysicsSandboxRenderTexture::MipLevel mip;
        mip.width = 1u;
        mip.height = 1u;
        mip.rgbaPixels = {255u, 255u, 255u, alpha};
        mipTexture.mipLevels.push_back(std::move(mip));
    }
    return Check(
            foreverviewer::StandaloneLightMapSampleAlphaForTesting(
                    mipTexture, {0.5f, 0.5f}, 0.5f) == 50u,
            "shadow alpha did not preserve llvmpipe fixed-point filtering");
}

bool TestOpenPlaneAndThreadDeterminism() {
    const auto scene = ReceiverScene(false);
    foreverviewer::StandaloneLightMapBakeOptions options;
    options.atlasSize = 160u;
    options.lightMapCompute = 1u;
    options.sunDirection = {0.0f, 1.0f, 0.0f};
    options.threadCount = 1u;

    foreverviewer::StandaloneLightMapBakeResult serial;
    std::string diagnostic;
    if (!Check(foreverviewer::BakeStandaloneLightMap(
                       scene, options, &serial, &diagnostic),
               diagnostic.c_str())) {
        return false;
    }
    const auto values = CoveredValues(serial);
    if (!Check(!values.empty(), "open plane produced no light-map texels")) {
        return false;
    }
    if (!Check(std::all_of(values.begin(), values.end(), [](const auto &value) {
                    return value[0] == 255u && value[1] == 255u;
                }),
               "an unoccluded upward plane was not fully lit")) {
        return false;
    }

    options.threadCount = 4u;
    foreverviewer::StandaloneLightMapBakeResult parallel;
    if (!Check(foreverviewer::BakeStandaloneLightMap(
                       scene, options, &parallel, &diagnostic),
               diagnostic.c_str())) {
        return false;
    }
    return Check(serial.rgbaPixels == parallel.rgbaPixels &&
                         serial.instanceMappings == parallel.instanceMappings,
                 "standalone light-map output depends on thread count");
}

bool TestRgbDirectionalCacheMode() {
    auto scene = ReceiverScene(false);
    scene.materials[0].shaderRequirementFlags = 0x1000u;
    foreverviewer::StandaloneLightMapBakeOptions options;
    options.atlasSize = 160u;
    options.lightMapCompute = 1u;
    options.sunDirection = {0.0f, 1.0f, 0.0f};
    options.directionalColor = {0.5f, 0.25f, 1.0f};
    options.ambientDirectionalAsRedGreen = false;
    options.directionalSampleCount = 1u;
    options.directionalHalfAngleDegrees = 0.0f;
    options.threadCount = 1u;
    for (std::size_t face = 0u;
         face < options.rgbAmbientCubeFaces.size(); ++face) {
        options.rgbAmbientCubeFaces[face].push_back({
                1u, 1u,
                {static_cast<std::uint8_t>(10u + face),
                 static_cast<std::uint8_t>(20u + face),
                 static_cast<std::uint8_t>(30u + face), 255u}});
    }
    options.rgbAmbientCubeFaces[2u][0u].rgbaPixels = {
            32u, 64u, 96u, 255u};

    foreverviewer::StandaloneLightMapBakeResult result;
    std::string diagnostic;
    if (!Check(foreverviewer::BakeStandaloneLightMap(
                       scene, options, &result, &diagnostic),
               diagnostic.c_str())) {
        return false;
    }
    for (std::size_t texel = 0u; texel < result.coverageMask.size(); ++texel) {
        if (result.coverageMask[texel] == 0u) continue;
        const std::size_t pixel = texel * 4u;
        if (!Check(result.rgbaPixels[pixel + 0u] == 160u &&
                           result.rgbaPixels[pixel + 1u] == 128u &&
                           result.rgbaPixels[pixel + 2u] == 255u,
                   "RGB cache mode did not add cube ambient and directional color")) {
            return false;
        }
    }

    sandbox::PhysicsSandboxMaterialBitmap authoredAmbient;
    authoredAmbient.samplerName = "CubeAmbient";
    scene.materials[0].bitmaps.push_back(authoredAmbient);
    foreverviewer::StandaloneLightMapBakeResult authoredResult;
    if (!Check(foreverviewer::BakeStandaloneLightMap(
                       scene, options, &authoredResult, &diagnostic),
               diagnostic.c_str())) {
        return false;
    }
    for (std::size_t texel = 0u;
         texel < authoredResult.coverageMask.size(); ++texel) {
        if (authoredResult.coverageMask[texel] == 0u) continue;
        const std::size_t pixel = texel * 4u;
        if (!Check(authoredResult.rgbaPixels[pixel + 0u] == 128u &&
                           authoredResult.rgbaPixels[pixel + 1u] == 64u &&
                           authoredResult.rgbaPixels[pixel + 2u] == 255u,
                   "authored CubeAmbient layer received the RGB base pass")) {
            return false;
        }
    }
    return true;
}

bool TestRgbBallLightDoesNotCastShadows() {
    const auto bake = [](bool roof,
                         foreverviewer::StandaloneLightMapBakeResult *result) {
        auto scene = ReceiverScene(roof);
        sandbox::PhysicsSandboxRenderLight light;
        light.type = sandbox::PhysicsSandboxRenderLightType::Ball;
        light.position = {0.0f, 1.0f, 0.0f};
        light.flags = 1u;
        light.radius = 256.0f;
        scene.lights.push_back(light);

        foreverviewer::StandaloneLightMapBakeOptions options;
        options.atlasSize = 160u;
        options.lightMapCompute = 1u;
        options.ambientDirectionalAsRedGreen = false;
        options.directionalColor = {0.0f, 0.0f, 0.0f};
        options.directionalSampleCount = 1u;
        options.threadCount = 1u;
        std::string diagnostic;
        return foreverviewer::BakeStandaloneLightMap(scene, options, result,
                                                     &diagnostic);
    };

    foreverviewer::StandaloneLightMapBakeResult open;
    foreverviewer::StandaloneLightMapBakeResult roofed;
    if (!Check(bake(false, &open) && bake(true, &roofed),
               "RGB ball-light fixture failed to bake")) {
        return false;
    }
    const auto values = CoveredValues(open);
    const auto roofedValues = CoveredValues(roofed);
    return Check(!values.empty() &&
                         std::all_of(values.begin(), values.end(),
                                     [](const auto &value) {
                                         return value[0] > 0u;
                                     }) &&
                         values == roofedValues,
                 "RGB ball light incorrectly cast a shadow");
}

bool TestRgbDirectLightAccumulatesOverlappingFragments() {
    const auto bake = [](bool duplicate,
                         foreverviewer::StandaloneLightMapBakeResult *result) {
        auto scene = ReceiverScene(false);
        if (duplicate)
            scene.instances.push_back(scene.instances.front());

        sandbox::PhysicsSandboxRenderLight light;
        light.type = sandbox::PhysicsSandboxRenderLightType::Ball;
        light.position = {0.0f, 1.0f, 0.0f};
        light.color = {0.25f, 0.0f, 0.0f};
        light.flags = 1u;
        light.radius = 256.0f;
        scene.lights.push_back(light);

        foreverviewer::StandaloneLightMapBakeOptions options;
        options.atlasSize = 160u;
        options.lightMapCompute = 1u;
        options.ambientDirectionalAsRedGreen = false;
        options.directionalColor = {0.0f, 0.0f, 0.0f};
        options.directionalSampleCount = 1u;
        options.threadCount = 1u;
        std::string diagnostic;
        return foreverviewer::BakeStandaloneLightMap(scene, options, result,
                                                     &diagnostic);
    };

    foreverviewer::StandaloneLightMapBakeResult single;
    foreverviewer::StandaloneLightMapBakeResult duplicate;
    if (!Check(bake(false, &single) && bake(true, &duplicate),
               "RGB overlap fixture failed to bake")) {
        return false;
    }
    std::uint8_t singleMaximum = 0u;
    std::uint8_t duplicateMaximum = 0u;
    for (std::size_t texel = 0u; texel < single.coverageMask.size(); ++texel) {
        if (single.coverageMask[texel] == 0u)
            continue;
        singleMaximum = std::max(singleMaximum, single.rgbaPixels[texel * 4u]);
        duplicateMaximum =
                std::max(duplicateMaximum, duplicate.rgbaPixels[texel * 4u]);
    }
    return Check(singleMaximum > 0u &&
                         duplicateMaximum >= 2u * singleMaximum - 1u,
                 "direct RGB light discarded an overlapping atlas fragment");
}

bool TestRgbSpotLightIgnoresDirectionalCasterDelay() {
    const auto bake = [](bool delayed,
                         foreverviewer::StandaloneLightMapBakeResult *result) {
        auto scene = ReceiverScene(true);
        if (delayed)
            scene.materials[1].shaderFlags |= 0x10000u;

        scene.instances[0].vpackerRegisteredObject = true;
        scene.instances[0].hasVpackerTreeBounds = true;
        scene.instances[0].vpackerTreeBoundsMin = {-1.0f, 0.0f, -1.0f};
        scene.instances[0].vpackerTreeBoundsMax = {1.0f, 0.0f, 1.0f};
        scene.instances[1].vpackerRegisteredObject = true;
        scene.instances[1].hasVpackerTreeBounds = true;
        scene.instances[1].vpackerTreeBoundsMin = {-4.0f, 0.2f, -4.0f};
        scene.instances[1].vpackerTreeBoundsMax = {4.0f, 0.2f, 4.0f};
        scene.vpackerObjects.push_back(
                {{-1.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 1.0f}, 0x1000u});
        scene.vpackerObjects.push_back(
                {{-4.0f, 0.2f, -4.0f}, {4.0f, 0.2f, 4.0f}, 0x1000u});

        sandbox::PhysicsSandboxRenderLight light;
        light.type = sandbox::PhysicsSandboxRenderLightType::Spot;
        light.position = {0.0f, 2.0f, 0.0f};
        light.direction = {0.0f, -1.0f, 0.0f};
        light.worldTransform.basisX = {1.0f, 0.0f, 0.0f};
        light.worldTransform.basisY = {0.0f, 0.0f, 1.0f};
        light.worldTransform.basisZ = {0.0f, -1.0f, 0.0f};
        light.flags = 1u;
        light.radius = 4.0f;
        light.innerCosine = 0.9f;
        light.outerCosine = 0.8f;
        light.color = {1.0f, 1.0f, 1.0f};
        scene.lights.push_back(light);

        foreverviewer::StandaloneLightMapBakeOptions options;
        options.atlasSize = 160u;
        options.lightMapCompute = 1u;
        options.ambientDirectionalAsRedGreen = false;
        options.directionalColor = {0.0f, 0.0f, 0.0f};
        options.directionalSampleCount = 1u;
        options.pointLightSampleCount = 1u;
        options.threadCount = 1u;
        std::string diagnostic;
        return foreverviewer::BakeStandaloneLightMap(
                scene, options, result, &diagnostic);
    };

    foreverviewer::StandaloneLightMapBakeResult ordinary;
    foreverviewer::StandaloneLightMapBakeResult delayed;
    if (!Check(bake(false, &ordinary) && bake(true, &delayed),
               "RGB spot-light delay fixture failed to bake")) {
        return false;
    }
    const auto ordinaryValues = CoveredValues(ordinary);
    const auto delayedValues = CoveredValues(delayed);
    return Check(
            !ordinaryValues.empty() && ordinaryValues == delayedValues &&
                    std::all_of(
                            ordinaryValues.begin(), ordinaryValues.end(),
                            [](const auto &value) { return value[0] == 0u; }),
            "RGB spot light applied the directional delayed-caster offset");
}

bool TestShadowVolumeIncludesVpackerRootCell() {
    auto scene = ReceiverScene(true);
    scene.hasVpackerBounds = true;
    scene.vpackerBoundsMin = {-8.0f, -8.0f, -8.0f};
    scene.vpackerBoundsMax = { 8.0f,  8.0f,  8.0f};
    scene.vpackerLevelX = 1u;
    scene.vpackerLevelY = 1u;
    scene.vpackerLevelZ = 1u;
    scene.materials[0].shaderVisibleId = 0x1001u;
    scene.materials[1].shaderVisibleId = 0x1001u;
    scene.instances[0].hasVpackerTreeBounds = true;
    scene.instances[0].vpackerTreeBoundsMin = {-1.0f, 0.0f, -1.0f};
    scene.instances[0].vpackerTreeBoundsMax = { 1.0f, 0.0f,  1.0f};
    scene.instances[1].hasVpackerTreeBounds = true;
    scene.instances[1].vpackerTreeBoundsMin = {-16.0f, 0.2f, -16.0f};
    scene.instances[1].vpackerTreeBoundsMax = { 16.0f, 0.2f,  16.0f};
    // Preserve the nonzero native item state used by ordinary static trees.
    scene.instances[0].shadowTexCastedCount = 1u;
    scene.instances[1].shadowTexCastedCount = 1u;

    foreverviewer::StandaloneLightMapBakeOptions options;
    options.atlasSize = 160u;
    options.lightMapCompute = 2u;
    options.sunDirection = {0.0f, 1.0f, 0.0f};
    options.threadCount = 1u;
    foreverviewer::StandaloneLightMapBakeResult result;
    std::string diagnostic;
    if (!Check(foreverviewer::BakeStandaloneLightMap(
                       scene, options, &result, &diagnostic),
               diagnostic.c_str())) {
        return false;
    }
    const auto values = CoveredValues(result);
    const auto maximumGreen = std::max_element(
            values.begin(), values.end(),
            [](const auto &lhs, const auto &rhs) {
                return lhs[1] < rhs[1];
            });
    const auto maximumRed = std::max_element(
            values.begin(), values.end(),
            [](const auto &lhs, const auto &rhs) {
                return lhs[0] < rhs[0];
            });
    return Check(
            !values.empty() && maximumGreen->at(1u) == 0u &&
                    maximumRed->at(0u) < 255u,
            "AllTreesHq did not include the VPacker root-cell caster");
}

bool TestAmbientVpackerSkipsRootCell() {
    auto scene = ReceiverScene(true);
    scene.hasVpackerBounds = true;
    scene.vpackerBoundsMin = {-8.0f, -8.0f, -8.0f};
    scene.vpackerBoundsMax = { 8.0f,  8.0f,  8.0f};
    scene.vpackerLevelX = 1u;
    scene.vpackerLevelY = 1u;
    scene.vpackerLevelZ = 1u;

    // The receiver fits an ordinary octree cell, while the oversized roof is
    // stored in the loose octree's root fallback. Both corpuses opt into the
    // optimized shadow path, making the only pass difference native's ambient
    // shadow flag 0x400.
    scene.instances[0].hasVpackerTreeBounds = true;
    scene.instances[0].vpackerTreeBoundsMin = {-1.0f, 0.0f, -1.0f};
    scene.instances[0].vpackerTreeBoundsMax = { 1.0f, 0.0f,  1.0f};
    scene.instances[1].hasVpackerTreeBounds = true;
    scene.instances[1].vpackerTreeBoundsMin = {-16.0f, 0.2f, -16.0f};
    scene.instances[1].vpackerTreeBoundsMax = { 16.0f, 0.2f,  16.0f};
    for (auto &instance : scene.instances) {
        instance.vpackerRegisteredObject = true;
        instance.vpackerShaderVisibleId = 0x1000u;
        instance.shadowTexCastedCount = 1u;
    }

    foreverviewer::StandaloneLightMapBakeOptions options;
    options.atlasSize = 160u;
    options.lightMapCompute = 2u;
    options.sunDirection = {0.0f, 1.0f, 0.0f};
    options.threadCount = 1u;
    foreverviewer::StandaloneLightMapBakeResult result;
    std::string diagnostic;
    if (!Check(foreverviewer::BakeStandaloneLightMap(
                       scene, options, &result, &diagnostic),
               diagnostic.c_str())) {
        return false;
    }
    const auto values = CoveredValues(result);
    return Check(
            !values.empty() &&
                    std::all_of(values.begin(), values.end(),
                                [](const auto &value) {
                                    return value[0] == 255u && value[1] == 0u;
                                }),
            "ambient VPacker did not skip only the root-cell caster");
}

bool TestAmbientSamplesPreserveArchivedLength() {
    const auto scene = ReceiverScene(false);
    foreverviewer::StandaloneLightMapBakeOptions options;
    options.atlasSize = 160u;
    options.lightMapCompute = 2u;
    options.sunDirection = {0.0f, 1.0f, 0.0f};
    options.directionalHalfAngleDegrees = 0.0f;
    options.threadCount = 1u;
    // A valid near-unit archived point, repeated to isolate the shader's
    // magnitude contract from sphere distribution and visibility. Native
    // uploads y=-0.1995, not the y of a renormalized direction.
    const float y = -0.1995f;
    const float x = std::sqrt(1.0f - y * y) * 0.999f;
    options.ambientSamples.assign(4u, {{x, y, 0.0f}});
    foreverviewer::StandaloneLightMapBakeResult result;
    std::string diagnostic;
    if (!Check(foreverviewer::BakeStandaloneLightMap(scene, options, &result, &diagnostic),
               diagnostic.c_str())) return false;
    const auto values = CoveredValues(result);
    return Check(!values.empty() && std::all_of(values.begin(), values.end(),
                        [](const auto &value) { return value[0] == 203u; }),
                 "ambient shader input was normalized instead of copied");
}

bool TestReceiverDeclarationAffectsActualBake() {
    auto scene = ReceiverScene(false);
    for (auto &vertex : scene.meshes.front().vertices)
        vertex.normal = {0.0f, 0.5f, 0.0f};
    foreverviewer::StandaloneLightMapBakeOptions options;
    options.atlasSize = 160u;
    options.shadowMapSize = 64u;
    options.ambientSamples = {{{0.0f, -0.25f, 0.0f}}};
    options.directionalSampleCount = 0u;
    options.threadCount = 2u;
    for (const bool compressed : {false, true}) {
        scene.meshes.front().nativeUnitVectorCompressionEligible = compressed;
        foreverviewer::StandaloneLightMapBakeResult result;
        std::string diagnostic;
        if (!Check(foreverviewer::BakeStandaloneLightMap(scene, options, &result, &diagnostic),
                   diagnostic.c_str())) return false;
        const auto values = CoveredValues(result);
        const auto expected = compressed ? 127u : 128u;
        if (!Check(!values.empty() && std::all_of(values.begin(), values.end(),
                           [&](const auto &value) { return value[0] == expected; }),
                   "actual receiver bake discarded its native normal declaration")) return false;
    }
    return true;
}

bool TestNativeDirectionalDiskSamples() {
    const std::array<float, 3u> source{{-0.888617337f, 0.193833575f, -0.415677488f}};
    const auto samples = foreverviewer::StandaloneLightMapDirectionalSamplesForTesting(source, 64u, 10.0f);
    if (!Check(samples.size() == 69u, "native directional disk count changed")) return false;
    // Runtime buffer from the byte-qualified ComputeSpherePoints_Dir, A14;
    // the baker stores the negation of the native light DOV.
    const std::array<float, 3u> first{{-0.815483749f, 0.342351973f, -0.466670513f}};
    for (std::size_t component = 0; component < 3; ++component) {
        if (!Check(std::fabs(samples[0][component] - first[component]) < 2.0e-7f &&
                   std::fabs(samples[34][component] - source[component]) < 2.0e-7f,
                   "directional disk lost native integer area or frame ordering")) return false;
    }
    return Check(foreverviewer::StandaloneLightMapDirectionalSamplesForTesting(source, 25u, 10.0f).size() == 21u &&
                 foreverviewer::StandaloneLightMapDirectionalSamplesForTesting(source, 64u, 0.0f).size() == 1u,
                 "directional sample quality boundary changed");
}

bool TestRoofBlocksSunAndAmbientDome() {
    const auto scene = ReceiverScene(true);
    foreverviewer::StandaloneLightMapBakeOptions options;
    options.atlasSize = 160u;
    options.lightMapCompute = 2u;
    options.sunDirection = {0.0f, 1.0f, 0.0f};
    options.threadCount = 2u;
    foreverviewer::StandaloneLightMapBakeResult result;
    std::string diagnostic;
    if (!Check(foreverviewer::BakeStandaloneLightMap(
                       scene, options, &result, &diagnostic),
               diagnostic.c_str())) {
        return false;
    }
    const auto values = CoveredValues(result);
    if (!Check(!values.empty(), "roofed plane produced no light-map texels")) {
        return false;
    }
    const auto maximumGreen = std::max_element(
            values.begin(), values.end(),
            [](const auto &lhs, const auto &rhs) {
                return lhs[1] < rhs[1];
            });
    const auto maximumRed = std::max_element(
            values.begin(), values.end(),
            [](const auto &lhs, const auto &rhs) {
                return lhs[0] < rhs[0];
            });
    return Check(maximumGreen->at(1u) == 0u && maximumRed->at(0u) < 255u,
                 "roof did not block direct sun and the ambient dome");
}

bool TestHiddenShadowCasterStillBlocksSun() {
    auto scene = ReceiverScene(true);
    scene.instances[1].visible = false;
    scene.instances[1].castsShadows = true;
    scene.vpackerObjects.push_back({
            {-4.0f, 0.0f, -4.0f}, {4.0f, 0.2f, 4.0f}, 0x1000u});

    foreverviewer::StandaloneLightMapBakeOptions options;
    options.atlasSize = 160u;
    options.lightMapCompute = 1u;
    options.sunDirection = {0.0f, 1.0f, 0.0f};
    options.threadCount = 1u;
    foreverviewer::StandaloneLightMapBakeResult result;
    std::string diagnostic;
    if (!Check(foreverviewer::BakeStandaloneLightMap(
                       scene, options, &result, &diagnostic),
               diagnostic.c_str())) {
        return false;
    }
    const auto values = CoveredValues(result);
    return Check(
            !values.empty() &&
                    std::all_of(values.begin(), values.end(),
                                [](const auto &value) {
                                    return value[1] == 0u;
                                }),
            "hidden 0x4000 shadow-caster tree did not cast a native shadow");
}

bool TestVisibleNonCasterMipLeafDoesNotBlockSun() {
    auto scene = ReceiverScene(true);

    // Force the optimized VPacker shadow path, then expose the roof through a
    // selected MIP record even though it is not an ordinary runtime LOD.
    scene.instances[0].vpackerRegisteredObject = true;
    scene.instances[0].hasVpackerTreeBounds = true;
    scene.instances[0].vpackerTreeBoundsMin = {-1.0f, 0.0f, -1.0f};
    scene.instances[0].vpackerTreeBoundsMax = {1.0f, 0.0f, 1.0f};
    scene.instances[0].vpackerShaderVisibleId = 0x1000u;
    scene.instances[0].shadowTexCastedCount = 1u;

    scene.instances[1].visible = true;
    scene.instances[1].castsShadows = false;
    scene.instances[1].lodLevel = 1u;
    scene.instances[1].mipBindings.push_back({0u, 0u});

    sandbox::PhysicsSandboxVpackerObject receiverObject;
    receiverObject.boundsMin = {-1.0f, 0.0f, -1.0f};
    receiverObject.boundsMax = {1.0f, 0.0f, 1.0f};
    receiverObject.shaderVisibleId = 0x1000u;
    receiverObject.sourceInstanceIndex = 0u;
    scene.vpackerObjects.push_back(receiverObject);

    sandbox::PhysicsSandboxVpackerObject mipRecord;
    mipRecord.boundsMin = {-4.0f, 0.2f, -4.0f};
    mipRecord.boundsMax = {4.0f, 0.2f, 4.0f};
    mipRecord.shaderVisibleId = 0x1000u;
    mipRecord.mipRecord = true;
    mipRecord.mipSelectorIndex = 0u;
    scene.vpackerObjects.push_back(mipRecord);
    scene.mipSelectors.emplace_back();

    foreverviewer::StandaloneLightMapBakeOptions options;
    options.atlasSize = 160u;
    options.lightMapCompute = 1u;
    options.sunDirection = {0.0f, 1.0f, 0.0f};
    options.threadCount = 1u;
    foreverviewer::StandaloneLightMapBakeResult result;
    std::string diagnostic;
    if (!Check(foreverviewer::BakeStandaloneLightMap(
                       scene, options, &result, &diagnostic),
               diagnostic.c_str())) {
        return false;
    }
    const auto values = CoveredValues(result);
    return Check(
            !values.empty() &&
                    std::all_of(values.begin(), values.end(),
                                [](const auto &value) {
                                    return value[1] == 255u;
                                }),
            "visible non-caster MIP leaf cast a forced native shadow");
}

bool TestPackedNonCasterLeafBlocksSun() {
    auto scene = ReceiverScene(true);
    scene.hasVpackerBounds = true;
    scene.vpackerBoundsMin = {-40.0f, -40.0f, -40.0f};
    scene.vpackerBoundsMax = {24.0f, 24.0f, 24.0f};
    scene.vpackerLevelX = 1u;
    scene.vpackerLevelY = 1u;
    scene.vpackerLevelZ = 1u;
    scene.instances[1].castsShadows = false;
    for (std::uint32_t instanceIndex = 0u;
         instanceIndex < scene.instances.size(); ++instanceIndex) {
        auto &instance = scene.instances[instanceIndex];
        const auto &mesh = scene.meshes[instance.meshIndex];
        instance.vpackerRegisteredObject = true;
        instance.hasVpackerTreeBounds = true;
        instance.vpackerTreeBoundsMin = mesh.boundsMin;
        instance.vpackerTreeBoundsMax = mesh.boundsMax;
        instance.vpackerShaderVisibleId = 0x1000u;
        instance.shadowTexCastedCount = 1u;

        sandbox::PhysicsSandboxVpackerObject object;
        object.boundsMin = mesh.boundsMin;
        object.boundsMax = mesh.boundsMax;
        object.shaderVisibleId = 0x1000u;
        object.boundsCenter = {
                (mesh.boundsMin.x + mesh.boundsMax.x) * 0.5f,
                (mesh.boundsMin.y + mesh.boundsMax.y) * 0.5f,
                (mesh.boundsMin.z + mesh.boundsMax.z) * 0.5f};
        object.boundsHalfExtents = {
                (mesh.boundsMax.x - mesh.boundsMin.x) * 0.5f,
                (mesh.boundsMax.y - mesh.boundsMin.y) * 0.5f,
                (mesh.boundsMax.z - mesh.boundsMin.z) * 0.5f};
        object.hasAlignedBounds = true;
        object.packingShaderIndex = 7u;
        object.packingVertexCount =
                static_cast<std::uint32_t>(mesh.vertices.size());
        object.packingMode = 0u;
        object.packable = true;
        object.sourceInstanceIndex = instanceIndex;
        scene.vpackerObjects.push_back(object);
    }

    foreverviewer::StandaloneLightMapBakeOptions options;
    options.atlasSize = 160u;
    options.lightMapCompute = 1u;
    options.sunDirection = {0.0f, 1.0f, 0.0f};
    options.threadCount = 1u;
    foreverviewer::StandaloneLightMapBakeResult result;
    std::string diagnostic;
    if (!Check(foreverviewer::BakeStandaloneLightMap(
                       scene, options, &result, &diagnostic),
               diagnostic.c_str())) {
        return false;
    }
    const auto values = CoveredValues(result);
    if (!Check(
            !values.empty() &&
                    std::all_of(values.begin(), values.end(),
                                [](const auto &value) {
                                    return value[1] == 0u;
                                }),
            "non-caster source lost the generated TreePacked shadow flag")) return false;
    scene.materials[1].shaderFlags |= 0x40000u;
    if (!Check(foreverviewer::BakeStandaloneLightMap(scene, options, &result, &diagnostic),
               diagnostic.c_str())) return false;
    const auto excludedValues = CoveredValues(result);
    return Check(!excludedValues.empty() &&
                         std::all_of(excludedValues.begin(), excludedValues.end(),
                                     [](const auto &value) { return value[1] == 255u; }),
                 "generated TreePacked flag bypassed the source shader's no-shadow bit");
}

bool TestEditorHelperDoesNotCastShadow() {
    auto scene = ReceiverScene(true);
    scene.materials[1].sourcePath =
            "Techno\\Media\\Material\\EditorHelpers.Material.Gbx";

    foreverviewer::StandaloneLightMapBakeOptions options;
    options.atlasSize = 160u;
    options.lightMapCompute = 1u;
    options.sunDirection = {0.0f, 1.0f, 0.0f};
    options.threadCount = 1u;
    foreverviewer::StandaloneLightMapBakeResult result;
    std::string diagnostic;
    if (!Check(foreverviewer::BakeStandaloneLightMap(
                       scene, options, &result, &diagnostic),
               diagnostic.c_str())) {
        return false;
    }
    const auto values = CoveredValues(result);
    return Check(
            !values.empty() &&
                    std::all_of(values.begin(), values.end(),
                                [](const auto &value) {
                                    return value[1] == 255u;
                                }),
            "editor helper visual cast a native shadow");
}

bool TestDelayedShadowCasterMovesAlongShadowDirection() {
    auto scene = ReceiverScene(true);
    scene.materials[1].shaderFlags |= 0x10000u;

    foreverviewer::StandaloneLightMapBakeOptions options;
    options.atlasSize = 160u;
    options.lightMapCompute = 1u;
    options.sunDirection = {0.0f, 1.0f, 0.0f};
    options.threadCount = 1u;
    foreverviewer::StandaloneLightMapBakeResult result;
    std::string diagnostic;
    if (!Check(foreverviewer::BakeStandaloneLightMap(
                       scene, options, &result, &diagnostic),
               diagnostic.c_str())) {
        return false;
    }
    const auto values = CoveredValues(result);
    return Check(
            !values.empty() &&
                    std::all_of(values.begin(), values.end(),
                                [](const auto &value) {
                                    return value[1] == 255u;
                                }),
            "delayed shadow caster was not moved two units along shadow DOV");
}

bool TestForcedAlpha01GeneratedTexCoordIsRejected() {
    foreverviewer::StandaloneLightMapBakeOptions options;
    options.atlasSize = 160u;
    options.lightMapCompute = 1u;
    options.sunDirection = {0.0f, 1.0f, 0.0f};
    options.threadCount = 1u;
    std::string diagnostic;

    auto ordinary = ReceiverScene(true);
    ConfigureAlpha01Roof(&ordinary, false);
    foreverviewer::StandaloneLightMapBakeResult ordinaryResult;
    if (!Check(foreverviewer::BakeStandaloneLightMap(
                       ordinary, options, &ordinaryResult, &diagnostic),
               diagnostic.c_str())) {
        return false;
    }
    const auto ordinaryValues = CoveredValues(ordinaryResult);
    if (!Check(!ordinaryValues.empty() &&
                       std::all_of(
                               ordinaryValues.begin(), ordinaryValues.end(),
                               [](const auto &value) {
                                   return value[1] == 0u;
                               }),
               "ordinary UV0 Alpha01 roof did not cast a native shadow")) {
        return false;
    }

    auto generated = ReceiverScene(true);
    ConfigureAlpha01Roof(&generated, true);
    foreverviewer::StandaloneLightMapBakeResult generatedResult;
    if (!Check(foreverviewer::BakeStandaloneLightMap(
                       generated, options, &generatedResult, &diagnostic),
               diagnostic.c_str())) {
        return false;
    }
    const auto generatedValues = CoveredValues(generatedResult);
    return Check(
            !generatedValues.empty() &&
                    std::all_of(
                            generatedValues.begin(), generatedValues.end(),
                            [](const auto &value) {
                                return value[1] == 255u;
                            }),
            "generated-coordinate Alpha01 roof was not rejected like native");
}

bool TestForcedAlpha01UsesOutputAlphaWithBothRequirements() {
    auto scene = ReceiverScene(true);
    ConfigureAlpha01Roof(&scene, false, true, 0u);
    foreverviewer::StandaloneLightMapBakeOptions options;
    options.atlasSize = 160u;
    options.lightMapCompute = 1u;
    options.sunDirection = {0.0f, 1.0f, 0.0f};
    options.threadCount = 1u;
    foreverviewer::StandaloneLightMapBakeResult result;
    std::string diagnostic;
    if (!Check(foreverviewer::BakeStandaloneLightMap(
                       scene, options, &result, &diagnostic),
               diagnostic.c_str())) {
        return false;
    }
    const auto values = CoveredValues(result);
    return Check(
            !values.empty() &&
                    std::all_of(values.begin(), values.end(),
                                [](const auto &value) {
                                    return value[1] == 255u;
                                }),
            "output-alpha Alpha01 roof did not honor transparent texels");
}

bool TestAuthoredShadowAlphaTestUsesDiffuseOpacity() {
    foreverviewer::StandaloneLightMapBakeOptions options;
    options.atlasSize = 160u;
    options.lightMapCompute = 1u;
    options.sunDirection = {0.0f, 1.0f, 0.0f};
    options.threadCount = 1u;
    std::string diagnostic;

    const auto bake = [&](std::uint8_t alphaValue,
                          foreverviewer::StandaloneLightMapBakeResult *result) {
        auto scene = ReceiverScene(true);
        auto &material = scene.materials[1u];
        material.shaderApplyField = 0x06400001u;
        sandbox::PhysicsSandboxMaterialBitmap diffuse;
        diffuse.samplerName = "Diffuse";
        diffuse.textureCoordinateIndex = 0u;
        diffuse.textureIndex = 0u;
        material.bitmaps = {diffuse};
        sandbox::PhysicsSandboxRenderTexture texture;
        texture.width = 1u;
        texture.height = 1u;
        texture.rgbaPixels = {255u, 255u, 255u, alphaValue};
        scene.textures = {texture};
        return foreverviewer::BakeStandaloneLightMap(
                scene, options, result, &diagnostic);
    };

    foreverviewer::StandaloneLightMapBakeResult rejected;
    if (!Check(bake(51u, &rejected), diagnostic.c_str())) return false;
    const auto rejectedValues = CoveredValues(rejected);
    if (!Check(
                !rejectedValues.empty() &&
                        std::all_of(
                                rejectedValues.begin(), rejectedValues.end(),
                                [](const auto &value) {
                                    return value[1] == 255u;
                                }),
                "authored shadow alpha did not reject the reference value")) {
        return false;
    }

    foreverviewer::StandaloneLightMapBakeResult accepted;
    if (!Check(bake(52u, &accepted), diagnostic.c_str())) return false;
    const auto acceptedValues = CoveredValues(accepted);
    return Check(
            !acceptedValues.empty() &&
                    std::all_of(
                            acceptedValues.begin(), acceptedValues.end(),
                            [](const auto &value) {
                                return value[1] == 0u;
                            }),
            "authored shadow alpha did not use strict GREATER 51");
}

} // namespace

int main() {
    return Check(foreverviewer::StandaloneLightMapPreparedPerspectiveIdentityForTesting(),
                         "prepared perspective setup changed exact raster results") &&
                   Check(foreverviewer::StandaloneLightMapGpuShadowCullingForTesting(),
                         "GPU shadow bounds rejected a surviving primitive") &&
                   TestSampleCounts() &&
                   TestNativeSpotSampleGridUsesX87Rounding() &&
                   TestNativeSpotSamplePositionUsesX87Transform() &&
                   TestSingleSampleLocalLightBypassesG16Accumulation() &&
                   TestAccumulationUnorm16RoundsTiesToEven() &&
                   TestAccumulationUnorm16UsesMesaReciprocalExpansion() &&
                   TestLocalLightUsesNativeAdditiveA8Blend() &&
                   TestLocalLightNormalizesWithShaderReciprocal() &&
                   TestLocalLightUsesShaderDp3AndStagedAttenuation() &&
                   TestLocalLightUsesNativeNormalDotOrder() &&
                   TestLocalLightUsesNativeDistanceReductionOrder() &&
                   TestLocalLightDistanceReductionAvoidsFmaRegression() &&
                   TestSampledLocalLightUsesNativeConeDotOrder() &&
                   TestDirectLocalLightPreservesShaderMultiplyOrder() &&
                   TestDirectLocalLightUsesNativeDotOrder() &&
                   TestDirectLocalLightMatchesCapturedBlueSource() &&
                   TestRasterVertexNormalUsesShort4N() &&
                   TestRasterVertexNormalUsesMesaReciprocalExpansion() &&
                   TestRasterVertexNormalUsesClassicDeclaration() &&
                   TestProjectionMipSelectionSurvivesStaticCasterPrefilter() &&
                   TestShadowDepthMemoizationIsBitExact() &&
                   TestDirectReceiverUsesLlvmPipeRectanglePlanes() &&
                   TestNativeSlopeTextureUsesL16Values() &&
                   TestNativeSlopeTextureUsesHardwareLodApproximation() &&
                   TestNativeSlopeTextureUsesPixelQuadDerivatives() &&
                   TestOrthographicTextureBiasFoldsBeforeViewRows() &&
                   TestPerspectiveReceiverBiasUsesHomogeneousDepth() &&
                   TestSpotReceiverDepthUsesComposedShaderRow() &&
                   TestNativeShadowViewportLeavesClampBorderClear() &&
                   TestShadowTextureBiasUsesResolvedSize() &&
                   TestNativeReceiverRasterUsesTopLeftEdges() &&
                   TestNativeDirectionalFramePreservesTopLeftOrientation() &&
                   TestOrthographicRasterUsesShaderProjectedEdges() &&
                   TestShadowRasterClipsBeforeViewportTransform() &&
                   TestPerspectiveRasterClipsAtNearPlane() &&
                   TestPerspectiveRasterKeepsSnappedNearEdge() &&
                   TestPerspectiveDepthBiasSelectsShadowWinner() &&
                   TestPerspectiveEqualDepthPreservesSubmissionOrder() &&
                   TestLlvmPipeD24PolygonOffsetPreservesAdjacentWinner() &&
                   TestPerspectiveDepthUsesShaderInterpolation() &&
                   TestPerspectiveDepthComposesObjectTransformBeforeShaderDp4() &&
                   TestPerspectiveDepthClipsBeforeTriangleSetup() &&
                   TestClippedPerspectiveSlopeUsesHelperLanes() &&
                   TestPerspectiveShadowColorUsesAttributePlanes() &&
                   TestPerspectiveCoverageComposesObjectTransformBeforeShaderDp4() &&
                   TestNativeSpotProjectionUsesAlignedFloatStages() &&
                   TestNativeFittedSpotProjectionUsesCapturedFloatStages() &&
                   TestPerspectiveShadowSamplingUsesComposedTextureMatrix() &&
                   TestPerspectiveShadowTextureBiasFoldsBeforeAxisProducts() &&
                   TestLightMapReceiverUsesLlvmPipeAttributePlanes() &&
                   TestLightMapReceiverPreservesVertexShaderAtlasStaging() &&
                   TestPackedReceiverPreconvertsAtlasCoordinates() &&
                   TestNativeShadowSortUsesLightSpaceGroupCenter() &&
                   TestPerspectiveAlphaUsesPixelQuadDerivatives() &&
                   TestPerspectiveAlphaUsesLlvmPipeAttributePlanes() &&
                   TestPerspectiveAlphaUsesFourTapAnisotropy() &&
                   TestPreservedSpotFrameKeepsBothAuthoredAxes() &&
                   TestSpotRayUsesReciprocalAuthoredFrame() &&
                   TestSpotReceiverCullTracksExactPackedInstances() &&
                   TestVpackerPackedPointTransform() &&
                   TestVpackerPackedPrelightCompleteness() &&
                   TestVpackerPackedSpriteCenters() &&
                   TestVpackerRetainsLocalPackingFrame() &&
                   TestVpackerMatchesRetainedPlane() &&
                   TestVpackerRetainsPackedSingletonAndBounds() &&
                   TestVpackerPackedSourceSplitOrder() &&
                   TestVpackerFirstPackedOverflowRemainsOrdinary() &&
                   TestVpackerPackedMipSubmissionBindings() &&
                   TestNativeWorldLightTreeRegistration() &&
                   TestNativeVpackerWorldMipRuntime() &&
                   TestNativeVpackerHighMipProviderOrder() &&
                   TestNativeVpackerPrelightCellMembership() &&
                   TestNativeWorldGridBoundsLifetime() &&
                   TestNativeVpackerCellBoundsRetainRetiredDescendants() &&
                   TestNativeWorldGridVisibilityLifetime() &&
                   TestNativeVpackerWorldGridRetainsDirectCells() &&
                   TestNativeVpackerShadowReceiverBounds() &&
                   TestNativeWorldGridLightLifetime() &&
                   TestNativeVpackerLightHistory() &&
                   TestNativeVpackerRetiredDirectMipBounds() &&
                   TestNativeVpackerMipRefreshIncludesLowDirectRecords() &&
                   TestNativeVpackerMipRefreshUsesExplicitPhysicalParent() &&
                   TestNativeVpackerMipRefreshSupportsDirectEmptyRecord() &&
                   TestNativeVpackerMipRefreshUsesNativeCellLevelRounding() &&
                   TestNativeVpackerMipRefreshRepeatsDuplicateRecordUnion() &&
                   TestNativeVpackerMipRefreshUsesInclusiveBroadBoundary() &&
                   TestNativeVpackerMipRefreshUsesPackingCellAggregate() &&
                   TestNativeVpackerMipRefreshRejectsUnprovenRegistration() &&
                   TestSpotReceiverAccumulationAddsEachObjectOnce() &&
                   TestVpackerShadowBoundsUseNativeTraversalOrder() &&
                   TestPackedGeometryBoundsUseVertexExtrema() &&
                   TestNativePackingMapping() &&
                   TestNativePackingRejectsInvalidFootprint() &&
                   TestNativePackingAlignmentTracksAtlasMipCount() &&
                   TestNativePackingColumnCountUsesX87Rounding() &&
                   TestNativePackingSortPreservesAlignedBoxCenter() &&
                   TestRasterDepthBiasSelectsShadowWinner() &&
                   TestSpotMipUsesPerspectiveFrustumHeight() &&
                   TestSpotMipUsesAlignedBoxBoundingSphere() &&
                   TestShadowAlphaUsesNativeDdsRowOrder() &&
                   TestShadowAlphaUsesNativeClampAddressing() &&
                   TestShadowAlphaQuantizesFilteredUnorm() &&
                   TestOpenPlaneAndThreadDeterminism() &&
                   TestRgbDirectionalCacheMode() &&
                   TestRgbBallLightDoesNotCastShadows() &&
                   TestRgbDirectLightAccumulatesOverlappingFragments() &&
                   TestRgbSpotLightIgnoresDirectionalCasterDelay() &&
                   TestShadowVolumeIncludesVpackerRootCell() &&
                   TestAmbientVpackerSkipsRootCell() &&
                   TestAmbientSamplesPreserveArchivedLength() &&
                   TestReceiverDeclarationAffectsActualBake() &&
                   TestNativeDirectionalDiskSamples() &&
                   TestRoofBlocksSunAndAmbientDome() &&
                   TestHiddenShadowCasterStillBlocksSun() &&
                   TestVisibleNonCasterMipLeafDoesNotBlockSun() &&
                   TestPackedNonCasterLeafBlocksSun() &&
                   TestEditorHelperDoesNotCastShadow() &&
                   TestDelayedShadowCasterMovesAlongShadowDirection() &&
                   TestForcedAlpha01GeneratedTexCoordIsRejected() &&
                   TestForcedAlpha01UsesOutputAlphaWithBothRequirements() &&
                   TestAuthoredShadowAlphaTestUsesDiffuseOpacity()
            ? 0
            : 1;
}
