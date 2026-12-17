#include "app/viewer/draw/glsl_program.h"
#include "app/viewer/draw/material_helpers.h"
#include "app/viewer/native_main_raster.h"
#include "app/viewer/native_main_shader_visibility.h"
#include "app/viewer/native_shader_pass_samplers.h"
#include "app/viewer/native_texture_stage.h"
#include "app/viewer/native_world_fixed_state.h"
#include "app/viewer/native_world_shader_constants.h"
#include "app/viewer/particle_pass_scope.h"
#include "app/viewer/renderer.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/renderer_texture.h"
#include "app/viewer/vehicle/vehicle_particle_types.h"
#include "app/viewer/vehicle_particle_birth.h"
#include "app/viewer/vehicle_particle_birth_basis.h"
#include "app/viewer/vehicle_particle_chain.h"
#include "app/viewer/vehicle_particle_emitter_state.h"
#include "app/viewer/vehicle_particle_line.h"
#include "app/viewer/vehicle_particle_random.h"
#include "app/viewer/vehicle_particle_ring.h"
#include "app/viewer/vehicle_particle_schedule.h"
#include "app/viewer/vehicle_particle_slots.h"
#include "app/viewer/vehicle_particle_sort.h"
#include "app/viewer/vehicle_particle_source.h"
#include "app/viewer/vehicle_particle_sprite.h"
#include "app/viewer/world_light_binding.h"
#include "engine/resources/plug_file_img.h"
#include "vehicle_particle_frag.h"
#include "vehicle_particle_vert.h"

#ifdef FOREVERVIEWER_AUTHORED_SHADERS
#include "app/viewer/authored_world_pass.h"
#endif
#include "app/viewer/vehicle/particle_helpers.h"

#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <numeric>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

// Advances the vehicle particles to the presentation at `state`'s time:
// emitters spawn, particles move and age, marks and the water's particles
// follow. False when the timeline cannot present that time (the simulation
// is then reset and nothing draws).
bool Renderer::SimulateVehicleParticles(const sandbox::PhysicsSandboxStateView &state,
                                        const sandbox::PhysicsSandboxStateView *emitterState,
                                        const sandbox::PhysicsSandboxStateView &cachedEmitterState,
                                        bool deferDistanceReactivation, std::optional<std::uint64_t> geometryTimeMs) {
    const std::uint64_t priorPresentationTimeMs =
            vehicleParticle_.timeline.PresentationTimeMs(state.timeMs);
    if (!vehicleParticle_.timeline.BeginPresentation(state.timeMs)) {
        // (Rewinds were reset where observed: this is the start-line
        // presentation giving way to the race's.)
        ResetVehicleParticleSimulation(false);
        return false;
    }
    vehicleParticle_.timeline.MarkPresented();
    vehicleParticle_.priorPreparedParticles = vehicleParticle_.particles;
    vehicleParticle_.priorPreparedPresentationTimeMs =
            priorPresentationTimeMs;
for (VehicleParticle &particle : vehicleParticle_.particles) {
    const auto &type = scene_->vehicleParticleModels[particle.modelIndex].
            particleTypes[particle.typeIndex];
    const bool alive = type.multiState
            ? NativeVehicleParticleMarkIsAlive(
                      state.timeMs, particle.birthTimeMs,
                      NativeVehicleParticleLifetimeMilliseconds(particle.lifetimeSeconds))
            : NativeVehicleParticleIsAlive(
                      state.timeMs, particle.birthTimeMs, particle.lifetimeSeconds);
    if (particle.active && !alive) {
        particle.active = false;
    }
}

const auto randomUnit = [this]() {
    return NativeVehicleParticleRandomUnit(vehicleParticle_.randomState);
};
const auto randomSpread = [&randomUnit](float mean, float spread) {
    return mean + (randomUnit() * 2.0f - 1.0f) * spread;
};
const auto initializeBirth = [&](VehicleParticle &particle, const auto &type,
        const VehicleParticle::Source &source, bool generatedSplash) {
    particle.lifetimeSeconds = std::max(randomSpread(type.lifetimeMean, type.lifetimeSpread), 0.001f);
    particle.weight = randomSpread(type.weightMean, type.weightSpread);
    const float angleX = NativeVehicleParticleBirthAngle(type.angleValues[0],type.angleValues[1],randomUnit());
    const float angleY = NativeVehicleParticleBirthAngle(type.angleValues[2],type.angleValues[3],randomUnit());
    const float angleZ = NativeVehicleParticleBirthAngle(type.angleValues[4],type.angleValues[5],randomUnit());
    const auto rotation = NativeVehicleParticleBirthRotation(angleX, angleY, angleZ);
    const auto vector = [](const GmVec3 &v) { return glm::vec3(v.x, v.y, v.z); };
    const auto basis = source.basis * glm::mat3(
            vector(rotation.basisX), vector(rotation.basisY), vector(rotation.basisZ));
    const auto position = NativeVehicleParticleBirthPosition(type.positionKind,type.positionValues,source.zone,randomUnit);
    particle.position += source.basis * glm::make_vec3(position.data());
    if (type.sizeUsesEmitterScale) {
        const auto size = NativeVehicleParticleZoneSize(type.positionValues,source.zone,type.sizeEmissionZoneScale);
        particle.sizeX = size[0]; particle.sizeY = size[1];
    } else {
        particle.sizeY = randomSpread(type.sizeMean,type.sizeSpread);
        particle.sizeX = particle.sizeY * type.sizeAspectRatio;
    }
    particle.alpha = type.alpha;
    particle.rotation = angleZ;
    particle.rotationRate = randomSpread(type.timeScaleMean,type.timeScaleSpread);
    particle.friction = randomSpread(type.frictionMean,type.frictionSpread);
    if (type.frictionUsesEmitterIntensity)
        particle.friction *= NativeVehicleParticleFrictionIntensity(source.intensity,type.frictionIntensityMinimum);
    particle.birthSpeed = randomSpread(type.speedMean,type.speedSpread);
    const auto launch = basis[2] * particle.birthSpeed;
    particle.velocity = generatedSplash ? particle.velocity + launch : source.velocity + launch;
    particle.emitterIntensity = source.intensity;
    particle.colorScale = type.colorMode == 1u ? glm::vec3(1) : ParticleGradientValue(type.colorGradient,randomUnit());
    particle.color = source.color * particle.colorScale;
    particle.atlasFrame = NativeVehicleParticleAtlasBirthFrame(type.atlasMode,type.atlasColumns,type.atlasRows,
            type.atlasFixedFrame,type.atlasMode == 2u ? randomUnit() : 0.0f);
    particle.lineStartColor = particle.lineEndColor = particle.color;
    particle.lineEndSize = particle.sizeX;
    particle.lineStartPosition = particle.position;
    particle.surfaceRight = basis[0]; particle.surfaceUp = basis[1]; particle.surfaceForward = basis[2];
    particle.lineEndpointRights = NativeVehicleParticleLineInitialEndpointRights({basis[0].x,basis[0].y,basis[0].z});
};
// The draws one birth of this type makes, the stream left as it was.
const auto birthRandomCalls = [&](const auto &type, const VehicleParticle::Source &source) {
    const std::uint32_t before = vehicleParticle_.randomState;
    VehicleParticle scratch;
    initializeBirth(scratch, type, source, false);
    std::uint32_t calls = 0u;
    for (std::uint32_t walk = before; walk != vehicleParticle_.randomState && calls < 256u; ++calls)
        NativeVehicleParticleRandomAdvance(walk);
    vehicleParticle_.randomState = before;
    return calls;
};
std::map<std::array<std::uint32_t,3>,VehicleParticle::Source> liveSources;
for (auto &particle : vehicleParticle_.particles) particle.virtualSection.reset();
const auto particleCarBasis = [](const auto &car) {
    const auto r = VehicleParticleCorpusTransform(car).rotation;
    return glm::mat3(glm::vec3(r.basisX.x, r.basisX.y, r.basisX.z),
                     glm::vec3(r.basisY.x, r.basisY.y, r.basisY.z),
                     glm::vec3(r.basisZ.x, r.basisZ.y, r.basisZ.z));
};
const glm::mat3 carBasis = particleCarBasis(state.car);
const glm::mat3 cachedEmitterCarBasis = particleCarBasis(cachedEmitterState.car);
bool ghostTrailActive = state.racePresentationTimeMs >= 0 &&
        ghost_.trajectoryStepMs != 0u &&
        !ghost_.trajectoryPositions.empty() &&
        ghost_.trajectoryRotations.size() ==
                ghost_.trajectoryPositions.size();
glm::mat4 ghostTransform(1.0f);
glm::mat3 ghostBasis(1.0f);
if (ghostTrailActive) {
    const float sample = static_cast<float>(state.timeMs) /
            static_cast<float>(ghost_.trajectoryStepMs);
    const std::size_t first = std::min<std::size_t>(
            static_cast<std::size_t>(sample),
            ghost_.trajectoryPositions.size() - 1u);
    const std::size_t second = std::min(
            first + 1u, ghost_.trajectoryPositions.size() - 1u);
    const float blend = std::clamp(
            sample - static_cast<float>(first), 0.0f, 1.0f);
    const auto &firstPosition = ghost_.trajectoryPositions[first];
    const auto &secondPosition = ghost_.trajectoryPositions[second];
    const glm::vec3 position = glm::mix(
            glm::vec3(firstPosition[0], firstPosition[1],
                      firstPosition[2]),
            glm::vec3(secondPosition[0], secondPosition[1],
                      secondPosition[2]),
            blend);
    const auto &firstRotation = ghost_.trajectoryRotations[first];
    const auto &secondRotation = ghost_.trajectoryRotations[second];
    const glm::quat rotation = glm::normalize(glm::slerp(
            glm::quat(firstRotation[0], firstRotation[1],
                      firstRotation[2], firstRotation[3]),
            glm::quat(secondRotation[0], secondRotation[1],
                      secondRotation[2], secondRotation[3]),
            blend));
    ghostBasis = glm::mat3_cast(rotation);
    ghostTransform = glm::translate(glm::mat4(1.0f), position) *
            glm::mat4_cast(rotation);
}
// A MediaTracker trails block (CGameCtnMediaBlockTrails 0x74edb0) turns
// light trails on for the cars of the clip: the race's own car draws them
// when no ghost does.
if (!ghostTrailActive && mediaEffects_ && mediaEffects_->lightTrails &&
    state.racePresentationTimeMs >= 0) {
    ghostTrailActive = true;
    // The car's own pose, as the ghost trail takes it from its trajectory.
    const glm::quat rotation = glm::normalize(glm::quat(state.car.rotationW, state.car.rotationX,
                                                        state.car.rotationY, state.car.rotationZ));
    ghostBasis = glm::mat3_cast(rotation);
    ghostTransform = glm::translate(glm::mat4(1.0f), glm::vec3(state.car.position.x, state.car.position.y,
                                                               state.car.position.z)) *
            glm::mat4_cast(rotation);
}
const glm::mat4 previousGhostTransform =
        vehicleParticle_.previousGhostTransformValid
        ? glm::make_mat4(
                  vehicleParticle_.previousGhostTransform.data())
        : ghostTransform;
const bool waterSplashEvent =
        vehicleParticle_.waterSplashEventInitialized &&
        state.car.waterSplashEventCounter !=
                vehicleParticle_.waterSplashEventCounter;
vehicleParticle_.waterSplashEventCounter =
        state.car.waterSplashEventCounter;
vehicleParticle_.waterSplashEventInitialized = true;
if (waterSplashEvent &&
    CACHED_GETENV("FOREVERVIEWER_PARTICLE_DIAGNOSTICS") != nullptr) {
    std::fprintf(stderr,
                 "particle water splash event=%u time=%llu "
                 "car=%g,%g,%g position=%g,%g,%g valid=%u "
                 "speed=%g,%g,%g\n",
                 state.car.waterSplashEventCounter,
                 static_cast<unsigned long long>(state.timeMs),
                 state.car.position.x, state.car.position.y,
                 state.car.position.z,
                 state.car.waterSplashEventPosition.x,
                 state.car.waterSplashEventPosition.y,
                 state.car.waterSplashEventPosition.z,
                 state.car.waterSplashEventPositionValid ? 1u : 0u,
                 state.car.waterSplashLocalSpeed.x,
                 state.car.waterSplashLocalSpeed.y,
                 state.car.waterSplashLocalSpeed.z);
}
const auto buildWheelContactPositions =
        [&](const sandbox::PhysicsSandboxStateView &contactState,
            const glm::mat3 &contactCarBasis) {
    std::array<glm::vec3, 4u> positions{};
    for (std::size_t wheelIndex = 0u;
         wheelIndex < positions.size(); ++wheelIndex) {
        const auto &wheel = contactState.car.wheelVisuals[wheelIndex];
        positions[wheelIndex] = {
                wheel.groundContactPosition.x,
                wheel.groundContactPosition.y,
                wheel.groundContactPosition.z};
        if (glm::dot(positions[wheelIndex], positions[wheelIndex]) >
            1.0e-10f) {
            continue;
        }
        for (const auto &instance : scene_->instances) {
            if (!instance.dynamicVehicle ||
                instance.vehicleWheelIndex != wheelIndex ||
                instance.vehicleVisualTarget !=
                        sandbox::PhysicsSandboxVehicleVisualTarget::Wheel ||
                instance.meshIndex >= scene_->meshes.size()) {
                continue;
            }
            const auto &mesh = scene_->meshes[instance.meshIndex];
            const glm::vec3 localCenter = 0.5f * glm::vec3(
                    mesh.boundsMin.x + mesh.boundsMax.x,
                    mesh.boundsMin.y + mesh.boundsMax.y,
                    mesh.boundsMin.z + mesh.boundsMax.z);
            glm::mat4 localModel = ToMatrix(instance.worldTransform);
            glm::vec3 localWheel = glm::vec3(
                    localModel * glm::vec4(localCenter, 1.0f));
            localWheel.y += wheel.suspensionOffsetY;
            const float rollingRadius = 0.5f * std::max(
                    mesh.boundsMax.y - mesh.boundsMin.y,
                    mesh.boundsMax.z - mesh.boundsMin.z);
            const glm::vec3 carPosition{
                    contactState.car.position.x,
                    contactState.car.position.y,
                    contactState.car.position.z};
            positions[wheelIndex] = carPosition +
                    contactCarBasis *
                            (localWheel - glm::vec3(
                                                   0.0f, rollingRadius,
                                                   0.0f));
            break;
        }
    }
    return positions;
};
const auto wheelContactPositions =
        buildWheelContactPositions(state, carBasis);
const auto cachedEmitterWheelContactPositions =
        buildWheelContactPositions(
                cachedEmitterState, cachedEmitterCarBasis);
if (vehicleParticle_.emissionAccumulators.size() !=
    scene_->vehicleParticleEmitters.size()) {
    vehicleParticle_.emissionAccumulators.assign(
            scene_->vehicleParticleEmitters.size(), {});
}
std::uint32_t renderPreparationRandomCalls = 0u;
for (std::size_t emitterIndex = 0u;
     emitterIndex < scene_->vehicleParticleEmitters.size();
     ++emitterIndex) {
    const auto &emitter = scene_->vehicleParticleEmitters[emitterIndex];
    if ((emitter.kind != 0u && emitter.kind != 2u &&
         emitter.kind != 3u && emitter.kind != 4u) ||
        (emitter.kind == 3u && !waterSplashEvent) ||
        (emitter.kind == 4u && !ghostTrailActive)) {
        continue;
    }
    const sandbox::PhysicsSandboxWheelVisualState *wheel = nullptr;
    const sandbox::PhysicsSandboxRenderLight *trailTarget = nullptr;
    if (emitter.kind == 0u) {
        if (emitter.simulationWheelIndex < 0 ||
            emitter.simulationWheelIndex >= static_cast<std::int32_t>(
                    state.car.wheelVisuals.size())) {
            continue;
        }
        wheel = &state.car.wheelVisuals[static_cast<std::size_t>(
                emitter.simulationWheelIndex)];
    } else if (emitter.kind == 4u) {
        if (emitter.visualTargetIndex < 0) continue;
        for (const auto &light : scene_->lights) {
            if (light.dynamicVehicle &&
                light.dynamicVehicleIndex == 0u &&
                light.lodLevel == vehicle_.activeVehicleVisualIndex &&
                light.vehicleVisualLightIndex ==
                        emitter.visualTargetIndex) {
                trailTarget = &light;
                break;
            }
        }
        if (trailTarget == nullptr) continue;
    }
    VehicleParticleEmitterGateState gate;
    gate.visualActive = emitter.kind != 2u ||
            state.car.continuousWaterSplashActive;
    gate.hasSimulationWheel = wheel != nullptr;
    gate.requiresWheelSliding = emitter.requiresWheelSliding;
    gate.wheelSliding = wheel != nullptr && wheel->sliding;
    gate.requiresAllWheelsSliding = emitter.requiresAllWheelsSliding;
    gate.allWheelsSliding = std::all_of(
            state.car.wheelVisuals.begin(),
            state.car.wheelVisuals.end(),
            [](const auto &value) { return value.sliding; });
    gate.wheelSpeedOverrideActive =
            state.car.wheelSpeedOverrideActive;
    if (emitter.materialGroupIndex >= 0) {
        const std::size_t groupIndex = static_cast<std::size_t>(
                emitter.materialGroupIndex);
        if (groupIndex >= scene_->vehicleParticleMaterialGroups.size()) {
            continue;
        }
        gate.materialFilterPresent = true;
        const auto &ids = scene_->vehicleParticleMaterialGroups[
                groupIndex].materialIds;
        gate.materialMatches = wheel != nullptr &&
                std::find(ids.begin(), ids.end(),
                          wheel->contactMaterialId) != ids.end();
    }
    if (CACHED_GETENV("FOREVERVIEWER_PARTICLE_SCHEDULE_DIAGNOSTICS")) {
        std::fprintf(stderr, "particle gate emitter=%zu clock=%llu wheel=%d sliding=%u allSliding=%u material=%u/%u "
                     "override=%u active=%u\n", emitterIndex, static_cast<unsigned long long>(state.timeMs),
                     emitter.simulationWheelIndex, gate.wheelSliding ? 1u : 0u, gate.allWheelsSliding ? 1u : 0u,
                     gate.materialFilterPresent ? 1u : 0u, gate.materialMatches ? 1u : 0u,
                     gate.wheelSpeedOverrideActive ? 1u : 0u, NativeVehicleParticleEmitterIsActive(gate) ? 1u : 0u);
    }
    if (!NativeVehicleParticleEmitterIsActive(gate)) {
        std::fill(vehicleParticle_.emissionAccumulators[emitterIndex].begin(),
                  vehicleParticle_.emissionAccumulators[emitterIndex].end(),
                  0.0f);
        auto &schedules =
                vehicleParticle_.emitterScheduleStates[emitterIndex];
        for (std::size_t typeIndex = 0u;
             typeIndex < schedules.size(); ++typeIndex) {
            auto &schedule = schedules[typeIndex];
            if (!schedule.Deactivate()) continue;
            // Active&MinDist drops only its live successor on the
            // deactivation edge; deposited segments remain active.
            VehicleParticle *lineHead = nullptr;
            for (VehicleParticle &particle : vehicleParticle_.particles) {
                if (!particle.active ||
                    particle.emitterIndex != emitterIndex ||
                    particle.typeIndex != typeIndex ||
                    particle.modelIndex >=
                            scene_->vehicleParticleModels.size()) {
                    continue;
                }
                const auto &model = scene_->vehicleParticleModels[
                        particle.modelIndex];
                if (typeIndex >= model.particleTypes.size() ||
                    model.particleTypes[typeIndex].emissionMode != 1u) {
                    continue;
                }
                if (lineHead == nullptr ||
                    particle.birthSequence > lineHead->birthSequence) {
                    lineHead = &particle;
                }
            }
            if (lineHead != nullptr) {
                const auto &type = scene_->vehicleParticleModels[
                        lineHead->modelIndex].particleTypes[typeIndex];
                if (type.multiState) lineHead->lineLinkVisible = false;
                else lineHead->active = false;
            }
            schedule.DetachLineHead();
        }
        continue;
    }
    const std::size_t quality = std::min<std::size_t>(
            vehicleParticle_.quality, emitter.particleModelPaths.size() - 1u);
    const std::string &modelPath = emitter.particleModelPaths[quality];
    if (modelPath.empty()) continue;
    const auto modelIt = std::find_if(
            scene_->vehicleParticleModels.begin(),
            scene_->vehicleParticleModels.end(),
            [&modelPath](const auto &model) {
                return EqualParticlePath(model.sourcePath, modelPath);
            });
    if (modelIt == scene_->vehicleParticleModels.end()) continue;
    const std::uint32_t modelIndex = static_cast<std::uint32_t>(
            std::distance(scene_->vehicleParticleModels.begin(), modelIt));
    auto &emissionAccumulators =
            vehicleParticle_.emissionAccumulators[emitterIndex];
    if (emissionAccumulators.size() != modelIt->particleTypes.size()) {
        emissionAccumulators.assign(modelIt->particleTypes.size(), 0.0f);
        vehicleParticle_.emitterLastPositions[emitterIndex].assign(
                modelIt->particleTypes.size(), {});
        vehicleParticle_.emitterLastEmissionTimes[emitterIndex].assign(
                modelIt->particleTypes.size(),
                NativeVehicleParticleInitialEmissionTime);
        vehicleParticle_.emitterScheduleStates[emitterIndex].assign(
                modelIt->particleTypes.size(), {});
    }
    const bool useCachedEmitterTransform = emitterState != nullptr &&
            !modelIt->particleTypes.empty() &&
            std::all_of(
                    modelIt->particleTypes.begin(),
                    modelIt->particleTypes.end(),
                    [](const auto &type) {
                        return NativeVehicleParticleSpriteUsesCachedEmitterTransform(
                                type.renderKind);
                    });
    const bool useCachedEmitterLighting = emitterState != nullptr &&
            !modelIt->particleTypes.empty() &&
            std::all_of(
                    modelIt->particleTypes.begin(),
                    modelIt->particleTypes.end(),
                    [](const auto &type) {
                        return NativeVehicleParticleSpriteUsesCachedEmitterLighting(
                                type.renderKind);
                    });
    const auto &emitterMotionState = useCachedEmitterTransform
            ? cachedEmitterState : state;
    const glm::mat3 &emitterCarBasis = useCachedEmitterTransform
            ? cachedEmitterCarBasis : carBasis;
    const glm::mat3 sourceBasis =
            NativeVehicleParticleEmitterUsesOwnerTransform(emitter.sourceValue)
            ? (emitter.kind == 4u ? ghostBasis : emitterCarBasis)
            : glm::mat3(1.0f);
    const auto &emitterWheelContactPositions = useCachedEmitterTransform
            ? cachedEmitterWheelContactPositions : wheelContactPositions;
    const auto &sourceVelocity = emitter.kind == 2u
            ? emitterMotionState.car.continuousWaterSplashVelocity
            : emitterMotionState.car.linearSpeed;
    const glm::vec3 emitterCarVelocity{
            sourceVelocity.x, sourceVelocity.y, sourceVelocity.z};
    glm::vec3 emitterPosition{};
    const glm::vec3 archivedBasisX{
            emitter.frame[0], emitter.frame[1], emitter.frame[2]};
    const glm::vec3 archivedBasisY{
            emitter.frame[3], emitter.frame[4], emitter.frame[5]};
    const glm::vec3 archivedBasisZ{
            emitter.frame[6], emitter.frame[7], emitter.frame[8]};
    glm::mat3 emitterBasisLocal(
            archivedBasisX, archivedBasisY, archivedBasisZ);
    const glm::vec3 horizontalVelocity{
            emitterMotionState.car.sideSpeed, 0.0f,
            emitterMotionState.car.signedSpeed};
    if (emitter.kind == 0u) {
        emitterPosition = emitterWheelContactPositions[
                static_cast<std::size_t>(emitter.simulationWheelIndex)];
    }
    if (emitter.kind == 0u && emitter.orientFromHorizontalVelocity &&
        glm::dot(horizontalVelocity, horizontalVelocity) > 0.01f) {
        const glm::vec3 forward = glm::normalize(horizontalVelocity);
        const glm::vec3 side = glm::normalize(glm::cross(
                glm::vec3(0.0f, 1.0f, 0.0f), forward));
        emitterBasisLocal = glm::mat3(
                side, glm::cross(forward, side), forward);
    }
    glm::vec3 emitterColor(1.0f);
    if (emitter.kind == 0u) {
        const auto *emitterLightFromMapColors =
                NativeVehicleParticleEmitterLightFromMapColors(
                        useCachedEmitterLighting,
                        vehicleParticle_.lightFromMapColors,
                        vehicleParticle_.cachedEmitterLightFromMapColors);
        if (emitterLightFromMapColors != nullptr) {
            const auto color = NativeVehicleParticleLightFromMapColor(
                    *emitterLightFromMapColors,
                    wheel->localGroundContactPosition.x,
                    wheel->localGroundContactPosition.z);
            emitterColor = glm::vec3(color[0], color[1], color[2]);
        }
        const auto nativePosition = NativeVehicleParticleWheelEmitterPosition(
                emitterMotionState.car, wheel->localGroundContactPosition,
                {emitter.frame[9], emitter.frame[10], emitter.frame[11]},
                NativeVehicleParticleEmitterUsesOwnerTransform(emitter.sourceValue));
        emitterPosition = {nativePosition.x, nativePosition.y, nativePosition.z};
    } else if (emitter.kind == 2u) {
        emitterPosition = glm::vec3(
                emitterMotionState.car.continuousWaterSplashPosition.x,
                emitterMotionState.car.continuousWaterSplashPosition.y,
                emitterMotionState.car.continuousWaterSplashPosition.z);
        if (glm::dot(emitterCarVelocity, emitterCarVelocity) > 1.0e-10f) {
            const glm::vec3 forward = glm::normalize(emitterCarVelocity);
            glm::vec3 left{-forward.z, 0.0f, forward.x};
            if (glm::dot(left, left) > 1.0e-10f) {
                left = glm::normalize(left);
                const glm::mat3 worldBasis(
                        left, glm::cross(forward, left), forward);
                emitterBasisLocal =
                        glm::transpose(sourceBasis) * worldBasis;
            }
        }
    } else if (emitter.kind == 4u) {
        const glm::vec3 localTarget{
                trailTarget->position.x, trailTarget->position.y,
                trailTarget->position.z};
        emitterPosition = glm::vec3(
                ghostTransform * glm::vec4(localTarget, 1.0f));
        const glm::vec3 previousPosition = glm::vec3(
                previousGhostTransform * glm::vec4(localTarget, 1.0f));
        const glm::vec3 localDirection = glm::transpose(ghostBasis) *
                (previousPosition - emitterPosition);
        if (glm::dot(localDirection, localDirection) > 1.0e-10f) {
            const glm::vec3 forward = glm::normalize(localDirection);
            glm::vec3 left = glm::vec3(1.0f, 0.0f, 0.0f) -
                    forward * forward.x;
            if (glm::dot(left, left) <= 1.0e-10f) {
                left = glm::vec3(0.0f, 1.0f, 0.0f) -
                        forward * forward.y;
            }
            left = glm::normalize(left);
            emitterBasisLocal = glm::mat3(
                    left, glm::cross(forward, left), forward);
        }
        // SetMobilLightTrails keeps the opponent's default red in Sunset;
        // only the true Night vehicle state applies the low-saturation
        // running-light color.
        emitterColor = mood_.vehicleNightLightsEnabled
                ? glm::vec3(0.55f, 0.45f, 0.45f)
                : glm::vec3(1.0f, 0.0f, 0.0f);
    } else {
        if (!emitterMotionState.car.waterSplashEventPositionValid) continue;
        emitterPosition = glm::vec3(
                emitterMotionState.car.waterSplashEventPosition.x,
                emitterMotionState.car.waterSplashEventPosition.y,
                emitterMotionState.car.waterSplashEventPosition.z);
    }
    const std::array<float, 3u> nativeEmitterVelocity =
            NativeVehicleParticleEmitterVelocity(
                    emitter.baseDirection,
                    emitter.velocityDirectionScale,
                    emitter.groundedVelocityDirectionScale,
                    emitterMotionState.car.sideSpeed,
                    emitterMotionState.car.signedSpeed,
                    emitterMotionState.car.wheelSpeedOverrideActive);
    const glm::vec3 emitterVelocityLocal = emitter.kind == 0u
            ? glm::vec3{nativeEmitterVelocity[0],
                        nativeEmitterVelocity[1],
                        nativeEmitterVelocity[2]}
            : (emitter.kind == 3u
                       ? glm::vec3(
                                 emitterMotionState.car.waterSplashLocalSpeed.x,
                                 emitterMotionState.car.waterSplashLocalSpeed.y,
                                 emitterMotionState.car.waterSplashLocalSpeed.z)
                       : glm::vec3(0.0f));
    const glm::vec3 emitterVelocityWorld =
            sourceBasis * emitterVelocityLocal;
    const glm::mat3 emitterBasisWorld =
            sourceBasis * emitterBasisLocal;
    if (CACHED_GETENV("FOREVERVIEWER_PARTICLE_DIAGNOSTICS") != nullptr) {
        std::fprintf(
                stderr,
                "particle emitter[%zu] kind=%u wheel=%d localSpeed=%g,%g,%g "
                "baseDir=%g,%g,%g velocityScale=%g,%g,%g "
                "groundedScale=%g,%g,%g emitSpeed=%g,%g,%g\n",
                emitterIndex, emitter.kind, emitter.simulationWheelIndex,
                horizontalVelocity.x, horizontalVelocity.y,
                horizontalVelocity.z,
                emitter.baseDirection[0], emitter.baseDirection[1],
                emitter.baseDirection[2], emitter.velocityDirectionScale[0],
                emitter.velocityDirectionScale[1],
                emitter.velocityDirectionScale[2],
                emitter.groundedVelocityDirectionScale[0],
                emitter.groundedVelocityDirectionScale[1],
                emitter.groundedVelocityDirectionScale[2],
                emitterVelocityWorld.x, emitterVelocityWorld.y,
                emitterVelocityWorld.z);
    }
    const float emitterIntensity = emitter.kind == 0u
            ? NativeVehicleParticleEmitterIntensity(
                      emitter.baseRate,
                      emitter.absoluteVelocityRate,
                      emitter.groundedRate,
                      emitterMotionState.car.sideSpeed,
                      emitterMotionState.car.signedSpeed,
                      emitterMotionState.car.wheelSpeedOverrideActive)
            : (emitter.kind == 2u
                       ? emitterMotionState.car.waterSplashVisualIntensity
                       : 1.0f);
    for (std::size_t typeIndex = 0u;
         typeIndex < modelIt->particleTypes.size(); ++typeIndex) {
        const auto &type = modelIt->particleTypes[typeIndex];
        const VehicleParticle::Source source{emitterPosition,emitterVelocityWorld,emitterColor,
                emitterBasisWorld,emitter.zoneScale,emitterIntensity};
        liveSources[{modelIndex,static_cast<std::uint32_t>(typeIndex),static_cast<std::uint32_t>(emitterIndex)}] = source;
        float &accumulator = emissionAccumulators[typeIndex];
        auto &storedPosition =
                vehicleParticle_.emitterLastPositions[emitterIndex][typeIndex];
        auto &schedule =
                vehicleParticle_.emitterScheduleStates[emitterIndex]
                                                     [typeIndex];
        const bool renderPreparationWasActive =
                schedule.renderPreparationActive;
        renderPreparationRandomCalls +=
                NativeVehicleParticleRenderPreparationRandomCallCount(
                        renderPreparationWasActive, type.renderKind,
                        type.renderKind == 3u ? birthRandomCalls(type, source) : 0u);
        const bool positionWasValid = schedule.positionValid;
        const bool activationWasPending = schedule.activationPending;
        const bool deferDistanceEmission = type.emissionMode == 4u &&
                schedule.DeferDistanceReactivation(
                        deferDistanceReactivation);
        auto &lastEmissionTime =
                vehicleParticle_.emitterLastEmissionTimes[emitterIndex]
                                                       [typeIndex];
        glm::vec3 previousEmitterPosition = emitterPosition;
        float emitterTravel = 0.0f;
        if (positionWasValid) {
            previousEmitterPosition = {
                    storedPosition[0], storedPosition[1], storedPosition[2]};
            emitterTravel = NativeVehicleParticleDistanceTravel(
                    {previousEmitterPosition.x, previousEmitterPosition.y,
                     previousEmitterPosition.z},
                    {emitterPosition.x, emitterPosition.y, emitterPosition.z});
        } else {
            schedule.positionValid = true;
            storedPosition = {emitterPosition.x, emitterPosition.y,
                              emitterPosition.z};
        }
        if (type.emissionMode == 1u) {
            VehicleParticle *latestLine = nullptr;
            for (VehicleParticle &value : vehicleParticle_.particles) {
                if (value.active &&
                    value.emitterIndex == emitterIndex &&
                    value.modelIndex == modelIndex &&
                    value.typeIndex == typeIndex &&
                    (latestLine == nullptr ||
                     value.birthSequence > latestLine->birthSequence)) {
                    latestLine = &value;
                }
            }
            if (schedule.ShouldDetachLineHead()) {
                if (latestLine != nullptr) {
                    if (type.multiState) latestLine->lineLinkVisible = false;
                    else latestLine->active = false;
                }
                schedule.DetachLineHead();
                latestLine = nullptr;
            }
            if (latestLine != nullptr && !activationWasPending &&
                (!type.multiState || type.renderKind == 3u)) {
                const glm::vec3 fixedStart = type.multiState
                        ? latestLine->lineStartPosition : glm::vec3{
                        NativeVehicleParticleLineFixedStart(
                                latestLine->position.x,
                                latestLine->lineVector.x,
                                type.lineSpeedScale),
                        NativeVehicleParticleLineFixedStart(
                                latestLine->position.y,
                                latestLine->lineVector.y,
                                type.lineSpeedScale),
                        NativeVehicleParticleLineFixedStart(
                                latestLine->position.z,
                                latestLine->lineVector.z,
                                type.lineSpeedScale)};
                const float startTextureV = type.multiState
                        ? latestLine->lineStartTextureV
                        : NativeVehicleParticleLineStartTextureV(
                                latestLine->trailTextureV,
                                glm::distance(fixedStart,
                                              latestLine->position),
                                type.trailTextureScale);
                latestLine->position = emitterPosition;
                latestLine->lineVector = {
                        NativeVehicleParticleLineExtendedVector(
                                fixedStart.x, emitterPosition.x,
                                type.lineSpeedScale),
                        NativeVehicleParticleLineExtendedVector(
                                fixedStart.y, emitterPosition.y,
                                type.lineSpeedScale),
                        NativeVehicleParticleLineExtendedVector(
                                fixedStart.z, emitterPosition.z,
                                type.lineSpeedScale)};
                latestLine->trailTextureV =
                        NativeVehicleParticleLineEndTextureV(
                                startTextureV,
                                glm::distance(fixedStart, emitterPosition),
                                type.trailTextureScale);
                latestLine->lineEndColor =
                        emitterColor * latestLine->colorScale;
                latestLine->lineEndpointRights =
                        NativeVehicleParticleLineExtendedEndpointRights(
                                latestLine->lineEndpointRights,
                                {emitterBasisWorld[0].x,
                                 emitterBasisWorld[0].y,
                                 emitterBasisWorld[0].z});
            }
        }
        std::uint64_t scheduledFirstTime = state.timeMs;
        std::uint64_t scheduledPeriod = 0u;
        std::uint32_t distanceEmissionCount = 0u;
        if (CACHED_GETENV("FOREVERVIEWER_PARTICLE_SCHEDULE_DIAGNOSTICS")) {
            std::fprintf(stderr,
                    "particle schedule model=%u type=%zu emitter=%zu clock=%llu "
                    "last=%llu pending=%u deferred=%u previous=%.9g,%.9g,%.9g "
                    "position=%.9g,%.9g,%.9g travel=%.9g\n",
                    modelIndex, typeIndex, emitterIndex,
                    static_cast<unsigned long long>(state.timeMs),
                    static_cast<unsigned long long>(lastEmissionTime),
                    activationWasPending, deferDistanceEmission,
                    previousEmitterPosition.x, previousEmitterPosition.y,
                    previousEmitterPosition.z, emitterPosition.x,
                    emitterPosition.y, emitterPosition.z, emitterTravel);
        }
        if (type.emissionMode == 4u && type.emissionDistance > 0.0f) {
            if (!deferDistanceEmission) {
                distanceEmissionCount =
                        NativeVehicleParticleDistanceBirthCount(
                                activationWasPending, emitterTravel,
                                type.emissionDistance);
            }
            accumulator = static_cast<float>(distanceEmissionCount);
        } else if (type.emissionMode == 1u) {
            accumulator += NativeVehicleParticleMarkDistanceReached(
                    {previousEmitterPosition.x, previousEmitterPosition.y, previousEmitterPosition.z},
                    {emitterPosition.x, emitterPosition.y, emitterPosition.z}, type.emissionDistance)
                    ? 1.0f : 0.0f;
        } else if (type.emissionMode == 2u) {
            accumulator += 1.0f;
        } else if (type.emissionMode == 3u &&
                   emitter.kind == 3u) {
            accumulator += static_cast<float>(type.splashPartCount);
        } else if (type.emissionMode == 0u) {
            // GroupEmitParticles schedules continuous particles in MwTime,
            // backdates every birth, and interpolates the emitter between
            // its last emitted position and the current transform.
            std::uint64_t period = static_cast<std::uint64_t>(
                    std::max(type.emissionRate, 0.0f) * 1000.0f);
            if (period == 0u) period = 20u;
            const auto action = NativeVehicleParticleContinuousSchedule(
                    state.timeMs, lastEmissionTime,
                    activationWasPending, period);
            if (action ==
                NativeVehicleParticleContinuousScheduleAction::Reset) {
                lastEmissionTime = state.timeMs;
                storedPosition = {emitterPosition.x, emitterPosition.y,
                                  emitterPosition.z};
                continue;
            }
            if (action == NativeVehicleParticleContinuousScheduleAction::
                                  EmitImmediate) {
                accumulator += 1.0f;
                scheduledFirstTime = state.timeMs;
            } else if (action ==
                       NativeVehicleParticleContinuousScheduleAction::
                               EmitPeriodic) {
                const std::uint64_t count =
                        (state.timeMs - lastEmissionTime) / period;
                accumulator += static_cast<float>(count);
                scheduledFirstTime = lastEmissionTime + period;
                scheduledPeriod = period;
            } else {
                continue;
            }
        } else {
            continue;
        }
        std::uint32_t emittedThisStep = 0u;
        std::array<float, 3u> lastDistanceCrossing{
                emitterPosition.x, emitterPosition.y, emitterPosition.z};
        std::array<float, 3u> distanceStep{};
        auto distancePosition = std::array<float, 3u>{
                previousEmitterPosition.x, previousEmitterPosition.y,
                previousEmitterPosition.z};
        if (type.emissionMode == 4u && emitterTravel > 0.0f &&
            !activationWasPending) {
            distanceStep = NativeVehicleParticleDistanceStep(
                    distancePosition, lastDistanceCrossing,
                    emitterTravel, type.emissionDistance);
            distancePosition = NativeVehicleParticleDistanceAdvance(
                    distancePosition, distanceStep);
        }
        while (accumulator >= 1.0f &&
               type.maximumParticleCount != 0u) {
            accumulator -= 1.0f;
            VehicleParticle particle;
            particle.active = true;
            particle.emitterIndex = static_cast<std::uint32_t>(
                    emitterIndex);
            particle.modelIndex = modelIndex;
            particle.typeIndex = static_cast<std::uint32_t>(typeIndex);
            particle.ringSlot = NativeVehicleParticleRingSlot(
                    vehicleParticle_.groupNextSlots[modelIndex][typeIndex],
                    type.maximumParticleCount);
            particle.birthSequence = vehicleParticle_.birthSequence++;
            const std::uint64_t groupBirthSequence =
                    vehicleParticle_.groupBirthSequences[modelIndex];
            const std::uint64_t emitterBirthSequence =
                    vehicleParticle_.emitterBirthSequences[emitterIndex]++;
            std::uint32_t groupEmitterIndex = 0u;
            for (std::size_t preceding = 0u;
                 preceding < emitterIndex; ++preceding) {
                const auto &precedingEmitter =
                        scene_->vehicleParticleEmitters[preceding];
                if (quality < precedingEmitter.particleModelPaths.size() &&
                    EqualParticlePath(
                            precedingEmitter.particleModelPaths[quality],
                            modelPath)) {
                    ++groupEmitterIndex;
                }
            }
            bool capturedBirthCheckpoint = false;
            const bool usedEmitterBirthState =
                    SynchronizeVehicleParticleRandomStateBeforeBirth(
                    vehicleParticle_.randomState,
                    vehicleParticle_.randomStatesBeforeBirth,
                    vehicleParticle_.randomBirthStateOverrides,
                    particle.birthSequence, particle.modelIndex,
                    groupBirthSequence, groupEmitterIndex,
                    emitterBirthSequence, &capturedBirthCheckpoint);
            if (!usedEmitterBirthState) {
                ++vehicleParticle_.groupBirthSequences[modelIndex];
            }
            const auto replacedRingSlot = std::find_if(
                    vehicleParticle_.particles.begin(), vehicleParticle_.particles.end(),
                    [&particle](const VehicleParticle &value) {
                        return value.modelIndex == particle.modelIndex &&
                               value.typeIndex == particle.typeIndex &&
                               value.ringSlot == particle.ringSlot;
                    });
            if (replacedRingSlot != vehicleParticle_.particles.end()) {
                if (type.multiState) {
                    NativeVehicleParticleChainReplace(particle.ringSlot,
                            replacedRingSlot->chain, [&](std::uint32_t slot)
                                    -> NativeVehicleParticleChainLink * {
                        for (auto &value : vehicleParticle_.particles)
                            if (value.modelIndex == modelIndex &&
                                value.typeIndex == typeIndex && value.ringSlot == slot)
                                return &value.chain;
                        return nullptr;
                    });
                }
                replacedRingSlot->active = false;
            }
            particle.birthTimeMs = scheduledFirstTime +
                    static_cast<std::uint64_t>(emittedThisStep) *
                            scheduledPeriod;
            if (type.emissionMode == 4u &&
                distanceEmissionCount != 0u) {
                // GroupEmitParticles stores each backdated clock before
                // computing the next one, so the remaining interval is
                // divided from the preceding birth rather than from the
                // presentation's original schedule boundary.
                particle.birthTimeMs = activationWasPending
                        ? state.timeMs
                        : NativeVehicleParticleDistanceEmissionTime(
                                  lastEmissionTime, state.timeMs,
                                  emittedThisStep,
                                  distanceEmissionCount);
            }
            particle.position = emitterPosition;
            if (type.emissionMode == 4u && emitterTravel > 0.0f &&
                !activationWasPending) {
                // The shipped GroupEmitParticles advances once while
                // preparing the distance step, then again before its
                // first GroupEmitOnePart call.
                distancePosition = NativeVehicleParticleDistanceAdvance(
                        distancePosition, distanceStep);
                particle.position = {distancePosition[0], distancePosition[1],
                                     distancePosition[2]};
            } else if (type.emissionMode == 0u && positionWasValid &&
                       !activationWasPending &&
                       state.timeMs > lastEmissionTime) {
                const float fraction = static_cast<float>(
                        particle.birthTimeMs - lastEmissionTime) /
                        static_cast<float>(
                                state.timeMs - lastEmissionTime);
                const auto position = NativeVehicleParticleContinuousPosition(
                        {previousEmitterPosition.x, previousEmitterPosition.y, previousEmitterPosition.z},
                        {emitterPosition.x, emitterPosition.y, emitterPosition.z}, fraction);
                particle.position = {position[0], position[1], position[2]};
            }
            if (type.emissionMode == 4u) {
                lastDistanceCrossing = {
                        particle.position.x, particle.position.y,
                        particle.position.z};
            }
            if (type.emissionMode == 1u && positionWasValid) {
                // Active&MinDist starts a new live endpoint after the
                // preceding line has been extended to this emitter pose.
                particle.lineVector = glm::vec3(0.0f);
            }
            ++emittedThisStep;
            schedule.Emit();
            if (type.emissionMode != 4u) {
                storedPosition = {particle.position.x,
                                  particle.position.y,
                                  particle.position.z};
            }
            if (type.emissionMode == 0u) {
                lastEmissionTime = particle.birthTimeMs;
                previousEmitterPosition = particle.position;
            } else if (type.emissionMode == 4u) {
                lastEmissionTime = particle.birthTimeMs;
            }
            const bool generatedSplash =
                    type.emissionMode == 3u && emitter.kind == 3u;
            if (generatedSplash && capturedBirthCheckpoint) {
                // The hook checkpoints GroupEmitOnePart, AFTER four
                // GenerateSplashPart rand calls and its momentum RandReal.
                for (unsigned call = 0; call < 5; ++call)
                    NativeVehicleParticleRandomRetreat(vehicleParticle_.randomState);
            }
            if (generatedSplash) {
                const float azimuth = NativeVehicleParticleSplashAzimuth(
                        emittedThisStep - 1u, type.splashPartCount, randomUnit());
                const float elevation = NativeVehicleParticleSplashElevation(randomSpread(
                        type.splashAngleMean,
                        type.splashAngleSpread));
                const float radius = randomSpread(
                        type.splashRadiusMean,
                        type.splashRadiusSpread);
                const float cosine = std::cos(azimuth);
                const float sine = std::sin(azimuth);
                particle.position += glm::vec3(
                        cosine * radius, 0.0f, sine * radius);
                const float splashSpeed = randomSpread(
                        type.splashSpeedMean,
                        type.splashSpeedSpread);
                particle.velocity = glm::vec3(
                        std::sin(elevation) * cosine,
                        std::cos(elevation),
                        std::sin(elevation) * sine) * splashSpeed;
                const auto momentum = NativeVehicleParticleSplashMomentum(
                        {emitterVelocityWorld.x, emitterVelocityWorld.y,
                         emitterVelocityWorld.z},
                        {particle.velocity.x, particle.velocity.y,
                         particle.velocity.z},
                        type.splashMomentumMinimum,
                        type.splashMomentumMaximum, randomUnit);
                particle.velocity += glm::make_vec3(momentum.data());
            }
            const std::uint32_t randomStateBeforeBirth = vehicleParticle_.randomState;
            initializeBirth(particle,type,source,generatedSplash);
            if (CACHED_GETENV("FOREVERVIEWER_PARTICLE_DIAGNOSTICS") !=
                nullptr) {
                std::fprintf(
                        stderr,
                        "particle birth model=%u type=%u emitter=%u time=%llu "
                        "rng=%08x->%08x position=%.9g,%.9g,%.9g up=%.4f,%.4f,%.4f\n",
                        particle.modelIndex, particle.typeIndex,
                        particle.emitterIndex,
                        static_cast<unsigned long long>(
                                particle.birthTimeMs),
                        randomStateBeforeBirth,
                        vehicleParticle_.randomState, particle.position.x,
                        particle.position.y, particle.position.z,
                        particle.surfaceUp.x, particle.surfaceUp.y, particle.surfaceUp.z);
                std::fprintf(
                        stderr,
                        "particle source transform model=%u type=%u "
                        "emitter=%u value="
                        "%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,"
                        "%.9g,%.9g,%.9g,%.9g,%.9g,%.9g\n",
                        particle.modelIndex, particle.typeIndex,
                        particle.emitterIndex,
                        emitterBasisWorld[0].x,
                        emitterBasisWorld[0].y,
                        emitterBasisWorld[0].z,
                        emitterBasisWorld[1].x,
                        emitterBasisWorld[1].y,
                        emitterBasisWorld[1].z,
                        emitterBasisWorld[2].x,
                        emitterBasisWorld[2].y,
                        emitterBasisWorld[2].z,
                        emitterPosition.x, emitterPosition.y,
                        emitterPosition.z);
                std::fprintf(
                        stderr,
                        "particle slot model=%u type=%u emitter=%u "
                        "birth=%llu lifetime=%g "
                        "surface=%g,%g,%g,%g,%g,%g,%g,%g,%g "
                        "position=%g,%g,%g velocity=%g,%g,%g "
                        "size=%g,%g alpha=%g color=%g,%g,%g "
                        "intensity=%g rotation=%g rotationRate=%g "
                        "friction=%g speed=%g weight=%g\n",
                        particle.modelIndex, particle.typeIndex,
                        particle.emitterIndex,
                        static_cast<unsigned long long>(
                                particle.birthTimeMs),
                        particle.lifetimeSeconds,
                        particle.surfaceRight.x,
                        particle.surfaceRight.y,
                        particle.surfaceRight.z,
                        particle.surfaceUp.x,
                        particle.surfaceUp.y,
                        particle.surfaceUp.z,
                        particle.surfaceForward.x,
                        particle.surfaceForward.y,
                        particle.surfaceForward.z,
                        particle.position.x, particle.position.y,
                        particle.position.z, particle.velocity.x,
                        particle.velocity.y, particle.velocity.z,
                        particle.sizeX, particle.sizeY, particle.alpha,
                        particle.color.r, particle.color.g,
                        particle.color.b, particle.emitterIntensity,
                        particle.rotation, particle.rotationRate,
                        particle.friction, particle.birthSpeed,
                        particle.weight);
            }
            VehicleParticle *previousParticle = nullptr;
            for (VehicleParticle &value : vehicleParticle_.particles) {
                if ((type.multiState ? value.chain.head : value.active) &&
                    value.emitterIndex == particle.emitterIndex &&
                    value.modelIndex == particle.modelIndex &&
                    value.typeIndex == particle.typeIndex &&
                    (previousParticle == nullptr ||
                     value.birthSequence >
                             previousParticle->birthSequence)) {
                    previousParticle = &value;
                }
            }
            if (previousParticle != nullptr) {
                if (type.multiState) NativeVehicleParticleChainAppend(
                        particle.ringSlot, particle.chain,
                        previousParticle->ringSlot, &previousParticle->chain,
                        activationWasPending);
                if (type.multiState && type.renderKind == 3u && type.emissionMode == 1u &&
                    !activationWasPending) {
                    // A deposited link ends at the next SPart, not at
                    // the temporary emitter sample used before birth.
                    const glm::vec3 start = previousParticle->lineStartPosition;
                    const float startV = previousParticle->lineStartTextureV;
                    previousParticle->position = particle.position;
                    previousParticle->lineVector = type.lineSpeedScale != 0.0f
                            ? (start - particle.position) / type.lineSpeedScale
                            : glm::vec3(0.0f);
                    previousParticle->lineEndpointRights[1] =
                            particle.lineEndpointRights[0];
                    previousParticle->lineEndColor = particle.color;
                    previousParticle->lineEndSize = particle.sizeX;
                    previousParticle->trailTextureV =
                            NativeVehicleParticleLineEndTextureV(
                                    startV, glm::distance(start, particle.position),
                                    type.trailTextureScale);
                }
                // A restart suppresses a link, not its deposited point.
                // GroupEmitOnePart still measures texture distance from
                // that point, including the gap before the new strip.
                particle.trailTextureV =
                        (type.multiState ? previousParticle->lineStartTextureV
                                         : previousParticle->trailTextureV) +
                        glm::distance(type.multiState ? previousParticle->lineStartPosition
                                                      : previousParticle->position,
                                      particle.position) *
                                type.trailTextureScale;
            }
            if (type.multiState && previousParticle == nullptr)
                NativeVehicleParticleChainAppend(particle.ringSlot,
                        particle.chain, UINT32_MAX, nullptr, activationWasPending);
            particle.lineStartTextureV = particle.trailTextureV;
            const auto ringSlot = std::find_if(
                    vehicleParticle_.particles.begin(), vehicleParticle_.particles.end(),
                    [&particle](const VehicleParticle &value) {
                        return value.modelIndex == particle.modelIndex &&
                               value.typeIndex == particle.typeIndex &&
                               value.ringSlot == particle.ringSlot;
                    });
            if (ringSlot == vehicleParticle_.particles.end()) {
                vehicleParticle_.particles.push_back(std::move(particle));
            } else {
                *ringSlot = std::move(particle);
            }
        }
        if (type.emissionMode == 4u && !deferDistanceEmission) {
            // Mode 4 retains the last crossing, including its overshoot;
            // an update with no crossing leaves that origin untouched.
            storedPosition = NativeVehicleParticleDistanceNextOrigin(
                    {previousEmitterPosition.x, previousEmitterPosition.y,
                     previousEmitterPosition.z},
                    lastDistanceCrossing, emittedThisStep);
        }
        if (!renderPreparationWasActive) {
            renderPreparationRandomCalls +=
                    NativeVehicleParticleRenderPreparationRandomCallCount(
                            schedule.renderPreparationActive,
                            type.renderKind,
                            type.renderKind == 3u ? birthRandomCalls(type, source) : 0u);
        }
    }
}

if (vehicleParticle_.birthSequence != 0u &&
    vehicleParticle_.timeline.BeginRenderPreparation(geometryTimeMs.value_or(state.timeMs))) {
    if (CACHED_GETENV("FOREVERVIEWER_PARTICLE_DIAGNOSTICS") != nullptr) {
        std::fprintf(
                stderr,
                "particle render preparation time=%llu calls=%u\n",
                static_cast<unsigned long long>(state.timeMs),
                renderPreparationRandomCalls);
    }
    for (std::uint32_t call = 0u;
         call < renderPreparationRandomCalls; ++call) {
        NativeVehicleParticleRandomAdvance(vehicleParticle_.randomState);
    }
    for (const auto &[key, source] : liveSources) {
        const auto &type = scene_->vehicleParticleModels[key[0]].particleTypes[key[1]];
        if (!type.multiState || (type.renderKind != 5u && type.renderKind != 6u && type.renderKind != 7u)) continue;
        for (auto &head : vehicleParticle_.particles) {
            if (!head.chain.head || head.modelIndex != key[0] ||
                head.typeIndex != key[1] || head.emitterIndex != key[2]) continue;
            auto section = std::make_shared<VehicleParticle>();
            section->active = true;
            section->virtualPoint = true;
            section->modelIndex = head.modelIndex; section->typeIndex = head.typeIndex;
            section->emitterIndex = head.emitterIndex;
            section->birthTimeMs = geometryTimeMs.value_or(state.timeMs);
            section->position = source.position;
            if (type.renderKind == 5u) {
                section->sizeX = section->sizeY = 0.0f;
                section->color = glm::vec3(source.intensity);
                section->alpha = 1.0f;
            } else initializeBirth(*section,type,source,false);
            section->trailTextureV = head.trailTextureV +
                    glm::distance(head.lineStartPosition,section->position) * type.trailTextureScale;
            head.virtualSection = std::move(section);
            break;
        }
    }
}

if (ghostTrailActive) {
    std::memcpy(vehicleParticle_.previousGhostTransform.data(),
                glm::value_ptr(ghostTransform),
                sizeof(vehicleParticle_.previousGhostTransform));
    vehicleParticle_.previousGhostTransformValid = true;
}
    return true;
}

}  // namespace foreverviewer
