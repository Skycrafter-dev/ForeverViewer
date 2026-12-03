#include "app/viewer/draw/render_targets.h"
#include "app/viewer/draw_profile.h"
#include "app/viewer/passes/off_scene.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_vehicle_shadows.h"
#include "app/viewer/renderer_water_capture.h"
#include "app/viewer/vehicle_light_from_map.h"
#include "app/viewer/vehicle_particle_emitter_state.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace foreverviewer {


// The vehicle particle presentations that wait for the light from map:
// each historical sample's light from map rendered at its vehicle pose
// before its particles are released, the live capture restored after.
void Renderer::RecordParticlePresentations(vk::DrawState &ds, DrawProfile *const profile, const OffSceneFrame &frame) {
    // Captures at historical poses below replace the live colors and atlas.
    // Both are saved just before the first such capture and restored after
    // the last; without one, they stay as the live capture left them.
    std::optional<VehicleParticleLightFromMapColors> targetLightFromMapColors;
    bool liveLightFromMapSaved = false;
    const auto saveLiveLightFromMap = [&]() {
        if (liveLightFromMapSaved) return;
        liveLightFromMapSaved = true;
        ResolveLightFromMapColors();
        targetLightFromMapColors = vehicleParticleLightFromMapColors_;
        if (!frame.hasLightFromMap) return;
        if (lightFromMapBackupTexture_ == 0u) {
            if (SideThread::OnSideThread()) throw std::runtime_error("A texture made on the side thread");
            lightFromMapBackupTexture_ = CreateRenderTexture(
                    *gpu_, VK_FORMAT_R8G8B8A8_UNORM, VehicleLightFromMapAtlasSize, VehicleLightFromMapAtlasSize,
                    VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, "light from map backup",
                    VehicleLightFromMapMipCount);
        }
        for (std::uint32_t level = 0u; level < VehicleLightFromMapMipCount; ++level) {
            const std::uint32_t size = VehicleLightFromMapAtlasSize >> level;
            gpu_->CopyImage(gpu_->ImageOf(lightFromMapColorTexture_), level, 0u, 0, 0,
                            gpu_->ImageOf(lightFromMapBackupTexture_), level, 0u, 0, 0, size, size);
        }
    };
    // VisualUpdateAsync reads the live LightFromMap object record before it
    // schedules particle births. Off-screen oracle presentation histories
    // arrive before their first render, so rebuild that record at each active
    // historical vehicle pose before releasing the corresponding sample.
    vehicleParticleLightingPrepared_ = true;
    auto deferredPresentations =
            TakeVehicleParticlePresentationsAfterLighting(
                    vehicleParticleLightingPrepared_,
                    &deferredVehicleParticlePresentations_);
    auto deferredEmitterPresentations =
            TakeVehicleParticlePresentationsAfterLighting(
                    vehicleParticleLightingPrepared_,
                    &deferredVehicleParticleEmitterPresentations_);
    auto deferredDistanceReactivationDeferrals =
            TakeVehicleParticlePresentationsAfterLighting(
                    vehicleParticleLightingPrepared_,
                    &deferredVehicleParticleDistanceReactivationDeferrals_);
    auto deferredGeometryTimes = TakeVehicleParticlePresentationsAfterLighting(
            vehicleParticleLightingPrepared_, &deferredVehicleParticleGeometryTimes_);
    const std::size_t deferredPreparedDrawCount =
            TakeVehicleParticlePreparedDrawsAfterLighting(
                    vehicleParticleLightingPrepared_,
                    &deferredVehicleParticlePreparedDrawCount_);
    const auto hasActiveWheelEmitter = [&](const auto &presentation) {
        for (const auto &emitter : scene_->vehicleParticleEmitters) {
            if (emitter.kind != 0u || emitter.simulationWheelIndex < 0 ||
                emitter.simulationWheelIndex >= static_cast<std::int32_t>(
                        presentation.car.wheelVisuals.size())) {
                continue;
            }
            const auto &wheel = presentation.car.wheelVisuals[
                    static_cast<std::size_t>(emitter.simulationWheelIndex)];
            VehicleParticleEmitterGateState gate;
            gate.hasSimulationWheel = true;
            gate.requiresWheelSliding = emitter.requiresWheelSliding;
            gate.wheelSliding = wheel.sliding;
            gate.requiresAllWheelsSliding = emitter.requiresAllWheelsSliding;
            gate.allWheelsSliding = std::all_of(
                    presentation.car.wheelVisuals.begin(),
                    presentation.car.wheelVisuals.end(),
                    [](const auto &value) { return value.sliding; });
            gate.wheelSpeedOverrideActive =
                    presentation.car.wheelSpeedOverrideActive;
            if (emitter.materialGroupIndex >= 0) {
                const std::size_t groupIndex = static_cast<std::size_t>(
                        emitter.materialGroupIndex);
                if (groupIndex >=
                    scene_->vehicleParticleMaterialGroups.size()) {
                    continue;
                }
                gate.materialFilterPresent = true;
                const auto &ids = scene_->vehicleParticleMaterialGroups[
                        groupIndex].materialIds;
                gate.materialMatches =
                        std::find(ids.begin(), ids.end(),
                                  wheel.contactMaterialId) != ids.end();
            }
            if (NativeVehicleParticleEmitterIsActive(gate)) return true;
        }
        return false;
    };
    const auto vehicleWorldToLocalForState = [](const auto &sample) {
        const auto &car = sample.car;
        const glm::quat rotation(
                car.rotationW, car.rotationX, car.rotationY, car.rotationZ);
        return glm::inverse(
                glm::translate(glm::mat4(1.0f),
                               glm::vec3(car.position.x, car.position.y,
                                         car.position.z)) *
                glm::mat4_cast(rotation));
    };
    std::optional<std::uint64_t> historicalLightingTime;
    std::optional<std::uint64_t> historicalCachedLightingTime;
    std::optional<VehicleParticleLightFromMapColors>
            historicalCachedLightFromMapColors;
    std::optional<VehicleParticleLightFromMapColors>
            historicalPublishedCachedLightFromMapColors;
    std::optional<VehicleParticleLightFromMapColors>
            nextPublishedCachedLightFromMapColors;
    for (std::size_t presentationIndex = 0u;
         presentationIndex < deferredPresentations.size();
         ++presentationIndex) {
        const auto &presentation = deferredPresentations[presentationIndex];
        if (!vehicleParticleLightFromMapColorsOverridden_ &&
            hasActiveWheelEmitter(presentation) &&
            historicalLightingTime != presentation.timeMs) {
            saveLiveLightFromMap();
            RenderLightFromMap(ds, profile, frame, vehicleWorldToLocalForState(presentation), false);
            historicalLightingTime = presentation.timeMs;
        }
        vehicleParticleCachedEmitterLightFromMapColors_.reset();
        if (!vehicleParticleLightFromMapColorsOverridden_ &&
            presentationIndex < deferredEmitterPresentations.size() &&
            hasActiveWheelEmitter(presentation)) {
            const auto &cachedPresentation =
                    deferredEmitterPresentations[presentationIndex];
            if (historicalCachedLightingTime != cachedPresentation.timeMs) {
                saveLiveLightFromMap();
                const auto liveColors = vehicleParticleLightFromMapColors_;
                RenderLightFromMap(ds, profile, frame, vehicleWorldToLocalForState(cachedPresentation),
                        false);
                const auto generatedCachedColors =
                        vehicleParticleLightFromMapColors_;
                vehicleParticleLightFromMapColors_ = liveColors;
                // Native VisualUpdateAsync consumes the object record from
                // the preceding paint; this Draw publishes its replacement.
                historicalPublishedCachedLightFromMapColors =
                        NativeVehicleParticlePriorLightingRecord(
                                vehicleParticlePublishedCachedEmitterLightFromMapColors_,
                                generatedCachedColors);
                nextPublishedCachedLightFromMapColors = generatedCachedColors;
                historicalCachedLightFromMapColors = generatedCachedColors;
                historicalCachedLightingTime = cachedPresentation.timeMs;
            }
            vehicleParticleCachedEmitterLightFromMapColors_ =
                    historicalPublishedCachedLightFromMapColors;
        }
        vehicleParticlePreparedDrawCount_ = 0u;
        const bool deferDistanceReactivation =
                presentationIndex <
                        deferredDistanceReactivationDeferrals.size() &&
                deferredDistanceReactivationDeferrals[presentationIndex];
        DrawVehicleParticles(
                presentation, nullptr, nullptr, nullptr, nullptr,
                presentationIndex < deferredEmitterPresentations.size()
                        ? &deferredEmitterPresentations[presentationIndex]
                        : nullptr, VehicleParticleRenderPass::All, false,
                false, nullptr, deferDistanceReactivation,
                presentationIndex < deferredGeometryTimes.size()
                        ? std::optional<std::uint64_t>(deferredGeometryTimes[presentationIndex])
                        : std::nullopt);
    }
    if (nextPublishedCachedLightFromMapColors.has_value()) {
        vehicleParticlePublishedCachedEmitterLightFromMapColors_ =
                nextPublishedCachedLightFromMapColors;
    }
    // A native paint group owns one particle-manager update but can contain
    // several discarded viewport Draws. Consume that paint multiplicity
    // without publishing another generic-state simulation between ticks.
    if (!deferredPresentations.empty()) {
        vehicleParticlePreparedDrawCount_ = deferredPreparedDrawCount;
    }
    vehicleParticleCachedEmitterLightFromMapColors_.reset();
    if (!vehicleParticleLightFromMapColorsOverridden_ &&
        frame.particleEmitterState != nullptr &&
        hasActiveWheelEmitter(frame.state)) {
        if (historicalCachedLightingTime == frame.particleEmitterState->timeMs) {
            vehicleParticleCachedEmitterLightFromMapColors_ =
                    historicalCachedLightFromMapColors;
        } else {
            saveLiveLightFromMap();
            RenderLightFromMap(ds, profile, frame, vehicleWorldToLocalForState(*frame.particleEmitterState), false);
            vehicleParticleCachedEmitterLightFromMapColors_ =
                    vehicleParticleLightFromMapColors_;
        }
    }
    if (liveLightFromMapSaved) vehicleParticleLightFromMapColors_ = targetLightFromMapColors;
    if (frame.hasLightFromMap) {
        // Historical particle poses must not replace any level of the live
        // car's atlas. The material sampler can select levels other than 5.
        for (std::uint32_t level = 0u; liveLightFromMapSaved && level < VehicleLightFromMapMipCount; ++level) {
            const std::uint32_t size = VehicleLightFromMapAtlasSize >> level;
            gpu_->CopyImage(gpu_->ImageOf(lightFromMapBackupTexture_), level, 0u, 0, 0,
                            gpu_->ImageOf(lightFromMapColorTexture_), level, 0u, 0, 0, size, size);
        }
    }
}

}  // namespace foreverviewer
