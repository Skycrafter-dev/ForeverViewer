#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_clock.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/scene_adapter_time.h"
#include "app/viewer/scene_animation_clock.h"
#include "app/viewer/shadows/shadow_cascades.h"
#include "app/viewer/stadium_grass_mapping.h"
#include "app/viewer/vehicle/light_from_map_camera.h"
#include "app/viewer/vehicle/vehicle_frame.h"
#include "app/viewer/world_fog.h"
#include "app/viewer/world_light_binding.h"
#include "app/viewer/world_texture_units.h"

#include <glm/gtc/type_ptr.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;


// The world program's values for the whole frame: camera, times, sun and
// ambient, the vehicle's light from map and hemisphere, and the per-draw
// switches' defaults.
void Renderer::SetWorldFrameUniforms(vk::DrawState &ds, const forevervalidator::experimental::PhysicsSandboxStateView &state, int width, int height,
                                     const FrameTimes &frameTimes, const FrameCamera &frameCamera,
                                     const VehicleFrame &vehicleFrame, const LightFromMapCamera &lightFromMapCamera,
                                     bool vehicleReadsLightFromMap) {
    ds.PolygonOffsetEnable(false);
    ds.DepthClamp(false);
    ds.CullEnable(true);
    ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    ds.CullFace(VK_CULL_MODE_BACK_BIT);
    gpu_->SetTarget(TextureTarget(*gpu_, targets_.sceneColorTexture, targets_.sceneDepthTexture));
    ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(width), static_cast<float>(height));

    if (!mood_.hasNativeSkyMaterial &&
        (sceneTextures_.skyTexture != 0u || mood_.skyHasColorTexture)) {
        const glm::mat4 inverseViewProjection = glm::inverse(frameCamera.viewProjection);
        ds.DepthTest(false);
        ds.DepthWrite(false);
        ds.BlendEnable(false);
        ds.UseProgram(skyProgram_.program.get());
        ds.Set(skyProgram_.waterEnvironmentSlot, false);
        ds.SetTexture(skyProgram_.textureSlot, sceneTextures_.skyTexture);
        ds.SetTexture(skyProgram_.colorTextureSlot, sceneTextures_.skyColorTexture);
        ds.Set(skyProgram_.hasColorTextureSlot, mood_.skyHasColorTexture ? true : false);
        ds.SetFloats(skyProgram_.cloudsMinFallbackSlot, mood_.skyCloudsMin, 3u, 1);
        ds.SetFloats(skyProgram_.cloudsMaxFallbackSlot, mood_.skyCloudsMax, 3u, 1);
        ds.SetMatrix4(skyProgram_.inverseViewProjectionSlot, glm::value_ptr(inverseViewProjection), 1, false);
        ds.Vertices() = geometry_.skyVertexInput;
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        ds.Draw(3u);
        ds.DepthWrite(true);
        ds.DepthTest(true);
    }

    ds.UseProgram(worldProgram_.program.get());
    ds.SetFloats(worldProgram_.grassUvRowsSlot, NativeStadiumGrassUvRows.data(), 4u, 8);
    ds.Set(worldProgram_.inverseViewportSlot, 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height));
    ds.Set(worldProgram_.viewportOriginXScaleSlot, 63.0f / 64.0f);
    ds.Set(worldProgram_.viewportOriginYScaleSlot, 63.0f / 64.0f);
    ds.SetMatrix4(worldProgram_.viewProjectionSlot, glm::value_ptr(frameCamera.viewProjection), 1, false);
    ds.SetFloats(worldProgram_.cameraPositionSlot, glm::value_ptr(frameCamera.position), 3u, 1);
    ds.Set(worldProgram_.clipEnabledSlot, false);
    // GPU_LoadCstFloats case 112 copies the current viewport adapter time,
    // independent of wall-clock uptime and the CFuncPlug animation clock.
    ds.Set(worldProgram_.waterTimeSlot, NativeGpuTimeSeconds(frameTimes.presentationAdapterTimeMs));
    ds.Set(worldProgram_.foamTimeSlot, frameTimes.animationClockOverride
            ? static_cast<float>(SceneAnimationElapsedSeconds(
                      frameTimes.preciseUptimeSeconds, clock_.scenePrestartDurationMs))
            : frameTimes.uptimeSeconds);
    // The Alpine and Island light signs' Anim layers (20-second CFuncPlug).
    ds.Set(worldProgram_.alpineSignsPhaseSlot, NativeFunctionShaderUv::TimePhase(shaderFunctionAdapterTimeMs_, 20.0f));
    ds.SetFloats(worldProgram_.sunDirectionSlot, mood_.sunDirection, 3u, 1);
    ds.SetFloats(worldProgram_.lightGenScaleTransSlot, mood_.lightGenScaleTrans, 4u, 1);
    ds.Set(worldProgram_.packedPreLightSlot, false);
    ds.SetFloats(worldProgram_.sunColorSlot, mood_.sunColor, 3u, 1);
    ds.SetFloats(worldProgram_.doubleSidedLightColorSlot, mood_.doubleSidedLightColor, 3u, 1);
    ds.SetFloats(worldProgram_.ambientColorSlot, mood_.ambientColor, 3u, 1);
    const auto vertexPrelightScaleTrans = NativeVertexPrelightScaleTrans(
            scene_->collectionPrelightRange);
    ds.SetFloats(worldProgram_.vertexPrelightScaleTransSlot, vertexPrelightScaleTrans.data(), 2u, 1);
    ds.Set(worldProgram_.hasGeneratedPrelightSlot, 0);
    ds.Set(worldProgram_.nativeBaseDiffusePrelightSlot, 0);
    ds.Set(worldProgram_.nativeTwoSidedDiffusePrelightSlot, 0);
    ds.Set(worldProgram_.worldSpacePrelightSlot, 0);
    ds.Set(worldProgram_.hasPackedWorldPositionSlot, 0);
    ds.Set(worldProgram_.nativeUnitVectorCompressionSlot, 0);
    ds.Set(worldProgram_.nativeVertexSpecularSlot, 0);
    ds.Set(worldProgram_.selfIllumCSpecLSlot, 0);
    ds.Set(worldProgram_.projectedSpecularSlot, 0);
    ds.Set(worldProgram_.sunSpaceParaSphereSlot, 0);
    ds.Set(worldProgram_.soilWithoutOcclusionSlot, 0);
    ds.Set(worldProgram_.nativeTunnelReflectionSlot, 0);
    ds.Set(worldProgram_.nativeBayEyeSlot, 0);
    ds.Set(worldProgram_.skipFakeSpecTextureSlot, 0);
    ds.Set(worldProgram_.worldSpecularSamplerSkipsSlot, 0, 0, 0, 0);
    ds.Set(worldProgram_.nativePixelSpecularSlot, 0);
    ds.Set(worldProgram_.useTransTreeMipSlot, 0);
    ds.Set(worldProgram_.transTreeMipAlphaSlot, 1.0f);
    // The roulette's tick delta is unsigned race time one 10 ms tick ahead:
    // during the countdown it wraps (-1710 ms gives 596, the orange sample).
    // The game's colour log over whole races: yellow from x.990 s, orange
    // from x.570, purple from x.850, the countdown included.
    // FOREVERVIEWER_ROULETTE_SPAWN_MS (measurements): the vehicle's spawn time
    // in race ms, for a reference that respawned (the phase restarts there).
    static const std::int32_t rouletteSpawnMs = [] {
        const char *value = std::getenv("FOREVERVIEWER_ROULETTE_SPAWN_MS");
        return value != nullptr ? static_cast<std::int32_t>(std::atoi(value)) : 0;
    }();
    const std::uint32_t rouletteTick =
            static_cast<std::uint32_t>(state.racePresentationTimeMs + 10 - rouletteSpawnMs) % 1000u;
    const float roulettePhase =
            static_cast<float>(rouletteTick) / 1000.0f;
    // CSceneVehicleCar::GetRouletteValue01 and CPlugFileImg::
    // FilterWrappedPixel yield these exact three installed TGA samples.
    const glm::vec3 turboRouletteRgb = roulettePhase < 0.5714286f
            ? glm::vec3(255.0f, 230.0f, 88.0f) / 255.0f
            : roulettePhase < 0.8571428656578064f
            ? glm::vec3(255.0f, 49.0f, 0.0f) / 255.0f
            : glm::vec3(90.0f, 0.0f, 166.0f) / 255.0f;
    ds.SetFloats(worldProgram_.turboRouletteRgbSlot, glm::value_ptr(turboRouletteRgb), 3u, 1);
    turboRouletteRgb_ = {turboRouletteRgb.r, turboRouletteRgb.g, turboRouletteRgb.b, 1.0f};
    // Start lights: red through the first two thirds of the 2.6 s countdown,
    // amber for its last third (from -866.7 ms, -860 on the 10 ms clock),
    // green from the start on.
    ds.Set(worldProgram_.trafficLightPhaseSlot, 3 * state.racePresentationTimeMs < -2600 ? 0.0f
            : state.racePresentationTimeMs < 0 ? 1.0f / 3.0f : 2.0f / 3.0f);
    ds.Set(worldProgram_.vehicleRgbLightFromMapSlot, mood_.vehicleRgbLightFromMap ? true : false);
    ds.SetFloats(worldProgram_.vehicleLightFromMapAdMappingSlot, mood_.vehicleLightFromMapAdMapping, 4u, 1);
    ds.SetFloats(worldProgram_.vehicleHemiPositionSlot, glm::value_ptr(vehicleFrame.hemiPosition), 3u, 1);
    ds.SetMatrix4(worldProgram_.vehicleWorldToLocalSlot, glm::value_ptr(vehicleFrame.worldToLocal), 1, false);
    ds.SetFloats(worldProgram_.lightFromMapCenterHalfSlot, glm::value_ptr(lightFromMapCamera.centerHalf), 4u, 1);
    ds.Set(worldProgram_.hasLightFromMapSlot, vehicleReadsLightFromMap ? true : false);
    ds.Set(worldProgram_.lightFromMapTextureSlot, 6);
    // CDx9ShaderKeeper load IDs 197/198 expand the vehicle's scalar load 197
    // to (value, 0, 0, 1). The PC3 vehicle shader uses x as the DirtMarks
    // blend intensity and y as the replacement gloss.
    ds.Set(worldProgram_.vehicleDirtIntensityGlossSlot, state.car.dirtIntensity, 0.0f);
    ds.Set(worldProgram_.vehicleGlassPassSlot, 1);
}

// The scene pass's frame values: the clouds' shadow phase, the hemisphere
// rotation, the camera's axes, the shadow cascades' projections and the
// fog (whose state the water captures change while they draw), and the
// per-pass switches' defaults.
SceneFrameValues Renderer::SetSceneFrameUniforms(vk::DrawState &ds, const FrameCamera &frameCamera,
                                                 const FrameTimes &frameTimes, const ShadowCascades &shadowCascades,
                                                 const glm::mat3 &worldToHemi) {
    constexpr float DefaultCloudsPeriodSeconds = 342.0f;
    // A live native CFuncShaderLayerUV probe identifies the shared
    // DefaultClouds object by its 85 shader consumers. Its archived period is
    // 342 seconds, mode is type 4, translation velocity is (1, 1), and scale
    // is (0.002, 0.002). ComputeFromTime wraps scene-local time by that period
    // before ComputeInternal writes the translated bitmap-address matrix.
    SceneFrameValues values;
    float &cloudPhase = values.cloudPhase;
    cloudPhase = std::fmod(
            frameTimes.cloudTimeSeconds / DefaultCloudsPeriodSeconds, 1.0f);
    if (cloudPhase < 0.0f) cloudPhase += 1.0f;
    if (const char *forcedPhase =
                CACHED_GETENV("FOREVERVIEWER_CLOUD_PHASE")) {
        cloudPhase = std::fmod(std::strtof(forcedPhase, nullptr), 1.0f);
        if (cloudPhase < 0.0f) cloudPhase += 1.0f;
    }
    ds.Set(worldProgram_.cloudPhaseSlot, cloudPhase);
    // D3D packs the HLSL row-vector matrix transposed in the constant rows.
    // The captured cF0..cF2 values therefore numerically match this GLSL
    // column-vector multiplication without another transpose.
    ds.SetMatrix3(worldProgram_.worldToHemiSlot, glm::value_ptr(worldToHemi), 1, false);
    ds.SetFloats(worldProgram_.cameraRightSlot, glm::value_ptr(frameCamera.right), 3u, 1);
    ds.SetFloats(worldProgram_.cameraUpSlot, glm::value_ptr(frameCamera.up), 3u, 1);
    ds.SetMatrix4(worldProgram_.lightViewProjectionsSlot, glm::value_ptr(shadowCascades.textureProjections[0]), static_cast<std::int32_t>(ShadowCascadeCount), false);
    shadow_.baseTextureProjection = shadowCascades.textureProjections[0];
    // FOREVERVIEWER_TRACE_SHADOW_CASCADES (diagnostic): each cascade's light
    // projection rows, first split and split weights.
    if (CACHED_GETENV("FOREVERVIEWER_TRACE_SHADOW_CASCADES") != nullptr) {
        for (std::size_t cascade = 0; cascade < ShadowCascadeCount; ++cascade) {
            const glm::mat4 &m = shadowCascades.lightViewProjections[cascade];
            std::fprintf(stderr, "shadow-cascade %zu first=%d", cascade, shadowCascades.firstSplit);
            for (int row = 0; row < 4; ++row)
                for (int column = 0; column < 4; ++column) std::fprintf(stderr, " %.5g", m[column][row]);
            if (cascade > 0)
                std::fprintf(stderr, " weight %.5g %.5g", shadowCascades.splitWeights[cascade - 1].x,
                             shadowCascades.splitWeights[cascade - 1].y);
            std::fputc('\n', stderr);
        }
    }
    ds.SetFloats(worldProgram_.shadowSplitWeightsSlot, glm::value_ptr(shadowCascades.splitWeights[0]), 2u, static_cast<std::int32_t>(shadowCascades.splitWeights.size()));
    ds.Set(worldProgram_.shadowFirstSplitSlot, shadowCascades.firstSplit);
    ds.SetFloats(worldProgram_.cameraForwardSlot, glm::value_ptr(frameCamera.forward), 3u, 1);
    // (The fog's state, which the water captures change while they draw.)
    FogState &fogState = values.fog;
    if (scene_->fog.has_value()) {
        const sandbox::PhysicsSandboxRenderFog &fog = *scene_->fog;
        fogState.start = fog.start;
        fogState.end = fog.end;
        if ((fog.flags & 8u) == 0u) {
            fogState.start *= frameCamera.farDistance;
            fogState.end *= frameCamera.farDistance;
        }
        fogState.enabled = ((fog.flags >> 1u) & 3u) != 0u &&
                fogState.end > fogState.start;
    }
    fogState.worldEnabled = fogState.enabled &&
            NativeWorldUsesVertexFog(scene_->fog->flags);
    fogState.packedColor = scene_->fog
            ? NativeWorldFogColor({scene_->fog->color.x, scene_->fog->color.y,
                                   scene_->fog->color.z})
            : std::array<float, 3>{};
    if (fogState.enabled) {
        ds.SetFloats(worldProgram_.nativeFogColorSlot, fogState.packedColor.data(), 3u, 1);
    }
    static_assert(ShadowCascadeCount == WorldTextureUnits::ShadowCount);
    for (std::size_t cascade = 0u; cascade < ShadowCascadeCount; ++cascade) {
        ds.SetTexture(worldProgram_.shadowTexturesSlot, shadow_.depthTextures[cascade], static_cast<std::uint32_t>(cascade));
    }
    ds.SetTexture(worldProgram_.backgroundDepthTextureSlot, targets_.backgroundDepthTexture);
    deferred_.maskReady = false;
    ds.SetTexture(worldProgram_.deferredMaskSlot, WaterReflectionStandIn(0xffffffffu));
    // The draws' white and black stand-ins exist before the workers record.
    WaterReflectionStandIn(0xff000000u);
    ds.SetFloats(worldProgram_.ambientOccMidGraySlot, mood_.ambientSettings.parameters.midGray.data(), 3u, 1);
    ds.SetTexture(worldProgram_.headlightTextureSlot, sceneTextures_.headlightTexture != 0u ? sceneTextures_.headlightTexture : WaterReflectionStandIn(0xff000000u));
    ds.Set(worldProgram_.headlightPassSlot, false);
    ds.Set(worldProgram_.backgroundDepthReadySlot, false);
    return values;
}

}  // namespace foreverviewer
