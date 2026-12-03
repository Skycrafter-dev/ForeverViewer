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
    gpu_->SetTarget(TextureTarget(*gpu_, sceneColorTexture_, sceneDepthTexture_));
    ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(width), static_cast<float>(height));

    if (!hasNativeSkyMaterial_ &&
        (skyTexture_ != 0u || skyHasColorTexture_)) {
        const glm::mat4 inverseViewProjection = glm::inverse(frameCamera.viewProjection);
        ds.DepthTest(false);
        ds.DepthWrite(false);
        ds.BlendEnable(false);
        ds.UseProgram(skyProgram_.get());
        ds.Set(skyWaterEnvironmentSlot_, false);
        ds.SetTexture(skyTextureSlot_, skyTexture_);
        ds.SetTexture(skyColorTextureSlot_, skyColorTexture_);
        ds.Set(skyHasColorTextureSlot_, skyHasColorTexture_ ? true : false);
        ds.SetFloats(skyCloudsMinFallbackSlot_, skyCloudsMin_, 3u, 1);
        ds.SetFloats(skyCloudsMaxFallbackSlot_, skyCloudsMax_, 3u, 1);
        ds.SetMatrix4(skyInverseViewProjectionSlot_, glm::value_ptr(inverseViewProjection), 1, false);
        ds.Vertices() = skyVertexInput_;
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        ds.Draw(3u);
        ds.DepthWrite(true);
        ds.DepthTest(true);
    }

    ds.UseProgram(program_.get());
    ds.SetFloats(grassUvRowsSlot_, NativeStadiumGrassUvRows.data(), 4u, 8);
    ds.Set(inverseViewportSlot_, 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height));
    ds.Set(viewportOriginXScaleSlot_, 63.0f / 64.0f);
    ds.Set(viewportOriginYScaleSlot_, 63.0f / 64.0f);
    ds.SetMatrix4(viewProjectionSlot_, glm::value_ptr(frameCamera.viewProjection), 1, false);
    ds.SetFloats(cameraPositionSlot_, glm::value_ptr(frameCamera.position), 3u, 1);
    ds.Set(clipEnabledSlot_, false);
    // GPU_LoadCstFloats case 112 copies the current viewport adapter time,
    // independent of wall-clock uptime and the CFuncPlug animation clock.
    ds.Set(waterTimeSlot_, NativeGpuTimeSeconds(frameTimes.presentationAdapterTimeMs));
    ds.Set(foamTimeSlot_, frameTimes.animationClockOverride
            ? static_cast<float>(SceneAnimationElapsedSeconds(
                      frameTimes.preciseUptimeSeconds, scenePrestartDurationMs_))
            : frameTimes.uptimeSeconds);
    // The Alpine and Island light signs' Anim layers (20-second CFuncPlug).
    ds.Set(alpineSignsPhaseSlot_, NativeFunctionShaderUv::TimePhase(shaderFunctionAdapterTimeMs_, 20.0f));
    ds.SetFloats(sunDirectionSlot_, sunDirection_, 3u, 1);
    ds.SetFloats(lightGenScaleTransSlot_, lightGenScaleTrans_, 4u, 1);
    ds.Set(packedPreLightSlot_, false);
    ds.SetFloats(sunColorSlot_, sunColor_, 3u, 1);
    ds.SetFloats(doubleSidedLightColorSlot_, doubleSidedLightColor_, 3u, 1);
    ds.SetFloats(ambientColorSlot_, ambientColor_, 3u, 1);
    const auto vertexPrelightScaleTrans = NativeVertexPrelightScaleTrans(
            scene_->collectionPrelightRange);
    ds.SetFloats(vertexPrelightScaleTransSlot_, vertexPrelightScaleTrans.data(), 2u, 1);
    ds.Set(hasGeneratedPrelightSlot_, 0);
    ds.Set(nativeBaseDiffusePrelightSlot_, 0);
    ds.Set(nativeTwoSidedDiffusePrelightSlot_, 0);
    ds.Set(worldSpacePrelightSlot_, 0);
    ds.Set(hasPackedWorldPositionSlot_, 0);
    ds.Set(nativeUnitVectorCompressionSlot_, 0);
    ds.Set(nativeVertexSpecularSlot_, 0);
    ds.Set(selfIllumCSpecLSlot_, 0);
    ds.Set(soilWithoutOcclusionSlot_, 0);
    ds.Set(nativeTunnelReflectionSlot_, 0);
    ds.Set(nativeBayEyeSlot_, 0);
    ds.Set(skipFakeSpecTextureSlot_, 0);
    ds.Set(worldSpecularSamplerSkipsSlot_, 0, 0, 0, 0);
    ds.Set(nativePixelSpecularSlot_, 0);
    ds.Set(useTransTreeMipSlot_, 0);
    ds.Set(transTreeMipAlphaSlot_, 1.0f);
    // The roulette's tick delta is unsigned race time: during the countdown
    // it wraps (-1710 ms gives 586, the orange sample).
    // FOREVERVIEWER_ROULETTE_SPAWN_MS (measurements): the vehicle's spawn time
    // in race ms, for a reference that respawned (the phase restarts there).
    static const std::int32_t rouletteSpawnMs = [] {
        const char *value = std::getenv("FOREVERVIEWER_ROULETTE_SPAWN_MS");
        return value != nullptr ? static_cast<std::int32_t>(std::atoi(value)) : 0;
    }();
    const std::uint32_t rouletteTick =
            static_cast<std::uint32_t>(state.racePresentationTimeMs - rouletteSpawnMs) % 1000u;
    const float roulettePhase =
            static_cast<float>(rouletteTick) / 1000.0f;
    // CSceneVehicleCar::GetRouletteValue01 and CPlugFileImg::
    // FilterWrappedPixel yield these exact three installed TGA samples.
    const glm::vec3 turboRouletteRgb = roulettePhase < 0.5714286f
            ? glm::vec3(90.0f, 0.0f, 166.0f) / 255.0f
            : roulettePhase < 0.8571428656578064f
            ? glm::vec3(255.0f, 49.0f, 0.0f) / 255.0f
            : glm::vec3(255.0f, 230.0f, 88.0f) / 255.0f;
    ds.SetFloats(turboRouletteRgbSlot_, glm::value_ptr(turboRouletteRgb), 3u, 1);
    // Start lights: red until a second before the start, amber for the last
    // second, green from the start on.
    ds.Set(trafficLightPhaseSlot_, state.racePresentationTimeMs < -1000 ? 0.0f
            : state.racePresentationTimeMs < 0 ? 1.0f / 3.0f : 2.0f / 3.0f);
    ds.Set(vehicleRgbLightFromMapSlot_, vehicleRgbLightFromMap_ ? true : false);
    ds.SetFloats(vehicleLightFromMapAdMappingSlot_, vehicleLightFromMapAdMapping_, 4u, 1);
    ds.SetFloats(vehicleHemiPositionSlot_, glm::value_ptr(vehicleFrame.hemiPosition), 3u, 1);
    ds.SetMatrix4(vehicleWorldToLocalSlot_, glm::value_ptr(vehicleFrame.worldToLocal), 1, false);
    ds.SetFloats(lightFromMapCenterHalfSlot_, glm::value_ptr(lightFromMapCamera.centerHalf), 4u, 1);
    ds.Set(hasLightFromMapSlot_, vehicleReadsLightFromMap ? true : false);
    ds.Set(lightFromMapTextureSlot_, 6);
    // CDx9ShaderKeeper load IDs 197/198 expand the vehicle's scalar load 197
    // to (value, 0, 0, 1). The PC3 vehicle shader uses x as the DirtMarks
    // blend intensity and y as the replacement gloss.
    ds.Set(vehicleDirtIntensityGlossSlot_, state.car.dirtIntensity, 0.0f);
    ds.Set(vehicleGlassPassSlot_, 1);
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
    ds.Set(cloudPhaseSlot_, cloudPhase);
    // D3D packs the HLSL row-vector matrix transposed in the constant rows.
    // The captured cF0..cF2 values therefore numerically match this GLSL
    // column-vector multiplication without another transpose.
    ds.SetMatrix3(worldToHemiSlot_, glm::value_ptr(worldToHemi), 1, false);
    ds.SetFloats(cameraRightSlot_, glm::value_ptr(frameCamera.right), 3u, 1);
    ds.SetFloats(cameraUpSlot_, glm::value_ptr(frameCamera.up), 3u, 1);
    ds.SetMatrix4(lightViewProjectionsSlot_, glm::value_ptr(shadowCascades.textureProjections[0]), static_cast<std::int32_t>(ShadowCascadeCount), false);
    ds.SetFloats(shadowSplitWeightsSlot_, glm::value_ptr(shadowCascades.splitWeights[0]), 2u, static_cast<std::int32_t>(shadowCascades.splitWeights.size()));
    ds.Set(shadowFirstSplitSlot_, shadowCascades.firstSplit);
    ds.SetFloats(cameraForwardSlot_, glm::value_ptr(frameCamera.forward), 3u, 1);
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
        ds.SetFloats(nativeFogColorSlot_, fogState.packedColor.data(), 3u, 1);
    }
    static_assert(ShadowCascadeCount == WorldTextureUnits::ShadowCount);
    for (std::size_t cascade = 0u; cascade < ShadowCascadeCount; ++cascade) {
        ds.SetTexture(shadowTexturesSlot_, shadowDepthTextures_[cascade], static_cast<std::uint32_t>(cascade));
    }
    ds.SetTexture(backgroundDepthTextureSlot_, backgroundDepthTexture_);
    deferredMaskReady_ = false;
    ds.SetTexture(deferredMaskSlot_, WaterReflectionStandIn(0xffffffffu));
    ds.SetFloats(ambientOccMidGraySlot_, moodAmbientSettings_.parameters.midGray.data(), 3u, 1);
    ds.SetTexture(headlightTextureSlot_, headlightTexture_ != 0u ? headlightTexture_ : WaterReflectionStandIn(0xff000000u));
    ds.Set(headlightPassSlot_, false);
    ds.Set(backgroundDepthReadySlot_, false);
    return values;
}

}  // namespace foreverviewer
