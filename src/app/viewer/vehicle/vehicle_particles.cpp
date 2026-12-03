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

namespace {

float ParticleEnvelopeValue(
        const sandbox::PhysicsSandboxVehicleParticleEnvelope &envelope,
        float time) {
    const auto &v = envelope.values;
    const float t = std::clamp(time, 0.0f, 1.0f);
    float value = 0.0f;
    if (t < v[4]) {
        value = v[4] > 0.0f ? glm::mix(v[0], v[1], t / v[4]) : v[1];
    } else if (t < v[5]) {
        const float span = v[5] - v[4];
        value = span > 0.0f
                ? glm::mix(v[1], v[2], (t - v[4]) / span) : v[2];
    } else {
        const float span = 1.0f - v[5];
        value = span > 0.0f
                ? glm::mix(v[2], v[3], (t - v[5]) / span) : v[3];
    }
    if (std::fabs(v[7]) > 0.00001f) {
        const float phase = t * glm::two_pi<float>() * v[6];
        value += (envelope.mode != 0u ? std::cos(phase) : std::sin(phase)) *
                v[7];
    }
    return value;
}

glm::vec3 ParticleGradientValue(
        const sandbox::PhysicsSandboxVehicleParticleColorGradient &gradient,
        float time) {
    const auto &v = gradient.values;
    const float t = std::clamp(time, 0.0f, 1.0f);
    const glm::vec3 colors[4]{
            {v[0], v[1], v[2]}, {v[3], v[4], v[5]},
            {v[6], v[7], v[8]}, {v[9], v[10], v[11]}};
    if (t < v[12]) {
        return v[12] > 0.0f
                ? glm::mix(colors[0], colors[1], t / v[12]) : colors[1];
    }
    if (t < v[13]) {
        const float span = v[13] - v[12];
        return span > 0.0f
                ? glm::mix(colors[1], colors[2], (t - v[12]) / span)
                : colors[2];
    }
    const float span = 1.0f - v[13];
    return span > 0.0f
            ? glm::mix(colors[2], colors[3], (t - v[13]) / span)
            : colors[3];
}

bool EqualParticlePath(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) return false;
    for (std::size_t index = 0u; index < left.size(); ++index) {
        const unsigned char a = static_cast<unsigned char>(left[index]);
        const unsigned char b = static_cast<unsigned char>(right[index]);
        if (std::tolower(a) != std::tolower(b)) return false;
    }
    return true;
}

}  // namespace

void Renderer::SetVehicleParticleRandomStateBeforeFirstBirth(
        std::uint32_t state) {
    vehicleParticleInitialRandomState_ = state;
    vehicleParticleRandomState_ = state;
}

void Renderer::SetVehicleParticleRandomStatesBeforeBirth(
        std::vector<VehicleParticleRandomBirthState> states) {
    vehicleParticleRandomStatesBeforeBirth_ = std::move(states);
    if (!vehicleParticleRandomStatesBeforeBirth_.empty()) {
        vehicleParticleInitialRandomState_ =
                vehicleParticleRandomStatesBeforeBirth_.front().state;
        vehicleParticleRandomState_ = vehicleParticleInitialRandomState_;
    }
}

void Renderer::SetVehicleParticleRandomBirthStateOverrides(
        std::vector<std::pair<std::uint64_t, std::uint32_t>> overrides) {
    vehicleParticleRandomBirthStateOverrides_ = std::move(overrides);
}

void Renderer::SetVehicleParticleLightFromMapColors(
        VehicleParticleLightFromMapColors colors) {
    vehicleParticleLightFromMapColors_ = std::move(colors);
    lightFromMapColorsPending_ = false;
    vehicleParticleLightFromMapColorsOverridden_ = true;
}

bool Renderer::BuildVehicleParticleProgram(std::string *error) {
    vehicleParticleProgram_ = BuildGlslProgram(*gpu_, VehicleParticleVertexShader, VehicleParticleFragmentShader,
                                               "vehicle particles", error);
    if (!vehicleParticleProgram_) return false;
    vehicleParticleViewProjectionSlot_ = vehicleParticleProgram_->Uniform("uViewProjection");
    vehicleParticleNativeRasterSlot_ = vehicleParticleProgram_->Uniform("uNativeRaster");
    vehicleParticleAlphaCompareSlot_ = vehicleParticleProgram_->Uniform("uAlphaCompare");
    vehicleParticleAlphaReferenceSlot_ = vehicleParticleProgram_->Uniform("uAlphaReference");
    vehicleParticleStageOpsSlot_ = vehicleParticleProgram_->Uniform("uStageOps");
    vehicleParticleStageResultSlot_ = vehicleParticleProgram_->Uniform("uStageResult");
    vehicleParticleStageGeneratedSlot_ = vehicleParticleProgram_->Uniform("uStageGenerated");
    vehicleParticleStageUvRowsSlot_ = vehicleParticleProgram_->Uniform("uStageUvRows");
    vehicleParticleStageTexturesSlot_ = vehicleParticleProgram_->Uniform("uStageTextures");
    vehicleParticleStageHasTextureSlot_ = vehicleParticleProgram_->Uniform("uStageHasTexture");
    vehicleParticleStageD3dIsotropicLodSlot_ = vehicleParticleProgram_->Uniform("uStageD3dIsotropicLod");
    vehicleParticleStageLodBiasSlot_ = vehicleParticleProgram_->Uniform("uStageLodBias");
    vehicleParticleStageCountSlot_ = vehicleParticleProgram_->Uniform("uStageCount");
    vehicleParticleTextureFactorSlot_ = vehicleParticleProgram_->Uniform("uTextureFactor");
    vehicleParticleInverseViewportSlot_ = vehicleParticleProgram_->Uniform("uInverseViewport");
    vehicleParticleEyePositionSlot_ = vehicleParticleProgram_->Uniform("uEyePosition");
    vehicleParticleCameraBackSlot_ = vehicleParticleProgram_->Uniform("uCameraBack");
    vehicleParticleTextureSlot_ = vehicleParticleProgram_->Uniform("uTexture");
    vehicleParticleHasTextureSlot_ = vehicleParticleProgram_->Uniform("uHasTexture");
    vehicleParticleD3dIsotropicLodSlot_ = vehicleParticleProgram_->Uniform("uD3dIsotropicLod");
    vehicleParticleFixedFogSlot_ = vehicleParticleProgram_->Uniform("uFixedFog");
    vehicleParticleFixedFogEndSlot_ = vehicleParticleProgram_->Uniform("uFixedFogEnd");
    vehicleParticleFogColorSlot_ = vehicleParticleProgram_->Uniform("uFogColor");
    vk::SamplerDesc clamp;
    clamp.addressU = clamp.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    clamp.border = {0.0f, 0.0f, 0.0f, 0.0f};
    clamp.minFilter = clamp.magFilter = VK_FILTER_LINEAR;
    clamp.mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    vehicleParticleClampSampler_ = clamp;
    vk::SamplerDesc line = clamp;
    line.addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    vehicleParticleLineSampler_ = line;
    // Particle vertices stream from the frame ring (binding 0, see
    // DrawVehicleParticles).
    vk::VertexInputState &input = vehicleParticleVertexInput_;
    input.Clear();
    constexpr std::uint32_t stride = 16u * sizeof(float);
    input.Binding(0u, VK_NULL_HANDLE, 0u, stride);
    input.Attribute(0u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 0u);
    input.Attribute(1u, 0u, VK_FORMAT_R32G32_SFLOAT, 3u * sizeof(float));
    input.Attribute(2u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, 5u * sizeof(float));
    input.Attribute(3u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 9u * sizeof(float));
    input.Attribute(4u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 12u * sizeof(float));
    input.Attribute(5u, 0u, VK_FORMAT_R32_SFLOAT, 15u * sizeof(float));
    return true;
}

void Renderer::ObserveParticlePresentationState(
        const sandbox::PhysicsSandboxStateView &state,
        const sandbox::PhysicsSandboxStateView *emitterState,
        bool deferDistanceReactivation,
        std::size_t preparedDrawCount,
        std::optional<std::uint64_t> geometryTimeMs) {
    // Queue the presentation until Draw has rebuilt both LightFromMap records
    // for its live and cached emitter poses. This remains necessary after the
    // first frame: discarded native-equivalent paints can otherwise publish
    // their own target record into the next particle simulation.
    auto waterState = state;
    ApplyWaterPresentation(waterState);
    auto waterEmitter = emitterState != nullptr ? *emitterState : state;
    waterEmitter.car.continuousWaterSplashActive = waterState.car.continuousWaterSplashActive;
    waterEmitter.car.continuousWaterSplashPosition = waterState.car.continuousWaterSplashPosition;
    waterEmitter.car.continuousWaterSplashVelocity = waterState.car.continuousWaterSplashVelocity;
    waterEmitter.car.waterSplashVisualIntensity = waterState.car.waterSplashVisualIntensity;
    waterEmitter.car.waterSplashEventPosition = waterState.car.waterSplashEventPosition;
    waterEmitter.car.waterSplashEventPositionValid = waterState.car.waterSplashEventPositionValid;
    vehicleWaterPresentation_.PublishCorpus(state);
    QueueVehicleParticlePresentation(
            waterState, waterEmitter,
            &deferredVehicleParticlePresentations_,
            &deferredVehicleParticleEmitterPresentations_,
            preparedDrawCount,
            &deferredVehicleParticlePreparedDrawCount_);
    deferredVehicleParticleDistanceReactivationDeferrals_.push_back(
            deferDistanceReactivation);
    deferredVehicleParticleGeometryTimes_.push_back(geometryTimeMs.value_or(state.timeMs));
}

void Renderer::ResetVehicleParticleSimulation() {
    vehicleParticlePreparedDrawCount_ = 0u;
    vehicleParticlePublishedCachedEmitterLightFromMapColors_.reset();
    vehicleParticlePriorPreparedParticles_.clear();
    vehicleParticlePriorPreparedPresentationTimeMs_.reset();
    vehicleParticles_.clear();
    for (auto &accumulators : vehicleParticleEmissionAccumulators_) {
        std::fill(accumulators.begin(), accumulators.end(), 0.0f);
    }
    for (auto &positions : vehicleParticleEmitterLastPositions_) {
        std::fill(positions.begin(), positions.end(),
                  std::array<float, 3u>{});
    }
    for (auto &states : vehicleParticleEmitterScheduleStates_) {
        std::fill(states.begin(), states.end(),
                  NativeVehicleParticleEmitterScheduleState{});
    }
    for (auto &times : vehicleParticleEmitterLastEmissionTimes_) {
        std::fill(times.begin(), times.end(),
                  NativeVehicleParticleInitialEmissionTime);
    }
    for (auto &modelSlots : vehicleParticleGroupNextSlots_) {
        std::fill(modelSlots.begin(), modelSlots.end(), 0u);
    }
    std::fill(vehicleParticleGroupBirthSequences_.begin(),
              vehicleParticleGroupBirthSequences_.end(), 0u);
    std::fill(vehicleParticleEmitterBirthSequences_.begin(),
              vehicleParticleEmitterBirthSequences_.end(), 0u);
    vehicleParticlePreviousGhostTransformValid_ = false;
    vehicleParticleWaterSplashEventInitialized_ = false;
    vehicleParticleRandomState_ = vehicleParticleInitialRandomState_;
    vehicleParticleBirthSequence_ = 0u;
    deferredVehicleParticlePresentations_.clear();
    deferredVehicleParticleEmitterPresentations_.clear();
    deferredVehicleParticleDistanceReactivationDeferrals_.clear();
    deferredVehicleParticleGeometryTimes_.clear();
    deferredVehicleParticlePreparedDrawCount_ = 0u;
}

void Renderer::DrawVehicleParticles(
        const sandbox::PhysicsSandboxStateView &state,
        const float *viewProjectionData, const float *cameraRightData,
        const float *cameraUpData, const float *cameraPositionData,
        const sandbox::PhysicsSandboxStateView *emitterState,
        VehicleParticleRenderPass renderPass,
        bool simulationAlreadyPrepared, bool fixedFog,
        const float *fogColor, bool deferDistanceReactivation,
        std::optional<std::uint64_t> geometryTimeMs) {
    ResolveLightFromMapColors();
    if (!scene_ || scene_->vehicleParticleEmitters.empty() ||
        scene_->vehicleParticleModels.empty()) {
        return;
    }
    const bool simulationPrepared = simulationAlreadyPrepared ||
            (explicitParticlePresentationHistory_ &&
             renderPass != VehicleParticleRenderPass::All) ||
            ConsumeVehicleParticlePreparedDraw(
                    &vehicleParticlePreparedDrawCount_) ||
            vehicleParticleTimeline_.HasPresentationAt(state.timeMs);
    const auto &cachedEmitterState =
            emitterState != nullptr ? *emitterState : state;
    if (!simulationPrepared) {
        const std::uint64_t priorPresentationTimeMs =
                vehicleParticleTimeline_.PresentationTimeMs(state.timeMs);
        if (!vehicleParticleTimeline_.BeginPresentation(state.timeMs)) {
            ResetVehicleParticleSimulation();
            return;
        }
        vehicleParticleTimeline_.MarkPresented();
        vehicleParticlePriorPreparedParticles_ = vehicleParticles_;
        vehicleParticlePriorPreparedPresentationTimeMs_ =
                priorPresentationTimeMs;
    for (VehicleParticle &particle : vehicleParticles_) {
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
        return NativeVehicleParticleRandomUnit(vehicleParticleRandomState_);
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
    std::map<std::array<std::uint32_t,3>,VehicleParticle::Source> liveSources;
    for (auto &particle : vehicleParticles_) particle.virtualSection.reset();
    const auto particleCarBasis = [](const auto &car) {
        const auto r = VehicleParticleCorpusTransform(car).rotation;
        return glm::mat3(glm::vec3(r.basisX.x, r.basisX.y, r.basisX.z),
                         glm::vec3(r.basisY.x, r.basisY.y, r.basisY.z),
                         glm::vec3(r.basisZ.x, r.basisZ.y, r.basisZ.z));
    };
    const glm::mat3 carBasis = particleCarBasis(state.car);
    const glm::mat3 cachedEmitterCarBasis = particleCarBasis(cachedEmitterState.car);
    bool ghostTrailActive = state.racePresentationTimeMs >= 0 &&
            ghostTrajectoryStepMs_ != 0u &&
            !ghostTrajectoryPositions_.empty() &&
            ghostTrajectoryRotations_.size() ==
                    ghostTrajectoryPositions_.size();
    glm::mat4 ghostTransform(1.0f);
    glm::mat3 ghostBasis(1.0f);
    if (ghostTrailActive) {
        const float sample = static_cast<float>(state.timeMs) /
                static_cast<float>(ghostTrajectoryStepMs_);
        const std::size_t first = std::min<std::size_t>(
                static_cast<std::size_t>(sample),
                ghostTrajectoryPositions_.size() - 1u);
        const std::size_t second = std::min(
                first + 1u, ghostTrajectoryPositions_.size() - 1u);
        const float blend = std::clamp(
                sample - static_cast<float>(first), 0.0f, 1.0f);
        const auto &firstPosition = ghostTrajectoryPositions_[first];
        const auto &secondPosition = ghostTrajectoryPositions_[second];
        const glm::vec3 position = glm::mix(
                glm::vec3(firstPosition[0], firstPosition[1],
                          firstPosition[2]),
                glm::vec3(secondPosition[0], secondPosition[1],
                          secondPosition[2]),
                blend);
        const auto &firstRotation = ghostTrajectoryRotations_[first];
        const auto &secondRotation = ghostTrajectoryRotations_[second];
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
    const glm::mat4 previousGhostTransform =
            vehicleParticlePreviousGhostTransformValid_
            ? glm::make_mat4(
                      vehicleParticlePreviousGhostTransform_.data())
            : ghostTransform;
    const bool waterSplashEvent =
            vehicleParticleWaterSplashEventInitialized_ &&
            state.car.waterSplashEventCounter !=
                    vehicleParticleWaterSplashEventCounter_;
    vehicleParticleWaterSplashEventCounter_ =
            state.car.waterSplashEventCounter;
    vehicleParticleWaterSplashEventInitialized_ = true;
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
    if (vehicleParticleEmissionAccumulators_.size() !=
        scene_->vehicleParticleEmitters.size()) {
        vehicleParticleEmissionAccumulators_.assign(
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
                    light.lodLevel == activeVehicleVisualIndex_ &&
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
        if (!NativeVehicleParticleEmitterIsActive(gate)) {
            std::fill(vehicleParticleEmissionAccumulators_[emitterIndex].begin(),
                      vehicleParticleEmissionAccumulators_[emitterIndex].end(),
                      0.0f);
            auto &schedules =
                    vehicleParticleEmitterScheduleStates_[emitterIndex];
            for (std::size_t typeIndex = 0u;
                 typeIndex < schedules.size(); ++typeIndex) {
                auto &schedule = schedules[typeIndex];
                if (!schedule.Deactivate()) continue;
                // Active&MinDist drops only its live successor on the
                // deactivation edge; deposited segments remain active.
                VehicleParticle *lineHead = nullptr;
                for (VehicleParticle &particle : vehicleParticles_) {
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
                vehicleParticleQuality_, emitter.particleModelPaths.size() - 1u);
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
                vehicleParticleEmissionAccumulators_[emitterIndex];
        if (emissionAccumulators.size() != modelIt->particleTypes.size()) {
            emissionAccumulators.assign(modelIt->particleTypes.size(), 0.0f);
            vehicleParticleEmitterLastPositions_[emitterIndex].assign(
                    modelIt->particleTypes.size(), {});
            vehicleParticleEmitterLastEmissionTimes_[emitterIndex].assign(
                    modelIt->particleTypes.size(),
                    NativeVehicleParticleInitialEmissionTime);
            vehicleParticleEmitterScheduleStates_[emitterIndex].assign(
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
                            vehicleParticleLightFromMapColors_,
                            vehicleParticleCachedEmitterLightFromMapColors_);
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
            emitterColor = vehicleNightLightsEnabled_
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
                    vehicleParticleEmitterLastPositions_[emitterIndex][typeIndex];
            auto &schedule =
                    vehicleParticleEmitterScheduleStates_[emitterIndex]
                                                         [typeIndex];
            const bool renderPreparationWasActive =
                    schedule.renderPreparationActive;
            renderPreparationRandomCalls +=
                    NativeVehicleParticleRenderPreparationRandomCallCount(
                            renderPreparationWasActive, type.renderKind);
            const bool positionWasValid = schedule.positionValid;
            const bool activationWasPending = schedule.activationPending;
            const bool deferDistanceEmission = type.emissionMode == 4u &&
                    schedule.DeferDistanceReactivation(
                            deferDistanceReactivation);
            auto &lastEmissionTime =
                    vehicleParticleEmitterLastEmissionTimes_[emitterIndex]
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
                for (VehicleParticle &value : vehicleParticles_) {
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
                        vehicleParticleGroupNextSlots_[modelIndex][typeIndex],
                        type.maximumParticleCount);
                particle.birthSequence = vehicleParticleBirthSequence_++;
                const std::uint64_t groupBirthSequence =
                        vehicleParticleGroupBirthSequences_[modelIndex];
                const std::uint64_t emitterBirthSequence =
                        vehicleParticleEmitterBirthSequences_[emitterIndex]++;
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
                        vehicleParticleRandomState_,
                        vehicleParticleRandomStatesBeforeBirth_,
                        vehicleParticleRandomBirthStateOverrides_,
                        particle.birthSequence, particle.modelIndex,
                        groupBirthSequence, groupEmitterIndex,
                        emitterBirthSequence, &capturedBirthCheckpoint);
                if (!usedEmitterBirthState) {
                    ++vehicleParticleGroupBirthSequences_[modelIndex];
                }
                const auto replacedRingSlot = std::find_if(
                        vehicleParticles_.begin(), vehicleParticles_.end(),
                        [&particle](const VehicleParticle &value) {
                            return value.modelIndex == particle.modelIndex &&
                                   value.typeIndex == particle.typeIndex &&
                                   value.ringSlot == particle.ringSlot;
                        });
                if (replacedRingSlot != vehicleParticles_.end()) {
                    if (type.multiState) {
                        NativeVehicleParticleChainReplace(particle.ringSlot,
                                replacedRingSlot->chain, [&](std::uint32_t slot)
                                        -> NativeVehicleParticleChainLink * {
                            for (auto &value : vehicleParticles_)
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
                        NativeVehicleParticleRandomRetreat(vehicleParticleRandomState_);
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
                const std::uint32_t randomStateBeforeBirth = vehicleParticleRandomState_;
                initializeBirth(particle,type,source,generatedSplash);
                if (CACHED_GETENV("FOREVERVIEWER_PARTICLE_DIAGNOSTICS") !=
                    nullptr) {
                    std::fprintf(
                            stderr,
                            "particle birth model=%u type=%u emitter=%u time=%llu "
                            "rng=%08x->%08x\n",
                            particle.modelIndex, particle.typeIndex,
                            particle.emitterIndex,
                            static_cast<unsigned long long>(
                                    particle.birthTimeMs),
                            randomStateBeforeBirth,
                            vehicleParticleRandomState_);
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
                for (VehicleParticle &value : vehicleParticles_) {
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
                        vehicleParticles_.begin(), vehicleParticles_.end(),
                        [&particle](const VehicleParticle &value) {
                            return value.modelIndex == particle.modelIndex &&
                                   value.typeIndex == particle.typeIndex &&
                                   value.ringSlot == particle.ringSlot;
                        });
                if (ringSlot == vehicleParticles_.end()) {
                    vehicleParticles_.push_back(std::move(particle));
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
                                type.renderKind);
            }
        }
    }

    if (vehicleParticleBirthSequence_ != 0u &&
        vehicleParticleTimeline_.BeginRenderPreparation(geometryTimeMs.value_or(state.timeMs))) {
        if (CACHED_GETENV("FOREVERVIEWER_PARTICLE_DIAGNOSTICS") != nullptr) {
            std::fprintf(
                    stderr,
                    "particle render preparation time=%llu calls=%u\n",
                    static_cast<unsigned long long>(state.timeMs),
                    renderPreparationRandomCalls);
        }
        for (std::uint32_t call = 0u;
             call < renderPreparationRandomCalls; ++call) {
            NativeVehicleParticleRandomAdvance(vehicleParticleRandomState_);
        }
        for (const auto &[key, source] : liveSources) {
            const auto &type = scene_->vehicleParticleModels[key[0]].particleTypes[key[1]];
            if (!type.multiState || (type.renderKind != 5u && type.renderKind != 6u && type.renderKind != 7u)) continue;
            for (auto &head : vehicleParticles_) {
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
        std::memcpy(vehicleParticlePreviousGhostTransform_.data(),
                    glm::value_ptr(ghostTransform),
                    sizeof(vehicleParticlePreviousGhostTransform_));
        vehicleParticlePreviousGhostTransformValid_ = true;
    }
    }

    const bool beforeDirectionalReceiver =
            renderPass == VehicleParticleRenderPass::BeforeDirectionalReceiver;
    const bool hasPriorPreparation =
            vehicleParticlePriorPreparedPresentationTimeMs_.has_value();
    const auto &renderParticles = NativeVehicleParticleDrawState(
            beforeDirectionalReceiver, hasPriorPreparation,
            vehicleParticlePriorPreparedParticles_, vehicleParticles_);
    const std::uint64_t currentPresentationTimeMs =
            vehicleParticleTimeline_.RenderPreparationTimeMs(state.timeMs);
    const std::uint64_t priorPreparedPresentationTimeMs =
            vehicleParticlePriorPreparedPresentationTimeMs_.value_or(
                    currentPresentationTimeMs);
    const std::uint64_t renderPresentationTimeMs =
            NativeVehicleParticleDrawState(
                    beforeDirectionalReceiver, hasPriorPreparation,
                    priorPreparedPresentationTimeMs,
                    currentPresentationTimeMs);
    if (viewProjectionData != nullptr &&
        CACHED_GETENV("FOREVERVIEWER_PARTICLE_DIAGNOSTICS") != nullptr) {
        const std::size_t activeParticleCount = static_cast<std::size_t>(
                std::count_if(
                        renderParticles.begin(), renderParticles.end(),
                        [](const VehicleParticle &particle) {
                            return particle.active;
                        }));
        std::fprintf(stderr, "particle render active=%zu time=%llu\n",
                     activeParticleCount,
                     static_cast<unsigned long long>(state.timeMs));
        std::unordered_map<std::uint32_t, std::size_t> kindCounts;
        for (const VehicleParticle &particle : renderParticles) {
            if (!particle.active) continue;
            if (particle.modelIndex < scene_->vehicleParticleModels.size() &&
                particle.typeIndex < scene_->vehicleParticleModels[
                        particle.modelIndex].particleTypes.size()) {
                ++kindCounts[scene_->vehicleParticleModels[
                        particle.modelIndex].particleTypes[
                                particle.typeIndex].renderKind];
            }
        }
        for (const auto &entry : kindCounts) {
            std::fprintf(stderr, "particle render kind[%u]=%zu\n",
                         entry.first, entry.second);
        }
        for (const VehicleParticle &particle : renderParticles) {
            if (!particle.active) continue;
            const auto &type = scene_->vehicleParticleModels[
                    particle.modelIndex].particleTypes[particle.typeIndex];
            if (type.renderKind == 0u) {
                std::fprintf(stderr,
                             "particle sprite sample birth=%llu "
                             "position=%g,%g,%g velocity=%g,%g,%g "
                             "size=%g,%g alpha=%g material=%u texture=%d\n",
                             static_cast<unsigned long long>(
                                     particle.birthTimeMs),
                             particle.position.x, particle.position.y,
                             particle.position.z, particle.velocity.x,
                             particle.velocity.y, particle.velocity.z,
                             particle.sizeX, particle.sizeY, particle.alpha,
                             type.materialIndex,
                             type.materialIndex <
                                             materialTextureIndices_.size()
                                     ? materialTextureIndices_[
                                               type.materialIndex] : -1);
                break;
            }
        }
        for (std::size_t wheelIndex = 0u;
             wheelIndex < state.car.wheelVisuals.size(); ++wheelIndex) {
            const auto &wheel = state.car.wheelVisuals[wheelIndex];
            std::fprintf(stderr,
                         "particle wheel[%zu] contact=%u surface=%u "
                         "material=%u sliding=%u position=%g,%g,%g\n",
                         wheelIndex,
                         state.car.wheelContact[wheelIndex] ? 1u : 0u,
                         state.car.wheelHasSurface[wheelIndex] ? 1u : 0u,
                         wheel.contactMaterialId,
                         wheel.sliding ? 1u : 0u,
                         wheel.groundContactPosition.x,
                         wheel.groundContactPosition.y,
                         wheel.groundContactPosition.z);
        }
        for (std::size_t emitterIndex = 0u;
             emitterIndex < scene_->vehicleParticleEmitters.size(); ++emitterIndex) {
            const VehicleParticle *head = nullptr;
            for (const auto &particle : renderParticles) {
                if (!particle.active || particle.emitterIndex != emitterIndex)
                    continue;
                const auto &type = scene_->vehicleParticleModels[
                        particle.modelIndex].particleTypes[particle.typeIndex];
                if (type.multiState && type.renderKind == 3u &&
                    (head == nullptr || particle.birthSequence > head->birthSequence))
                    head = &particle;
            }
            if (head != nullptr) {
                std::fprintf(stderr,
                             "particle line head emitter=%zu time=%llu prepared=%llu "
                             "birth=%llu start=%.9g,%.9g,%.9g end=%.9g,%.9g,%.9g\n",
                             emitterIndex, static_cast<unsigned long long>(state.timeMs),
                             static_cast<unsigned long long>(renderPresentationTimeMs),
                             static_cast<unsigned long long>(head->birthTimeMs),
                             head->lineStartPosition.x, head->lineStartPosition.y,
                             head->lineStartPosition.z, head->position.x,
                             head->position.y, head->position.z);
            }
        }
    }
    if (viewProjectionData == nullptr || cameraRightData == nullptr ||
        cameraUpData == nullptr || cameraPositionData == nullptr ||
        std::none_of(
                renderParticles.begin(), renderParticles.end(),
                [](const VehicleParticle &particle) {
                    return particle.active;
                })) return;
    struct ParticleVertex {
        glm::vec3 position;
        glm::vec2 uv;
        glm::vec4 color;
        glm::vec3 normal{};
        glm::vec3 tangent{};
        float lightTrail = 0.0f;
    };
    const std::size_t untexturedWaterBatch = scene_->materials.size();
    // Paint passes are sequential on the builder. Reuse capacity, rebuilding
    // all particle pointers and draw state for every paint.
    static thread_local std::vector<std::vector<ParticleVertex>> batches;
    static thread_local std::vector<VehicleParticleTextureAddress> textureAddresses;
    if (CACHED_GETENV("FOREVERVIEWER_NO_PARTICLE_SCRATCH")) {
        decltype(batches){}.swap(batches);
        decltype(textureAddresses){}.swap(textureAddresses);
    }
    batches.resize(scene_->materials.size() + 1u);
    for (auto &batch : batches) batch.clear();
    textureAddresses.assign(batches.size(), {});
    struct RingTrailState {
        std::vector<glm::vec3> points;
        std::vector<glm::vec3> normals;
        glm::vec3 center{};
        glm::vec4 color{};
        float textureV = 0.0f;
        std::uint32_t pointCount = 0u;
        glm::vec3 tangent{};
    };
    struct WaterTrailState {
        std::array<glm::vec3, 4u> points{};
        glm::vec3 birthPosition{};
        glm::vec4 color{};
        float textureV = 0.0f;
    };
    std::unordered_map<std::uint64_t, RingTrailState> ringTrailStates;
    std::unordered_map<std::uint64_t, WaterTrailState> waterTrailStates;
    const glm::vec3 cameraRight = glm::make_vec3(cameraRightData);
    const glm::vec3 cameraUp = glm::make_vec3(cameraUpData);
    static thread_local std::vector<const VehicleParticle *> orderedParticles;
    static thread_local std::vector<const VehicleParticle *> group;
    static thread_local std::vector<float> keys;
    if (CACHED_GETENV("FOREVERVIEWER_NO_PARTICLE_SCRATCH")) {
        decltype(orderedParticles){}.swap(orderedParticles);
        decltype(group){}.swap(group);
        decltype(keys){}.swap(keys);
    }
    orderedParticles.clear();
    static thread_local std::vector<std::size_t> typeOffsets;
    static thread_local std::vector<std::vector<const VehicleParticle *>> typedParticles;
    static thread_local std::vector<const VehicleParticle *> mixedParticles;
    const bool groupParticles = CACHED_GETENV("FOREVERVIEWER_NO_PARTICLE_GROUPS") == nullptr;
    typeOffsets.assign(scene_->vehicleParticleModels.size() + 1u, 0u);
    for (std::size_t model = 0; model < scene_->vehicleParticleModels.size(); ++model)
        typeOffsets[model + 1u] = typeOffsets[model] + scene_->vehicleParticleModels[model].particleTypes.size();
    typedParticles.resize(typeOffsets.back());
    for (auto &particles : typedParticles) particles.clear();
    mixedParticles.clear();
    // Stable model/type buckets replace a full mixed-vector scan for every
    // type and paint, retaining inactive chain links and first-match order.
    for (const auto &particle : renderParticles) {
        if (!groupParticles) { mixedParticles.push_back(&particle); continue; }
        if (particle.modelIndex >= scene_->vehicleParticleModels.size() ||
                particle.typeIndex >= scene_->vehicleParticleModels[particle.modelIndex].particleTypes.size()) continue;
        typedParticles[typeOffsets[particle.modelIndex] + particle.typeIndex].push_back(&particle);
    }
    const glm::vec3 sortBack = -glm::normalize(glm::cross(cameraRight, cameraUp));
    const glm::vec3 sortEye = glm::make_vec3(cameraPositionData);
    for (std::size_t modelIndex = 0; modelIndex < scene_->vehicleParticleModels.size(); ++modelIndex) {
        const auto &model = scene_->vehicleParticleModels[modelIndex];
        for (std::size_t typeIndex = 0; typeIndex < model.particleTypes.size(); ++typeIndex) {
            const auto &type = model.particleTypes[typeIndex];
            const auto &particles = groupParticles ? typedParticles[typeOffsets[modelIndex] + typeIndex] : mixedParticles;
            const bool beforeReceiver = NativeVehicleParticleBeforeDirectionalReceiver(type.renderKind);
            // Sprite sorting carries tie order between paints; only chains
            // can be rejected before ordering without touching that history.
            if (type.multiState && !CACHED_GETENV("FOREVERVIEWER_NO_PARTICLE_PASS_FILTER") &&
                    ((renderPass == VehicleParticleRenderPass::StandardOnly && type.renderKind != 0u) ||
                     (renderPass == VehicleParticleRenderPass::AfterDirectionalReceiverWithoutStandard &&
                             (beforeReceiver || type.renderKind == 0u)) ||
                     (renderPass == VehicleParticleRenderPass::BeforeDirectionalReceiver && !beforeReceiver) ||
                     (renderPass == VehicleParticleRenderPass::AfterDirectionalReceiver && beforeReceiver))) continue;
            if (type.multiState) {
                const NativeVehicleParticleSlotLookup<VehicleParticle> slots(
                        particles, modelIndex, typeIndex, type.maximumParticleCount);
                const auto findSlot = [&](std::uint32_t slot) { return slots.Find(slot); };
                for (const auto *headPointer : particles) {
                    const auto &head = *headPointer;
                    if (head.modelIndex != modelIndex || head.typeIndex != typeIndex || !head.chain.head) continue;
                    const auto order = NativeVehicleParticleChainOrder(head.ringSlot,
                            [&](std::uint32_t slot) -> const NativeVehicleParticleChainLink * {
                                const auto *value = findSlot(slot);
                                return value ? &value->chain : nullptr;
                            }, [&](std::uint32_t slot) {
                                const auto *value = findSlot(slot);
                                return value && value->active && value->emitterIndex == head.emitterIndex;
                            }, type.maximumParticleCount);
                    if (CACHED_GETENV("FOREVERVIEWER_PARTICLE_DIAGNOSTICS"))
                        std::fprintf(stderr,"particle chain model=%zu type=%zu emitter=%u head=%u sections=%zu break=%d time=%llu\n",
                                modelIndex,typeIndex,head.emitterIndex,head.ringSlot,order.size(),head.chain.broken,
                                static_cast<unsigned long long>(state.timeMs));
                    if (!order.empty() && head.virtualSection)
                        orderedParticles.push_back(head.virtualSection.get());
                    for (auto slot : order) orderedParticles.push_back(findSlot(slot));
                }
            } else {
                group.clear();
                keys.clear();
                for (const auto *valuePointer : particles) {
                    const auto &value = *valuePointer;
                    if (value.modelIndex != modelIndex || value.typeIndex != typeIndex || !value.active) continue;
                    group.push_back(&value);
                    const float age = static_cast<float>(renderPresentationTimeMs - value.birthTimeMs) * 0.001f;
                    const auto position = NativeVehicleParticleDampedPosition(
                            {value.position.x, value.position.y, value.position.z},
                            {value.velocity.x, value.velocity.y, value.velocity.z},
                            age, value.weight, value.friction);
                    keys.push_back(glm::dot(glm::make_vec3(position.data()) - sortEye, sortBack));
                }
                for (auto index : NativeVehicleParticleSpriteOrder(keys, type.sortSprites,
                        &vehicleParticleSpriteSortOrder_))
                    orderedParticles.push_back(group[index]);
            }
        }
    }
    for (const VehicleParticle *particlePointer : orderedParticles) {
        const VehicleParticle &particle = *particlePointer;
        if (!particle.active) continue;
        if (particle.modelIndex >= scene_->vehicleParticleModels.size())
            continue;
        const auto &model = scene_->vehicleParticleModels[particle.modelIndex];
        if (particle.typeIndex >= model.particleTypes.size()) continue;
        const auto &type = model.particleTypes[particle.typeIndex];
        if (!particle.lineLinkVisible && type.renderKind == 3u) continue;
        const bool beforeReceiver =
                NativeVehicleParticleBeforeDirectionalReceiver(
                        type.renderKind);
        if (renderPass == VehicleParticleRenderPass::StandardOnly &&
            type.renderKind != 0u) continue;
        if (renderPass == VehicleParticleRenderPass::
                                  AfterDirectionalReceiverWithoutStandard &&
            (beforeReceiver || type.renderKind == 0u)) continue;
        if ((renderPass ==
                     VehicleParticleRenderPass::BeforeDirectionalReceiver &&
             !beforeReceiver) ||
            (renderPass ==
                     VehicleParticleRenderPass::AfterDirectionalReceiver &&
             beforeReceiver)) continue;
        const bool lightTrail = type.multiState && type.renderKind == 6u;
        const bool generatedWater = type.renderKind == 5u &&
                type.materialIndex >= scene_->materials.size();
        if (type.materialIndex >= scene_->materials.size() &&
            !generatedWater) continue;
        const std::uint64_t particlePresentationTimeMs =
                renderPresentationTimeMs;
        const float ageSeconds = static_cast<float>(
                particlePresentationTimeMs - particle.birthTimeMs) * 0.001f;
        const float life = NativeVehicleParticleLife(
                particlePresentationTimeMs, particle.birthTimeMs,
                particle.lifetimeSeconds);
        glm::vec3 center = particle.position;
        const glm::vec3 gravity(0.0f, particle.weight, 0.0f);
        glm::vec3 currentVelocity{};
        if (particle.friction <= 1.0e-5f) {
            center += particle.velocity * ageSeconds +
                    gravity * (0.5f * ageSeconds * ageSeconds);
            currentVelocity = particle.velocity + gravity * ageSeconds;
        } else {
            const auto evaluatedPosition =
                    NativeVehicleParticleDampedPosition(
                            {particle.position.x, particle.position.y,
                             particle.position.z},
                            {particle.velocity.x, particle.velocity.y,
                             particle.velocity.z},
                            ageSeconds, particle.weight, particle.friction);
            center = {evaluatedPosition[0], evaluatedPosition[1],
                      evaluatedPosition[2]};
            const float inverseFriction = 1.0f / particle.friction;
            const float decay = std::exp(-particle.friction * ageSeconds);
            currentVelocity =
                    (particle.velocity - gravity * inverseFriction) * decay +
                    gravity * inverseFriction;
        }
        const float envelopeIntensity = ParticleEnvelopeValue(
                type.intensityEnvelope, particle.emitterIntensity);
        const float sizeX = particle.sizeX * ParticleEnvelopeValue(
                type.separateSizeEnvelopeY
                        ? type.sizeEnvelopeY : type.sizeEnvelopeX, life) *
                (type.sizeUsesEmitterIntensity ? envelopeIntensity : 1.0f);
        const float sizeY = particle.sizeY * ParticleEnvelopeValue(
                type.sizeEnvelopeX, life) *
                (type.sizeUsesEmitterIntensity ? envelopeIntensity : 1.0f);
        glm::vec3 color = type.colorMode == 1u
                ? ParticleGradientValue(type.colorGradient, life) *
                        particle.color
                : particle.color;
        if (type.colorUsesEmitterIntensity) color *= envelopeIntensity;
        float alpha = particle.alpha * ParticleEnvelopeValue(
                type.alphaEnvelope, life);
        if (type.alphaUsesEmitterIntensity) alpha *= envelopeIntensity;
        alpha = std::clamp(alpha, 0.0f, 1.0f);
        if (type.premultiplyAlpha) color *= alpha;
        if (particle.virtualPoint && type.renderKind == 5u) {
            color = particle.color;
            alpha = 1.0f;
        }
        const float angle = type.renderKind == 0u && type.atlasMode != 0u
                ? 0.0f : NativeVehicleParticleSpriteRotation(
                        type.renderKind, particle.rotation +
                                particle.rotationRate * ageSeconds);
        const float cosine = std::cos(angle);
        const float sine = std::sin(angle);
        glm::vec3 right = cameraRight;
        glm::vec3 up = cameraUp;
        if (type.renderKind == 3u || type.renderKind == 7u) {
            right = glm::normalize(glm::vec3(
                    particle.surfaceRight.x, 0.0f,
                    particle.surfaceRight.z));
            up = glm::normalize(glm::vec3(
                    particle.surfaceForward.x, 0.0f,
                    particle.surfaceForward.z));
        }
        const glm::vec3 rotatedRight = right * cosine + up * sine;
        const glm::vec3 rotatedUp = up * cosine - right * sine;
        const glm::vec3 x = rotatedRight * (0.5f * sizeX);
        const glm::vec3 y = rotatedUp * (0.5f * sizeY);
        const glm::vec4 rgba(color, alpha);
        const std::size_t batchIndex = generatedWater
                ? untexturedWaterBatch : type.materialIndex;
        auto &vertices = batches[batchIndex];
        const auto address = NativeVehicleParticleTextureAddress(
                type.renderKind);
        textureAddresses[batchIndex].clampU =
                textureAddresses[batchIndex].clampU || address.clampU;
        textureAddresses[batchIndex].clampV =
                textureAddresses[batchIndex].clampV || address.clampV;
        textureAddresses[batchIndex].d3dIsotropicLod =
                textureAddresses[batchIndex].d3dIsotropicLod ||
                address.d3dIsotropicLod;
        if (type.renderKind == 5u) {
            // The multistate wake evaluates size/color, but deposits its
            // cross-sections at the stored birth positions (00565bf0 TMUF).
            if (type.multiState) center = particle.position;
            const std::uint64_t trailKey =
                    (static_cast<std::uint64_t>(particle.emitterIndex) << 32u) |
                    (static_cast<std::uint64_t>(particle.modelIndex) << 16u) |
                    particle.typeIndex;
            glm::vec3 crossAxis = particle.surfaceRight;
            if (glm::dot(crossAxis, crossAxis) <= 1.0e-10f) {
                crossAxis = cameraRight;
            } else {
                crossAxis = glm::normalize(crossAxis);
            }
            WaterTrailState current;
            const float width =
                    (2.0f - particle.emitterIntensity) * sizeX;
            const float outerLift = std::max(
                    particle.birthSpeed * life -
                            life * (particle.weight * 0.5f * life),
                    0.0f);
            current.points = {
                    center - crossAxis * width +
                            glm::vec3(0.0f, outerLift, 0.0f),
                    center - crossAxis * (0.5f * width),
                    center + crossAxis * (0.5f * width),
                    center + crossAxis * width +
                            glm::vec3(0.0f, outerLift, 0.0f)};
            current.color = rgba;
            current.birthPosition = particle.position;
            current.textureV = particle.trailTextureV;
            const auto previous = waterTrailStates.find(trailKey);
            if (previous != waterTrailStates.end()) {
                for (std::uint32_t strip = 0u; strip < 3u; ++strip) {
                    const glm::vec3 corners[4]{
                            previous->second.points[strip],
                            previous->second.points[strip + 1u],
                            current.points[strip + 1u],
                            current.points[strip]};
                    const glm::vec2 uvs[4]{
                            {static_cast<float>(strip) / 3.0f,
                             previous->second.textureV},
                            {static_cast<float>(strip + 1u) / 3.0f,
                             previous->second.textureV},
                            {static_cast<float>(strip + 1u) / 3.0f,
                             particle.trailTextureV},
                            {static_cast<float>(strip) / 3.0f,
                             particle.trailTextureV}};
                    const glm::vec4 colors[4]{previous->second.color,
                                              previous->second.color,
                                              current.color, current.color};
                    constexpr auto indices = NativeVehicleParticleChainTriangles(true);
                    for (std::uint32_t index : indices) {
                        vertices.push_back(
                                {corners[index], uvs[index], colors[index]});
                    }
                }
            }
            waterTrailStates.insert_or_assign(trailKey, current);
            if (particle.chain.broken) waterTrailStates.erase(trailKey);
            continue;
        }
        // LightTrailAddPartVerts treats the nominal quad particle as a
        // radial tube. Its archived PC3 shader fades that tube by the fourth
        // power of the view vector projected off the trail tangent.
        if (type.renderKind == 6u || type.renderKind == 7u) {
            const std::uint64_t trailKey =
                    (static_cast<std::uint64_t>(particle.emitterIndex) << 32u) |
                    (static_cast<std::uint64_t>(particle.modelIndex) << 16u) |
                    particle.typeIndex;
            RingTrailState current;
            current.center = center;
            current.color = glm::vec4(color * particle.color, alpha);
            current.textureV = particle.trailTextureV;
            current.pointCount = type.renderKind == 7u
                    ? 2u : std::max(type.trailRadialSegmentCount, 1u);
            current.tangent = glm::cross(particle.surfaceRight, particle.surfaceUp);
            current.points.resize(current.pointCount);
            current.normals.resize(current.pointCount);
            glm::vec3 axisX = particle.surfaceRight;
            glm::vec3 axisY = particle.surfaceUp;
            if (type.renderKind == 7u) {
                current.points[0] = center + axisX * sizeX;
                current.points[1] = center - axisX * sizeX;
                current.normals[0] = current.normals[1] = axisY;
            } else {
                for (std::uint32_t point = 0u;
                     point < current.pointCount; ++point) {
                    const float ring = glm::two_pi<float>() *
                            static_cast<float>(point) /
                            static_cast<float>(current.pointCount);
                    current.normals[point] = axisX * std::cos(ring) + axisY * std::sin(ring);
                    current.points[point] = center + current.normals[point] * sizeX;
                }
            }
            const auto previous = ringTrailStates.find(trailKey);
            if (previous != ringTrailStates.end() &&
                previous->second.pointCount == current.pointCount) {
                const std::uint32_t faceCount = type.renderKind == 7u
                        ? 1u : current.pointCount;
                for (std::uint32_t face = 0u; face < faceCount; ++face) {
                    const std::uint32_t next = (face + 1u) %
                            current.pointCount;
                    const glm::vec3 corners[4]{
                            previous->second.points[face],
                            previous->second.points[next],
                            current.points[next], current.points[face]};
                    const float uvDivisor = type.renderKind == 7u
                            ? static_cast<float>(current.pointCount - 1u)
                            : static_cast<float>(current.pointCount);
                    const float u0 = static_cast<float>(face) / uvDivisor;
                    const float u1 = static_cast<float>(face + 1u) /
                            uvDivisor;
                    const glm::vec2 uvs[4]{
                            {u0, previous->second.textureV},
                            {u1, previous->second.textureV},
                            {u1, current.textureV},
                            {u0, current.textureV}};
                    const glm::vec4 colors[4]{previous->second.color,
                                              previous->second.color,
                                              current.color, current.color};
                    constexpr auto indices = NativeVehicleParticleChainTriangles(false);
                    for (std::uint32_t index : indices) {
                        const bool fromPrevious = index < 2u;
                        const std::uint32_t point = index == 0u || index == 3u ? face : next;
                        const auto &section = fromPrevious ? previous->second : current;
                        vertices.push_back({corners[index],uvs[index],colors[index],
                                section.normals[point],section.tangent,lightTrail ? 1.0f : 0.0f});
                    }
                }
            }
            ringTrailStates.insert_or_assign(trailKey, current);
            if (particle.chain.broken) ringTrailStates.erase(trailKey);
            continue;
        }
        if (type.renderKind == 2u) {
            // GroupUpdateStandardQuadSpeed uses the particle's first birth
            // basis vector for its width and its current speed for length.
            glm::vec3 widthAxis = particle.surfaceRight;
            if (glm::dot(widthAxis, widthAxis) <= 1.0e-10f) {
                widthAxis = cameraRight;
            }
            const glm::vec3 halfWidth = widthAxis * (0.5f * sizeX);
            glm::vec3 speedDirection(0.0f, 0.0f, 1.0f);
            if (glm::dot(currentVelocity, currentVelocity) > 1.0e-10f) {
                speedDirection = glm::normalize(currentVelocity);
            }
            const glm::vec3 length = speedDirection * sizeY;
            const glm::vec3 corners[4]{
                    center + halfWidth, center - halfWidth,
                    center + halfWidth + length,
                    center - halfWidth + length};
            glm::vec2 speedUvs[4]{{0.0f, 1.0f}, {1.0f, 1.0f},
                                              {0.0f, 0.0f}, {1.0f, 0.0f}};
            if (particle.atlasFrame != UINT32_MAX) {
                // GetUvsFromAtlas, unlike the sprite table, does not clamp
                // an inclusive random endpoint back to the first cell.
                const auto columns = std::max(type.atlasColumns, 1u);
                const auto rows = std::max(type.atlasRows, 1u);
                for (auto &uv : speedUvs) {
                    uv.x = (particle.atlasFrame % columns + uv.x) / columns;
                    uv.y = (particle.atlasFrame / columns + uv.y) / rows;
                }
            }
            constexpr std::uint32_t speedIndices[6]{0u, 1u, 2u,
                                                     2u, 1u, 3u};
            for (std::uint32_t index : speedIndices) {
                vertices.push_back(
                        {corners[index], speedUvs[index], rgba});
            }
            continue;
        }
        if (type.renderKind == 3u) {
            // Active&MinDist retains a deposited start while the newest
            // LinesSpeedCamera endpoint follows the live emitter.
            if (type.multiState) center = particle.position;
            const glm::vec3 lineFront = type.multiState
                    ? particle.lineStartPosition
                    : center + particle.lineVector * type.lineSpeedScale;
            const float lineHalfWidth =
                    NativeVehicleParticleLineHalfWidth(type.multiState ? particle.sizeX : sizeX);
            const auto endpointHalfWidths =
                    NativeVehicleParticleLineEndpointHalfWidths(
                            particle.lineEndpointRights, lineHalfWidth,
                            NativeVehicleParticleLineHalfWidth(
                                    type.multiState ? particle.lineEndSize : sizeX),
                            type.multiState);
            const glm::vec3 startHalfWidth{
                    endpointHalfWidths[0][0], endpointHalfWidths[0][1],
                    endpointHalfWidths[0][2]};
            const glm::vec3 endHalfWidth{
                    endpointHalfWidths[1][0], endpointHalfWidths[1][1],
                    endpointHalfWidths[1][2]};
            const glm::vec3 corners[4]{
                    lineFront - startHalfWidth,
                    lineFront + startHalfWidth,
                    center + endHalfWidth,
                    center - endHalfWidth};
            const glm::vec3 line = lineFront - center;
            const float startTextureV = type.multiState
                    ? particle.lineStartTextureV
                    : NativeVehicleParticleLineStartTextureV(
                            particle.trailTextureV, glm::length(line),
                            type.trailTextureScale);
            const auto nativeLineUvs =
                    NativeVehicleParticleLineTextureCoordinates(
                            startTextureV, particle.trailTextureV);
            const glm::vec2 lineUvs[4]{
                    {nativeLineUvs[0][0], nativeLineUvs[0][1]},
                    {nativeLineUvs[1][0], nativeLineUvs[1][1]},
                    {nativeLineUvs[2][0], nativeLineUvs[2][1]},
                    {nativeLineUvs[3][0], nativeLineUvs[3][1]}};
            // Multistate marks submit the deposited birth colors directly,
            // with opaque vertex alpha. Standard-particle lifetime and
            // intensity envelopes do not participate in this writer.
            const auto packedStart = NativeVehicleParticleVertexColor(
                    {particle.lineStartColor.r, particle.lineStartColor.g,
                     particle.lineStartColor.b, 1.0f});
            const auto packedEnd = NativeVehicleParticleVertexColor(
                    {particle.lineEndColor.r, particle.lineEndColor.g,
                     particle.lineEndColor.b, 1.0f});
            auto lineColors = NativeVehicleParticleLineVertexColors(
                    glm::vec4(packedStart[0], packedStart[1], packedStart[2], packedStart[3]),
                    glm::vec4(packedEnd[0], packedEnd[1], packedEnd[2], packedEnd[3]));
            if (!type.multiState) {
                const glm::vec3 gradient = type.colorMode == 1u
                        ? ParticleGradientValue(type.colorGradient, life)
                        : glm::vec3(1.0f);
                const float intensity = type.colorUsesEmitterIntensity
                        ? envelopeIntensity : 1.0f;
                lineColors = NativeVehicleParticleLineVertexColors(
                        glm::vec4(particle.lineStartColor * gradient * intensity, alpha),
                        glm::vec4(particle.lineEndColor * gradient * intensity, alpha));
            }
            constexpr auto lineIndices =
                    NativeVehicleParticleLineTriangleCorners();
            for (std::uint32_t index : lineIndices) {
                vertices.push_back(
                        {corners[index], lineUvs[index], lineColors[index]});
            }
            continue;
        }
        glm::vec3 spriteCenter = center;
        if (NativeVehicleParticleSpriteUsesAuthoredOrigin(type.renderKind)) {
            const auto anchor = NativeVehicleParticleSpriteOriginOffset(
                    {x.x, x.y, x.z}, {y.x, y.y, y.z}, type.textureScale);
            spriteCenter += glm::vec3(anchor[0], anchor[1], anchor[2]);
        }
        const glm::vec3 corners[4]{spriteCenter - x - y,
                                   spriteCenter + x - y,
                                   spriteCenter + x + y,
                                   spriteCenter - x + y};
        auto nativeUvs =
                NativeVehicleParticleSpriteTextureCoordinates(
                        type.renderKind);
        if (type.renderKind == 0u) {
            for (auto &uv : nativeUvs) {
                uv = NativeVehicleParticleAtlasCoordinates(
                        uv, type.atlasMode, type.atlasColumns,
                        type.atlasRows, particle.atlasFrame);
            }
        }
        const glm::vec2 uvs[4]{{nativeUvs[0][0], nativeUvs[0][1]},
                               {nativeUvs[1][0], nativeUvs[1][1]},
                               {nativeUvs[2][0], nativeUvs[2][1]},
                               {nativeUvs[3][0], nativeUvs[3][1]}};
        const auto indices =
                NativeVehicleParticleSpriteTriangleCorners(type.renderKind);
        const auto packedColor = NativeVehicleParticleVertexColor(
                {rgba.r, rgba.g, rgba.b, rgba.a});
        const glm::vec4 nativeRgba{
                packedColor[0], packedColor[1],
                packedColor[2], packedColor[3]};
        for (std::uint32_t index : indices) {
            vertices.push_back({corners[index], uvs[index], nativeRgba});
        }
    }
    vk::DrawState &ds = MainState();
    const ParticlePassScope particlePassScope(ds);
    ds.UseProgram(vehicleParticleProgram_.get());
    const bool nativeParticleRaster = true;
    auto particleProjection = glm::make_mat4(viewProjectionData);
    if (nativeParticleRaster)
        for (std::size_t column = 0; column < 4; ++column)
            particleProjection[column][2] = .5f *
                    (particleProjection[column][2] + particleProjection[column][3]);
    ds.SetMatrix4(vehicleParticleViewProjectionSlot_, glm::value_ptr(particleProjection), 1, false);
    ds.Set(vehicleParticleNativeRasterSlot_, nativeParticleRaster);
    const auto viewport = ds.CurrentViewport();
    const std::int32_t particleViewport[4]{static_cast<std::int32_t>(viewport.x), static_cast<std::int32_t>(viewport.y),
                                           static_cast<std::int32_t>(viewport.width),
                                           static_cast<std::int32_t>(viewport.height)};
    ds.Set(vehicleParticleInverseViewportSlot_, 1.0f / static_cast<float>(std::max(particleViewport[2], 1)), 1.0f / static_cast<float>(std::max(particleViewport[3], 1)));
    ds.SetFloats(vehicleParticleEyePositionSlot_, cameraPositionData, 3u, 1);
    const glm::vec3 cameraBack = -glm::normalize(glm::cross(
            glm::make_vec3(cameraRightData), glm::make_vec3(cameraUpData)));
    ds.SetFloats(vehicleParticleCameraBackSlot_, glm::value_ptr(cameraBack), 3u, 1);
    ds.Set(vehicleParticleFixedFogSlot_, fixedFog ? true
                                                           : false);
    ds.Set(vehicleParticleFixedFogEndSlot_, NativeVehicleParticleFixedFogEnd);
    const glm::vec3 black(0.0f);
    ds.SetFloats(vehicleParticleFogColorSlot_, fogColor != nullptr ? fogColor : glm::value_ptr(black), 3u, 1);
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    ds.BlendEnable(true);
    ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
    ds.DepthWrite(false);
    ds.CullEnable(true);
    ds.CullFace(VK_CULL_MODE_FRONT_BIT);
    ds.DepthClamp(true);
    for (std::size_t materialIndex = 0u;
         materialIndex < batches.size(); ++materialIndex) {
        auto &vertices = batches[materialIndex];
        if (vertices.empty()) continue;
        if (const char *skip = CACHED_GETENV("FOREVERVIEWER_PARTICLE_DRAW_SKIP_MATERIAL");
                skip && std::strtoull(skip, nullptr, 10) == materialIndex) continue;
        for (auto &vertex : vertices) {
            const auto color = NativeVehicleParticleVertexColor(
                    {vertex.color.r,vertex.color.g,vertex.color.b,vertex.color.a});
            vertex.color = glm::make_vec4(color.data());
        }
        const bool generatedWater = materialIndex == untexturedWaterBatch;
        const auto *material = generatedWater ? nullptr : &scene_->materials[materialIndex];
        if (material && (IsRaceColorHiddenMaterial(*material) ||
                (material->shaderVisibleId & 1u) == 0u ||
                NativeMainShaderCategoryRejected(material->shaderVisibleId))) continue;
        if (const char *dumpTime = CACHED_GETENV("FOREVERVIEWER_PARTICLE_VERTEX_TIME_MS");
                dumpTime && std::strtoull(dumpTime, nullptr, 10) == state.timeMs) {
            if (const char *prefix = CACHED_GETENV("FOREVERVIEWER_PARTICLE_TEXTURE_DUMP"); prefix && material) {
                for (std::size_t i = 0; i < material->bitmaps.size(); ++i) {
                    const auto &binding = particleBitmapBindings_[materialIndex][i];
                    if (binding.texture < 0) continue;
                    const auto texture = textures_[binding.texture].name;
                    const auto width = static_cast<std::int32_t>(gpu_->ImageOf(texture).Width());
                    const auto height = static_cast<std::int32_t>(gpu_->ImageOf(texture).Height());
                    if (width <= 0 || height <= 0) continue;
                    const std::string path = std::string(prefix) + "-texture-" + std::to_string(texture) + ".rgba8";
                    std::fprintf(stderr, "particle texture material=%zu bitmap=%zu source=%s width=%d height=%d path=%s\n",
                            materialIndex, i, material->bitmaps[i].imageSourcePath.c_str(), width, height, path.c_str());
                    static std::unordered_set<std::string> dumped;
                    if (!dumped.insert(path).second) continue;
                    const auto pixels = gpu_->Read(gpu_->ImageOf(texture), 0u, 0u, 0, 0,
                                                   static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
                    std::ofstream image(path, std::ios::binary);
                    image.write(reinterpret_cast<const char *>(pixels.data()), pixels.size());
                }
            }
            for (std::size_t i = 0; i < vertices.size(); ++i) {
                const auto &v = vertices[i];
                std::fprintf(stderr, "particle vertex material=%zu index=%zu time=%llu "
                        "position=%.9g,%.9g,%.9g uv=%.9g,%.9g color=%.9g,%.9g,%.9g,%.9g\n",
                        materialIndex, i, static_cast<unsigned long long>(state.timeMs),
                        v.position.x, v.position.y, v.position.z, v.uv.x, v.uv.y,
                        v.color.r, v.color.g, v.color.b, v.color.a);
            }
        }
        constexpr std::array<VkBlendFactor, 11u> factors{
                VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_SRC_COLOR,
                VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, VK_BLEND_FACTOR_SRC_ALPHA,
                VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_FACTOR_DST_COLOR,
                VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_DST_ALPHA,
                VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA, VK_BLEND_FACTOR_SRC_ALPHA_SATURATE};
        constexpr std::array<VkBlendOp, 5u> operations{
                VK_BLEND_OP_ADD, VK_BLEND_OP_SUBTRACT, VK_BLEND_OP_REVERSE_SUBTRACT,
                VK_BLEND_OP_MIN, VK_BLEND_OP_MAX};
        const std::uint32_t apply = generatedWater ? 0x060000a4u
                : scene_->materials[materialIndex].shaderApplyField;
        const std::int32_t textureIndex = !generatedWater && materialIndex <
                materialTextureIndices_.size()
                ? materialTextureIndices_[materialIndex] : -1;
        const bool hasTexture = textureIndex >= 0 &&
                static_cast<std::size_t>(textureIndex) < textures_.size();
        const auto address = textureAddresses[materialIndex];
        const vk::TextureId particleTexture = hasTexture ? textures_[static_cast<std::size_t>(textureIndex)].name : 0u;
        if (!hasTexture || !address.clampU) ds.SetTexture(vehicleParticleTextureSlot_, particleTexture);
        else ds.SetTexture(vehicleParticleTextureSlot_, particleTexture,
                           address.clampV ? vehicleParticleClampSampler_ : vehicleParticleLineSampler_);
        ds.Set(vehicleParticleHasTextureSlot_, hasTexture ? true : false);
        ds.Set(vehicleParticleD3dIsotropicLodSlot_, hasTexture && address.d3dIsotropicLod
                            ? true : false);
        const vk::RingSpan particleVertices = ds.Stream(vertices.data(), vertices.size() * sizeof(ParticleVertex));
        ds.Vertices() = vehicleParticleVertexInput_;
        ds.Vertices().Binding(0u, particleVertices.buffer, particleVertices.offset, sizeof(ParticleVertex));
        const auto requirements = material
                ? materialPreparedShaderRequirements_[materialIndex].value_or(material->shaderRequirementFlags)
                : 0x100u;
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
        const auto &registry = NativeAuthoredBuiltinRegistry();
        NativeWorldShaderInputs inputs;
        inputs.world = inputs.modelView = {1,0,0,0,1,0,0,0,1,0,0,0};
        inputs.eye = {sortEye.x, sortEye.y, sortEye.z};
        inputs.ambient = {ambientColor_[0],ambientColor_[1],ambientColor_[2],1.0f};
        const float inv2 = 1.0f / std::sqrt(2.0f), inv6 = 1.0f / std::sqrt(6.0f);
        inputs.worldToClouds = {0,-inv2,inv2,2*inv6,inv6,-inv6,0,0,0,0,0,0};
        NativeWorldFixedState fixed;
        NativeWorldFixedState::AmbientLight ambient{1u,
                {ambientColor_[0],ambientColor_[1],ambientColor_[2]}, 1.0f};
        NativeWorldFixedState::DirectionalLight direct{1u,
                {sunColor_[0],sunColor_[1],sunColor_[2]},
                {doubleSidedLightColor_[0],doubleSidedLightColor_[1],doubleSidedLightColor_[2]}};
        fixed.SetLighting(&ambient, true, &direct, 1u);
        inputs.fixedState = &fixed;
        if (material) for (std::size_t i = 0; i < material->shaderTextureApplies.size(); ++i) {
            const auto &application = material->shaderTextureApplies[i];
            NativeWorldShaderSampler sampler;
            sampler.uvState = application.generatedUv;
            sampler.flags = application.samplerFlags;
            sampler.xy = application.textureCoordinateTransform;
            sampler.matrix = application.textureCoordinateMatrix;
            for (const auto &function : material->shaderUvFunctions) {
                if (!function.hasLayerBinding || !function.decoded ||
                    function.layerName != application.samplerName || function.inputId != UINT32_MAX) continue;
                using namespace NativeFunctionShaderUv;
                Transform2 xy;
                Transform4 matrix;
                Transform(function.signalFlags,
                        {Word(function.base[0]), Word(function.base[1]),
                         Word(function.velocity[0]), Word(function.velocity[1]),
                         Word(function.scale[0]), Word(function.scale[1])},
                        Wave(TimePhase(shaderFunctionAdapterTimeMs_, function.period), function.signalFlags), xy, matrix);
                sampler.xy = xy;
                sampler.matrix = matrix;
            }
            for (std::size_t bitmapIndex = 0; bitmapIndex < material->bitmaps.size(); ++bitmapIndex) {
                const auto &bitmap = material->bitmaps[bitmapIndex];
                if (bitmap.shaderTextureApplyIndex != i) continue;
                sampler.bitmapFlags = bitmap.archivedFlags4c;
                sampler.bitmapFlags54 = bitmap.archivedFlags54.value_or(0u);
                const auto texture = particleBitmapBindings_[materialIndex][bitmapIndex].texture;
                if (texture >= 0) {
                    auto &image = textures_[texture];
                    std::int32_t width = image.particleWidth, height = image.particleHeight;
                    if (image.video || width <= 0 || height <= 0 ||
                            CACHED_GETENV("FOREVERVIEWER_NO_PARTICLE_EXTENT_CACHE")) {
                        width = static_cast<std::int32_t>(gpu_->ImageOf(image.name).Width());
                        height = static_cast<std::int32_t>(gpu_->ImageOf(image.name).Height());
                        image.particleWidth = width;
                        image.particleHeight = height;
                    }
                    sampler.image = NativeWorldShaderSampler::Image{0u,static_cast<std::uint32_t>(width),static_cast<std::uint32_t>(height)};
                    sampler.deviceImageSize = {static_cast<std::uint32_t>(width),static_cast<std::uint32_t>(height)};
                }
            }
            inputs.samplers.push_back(sampler);
        }
#endif
        const auto passes = material ? std::max<std::size_t>(material->shaderPasses.size(), 1u) : 1u;
        if (CACHED_GETENV("FOREVERVIEWER_PARTICLE_DIAGNOSTICS"))
            std::fprintf(stderr,"particle batch material=%zu vertices=%zu passes=%zu time=%llu\n",
                    materialIndex,vertices.size(),passes,static_cast<unsigned long long>(state.timeMs));
        for (std::size_t passIndex = 0; passIndex < passes; ++passIndex) {
            NativeWorldRenderStateInput stateInput;
            stateInput.effectiveRequirementFlags = requirements;
            stateInput.shaderApplyField = material
                    ? materialEffectiveShaderApplyFields_[materialIndex].value_or(apply) : apply;
            stateInput.provenOutputAlphaAvailable = material &&
                    NativeWorldOutputAlphaAvailable(*material, requirements).value_or(false);
            stateInput.passIndex = passIndex;
            stateInput.viewportShadowQuality = particleViewportShadowQuality_;
            if (material && !material->shaderPasses.empty()) {
                stateInput.passRenderState = material->shaderPasses[passIndex].renderState;
                stateInput.passRenderStateAvailable = true;
            }
            const auto passState = NativeWorldAutomaticRenderState(stateInput);
            if (!passState.IsSupported()) {
                std::fprintf(stderr, "unsupported particle pass state material=%zu pass=%zu status=%u requirements=%08x\n",
                        materialIndex, passIndex, static_cast<unsigned>(passState.status), requirements);
                continue;
            }
            if (passState.depthBias.Enabled()) {
                const float scale = WorldDepthBiasUnitsScale();
                ds.PolygonOffsetEnable(true);
                ds.PolygonOffsetValues(passState.depthBias.slope, passState.depthBias.constant * scale);
            } else ds.PolygonOffsetEnable(false);
            if (passState.blendingEnabled) ds.BlendEnable(true); else ds.BlendEnable(false);
            ds.BlendEquation(operations[static_cast<std::size_t>(passState.blendOperation)]);
            ds.BlendFunc(factors[static_cast<std::size_t>(passState.sourceFactor)],
                    factors[static_cast<std::size_t>(passState.destinationFactor)]);
            ds.DepthWrite(passState.depthWrite == NativeWorldDepthWritePolicy::Enabled);
            ds.DepthTest(true);
            ds.DepthCompare(passState.depthCompare == NativeWorldDepthCompare::Less ? VK_COMPARE_OP_LESS :
                    passState.depthCompare == NativeWorldDepthCompare::Always ? VK_COMPARE_OP_ALWAYS
                                                                              : VK_COMPARE_OP_LESS_OR_EQUAL);
            if (NativeWorldDisablesFaceCulling(requirements, stateInput.passRenderState)) ds.CullEnable(false);
            else {
                ds.CullEnable(true);
                ds.CullFace(((stateInput.passRenderState >> 8u) & 3u) == 1u ? VK_CULL_MODE_BACK_BIT
                                                                             : VK_CULL_MODE_FRONT_BIT);
            }
            ds.Set(vehicleParticleAlphaCompareSlot_, passState.alphaTestEnabled ? passState.alpha.compare : 6);
            ds.Set(vehicleParticleAlphaReferenceSlot_, passState.alpha.reference);
            ds.Set(vehicleParticleFixedFogSlot_, fixedFog && (requirements & 0x2000u));
            bool drawn = false;
            if (material && !material->shaderPasses.empty() && particleAuthoredPasses_[materialIndex].empty())
                std::fprintf(stderr,"particle missing authored pass material=%zu vertices=%zu\n",materialIndex,vertices.size());
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
            if (material && passIndex < particleAuthoredPasses_[materialIndex].size()) {
                const auto &authored = particleAuthoredPasses_[materialIndex][passIndex];
                if (authored) {
                    auto owner = nativeWorldResources_->Enter();
                    auto &shader = authored->Shader();
                    const auto samplerOffset = NativeShaderPassSamplerOffset(
                            shader, shader.GetPassToRender(passIndex));
                    if (!samplerOffset) {
                        std::fprintf(stderr,"particle sampler offset unavailable material=%zu pass=%zu\n",materialIndex,passIndex);
                        continue;
                    }
                    inputs.precedingSamplers = *samplerOffset;
                    std::vector<std::uint32_t> indices(vertices.size());
                    std::iota(indices.begin(), indices.end(), 0u);
                    const vk::RingSpan indexSpan = ds.Stream(indices.data(), indices.size() * sizeof(std::uint32_t));
                    const std::array<AuthoredVertexStream, 5> streams{{
                        {EPlugVDcl_Position,EPlugVDclType_Float3,particleVertices.buffer,sizeof(ParticleVertex),particleVertices.offset+offsetof(ParticleVertex,position)},
                        {EPlugVDcl_Color0,EPlugVDclType_Float4,particleVertices.buffer,sizeof(ParticleVertex),particleVertices.offset+offsetof(ParticleVertex,color)},
                        {EPlugVDcl_TexCoord0,EPlugVDclType_Float2,particleVertices.buffer,sizeof(ParticleVertex),particleVertices.offset+offsetof(ParticleVertex,uv)},
                        {EPlugVDcl_Normal,EPlugVDclType_Float3,particleVertices.buffer,sizeof(ParticleVertex),particleVertices.offset+offsetof(ParticleVertex,normal)},
                        {EPlugVDcl_TexCoord1,EPlugVDclType_Float3,particleVertices.buffer,sizeof(ParticleVertex),particleVertices.offset+offsetof(ParticleVertex,tangent)}}};
                    AuthoredWorldPass::Draw draw;
                    draw.streams = streams.data(); draw.streamCount = streams.size();
                    draw.indices = indexSpan.buffer; draw.count = static_cast<std::uint32_t>(indices.size());
                    draw.indexByteOffset = indexSpan.offset;
                    draw.alphaTest = {passState.alphaTestEnabled
                            ? static_cast<std::uint32_t>(passState.alpha.compare + 2) : 8u,
                            static_cast<std::uint32_t>(std::lround(passState.alpha.reference * 255.0f)),0u};
                    draw.value = [&](const NativeAuthoredValueRequest &request, NativeAuthoredWords *words, std::size_t count) {
                        if (request.definition == 0u && count == 4u) {
                            auto projection = glm::make_mat4(viewProjectionData);
                            std::array<std::array<float,4>,4> rows;
                            for (std::size_t r = 0; r < 4; ++r) for (std::size_t c = 0; c < 4; ++c)
                                rows[r][c] = r == 2 ? 0.5f * (projection[c][2] + projection[c][3]) : projection[c][r];
                            std::memcpy(words, rows.data(), sizeof rows);
                            return true;
                        }
                        return NativeWorldShaderConstants(inputs)(request, words, count) ||
                                authored->LoadUvConstants(request, words, count);
                    };
                    draw.texture = [&](const NativeAuthoredSampler &sampler, CPlugBitmapAddress &address)
                            -> std::optional<AuthoredShaderTextureBinding> {
                        std::optional<std::uint32_t> application;
                        for (std::uint32_t i = 0; i < shader.GetBitmapAdrToRenderCount(); ++i)
                            if (shader.GetBitmapAdrToRenderFromId(i) == &address) application = i;
                        if (!application) return {};
                        for (std::size_t i = 0; i < material->bitmaps.size(); ++i) {
                            if (material->bitmaps[i].samplerName != sampler.name) continue;
                            const auto &bitmap = material->bitmaps[i];
                            if (bitmap.shaderTextureApplyIndex) {
                                if (*bitmap.shaderTextureApplyIndex != *application) continue;
                            } else if (!address.Bitmap() || !nativeWorldResources_->IsSelectedSource(
                                    address.Bitmap()->fid, bitmap.sourcePath)) continue;
                            const auto &binding = particleBitmapBindings_[materialIndex][i];
                            if (binding.texture >= 0) return AuthoredShaderTextureBinding{0u,textures_[binding.texture].name,binding.sampler};
                        }
                        return {};
                    };
                    std::string diagnostic;
                    NativeMainRasterScope raster(ds, true, particleViewport[2], particleViewport[3]);
                    drawn = authored->UpdateUvFunctions(shaderFunctionAdapterTimeMs_, &diagnostic) && authored->DrawElements(draw, &diagnostic);
                    if (!drawn) std::fprintf(stderr, "particle authored draw material=%zu pass=%zu: %s\n", materialIndex, passIndex, diagnostic.c_str());
                }
            }
#endif
            if (!drawn && (!material || material->shaderPasses.empty())) {
                int count = 0;
                bool stagesReady = !material || material->shaderTextureApplies.size() <= 8u;
                if (material) for (std::size_t i = 0; i < material->shaderTextureApplies.size() && i < 8u; ++i) {
                    const auto &application = material->shaderTextureApplies[i];
                    const auto stage = NativeTextureStageDecode(application.textureOperation);
                    // Bump operations require the native signed bump image and
                    // next-stage perturbation path, not an RGB pass-through.
                    if (!stage || stage->color == 22u || stage->color == 23u) {
                        stagesReady = false;
                        break;
                    }
                    const auto suffix = "[" + std::to_string(i) + "]";
                    const std::array<std::int32_t, 4> ops{static_cast<std::int32_t>(stage->color),
                            static_cast<std::int32_t>(stage->alpha), static_cast<std::int32_t>(stage->argument1),
                            static_cast<std::int32_t>(stage->argument2)};
                    const auto element = static_cast<std::uint32_t>(i);
                    ds.SetInts(vehicleParticleStageOpsSlot_, ops.data(), 4u, 1u, element);
                    const auto result = static_cast<std::int32_t>(stage->result);
                    ds.SetInts(vehicleParticleStageResultSlot_, &result, 1u, 1u, element);
                    const auto generator = application.generatedUv & 255u;
                    const std::int32_t generated = generator != 0u;
                    ds.SetInts(vehicleParticleStageGeneratedSlot_, &generated, 1u, 1u, element);
                    const auto definition = generator ? 152u : 149u;
                    NativeAuthoredWords rows[2]{};
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
                    NativeAuthoredValueRequest request{registry[definition].name,AuthoredConstantBank::Float,static_cast<std::uint32_t>(i),{},nullptr,definition};
                    if (!NativeWorldShaderConstants(inputs)(request, rows, 2)) {
                        stagesReady = false;
                        break;
                    }
#else
                    (void)definition;
                    if (generator) {
                        stagesReady = false;
                        break;
                    }
                    std::array<std::array<float,4>,2> localRows{{{1,0,0,0},{0,1,0,0}}};
                    if (application.textureCoordinateMatrix)
                        for (std::size_t row = 0; row < 2; ++row)
                            std::copy_n(application.textureCoordinateMatrix->begin()+row*4,4,localRows[row].begin());
                    auto xy = application.textureCoordinateTransform;
                    for (const auto &function : material->shaderUvFunctions) {
                        if (!function.hasLayerBinding || !function.decoded ||
                                function.layerName != application.samplerName || function.inputId != UINT32_MAX) continue;
                        using namespace NativeFunctionShaderUv;
                        Transform2 value;
                        Transform4 matrix;
                        Transform(function.signalFlags,
                                {Word(function.base[0]),Word(function.base[1]),
                                 Word(function.velocity[0]),Word(function.velocity[1]),
                                 Word(function.scale[0]),Word(function.scale[1])},
                                Wave(TimePhase(shaderFunctionAdapterTimeMs_,function.period),function.signalFlags),value,matrix);
                        xy = value;
                    }
                    if (xy) localRows = {{{(*xy)[0],(*xy)[1],0,(*xy)[4]},
                                         {(*xy)[2],(*xy)[3],0,(*xy)[5]}}};
                    std::memcpy(rows,localRows.data(),sizeof rows);
#endif
                    if (const char *time = CACHED_GETENV("FOREVERVIEWER_PARTICLE_VERTEX_TIME_MS");
                            time && std::strtoull(time, nullptr, 10) == state.timeMs) {
                        std::fprintf(stderr, "particle stage material=%zu stage=%zu clock=%u op=%x rows=",
                                materialIndex, i, shaderFunctionAdapterTimeMs_, application.textureOperation);
                        for (const auto &row : rows) for (const auto word : row) {
                            float value;
                            std::memcpy(&value, &word, sizeof(value));
                            std::fprintf(stderr, " %.9g", value);
                        }
                        std::fputc('\n', stderr);
                    }
                    ds.SetFloats(vehicleParticleStageUvRowsSlot_, reinterpret_cast<const float *>(rows), 4u, 2u,
                                 element * 2u);
                    ParticleBitmapBinding binding;
                    for (std::size_t j = 0; j < material->bitmaps.size(); ++j)
                        if (material->bitmaps[j].shaderTextureApplyIndex == i) binding = particleBitmapBindings_[materialIndex][j];
                    ds.SetTexture(vehicleParticleStageTexturesSlot_,
                                  binding.texture >= 0 ? textures_[binding.texture].name : 0u, binding.sampler, element);
                    const std::int32_t hasTexture = binding.texture >= 0;
                    ds.SetInts(vehicleParticleStageHasTextureSlot_, &hasTexture, 1u, 1u, element);
                    const std::int32_t isotropic = binding.d3dIsotropicLod;
                    ds.SetInts(vehicleParticleStageD3dIsotropicLodSlot_, &isotropic, 1u, 1u, element);
                    ds.SetFloats(vehicleParticleStageLodBiasSlot_, &binding.lodBias, 1u, 1u, element);
                    ++count;
                }
                ds.Set(vehicleParticleStageCountSlot_, static_cast<std::int32_t>(count));
                const auto factor = material ? material->shaderTextureOperationConstant : 0xffffffffu;
                ds.Set(vehicleParticleTextureFactorSlot_, ((factor >> 16u) & 255u) / 255.0f, ((factor >> 8u) & 255u) / 255.0f, (factor & 255u) / 255.0f, (factor >> 24u) / 255.0f);
                if (stagesReady) {
                    NativeMainRasterScope raster(ds, nativeParticleRaster,
                            particleViewport[2], particleViewport[3]);
                    const char *dumpTime = CACHED_GETENV("FOREVERVIEWER_PARTICLE_VERTEX_TIME_MS");
                    const bool diagnose = dumpTime && std::strtoull(dumpTime, nullptr, 10) == state.timeMs;
                    ds.Draw(static_cast<std::uint32_t>(vertices.size()));
                    if (diagnose) {
                        const unsigned samples = 0u;  // sample counts are not read back here
                        std::fprintf(stderr, "particle samples material=%zu time=%llu count=%u req=%08x "
                                "alpha=%d,%g stages=%d depth=%u cull=%d\n", materialIndex,
                                static_cast<unsigned long long>(state.timeMs), samples, requirements,
                                passState.alphaTestEnabled ? passState.alpha.compare : 6,
                                passState.alpha.reference, count, static_cast<unsigned>(passState.depthCompare),
                                ds.CullEnabled());
                    }
                }
                else std::fprintf(stderr, "Unsupported particle texture applications material=%zu\n", materialIndex);
            }
        }
    }
    ds.CullEnable(true);
    ds.CullFace(VK_CULL_MODE_BACK_BIT);
    ds.DepthClamp(false);
    ds.BlendEquation(VK_BLEND_OP_ADD);
    ds.DepthWrite(true);
    ds.UseProgram(program_.get());
}

}  // namespace foreverviewer
