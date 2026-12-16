#include "app/viewer/draw/glsl_program.h"
#include "app/viewer/draw/material_helpers.h"
#include "app/viewer/native_main_raster.h"
#include "app/viewer/native_main_shader_visibility.h"
#include "app/viewer/native_shader_pass_samplers.h"
#include "app/viewer/native_texture_stage.h"
#include "app/viewer/native_world_fixed_state.h"
#include "app/viewer/native_world_shader_constants.h"
#include "app/viewer/native_visual_projection.h"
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
#include "app/viewer/authored_fixed_pass.h"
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


void Renderer::SetVehicleParticleRandomStateBeforeFirstBirth(
        std::uint32_t state) {
    vehicleParticle_.initialRandomState = state;
    vehicleParticle_.randomState = state;
}

void Renderer::SetVehicleParticleRandomStatesBeforeBirth(
        std::vector<VehicleParticleRandomBirthState> states) {
    vehicleParticle_.randomStatesBeforeBirth = std::move(states);
    if (!vehicleParticle_.randomStatesBeforeBirth.empty()) {
        vehicleParticle_.initialRandomState =
                vehicleParticle_.randomStatesBeforeBirth.front().state;
        vehicleParticle_.randomState = vehicleParticle_.initialRandomState;
    }
}

void Renderer::SetVehicleParticleRandomBirthStateOverrides(
        std::vector<std::pair<std::uint64_t, std::uint32_t>> overrides) {
    vehicleParticle_.randomBirthStateOverrides = std::move(overrides);
}

void Renderer::SetVehicleParticleLightFromMapColors(
        VehicleParticleLightFromMapColors colors) {
    vehicleParticle_.lightFromMapColors = std::move(colors);
    lightFromMap_.colorsPending = false;
    vehicleParticle_.lightFromMapColorsOverridden = true;
}

bool Renderer::BuildVehicleParticleProgram(std::string *error) {
    vehicleParticleProgram_.program = BuildGlslProgram(*gpu_, VehicleParticleVertexShader, VehicleParticleFragmentShader,
                                               "vehicle particles", error);
    if (!vehicleParticleProgram_.program) return false;
    vehicleParticleProgram_.viewProjectionSlot = vehicleParticleProgram_.program->Uniform("uViewProjection");
    vehicleParticleProgram_.nativeRasterSlot = vehicleParticleProgram_.program->Uniform("uNativeRaster");
    vehicleParticleProgram_.alphaCompareSlot = vehicleParticleProgram_.program->Uniform("uAlphaCompare");
    vehicleParticleProgram_.alphaReferenceSlot = vehicleParticleProgram_.program->Uniform("uAlphaReference");
    vehicleParticleProgram_.stageOpsSlot = vehicleParticleProgram_.program->Uniform("uStageOps");
    vehicleParticleProgram_.stageResultSlot = vehicleParticleProgram_.program->Uniform("uStageResult");
    vehicleParticleProgram_.stageGeneratedSlot = vehicleParticleProgram_.program->Uniform("uStageGenerated");
    vehicleParticleProgram_.stageUvRowsSlot = vehicleParticleProgram_.program->Uniform("uStageUvRows");
    vehicleParticleProgram_.stageTexturesSlot = vehicleParticleProgram_.program->Uniform("uStageTextures");
    vehicleParticleProgram_.stageHasTextureSlot = vehicleParticleProgram_.program->Uniform("uStageHasTexture");
    vehicleParticleProgram_.stageD3dIsotropicLodSlot = vehicleParticleProgram_.program->Uniform("uStageD3dIsotropicLod");
    vehicleParticleProgram_.stageLodBiasSlot = vehicleParticleProgram_.program->Uniform("uStageLodBias");
    vehicleParticleProgram_.stageCountSlot = vehicleParticleProgram_.program->Uniform("uStageCount");
    vehicleParticleProgram_.textureFactorSlot = vehicleParticleProgram_.program->Uniform("uTextureFactor");
    vehicleParticleProgram_.inverseViewportSlot = vehicleParticleProgram_.program->Uniform("uInverseViewport");
    vehicleParticleProgram_.eyePositionSlot = vehicleParticleProgram_.program->Uniform("uEyePosition");
    vehicleParticleProgram_.cameraBackSlot = vehicleParticleProgram_.program->Uniform("uCameraBack");
    vehicleParticleProgram_.textureSlot = vehicleParticleProgram_.program->Uniform("uTexture");
    vehicleParticleProgram_.hasTextureSlot = vehicleParticleProgram_.program->Uniform("uHasTexture");
    vehicleParticleProgram_.d3dIsotropicLodSlot = vehicleParticleProgram_.program->Uniform("uD3dIsotropicLod");
    vehicleParticleProgram_.fixedFogSlot = vehicleParticleProgram_.program->Uniform("uFixedFog");
    vehicleParticleProgram_.fixedFogEndSlot = vehicleParticleProgram_.program->Uniform("uFixedFogEnd");
    vehicleParticleProgram_.fogColorSlot = vehicleParticleProgram_.program->Uniform("uFogColor");
    vehicleParticleProgram_.clipPlaneSlot = vehicleParticleProgram_.program->Uniform("uClipPlane");
    vehicleParticleProgram_.clipEnabledSlot = vehicleParticleProgram_.program->Uniform("uClipEnabled");
    vk::SamplerDesc clamp;
    clamp.addressU = clamp.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    clamp.border = {0.0f, 0.0f, 0.0f, 0.0f};
    clamp.minFilter = clamp.magFilter = VK_FILTER_LINEAR;
    clamp.mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    vehicleParticle_.clampSampler = clamp;
    vk::SamplerDesc line = clamp;
    line.addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    vehicleParticle_.lineSampler = line;
    // Particle vertices stream from the frame ring (binding 0, see
    // DrawVehicleParticles).
    vk::VertexInputState &input = vehicleParticle_.vertexInput;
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
    vehicle_.vehicleWaterPresentation.PublishCorpus(state);
    QueueVehicleParticlePresentation(
            waterState, waterEmitter,
            &vehicle_.deferredVehicleParticlePresentations,
            &vehicle_.deferredVehicleParticleEmitterPresentations,
            preparedDrawCount,
            &vehicle_.deferredVehicleParticlePreparedDrawCount);
    vehicle_.deferredVehicleParticleDistanceReactivationDeferrals.push_back(
            deferDistanceReactivation);
    vehicle_.deferredVehicleParticleGeometryTimes.push_back(geometryTimeMs.value_or(state.timeMs));
}

void Renderer::ResetVehicleParticleSimulation(bool rewind) {
    vehicleParticle_.preparedDrawCount = 0u;
    if (rewind) vehicleParticle_.fallingLeaves.clear();
    vehicleParticle_.publishedCachedEmitterLightFromMapColors.reset();
    vehicleParticle_.priorPreparedParticles.clear();
    vehicleParticle_.priorPreparedPresentationTimeMs.reset();
    vehicleParticle_.particles.clear();
    for (auto &accumulators : vehicleParticle_.emissionAccumulators) {
        std::fill(accumulators.begin(), accumulators.end(), 0.0f);
    }
    for (auto &positions : vehicleParticle_.emitterLastPositions) {
        std::fill(positions.begin(), positions.end(),
                  std::array<float, 3u>{});
    }
    for (auto &states : vehicleParticle_.emitterScheduleStates) {
        std::fill(states.begin(), states.end(),
                  NativeVehicleParticleEmitterScheduleState{});
    }
    for (auto &times : vehicleParticle_.emitterLastEmissionTimes) {
        std::fill(times.begin(), times.end(),
                  NativeVehicleParticleInitialEmissionTime);
    }
    for (auto &modelSlots : vehicleParticle_.groupNextSlots) {
        std::fill(modelSlots.begin(), modelSlots.end(), 0u);
    }
    std::fill(vehicleParticle_.groupBirthSequences.begin(),
              vehicleParticle_.groupBirthSequences.end(), 0u);
    std::fill(vehicleParticle_.emitterBirthSequences.begin(),
              vehicleParticle_.emitterBirthSequences.end(), 0u);
    vehicleParticle_.previousGhostTransformValid = false;
    vehicleParticle_.waterSplashEventInitialized = false;
    if (rewind) vehicleParticle_.randomState = vehicleParticle_.initialRandomState;
    vehicleParticle_.birthSequence = 0u;
    vehicle_.deferredVehicleParticlePresentations.clear();
    vehicle_.deferredVehicleParticleEmitterPresentations.clear();
    vehicle_.deferredVehicleParticleDistanceReactivationDeferrals.clear();
    vehicle_.deferredVehicleParticleGeometryTimes.clear();
    vehicle_.deferredVehicleParticlePreparedDrawCount = 0u;
}

// Draws the particle batches built for this pass: per material, its
// vertices with its texture and the pass's camera, fog and raster state.
void Renderer::DrawVehicleParticleBatches(const sandbox::PhysicsSandboxStateView &state,
                                          const float *viewProjectionData, const float *cameraRightData,
                                          const float *cameraUpData, const float *cameraPositionData, bool fixedFog,
                                          const float *fogColor,
                                          std::vector<std::vector<VehicleParticleVertex>> &batches,
                                          std::vector<VehicleParticleTextureAddress> &textureAddresses,
                                          bool vdepPass, const std::array<float, 4> *clipPlane) {
    const std::size_t untexturedWaterBatch = scene_->materials.size();
    const glm::vec3 sortEye = glm::make_vec3(cameraPositionData);
    vk::DrawState &ds = MainState();
    const ParticlePassScope particlePassScope(ds);
    ds.UseProgram(vehicleParticleProgram_.program.get());
    const bool nativeParticleRaster = true;
    auto particleProjection = glm::make_mat4(viewProjectionData);
    if (nativeParticleRaster)
        for (std::size_t column = 0; column < 4; ++column)
            particleProjection[column][2] = .5f *
                    (particleProjection[column][2] + particleProjection[column][3]);
    ds.SetMatrix4(vehicleParticleProgram_.viewProjectionSlot, glm::value_ptr(particleProjection), 1, false);
    ds.Set(vehicleParticleProgram_.nativeRasterSlot, nativeParticleRaster);
    const auto viewport = ds.CurrentViewport();
    const std::int32_t particleViewport[4]{static_cast<std::int32_t>(viewport.x), static_cast<std::int32_t>(viewport.y),
                                           static_cast<std::int32_t>(viewport.width),
                                           static_cast<std::int32_t>(viewport.height)};
    ds.Set(vehicleParticleProgram_.inverseViewportSlot, 1.0f / static_cast<float>(std::max(particleViewport[2], 1)), 1.0f / static_cast<float>(std::max(particleViewport[3], 1)));
    ds.SetFloats(vehicleParticleProgram_.eyePositionSlot, cameraPositionData, 3u, 1);
    const glm::vec3 cameraBack = -glm::normalize(glm::cross(
            glm::make_vec3(cameraRightData), glm::make_vec3(cameraUpData)));
    ds.SetFloats(vehicleParticleProgram_.cameraBackSlot, glm::value_ptr(cameraBack), 3u, 1);
    ds.Set(vehicleParticleProgram_.fixedFogSlot, fixedFog ? true
                                                           : false);
    ds.Set(vehicleParticleProgram_.fixedFogEndSlot, NativeVehicleParticleFixedFogEnd);
    const glm::vec3 black(0.0f);
    ds.SetFloats(vehicleParticleProgram_.fogColorSlot, fogColor != nullptr ? fogColor : glm::value_ptr(black), 3u, 1);
    // A water capture's clip plane (D3D9 user clip plane 0, world space).
    ds.Set(vehicleParticleProgram_.clipEnabledSlot, clipPlane != nullptr);
    if (clipPlane != nullptr) ds.SetFloats(vehicleParticleProgram_.clipPlaneSlot, clipPlane->data(), 4u, 1);
    ds.ClipPlaneEnable(0, clipPlane != nullptr);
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
        if (vdepPass ? !VDepParticleMaterial(materialIndex)
                     : material && (IsRaceColorHiddenMaterial(*material) ||
                               (material->shaderVisibleId & 1u) == 0u ||
                               NativeMainShaderCategoryRejected(material->shaderVisibleId))) continue;
        if (const char *dumpTime = CACHED_GETENV("FOREVERVIEWER_PARTICLE_VERTEX_TIME_MS");
                dumpTime && std::strtoull(dumpTime, nullptr, 10) == state.timeMs) {
            if (const char *prefix = CACHED_GETENV("FOREVERVIEWER_PARTICLE_TEXTURE_DUMP"); prefix && material) {
                for (std::size_t i = 0; i < material->bitmaps.size(); ++i) {
                    const auto &binding = materials_.particleBitmapBindings[materialIndex][i];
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
                materials_.textureIndices.size()
                ? materials_.textureIndices[materialIndex] : -1;
        const bool hasTexture = textureIndex >= 0 &&
                static_cast<std::size_t>(textureIndex) < textures_.size();
        const auto address = textureAddresses[materialIndex];
        const vk::TextureId particleTexture = hasTexture ? textures_[static_cast<std::size_t>(textureIndex)].name : 0u;
        if (!hasTexture || !address.clampU) ds.SetTexture(vehicleParticleProgram_.textureSlot, particleTexture);
        else ds.SetTexture(vehicleParticleProgram_.textureSlot, particleTexture,
                           address.clampV ? vehicleParticle_.clampSampler : vehicleParticle_.lineSampler);
        ds.Set(vehicleParticleProgram_.hasTextureSlot, hasTexture ? true : false);
        ds.Set(vehicleParticleProgram_.d3dIsotropicLodSlot, hasTexture && address.d3dIsotropicLod
                            ? true : false);
        const vk::RingSpan particleVertices = ds.Stream(vertices.data(), vertices.size() * sizeof(VehicleParticleVertex));
        ds.Vertices() = vehicleParticle_.vertexInput;
        ds.Vertices().Binding(0u, particleVertices.buffer, particleVertices.offset, sizeof(VehicleParticleVertex));
        const auto requirements = material
                ? materials_.preparedShaderRequirements[materialIndex].value_or(material->shaderRequirementFlags)
                : 0x100u;
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
        const auto &registry = NativeAuthoredBuiltinRegistry();
        NativeWorldShaderInputs inputs;
        inputs.world = inputs.modelView = {1,0,0,0,1,0,0,0,1,0,0,0};
        inputs.eye = {sortEye.x, sortEye.y, sortEye.z};
        inputs.ambient = {mood_.ambientColor[0],mood_.ambientColor[1],mood_.ambientColor[2],1.0f};
        const float inv2 = 1.0f / std::sqrt(2.0f), inv6 = 1.0f / std::sqrt(6.0f);
        inputs.worldToClouds = {0,-inv2,inv2,2*inv6,inv6,-inv6,0,0,0,0,0,0};
        NativeWorldFixedState fixed;
        NativeWorldFixedState::AmbientLight ambient{1u,
                {mood_.ambientColor[0],mood_.ambientColor[1],mood_.ambientColor[2]}, 1.0f};
        NativeWorldFixedState::DirectionalLight direct{1u,
                {mood_.sunColor[0],mood_.sunColor[1],mood_.sunColor[2]},
                {mood_.doubleSidedLightColor[0],mood_.doubleSidedLightColor[1],mood_.doubleSidedLightColor[2]}};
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
            // Projected clouds: the mood's clouds function (the world's).
            if ((sampler.uvState & 0xffu) == 12u && materials_.cloudUvCaches[materialIndex].Value())
                sampler.xy = *materials_.cloudUvCaches[materialIndex].Value();
            for (std::size_t bitmapIndex = 0; bitmapIndex < material->bitmaps.size(); ++bitmapIndex) {
                const auto &bitmap = material->bitmaps[bitmapIndex];
                if (bitmap.shaderTextureApplyIndex != i) continue;
                sampler.bitmapFlags = bitmap.archivedFlags4c;
                sampler.bitmapFlags54 = bitmap.archivedFlags54.value_or(0u);
                const auto texture = materials_.particleBitmapBindings[materialIndex][bitmapIndex].texture;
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
                    ? materials_.effectiveShaderApplyFields[materialIndex].value_or(apply) : apply;
            stateInput.provenOutputAlphaAvailable = material &&
                    NativeWorldOutputAlphaAvailable(*material, requirements).value_or(false);
            stateInput.passIndex = passIndex;
            stateInput.viewportShadowQuality = options_.particleViewportShadowQuality;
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
            const std::uint8_t write = passState.colorWriteMask;
            ds.ColorMask((write & 1u) != 0u, (write & 2u) != 0u, (write & 4u) != 0u, (write & 8u) != 0u);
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
            ds.Set(vehicleParticleProgram_.alphaCompareSlot, passState.alphaTestEnabled ? passState.alpha.compare : 6);
            ds.Set(vehicleParticleProgram_.alphaReferenceSlot, passState.alpha.reference);
            ds.Set(vehicleParticleProgram_.fixedFogSlot, fixedFog && (requirements & 0x2000u));
            bool drawn = false;
            if (material && !material->shaderPasses.empty() && materials_.particleAuthoredPasses[materialIndex].empty())
                std::fprintf(stderr,"particle missing authored pass material=%zu vertices=%zu\n",materialIndex,vertices.size());
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
            if (material && passIndex < materials_.particleAuthoredPasses[materialIndex].size()) {
                const auto &authored = materials_.particleAuthoredPasses[materialIndex][passIndex];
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
                    // LightTrail PC3 reads the trail tangent as TangentU (LightTrailAddPartVerts); other
                    // particle shaders as TexCoord1.
                    const std::array<AuthoredVertexStream, 6> streams{{
                        {EPlugVDcl_Position,EPlugVDclType_Float3,particleVertices.buffer,sizeof(VehicleParticleVertex),particleVertices.offset+offsetof(VehicleParticleVertex,position)},
                        {EPlugVDcl_Color0,EPlugVDclType_Float4,particleVertices.buffer,sizeof(VehicleParticleVertex),particleVertices.offset+offsetof(VehicleParticleVertex,color)},
                        {EPlugVDcl_TexCoord0,EPlugVDclType_Float2,particleVertices.buffer,sizeof(VehicleParticleVertex),particleVertices.offset+offsetof(VehicleParticleVertex,uv)},
                        {EPlugVDcl_Normal,EPlugVDclType_Float3,particleVertices.buffer,sizeof(VehicleParticleVertex),particleVertices.offset+offsetof(VehicleParticleVertex,normal)},
                        {EPlugVDcl_TexCoord1,EPlugVDclType_Float3,particleVertices.buffer,sizeof(VehicleParticleVertex),particleVertices.offset+offsetof(VehicleParticleVertex,tangent)},
                        {EPlugVDcl_TangentU,EPlugVDclType_Float3,particleVertices.buffer,sizeof(VehicleParticleVertex),particleVertices.offset+offsetof(VehicleParticleVertex,tangent)}}};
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
                            const auto &binding = materials_.particleBitmapBindings[materialIndex][i];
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
            // A fixed-function material through its generated programs.
            if (!drawn && material && material->shaderPasses.empty() &&
                    materialIndex < materials_.particleFixedPasses.size() && materials_.particleFixedPasses[materialIndex]) {
                auto owner = nativeWorldResources_->Enter();
                auto &fixedPass = *materials_.particleFixedPasses[materialIndex];
                std::vector<std::uint32_t> indices(vertices.size());
                std::iota(indices.begin(), indices.end(), 0u);
                const vk::RingSpan indexSpan = ds.Stream(indices.data(), indices.size() * sizeof(std::uint32_t));
                const std::array<AuthoredVertexStream, 5> streams{{
                    {EPlugVDcl_Position,EPlugVDclType_Float3,particleVertices.buffer,sizeof(VehicleParticleVertex),particleVertices.offset+offsetof(VehicleParticleVertex,position)},
                    {EPlugVDcl_Color0,EPlugVDclType_Float4,particleVertices.buffer,sizeof(VehicleParticleVertex),particleVertices.offset+offsetof(VehicleParticleVertex,color)},
                    {EPlugVDcl_TexCoord0,EPlugVDclType_Float2,particleVertices.buffer,sizeof(VehicleParticleVertex),particleVertices.offset+offsetof(VehicleParticleVertex,uv)},
                    {EPlugVDcl_Normal,EPlugVDclType_Float3,particleVertices.buffer,sizeof(VehicleParticleVertex),particleVertices.offset+offsetof(VehicleParticleVertex,normal)},
                    {EPlugVDcl_TexCoord1,EPlugVDclType_Float3,particleVertices.buffer,sizeof(VehicleParticleVertex),particleVertices.offset+offsetof(VehicleParticleVertex,tangent)}}};
                AuthoredFixedPass::Draw draw;
                draw.inputs = &inputs;
                draw.streams = streams.data(); draw.streamCount = streams.size();
                draw.indices = indexSpan.buffer; draw.count = static_cast<std::uint32_t>(indices.size());
                draw.indexByteOffset = indexSpan.offset;
                draw.alphaTest = {passState.alphaTestEnabled
                        ? static_cast<std::uint32_t>(passState.alpha.compare + 2) : 8u,
                        static_cast<std::uint32_t>(std::lround(passState.alpha.reference * 255.0f)), 0u};
                draw.value = [&](const NativeAuthoredValueRequest &request, NativeAuthoredWords *words, std::size_t count) {
                    if (request.definition != 0u || count != 4u) return false;
                    auto projection = glm::make_mat4(viewProjectionData);
                    std::array<std::array<float, 4>, 4> rows;
                    const auto &mainCamera = vehicleParticle_.mainCamera;
                    if (std::memcmp(viewProjectionData, glm::value_ptr(mainCamera.viewProjection), sizeof(glm::mat4)) == 0) {
                        // The world's camera rows (the game's D3D clip rows, its
                        // own rounding): the marks then lie at the depth of the
                        // surfaces they mark.
                        const glm::mat4 clip = NativeVisualClipMatrix(mainCamera.nativeProjection, mainCamera.view,
                                                                      glm::mat4(1.0f), requirements, true);
                        for (std::size_t r = 0; r < 4; ++r) for (std::size_t c = 0; c < 4; ++c) rows[r][c] = clip[c][r];
                    } else {
                        for (std::size_t r = 0; r < 4; ++r) for (std::size_t c = 0; c < 4; ++c)
                            rows[r][c] = r == 2 ? 0.5f * (projection[c][2] + projection[c][3]) : projection[c][r];
                    }
                    std::memcpy(words, rows.data(), sizeof rows);
                    if (const char *dumpTime = CACHED_GETENV("FOREVERVIEWER_PARTICLE_VERTEX_TIME_MS");
                            dumpTime && std::strtoull(dumpTime, nullptr, 10) == state.timeMs)
                        std::fprintf(stderr, "particle camera rows %.9g,%.9g,%.9g,%.9g %.9g,%.9g,%.9g,%.9g "
                                     "%.9g,%.9g,%.9g,%.9g %.9g,%.9g,%.9g,%.9g\n",
                                     rows[0][0], rows[0][1], rows[0][2], rows[0][3], rows[1][0], rows[1][1], rows[1][2],
                                     rows[1][3], rows[2][0], rows[2][1], rows[2][2], rows[2][3], rows[3][0], rows[3][1],
                                     rows[3][2], rows[3][3]);
                    return true;
                };
                // A layer's bitmap: the material's bitmap the layer applies.
                const auto bindingOf = [&](std::uint32_t layer) -> const ParticleBitmapBinding * {
                    for (std::size_t i = 0; i < material->bitmaps.size(); ++i)
                        if (material->bitmaps[i].shaderTextureApplyIndex == layer &&
                                materials_.particleBitmapBindings[materialIndex][i].texture >= 0)
                            return &materials_.particleBitmapBindings[materialIndex][i];
                    return nullptr;
                };
                draw.texture = [&](const NativeAuthoredSampler &, std::uint32_t layer, CPlugBitmapAddress &)
                        -> std::optional<AuthoredShaderTextureBinding> {
                    const auto *binding = bindingOf(layer);
                    if (!binding) return {};
                    return AuthoredShaderTextureBinding{0u, textures_[static_cast<std::size_t>(binding->texture)].name,
                                                        binding->sampler};
                };
                draw.flippedRows = [&](std::uint32_t layer) {
                    for (std::size_t i = 0; i < material->bitmaps.size(); ++i) {
                        const auto &binding = materials_.particleBitmapBindings[materialIndex][i];
                        if (material->bitmaps[i].shaderTextureApplyIndex != layer || binding.texture < 0) continue;
                        return NativeBitmapIsDds(material->bitmaps[i]) &&
                                !textures_[static_cast<std::size_t>(binding.texture)].nativeDxtRows;
                    }
                    return false;
                };
                std::string diagnostic;
                NativeMainRasterScope raster(ds, true, particleViewport[2], particleViewport[3]);
                drawn = fixedPass.UpdateUvFunctions(shaderFunctionAdapterTimeMs_, &diagnostic) &&
                        fixedPass.DrawElements(draw, &diagnostic);
                if (!drawn) std::fprintf(stderr, "particle fixed draw material=%zu: %s\n", materialIndex, diagnostic.c_str());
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
                    ds.SetInts(vehicleParticleProgram_.stageOpsSlot, ops.data(), 4u, 1u, element);
                    const auto result = static_cast<std::int32_t>(stage->result);
                    ds.SetInts(vehicleParticleProgram_.stageResultSlot, &result, 1u, 1u, element);
                    const auto generator = application.generatedUv & 255u;
                    const std::int32_t generated = generator != 0u;
                    ds.SetInts(vehicleParticleProgram_.stageGeneratedSlot, &generated, 1u, 1u, element);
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
                    ds.SetFloats(vehicleParticleProgram_.stageUvRowsSlot, reinterpret_cast<const float *>(rows), 4u, 2u,
                                 element * 2u);
                    ParticleBitmapBinding binding;
                    for (std::size_t j = 0; j < material->bitmaps.size(); ++j)
                        if (material->bitmaps[j].shaderTextureApplyIndex == i) binding = materials_.particleBitmapBindings[materialIndex][j];
                    ds.SetTexture(vehicleParticleProgram_.stageTexturesSlot,
                                  binding.texture >= 0 ? textures_[binding.texture].name : 0u, binding.sampler, element);
                    const std::int32_t hasTexture = binding.texture >= 0;
                    ds.SetInts(vehicleParticleProgram_.stageHasTextureSlot, &hasTexture, 1u, 1u, element);
                    const std::int32_t isotropic = binding.d3dIsotropicLod;
                    ds.SetInts(vehicleParticleProgram_.stageD3dIsotropicLodSlot, &isotropic, 1u, 1u, element);
                    ds.SetFloats(vehicleParticleProgram_.stageLodBiasSlot, &binding.lodBias, 1u, 1u, element);
                    ++count;
                }
                ds.Set(vehicleParticleProgram_.stageCountSlot, static_cast<std::int32_t>(count));
                const auto factor = material ? material->shaderTextureOperationConstant : 0xffffffffu;
                ds.Set(vehicleParticleProgram_.textureFactorSlot, ((factor >> 16u) & 255u) / 255.0f, ((factor >> 8u) & 255u) / 255.0f, (factor & 255u) / 255.0f, (factor >> 24u) / 255.0f);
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
    ds.ColorMask(true, true, true, true);
    ds.BlendEquation(VK_BLEND_OP_ADD);
    ds.DepthWrite(true);
    ds.UseProgram(worldProgram_.program.get());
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
    // The VDep pass writes alpha only, and records while other slots may be
    // open: resolving the light-map colours there would wait for the GPU
    // mid-frame.
    if (renderPass != VehicleParticleRenderPass::VDep) ResolveLightFromMapColors();
    if (!scene_ || scene_->vehicleParticleEmitters.empty() ||
        scene_->vehicleParticleModels.empty()) {
        return;
    }
    const bool simulationPrepared = simulationAlreadyPrepared ||
            (vehicle_.explicitParticlePresentationHistory &&
             renderPass != VehicleParticleRenderPass::All) ||
            ConsumeVehicleParticlePreparedDraw(
                    &vehicleParticle_.preparedDrawCount) ||
            vehicleParticle_.timeline.HasPresentationAt(state.timeMs);
    const auto &cachedEmitterState =
            emitterState != nullptr ? *emitterState : state;
    if (!simulationPrepared) {
        if (!SimulateVehicleParticles(state, emitterState, cachedEmitterState, deferDistanceReactivation, geometryTimeMs))
            return;
        // The leaves update after the frame's births, on the same stream.
        vehicleParticle_.fallingLeafFrame.birthsFrame = vehicleParticle_.fallingLeafFrame.frame;
        RunFallingLeafUpdates(false);
    }

    const bool beforeDirectionalReceiver =
            renderPass == VehicleParticleRenderPass::BeforeDirectionalReceiver;
    const bool hasPriorPreparation =
            vehicleParticle_.priorPreparedPresentationTimeMs.has_value();
    const auto &renderParticles = NativeVehicleParticleDrawState(
            beforeDirectionalReceiver, hasPriorPreparation,
            vehicleParticle_.priorPreparedParticles, vehicleParticle_.particles);
    const std::uint64_t currentPresentationTimeMs =
            vehicleParticle_.timeline.RenderPreparationTimeMs(state.timeMs);
    const std::uint64_t priorPreparedPresentationTimeMs =
            vehicleParticle_.priorPreparedPresentationTimeMs.value_or(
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
                                             materials_.textureIndices.size()
                                     ? materials_.textureIndices[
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
    const std::size_t untexturedWaterBatch = scene_->materials.size();
    // Paint passes are sequential on the builder. Reuse capacity, rebuilding
    // all particle pointers and draw state for every paint.
    static thread_local std::vector<std::vector<VehicleParticleVertex>> batches;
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
            if ((renderPass == VehicleParticleRenderPass::VDep) != VDepParticleMaterial(type.materialIndex)) continue;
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
                        &vehicleParticle_.spriteSortOrder))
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
        if ((renderPass == VehicleParticleRenderPass::VDep) != VDepParticleMaterial(type.materialIndex)) continue;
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
                // The flat ribbon (LightTrail-style quads, 2 points) runs from
                // the emitter's left to its right, so its quads face up under
                // the material's culling; U still grows from the right edge.
                current.points[0] = center - axisX * sizeX;
                current.points[1] = center + axisX * sizeX;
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
                    float u0 = static_cast<float>(face) / uvDivisor;
                    float u1 = static_cast<float>(face + 1u) /
                            uvDivisor;
                    if (type.renderKind == 7u) { u0 = 1.0f - u0; u1 = 1.0f - u1; }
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
    DrawVehicleParticleBatches(state, viewProjectionData, cameraRightData, cameraUpData, cameraPositionData, fixedFog,
                               fogColor, batches, textureAddresses, renderPass == VehicleParticleRenderPass::VDep);
}

// The VDep target's shader filter selects a particle material by the bits it
// requires (GrassMarkFenceIntens: 0x809 against 0x800); no main-view particle
// material carries them.
bool Renderer::VDepParticleMaterial(std::size_t materialIndex) const {
    const std::uint32_t selected = vdep_.visibleFilters[3];
    return selected != 0u && materialIndex < scene_->materials.size() &&
            (scene_->materials[materialIndex].shaderVisibleId & selected) == selected;
}

}  // namespace foreverviewer
