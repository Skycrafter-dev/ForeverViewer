#include "app/viewer/block_skin_images.h"
#include "app/viewer/cloud_composition.h"
#include "app/viewer/draw/material_helpers.h"
#include "app/viewer/draw/material_samplers.h"
#include "app/viewer/draw/render_targets.h"
#include "app/viewer/draw/texture_upload.h"
#include "app/viewer/draw/world_vertex_layout.h"
#include "app/viewer/frame/frame_clock.h"
#include "app/viewer/frame/instance_table.h"
#include "app/viewer/installed_user_content.h"
#include "app/viewer/lighting/local_lights.h"
#include "app/viewer/load_parallel.h"
#include "app/viewer/material_mood.h"
#include "app/viewer/mood_image_binding.h"
#include "app/viewer/native_bay_interior.h"
#include "app/viewer/native_bink_texture.h"
#include "app/viewer/native_directional_body.h"
#include "app/viewer/native_directional_shadow.h"
#include "app/viewer/native_dxt_texture.h"
#include "app/viewer/native_height_effects_texture.h"
#include "app/viewer/native_height_normal_texture.h"
#include "app/viewer/native_jpeg_texture.h"
#include "app/viewer/native_lightmap_layout.h"
#include "app/viewer/native_packed_geometry.h"
#include "app/viewer/native_render_device.h"
#include "app/viewer/native_scene_fx_graph.h"
#include "app/viewer/native_scene_fx_runtime.h"
#include "app/viewer/native_scene_texture.h"
#include "app/viewer/native_shader_pass_samplers.h"
#include "app/viewer/native_shader_uv.h"
#include "app/viewer/native_shadow_caster_cache.h"
#include "app/viewer/native_shadow_caster_scene.h"
#include "app/viewer/native_specular_lut_texture.h"
#include "app/viewer/native_surface_sampler.h"
#include "app/viewer/native_tga_texture.h"
#include "app/viewer/native_tunnel_reflection.h"
#include "app/viewer/native_untextured_vertex_material.h"
#include "app/viewer/native_vehicle_shadow.h"
#include "app/viewer/native_visual_projection.h"
#include "app/viewer/native_world_local_prelight.h"
#include "app/viewer/native_world_prelight.h"
#include "app/viewer/native_world_split_prelight.h"
#include "app/viewer/native_world_sprite.h"
#include "app/viewer/native_world_vertex_octree.h"
#include "app/viewer/parity_display.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer.h"
#include "app/viewer/renderer_mesh.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/renderer_texture.h"
#include "app/viewer/scene/installed_assets.h"
#include "app/viewer/shadows/shadow_caster_record.h"
#include "app/viewer/standalone_lightmap_baker.h"
#include "app/viewer/vdep_fence.h"
#include "app/viewer/vehicle/car_hologram.h"
#include "app/viewer/vehicle/vehicle_particle_types.h"
#include "app/viewer/vehicle_flare_composition.h"
#include "app/viewer/vehicle_light_from_map.h"
#include "app/viewer/world_light_binding.h"
#include "app/vk/load_profile.h"
#include "engine/physics/geometry/geometry_helpers.h"
#include "engine/rendering/native_directional_flare.h"
#include "engine/rendering/native_shadow_factor.h"
#include "engine/resources/plug_file_img.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/config/directional_scene_light_gbx_reader.h"
#include "format/config/light_map_mood_gbx_reader.h"
#include "format/config/points_in_sphere_gbx_reader.h"
#include "format/config/system_config_display_gbx_reader.h"
#include "format/config/weather_light_gbx_reader.h"
#include "format/effects/colors_gbx_reader.h"
#include "format/effects/depth_of_field_gbx_reader.h"
#include "format/materials/dds_image.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/materials/skin_material_remap_catalog.h"
#include "format/materials/tga_image.h"
#include "format/pack/block_info_catalog/decoration_mood_lighting.h"
#include "format/pack/installed/installed_pack_session.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/static_scene_archive_loader.h"

#ifdef FOREVERVIEWER_AUTHORED_SHADERS
#include "app/viewer/authored_prelight.h"
#include "app/viewer/authored_tselfi.h"
#include "app/viewer/authored_world_pass.h"
#include "engine/resources/system_fid_parameter_types.h"
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <limits>
#include <map>
#include <mutex>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

namespace {
// A sampler the projected-cloud generator (mode 12) feeds.
template <typename Bitmap>
bool NativeCloudUvSampler(const Bitmap &bitmap, const char *name) {
    return bitmap.samplerName == name && bitmap.generatedUv &&
            NativeShaderUvGenerateMode(*bitmap.generatedUv) == 12u;
}
}  // namespace

bool Renderer::UploadScene(
        sandbox::PhysicsSandboxRenderSceneHandle scene,
        const assets::Provider &files,
        const std::string &environment,
        const std::string &vehicleEnvironment,
        const std::string &mood,
        const std::string &mapName,
        const std::string &mapAuthor,
        const std::string &challengeUid,
        const std::string &vehicleSkinPath,
        const std::string &ghostVehicleSkinPath,
        const std::string &avatarPath,
        std::string *error) {
    // A new scene: the resident windows' trial again.
    residentChoice_.decided = false;
    residentChoice_.slower = false;
    residentChoice_.frame = 0u;
    residentChoice_.trialStart = 0u;
    for (auto &samples : residentChoice_.samples) samples.clear();
    if (!scene) {
        if (error != nullptr) {
            *error = "render scene is empty";
        }
        return false;
    }
    // The upload reads a few dozen files from the same installed packs.
    const InstalledPackSession packSession;
    LoadMarks loadMarks("upload");
    // Pipelines earlier runs made with the programs built so far are made on
    // the other cores while the scene uploads; FinishPipelinePrewarm makes
    // the rest (FOREVERVIEWER_PIPELINE_PREWARM=0 turns both off).
    std::future<std::size_t> earlyPipelines = StartPipelinePrewarm();
    std::string moodName = mood;
    while (!moodName.empty() &&
           std::isspace(static_cast<unsigned char>(moodName.back()))) {
        moodName.pop_back();
    }
    const std::size_t moodStart = static_cast<std::size_t>(std::distance(
            moodName.begin(), std::find_if(
                    moodName.begin(), moodName.end(), [](unsigned char c) {
                        return !std::isspace(c);
                    })));
    moodName.erase(0u, moodStart);
    const assets::GameFile gameData(files, assets::Area::GameData);
    // The mood and skin passes below adjust the scene. A caller handing over
    // its only reference spares a copy of hundreds of megabytes of textures.
    std::shared_ptr<sandbox::PhysicsSandboxRenderScene> configuredScene =
            scene.use_count() == 1
            ? std::const_pointer_cast<sandbox::PhysicsSandboxRenderScene>(
                      std::move(scene))
            : std::make_shared<sandbox::PhysicsSandboxRenderScene>(*scene);
    ApplyMaterialMood(configuredScene.get(),
                      moodName == "Sunset" || moodName == "Night");
    ApplyInstalledMoodLightRemapping(
            configuredScene.get(), files,
            environment, environment, moodName);
    ApplyInstalledBlockSkinImages(configuredScene.get(), files);
    for (auto &material : configuredScene->materials) {
        if (NativeBayInteriorHasOpaqueState(material)) material.transparent = false;
    }
    const char *systemConfigOverride = parityDisplayTarget_ ? nullptr :
            CACHED_GETENV("FOREVERVIEWER_SYSTEM_CONFIG");
    std::vector<unsigned char> systemConfigBytes;
    const bool systemConfigRead = systemConfigOverride != nullptr
            ? ReadFileBytes(std::filesystem::path(systemConfigOverride), &systemConfigBytes)
            : ReadFileBytes(ResolveUserContent(files, "Config\\Default.SystemConfig.Gbx"),
                            &systemConfigBytes);
    forevervalidator::config::SystemConfigDisplay systemDisplay;
    std::string systemConfigError;
    // The parity target pins every rendering setting, so an install whose
    // player never ran the game (no profile yet) renders the same.
    const bool defaultSystemConfig = !systemConfigRead && systemConfigOverride == nullptr;
    if (!defaultSystemConfig &&
        (!systemConfigRead ||
         !forevervalidator::config::DecodeSystemConfigDisplayGbx(
                 systemConfigBytes.data(), systemConfigBytes.size(),
                 &systemDisplay, &systemConfigError))) {
        if (error != nullptr) {
            *error = "active TMUF system display config could not be decoded";
            if (!systemConfigError.empty()) {
                *error += ": " + systemConfigError;
            }
        }
        return false;
    }
    if (systemConfigOverride == nullptr) ApplyParityDisplayTarget(systemDisplay);
    // The decoration shows its "Low" tree below the High background quality.
    if (systemDisplay.backgroundQuality < 2u) {
        for (auto &instance : configuredScene->instances) {
            if (instance.backgroundBranch == 1u) instance.visible = false;
            if (instance.backgroundBranch == 2u) instance.visible = instance.backgroundBranchVisible;
        }
    }
    scene_ = configuredScene;
    ++sceneGeneration_;
    {
        std::vector<RaceHologramOverlay::Vertex> vertices;
        std::vector<std::uint32_t> indices;
        BuildCarHologram(*scene_, vertices, indices);
        raceHolograms_.SetCarMesh(vertices, indices);
    }
    shadowStaticKey_.clear();
    shadowCasterCandidatesReady_ = false;
    shadowCasterCandidatesSorted_ = false;
    for (auto &key : shadowBuiltKeys_) key.clear();
    for (auto &key : shadowRecordKeys_) key.clear();
    for (auto &records : shadowCasterRecords_) records.clear();
    for (auto &builds : shadowRecordBuilds_) ++builds;
    shadowBaseLists_.clear();
    shadowBaseOthersKey_.clear();
    shadowBaseStaticKey_.clear();
    for (auto &casters : shadowBuiltCasters_) casters.clear();
    worldShadowCasterCache_ = NativeShadowCasterCache::Build(scene_->vpackerHistory);
    directionalShadowBias_ = NativeDefaultDirectionalShadowBias(environment);
    // Occlusion queries are taken from each frame's pool as flares draw.
    directionalFlareState_ = {};
    vehicleFlareStates_.clear();
    flarePresentation_.Reset();
    vehicleFlareStates_.resize(scene_->lights.size());
    ghostVehicleFlareStates_.clear();
    ghostVehicleFlareStates_.resize(scene_->lights.size());
    if (CACHED_GETENV("FOREVERVIEWER_FLARE_DIAGNOSTICS") != nullptr) {
        for (std::size_t index = 0u; index < scene_->lights.size(); ++index) {
            const auto &light = scene_->lights[index];
            std::fprintf(stderr,
                         "flare light[%zu] vehicle=%u visible=%u night=%u "
                         "lod=%u flags=%08x size=%g bias=%g max=%g "
                         "facing=%g intensity=%g flareIntensity=%g "
                         "position=%g,%g,%g "
                         "direction=%g,%g,%g bitmap=%s source=%s\n",
                         index, light.dynamicVehicle ? 1u : 0u,
                         light.visible ? 1u : 0u,
                         light.nightOnly ? 1u : 0u, light.lodLevel,
                         light.flags, light.flareSize, light.flareZBias,
                         light.flareMaximumDistance,
                         light.flareFacingCosine, light.intensity,
                         light.flareIntensity,
                         light.position.x, light.position.y, light.position.z,
                         light.direction.x, light.direction.y,
                         light.direction.z, light.flareBitmapPath.c_str(),
                         light.sourcePath.c_str());
        }
    }
    lastVehicleFlareFrameTime_.reset();
    prestartFlareFirstInterfaceTimeMs_.reset();
    prestartFlareLastInterfaceTimeMs_.reset();
    prestartFlareHistoryPending_ = false;
    vehicleVisualRandomState_ = 1u;
    vehicleParticleRandomState_ = vehicleParticleInitialRandomState_;
    vehicleParticleBirthSequence_ = 0u;
    vehicleParticleTimeline_.Reset();
    vehicleWaterPresentation_.Reset();
    vehicleParticlePreparedDrawCount_ = 0u;
    vehicleParticleLightingPrepared_ = false;
    vehicleParticlePublishedCachedEmitterLightFromMapColors_.reset();
    deferredVehicleParticlePresentations_.clear();
    deferredVehicleParticleEmitterPresentations_.clear();
    deferredVehicleParticleDistanceReactivationDeferrals_.clear();
    deferredVehicleParticleGeometryTimes_.clear();
    deferredVehicleParticlePreparedDrawCount_ = 0u;
    vehicleParticlePriorPreparedParticles_.clear();
    vehicleParticlePriorPreparedPresentationTimeMs_.reset();
    vehicleParticles_.clear();
    vehicleParticleEmissionAccumulators_.assign(
            scene_->vehicleParticleEmitters.size(), {});
    vehicleParticleEmitterLastPositions_.assign(
            scene_->vehicleParticleEmitters.size(), {});
    vehicleParticleEmitterLastEmissionTimes_.assign(
            scene_->vehicleParticleEmitters.size(), {});
    vehicleParticleEmitterScheduleStates_.assign(
            scene_->vehicleParticleEmitters.size(), {});
    vehicleParticleGroupNextSlots_.assign(
            scene_->vehicleParticleModels.size(), {});
    vehicleParticleGroupBirthSequences_.assign(
            scene_->vehicleParticleModels.size(), 0u);
    vehicleParticleEmitterBirthSequences_.assign(
            scene_->vehicleParticleEmitters.size(), 0u);
    for (std::size_t modelIndex = 0u;
         modelIndex < scene_->vehicleParticleModels.size(); ++modelIndex) {
        vehicleParticleGroupNextSlots_[modelIndex].assign(
                scene_->vehicleParticleModels[modelIndex].particleTypes.size(),
                0u);
    }
    // Native Stadium/Sunset supplies IsNight=1 to CPlugTreeLight, as observed
    // from the live candidate buffer for the night-only checkpoint lights.
    moodIsNight_ = moodName == "Sunset" || moodName == "Night";
    // Sunset keeps the opponent trail's default red, but actual Race samples
    // show that it still supplies the idle 0.5 input to CarRearLight.
    vehicleNightLightsEnabled_ = moodName == "Night";
    vehicleRearRunningLightEnabled_ =
            VehicleRearRunningLightEnabled(moodName);
    // CGameCtnDecoration pushes that same IsNight parameter while loading the
    // vehicle tree. It selects the RGB LightFromMap shader permutation for
    // every vehicle environment, not a Stadium-specific material path.
    vehicleRgbLightFromMap_ = moodIsNight_;
    vehicleLightFromMapAdMapping_[0] = 1.0f;
    vehicleLightFromMapAdMapping_[1] = 1.0f;
    vehicleLightFromMapAdMapping_[2] = 0.0f;
    vehicleLightFromMapAdMapping_[3] = 0.0f;
    bool hasVehicleLightFromMapAdMapping = false;
    for (const auto &material : scene_->materials) {
        for (const auto &bitmap : material.bitmaps) {
            if (!bitmap.lightFromMapAmbientDiffuseRange ||
                !bitmap.lightFromMapDynamicRange) {
                continue;
            }
            const VehicleLightFromMapScaleAdTransDa mapping =
                    BuildVehicleLightFromMapAdMapping(
                            *bitmap.lightFromMapAmbientDiffuseRange,
                            *bitmap.lightFromMapDynamicRange);
            vehicleLightFromMapAdMapping_[0] = mapping.ambientScale;
            vehicleLightFromMapAdMapping_[1] = mapping.directionalScale;
            vehicleLightFromMapAdMapping_[2] =
                    mapping.directionalTranslation;
            vehicleLightFromMapAdMapping_[3] = mapping.ambientTranslation;
            hasVehicleLightFromMapAdMapping = true;
            break;
        }
        if (hasVehicleLightFromMapAdMapping) break;
    }
    directionalBodyEnabled_ = false;
    directionalFlareEnabled_ = false;
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr, "viewer mood=%s night=%u rgb-light-map=%u\n",
                     moodName.c_str(), moodIsNight_ ? 1u : 0u,
                     vehicleRgbLightFromMap_ ? 1u : 0u);
        std::fprintf(stderr,
                     "viewer vehicle light-map AD=%g,%g,%g,%g\n",
                     vehicleLightFromMapAdMapping_[0],
                     vehicleLightFromMapAdMapping_[1],
                     vehicleLightFromMapAdMapping_[2],
                     vehicleLightFromMapAdMapping_[3]);
    }
    if (const char *value = RenderDiagnostics::Get().instanceInfo) {
        const std::size_t index = static_cast<std::size_t>(
                std::strtoull(value, nullptr, 10));
        if (index < scene_->instances.size()) {
            const auto &instance = scene_->instances[index];
            const auto *material = instance.materialIndex <
                            scene_->materials.size()
                    ? &scene_->materials[instance.materialIndex] : nullptr;
            std::fprintf(stderr,
                         "viewer instance[%zu] mesh=%u material=%u purpose=%u "
                         "layer=%u lod=%u lodFar=%g visible=%d visibleId=%08x vehicle=%d "
                         "translation=%g,%g,%g "
                         "basis=%g,%g,%g:%g,%g,%g:%g,%g,%g "
                         "block=%s object=%s descriptor=%s "
                         "source=%s model=%s shader=%s\n",
                         index, instance.meshIndex, instance.materialIndex,
                         static_cast<unsigned>(instance.purpose),
                         static_cast<unsigned>(instance.renderLayer),
                         instance.lodLevel, instance.lodFarDistance,
                         instance.visible ? 1 : 0,
                         instance.visibleId,
                         instance.dynamicVehicle ? 1 : 0,
                         instance.worldTransform.translation.x,
                         instance.worldTransform.translation.y,
                         instance.worldTransform.translation.z,
                         instance.worldTransform.basisX.x,
                         instance.worldTransform.basisX.y,
                         instance.worldTransform.basisX.z,
                         instance.worldTransform.basisY.x,
                         instance.worldTransform.basisY.y,
                         instance.worldTransform.basisY.z,
                         instance.worldTransform.basisZ.x,
                         instance.worldTransform.basisZ.y,
                         instance.worldTransform.basisZ.z,
                         instance.provenance.blockName.c_str(),
                         instance.provenance.sceneObjectId.c_str(),
                         instance.provenance.descriptorPath.c_str(),
                         material ? material->sourcePath.c_str() : "",
                         material ? material->modelPath.c_str() : "",
                         material ? material->shaderPath.c_str() : "");
            for (const auto &binding : instance.mipBindings) {
                if (binding.selectorIndex >= scene_->mipSelectors.size()) {
                    std::fprintf(stderr,
                                 "viewer instance[%zu] mip selector=%u level=%u invalid\n",
                                 index, binding.selectorIndex, binding.level);
                    continue;
                }
                const auto &selector =
                        scene_->mipSelectors[binding.selectorIndex];
                std::fprintf(stderr,
                             "viewer instance[%zu] mip selector=%u level=%u bounds=%u "
                             "minimum=%g,%g,%g maximum=%g,%g,%g far=",
                             index, binding.selectorIndex, binding.level,
                             selector.hasBounds ? 1u : 0u,
                             selector.boundsMin.x, selector.boundsMin.y,
                             selector.boundsMin.z, selector.boundsMax.x,
                             selector.boundsMax.y, selector.boundsMax.z);
                for (float distance : selector.levelFarDistances) {
                    std::fprintf(stderr, "%g,", distance);
                }
                std::fputc('\n', stderr);
            }
        }
    }
    if (RenderDiagnostics::Get().diagnostics) {
        std::vector<std::size_t> materialUseCounts(scene_->materials.size());
        std::vector<std::size_t> visibleMaterialUseCounts(
                scene_->materials.size());
        std::vector<std::size_t> firstMaterialInstances(
                scene_->materials.size(), scene_->instances.size());
        for (std::size_t instanceIndex = 0u;
             instanceIndex < scene_->instances.size(); ++instanceIndex) {
            const auto &instance = scene_->instances[instanceIndex];
            if (instance.materialIndex >= scene_->materials.size()) continue;
            ++materialUseCounts[instance.materialIndex];
            if (instance.visible) {
                ++visibleMaterialUseCounts[instance.materialIndex];
            }
            firstMaterialInstances[instance.materialIndex] = std::min(
                    firstMaterialInstances[instance.materialIndex],
                    instanceIndex);
        }
        for (std::size_t materialIndex = 0u;
             materialIndex < scene_->materials.size(); ++materialIndex) {
            const auto &material = scene_->materials[materialIndex];
            if (materialUseCounts[materialIndex] == 0u ||
                !material.sourcePath.empty() || !material.modelPath.empty() ||
                !material.shaderPath.empty() || material.hasGenericMaterial) {
                continue;
            }
            const std::size_t first = firstMaterialInstances[materialIndex];
            const auto &instance = scene_->instances[first];
            std::fprintf(stderr,
                         "viewer unresolved material[%zu] instances=%zu "
                         "visible=%zu first=%zu block=%s object=%s "
                         "descriptor=%s\n",
                         materialIndex, materialUseCounts[materialIndex],
                         visibleMaterialUseCounts[materialIndex], first,
                         instance.provenance.blockName.c_str(),
                         instance.provenance.sceneObjectId.c_str(),
                         instance.provenance.descriptorPath.c_str());
        }
    }
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr,
                     "display config: shadow=%u lightmap=%u compute=%u lightFromMap=%u texture=%u shader=%u "
                     "aniso=%u vehicle=%u particles=%u post=%u postEffects=%d bloom=%d colors=%d motionBlur=%d "
                     "aa=%u water=%d/%d treeHq=%d zclip=%u detail=%g\n",
                     systemDisplay.shadowQuality, systemDisplay.lightMapQuality, systemDisplay.lightMapCompute,
                     systemDisplay.lightFromMap, systemDisplay.textureQuality, systemDisplay.shaderQuality,
                     systemDisplay.anisotropicFilterQuality, systemDisplay.vehicleQuality,
                     systemDisplay.vehicleParticleQuality, systemDisplay.postProcessQuality,
                     systemDisplay.postProcessEffects ? 1 : 0, systemDisplay.bloom ? 1 : 0,
                     systemDisplay.colorEffects ? 1 : 0, systemDisplay.motionBlur ? 1 : 0,
                     systemDisplay.antiAliasQuality, systemDisplay.waterGeometry ? 1 : 0,
                     systemDisplay.stadiumWaterGeometry ? 1 : 0, systemDisplay.treeAlwaysHighQuality ? 1 : 0,
                     systemDisplay.zClipMode, systemDisplay.geometryDetailScale);
    }
    worldShadowMapsEnabled_ =
            NativeWorldShadowMapsEnabled(systemDisplay.shadowQuality);
    directionalVehicleShadowProjectorEnabled_ =
            UsesDirectionalVehicleShadowProjector(
                    systemDisplay.shadowQuality);
    vehicleContactShadowProjectorEnabled_ =
            UsesVehicleContactShadowProjector(systemDisplay.shadowQuality);
    directionalVehicleShadowLayerCount_ =
            NativeDirectionalVehicleShadowLayerCount(
                    systemDisplay.shadowQuality);
    waterGeometry_ = systemDisplay.WaterGeometryEnabled(environment == "Stadium");
    positionalVehicleShadowProjectorsEnabled_ =
            UsesPositionalVehicleShadowProjectors(
                    systemDisplay.shadowQuality);
    positionalVehicleShadowFaded_ =
            UsesFadedPositionalVehicleShadowProjectors(
                    systemDisplay.shadowQuality);
    const bool postProcessCapable = systemDisplay.postProcessEffects;
    postEffectsEnabled_ = postProcessCapable &&
            CACHED_GETENV("FOREVERVIEWER_DISABLE_POST") == nullptr;
    colorsEffectsEnabled_ = systemDisplay.colorEffects ||
            CACHED_GETENV("FOREVERVIEWER_FORCE_COLORS") != nullptr;
    // Bloom follows the selected profile/target, independently of authored
    // additive lamp-flare sprites.
    bloomEnabled_ = systemDisplay.bloom ||
            CACHED_GETENV("FOREVERVIEWER_FORCE_BLOOM") != nullptr;
    // Enabled modes still require a LightFromMap resource in the selected
    // local vehicle shader; check that owner after visual selection below.
    lightFromMapEnabled_ =
            systemDisplay.LightFromMapAppliesToLocalVehicle();
    textureMipSkipCount_ = 3u - systemDisplay.textureQuality;
    hemiSpecTargetSize_ = static_cast<std::int32_t>(systemDisplay.HemiSpecTargetSize());
    gpu_->DestroyTexture(hemiSpecTexture_);
    hemiSpecTexture_ = CreateRenderTexture(*gpu_, VK_FORMAT_R8G8B8A8_UNORM,
                                           static_cast<std::uint32_t>(hemiSpecTargetSize_),
                                           static_cast<std::uint32_t>(hemiSpecTargetSize_), VK_FILTER_LINEAR,
                                           VK_SAMPLER_ADDRESS_MODE_REPEAT, "hemisphere specular");
    cloudLightOccTargetSize_ = static_cast<int>(
            systemDisplay.CloudLightOccTargetSize());
    // CPlugBitmapRenderLightOcc starts from a 256-square render bitmap and
    // applies at most two launcher texture-quality mip skips. Native captures
    // expose 64 at low quality and 256 for the active quality-three profile.
    gpu_->DestroyTexture(cloudLightOccTexture_);
    cloudLightOccTexture_ = CreateRenderTexture(*gpu_, VK_FORMAT_A2B10G10R10_UNORM_PACK32,
                                                static_cast<std::uint32_t>(cloudLightOccTargetSize_),
                                                static_cast<std::uint32_t>(cloudLightOccTargetSize_),
                                                VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                                "cloud light occlusion");
    anisotropicSampleCount_ = systemDisplay.AnisotropicSampleCount();
    treeMipScaleZ_ = systemDisplay.geometryDetailScale;
    // The launcher exposes fixed Z-clip in stadium blocks. A block is 32 m;
    // mode 0 is Fixed, mode 1 is Auto, and mode 2 disables adaptive clipping.
    if (CACHED_GETENV("FOREVERVIEWER_MIP_DIAGNOSTICS") != nullptr) {
        std::array<std::size_t, 8u> levelCounts{};
        std::size_t larger = 0u;
        std::size_t missingBounds = 0u;
        std::size_t boundVehicleInstances = 0u;
        for (const auto &selector : scene_->mipSelectors) {
            const std::size_t count = selector.levelFarDistances.size();
            if (count < levelCounts.size()) {
                ++levelCounts[count];
            } else {
                ++larger;
            }
            if (!selector.hasBounds) {
                ++missingBounds;
            }
        }
        for (const auto &instance : scene_->instances) {
            if (instance.dynamicVehicle && !instance.mipBindings.empty()) {
                ++boundVehicleInstances;
            }
        }
        std::fprintf(stderr,
                     "viewer mip selectors=%zu levels="
                     "0:%zu,1:%zu,2:%zu,3:%zu,4:%zu,5:%zu,6:%zu,7:%zu,8+:%zu "
                     "missingBounds=%zu vehicleInstances=%zu scaleZ=%g\n",
                     scene_->mipSelectors.size(), levelCounts[0],
                     levelCounts[1], levelCounts[2], levelCounts[3],
                     levelCounts[4], levelCounts[5], levelCounts[6],
                     levelCounts[7], larger, missingBounds,
                     boundVehicleInstances, treeMipScaleZ_);
    }
    vehicleParticleQuality_ = systemDisplay.vehicleParticleQuality;
    activeVehicleVisualIndex_ = 0u;
    for (std::size_t index = 0u;
         index < scene_->vehicleVisualQualities.size(); ++index) {
        if (scene_->vehicleVisualQualities[index] ==
            systemDisplay.vehicleQuality) {
            activeVehicleVisualIndex_ = static_cast<std::uint32_t>(index);
            break;
        }
    }
    if (const char *overrideIndex =
                CACHED_GETENV("FOREVERVIEWER_VEHICLE_VISUAL_INDEX")) {
        char *end = nullptr;
        const unsigned long value = std::strtoul(overrideIndex, &end, 10);
        if (end != overrideIndex && *end == '\0' &&
            value < scene_->vehicleVisualQualities.size()) {
            activeVehicleVisualIndex_ = static_cast<std::uint32_t>(value);
        }
    }
    lightFromMapEnabled_ = lightFromMapEnabled_ &&
            NativeVehicleHasLightFromMapSource(*scene_, activeVehicleVisualIndex_);
    if (CACHED_GETENV("FOREVERVIEWER_PARTICLE_DIAGNOSTICS") != nullptr) {
        for (std::size_t modelIndex = 0u;
             modelIndex < scene_->vehicleParticleModels.size();
             ++modelIndex) {
            const auto &model = scene_->vehicleParticleModels[modelIndex];
            std::fprintf(stderr, "particle render model[%zu]=%s types=%zu\n",
                         modelIndex, model.sourcePath.c_str(),
                         model.particleTypes.size());
            for (std::size_t typeIndex = 0u;
                 typeIndex < model.particleTypes.size(); ++typeIndex) {
                const auto &type = model.particleTypes[typeIndex];
                std::fprintf(
                        stderr,
                        "particle render type[%zu] material=%s shader=%s index=%u "
                        "kind=%u pos=%u emit=%u rate=%g distance=%g "
                        "lineScale=%g radial=%u count=%u life=%g+-%g "
                        "size=%g+-%g aspect=%g emitterSize=%g "
                        "useEmitterScale=%u speed=%g+-%g weight=%g+-%g "
                        "friction=%g+-%g "
                        "angles=%g+-%g,%g+-%g,%g+-%g "
                        "splashMomentum=%g..%g\n",
                        typeIndex, type.materialPath.c_str(),
                        type.shaderPath.c_str(), type.materialIndex,
                        type.renderKind,
                        type.positionKind, type.emissionMode,
                        type.emissionRate, type.emissionDistance,
                        type.lineSpeedScale,
                        type.trailRadialSegmentCount,
                        type.maximumParticleCount, type.lifetimeMean,
                        type.lifetimeSpread, type.sizeMean,
                        type.sizeSpread, type.sizeAspectRatio,
                        type.sizeEmissionZoneScale,
                        type.sizeUsesEmitterScale ? 1u : 0u,
                        type.speedMean, type.speedSpread,
                        type.weightMean, type.weightSpread,
                        type.frictionMean, type.frictionSpread,
                        type.angleValues[0], type.angleValues[1],
                        type.angleValues[2], type.angleValues[3],
                        type.angleValues[4], type.angleValues[5],
                        type.splashMomentumMinimum,
                        type.splashMomentumMaximum);
                if (type.materialIndex < scene_->materials.size()) {
                    const auto &material = scene_->materials[
                            type.materialIndex];
                    std::fprintf(
                            stderr,
                            "particle material apply=%08x,%08x flags=%08x "
                            "transparent=%u additive=%u source=%s model=%s "
                            "shader=%s\n",
                            material.shaderApplyField,
                            material.shaderApplyField2,
                            material.shaderFlags,
                            material.transparent ? 1u : 0u,
                            material.additive ? 1u : 0u,
                            material.sourcePath.c_str(),
                            material.modelPath.c_str(),
                            material.shaderPath.c_str());
                }
                std::fprintf(
                        stderr,
                        "particle envelopes alpha=%g,%g,%g,%g@%g,%g:%g,%g "
                        "size=%g,%g,%g,%g@%g,%g:%g,%g\n",
                        type.alphaEnvelope.values[0],
                        type.alphaEnvelope.values[1],
                        type.alphaEnvelope.values[2],
                        type.alphaEnvelope.values[3],
                        type.alphaEnvelope.values[4],
                        type.alphaEnvelope.values[5],
                        type.alphaEnvelope.values[6],
                        type.alphaEnvelope.values[7],
                        type.sizeEnvelopeX.values[0],
                        type.sizeEnvelopeX.values[1],
                        type.sizeEnvelopeX.values[2],
                        type.sizeEnvelopeX.values[3],
                        type.sizeEnvelopeX.values[4],
                        type.sizeEnvelopeX.values[5],
                        type.sizeEnvelopeX.values[6],
                        type.sizeEnvelopeX.values[7]);
            }
        }
    }
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr,
                     "system display texture=%u shader=%u lightmap=%u "
                     "lightMapCompute=%u lightFromMap=%u "
                     "shadow=%u antialias=%u anisotropy=%u vehicle=%u particles=%u "
                     "vehicleVisual=%u post=%d postQuality=%u zclip=%u,%u,%u colors=%d motionBlur=%d "
                     "gamma=%d,%g "
                     "bloom=%d\n",
                     systemDisplay.textureQuality, systemDisplay.shaderQuality,
                     systemDisplay.lightMapQuality,
                     systemDisplay.lightMapCompute, systemDisplay.lightFromMap,
                     systemDisplay.shadowQuality,
                     systemDisplay.AntiAliasSampleCount(),
                     anisotropicSampleCount_, systemDisplay.vehicleQuality,
                     systemDisplay.vehicleParticleQuality,
                     activeVehicleVisualIndex_, postProcessCapable ? 1 : 0,
                     systemDisplay.postProcessQuality,
                     systemDisplay.zClipMode, systemDisplay.zClipAutoMode,
                     systemDisplay.zClipBlockCount,
                     colorsEffectsEnabled_ ? 1 : 0,
                     systemDisplay.motionBlur ? 1 : 0,
                     systemDisplay.fullScreenGammaEnabled ? 1 : 0,
                     systemDisplay.fullScreenGamma,
                     bloomEnabled_ ? 1 : 0);
    }
    const std::uint32_t qualityAtlasSize =
            LightMapQualitySize(systemDisplay.lightMapQuality);
    const std::uint32_t lightMapAtlasSize = lightMapAtlasLimit_ != 0u
            ? std::min(qualityAtlasSize, lightMapAtlasLimit_)
            : qualityAtlasSize;
    const bool forceStandaloneLightMap =
            CACHED_GETENV("FOREVERVIEWER_FORCE_STANDALONE_LIGHTMAP") != nullptr;
    const assets::GameFile lightMapArchive = forceStandaloneLightMap
            ? assets::GameFile{}
            : FindInstalledLightMap(
                      files, mapName, mapAuthor, challengeUid, moodName, *scene_,
                      lightMapAtlasSize);
    std::vector<unsigned char> lightMapBytes;
    // The light-map keeper caps launcher texture reduction at one level.
    // With the active quality-zero config, native materializes the archived
    // 2048-square A01 atlas as a 1024-square BC1 resource.
    const std::uint32_t lightMapMipSkip =
            std::min(textureMipSkipCount_, 1u);
    if (!lightMapArchive.empty() &&
        ExtractZipFile(lightMapArchive, "LightMap0.dds", &lightMapBytes) &&
        UploadDdsBytes(*gpu_, lightMapBytes, false, &lightMapTexture_,
                       lightMapMipSkip)) {
        gpu_->Sampling(lightMapTexture_).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(lightMapTexture_).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(lightMapTexture_).minFilter = VK_FILTER_LINEAR; gpu_->Sampling(lightMapTexture_).mipmaps = true; gpu_->Sampling(lightMapTexture_).mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        gpu_->Sampling(lightMapTexture_).magFilter = VK_FILTER_LINEAR;
        // Installed Stadium caches use the native packed ambient/directional
        // mask representation for Day/Sunrise and RGB lighting for
        // Sunset/Night. The standalone baker follows the packed mask path.
        lightMapTexturePackedAd_ =
                moodName == "Day" || moodName == "Sunrise";
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr, "light map uploaded: %s atlas=%u\n",
                         lightMapArchive.c_str(), lightMapAtlasSize);
        }
    } else if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr,
                     "light map cache unavailable for %s.%s.%s%s\n",
                     mapAuthor.c_str(), mapName.c_str(), moodName.c_str(),
                     forceStandaloneLightMap ? " (standalone forced)" : "");
    }
    auto mutableScene = std::const_pointer_cast<
            sandbox::PhysicsSandboxRenderScene>(scene_);
    // CGameCtnDecoration::Init installs its mood's GameSkin and weather;
    // the challenge's block collection does not select these resources.
    const std::string &moodEnvironment =
            DecorationMoodEnvironment(*scene_, environment);
    const assets::GameFile moodDirectory =
            gameData / moodEnvironment / "Media" / "Moods" / moodName;
    const assets::GameFile moodRoot = moodDirectory.parent_path();
    const std::string decorationMoodFile = moodEnvironment == "Stadium"
            ? moodName + ".TMDecorationMood.Gbx"
            : moodEnvironment + moodName + ".TMDecorationMood.Gbx";
    const std::string decorationMoodPath = moodEnvironment +
            "\\ConstructionDecorationMood\\" + decorationMoodFile;
    std::vector<unsigned char> decorationMoodBytes;
    DecorationMoodLighting decorationMood;
    DecorationMoodDirectionalState directionalState;
    if (!ExtractInstalledPackFile(
                files, moodEnvironment.c_str(),
                decorationMoodPath.c_str(), &decorationMoodBytes) ||
        !DecodeDecorationMoodLightingGbx(
                decorationMoodBytes.data(), decorationMoodBytes.size(),
                &decorationMood) ||
        !ComputeDecorationMoodDirectionalState(
                decorationMood, &directionalState)) {
        if (error != nullptr) {
            *error = "installed decoration mood lighting could not be decoded "
                    "from " + decorationMoodPath;
        }
        return false;
    }
    forevervalidator::config::DecorationMoodAmbientSettings ambientSettings;
    if (!forevervalidator::config::DecodeDecorationMoodAmbientSettingsGbx(
                decorationMoodBytes.data(), decorationMoodBytes.size(),
                decorationMoodPath, &ambientSettings)) {
        if (error != nullptr) {
            *error = "installed decoration mood ambient settings could not be decoded "
                    "from " + decorationMoodPath;
        }
        return false;
    }
    if (!ambientSettings.ambientPath.empty()) {
        std::vector<unsigned char> ambientBytes;
        if (!ExtractInstalledPackFile(
                    files, moodEnvironment.c_str(),
                    ambientSettings.ambientPath.c_str(), &ambientBytes) ||
            !forevervalidator::config::DecodeAmbientOcclusionGbx(
                    ambientBytes.data(), ambientBytes.size(), &ambientSettings.parameters)) {
            if (error != nullptr) {
                *error = "installed ambient-occlusion settings could not be decoded from " +
                        ambientSettings.ambientPath;
            }
            return false;
        }
    }
    moodAmbientSettings_ = std::move(ambientSettings);
    if (RenderDiagnostics::Get().diagnostics) {
        const auto &parameters = moodAmbientSettings_.parameters;
        std::fprintf(stderr,
                     "mood AO parameters radius=%.9g power=%.9g taps=%u midgray=%.9g %.9g %.9g light-map-pack=%s\n",
                     parameters.radius, parameters.power, parameters.blurTapCount,
                     parameters.midGray[0], parameters.midGray[1], parameters.midGray[2],
                     moodAmbientSettings_.lightMapPackPath.c_str());
    }
    std::vector<GameSkinImageRemap> moodImageRemaps;
    GbxBodyReferenceTable moodReferences;
    u32 moodClass = 0u;
    if (GbxBodyOffsetReader::TryParseWithReferences(
                decorationMoodBytes.data(),
                static_cast<u32>(decorationMoodBytes.size()),
                &moodClass, &moodReferences)) {
        for (const auto &reference : moodReferences.externalReferences) {
            std::string skinPath;
            if (!moodReferences.ResolvePlainPathForReference(
                        decorationMoodPath, reference, &skinPath)) continue;
            std::string lowerPath = skinPath;
            std::transform(lowerPath.begin(), lowerPath.end(), lowerPath.begin(),
                           [](unsigned char value) {
                               return static_cast<char>(std::tolower(value));
                           });
            if (lowerPath.find(".gameskin.gbx") == std::string::npos) continue;
            std::vector<unsigned char> skinBytes;
            if (!ExtractInstalledPackFile(
                        files, moodEnvironment.c_str(), skinPath.c_str(),
                        &skinBytes) ||
                !DecodeGameSkinImageRemaps(skinBytes.data(), skinBytes.size(),
                                          &moodImageRemaps)) {
                if (error != nullptr) {
                    *error = "could not decode mood image aliases: " + skinPath;
                }
                return false;
            }
            break;
        }
    }
    ApplyInstalledProjectorLightColors(*gpu_, configuredScene.get(), files,
            environment, moodDirectory, moodImageRemaps);
    const bool speedWeatherFamily = moodEnvironment == "Alpine" ||
            moodEnvironment == "Speed" || moodEnvironment == "Rally";
    const bool islandWeatherFamily = moodEnvironment == "Island" ||
            moodEnvironment == "Bay" || moodEnvironment == "Coast";
    const std::string weatherPath = moodEnvironment == "Stadium"
            ? "Clouds\\MotionManagerWeathers\\DayTime."
              "MotionManagerWeathers.Gbx"
            : speedWeatherFamily
                    ? "Speed\\MotionManagerWeathers\\SpeedDayTime."
                      "MotionManagerWeathers.Gbx"
                    : islandWeatherFamily
                            ? "Island\\MotionManagerWeathers\\IslandDayTime."
                              "MotionManagerWeathers.Gbx"
                            : std::string{};
    std::vector<unsigned char> weatherBytes;
    cloudFunction_ = {};
    if (std::any_of(scene_->instances.begin(), scene_->instances.end(),
                    [](const auto &instance) { return instance.dynamicCloud; })) {
        const std::string cloudPath = moodEnvironment +
                "\\Media\\Moods\\" + moodName + "\\Clouds.FuncClouds.Gbx";
        std::vector<unsigned char> cloudBytes;
        if (!ExtractInstalledPackFile(files, moodEnvironment.c_str(),
                                      cloudPath.c_str(), &cloudBytes) ||
            !forevervalidator::config::DecodeCloudFunctionGbx(
                    cloudBytes.data(), cloudBytes.size(), &cloudFunction_)) {
            if (error != nullptr) {
                *error = "installed cloud function could not be decoded from " +
                        cloudPath;
            }
            return false;
        }
    }
    waterFogDayTime_ = directionalState.imageSampleU;
    DecorationWeatherFogCycle weatherCycle;
    DecorationWeatherFog weatherFog;
    if (weatherPath.empty() ||
        !ExtractInstalledPackFile(
                files, moodEnvironment.c_str(), weatherPath.c_str(),
                &weatherBytes) ||
        !DecodeDecorationWeatherFogGbx(
                weatherBytes.data(), weatherBytes.size(), &weatherCycle) ||
        !ComputeDecorationWeatherFog(
                weatherCycle, directionalState.imageSampleU, &weatherFog)) {
        if (error != nullptr) {
            *error = "installed weather fog could not be decoded from " +
                    weatherPath;
        }
        return false;
    }
    mutableScene->fog = sandbox::PhysicsSandboxRenderFog{
            {weatherFog.color[0], weatherFog.color[1], weatherFog.color[2]},
            weatherFog.start, weatherFog.end, weatherFog.density,
            weatherFog.flags};
    forevervalidator::config::WeatherLightImages weatherImages;
    if (!forevervalidator::config::DecodeWeatherLightImagesGbx(
                weatherBytes.data(), weatherBytes.size(), weatherPath, &weatherImages)) {
        if (error != nullptr) *error = "could not decode weather light image references: " + weatherPath;
        return false;
    }
    directionalBodyHalfAngle_ = weatherImages.moonHalfAngle;
    directionalFlareHalfAngle_ = weatherImages.sunHalfAngle;
    std::array<float, 3> moodFogColor{};
    if (LoadTgaWrappedSample(
                moodDirectory / "CloudsMinColor.tga",
                directionalState.imageSampleU,
                &moodFogColor)) {
        // CMotionManagerWeathers installs the mood's horizon color into the
        // active viewport fog at the remapped weather coordinate, without
        // replacing the weather cycle's range.
        // The live VHigh fog plane has magnitude 1 / (4000 - 100), matching
        // the decoded weather values rather than the former 0..5000 guess.
        mutableScene->fog = sandbox::PhysicsSandboxRenderFog{
                {moodFogColor[0], moodFogColor[1], moodFogColor[2]},
                weatherFog.start, weatherFog.end, weatherFog.density,
                weatherFog.flags};
    }
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr,
                     "weather fog sample=%g color=%g,%g,%g range=%g,%g "
                     "density=%g flags=0x%x source=%s\n",
                     directionalState.imageSampleU,
                     weatherFog.color[0], weatherFog.color[1],
                     weatherFog.color[2], weatherFog.start, weatherFog.end,
                     weatherFog.density, weatherFog.flags,
                     weatherPath.c_str());
    }
    const assets::GameFile neutralCloudPath =
            moodRoot / (moodEnvironment + "FXCloudsNight.dds");
    cloudFileGenKind_ = ~0u;
    bool cloudMipmapped = true;
    const std::string cloudBitmapPath = moodEnvironment + "\\Media\\Moods\\" +
            moodName + "\\Clouds.Texture.Gbx";
    std::vector<unsigned char> cloudBitmapBytes;
    std::optional<MaterialRenderBitmapDefinition> moodCloudBitmap;
    if (ExtractInstalledPackFile(files, moodEnvironment.c_str(),
                                cloudBitmapPath.c_str(), &cloudBitmapBytes)) {
        moodCloudBitmap = DecodeBitmapRenderArchive(
                cloudBitmapBytes.data(), static_cast<u32>(cloudBitmapBytes.size()),
                cloudBitmapPath.c_str());
        if (moodCloudBitmap && moodCloudBitmap->fileGen) {
            cloudFileGenKind_ = moodCloudBitmap->fileGen->kind;
        }
        if (moodCloudBitmap) {
            cloudMipmapped = NativeWorldBitmapUsesMipMaps(
                    moodCloudBitmap->bitmapClassId, moodCloudBitmap->archivedFlags4c);
        }
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr, "mood cloud bitmap=%s decoded=%u generator=%u mipmapped=%u\n",
                         cloudBitmapPath.c_str(), moodCloudBitmap.has_value(),
                         cloudFileGenKind_, cloudMipmapped);
        }
    }
    const std::string fallbackCloudImage = moodEnvironment + "\\Media\\Moods\\" +
            moodEnvironment + (moodIsNight_ && neutralCloudPath.Exists()
                    ? "FXCloudsNight.dds" : "FXClouds.dds");
    const std::string cloudImage = std::string(NativeMoodCloudImageSourcePath(
            moodCloudBitmap ? moodCloudBitmap->imagePlainPath : std::string{}, fallbackCloudImage));
    const assets::GameFile cloudPath = InstalledPath(files, cloudImage);
    std::vector<unsigned char> cloudBytes;
    const std::string cloudPack = cloudImage.substr(0u, cloudImage.find('\\'));
    const bool cloudRead = ReadFileBytes(cloudPath, &cloudBytes) ||
            ExtractInstalledPackFile(files, cloudPack.c_str(), cloudImage.c_str(), &cloudBytes);
    // The replacement bitmap owns mipmapping, not its DefaultClouds template
    // or the number of levels stored in the replacement DDS.
    if (!cloudRead || !UploadDdsBytes(*gpu_, cloudBytes, false, &cloudTexture_, 0u)) {
        if (error != nullptr) {
            *error = "installed mood cloud lighting could not be loaded from " +
                    cloudPath.string();
        }
        return false;
    }
    // The scene permutations retain the complete mood resource, but the
    // active vehicle PC3 keeper materializes launcher-quality mip 3 as a
    // separate 64-square, seven-level texture. Rebase that mip chain so its
    // implicit derivatives and reported level zero match the native draw.
    if (!UploadDdsBytes(*gpu_, cloudBytes, false, &vehicleCloudTexture_,
                        textureMipSkipCount_, false, true)) {
        if (error != nullptr) {
            *error =
                    "installed vehicle cloud lighting could not be loaded from " +
                    cloudPath.string();
        }
        return false;
    }
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    gpu_->DestroyTexture(nativeCloudTexture_);
    nativeCloudTexture_ = 0u;
    const auto cloudFourCc = ReadU32Le(cloudBytes, 84u);
    if (cloudFourCc == 0x31545844u || cloudFourCc == 0x33545844u || cloudFourCc == 0x35545844u) {
        // Authored programs consume the original coordinates. DDS_InvertY
        // changes compressed rows before upload, including the narrow mips.
        UploadDdsBytes(*gpu_, cloudBytes, false, &nativeCloudTexture_, 0u, false, false, true);
        if (nativeCloudTexture_ != 0u && !cloudMipmapped) {
            gpu_->Tex(nativeCloudTexture_).baseLevel = static_cast<std::uint32_t>(0);
            gpu_->Tex(nativeCloudTexture_).maxLevel = static_cast<std::uint32_t>(0);
            gpu_->Sampling(nativeCloudTexture_).minFilter = VK_FILTER_LINEAR; gpu_->Sampling(nativeCloudTexture_).mipmaps = false;
        }
    }
#endif
    if (!cloudMipmapped) {
        // CDx9TextureKeeper::Create (00966c60) exposes one level when the
        // remapped bitmap's bit 20 is clear; RecordSamplerStates disables
        // mip filtering. Keep any additional DDS levels inaccessible.
        gpu_->Tex(cloudTexture_).baseLevel = static_cast<std::uint32_t>(0);
        gpu_->Tex(cloudTexture_).maxLevel = static_cast<std::uint32_t>(0);
        gpu_->Sampling(cloudTexture_).minFilter = VK_FILTER_LINEAR; gpu_->Sampling(cloudTexture_).mipmaps = false;
    }
    // The installed DefaultClouds sampler is repeat-addressed. Generated
    // world UVs routinely cross the unit boundary; clamping them darkens
    // every consumer with the DDS edge row instead of the wrapped texel.
    gpu_->Sampling(cloudTexture_).addressU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    gpu_->Sampling(cloudTexture_).addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    // The live GradientV replacement is a 256x256, nine-level resource even
    // though the global launcher quality requests three skipped mips. The
    // weather path retains the 1024-square TGA's mip 2 as its physical base.
    skyHasColorTexture_ = UploadTga(*gpu_, 
            moodDirectory / "SkyColor.tga", true,
            &skyColorTexture_, std::min(textureMipSkipCount_, 2u));
    std::array<float, 3> skyCloudsMin{};
    std::array<float, 3> skyCloudsMax{};
    const auto loadInstalledColorImage = [&]
            (const char *plainPath, std::array<float, 3> *colorOut) {
        std::vector<unsigned char> bytes;
        return ExtractInstalledPackFile(
                       files, moodEnvironment.c_str(), plainPath,
                       &bytes) &&
               DecodeTgaWrappedSample(
                       bytes, directionalState.imageSampleU, colorOut);
    };
    // CMotionManagerWeathers reads these two images through the DayTime
    // GameSkin, which remaps them to the Day mood's CloudsMin/MaxColor
    // day-cycle images whatever the map's mood (a track mod may replace
    // them); the Sky images are the fallback. The map mood's own loose
    // cloud color files are not used here.
    const assets::GameFile dayMoodDirectory = moodRoot / "Day";
    if (LoadTgaWrappedSample(dayMoodDirectory / "CloudsMinColor.tga",
                             directionalState.imageSampleU, &skyCloudsMin) &&
        LoadTgaWrappedSample(dayMoodDirectory / "CloudsMaxColor.tga",
                             directionalState.imageSampleU, &skyCloudsMax)) {
        std::copy(skyCloudsMin.begin(), skyCloudsMin.end(), skyCloudsMin_);
        std::copy(skyCloudsMax.begin(), skyCloudsMax.end(), skyCloudsMax_);
    } else if (loadInstalledColorImage(
                "Sky\\Media\\Texture\\Image\\CloudsMinRGBCloudy.tga",
                &skyCloudsMin) &&
        loadInstalledColorImage(
                "Sky\\Media\\Texture\\Image\\CloudsMaxRGBCloudy.tga",
                &skyCloudsMax)) {
        std::copy(skyCloudsMin.begin(), skyCloudsMin.end(), skyCloudsMin_);
        std::copy(skyCloudsMax.begin(), skyCloudsMax.end(), skyCloudsMax_);
    }
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr, "sky clouds min=%g,%g,%g max=%g,%g,%g sample=%g\n",
                     skyCloudsMin_[0], skyCloudsMin_[1], skyCloudsMin_[2],
                     skyCloudsMax_[0], skyCloudsMax_[1], skyCloudsMax_[2],
                     directionalState.imageSampleU);
    }
    const bool hasSkyPanorama = UploadDds(*gpu_, 
            moodDirectory / "SkyPanoramic.dds", true,
            &skyTexture_, textureMipSkipCount_);
    UploadDds(*gpu_, 
            moodDirectory / "SkyCeiling.dds", true,
            &skyCeilingTexture_, textureMipSkipCount_);
    if (!hasSkyPanorama && !skyHasColorTexture_) {
        if (error != nullptr) {
            *error = "installed mood sky could not be loaded from " +
                    moodDirectory.string();
        }
        return false;
    }
    std::vector<unsigned char> defaultFlareBytes;
    if (CACHED_GETENV("FOREVERVIEWER_CAPTURE_EMBEDDED_CONTROLS") != nullptr) {
        std::fprintf(stderr, "begin installed HUD archive decode\n");
    }
    if (!LoadInstalledRaceHudControlModel(
                files, &raceHudControlModel_,
                &raceHudMasterTextScale_, error)) {
        return false;
    }
    const bool dumpHudControls =
            CACHED_GETENV("FOREVERVIEWER_DUMP_HUD_CONTROLS") != nullptr;
    const bool dumpHudFont =
            CACHED_GETENV("FOREVERVIEWER_DUMP_HUD_FONT") != nullptr;
    if (dumpHudControls || dumpHudFont) {
        for (const StaticSolidArchiveControlNode &node :
                raceHudControlModel_.Nodes()) {
            if (dumpHudFont && node.classId == TMNF_CLASS_CPlugFontBitmap &&
                node.hasFontMetrics) {
                std::fprintf(stderr,
                             "hud font id=%s base=%u ascent=%d "
                             "align=%g,%g,%g,%g glyphs=%zu\n",
                             node.id.c_str(), node.fontBase,
                             node.fontAscent,
                             node.fontAlignmentRect[0],
                             node.fontAlignmentRect[1],
                             node.fontAlignmentRect[2],
                             node.fontAlignmentRect[3],
                             node.fontGlyphs.size());
                for (const StaticSolidArchiveFontGlyph &glyph :
                        node.fontGlyphs) {
                    std::fprintf(stderr,
                                 "hud glyph font=%s char=%u page=%u "
                                 "metrics=%d,%d,%d,%d,%d "
                                 "uv=%g,%g,%g,%g\n",
                                 node.id.c_str(), glyph.character,
                                 glyph.page,
                                 glyph.metrics[0], glyph.metrics[1],
                                 glyph.metrics[2], glyph.metrics[3],
                                 glyph.metrics[4],
                                 glyph.textureRect[0], glyph.textureRect[1],
                                 glyph.textureRect[2], glyph.textureRect[3]);
                }
            }
            if (!dumpHudControls || node.id.empty()) continue;
            std::fprintf(stderr,
                         "hud control id=%-28s class=%08x "
                         "bounds=%g,%g hw=%g,%gh size=%g,%g text='%s' "
                         "textSettings=%d scale=%g,%g colors=%g,%g,%g "
                         "chars='%s','%s'\n",
                         node.id.c_str(), node.classId,
                         node.hasBounds ? node.bounds[0] : -99.0,
                         node.hasBounds ? node.bounds[1] : -99.0,
                         node.hasBounds ? node.bounds[3] : -99.0,
                         node.hasBounds ? node.bounds[4] : -99.0,
                         node.size[0], node.size[1], node.text.c_str(),
                         node.hasStyleTextSettings ? 1 : 0,
                         node.styleTextScale[0], node.styleTextScale[1],
                         node.hasStyleTextSettings
                                 ? node.styleTextColor[0][0] : -1.0,
                         node.hasStyleTextSettings
                                 ? node.styleTextColor[0][1] : -1.0,
                         node.hasStyleTextSettings
                                 ? node.styleTextColor[0][2] : -1.0,
                         node.styleTextCharacters[0].c_str(),
                         node.styleTextCharacters[1].c_str());
        }
    }
    std::vector<unsigned char> lightMapMoodBytes;
    forevervalidator::config::LightMapMood lightMapMood;
    std::string lightMapMoodError;
    const bool hasEnvironmentLightMapMood = ExtractInstalledLightMapMood(
            files, moodEnvironment, moodName, &lightMapMoodBytes);
    // CHmsPackLightMap constructs a default CHmsPackLightMapMood when the
    // environment pack has no serialized mood asset. The six legacy packs
    // use that path; Stadium supplies an explicit override.
    if (hasEnvironmentLightMapMood &&
        !forevervalidator::config::DecodeLightMapMoodGbx(
            lightMapMoodBytes.data(), lightMapMoodBytes.size(),
            &lightMapMood, &lightMapMoodError)) {
        if (error != nullptr) {
            *error = "installed light-map mood could not be decoded";
            if (!lightMapMoodError.empty()) *error += ": " + lightMapMoodError;
        }
        return false;
    }
    lightGenScaleTrans_[0] = lightMapMood.ambientMaximum -
            lightMapMood.ambientMinimum;
    lightGenScaleTrans_[1] = lightMapMood.directionalScale;
    lightGenScaleTrans_[2] = 0.0f;
    lightGenScaleTrans_[3] = lightMapMood.ambientMinimum;
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr,
                     "light-map mood render=%g,%g ambient=%g,%g "
                     "directional=%g constant=%g,%g,%g,%g\n",
                     lightMapMood.ambientRenderScale,
                     lightMapMood.directionalRenderScale,
                     lightMapMood.ambientMinimum,
                     lightMapMood.ambientMaximum,
                     lightMapMood.directionalScale,
                     lightGenScaleTrans_[0], lightGenScaleTrans_[1],
                     lightGenScaleTrans_[2], lightGenScaleTrans_[3]);
    }
    // The native RACE viewport presents its race target directly. The default
    // A01 start sequence does not attach DepthOfFieldMRT to this viewport;
    // its low-resolution map textures must not be mistaken for a scene blur.
    depthOfFieldEnabled_ = false;
    if (depthOfFieldEnabled_) {
        std::vector<unsigned char> depthOfFieldBytes;
        forevervalidator::effects::DepthOfFieldConfig depthOfField;
        std::string depthOfFieldError;
        if (!ExtractInstalledPackFile(
                    files, "Game",
                    "Effects\\SceneFx\\DepthOfFieldMRT.SceneFx.Gbx",
                    &depthOfFieldBytes) ||
            !forevervalidator::effects::DecodeDepthOfFieldGbx(
                    depthOfFieldBytes.data(), depthOfFieldBytes.size(),
                    &depthOfField, &depthOfFieldError)) {
            if (error != nullptr) {
                *error = "installed depth-of-field effect could not be decoded";
                if (!depthOfFieldError.empty()) {
                    *error += ": " + depthOfFieldError;
                }
            }
            return false;
        }
        depthOfFieldFocusDistance_ = depthOfField.focusDistance;
        // The race intro activates this node through
        // CGameCtnMediaBlockFxBlurDepth. Its SKeyVal::Reset value replaces
        // CSceneFxDepthOfField+100 (LensSize) with 1.5; the SceneFx
        // constructor's unarchived 3.0 is only the inactive-node default.
        depthOfFieldFocalBlur_ = 1.5f;
        // DOF_MultiRT has twelve FilterTaps. FxRender uploads MaxCoC as the
        // serialized CoC scale times that fixed tap count and the base scene
        // effect intensity.
        constexpr float MultiRtDepthBlurTapCount = 12.0f;
        depthOfFieldMaximumCoc_ =
                depthOfField.maximumCircleOfConfusion *
                MultiRtDepthBlurTapCount *
                depthOfField.effectIntensity;
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr,
                         "depth of field focus=%g focalBlur=%g radius=%g coc=%g "
                         "samples=%u intensity=%g effectiveCoc=%g\n",
                         depthOfField.focusDistance,
                         depthOfField.focalBlur,
                         depthOfField.blurRadius,
                         depthOfField.maximumCircleOfConfusion,
                         depthOfField.sampleCount,
                         depthOfField.effectIntensity,
                         depthOfFieldMaximumCoc_);
            std::uint32_t effectClass = 0u;
            GbxBodyReferenceTable effectReferences;
            if (GbxBodyOffsetReader::TryParseWithReferences(
                        depthOfFieldBytes.data(),
                        static_cast<std::uint32_t>(
                                depthOfFieldBytes.size()),
                        &effectClass, &effectReferences)) {
                for (const GbxBodyExternalReference &reference :
                     effectReferences.externalReferences) {
                    std::string path;
                    std::string resolvedPath;
                    effectReferences.PlainPathForReference(reference, &path);
                    effectReferences.ResolvePlainPathForReference(
                            "Effects\\SceneFx\\"
                            "DepthOfFieldMRT.SceneFx.Gbx",
                            reference, &resolvedPath);
                    std::fprintf(stderr,
                                 "depth of field reference node=%u "
                                 "resource=%u path=%s resolved=%s\n",
                                 reference.nodeIndex,
                                 reference.resourceIndex, path.c_str(),
                                 resolvedPath.c_str());
                }
            }
        }
    }

    std::vector<unsigned char> colorsTileBytes;
    forevervalidator::effects::ColorsConfig colors;
    std::string colorsError;
    if (!LoadInstalledColorsEffect(
                files, &sceneFxArchive_, &colors,
                &colorsMaterialDeviceWords_, &colorsError) ||
        !colors.enabled ||
        !ExtractInstalledPackFile(
                files, "Game",
                "Effects\\Media\\Texture\\Image\\ColorsTile.tga",
                &colorsTileBytes)) {
        if (error != nullptr) {
            *error = "installed Colors effect could not be decoded";
            if (!colorsError.empty()) {
                *error += ": " + colorsError;
            }
        }
        return false;
    }
    const std::optional<TgaFormat::RgbaImage> colorsTile =
            TgaFormat::DecodeRgba(
                    colorsTileBytes.data(), colorsTileBytes.size());
    if (!colorsTile || colorsTile->width == 0u ||
        colorsTile->height == 0u) {
        if (error != nullptr) {
            *error = "installed ColorsTile image could not be decoded";
        }
        return false;
    }
    colorsTileSpatialScale_ = colors.cameraVerticalInput;
    colorsTileWeightRange_ = colors.tileWeightRange;
    colorsTileWeight_ = colors.tileWeight;
    colorsTileChannelRanges_ = colors.tileChannelRanges;
    colorsTileWidth_ = colorsTile->width;
    colorsTileHeight_ = colorsTile->height;
    colorsTilePixels_ = colorsTile->pixels;
    // Import the renderer's existing activity policy without pretending it
    // evaluates native hardware predicates. InitAll binds persistent activity
    // in archive order; enabled ancestors need not own the camera callback.
    std::vector<bool> sceneFxActivity;
    sceneFxActivity.reserve(sceneFxArchive_.archive.graph.nodes.size());
    for (const auto &node : sceneFxArchive_.archive.graph.nodes) {
        bool active = false;
        switch (NativeSceneFxEffectKindFromClassId(
                node.effectClassId.value_or(0u))) {
        case NativeSceneFxEffectKind::Colors:
            active = colorsEffectsEnabled_;
            break;
        case NativeSceneFxEffectKind::Bloom:
            active = bloomEnabled_;
            break;
        case NativeSceneFxEffectKind::DepthOfField:
            active = depthOfFieldEnabled_;
            break;
        default:
            break;
        }
        sceneFxActivity.push_back(postEffectsEnabled_ && active);
    }
    auto sceneFxBinding = NativeSceneFxBuildRuntimeGraph(
            sceneFxArchive_.archive.graph, sceneFxActivity);
    if (!sceneFxBinding.Complete() ||
        !sceneFxBinding.runtime.BindSceneAllInputs().Complete()) {
        if (error != nullptr) {
            *error = "installed Scene-FX graph could not bind renderer activity";
        }
        return false;
    }
    sceneFxRuntime_ = std::move(sceneFxBinding.runtime);
    if (RenderDiagnostics::Get().diagnostics) {
        const auto callback = sceneFxRuntime_.CallbackNode();
        std::fprintf(stderr,
                     "scene fx binding post=%d requestedColors=%d requestedBloom=%d callback=%d route=",
                     postEffectsEnabled_ ? 1 : 0, colorsEffectsEnabled_ ? 1 : 0,
                     bloomEnabled_ ? 1 : 0,
                     callback ? static_cast<int>(*callback) : -1);
        for (const auto index : sceneFxRuntime_.BuildRenderRouteFromCallback()) {
            std::fprintf(stderr, "%u,", static_cast<unsigned>(
                    sceneFxRuntime_.Node(index)->effectKind));
        }
        std::fprintf(stderr, "\n");
    }
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr,
                         "colors spatialScale=%g,%g timeDivisor=%g,%g weight=%g timeline=%g dynamics=",
                     colors.cameraVerticalInput[0],
                     colors.cameraVerticalInput[1],
                     colors.tileWeightRange[0],
                     colors.tileWeightRange[1], colors.tileWeight,
                     colors.timelineWeight);
        for (float value : colors.dynamics) {
            std::fprintf(stderr, "%g,", value);
        }
        std::fprintf(stderr, "\n");
    }
    const auto loadDirectionalBitmap = [&](const std::string &path, std::uint32_t *texture) {
        if (path.empty()) return true;
        const auto read = [&](const std::string &name, std::vector<unsigned char> *bytes) {
            if (ReadFileBytes(InstalledPath(files, name), bytes)) return true;
            if (ExtractInstalledPackFile(files, moodEnvironment.c_str(), name.c_str(), bytes) ||
                    ExtractInstalledPackFile(files, "Game", name.c_str(), bytes)) return true;
            const std::string root = name.substr(0, name.find('\\'));
            return files.Exists(assets::Area::Packs, root + ".pak") &&
                    ExtractInstalledPackFile(files, root.c_str(), name.c_str(), bytes);
        };
        std::vector<unsigned char> bytes;
        if (!read(path, &bytes)) return false;
        const auto bitmap = DecodeBitmapRenderArchive(bytes.data(), bytes.size(), path.c_str());
        if (!bitmap || !read(bitmap->imagePlainPath, &bytes)) return false;
        return UploadDdsBytes(*gpu_, bytes, true, texture, textureMipSkipCount_);
    };
    const bool loadedDirectionalFlares =
            loadDirectionalBitmap(weatherImages.sunFlare, &sunFlareTexture_) &&
            loadDirectionalBitmap(weatherImages.moonSprite, &moonFlareTexture_);
    if (!loadedDirectionalFlares) {
        if (error != nullptr) {
            *error = "installed directional-light flare textures could not be "
                     "loaded from the packs";
        }
        return false;
    }
    for (const std::uint32_t flareTexture :
         {sunFlareTexture_, moonFlareTexture_}) {
        if (flareTexture == 0u) continue;
        gpu_->Sampling(flareTexture).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(flareTexture).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
    // CVisionViewportDx9 loads resource 0x40000019 for its default lens-flare
    // bitmap. Resource.pak supplies that built-in as WhiteFlare1.Texture.gbx,
    // whose image is WhiteFlare1.tga. It is distinct from the directional
    // sky sun sprite above.
    if (!ExtractInstalledPackFile(
                files, "Resource",
                "Media\\Texture\\Image\\WhiteFlare1.tga",
                &defaultFlareBytes) ||
        !UploadTgaBytes(*gpu_, defaultFlareBytes, true, &defaultFlareTexture_,
                        textureMipSkipCount_)) {
        if (error != nullptr) {
            *error = "installed viewport default lens flare could not be "
                     "loaded from the packs";
        }
        return false;
    }
    gpu_->Sampling(defaultFlareTexture_).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    gpu_->Sampling(defaultFlareTexture_).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    const std::unordered_map<std::string, std::string> shadowNames{
            {"Stadium", "Stadium"}, {"Alpine", "Snow"},
            {"Speed", "Speed"}, {"Rally", "Rally"},
            {"Island", "Sport"}, {"Bay", "Bay"},
            {"Coast", "Coast"}};
    const auto shadowName = shadowNames.find(vehicleEnvironment);
    if (shadowName != shadowNames.end()) {
        // Native applies the configured texture-quality skip to the vehicle
        // projector and samples the resulting DXT1 resource with
        // D3DSAMP_SRGBTEXTURE disabled. Keep the mask in its stored color
        // space: decoding it as sRGB makes its multiplicative penumbra much
        // too dark.
        if (UploadDds(*gpu_, 
                    gameData / "Vehicles" / "Media" / "Texture" / "Image" /
                            (shadowName->second + "CarShadowProj.dds"),
                    false, &vehicleProjectorTexture_, textureMipSkipCount_)) {
            const auto sampler = NativeVehicleProjectorSampler();
            vk::SamplerDesc &projector = gpu_->Sampling(vehicleProjectorTexture_);
            projector.addressU = sampler.clampU ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
            projector.addressV = sampler.clampV ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
            projector.minFilter = sampler.linearMinification ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
            projector.mipmaps = true;
            projector.mipmap = sampler.linearMipInterpolation ? VK_SAMPLER_MIPMAP_MODE_LINEAR
                                                              : VK_SAMPLER_MIPMAP_MODE_NEAREST;
            projector.magFilter = sampler.linearMagnification ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        }
    }
    // The vehicle headlight projector's bitmap (a perspective GxLightFrustum
    // of the vehicle with a projector bitmap; native samples it clamped).
    gpu_->DestroyTexture(headlightTexture_);
    headlightTexture_ = 0u;
    for (const auto &light : scene_->lights) {
        if (!light.dynamicVehicle || light.type != sandbox::PhysicsSandboxRenderLightType::Frustum ||
            light.frustumOrthographic || light.projectorBitmapPath.empty()) continue;
        std::vector<unsigned char> bitmapBytes;
        if (!ExtractInstalledPackFile(files, vehicleEnvironment.c_str(), light.projectorBitmapPath.c_str(), &bitmapBytes) &&
            !ExtractInstalledPackFile(files, "Game", light.projectorBitmapPath.c_str(), &bitmapBytes) &&
            !ExtractInstalledPackFile(files, environment.c_str(), light.projectorBitmapPath.c_str(), &bitmapBytes)) break;
        const auto bitmap = DecodeBitmapRenderArchive(bitmapBytes.data(), bitmapBytes.size(),
                                                      light.projectorBitmapPath.c_str());
        if (!bitmap || bitmap->imagePlainPath.empty()) break;
        std::vector<unsigned char> imageBytes;
        if (!ReadFileBytes(InstalledPath(files, bitmap->imagePlainPath), &imageBytes) &&
            !ExtractInstalledPackFile(files, vehicleEnvironment.c_str(), bitmap->imagePlainPath.c_str(), &imageBytes) &&
            !ExtractInstalledPackFile(files, "Game", bitmap->imagePlainPath.c_str(), &imageBytes)) break;
        if (UploadDdsBytes(*gpu_, imageBytes, false, &headlightTexture_, textureMipSkipCount_)) {
            vk::SamplerDesc &sampling = gpu_->Sampling(headlightTexture_);
            sampling.addressU = sampling.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            sampling.minFilter = sampling.magFilter = VK_FILTER_LINEAR;
            sampling.mipmaps = true;
            sampling.mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        }
        break;
    }
    UploadDds(*gpu_, gameData / "Vehicles" / "Media" / "Texture" / "Image" /
                      "VehicleFXFlare.dds",
              true, &vehicleFlareTexture_, textureMipSkipCount_);
    if (vehicleFlareTexture_ != 0u) {
        gpu_->Sampling(vehicleFlareTexture_).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(vehicleFlareTexture_).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
    // The active texture-quality setting materializes the native vehicle
    // EnvCubic at 32 square from its authored 256-square base. Keep the
    // quality-selected skip here (three levels in the reference config); the
    // captured sampler starts at level zero of that physical resource.
    const std::uint32_t deferredEnvironmentCubeMipSkip =
            textureMipSkipCount_;
    constexpr std::uint32_t DeferredAmbientCubeMipSkip = 0u;
    if (!UploadDdsCube(*gpu_, moodDirectory / "EnvCubic.dds", true,
                       &environmentTexture_,
                       deferredEnvironmentCubeMipSkip) &&
        !UploadDdsCube(*gpu_, moodDirectory / "EnvCubicPC1.dds", true,
                       &environmentTexture_,
                       deferredEnvironmentCubeMipSkip)) {
        if (error != nullptr) {
            *error = "installed mood environment cube could not be loaded from " +
                    moodDirectory.string();
        }
        return false;
    }
    loadMarks.Next("config+mood+sky");
    // World reflections start at level 3 of the environment cube (see the
    // world draws), which samples as this copy of those levels does: a draw
    // binding it does not change the cube's base level, which the GL takes
    // as a change of every draw's texture state.
    environmentTextureFromLevel3_ = CopyCubeLevels(*gpu_, environmentTexture_, 3);
    // Mode-5's sampler is named EnvCubicSoft in the shader source, but its
    // live t4 resource matches EnvCubicSpecA byte-for-byte after decoding.
    // Keep it separate because the vehicle sampler intentionally starts at
    // mip 5 of plain EnvCubic.
    if (!UploadDdsCube(*gpu_, moodDirectory / "EnvCubicSpecA.dds", true,
                       &materialEnvironmentTexture_)) {
        if (error != nullptr) {
            *error = "installed mood material environment cube could not be loaded from " +
                    moodDirectory.string();
        }
        return false;
    }
    // Stadium and Highlands ship a viewport-level EnvCubicSoft override.
    // The six original United environments do not: their mode-5 materials
    // retain the cube referenced by the material itself. Keep zero here so
    // the draw-time selection falls through to that authored texture rather
    // than rejecting an otherwise complete installed mood.
    UploadDdsCube(*gpu_, moodDirectory / "EnvCubicSoft.dds", true,
                  &softEnvironmentTexture_);
    if (!UploadDdsCube(*gpu_, moodDirectory / "AmbCubeP.dds", false,
                       &ambientCubeTexture_, DeferredAmbientCubeMipSkip) &&
        !UploadDdsCube(*gpu_, moodDirectory / "AmbCube.dds", false,
                       &ambientCubeTexture_, DeferredAmbientCubeMipSkip)) {
        if (error != nullptr) {
            *error = "installed mood ambient cube could not be loaded from " +
                    moodDirectory.string();
        }
        return false;
    }
    if (skyTexture_ != 0u) {
        gpu_->Sampling(skyTexture_).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
    if (skyCeilingTexture_ != 0u) {
        gpu_->Sampling(skyCeilingTexture_).addressU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        gpu_->Sampling(skyCeilingTexture_).addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    }
    std::array<float, 3> sun{};
    std::array<float, 3> moon{};
    std::array<float, 3> ambient{};
    const std::string weatherEnvironment = speedWeatherFamily
            ? "Speed" : "Island";
    const auto loadMoodLight = [&](const char *localName,
                                   const char *weatherSuffix,
                                   std::array<float, 3> *colorOut) {
        if (moodEnvironment != "Stadium") {
            const assets::GameFile weatherPath = gameData /
                    weatherEnvironment / "Media" / "Texture" / "Image" /
                    (weatherEnvironment + "FXLight" + weatherSuffix +
                     "Sunny.tga");
            if (LoadTgaWrappedSample(
                        weatherPath, directionalState.imageSampleU,
                        colorOut)) {
                return true;
            }
            const std::string plainPath = weatherEnvironment +
                    "\\Media\\Texture\\Image\\" + weatherEnvironment +
                    "FXLight" + weatherSuffix + "Sunny.tga";
            std::vector<unsigned char> bytes;
            if (ExtractInstalledPackFile(
                           files, moodEnvironment.c_str(),
                           plainPath.c_str(), &bytes) &&
                   DecodeTgaWrappedSample(
                           bytes, directionalState.imageSampleU, colorOut)) {
                return true;
            }
        }
        return LoadTgaWrappedSample(
                moodDirectory / localName,
                directionalState.imageSampleU, colorOut);
    };
    const bool hasSunLight = loadMoodLight(
            "LightSun.tga", "Sun", &sun);
    const bool hasMoonLight = loadMoodLight(
            "LightMoonSunny.tga", "Moon", &moon);
    // Stadium Day intentionally has no LightMoonSunny image. Native leaves
    // that optional DOV contribution at zero and selects the authored sun;
    // requiring all three images prevented every Day replay from opening.
    if (!hasMoonLight) {
        moon = {0.0f, 0.0f, 0.0f};
    }
    if (!hasSunLight) {
        if (error != nullptr) {
            *error = "installed mood light color images could not be sampled "
                    "from " + moodDirectory.string();
        }
        return false;
    }
    directionalLightCastsShadows_ =
            DecorationMoodDirectionalLightCastsShadows(sun, moon);
    const bool moonDominant = !directionalLightCastsShadows_;
    const std::array<float, 3> &direct = moonDominant ? moon : sun;
    const auto directionalPresentation = NativeDirectionalPresentationFor(directionalState.phase,
            moonDominant, !weatherImages.sunFlare.empty(), !weatherImages.moonSprite.empty());
    directionalBodyEnabled_ = directionalPresentation.body;
    directionalFlareEnabled_ = directionalPresentation.flare;
    // UpdateAsync uses the optional weather +0x84 image, otherwise sun, even
    // when the separate directional-light dominance test has selected moon.
    std::array<float, 3> doubleSided = sun;
    std::string ambientImagePath = weatherImages.ambient;
    std::string doubleSidedImagePath = weatherImages.doubleSided;
    {
        DecorationMoodSkinRemap moodSkin;
        std::shared_ptr<const CPlugFilePack> openedMoodPack;
        if (!DecodeDecorationMoodSkinRemapGbx(
                    decorationMoodBytes.data(), decorationMoodBytes.size(), &moodSkin) ||
                !(openedMoodPack = OpenInstalledPack(
                          files, moodEnvironment, moodEnvironment))) {
            if (error != nullptr) *error = "could not load weather light image pack: " + moodEnvironment;
            return false;
        }
        const CPlugFilePack &moodPack = *openedMoodPack;
        const auto extractImageOrSkin = [&](const std::string &path, ByteBuffer *bytes) {
            if (moodPack.ExtractPath(path.c_str(), bytes)) return true;
            std::array<char, 2048u> selectedPath{};
            return moodPack.SelectedPathForPlainRef(path.c_str(), selectedPath.data(), selectedPath.size()) &&
                    moodPack.ExtractPath(selectedPath.data(), bytes);
        };
        std::vector<GameSkinRemapRule> rules;
        const auto skinReference = std::find_if(moodReferences.externalReferences.begin(),
                moodReferences.externalReferences.end(), [&moodSkin](const auto &reference) {
                    return reference.nodeIndex == moodSkin.skinReference.Index();
                });
        if (skinReference != moodReferences.externalReferences.end()) {
            std::string skinPath;
            ByteBuffer skinBytes;
            if (!moodReferences.ResolvePlainPathForReference(decorationMoodPath, *skinReference, &skinPath) ||
                    !extractImageOrSkin(skinPath, &skinBytes) ||
                    !DecodeGameSkinRemaps(skinBytes.Data(), skinBytes.Size(), TMNF_CLASS_CPlugFileImg,
                                         moodSkin.replacementFolder, &rules)) {
                if (error != nullptr) *error = "could not decode weather light image remaps: " + skinPath;
                return false;
            }
        }
        const auto sampleWeatherLight = [&](std::string *path, std::array<float, 3> *color) {
            if (path->empty()) return false;
            const auto replacement = ResolveGameSkinRemapPath(moodPack, *path, rules);
            if (replacement) *path = *replacement;
            ByteBuffer imageBytes;
            return LoadTgaWrappedSample(InstalledPath(files, *path), directionalState.imageSampleU, color) ||
                    (extractImageOrSkin(*path, &imageBytes) && DecodeTgaWrappedSample(
                            std::vector<unsigned char>(imageBytes.Data(), imageBytes.Data() + imageBytes.Size()),
                            directionalState.imageSampleU, color));
        };
        // GxLight_SetColorFromImage (00572010) sets ambient base RGB and
        // intensity 1 from the weather's +0x70 FID, not an archive default.
        if (!sampleWeatherLight(&ambientImagePath, &ambient)) {
            if (error != nullptr) *error = "could not sample ambient weather light image: " + ambientImagePath;
            return false;
        }
        if (!doubleSidedImagePath.empty() && !sampleWeatherLight(&doubleSidedImagePath, &doubleSided)) {
            // Unsupported resources are not evidence of a native regeneration failure.
            if (error != nullptr) *error = "could not sample two-sided weather light image: " + doubleSidedImagePath;
            return false;
        }
    }
    directionalFlareParameter_ = directionalState.initialFlareParameter;
    const auto cloudFlare = NativeDirectionalFlare::Color(
            direct, directionalState.initialFlareParameter);
    for (std::size_t channel = 0u; channel < 3u; ++channel) {
        sunColor_[channel] = direct[channel];
        cloudLightOccColor_[channel] = cloudFlare[channel];
        doubleSidedLightColor_[channel] = doubleSided[channel];
        ambientColor_[channel] = ambient[channel];
        sunDirection_[channel] = directionalState.direction[channel];
    }
    // A sun this low draws no world shadow maps: no world shader samples
    // one in the game's Bay and Island Sunset frames (sun y 0.042, 0.047),
    // while Alpine, Rally and Stadium Sunsets (y 0.077 to 0.084) have
    // them. The car's own directional shadow stays.
    lowSunWithoutWorldShadows_ = !moonDominant && directionalState.direction[1] < 0.06f;
    if (moonDominant) {
        // CMotionManagerWeathers initializes the moon DOV from
        // normalize(0.8,-0.4,0.8); LensFlaresFindVisible places a
        // directional source along its negated axis.
        sunDirection_[0] = -2.0f / 3.0f;
        sunDirection_[1] = 1.0f / 3.0f;
        sunDirection_[2] = -2.0f / 3.0f;
    }
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr, "ambient weather image=%s rgb=%.9g %.9g %.9g\n",
                ambientImagePath.c_str(), ambient[0], ambient[1], ambient[2]);
        std::fprintf(stderr, "two-sided weather image=%s rgb=%.9g %.9g %.9g\n",
                doubleSidedImagePath.empty() ? "<sun>" : doubleSidedImagePath.c_str(),
                doubleSided[0], doubleSided[1], doubleSided[2]);
        std::fprintf(stderr,
                     "mood light inclination=%.6f remapped=%.6f sample=%.6f moon=%u direction=%.6f %.6f %.6f sun=%.6f %.6f %.6f ambient=%.6f %.6f %.6f shadow-generator=%u\n",
                     decorationMood.solarInclinationDegrees,
                     decorationMood.remappedTime,
                     directionalState.imageSampleU,
                     moonDominant ? 1u : 0u,
                     sunDirection_[0], sunDirection_[1], sunDirection_[2],
                     sunColor_[0], sunColor_[1], sunColor_[2],
                     ambientColor_[0], ambientColor_[1], ambientColor_[2],
                     directionalLightCastsShadows_ ? 1u : 0u);
    }
    const assets::GameFile interfaceDirectory = gameData / "Interface" / "Media";
    const assets::GameFile menuDirectory = gameData / "Menu" / "Media";
    const assets::GameFile menuForeverDirectory = gameData / "MenuForever" / "Media";
    unitedFontTextures_.clear();
    for (std::uint32_t page = 0u; page < 15u; ++page) {
        char pageName[32]{};
        std::snprintf(pageName, sizeof(pageName), "United_%02u.dds", page);
        std::uint32_t texture = 0u;
        if (!UploadDds(*gpu_, menuDirectory / "Font" / "United_Textures" /
                               pageName,
                       true, &texture)) {
            if (error != nullptr) {
                *error = "installed United font page could not be loaded: " +
                        std::string(pageName);
            }
            return false;
        }
        unitedFontTextures_.push_back(texture);
    }
    if (!UploadDds(*gpu_, interfaceDirectory / "Font" / "Led_Textures" /
                           "Led_00.dds",
                   true, &ledFontTexture_) ||
        !UploadDds(*gpu_, interfaceDirectory / "Texture" / "Image" /
                           "UiBgBottom.dds",
                   true, &hudBottomTexture_) ||
        !UploadDds(*gpu_, interfaceDirectory / "Texture" / "Image" /
                           "UiBgBottomCenterRace.dds",
                   true, &hudRaceTimerTexture_,
                   std::min(textureMipSkipCount_, 2u)) ||
        !UploadDds(*gpu_, menuForeverDirectory / "Texture" / "Image" /
                           "321Go.dds",
                   true, &hudCountdownTexture_,
                   std::min(textureMipSkipCount_, 2u)) ||
        !UploadDds(*gpu_, interfaceDirectory / "Texture" / "Image" /
                           "UiBgCard.dds",
                   true, &hudChallengeTexture_) ||
        !UploadDds(*gpu_, menuForeverDirectory / "Texture" / "Image" /
                           "Bgs1.dds",
                   true, &hudBgs1Texture_) ||
        !UploadDds(*gpu_, menuForeverDirectory / "Texture" / "Image" /
                           "Icons64x64_1.dds",
                   true, &hudIconsTexture_) ||
        !UploadDds(*gpu_, menuForeverDirectory / "Texture" / "Image" /
                           "BgsPlayerCard.dds",
                   true, &hudPlayerCardTexture_) ||
        !UploadDds(*gpu_, menuForeverDirectory / "Texture" / "Image" /
                           "BgsPlayerCard2.dds",
                   true, &hudPlayerCardSecondaryTexture_) ||
        !UploadDds(*gpu_, interfaceDirectory / "Texture" / "Image" /
                           "SilverMedal.dds",
                   true, &silverMedalTexture_) ||
        !UploadDds(*gpu_, interfaceDirectory / "Texture" / "Image" /
                           "GoldMedal.dds",
                   true, &goldMedalTexture_) ||
        !UploadDds(*gpu_, interfaceDirectory / "Texture" / "Image" /
                           "NadeoMedal.dds",
                   true, &authorMedalTexture_)) {
        if (error != nullptr) {
            *error = "installed race HUD textures could not be loaded";
        }
        return false;
    }
    // CPlugMaterialUserInst's interface sampler is clamp/clamp. RenderDoc
    // confirms it on the native QuadSpeed, QuadChallengeName, QuadBottom,
    // and 321Go draws. The general DDS uploader deliberately defaults to
    // wrap for world materials; carrying that default into these screen
    // quads blended the opposite texture edge into each plate boundary.
    const std::uint32_t clampedHudTextures[]{
            ledFontTexture_, hudRaceTimerTexture_, hudCountdownTexture_,
            hudChallengeTexture_, hudBgs1Texture_, hudIconsTexture_};
    for (const std::uint32_t texture : clampedHudTextures) {
        gpu_->Sampling(texture).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(texture).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
    // CPlugBitmap materialization honors the launcher texture quality while
    // retaining at least 64 texels on the short axis. In the reference race
    // this turns the 512x256 timer plate into 128x64 and the 1024x256 321Go
    // atlas into 256x64. UiBgCard is already 256x64, while bitmap fonts keep
    // their full-resolution pages and therefore do not use this reduction.
    // The native race-interface sampler clamps U and V. UploadDds defaults
    // to wrapping because most world materials tile; leaving that default on
    // UI textures leaks the opposite DDS edge into the panel boundary (most
    // visibly as a one-pixel line above UiBgBottomCenterRace).
    const std::uint32_t hudTextures[]{
            ledFontTexture_, hudBottomTexture_, hudRaceTimerTexture_,
            hudCountdownTexture_, hudChallengeTexture_,
            hudPlayerCardTexture_, hudPlayerCardSecondaryTexture_,
            silverMedalTexture_, goldMedalTexture_, authorMedalTexture_};
    for (const std::uint32_t texture : hudTextures) {
        gpu_->Sampling(texture).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(texture).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
    const assets::GameFile resolvedAvatar =
            ResolveUserContent(files, avatarPath);
    if (!resolvedAvatar.empty()) {
        UploadDds(*gpu_, resolvedAvatar, true, &avatarTexture_);
    }
    if (avatarTexture_ == 0u) {
        UploadDds(*gpu_, interfaceDirectory / "Texture" / "Image" /
                          "DefaultAvatar.dds",
                  true, &avatarTexture_);
    }
    hasVehicleVisual_ = std::any_of(
            scene_->instances.begin(), scene_->instances.end(),
            [](const sandbox::PhysicsSandboxRenderInstance &instance) {
                return instance.dynamicVehicle;
            });
    if (hasVehicleVisual_ &&
        RenderDiagnostics::Get().diagnostics) {
        glm::vec3 boundsMin(std::numeric_limits<float>::max());
        glm::vec3 boundsMax(std::numeric_limits<float>::lowest());
        std::size_t instanceCount = 0u;
        for (const auto &instance : scene_->instances) {
            if (!instance.dynamicVehicle ||
                instance.meshIndex >= scene_->meshes.size()) {
                continue;
            }
            const auto &mesh = scene_->meshes[instance.meshIndex];
            const glm::mat4 transform = ToMatrix(instance.worldTransform);
            for (const auto &vertex : mesh.vertices) {
                const glm::vec3 position = glm::vec3(
                        transform * glm::vec4(vertex.position.x,
                                              vertex.position.y,
                                              vertex.position.z, 1.0f));
                boundsMin = glm::min(boundsMin, position);
                boundsMax = glm::max(boundsMax, position);
            }
            if (instance.vehicleVisualTarget !=
                    sandbox::PhysicsSandboxVehicleVisualTarget::None) {
                std::fprintf(
                        stderr,
                        "vehicle visual instance=%zu lod=%u target=%u wheel=%u "
                        "translation=%g,%g,%g meshBounds=%g,%g,%g:%g,%g,%g id=%s\n",
                        instanceCount, instance.lodLevel,
                        static_cast<unsigned>(instance.vehicleVisualTarget),
                        instance.vehicleWheelIndex,
                        instance.worldTransform.translation.x,
                        instance.worldTransform.translation.y,
                        instance.worldTransform.translation.z,
                        mesh.boundsMin.x, mesh.boundsMin.y, mesh.boundsMin.z,
                        mesh.boundsMax.x, mesh.boundsMax.y, mesh.boundsMax.z,
                        instance.provenance.sceneObjectId.c_str());
            }
            ++instanceCount;
        }
        std::fprintf(stderr,
                     "vehicle visual bounds instances=%zu min=%g,%g,%g "
                     "max=%g,%g,%g\n",
                     instanceCount, boundsMin.x, boundsMin.y, boundsMin.z,
                     boundsMax.x, boundsMax.y, boundsMax.z);
    }
    loadMarks.Next("env+hud");
    meshes_.resize(scene_->meshes.size());
    const auto nativeUnitVectorMeshes = NativeWorldUnitVectorCompressionMeshes(
            *scene_, systemDisplay.shaderQuality, decorationMood.remappedTime);
    const auto nativePrelightWrappedMeshes = NativeWorldPrelightWrappedMeshes(
            *scene_, systemDisplay.shaderQuality, decorationMood.remappedTime);
    meshVertexColorIsPrelight_.assign(scene_->meshes.size(), false);
    std::vector<bool> coastRoadMeshes(scene_->meshes.size(), false);
    if (environment == "Coast" && moodName == "Sunset") {
        for (const auto &instance : scene_->instances) {
            if (instance.meshIndex >= coastRoadMeshes.size() ||
                instance.materialIndex >= scene_->materials.size() ||
                instance.provenance.blockName != "CoastRoad") {
                continue;
            }
            const std::string &sourcePath =
                    scene_->materials[instance.materialIndex].sourcePath;
            if (sourcePath ==
                    "Coast\\Media\\Material\\CoastRoad.Material.Gbx") {
                coastRoadMeshes[instance.meshIndex] = true;
            }
        }
    }
    // Every static non-sprite mesh's vertices and indices, which world
    // draws read through two vertex arrays (float and packed colors) so
    // that draws of different meshes join one multi-draw.
    std::vector<GpuVertex> sharedVertices;
    std::vector<GpuNativeUnitVectors> sharedUnitVectors;
    std::vector<std::uint32_t> sharedIndices;
    for (std::size_t index = 0u; index < scene_->meshes.size(); ++index) {
        const sandbox::PhysicsSandboxRenderMesh &source = scene_->meshes[index];
        std::vector<GpuVertex> vertices;
        vertices.reserve(source.vertices.size());
        const bool coastRoadPrelight = coastRoadMeshes[index] &&
                source.vertices.size() == 16u &&
                std::fabs(source.boundsMin.x - 4.0f) < 1e-5f &&
                std::fabs(source.boundsMin.y - 0.9f) < 1e-5f &&
                std::fabs(source.boundsMin.z) < 1e-5f &&
                std::fabs(source.boundsMax.x - 12.0f) < 1e-5f &&
                std::fabs(source.boundsMax.y - 0.9f) < 1e-5f &&
                std::fabs(source.boundsMax.z - 16.0f) < 1e-5f;
        meshVertexColorIsPrelight_[index] = coastRoadPrelight;
        const bool nativeClassicColor = !nativePrelightWrappedMeshes[index] &&
                !coastRoadPrelight && source.vertexColorUpload !=
                        sandbox::PhysicsSandboxVertexColorUpload::Unspecified;
        std::size_t roadCenterCount = 0u;
        std::size_t roadRightCenterCount = 0u;
        std::size_t roadCenterFarCount = 0u;
        for (const sandbox::PhysicsSandboxRenderVertex &vertex : source.vertices) {
            glm::vec4 color{vertex.color.x, vertex.color.y,
                            vertex.color.z, vertex.color.w};
            if (coastRoadPrelight) {
                // Native PrecalcLighting mutates this shared CoastRoad visual
                // once and reuses its packed COLOR0 stream. These are the
                // exact post-GxBGRAColor::Set memory bytes captured
                // for the Sunset visual, including distinct coincident
                // vertices. GxBGRAColor stores B,G,R,A, while the OpenGL
                // vertex attribute below consumes R,G,B,A, so swap the
                // captured red and blue bytes here.
                const bool left = vertex.position.x < 6.0f;
                const bool right = vertex.position.x > 10.0f;
                const bool near = vertex.position.z < 4.0f;
                const bool far = vertex.position.z > 12.0f;
                if (!left && !right && !near && !far) {
                    static constexpr std::array<glm::vec4, 4> centerColors{{
                        {251.0f, 204.0f, 199.0f, 255.0f},
                        {255.0f, 255.0f, 248.0f, 255.0f},
                        {255.0f, 255.0f, 254.0f, 255.0f},
                        {243.0f, 200.0f, 195.0f, 255.0f},
                    }};
                    const std::size_t occurrence = std::min(
                            roadCenterCount++, centerColors.size() - 1u);
                    color = centerColors[occurrence];
                } else if (right && !near && !far) {
                    color = roadRightCenterCount++ == 0u
                            ? glm::vec4{255.0f, 255.0f, 254.0f, 255.0f}
                            : glm::vec4{255.0f};
                } else if (!left && !right && far) {
                    color = roadCenterFarCount++ == 0u
                            ? glm::vec4{255.0f}
                            : glm::vec4{252.0f, 205.0f, 199.0f, 255.0f};
                } else if (right && far) {
                    color = {243.0f, 199.0f, 195.0f, 255.0f};
                } else if (!left && !right && near) {
                    color = {255.0f, 255.0f, 244.0f, 255.0f};
                } else if (left && !near && !far) {
                    color = {255.0f, 255.0f, 254.0f, 255.0f};
                } else {
                    color = {255.0f, 255.0f, 255.0f, 255.0f};
                }
                color /= 255.0f;
            }
            vertices.push_back(MakeGpuVertex(vertex, color, nativeClassicColor,
                    source.vertexColorUpload ==
                            sandbox::PhysicsSandboxVertexColorUpload::ClassicDynamic));
        }
        Mesh &mesh = meshes_[index];
        if (!source.vertices.empty()) {
            glm::vec3 low(std::numeric_limits<float>::max()), high(std::numeric_limits<float>::lowest());
            for (const auto &vertex : source.vertices) {
                for (const auto &p : {vertex.position, vertex.position1}) {
                    low = glm::min(low, glm::vec3(p.x, p.y, p.z));
                    high = glm::max(high, glm::vec3(p.x, p.y, p.z));
                }
            }
            for (int axis = 0; axis < 3; ++axis) {
                mesh.positionCenter[axis] = 0.5f * (low[axis] + high[axis]);
                // Room for the rounding of center +/- half.
                mesh.positionHalf[axis] = 0.5f * (high[axis] - low[axis]) +
                        1.0e-6f * (std::fabs(low[axis]) + std::fabs(high[axis])) + 1.0e-7f;
            }
            mesh.hasPositionBox = std::isfinite(mesh.positionHalf[0] + mesh.positionHalf[1] + mesh.positionHalf[2]);
        }
        // The COLOR0 representation is independent of dynamic update eligibility.
        mesh.packedColor = nativeClassicColor;
        mesh.classicDynamic = nativeClassicColor && !source.sprite &&
                !source.nativeUnitVectorCompressionEligible &&
                source.vertexColorUpload == sandbox::PhysicsSandboxVertexColorUpload::ClassicDynamic &&
                std::none_of(scene_->instances.begin(), scene_->instances.end(), [&](const auto &instance) {
                    return instance.meshIndex == index &&
                            (instance.staticVisionCorpus || instance.vpackerRegisteredObject);
                });
        mesh.vertexBuffer = gpu_->CreateBuffer(vertices.size() * sizeof(GpuVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                               vk::MemoryUse::Device, vertices.data());
        std::vector<std::uint32_t> spriteIndices;
        if (source.sprite && source.spriteRecordStride == 28u &&
            source.indices.size() % 6u == 0u) {
            spriteIndices.reserve(source.indices.size());
            for (std::size_t first = 0u; first < source.indices.size(); first += 6u) {
                const auto triangles = NativeCloudSpriteTriangleIndices(
                        source.indices[first]);
                spriteIndices.insert(spriteIndices.end(), triangles.begin(),
                                     triangles.end());
            }
        }
        mesh.indexBuffer = gpu_->CreateBuffer(source.indices.size() * sizeof(std::uint32_t),
                                              VK_BUFFER_USAGE_INDEX_BUFFER_BIT, vk::MemoryUse::Device,
                                              spriteIndices.empty() ? source.indices.data() : spriteIndices.data());
        mesh.vertexInput.Clear();
        mesh.vertexInput.Binding(VertexBinding, gpu_->Handle(mesh.vertexBuffer), 0u, sizeof(GpuVertex));
        SetGpuVertexAttributes(mesh.vertexInput, VertexBinding, nativeClassicColor);
        mesh.vertexInput.indexBuffer = gpu_->Handle(mesh.indexBuffer);
        mesh.vertexInput.indexType = VK_INDEX_TYPE_UINT32;
        if (source.sprite && source.vertices.size() % 4u == 0u &&
            NativeOrdinaryWorldSpriteParameters(source.spriteFlags,
                    source.spritePivotPoint.x, source.spritePivotPoint.y) &&
            ((source.spriteFlags & 0x40u) != 0u ||
             std::none_of(source.vertices.begin(), source.vertices.end(),
                    [](const auto &vertex) { return vertex.normal.y != 0.0f; }))) {
            mesh.spritePositionStream = true;
            mesh.spriteColorStream = source.spriteRecordStride == 28u;
            SetSpriteStreamAttributes(mesh.vertexInput, mesh.spriteColorStream);
        }
        mesh.indexCount = static_cast<std::uint32_t>(source.indices.size());
        // A prepared sprite whose quads' four vertices hold one point
        // (center, size and ratio) also goes in the shared vertices, at a
        // multiple of four (see uSpriteExpand).
        if (mesh.spritePositionStream && !vertices.empty() && source.indices.size() % 6u == 0u &&
            sharedVertices.size() + vertices.size() + 3u <= std::numeric_limits<std::int32_t>::max()) {
            bool points = true;
            for (std::size_t first = 0u; points && first + 3u < source.vertices.size(); first += 4u) {
                const auto &point = source.vertices[first];
                for (std::size_t corner = 1u; corner < 4u; ++corner) {
                    const auto &vertex = source.vertices[first + corner];
                    points = points && vertex.position.x == point.position.x &&
                            vertex.position.y == point.position.y && vertex.position.z == point.position.z &&
                            vertex.normal.x == point.normal.x && vertex.normal.z == point.normal.z;
                }
            }
            if (points) {
                sharedVertices.resize((sharedVertices.size() + 3u) / 4u * 4u);
                mesh.spriteShared = true;
                mesh.spriteFirstVertex = static_cast<std::uint32_t>(sharedVertices.size());
                sharedVertices.insert(sharedVertices.end(), vertices.begin(), vertices.end());
            }
        }
        if (mesh.spritePositionStream && !mesh.spriteShared && source.spriteRecordStride == 28u) {
            std::vector<GpuVertex> points = vertices;
            for (std::size_t first = 0u; first + 3u < points.size(); first += 4u) {
                for (std::size_t corner = 1u; corner < 4u; ++corner) {
                    GpuVertex &vertex = points[first + corner];
                    std::copy(std::begin(points[first].position), std::end(points[first].position),
                              std::begin(vertex.position));
                    vertex.normal[0] = points[first].normal[0];
                    vertex.normal[2] = points[first].normal[2];
                }
            }
            mesh.spritePointsBuffer = gpu_->CreateBuffer(points.size() * sizeof(GpuVertex),
                                                         VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::MemoryUse::Device,
                                                         points.data());
            mesh.spritePointsInput = mesh.vertexInput;
            mesh.spritePointsInput.buffers[VertexBinding] = gpu_->Handle(mesh.spritePointsBuffer);
        }
        if (!source.sprite && !mesh.classicDynamic && !mesh.spritePositionStream &&
            spriteIndices.empty() && !vertices.empty() &&
            sharedVertices.size() + vertices.size() <= std::numeric_limits<std::int32_t>::max()) {
            mesh.shared = true;
            mesh.sharedFirstVertex = static_cast<std::uint32_t>(sharedVertices.size());
            mesh.sharedFirstIndex = static_cast<std::uint32_t>(sharedIndices.size());
            sharedVertices.insert(sharedVertices.end(), vertices.begin(), vertices.end());
            sharedIndices.insert(sharedIndices.end(), source.indices.begin(), source.indices.end());
        }
        mesh.subVisualVertexCount = source.subVisualVertexCount;
        mesh.subVisualCount = source.subVisualCount;
        mesh.hasTangents = source.hasTangents;
        mesh.hasUv1 = source.hasUv1;
        mesh.hasUv2 = source.hasUv2;
        mesh.sprite = source.sprite;
        if (nativeUnitVectorMeshes[index]) {
            std::vector<GpuNativeUnitVectors> vectors;
            vectors.reserve(source.vertices.size());
            for (const auto &vertex : source.vertices) {
                const auto normal = NativePackUnitVector({vertex.normal.x, vertex.normal.y, vertex.normal.z});
                const auto tangent = NativePackUnitVector({vertex.tangent.x, vertex.tangent.y, vertex.tangent.z});
                const auto binormal = NativePackUnitVector({vertex.binormal.x, vertex.binormal.y, vertex.binormal.z});
                const auto normal1 = NativePackUnitVector({vertex.normal1.x, vertex.normal1.y, vertex.normal1.z});
                if (!normal || !tangent || !binormal || !normal1) { vectors.clear(); break; }
                vectors.push_back({{*normal, *tangent, *binormal, *normal1}, vertex.tangent.w});
            }
            if (!vectors.empty()) {
                if (mesh.shared && CACHED_GETENV("FOREVERVIEWER_NO_NATIVE_VECTOR_VAO") == nullptr &&
                        CACHED_GETENV("FOREVERVIEWER_NO_SHARED_NATIVE_VECTORS") == nullptr) {
                    sharedUnitVectors.resize(sharedVertices.size());
                    std::copy(vectors.begin(), vectors.end(), sharedUnitVectors.begin() + mesh.sharedFirstVertex);
                    mesh.sharedNativeVectors = true;
                }
                mesh.nativeUnitVectorBuffer = gpu_->CreateBuffer(vectors.size() * sizeof(vectors[0]),
                                                                 VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                                                 vk::MemoryUse::Device, vectors.data());
                if (CACHED_GETENV("FOREVERVIEWER_NO_NATIVE_VECTOR_VAO") == nullptr) {
                    // The compressed streams are immutable: an input of
                    // their own keeps their exact declaration.
                    mesh.nativeUnitVectorInput = mesh.vertexInput;
                    SetUnitVectorAttributes(mesh.nativeUnitVectorInput, gpu_->Handle(mesh.nativeUnitVectorBuffer));
                    mesh.hasNativeUnitVectorInput = true;
                }
            }
        }
    }

    if (!sharedVertices.empty()) {
        sharedVertexBuffer_ = gpu_->CreateBuffer(sharedVertices.size() * sizeof(GpuVertex),
                                                 VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::MemoryUse::Device,
                                                 sharedVertices.data());
        sharedIndexBuffer_ = gpu_->CreateBuffer(sharedIndices.size() * sizeof(std::uint32_t),
                                                VK_BUFFER_USAGE_INDEX_BUFFER_BIT, vk::MemoryUse::Device,
                                                sharedIndices.data());
        for (const bool packedColor : {false, true}) {
            vk::VertexInputState &input = sharedVertexInputs_[packedColor];
            input.Clear();
            input.Binding(VertexBinding, gpu_->Handle(sharedVertexBuffer_), 0u, sizeof(GpuVertex));
            SetGpuVertexAttributes(input, VertexBinding, packedColor);
            input.indexBuffer = gpu_->Handle(sharedIndexBuffer_);
            input.indexType = VK_INDEX_TYPE_UINT32;
        }
        if (!sharedUnitVectors.empty()) {
            // The same packed words and declarations, at each mesh's shared
            // base vertex, let compressed-normal draws use the shared geometry.
            sharedUnitVectors.resize(sharedVertices.size());
            sharedNativeUnitVectorBuffer_ = gpu_->CreateBuffer(
                    sharedUnitVectors.size() * sizeof(sharedUnitVectors[0]), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                    vk::MemoryUse::Device, sharedUnitVectors.data());
            for (const bool packedColor : {false, true}) {
                sharedNativeUnitVectorInputs_[packedColor] = sharedVertexInputs_[packedColor];
                SetUnitVectorAttributes(sharedNativeUnitVectorInputs_[packedColor],
                                        gpu_->Handle(sharedNativeUnitVectorBuffer_));
            }
        }
        // Batched prepared sprites read the shared vertices through the
        // frame's sorted sprite indices (bound when they draw).
        for (const bool packedColor : {false, true}) {
            spriteVertexInputs_[packedColor] = sharedVertexInputs_[packedColor];
            spriteVertexInputs_[packedColor].indexBuffer = VK_NULL_HANDLE;
        }
    } else {
        for (Mesh &mesh : meshes_) mesh.shared = mesh.spriteShared = false;
    }
    loadMarks.Next("meshes");
    textures_.resize(scene_->textures.size());
    for (std::size_t index = 0u; index < scene_->textures.size(); ++index) {
        const sandbox::PhysicsSandboxRenderTexture &source =
                scene_->textures[index];
        if (!SceneTextureUsable(source)) {
            continue;
        }
        Texture &texture = textures_[index];
        // This fallback generates GPU mips rather than uploading the archived
        // chain. Only its unchanged top level has proven image-format metadata.
        if (textureMipSkipCount_ == 0u || source.width <= 64u || source.height <= 64u) {
            texture.nativeBlendFromOpacityEligible = source.nativeBlendFromOpacityEligible;
        }
        // The texture itself is made when a material first uses it
        // (uploadSceneTexture): most scene textures are never drawn.
    }
    loadMarks.Next("scene-textures");
    materialTextureIndices_.assign(scene_->materials.size(), -1);
    materialNativeDiffuseTextureIndices_.assign(scene_->materials.size(), -1);
    materialAuthoredPreLight_.assign(scene_->materials.size(), nullptr);
    materialAuthoredTSelfI_.assign(scene_->materials.size(), nullptr);
    materialAuthoredWorld_.assign(scene_->materials.size(), nullptr);
    particleAuthoredPasses_.assign(scene_->materials.size(), {});
    particleBitmapBindings_.assign(scene_->materials.size(), {});
    particleViewportShadowQuality_ = systemDisplay.shadowQuality;
    materialNativeShaders_.assign(scene_->materials.size(), nullptr);
    materialNativeWaterTargets_.assign(scene_->materials.size(), {});
    waterTargets_.reset();
    waterTargetViewportWidth_ = waterTargetViewportHeight_ = 0;
    nativeWorldResources_.reset();
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    bool triedNativeWorldResources = false;
    std::unordered_map<CPlugShader *, std::shared_ptr<AuthoredWorldPass>> nativeWorldPasses;
    const auto retainedMaterial = [&](const sandbox::PhysicsSandboxRenderMaterial &material,
                                     bool explain = false)
            -> NativeWorldResources::Material {
        std::string diagnostic;
        const auto unavailable = [&](const char *reason) -> NativeWorldResources::Material {
            if (explain) std::fprintf(stderr, "Particle material unavailable (%s): %s [%s]\n",
                    reason, material.sourcePath.c_str(), diagnostic.c_str());
            return {};
        };
        if (!triedNativeWorldResources) {
            triedNativeWorldResources = true;
            NativeWorldResources::Options options;
            // This backend exposes SM3, UBYTE4, stream offsets, projected
            // sampling, G16R16, signed volume textures and floating shadows.
            // Only base PreLight/TSelfI families use compiled draws below;
            // water graphs also supply bitmap identity. This is not a
            // substitute for the remaining viewport/device producer.
            auto &caps = options.capabilities;
            caps.deviceType = 1u;
            caps.vertexShaderVersion = 0xfffe0300u;
            caps.pixelShaderVersion = 0xffff0300u;
            caps.declarationTypes = 1u;
            caps.deviceCaps2 = 1u;
            caps.textureCaps = 0x400u;
            const auto device = NativeConfiguredRenderDevice(systemDisplay.shaderQuality);
            caps.supportedDevice = (static_cast<u32>(device.device) << 16u) |
                    (device.subDevice << 8u) | static_cast<u32>(device.quality);
            caps.shaderQuality = 5u;
            caps.shadowQuality = 2u;
            caps.formats[0].push_back({34u, 3u});
            caps.formats[2].push_back({63u, 3u});
            caps.formats[5].push_back({114u, 0u});
            options.supportedDevice = device;
            options.parameters.supportedDevice = device.device;
            options.parameters.shadowQuality = options.shadowQuality = 1u;
            options.parameters.shadowDichotomyCount = 3u;
            options.parameters.prelightMode = scene_->collectionPrelightMode == 2u ? 1u : 0u;
            nativeWorldResources_ = NativeWorldResources::OpenInstalled(files,
                    {environment, moodEnvironment}, std::move(options), &diagnostic);
            if (!nativeWorldResources_)
                std::fprintf(stderr, "Retained world resources unavailable: %s\n", diagnostic.c_str());
        }
        if (!nativeWorldResources_ || material.sourcePath.empty() || material.shaderPasses.empty())
            return unavailable("missing source or passes");
        CSystemFidParameters parameters;
        parameters.AddParam(CSystemFidParameters::SParam_Id(CMwId::CreateFromLocalName("IsNight"),
                moodName == "Sunset" || moodName == "Night", AnyAssetAudience(), 0));
        CSystemFidParameters::Scope parameterScope(parameters, 0);
        auto retained = nativeWorldResources_->LoadMaterial(material.sourcePath, &diagnostic);
        if (!retained) return unavailable("load");
        auto owner = retained.Enter();
        auto *shader = retained.Shader();
        if (!shader || shader->GetPassToRenderCount() != material.shaderPasses.size())
            return unavailable("pass count");
        const auto matches = [&](CSystemFid *fid, const std::string &logical) {
            return nativeWorldResources_->IsSource(fid, logical);
        };
        // A skin or a lower-quality material selection must not be replaced
        // by a similarly named unparameterized shader from the pack.
        if (!matches(shader->fid, material.shaderPath)) return unavailable("shader selection");
        for (std::size_t i = 0; i < material.shaderPasses.size(); ++i) {
            const auto *pass = shader->GetPassToRender(i);
            if (!matches(pass->SourceFid(0u), material.shaderPasses[i].vertexProgram.sourcePath) ||
                    !matches(pass->SourceFid(1u), material.shaderPasses[i].pixelProgram.sourcePath))
                return unavailable("program selection");
        }
        for (const auto &function : material.shaderUvFunctions)
            if (function.layerName != "Clouds" && !function.selectedPath.empty() &&
                    function.selectedPath != function.sourcePath) return unavailable("UV selection");
        return retained;
    };
    const auto retainedBasePass = [&](const sandbox::PhysicsSandboxRenderMaterial &material)
            -> std::shared_ptr<AuthoredWorldPass> {
        if (material.shaderPasses.size() != 1u) return {};
        auto retained = retainedMaterial(material);
        if (!retained) return {};
        auto owner = retained.Enter();
        auto *shader = retained.Shader();
        std::string diagnostic;
        const auto [cached, inserted] = nativeWorldPasses.try_emplace(shader);
        if (inserted) cached->second = AuthoredWorldPass::Create(*gpu_, std::move(retained), 0u, &diagnostic);
        if (!cached->second && !diagnostic.empty())
            std::fprintf(stderr, "Retained world pass unavailable: %s\n", diagnostic.c_str());
        return cached->second;
    };
#endif
    materialAuthoredTSelfISamplers_.assign(scene_->materials.size(), {});
    materialNormalTextureIndices_.assign(scene_->materials.size(), -1);
    materialSpecularTextureIndices_.assign(scene_->materials.size(), -1);
    materialSelfIllumTextureIndices_.assign(scene_->materials.size(), -1);
    materialLightingTextureIndices_.assign(scene_->materials.size(), -1);
    materialFresnelTextureIndices_.assign(scene_->materials.size(), -1);
    materialWaterFogTextureIndices_.assign(scene_->materials.size(), -1);
    materialWaterFogAlphaTextureIndices_.assign(scene_->materials.size(), -1);
    materialWaterFogAlphaSamplers_.assign(scene_->materials.size(), {});
    materialReflectionTextureIndices_.assign(scene_->materials.size(), -1);
    materialParaSphereTextureIndices_.assign(scene_->materials.size(), -1);
    materialCubeInvHemiTextureIndices_.assign(scene_->materials.size(), -1);
    materialNormalizationCubeTextureIndices_.assign(scene_->materials.size(), -1);
    materialBlend2TextureIndices_.assign(scene_->materials.size(), -1);
    materialBlendMaskTextureIndices_.assign(scene_->materials.size(), -1);
    materialStripeTextureIndices_.assign(scene_->materials.size(), -1);
    materialOcclusionTextureIndices_.assign(scene_->materials.size(), -1);
    materialPreLightTextureIndices_.assign(scene_->materials.size(), -1);
    materialPreLightUvIndices_.assign(scene_->materials.size(), 0);
    materialMaskTextureIndices_.assign(scene_->materials.size(), -1);
    materialDirtTextureIndices_.assign(scene_->materials.size(), -1);
    materialTranslucentTextureIndices_.assign(scene_->materials.size(), -1);
    materialSkyHorizonTextureIndices_.assign(scene_->materials.size(), -1);
    materialSkyGradientTransforms_.assign(
            scene_->materials.size(),
            std::array<float, 6u>{0.0f, 0.0f, 0.0f, 0.00006f,
                                  0.5f, 0.0f});
    materialSkyCloudTransforms_.assign(
            scene_->materials.size(),
            std::array<float, 6u>{1.0f, 0.0f, 0.0f, 1.0f,
                                  0.0f, 0.0f});
    materialCloudUvFunctions_.assign(scene_->materials.size(), std::nullopt);
    materialCloudUvCaches_.assign(scene_->materials.size(), {});
    materialNativeTunnelReflection_.assign(scene_->materials.size(), false);
    materialTunnelReflectionXy_.assign(scene_->materials.size(), std::nullopt);
    materialEffectiveShaderApplyFields_.assign(scene_->materials.size(), std::nullopt);
    materialPreparedShaderRequirements_.assign(scene_->materials.size(), std::nullopt);
    materialShadowShaders_.assign(scene_->materials.size(), {});
    materialShadowTextureIndices_.assign(scene_->materials.size(), -1);
    materialShadowSamplers_.assign(scene_->materials.size(), {});
    materialGeneratedSpecularSamplers_.assign(scene_->materials.size(), {});
    materialEnvironmentCubeSamplers_.assign(scene_->materials.size(), {});
    materialSkyCloudFunctions_.assign(scene_->materials.size(), {});
    materialClassicSamplers_.assign(scene_->materials.size(), {});
    materialSurfaceSamplers_.assign(scene_->materials.size(), {});
    materialWaterSamplers_.assign(scene_->materials.size(), {});
    materialNativeWorldStates_.assign(scene_->materials.size(), std::nullopt);
    materialUsesVisualProjection_.assign(scene_->materials.size(), false);
    std::vector<bool> nativeCloudUvMaterials(scene_->materials.size(), false);
    for (const auto &instance : scene_->instances) {
        if (!instance.visible || instance.meshIndex >= scene_->meshes.size() ||
            instance.materialIndex >= scene_->materials.size()) continue;
        const auto &mesh = scene_->meshes[instance.meshIndex];
        if (mesh.sprite && mesh.spriteRecordStride == 28u &&
            NativeWorldSpriteShader(
                    scene_->materials[instance.materialIndex].shaderPath)) {
            nativeCloudUvMaterials[instance.materialIndex] = true;
        }
        const auto &instanceMaterial = scene_->materials[instance.materialIndex];
        if (!mesh.sprite && !instance.dynamicVehicle && !instance.dynamicCloud &&
            ((NativeMaterialUsesVisualProjection(instanceMaterial, systemDisplay.shaderQuality) &&
              std::any_of(instanceMaterial.bitmaps.begin(), instanceMaterial.bitmaps.end(),
                      [](const auto &bitmap) { return NativeCloudUvSampler(bitmap, "Clouds"); })) ||
             // SpeedAnimatedTrafficLight's fixed-function stage 1 reads its
             // Envmap through the same generator (VPositionToTexCoord1).
             std::any_of(instanceMaterial.bitmaps.begin(), instanceMaterial.bitmaps.end(),
                      [](const auto &bitmap) { return NativeCloudUvSampler(bitmap, "Envmap"); })))
            nativeCloudUvMaterials[instance.materialIndex] = true;
    }
    std::unordered_map<std::string,
            std::vector<MaterialRenderShaderUvFunctionDefinition>> remappedUvFunctions;
    std::vector<GameSkinRemapRule> moodBitmapRemaps;
    std::shared_ptr<const CPlugFilePack> moodBitmapPack;
    const bool hasShaderUvFunctions = std::any_of(
            nativeCloudUvMaterials.begin(), nativeCloudUvMaterials.end(),
            [](bool selected) { return selected; });
    if (hasShaderUvFunctions || !scene_->vehicleParticleModels.empty()) {
        DecorationMoodSkinRemap moodSkin;
        if (!DecodeDecorationMoodSkinRemapGbx(
                    decorationMoodBytes.data(), decorationMoodBytes.size(),
                    &moodSkin)) {
            if (error != nullptr) *error = "could not decode decoration mood skin binding";
            return false;
        }
        const auto skinReference = std::find_if(
                moodReferences.externalReferences.begin(),
                moodReferences.externalReferences.end(),
                [&moodSkin](const auto &reference) {
                    return reference.nodeIndex == moodSkin.skinReference.Index();
                });
        if (skinReference != moodReferences.externalReferences.end()) {
            std::string skinPath;
            std::shared_ptr<const CPlugFilePack> moodPack;
            ByteBuffer skinBytes;
            std::vector<GameSkinRemapRule> rules;
            const auto extractSkin = [&]() {
                if (moodPack->ExtractPath(skinPath.c_str(), &skinBytes)) return true;
                std::array<char, 2048u> selectedPath{};
                return moodPack->SelectedPathForPlainRef(
                               skinPath.c_str(), selectedPath.data(), selectedPath.size()) &&
                        moodPack->ExtractPath(selectedPath.data(), &skinBytes);
            };
            if (!moodReferences.ResolvePlainPathForReference(
                        decorationMoodPath, *skinReference, &skinPath) ||
                !(moodPack = OpenInstalledPack(
                          files, moodEnvironment, moodEnvironment)) ||
                !extractSkin() ||
                !DecodeGameSkinRemaps(skinBytes.Data(), skinBytes.Size(),
                                     TMNF_CLASS_CFuncShaderLayerUV,
                                     moodSkin.replacementFolder, &rules)) {
                if (error != nullptr) {
                    *error = "could not decode mood shader-function remaps: skin=" + skinPath +
                            " pack=" + moodEnvironment + ".pak" +
                            " bytes=" + std::to_string(skinBytes.Size());
                }
                return false;
            }
            if (!DecodeGameSkinRemaps(skinBytes.Data(), skinBytes.Size(),
                    TMNF_CLASS_CPlugBitmap, moodSkin.replacementFolder, &moodBitmapRemaps)) {
                if (error != nullptr) *error = "could not decode mood bitmap remaps: " + skinPath;
                return false;
            }
            moodBitmapPack = moodPack;
            for (std::size_t index = 0u; index < scene_->materials.size(); ++index) {
                if (!nativeCloudUvMaterials[index]) continue;
                const auto &material = scene_->materials[index];
                for (const auto &function : material.shaderUvFunctions) {
                    if (remappedUvFunctions.count(function.sourcePath)) continue;
                    auto path = ResolveGameSkinRemapPath(
                            *moodPack, function.sourcePath, rules);
                    // A function the mood does not remap, left undecoded with
                    // its shader (SpeedAnimatedTrafficLight's SpeedCloudsUV):
                    // read from the environment pack by its own path.
                    if (!path && !function.decoded && !function.sourcePath.empty()) {
                        std::array<char, 2048u> selectedPath{};
                        if (moodPack->SelectedPathForPlainRef(
                                    function.sourcePath.c_str(), selectedPath.data(), selectedPath.size()))
                            path = std::string(selectedPath.data());
                    }
                    if (!path) continue;
                    ByteBuffer bytes;
                    std::vector<MaterialRenderShaderUvFunctionDefinition> decoded;
                    if (!moodPack->ExtractPath(path->c_str(), &bytes) ||
                        !DecodeShaderUvFunctionsGbx(
                                bytes.Data(), bytes.Size(), function.sourcePath.c_str(),
                                path->c_str(), &decoded)) {
                        if (error != nullptr) *error = "could not decode remapped shader function: " + *path;
                        return false;
                    }
                    remappedUvFunctions.emplace(function.sourcePath, std::move(decoded));
                }
            }
        }
    }
    materialModes_.assign(scene_->materials.size(), 0);
    captureCullEntries_.clear();
    ++captureCullVersion_;
    instanceTable_.Clear();
    materialReflectionStrengths_.assign(scene_->materials.size(), 0.0f);
    materialUsesVehicleSkin_.assign(scene_->materials.size(), false);
    materialDoubleSided_.assign(scene_->materials.size(), false);
    materialHasPreLightGen_.assign(scene_->materials.size(), false);
    materialSelfIllumCSpecL_.assign(scene_->materials.size(), false);
    materialAmbientOcclusion_.assign(scene_->materials.size(), false);
    for (std::size_t index = 0; index < scene_->materials.size(); ++index) {
        for (const auto &pass : scene_->materials[index].shaderPasses) {
            // DGbxPGenCodePC3_Shadow defines VDepAmbOcc from the light mask.
            if (pass.pixelProgram.source.find("VDepAmbOcc") != std::string::npos) materialAmbientOcclusion_[index] = true;
        }
    }
    requestedWaterTargetWidth_ = 0;
    requestedWaterTargetHeight_ = 0;
    waterTargetViewportWidth_ = 0;
    waterTargetViewportHeight_ = 0;
    requestedVDepTargetWidth_ = 0;
    requestedVDepTargetHeight_ = 0;
    vdepCameraFlags_ = 0u;
    vdepGutterPassCount_ = 0u;
    vdepVisibleFilters_ = {824u, 0u, 824u, 0u};
    hasNativeSkyMaterial_ = false;
    std::unordered_map<std::string, std::int32_t> installedTextures;
    if (!vehicleSkinPath.empty()) {
        const assets::GameFile skinArchive =
                ResolveUserContent(files, vehicleSkinPath);
        std::vector<unsigned char> diffuse;
        if (!skinArchive.empty() &&
            ExtractZipFile(skinArchive, "Diffuse.dds", &diffuse) &&
            UploadDdsBytes(*gpu_, diffuse, true, &vehicleSkinTexture_,
                           textureMipSkipCount_)) {
            if (RenderDiagnostics::Get().diagnostics) {
                std::fprintf(stderr, "vehicle skin uploaded: %s\n",
                             skinArchive.c_str());
            }
        } else if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr, "vehicle skin upload failed: %s (%s)\n",
                         vehicleSkinPath.c_str(), skinArchive.c_str());
        }
    }
    if (!ghostVehicleSkinPath.empty()) {
        const assets::GameFile skinArchive =
                ResolveUserContent(files, ghostVehicleSkinPath);
        std::vector<unsigned char> diffuse;
        if (!skinArchive.empty() &&
            ExtractZipFile(skinArchive, "Diffuse.dds", &diffuse) &&
            UploadDdsBytes(*gpu_, 
                    diffuse, true, &ghostVehicleSkinTexture_,
                    textureMipSkipCount_)) {
            if (RenderDiagnostics::Get().diagnostics) {
                std::fprintf(stderr, "replay ghost skin uploaded: %s\n",
                             skinArchive.c_str());
            }
        } else if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr,
                         "replay ghost skin upload failed: %s (%s)\n",
                         ghostVehicleSkinPath.c_str(), skinArchive.c_str());
        }
    }
    // The scene's own texture at its index: RGBA with GPU mips, made once.
    const auto uploadSceneTexture = [&](std::uint32_t index) {
        const sandbox::PhysicsSandboxRenderTexture &source = scene_->textures[index];
        Texture &texture = textures_[index];
        if (texture.name != 0u || !SceneTextureUsable(source)) {
            return;
        }
        texture.name = UploadSceneTextureRgba(*gpu_, source, true, "scene texture");
        if (texture.name != 0u && source.width > 64u && source.height > 64u) {
            gpu_->Tex(texture.name).baseLevel = static_cast<std::uint32_t>(static_cast<std::int32_t>(textureMipSkipCount_));
        }
    };
    const auto uploadEmbedded = [&](std::uint32_t sourceIndex, bool srgb,
                                    std::uint32_t mipSkip, bool mipmapped) {
        const LoadPhase loadPhase("materials/embedded textures");
        if (sourceIndex >= scene_->textures.size()) {
            return std::int32_t{-1};
        }
        if (!srgb && mipmapped && sourceIndex < textures_.size()) uploadSceneTexture(sourceIndex);
        if (!srgb && mipmapped && sourceIndex < textures_.size() &&
            textures_[sourceIndex].name != 0u) {
            return static_cast<std::int32_t>(sourceIndex);
        }
        const auto &source = scene_->textures[sourceIndex];
        if (!SceneTextureUsable(source)) {
            return std::int32_t{-1};
        }
        const std::string key = "embedded:" + std::to_string(sourceIndex) +
                (srgb ? "#s" : "#l") + "#m" + std::to_string(mipSkip) +
                (mipmapped ? "#mips" : "#single");
        const auto cached = installedTextures.find(key);
        if (cached != installedTextures.end()) {
            return cached->second;
        }
        Texture texture;
        if (!mipmapped || mipSkip == 0u || source.width <= 64u || source.height <= 64u) {
            texture.nativeBlendFromOpacityEligible = source.nativeBlendFromOpacityEligible;
        }
        texture.name = UploadSceneTextureRgba(*gpu_, source, mipmapped, "scene texture");
        if (texture.name == 0u) return std::int32_t{-1};
        if (mipmapped && source.width > 64u && source.height > 64u) {
            const std::uint32_t maximumSkip = static_cast<std::uint32_t>(
                    std::floor(std::log2(static_cast<double>(
                            std::max(source.width, source.height)))));
            gpu_->Tex(texture.name).baseLevel = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::min(
                                    mipSkip, maximumSkip)));
        }
        const std::int32_t index =
                static_cast<std::int32_t>(textures_.size());
        textures_.push_back(texture);
        installedTextures.emplace(key, index);
        return index;
    };
    const auto extractMaterialTexture = [&]
            (const std::string &logicalPath,
             std::vector<unsigned char> *bytes) {
        return ExtractInstalledPackFile(
                       files, vehicleEnvironment.c_str(),
                       logicalPath.c_str(), bytes) ||
                (vehicleEnvironment != environment &&
                 ExtractInstalledPackFile(
                         files, environment.c_str(),
                         logicalPath.c_str(), bytes)) ||
                ExtractInstalledPackFile(
                        files, "Game", logicalPath.c_str(), bytes);
    };
    const auto uploadBitmapResource = [&](
            const sandbox::PhysicsSandboxMaterialBitmap &bitmap, bool srgb,
            std::uint32_t mipSkip, bool nativeDxtRows = false) {
        const LoadPhase loadPhase("materials/bitmaps");
        const bool mipmapped = NativeWorldBitmapUsesMipMaps(
                bitmap.bitmapClassId, bitmap.archivedFlags4c);
        const NativeBitmapMips::Policy bitmapPolicy{
                bitmap.archivedFlags4c, bitmap.archivedFlags50,
                bitmap.archivedFlags54.value_or(0x02000a00u),
                bitmap.archivedBitmapBorderColor, bitmap.archivedMipMapLowerAlpha,
                bitmap.archivedMipAlphaFadeFactors};
        const auto *nativeTgaPolicy = bitmap.bitmapClassId != 0u && bitmap.archivedFlags54
                ? &bitmapPolicy : nullptr;
        if (!mipmapped) mipSkip = 0u;
        // The launcher quality is applied while installed bitmap resources
        // are materialized. At quality zero, the native A01 start-sign
        // diffuse is a 256x256 resource rather than its 2048x2048 source.
        // Filter mode 3 selects native anisotropic keepers. Address flags
        // are independent: Fresnel's 0x1655 remains clamped trilinear.
        // CoastRoad is the captured exception: the live D3D9 draw
        // promotes its archived filter-2 sampler to anisotropic min/mag with
        // max anisotropy 4.
        const bool nativeCoastRoadAnisotropy =
                environment == "Coast" &&
                bitmap.imageSourcePath ==
                        "Coast\\Media\\Texture\\Image\\CoastRoad.dds";
        const bool anisotropic =
                (NativeWorldUsesAnisotropicSampler(bitmap.archivedSamplerFlags) ||
                 nativeCoastRoadAnisotropy) &&
                anisotropicSampleCount_ > 1u;
        const bool dx9FilterModeAnisotropic =
                NativeWorldUsesAnisotropicSampler(bitmap.archivedSamplerFlags);
        const bool normalFromHeight = NativeHeightNormal::Usage(bitmap.archivedFlags4c & 255u);
        const bool effectsFromHeight = NativeHeightEffects::Usage(bitmap.archivedFlags4c & 255u);
        const bool derivedFromHeight = normalFromHeight || effectsFromHeight;
        if (bitmap.fileGenKind == 2u && bitmap.fileGenIntegerParameters.size() >= 3u &&
                !bitmap.fileGenVectorParameters.empty()) {
            const auto &p = bitmap.fileGenIntegerParameters;
            const auto &color = bitmap.fileGenVectorParameters[0];
            std::string key = "#plain:" + bitmap.sourcePath + ':' + std::to_string(p[0]) + ':' +
                    std::to_string(p[1]) + ':' + std::to_string(p[2]) + ':' + std::to_string(mipmapped);
            for (const auto value : color) {
                u32 bits;
                std::memcpy(&bits, &value, sizeof(bits));
                key += ':' + std::to_string(bits);
            }
            if (const auto cached = installedTextures.find(key); cached != installedTextures.end())
                return cached->second;
            TextureLoadScope profile(TextureProducer::Generated);
            CPlugFileGen image;
            try { image.GenPlain(color, p[0], p[1], p[2]); }
            catch (const std::length_error &) { return std::int32_t{-1}; }
            if (p[2] != 4u) return std::int32_t{-1};
            Texture texture;
            // GenPlain's pixels are B,G,R,A bytes.
            std::vector<std::uint8_t> rgba(std::size_t(p[0]) * p[1] * 4u);
            const auto *bgra = static_cast<const std::uint8_t *>(image.PixelData());
            for (std::size_t texel = 0u; texel < rgba.size(); texel += 4u) {
                rgba[texel] = bgra[texel + 2u];
                rgba[texel + 1u] = bgra[texel + 1u];
                rgba[texel + 2u] = bgra[texel];
                rgba[texel + 3u] = bgra[texel + 3u];
            }
            texture.name = UploadRgbaTexture(*gpu_, p[0], p[1], rgba.data(), mipmapped, "plain texture");
            // GL's default wrap is repeat, as UploadRgbaTexture's.
            const auto index = static_cast<std::int32_t>(textures_.size());
            textures_.push_back(texture);
            installedTextures.emplace(key, index);
            return index;
        }
        if (!bitmap.imageSourcePath.empty()) {
            const bool nativeRaceAdvertisement =
                    bitmap.samplerName == "Diffuse" &&
                    bitmap.imageSourcePath ==
                            "Interface\\Advertising\\RaceAd8x1A.dds";
            // The race advertising keeper applies quality reduction despite
            // its narrow 64-pixel axis. A clean native A01 draw binds a
            // physical 128x16 texture whose level zero is byte-for-byte mip
            // 2 of the installed 512x64 RaceAd8x1A.dds.
            const bool nativeStartSignGlow =
                    bitmap.samplerName == "Glow" &&
                    bitmap.imageSourcePath ==
                            "Stadium\\Media\\Texture\\Image\\"
                            "StadiumStartSignGlow.dds";
            const bool nativeSkyHorizon =
                    bitmap.samplerName == "HorizonClouds" &&
                    bitmap.imageSourcePath ==
                            "Sky\\Media\\Texture\\Image\\"
                            "CloudsHorizonSunny.dds";
            // The same launcher quality keeps the 64-square start-light
            // atlas at mip 2 (16x16); the general small-texture guard would
            // otherwise leave its sharper source level active.
            const assets::GameFile installedPath = InstalledPath(
                    files, bitmap.imageSourcePath);
            const std::uint32_t installedMipSkip =
                    nativeRaceAdvertisement
                    ? std::min(mipSkip, 2u)
                    : nativeStartSignGlow
                    ? std::min(mipSkip, 2u) : mipSkip;
            // GameSkin image prefixes need not match the source filename:
            // e.g. GrassFresnel.tga is remapped to the mood's Grass image.
            // Retain the existing filename fallback when no alias is present.
            const assets::GameFile path = bitmap.replacementImage
                    ? assets::GameFile::FromText(files, bitmap.replacementImage->path)
                    : ResolveMoodImagePath(
                    bitmap.imageSourcePath, installedPath,
                    moodDirectory, moodImageRemaps);
            const bool direct3dCompressedRows = nativeDxtRows ||
                    NativeDxtUsesDirect3dRows(bitmap.imageSourcePath);
            std::string extension = (bitmap.replacementImage &&
                    !bitmap.replacementImage->archiveEntry.empty()
                    ? std::filesystem::path(bitmap.replacementImage->archiveEntry).extension()
                    : path.extension()).string();
            std::transform(extension.begin(), extension.end(),
                           extension.begin(), [](unsigned char value) {
                               return static_cast<char>(std::tolower(value));
                           });
            const bool jpegImage = extension == ".jpg" || extension == ".jpeg";
            const std::string cacheKey = path.string() +
                    (bitmap.replacementImage
                            ? "#entry:" + bitmap.replacementImage->archiveEntry
                            : "") +
                    (normalFromHeight
                     ? NativeHeightNormalKey(bitmapPolicy, bitmap.archivedBumpScale, bitmap.archivedBumpMipScale)
                     : effectsFromHeight
                     ? NativeHeightEffectsKey(bitmapPolicy, bitmap.archivedBumpScale, bitmap.archivedBumpMipScale)
                     : (srgb ? "#s" : "#l")) + "#m" +
                    std::to_string(installedMipSkip) +
                    (mipmapped ? "#mips" : "#single") +
                    (direct3dCompressedRows ? "#d3d-rows" : "") +
                    (nativeTgaPolicy && !derivedFromHeight && !jpegImage && extension != ".dds"
                            ? NativeTgaBitmapKey(bitmapPolicy) : "") +
                    (jpegImage ? NativeJpegBitmapKey(
                            bitmap.archivedFlags4c, bitmap.archivedFlags50) : "");
            const auto cached = installedTextures.find(cacheKey);
            if (cached != installedTextures.end()) {
                if (cached->second >= 0 && static_cast<std::size_t>(cached->second) < textures_.size() &&
                    textures_[cached->second].video) {
                    textures_[cached->second].video->CheckNativeClockBinding(bitmap.archivedFlags54);
                }
                if (anisotropic && cached->second >= 0 &&
                    static_cast<std::size_t>(cached->second) <
                            textures_.size()) {
                    textures_[cached->second].anisotropic = true;
                }
                return cached->second;
            }
            Texture texture;
            std::vector<unsigned char> bytes;
            bool uploaded = false;
            const bool directVideo = !normalFromHeight && extension == ".bik" &&
                    (!bitmap.replacementImage || bitmap.replacementImage->archiveEntry.empty());
            if (directVideo) {
                std::string videoError;
                texture.video = OpenGameVideo(path, &videoError);
                if (texture.video) {
                    texture.video->InitializeNativeClock(bitmap.archivedFlags54, texture.video->DecodedFrameTimeMs());
                }
                const auto *firstFrame = texture.video
                        ? texture.video->FrameRgb565(0u, &videoError) : nullptr;
                if (firstFrame != nullptr) {
                    uploaded = UploadNativeBinkFrame(*gpu_, texture.video->Width(), texture.video->Height(),
                                                    *firstFrame, mipmapped, &texture.name);
                    texture.nativeVideoRgb565 = uploaded;
                    texture.videoMipmapped = mipmapped;
                    texture.videoFrame = 0u;
                    texture.nativeBlendFromOpacityEligible = false;
                } else if (texture.video && !bitmap.replacementImage) {
                    // Preserve the legacy fallback for unproved alpha formats.
                    const auto *rgba = texture.video->Frame(0u, &videoError);
                    if (rgba != nullptr) {
                        texture.name = UploadRgbaTexture(*gpu_, texture.video->Width(), texture.video->Height(),
                                                         rgba->data(), false, "video");
                        texture.videoFrame = 0u;
                        uploaded = true;
                    }
                }
                if (!uploaded) {
                    texture.video.reset();
                    if (RenderDiagnostics::Get().diagnostics) {
                        std::fprintf(stderr, "video texture decode failed: %s (%s)\n",
                                     path.c_str(), videoError.c_str());
                    }
                }
            } else if (bitmap.replacementImage) {
                const auto &replacement = *bitmap.replacementImage;
                const bool read = replacement.archiveEntry.empty()
                        ? ReadFileBytes(path, &bytes)
                        : ExtractZipFile(path, replacement.archiveEntry, &bytes);
                if (read && effectsFromHeight && UploadNativeHeightEffects(*gpu_, 
                            bytes, bitmapPolicy, bitmap.archivedBumpScale,
                            bitmap.archivedBumpMipScale, mipmapped, installedMipSkip, &texture.name)) {
                    uploaded = true;
                } else if (read && !normalFromHeight && bytes.size() >= 4u &&
                    ReadU32Le(bytes, 0u) == 0x20534444u) {
                    uploaded = UploadDdsBytes(*gpu_, 
                            bytes, srgb, &texture.name, installedMipSkip,
                            nativeRaceAdvertisement || nativeStartSignGlow ||
                                    nativeSkyHorizon,
                            nativeRaceAdvertisement || nativeSkyHorizon,
                            direct3dCompressedRows,
                            &texture.nativeBlendFromOpacityEligible,
                            &texture.nativeDxtRows);
                } else if (read && normalFromHeight) {
                    uploaded = UploadNativeHeightNormal(*gpu_, 
                            bytes, bitmapPolicy, bitmap.archivedBumpScale,
                            bitmap.archivedBumpMipScale, mipmapped, installedMipSkip, &texture.name);
                } else if (read && jpegImage) {
                    uploaded = UploadNativeJpeg(*gpu_, 
                            bytes, bitmap.archivedFlags4c, bitmap.archivedFlags50,
                            mipmapped, installedMipSkip, &texture.name);
                    if (uploaded) texture.nativeBlendFromOpacityEligible = false;
                } else if (read) {
                    uploaded = UploadTgaBytes(*gpu_, 
                            bytes, srgb, &texture.name, installedMipSkip,
                            &texture.nativeBlendFromOpacityEligible, nativeTgaPolicy, mipmapped);
                }
            } else if (!normalFromHeight && jpegImage) {
                uploaded = ReadFileBytes(path, &bytes) && UploadNativeJpeg(*gpu_, 
                        bytes, bitmap.archivedFlags4c, bitmap.archivedFlags50,
                        mipmapped, installedMipSkip, &texture.name);
                if (uploaded) texture.nativeBlendFromOpacityEligible = false;
            } else {
                uploaded = effectsFromHeight && extension == ".tga" && ReadFileBytes(path, &bytes) &&
                           UploadNativeHeightEffects(*gpu_, 
                                   bytes, bitmapPolicy, bitmap.archivedBumpScale,
                                   bitmap.archivedBumpMipScale, mipmapped, installedMipSkip, &texture.name)
                        ? true
                        : (direct3dCompressedRows && extension == ".dds") ||
                                nativeRaceAdvertisement || nativeStartSignGlow ||
                                nativeSkyHorizon
                        ? (ReadFileBytes(path, &bytes) &&
                           UploadDdsBytes(*gpu_, bytes, srgb, &texture.name,
                                          installedMipSkip,
                                          nativeRaceAdvertisement || nativeStartSignGlow || nativeSkyHorizon,
                                          nativeRaceAdvertisement || nativeSkyHorizon,
                                          direct3dCompressedRows,
                                          &texture.nativeBlendFromOpacityEligible,
                                          &texture.nativeDxtRows))
                        : normalFromHeight
                        ? (ReadFileBytes(path, &bytes) &&
                           UploadNativeHeightNormal(*gpu_, 
                                   bytes, bitmapPolicy, bitmap.archivedBumpScale,
                                   bitmap.archivedBumpMipScale, mipmapped, installedMipSkip, &texture.name))
                        : UploadInstalledTexture(*gpu_, 
                                  path, srgb, &texture.name,
                                  installedMipSkip, &texture.nativeBlendFromOpacityEligible,
                                  nativeTgaPolicy, mipmapped);
            }
            if (!uploaded) {
                bytes.clear();
                bool extracted = extractMaterialTexture(
                        bitmap.imageSourcePath, &bytes);
                std::string ddsFallback = bitmap.imageSourcePath;
                if (!extracted && ddsFallback.size() >= 4u) {
                    std::string extension = ddsFallback.substr(
                            ddsFallback.size() - 4u);
                    std::transform(extension.begin(), extension.end(),
                                   extension.begin(), [](unsigned char value) {
                                       return static_cast<char>(
                                               std::tolower(value));
                                   });
                    if (extension == ".tga") {
                        ddsFallback.replace(
                                ddsFallback.size() - 4u, 4u, ".dds");
                        extracted = extractMaterialTexture(
                                ddsFallback, &bytes);
                    }
                }
                if (effectsFromHeight && extracted && UploadNativeHeightEffects(*gpu_, 
                            bytes, bitmapPolicy, bitmap.archivedBumpScale,
                            bitmap.archivedBumpMipScale, mipmapped, installedMipSkip, &texture.name)) {
                    uploaded = true;
                } else if (normalFromHeight && extracted) {
                    uploaded = UploadNativeHeightNormal(*gpu_, 
                            bytes, bitmapPolicy, bitmap.archivedBumpScale,
                            bitmap.archivedBumpMipScale, mipmapped, installedMipSkip, &texture.name);
                } else if (extracted && bytes.size() >= 4u &&
                    ReadU32Le(bytes, 0u) == 0x20534444u) {
                    // Some packed CPlugFileDds payloads retain a legacy .tga
                    // logical reference.
                    uploaded = UploadDdsBytes(*gpu_, 
                            bytes, srgb, &texture.name, mipSkip,
                            nativeSkyHorizon, nativeSkyHorizon,
                            direct3dCompressedRows, &texture.nativeBlendFromOpacityEligible,
                            &texture.nativeDxtRows);
                } else if (extracted) {
                    uploaded = UploadTgaBytes(*gpu_, 
                            bytes, srgb, &texture.name, mipSkip,
                            &texture.nativeBlendFromOpacityEligible, nativeTgaPolicy, mipmapped);
                }
            }
            if (uploaded) {
                if (!mipmapped) {
                    gpu_->Tex(texture.name).baseLevel = static_cast<std::uint32_t>(0);
                    gpu_->Tex(texture.name).maxLevel = static_cast<std::uint32_t>(0);
                    gpu_->Sampling(texture.name).minFilter = VK_FILTER_LINEAR; gpu_->Sampling(texture.name).mipmaps = false;
                }
                const bool nativeCloudAtlas =
                        bitmap.imageSourcePath ==
                                "Clouds\\Media\\Texture\\Image\\"
                                "Cumulus02.dds";
                if (nativeCloudAtlas ||
                    bitmap.imageSourcePath.find("StadiumCarPilot") !=
                            std::string::npos) {
                    // Both the cloud sprite atlas and the pilot/detail tire
                    // atlas use ClampEdge in their captured native draws.
                    gpu_->Sampling(texture.name).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                    gpu_->Sampling(texture.name).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                }
                texture.anisotropic = anisotropic;
                texture.dx9FilterModeAnisotropic =
                        dx9FilterModeAnisotropic;
                const std::int32_t index =
                        static_cast<std::int32_t>(textures_.size());
                textures_.push_back(texture);
                installedTextures.emplace(cacheKey, index);
                if (RenderDiagnostics::Get().diagnostics) {
                    std::fprintf(stderr, "texture uploaded: %s (%s)\n",
                                 path.c_str(), srgb ? "sRGB" : "linear");
                }
                return index;
            }
            if (RenderDiagnostics::Get().diagnostics) {
                std::fprintf(stderr, "texture upload failed: %s\n",
                             path.c_str());
            }
        }
        const std::int32_t embedded = bitmap.textureIndex
                ? uploadEmbedded(*bitmap.textureIndex, srgb, mipSkip, mipmapped)
                : std::int32_t{-1};
        if (anisotropic && embedded >= 0 &&
            static_cast<std::size_t>(embedded) < textures_.size()) {
            textures_[embedded].anisotropic = true;
            textures_[embedded].dx9FilterModeAnisotropic =
                    dx9FilterModeAnisotropic;
        }
        return embedded;
    };
    const sandbox::PhysicsSandboxMaterialBitmap *outputAlphaBitmap = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *shadowBitmap = nullptr;
    std::int32_t shadowTextureIndex = -1;
    std::optional<bool> outputAlphaEligibility;
    const auto uploadBitmap = [&](const sandbox::PhysicsSandboxMaterialBitmap &bitmap,
                                  bool srgb, std::uint32_t mipSkip,
                                  bool nativeDxtRows = false) {
        const auto index = uploadBitmapResource(
                bitmap, srgb, mipSkip, nativeDxtRows);
        if (&bitmap == outputAlphaBitmap) {
            outputAlphaEligibility = index >= 0
                    ? textures_[static_cast<std::size_t>(index)].nativeBlendFromOpacityEligible
                    : std::nullopt;
        }
        if (&bitmap == shadowBitmap) shadowTextureIndex = index;
        return index;
    };
    const auto uploadCubeBitmap = [&]
            (const sandbox::PhysicsSandboxMaterialBitmap &bitmap) {
        if (bitmap.imageSourcePath.empty()) {
            return std::int32_t{-1};
        }
        const assets::GameFile installedPath = InstalledPath(
                files, bitmap.imageSourcePath);
        const assets::GameFile path = bitmap.replacementImage
                ? assets::GameFile::FromText(files, bitmap.replacementImage->path)
                : ResolveMoodImagePath(
                bitmap.imageSourcePath, installedPath,
                moodDirectory, moodImageRemaps, false);
        const std::string cacheKey = path.string() +
                (bitmap.replacementImage
                        ? "#entry:" + bitmap.replacementImage->archiveEntry : "") +
                "#cube";
        const auto cached = installedTextures.find(cacheKey);
        if (cached != installedTextures.end()) {
            return cached->second;
        }
        Texture texture;
        texture.cube = true;
        std::vector<unsigned char> replacementBytes;
        const bool archived = bitmap.replacementImage &&
                !bitmap.replacementImage->archiveEntry.empty();
        bool uploaded = archived
                ? ExtractZipFile(path, bitmap.replacementImage->archiveEntry,
                                 &replacementBytes) &&
                        UploadDdsCubeBytes(*gpu_, replacementBytes, true, &texture.name)
                : UploadDdsCube(*gpu_, path, true, &texture.name);
        texture.moodRemapped = uploaded && !bitmap.replacementImage &&
                path != installedPath;
        if (!uploaded) {
            std::vector<unsigned char> bytes;
            uploaded = extractMaterialTexture(
                               bitmap.imageSourcePath, &bytes) &&
                    UploadDdsCubeBytes(*gpu_, bytes, true, &texture.name);
        }
        if (!uploaded) {
            return std::int32_t{-1};
        }
        const std::int32_t index =
                static_cast<std::int32_t>(textures_.size());
        textures_.push_back(texture);
        installedTextures.emplace(cacheKey, index);
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr, "cube texture uploaded: %s\n",
                         path.string().c_str());
        }
        return index;
    };
    const auto uploadGeneratedNormalizationCube = [&]
            (const sandbox::PhysicsSandboxMaterialBitmap &bitmap) {
        if (bitmap.fileGenKind != 7u || bitmap.fileGenIntegerParameters.size() < 2u ||
            bitmap.fileGenIntegerParameters[1] != 3u ||
            (bitmap.archivedFlags4c & 0xffffu) != 10u ||
            (bitmap.archivedFlags4c & 0x100000u) != 0u ||
            (bitmap.archivedFlags50 & 0x40000000u) == 0u) {
            return std::int32_t{-1};
        }
        const std::uint32_t size = bitmap.fileGenIntegerParameters[0];
        const auto sampler = NativeWorldSampler(bitmap.archivedSamplerFlags,
                bitmap.archivedFlags4c, bitmap.archivedFlags50,
                bitmap.archivedFlags54.value_or(0u), bitmap.archivedMipMapLodBias,
                bitmap.archivedBitmapMipMapLodBias, bitmap.archivedSamplerBorderColor,
                NativeWorldMaximumFiltering(systemDisplay.anisotropicFilterQuality));
        const std::string cacheKey = "#filegen-normalization-cube:" + std::to_string(size) + ":" +
                std::to_string(sampler.filtering);
        const auto cached = installedTextures.find(cacheKey);
        if (cached != installedTextures.end()) return cached->second;
        Texture texture;
        texture.cube = true;
        if (!UploadNormalizationCube(*gpu_, size, sampler.filtering, &texture.name)) return std::int32_t{-1};
        const std::int32_t index = static_cast<std::int32_t>(textures_.size());
        textures_.push_back(texture);
        installedTextures.emplace(cacheKey, index);
        return index;
    };
    const auto uploadGeneratedCubeInvHemi = [&]
            (const sandbox::PhysicsSandboxMaterialBitmap &bitmap) {
        if (!bitmap.fileGenKind || *bitmap.fileGenKind != 0x13u ||
            bitmap.fileGenIntegerParameters.empty()) {
            return std::int32_t{-1};
        }
        const std::uint32_t size = bitmap.fileGenIntegerParameters[0];
        const std::string cacheKey =
                "#filegen-cube-inv-hemi:" + std::to_string(size);
        const auto cached = installedTextures.find(cacheKey);
        if (cached != installedTextures.end()) {
            return cached->second;
        }
        Texture texture;
        texture.cube = true;
        if (!UploadCubeInvHemi(*gpu_, size, &texture.name)) {
            return std::int32_t{-1};
        }
        const std::int32_t index =
                static_cast<std::int32_t>(textures_.size());
        textures_.push_back(texture);
        installedTextures.emplace(cacheKey, index);
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr,
                         "generated CubeInvHemi uploaded: kind=0x%02x size=%u\n",
                         *bitmap.fileGenKind, size);
        }
        return index;
    };
    const auto uploadGeneratedSpecularCube = [&]
            (const sandbox::PhysicsSandboxMaterialBitmap &bitmap) {
        if (!bitmap.fileGenKind || *bitmap.fileGenKind != 0x11u ||
            bitmap.fileGenIntegerParameters.empty() ||
            bitmap.fileGenFloatParameters.empty()) {
            return std::int32_t{-1};
        }
        const std::uint32_t size = bitmap.fileGenIntegerParameters[0];
        const float exponent = bitmap.fileGenFloatParameters[0];
        const std::string cacheKey = "#filegen-specular-cube:" +
                std::to_string(size) + ":" + std::to_string(exponent);
        const auto cached = installedTextures.find(cacheKey);
        if (cached != installedTextures.end()) {
            return cached->second;
        }
        Texture texture;
        texture.cube = true;
        if (!UploadSpecularCube(*gpu_, size, exponent, &texture.name)) {
            return std::int32_t{-1};
        }
        const std::int32_t index =
                static_cast<std::int32_t>(textures_.size());
        textures_.push_back(texture);
        installedTextures.emplace(cacheKey, index);
        return index;
    };
    const auto uploadGeneratedSpecularLut = [&]
            (const sandbox::PhysicsSandboxMaterialBitmap &bitmap) {
        if (!bitmap.fileGenKind || *bitmap.fileGenKind != 0x0eu ||
            bitmap.fileGenIntegerParameters.empty() ||
            bitmap.fileGenFloatParameters.empty()) {
            return std::int32_t{-1};
        }
        const std::uint32_t size = bitmap.fileGenIntegerParameters[0];
        const float exponent = bitmap.fileGenFloatParameters[0];
        const std::string cacheKey = NativeGeneratedSpecularLutKey(
                size, exponent, bitmap.archivedFlags4c, bitmap.archivedFlags50);
        const auto cached = installedTextures.find(cacheKey);
        if (cached != installedTextures.end()) {
            return cached->second;
        }
        Texture texture;
        if (!UploadNativeSpecularLut(*gpu_, size, exponent,
                bitmap.archivedFlags4c, bitmap.archivedFlags50, &texture.name)) {
            return std::int32_t{-1};
        }
        const std::int32_t index =
                static_cast<std::int32_t>(textures_.size());
        textures_.push_back(texture);
        installedTextures.emplace(cacheKey, index);
        return index;
    };
    std::vector<bool> vehicleParticleMaterials(scene_->materials.size(), false);
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    std::array<std::string, 2> authoredCommon;
    bool authoredCommonLoaded = false;
    std::unordered_map<std::string, std::shared_ptr<AuthoredPreLight>> authoredPreLightCache;
    std::unordered_map<std::string, std::shared_ptr<AuthoredTSelfI>> authoredTSelfICache;
    const auto loadAuthoredCommon = [&] {
        if (authoredCommonLoaded) return;
        authoredCommonLoaded = true;
        constexpr std::array<const char *, 2> paths{
                "Media\\Text\\VHlsl\\Common.VHlsl.Txt", "Media\\Text\\PHlsl\\Common.PHlsl.Txt"};
        for (std::size_t stage = 0; stage < paths.size(); ++stage) {
            std::vector<unsigned char> bytes;
            if (ExtractInstalledPackFile(files, "Resource", paths[stage], &bytes))
                authoredCommon[stage].assign(bytes.begin(), bytes.end());
        }
    };
#endif
    for (const auto &model : scene_->vehicleParticleModels) {
        for (const auto &type : model.particleTypes) {
            if (type.materialIndex < vehicleParticleMaterials.size()) {
                vehicleParticleMaterials[type.materialIndex] = true;
            }
        }
    }
    for (std::size_t materialIndex = 0u;
         materialIndex < scene_->materials.size(); ++materialIndex) {
        const auto &material = scene_->materials[materialIndex];
        outputAlphaBitmap = NativeWorldOutputAlphaBitmap(material);
        if (vehicleParticleMaterials[materialIndex]) {
            auto &bindings = particleBitmapBindings_[materialIndex];
            bindings.resize(material.bitmaps.size());
            float maxAnisotropy = 1.0f;
            const bool anisotropy = gpu_->GetDevice().Capabilities().samplerAnisotropy;
            if (anisotropy) maxAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
            for (std::size_t i = 0; i < material.bitmaps.size(); ++i) {
                auto bitmap = material.bitmaps[i];
                if (moodBitmapPack && !bitmap.logicalSourcePath.empty()) {
                    const auto path = ResolveGameSkinRemapPath(*moodBitmapPack,
                            bitmap.logicalSourcePath, moodBitmapRemaps);
                    if (path) {
                        ByteBuffer bytes;
                        if (!moodBitmapPack->ExtractPath(path->c_str(), &bytes)) {
                            if (error) *error = "could not read remapped particle bitmap: " + *path;
                            return false;
                        }
                        const auto replacement = DecodeBitmapRenderArchive(bytes.Data(), bytes.Size(), path->c_str());
                        if (!replacement) {
                            if (error) *error = "could not decode remapped particle bitmap: " + *path;
                            return false;
                        }
                        bitmap.sourcePath = *path;
                        bitmap.imageSourcePath = replacement->imagePlainPath;
                        bitmap.textureIndex.reset();
                        bitmap.replacementImage.reset();
                        bitmap.bitmapClassId = replacement->bitmapClassId;
                        bitmap.renderClassId = replacement->renderClassId;
                        bitmap.cameraRenderFlags = replacement->cameraRenderFlags;
                        bitmap.cameraRenderPostFlags = replacement->cameraRenderPostFlags;
                        bitmap.cameraRenderVisibleFilters = replacement->cameraRenderVisibleFilters;
                        bitmap.archivedFlags4c = replacement->archivedFlags4c;
                        bitmap.archivedFlags50 = replacement->archivedFlags50;
                        bitmap.archivedFlags54 = replacement->archivedFlags54;
                        bitmap.archivedBitmapMipMapLodBias = replacement->archivedBitmapMipMapLodBias;
                        bitmap.archivedBumpScale = replacement->archivedBumpScale;
                        bitmap.archivedBumpMipScale = replacement->archivedBumpMipScale;
                        bitmap.archivedBitmapBorderColor = replacement->archivedBitmapBorderColor;
                        bitmap.archivedMipMapLowerAlpha = replacement->archivedMipMapLowerAlpha;
                        bitmap.archivedMipAlphaFadeFactors = replacement->archivedMipAlphaFadeFactors;
                        bitmap.fileGenKind = replacement->fileGen ? std::optional<u32>(replacement->fileGen->kind) : std::nullopt;
                        bitmap.fileGenIntegerParameters = replacement->fileGen ? replacement->fileGen->integerParameters : std::vector<u32>{};
                        bitmap.fileGenVectorParameters = replacement->fileGen ? replacement->fileGen->vectorParameters : std::vector<std::array<float, 4>>{};
                        bitmap.fileGenFloatParameters = replacement->fileGen ? replacement->fileGen->floatParameters : std::vector<float>{};
                    }
                }
                bindings[i].texture = uploadBitmap(bitmap, false,
                        (bitmap.archivedFlags50 & 1u) ? textureMipSkipCount_ : 0u, true);
                const auto sampler = NativeWorldSampler(bitmap.archivedSamplerFlags,
                        bitmap.archivedFlags4c, bitmap.archivedFlags50,
                        bitmap.archivedFlags54.value_or(0u), bitmap.archivedMipMapLodBias,
                        bitmap.archivedBitmapMipMapLodBias, bitmap.archivedSamplerBorderColor,
                        NativeWorldMaximumFiltering(systemDisplay.anisotropicFilterQuality));
                bindings[i].sampler = SharedWorldSampler(sampler, anisotropy,
                        static_cast<float>(anisotropicSampleCount_), maxAnisotropy);
                bindings[i].d3dIsotropicLod = sampler.filtering != 3u || !anisotropy;
                bindings[i].lodBias = sampler.lodBias;
            }
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
            auto retained = retainedMaterial(material, !material.shaderPasses.empty());
            const bool directShader = std::any_of(scene_->vehicleParticleModels.begin(),
                    scene_->vehicleParticleModels.end(), [&](const auto &model) {
                return std::any_of(model.particleTypes.begin(),model.particleTypes.end(),[&](const auto &type) {
                    return type.materialIndex == materialIndex && type.materialPath.empty() &&
                            type.shaderPath == material.shaderPath;
                });
            });
            if (!retained && directShader && nativeWorldResources_ && !material.shaderPasses.empty()) {
                std::string diagnostic;
                retained = nativeWorldResources_->LoadShaderMaterial(material.shaderPath, &diagnostic);
                if (!retained) std::fprintf(stderr,"particle shader material %zu: %s\n",materialIndex,diagnostic.c_str());
            }
            if (!material.shaderPasses.empty()) std::fprintf(stderr,
                    "particle retained material=%zu ready=%d passes=%zu source=%s shader=%s\n",
                    materialIndex,static_cast<bool>(retained),material.shaderPasses.size(),
                    material.sourcePath.c_str(),material.shaderPath.c_str());
            if (retained) {
                for (std::size_t pass = 0; pass < material.shaderPasses.size(); ++pass) {
                    std::string diagnostic;
                    auto authored = AuthoredWorldPass::Create(*gpu_, retained, pass, &diagnostic);
                    particleAuthoredPasses_[materialIndex].push_back(std::move(authored));
                    if (!diagnostic.empty()) std::fprintf(stderr,
                            "particle authored pass %zu/%zu: %s\n", materialIndex, pass, diagnostic.c_str());
                }
            }
#endif
        }
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
        if (std::any_of(material.bitmaps.begin(), material.bitmaps.end(),
                [](const auto &bitmap) { return bitmap.waterFrustum.has_value(); })) {
            auto retained = retainedMaterial(material);
            if (retained) {
                auto owner = retained.Enter();
                auto *shader = retained.Shader();
                materialNativeShaders_[materialIndex] = shader;
                for (const auto &bitmap : material.bitmaps) {
                    if (!bitmap.waterFrustum || !bitmap.shaderTextureApplyIndex) continue;
                    auto *address = shader->GetBitmapAdrToRenderFromId(*bitmap.shaderTextureApplyIndex);
                    auto *native = address != nullptr ? address->Bitmap() : nullptr;
                    if (native == nullptr || !nativeWorldResources_->IsSelectedSource(native->fid, bitmap.sourcePath) ||
                            address->SamplerName() != CMwId::CreateFromLocalName(bitmap.samplerName.c_str()) ||
                            dynamic_cast<CPlugBitmapRenderWater *>(native->RenderPayload()) == nullptr) continue;
                    if (bitmap.samplerName == "Reflect" || bitmap.samplerName == "RenderEnv")
                        materialNativeWaterTargets_[materialIndex][0] = native;
                    else if (bitmap.samplerName == "Refrac")
                        materialNativeWaterTargets_[materialIndex][1] = native;
                }
            }
        }
#endif
        const auto shadowSampler = std::find_if(material.bitmaps.begin(), material.bitmaps.end(),
                [](const auto &bitmap) { return bitmap.shaderTextureApplyIndex == 0u; });
        shadowBitmap = shadowSampler != material.bitmaps.end() ? &*shadowSampler : nullptr;
        shadowTextureIndex = -1;
        materialUsesVisualProjection_[materialIndex] =
                NativeMaterialUsesVisualProjection(material, systemDisplay.shaderQuality);
        outputAlphaEligibility.reset();
        auto cloudBitmap = std::find_if(material.bitmaps.begin(), material.bitmaps.end(),
                [](const auto &bitmap) { return NativeCloudUvSampler(bitmap, "Clouds"); });
        if (cloudBitmap == material.bitmaps.end())
            cloudBitmap = std::find_if(material.bitmaps.begin(), material.bitmaps.end(),
                    [](const auto &bitmap) { return NativeCloudUvSampler(bitmap, "Envmap"); });
        if (nativeCloudUvMaterials[materialIndex] &&
            cloudBitmap != material.bitmaps.end()) {
            const auto selectFunction = [&](const auto &function) {
                const auto action = NativeShaderUvSelectType4(
                        function.hasLayerBinding, function.layerName,
                        cloudBitmap->samplerName, function.decoded,
                        function.signalFlags, function.inputId);
                if (action == NativeShaderUvSelectionAction::Ignore) return;
                materialCloudUvFunctions_[materialIndex].reset();
                if (action == NativeShaderUvSelectionAction::Invalidate) return;
                sandbox::PhysicsSandboxShaderUvFunction selected;
                selected.hasLayerBinding = true;
                selected.decoded = true;
                selected.selectedPath = function.selectedPath;
                selected.layerName = function.layerName;
                selected.signalFlags = function.signalFlags;
                selected.period = function.period;
                selected.base = function.base;
                selected.velocity = function.velocity;
                selected.scale = function.scale;
                if (CACHED_GETENV("FOREVERVIEWER_TRACE_SHADER_UV") != nullptr) {
                    std::fprintf(stderr,
                            "shader-uv material=%zu path=%s period=%g scale=%g,%g\n",
                            materialIndex, selected.selectedPath.c_str(),
                            selected.period, selected.scale[0], selected.scale[1]);
                }
                materialCloudUvFunctions_[materialIndex] = std::move(selected);
            };
            for (const auto &function : material.shaderUvFunctions) {
                const auto replacement = remappedUvFunctions.find(function.sourcePath);
                if (replacement == remappedUvFunctions.end()) {
                    selectFunction(function);
                } else {
                    for (const auto &resolved : replacement->second) selectFunction(resolved);
                }
            }
        }
        if (const auto &selected = materialCloudUvFunctions_[materialIndex]) {
            // CMotionShader::InstallNewMotionOnShader (00570349) eagerly
            // evaluates once, then scheme 10 owns subsequent updates.
            materialCloudUvCaches_[materialIndex].Install(
                    {selected->base, selected->velocity, selected->scale,
                     selected->period, selected->signalFlags},
                    shaderFunctionAdapterTimeMs_);
        }
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr,
                         "viewer material[%zu] source=%s model=%s shader=%s "
                         "req=0x%08x flags=0x%08x visible=0x%04x "
                         "apply=%08x,%08x "
                         "transparent=%d "
                         "additive=%d\n",
                         materialIndex, material.sourcePath.c_str(),
                         material.modelPath.c_str(), material.shaderPath.c_str(),
                         material.shaderRequirementFlags, material.shaderFlags,
                         material.shaderVisibleId,
                         material.shaderApplyField,
                         material.shaderApplyField2,
                         material.transparent ? 1 : 0,
                         material.additive ? 1 : 0);
            for (std::size_t passIndex = 0u;
                 passIndex < material.shaderPasses.size(); ++passIndex) {
                const auto &pass = material.shaderPasses[passIndex];
                const auto dumpProgram = [&](const char *stage,
                                             const auto &program) {
                    std::fprintf(stderr,
                                 "viewer shader pass=%zu stage=%s path=%s "
                                 "loads=%zu values=%zu\n",
                                 passIndex, stage, program.sourcePath.c_str(),
                                 program.loads.size(), program.values.size());
                    for (const auto &load : program.loads) {
                        std::fprintf(stderr,
                                     "viewer shader load stage=%s name=%s "
                                     "words=%08x,%08x,%08x,%08x\n",
                                     stage, load.name.c_str(),
                                     load.descriptorWords[0],
                                     load.descriptorWords[1],
                                     load.descriptorWords[2],
                                     load.descriptorWords[3]);
                    }
                    for (std::size_t valueIndex = 0u;
                         valueIndex < program.values.size(); ++valueIndex) {
                        const auto &value = program.values[valueIndex];
                        std::fprintf(stderr,
                                     "viewer shader value stage=%s index=%zu "
                                     "value=%g,%g,%g,%g\n",
                                     stage, valueIndex, value[0], value[1],
                                     value[2], value[3]);
                    }
                };
                dumpProgram("vertex", pass.vertexProgram);
                dumpProgram("pixel", pass.pixelProgram);
                if (material.shaderPath ==
                        "Techno2\\Media\\Shader\\VDep Fence PC3.Shader.Gbx") {
                    std::fprintf(stderr,
                                 "viewer VDep Fence vertex source:\n%s\n",
                                 pass.vertexProgram.source.c_str());
                    std::fprintf(stderr,
                                 "viewer VDep Fence pixel source:\n%s\n",
                                 pass.pixelProgram.source.c_str());
                }
            }
            for (const auto &bitmap : material.bitmaps) {
                std::fprintf(stderr,
                             "viewer bitmap sampler=%s source=%s image=%s "
                             "texture=%lld class=0x%08x render=0x%08x "
                             "flags4c=0x%08x flags50=0x%08x mip=%d bumpMip=%g "
                             "sampler=0x%08x filter=%u maxMip=%u bias=%g "
                             "tc=%d gen=%d\n",
                             bitmap.samplerName.c_str(),
                             bitmap.sourcePath.c_str(),
                             bitmap.imageSourcePath.c_str(),
                             bitmap.textureIndex
                                     ? static_cast<long long>(*bitmap.textureIndex)
                                     : -1ll,
                             bitmap.bitmapClassId, bitmap.renderClassId,
                             bitmap.archivedFlags4c,
                             bitmap.archivedFlags50,
                             (bitmap.archivedFlags50 & 1u) != 0u ? 1 : 0,
                             bitmap.archivedBumpMipScale,
                             bitmap.archivedSamplerFlags,
                             (bitmap.archivedSamplerFlags >> 1u) & 3u,
                             (bitmap.archivedSamplerFlags >> 13u) & 15u,
                             bitmap.archivedMipMapLodBias,
                             bitmap.textureCoordinateIndex
                                     ? static_cast<int>(
                                               *bitmap.textureCoordinateIndex)
                                     : -1,
                             bitmap.generatedUv
                                     ? static_cast<int>(*bitmap.generatedUv)
                                     : -1);
                if (bitmap.lightOccProjectionExtent &&
                    bitmap.lightOccUnderBlend) {
                    std::fprintf(
                            stderr,
                            "viewer bitmap light-occ extent=%g underBlend=%g source=%s\n",
                            *bitmap.lightOccProjectionExtent,
                            *bitmap.lightOccUnderBlend,
                            bitmap.lightOccSourceBitmapPath.c_str());
                }
                if (bitmap.fileGenKind) {
                    std::fprintf(stderr,
                                 "viewer bitmap generator kind=0x%02x ints=%zu vecs=%zu floats=%zu\n",
                                 *bitmap.fileGenKind,
                                 bitmap.fileGenIntegerParameters.size(),
                                 bitmap.fileGenVectorParameters.size(),
                                 bitmap.fileGenFloatParameters.size());
                    if (RenderDiagnostics::Get().diagnostics) {
                        std::fputs("viewer bitmap generator ints=", stderr);
                        for (std::uint32_t parameter :
                             bitmap.fileGenIntegerParameters) {
                            std::fprintf(stderr, "%u,", parameter);
                        }
                        std::fputc('\n', stderr);
                    }
                }
                if (bitmap.hemisphereLayout) {
                    std::fprintf(stderr,
                                 "viewer bitmap hemisphere layout=%u radius=%.6f under=%.6f\n",
                                 *bitmap.hemisphereLayout,
                                 bitmap.hemisphereRadius.value_or(0.0f),
                                 bitmap.hemisphereUnderBlend.value_or(0.0f));
                }
                if (bitmap.lightFromMapMinimumAtlasGrid &&
                    bitmap.lightFromMapObjectYRange &&
                    bitmap.lightFromMapRgbRange &&
                    bitmap.lightFromMapAmbientDiffuseRange &&
                    bitmap.lightFromMapDynamicRange) {
                    std::fprintf(
                            stderr,
                            "viewer bitmap LightFromMap grid=%u..%u objectY=%g,%g rgb=%g,%g ad=%g,%g dynamic=%g,%g\n",
                            *bitmap.lightFromMapMinimumAtlasGrid,
                            bitmap.lightFromMapMaximumAtlasGrid.value_or(0u),
                            (*bitmap.lightFromMapObjectYRange)[0],
                            (*bitmap.lightFromMapObjectYRange)[1],
                            (*bitmap.lightFromMapRgbRange)[0],
                            (*bitmap.lightFromMapRgbRange)[1],
                            (*bitmap.lightFromMapAmbientDiffuseRange)[0],
                            (*bitmap.lightFromMapAmbientDiffuseRange)[1],
                            (*bitmap.lightFromMapDynamicRange)[0],
                            (*bitmap.lightFromMapDynamicRange)[1]);
                }
                if (bitmap.waterFlags && bitmap.waterFrustum) {
                    std::fprintf(
                            stderr,
                            "viewer bitmap water flags=0x%08x clear=0x%08x height=%g "
                            "wave=%g normal=%g,%g frustum=%g,%g,%g,%g,%g,%g,%g\n",
                            *bitmap.waterFlags,
                            bitmap.waterClearColor.value_or(0u),
                            bitmap.waterMinimumHeight.value_or(0.0f),
                            bitmap.waterWaveStep.value_or(0.0f),
                            bitmap.waterNormalScaleX.value_or(0.0f),
                            bitmap.waterNormalScaleY.value_or(0.0f),
                            (*bitmap.waterFrustum)[0],
                            (*bitmap.waterFrustum)[1],
                            (*bitmap.waterFrustum)[2],
                            (*bitmap.waterFrustum)[3],
                            (*bitmap.waterFrustum)[4],
                            (*bitmap.waterFrustum)[5],
                            (*bitmap.waterFrustum)[6]);
                }
            }
        }
        const sandbox::PhysicsSandboxMaterialBitmap *color = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *normal = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *specular = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *selfIllum = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *lighting = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *fresnel = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *reflection = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *cubeInvHemi = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *normalizationCube = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *blend2 = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *blendMask = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *stripe = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *soil = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *soilFix = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *occlusion = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *preLight = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *mask = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *dirt = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *translucent = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *skyGradient = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *skyHorizon = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *iceGrass = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *iceBorders = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *specularCube = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *rearLightSpecularCube =
                nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *paraSphere = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *transluRgb = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *rotate3D = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *specularLut = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *blend3 = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *waterReflect = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *waterRefract = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *lakeRenderEnvironment =
                nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *vdepDiffuse = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *vdepFence = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *vdepFade = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *shadowSkirt = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *displacementHeight =
                nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *displacementBorders =
                nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *fakeSpec = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *turboMask = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *alpineSignsAnim = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *foam1 = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *foam2 = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *foam3 = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *foamClouds = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *panorama = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *glow = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *envmap = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *tunnelEnvmap = nullptr;
        const sandbox::PhysicsSandboxMaterialBitmap *trafficDiffuse = nullptr;
        int colorPriority = -1;
        if (material.sourcePath.find("StadiumCarSkin.Material") !=
                    std::string::npos ||
            material.modelPath.find("StadiumCarSkin.Material") !=
                    std::string::npos) {
            materialUsesVehicleSkin_[materialIndex] = true;
        }
        for (const auto &bitmap : material.bitmaps) {
            std::string imagePath = bitmap.imageSourcePath;
            std::transform(imagePath.begin(), imagePath.end(),
                           imagePath.begin(), [](unsigned char value) {
                               return static_cast<char>(std::tolower(value));
                           });
            if (imagePath.find("stadiumcarskin.dds") != std::string::npos) {
                materialUsesVehicleSkin_[materialIndex] = true;
            }
            const int priority = SamplerPriority(bitmap.samplerName);
            if (shadowSkirt == nullptr && bitmap.samplerName.empty() &&
                material.shaderPath ==
                        "Techno\\Media\\Shader\\ShadowSkirtPC1.Shader.Gbx") {
                shadowSkirt = &bitmap;
            }
            if (IsColorSampler(bitmap.samplerName) &&
                priority > colorPriority) {
                color = &bitmap;
                colorPriority = priority;
            }
            if (normal == nullptr && IsNormalSampler(bitmap.samplerName))
                normal = &bitmap;
            if (specular == nullptr && IsSpecularSampler(bitmap.samplerName))
                specular = &bitmap;
            if (selfIllum == nullptr && IsSelfIllumSampler(bitmap.samplerName))
                selfIllum = &bitmap;
            if (lighting == nullptr &&
                (bitmap.samplerName == "Lighting" ||
                 bitmap.samplerName == "LightFromMap" ||
                 bitmap.samplerName == "PreLight")) {
                lighting = &bitmap;
            }
            if (fresnel == nullptr && bitmap.samplerName == "Fresnel") {
                fresnel = &bitmap;
            }
            if (reflection == nullptr &&
                (bitmap.samplerName.find("ReflectSoft") != std::string::npos ||
                 bitmap.samplerName.find("EnvCubic") != std::string::npos ||
                 bitmap.samplerName.find("EnvCube") != std::string::npos ||
                 bitmap.samplerName.find("CubeReflect") != std::string::npos)) {
                reflection = &bitmap;
            }
            if (cubeInvHemi == nullptr &&
                bitmap.samplerName == "CubeInvHemi" &&
                bitmap.fileGenKind && *bitmap.fileGenKind == 0x13u) {
                cubeInvHemi = &bitmap;
            }
            if (bitmap.samplerName == "CubeSxSySz") normalizationCube = &bitmap;
            if (bitmap.samplerName == "Blend2") blend2 = &bitmap;
            if (bitmap.samplerName == "BlendI") blendMask = &bitmap;
            if (bitmap.samplerName == "Blend3") blend3 = &bitmap;
            if (bitmap.samplerName == "Diffuse" &&
                bitmap.renderClassId ==
                        TMNF_CLASS_CPlugBitmapRenderCamera) {
                vdepDiffuse = &bitmap;
            }
            if (bitmap.samplerName == "FenceA") vdepFence = &bitmap;
            if (bitmap.samplerName == "DispH01")
                displacementHeight = &bitmap;
            if (bitmap.samplerName == "Borders")
                displacementBorders = &bitmap;
            if (bitmap.samplerName == "FadeXZ") vdepFade = &bitmap;
            if (bitmap.samplerName == "FakeSpec") fakeSpec = &bitmap;
            if (bitmap.samplerName == "TurboMask") turboMask = &bitmap;
            if (bitmap.samplerName == "Anim") alpineSignsAnim = &bitmap;
            if (bitmap.samplerName == "Foam 1") foam1 = &bitmap;
            if (bitmap.samplerName == "Foam 2") foam2 = &bitmap;
            if (bitmap.samplerName == "Foam 3") foam3 = &bitmap;
            if (bitmap.samplerName == "Clouds") foamClouds = &bitmap;
            if (bitmap.samplerName == "Panorama") panorama = &bitmap;
            if (bitmap.samplerName == "Glow") glow = &bitmap;
            if (bitmap.samplerName == "Envmap") envmap = &bitmap;
            if (bitmap.samplerName == "EnvMap") tunnelEnvmap = &bitmap;
            if (bitmap.samplerName == "Diffuse") trafficDiffuse = &bitmap;
            if (bitmap.samplerName == "Reflect" && bitmap.waterFlags) {
                waterReflect = &bitmap;
            }
            if (bitmap.samplerName == "Refrac") {
                waterRefract = &bitmap;
            }
            if (bitmap.samplerName == "RenderEnv" && bitmap.waterFlags) {
                lakeRenderEnvironment = &bitmap;
            }
            if (bitmap.samplerName == "Refrac" &&
                !bitmap.waterFogImageSourcePath.empty()) {
                sandbox::PhysicsSandboxMaterialBitmap fogBitmap;
                fogBitmap.bitmapClassId = TMNF_CLASS_CPlugBitmap;
                fogBitmap.archivedSamplerFlags = 1u;
                fogBitmap.imageSourcePath = bitmap.waterFogImageSourcePath;
                fogBitmap.archivedFlags4c = bitmap.waterFogBitmapFlags4c;
                fogBitmap.archivedFlags50 = bitmap.waterFogBitmapFlags50;
                materialWaterFogTextureIndices_[materialIndex] =
                        uploadBitmap(fogBitmap, false, textureMipSkipCount_, true);
            }
            if (bitmap.samplerName == "Stripe") stripe = &bitmap;
            if (bitmap.samplerName == "Soil") soil = &bitmap;
            if (bitmap.samplerName == "SoilFix") soilFix = &bitmap;
            if (bitmap.samplerName == "Occlusion") occlusion = &bitmap;
            if (bitmap.samplerName == "PreLightGen") {
                preLight = &bitmap;
                materialHasPreLightGen_[materialIndex] = true;
            }
            if (bitmap.samplerName == "Mask") mask = &bitmap;
            if (bitmap.samplerName == "DirtMarks") dirt = &bitmap;
            if (bitmap.samplerName == "Translucent") translucent = &bitmap;
            if (bitmap.samplerName == "GradientV") skyGradient = &bitmap;
            if (bitmap.samplerName == "HorizonClouds") skyHorizon = &bitmap;
            if (bitmap.samplerName == "Grass") iceGrass = &bitmap;
            if (bitmap.samplerName == "Borders") iceBorders = &bitmap;
            if (bitmap.samplerName == "SpecularCubeL" &&
                bitmap.fileGenKind && *bitmap.fileGenKind == 0x11u) {
                specularCube = &bitmap;
            }
            // TDiffG_SelfI CSpecL names its generated lobe Specular.
            if (bitmap.samplerName == "Specular" &&
                bitmap.fileGenKind && *bitmap.fileGenKind == 0x11u &&
                material.shaderPath == "Techno\\Media\\Shader\\TDiffG_SelfI CSpecL PC3.Shader.Gbx") {
                specularCube = &bitmap;
            }
            if (bitmap.samplerName == "Specular" &&
                bitmap.fileGenKind && *bitmap.fileGenKind == 0x11u &&
                material.shaderPath ==
                        "Vehicles\\Media\\Shader\\SportCarRearLightsPC2.Shader.Gbx") {
                rearLightSpecularCube = &bitmap;
            }
            if (bitmap.samplerName == "ParaSCube") paraSphere = &bitmap;
            if (bitmap.samplerName == "TransluRGB") transluRgb = &bitmap;
            if (bitmap.samplerName == "Rotate3D" && bitmap.fileGenKind &&
                *bitmap.fileGenKind == 0x17u) {
                rotate3D = &bitmap;
            }
            if (bitmap.samplerName == "Specular" &&
                bitmap.fileGenKind && *bitmap.fileGenKind == 0x0eu) {
                specularLut = &bitmap;
            }
            materialReflectionStrengths_[materialIndex] = std::max(
                    materialReflectionStrengths_[materialIndex],
                    EnvironmentSamplerStrength(bitmap.samplerName));
        }
        if (color != nullptr)
            materialTextureIndices_[materialIndex] = uploadBitmap(
                    *color, true, textureMipSkipCount_,
                    vehicleParticleMaterials[materialIndex]);
        if (normal != nullptr)
            materialNormalTextureIndices_[materialIndex] =
                    uploadBitmap(*normal, false, textureMipSkipCount_);
        if (specular != nullptr)
            materialSpecularTextureIndices_[materialIndex] =
                    uploadBitmap(*specular, false, textureMipSkipCount_);
        if (specularLut != nullptr) {
            materialSpecularTextureIndices_[materialIndex] =
                    uploadGeneratedSpecularLut(*specularLut);
            if (materialSpecularTextureIndices_[materialIndex] >= 0 &&
                specularLut->archivedFlags54 &&
                NativeGeneratedSpecularSamplerSupported(specularLut->fileGenIntegerParameters[0],
                        specularLut->archivedFlags4c, specularLut->archivedFlags50,
                        specularLut->archivedSamplerFlags)) {
                const auto state = NativeWorldSampler(
                        specularLut->archivedSamplerFlags, specularLut->archivedFlags4c,
                        specularLut->archivedFlags50, *specularLut->archivedFlags54,
                        specularLut->archivedMipMapLodBias, specularLut->archivedBitmapMipMapLodBias,
                        specularLut->archivedSamplerBorderColor,
                        NativeWorldMaximumFiltering(systemDisplay.anisotropicFilterQuality));
                float maximum = 1.0f;
                const bool anisotropy = gpu_->GetDevice().Capabilities().samplerAnisotropy;
                if (anisotropy) maximum = gpu_->GetDevice().Capabilities().maxAnisotropy;
                materialGeneratedSpecularSamplers_[materialIndex] = SharedWorldSampler(state,
                        anisotropy, static_cast<float>(anisotropicSampleCount_), maximum);
            }
        }
        if (selfIllum != nullptr)
            materialSelfIllumTextureIndices_[materialIndex] =
                    uploadBitmap(*selfIllum, true, textureMipSkipCount_);
        if (lighting != nullptr)
            materialLightingTextureIndices_[materialIndex] =
                    uploadBitmap(*lighting, false,
                                 (lighting->archivedFlags50 & 1u) != 0u
                                         ? textureMipSkipCount_
                                         : 0u);
        if (fresnel != nullptr) {
            // Water and Bay sample Fresnel with a procedural eye/normal dot, not an
            // authored UV whose V coordinate the vertex shader reverses.
            const bool nativeBayFresnel =
                    NativeBayProgramPairMatches(material.shaderPasses, 31) ||
                    NativeBayProgramPairMatches(material.shaderPasses, 32) ||
                    std::any_of(material.shaderPasses.begin(), material.shaderPasses.end(),
                            [](const sandbox::PhysicsSandboxShaderPass &pass) {
                                // The CSpecL / Trans FCOut programs (modes 41, 42).
                                return pass.pixelProgram.sourcePath ==
                                        "Techno\\Media\\Text\\PHLSL\\DiffG X2 CSpecL FCOut PC3.PHlsl.Txt" ||
                                       pass.pixelProgram.sourcePath ==
                                        "Techno\\Media\\Text\\PHLSL\\DiffG X2 Spec FCOut Trans PC3.PHlsl.Txt";
                            });
            const std::int32_t fresnelIndex = uploadBitmap(
                    *fresnel, false,
                    (fresnel->archivedFlags50 & 1u) != 0u
                            ? textureMipSkipCount_ : 0u, material.water || nativeBayFresnel);
            materialFresnelTextureIndices_[materialIndex] = fresnelIndex;
            if (fresnelIndex >= 0 &&
                static_cast<std::size_t>(fresnelIndex) < textures_.size()) {
                // Live CarSkinMultiSpecPC3 stage 5 binds EnvFresnelPC3 with
                // ClampEdge addressing. Keep the previous mirrored fallback
                // for other generated Fresnel resources until their sampler
                // states are individually recovered.
                const bool vehicleSkinFresnel =
                        fresnel->imageSourcePath.find(
                                "EnvFresnelPC3.dds") != std::string::npos;
                const VkSamplerAddressMode addressMode = vehicleSkinFresnel
                        ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
                vk::SamplerDesc &fresnelSampling =
                        gpu_->Sampling(textures_[static_cast<std::size_t>(fresnelIndex)].name);
                fresnelSampling.addressU = fresnelSampling.addressV = addressMode;
            }
        }
        if (reflection != nullptr && reflection->archivedFlags54) {
            const auto state = NativeWorldSampler(reflection->archivedSamplerFlags,
                    reflection->archivedFlags4c, reflection->archivedFlags50, *reflection->archivedFlags54,
                    reflection->archivedMipMapLodBias, reflection->archivedBitmapMipMapLodBias,
                    reflection->archivedSamplerBorderColor,
                    NativeWorldMaximumFiltering(systemDisplay.anisotropicFilterQuality));
            float maximum = 1.0f;
            const bool anisotropy = gpu_->GetDevice().Capabilities().samplerAnisotropy;
            if (anisotropy) maximum = gpu_->GetDevice().Capabilities().maxAnisotropy;
            materialEnvironmentCubeSamplers_[materialIndex] = SharedWorldSampler(state,
                    anisotropy, static_cast<float>(anisotropicSampleCount_), maximum);
        }
        if (reflection != nullptr) {
            // Recognize the default environment sampler's packed reflection-UV
            // word to bind the active mood cube rather than the Techno placeholder.
            // This is a CPlugBitmapAddress UV field, not a GPU constant load ID.
            // Leave the material index unset so the draw binds environmentTexture_.
            constexpr std::uint32_t DefaultEnvironmentCubeUv = 0x000f8009u;
            if (!reflection->generatedUv ||
                *reflection->generatedUv !=
                        DefaultEnvironmentCubeUv) {
                materialReflectionTextureIndices_[materialIndex] =
                        uploadCubeBitmap(*reflection);
            }
        }
        if (specularCube != nullptr) {
            materialReflectionTextureIndices_[materialIndex] =
                    uploadGeneratedSpecularCube(*specularCube);
            // The draw binds the cube for reflective materials only;
            // TDiffG_SelfI CSpecL names its generated lobe "Specular",
            // which no strength rule matches.
            materialReflectionStrengths_[materialIndex] = std::max(
                    materialReflectionStrengths_[materialIndex], EnvironmentSamplerStrength("SpecularCubeL"));
        }
        if (rearLightSpecularCube != nullptr)
            materialReflectionTextureIndices_[materialIndex] =
                    uploadGeneratedSpecularCube(*rearLightSpecularCube);
        if (paraSphere != nullptr)
            materialParaSphereTextureIndices_[materialIndex] =
                    uploadCubeBitmap(*paraSphere);
        if (cubeInvHemi != nullptr)
            materialCubeInvHemiTextureIndices_[materialIndex] =
                    uploadGeneratedCubeInvHemi(*cubeInvHemi);
        if (normalizationCube != nullptr)
            materialNormalizationCubeTextureIndices_[materialIndex] =
                    uploadGeneratedNormalizationCube(*normalizationCube);
        if (blend2 != nullptr)
            materialBlend2TextureIndices_[materialIndex] =
                    uploadBitmap(*blend2, true, textureMipSkipCount_);
        if (blendMask != nullptr)
            materialBlendMaskTextureIndices_[materialIndex] =
                    uploadBitmap(*blendMask, false, textureMipSkipCount_);
        if (stripe != nullptr)
            materialStripeTextureIndices_[materialIndex] =
                    uploadBitmap(*stripe, false, textureMipSkipCount_);
        if (blend3 != nullptr)
            materialStripeTextureIndices_[materialIndex] =
                    uploadBitmap(*blend3, true, textureMipSkipCount_);
        if (occlusion != nullptr)
            materialOcclusionTextureIndices_[materialIndex] =
                    uploadBitmap(*occlusion, false, textureMipSkipCount_);
        if (preLight != nullptr) {
            materialPreLightTextureIndices_[materialIndex] =
                    uploadBitmap(*preLight, false, 0u);
            materialPreLightUvIndices_[materialIndex] = static_cast<std::int32_t>(
                    preLight->textureCoordinateIndex.value_or(0u));
        }
        if (mask != nullptr)
            materialMaskTextureIndices_[materialIndex] =
                    uploadBitmap(*mask, false, textureMipSkipCount_);
        if (dirt != nullptr)
            materialDirtTextureIndices_[materialIndex] =
                    uploadBitmap(*dirt, true, textureMipSkipCount_);
        if (translucent != nullptr)
            materialTranslucentTextureIndices_[materialIndex] =
                    uploadBitmap(*translucent, true, textureMipSkipCount_);
        if (transluRgb != nullptr)
            materialTranslucentTextureIndices_[materialIndex] =
                    uploadBitmap(*transluRgb, true, textureMipSkipCount_);
        if (skyHorizon != nullptr) {
            // Native SkyDayPC2 retains the packed 128x32 DXT5 resource at
            // mip 1 (64x16), independently of the launcher's global
            // three-mip texture-quality reduction.
            materialSkyHorizonTextureIndices_[materialIndex] = uploadBitmap(
                    *skyHorizon, true,
                    std::min(textureMipSkipCount_, 1u));
        }
        if (skyGradient != nullptr) {
            if (skyGradient->textureCoordinateTransform) {
                materialSkyGradientTransforms_[materialIndex] =
                        *skyGradient->textureCoordinateTransform;
            }
        }
        if (blend2 != nullptr && blendMask != nullptr && stripe != nullptr &&
            fresnel != nullptr) {
            if (lighting != nullptr) {
                materialModes_[materialIndex] = 1;
            } else if (occlusion != nullptr && preLight != nullptr) {
                materialModes_[materialIndex] = 3;
            } else if (preLight != nullptr) {
                materialModes_[materialIndex] = 2;
            }
        }
        if (color != nullptr && color->samplerName == "Advert" &&
            mask != nullptr) {
            materialModes_[materialIndex] = 4;
        }
        const bool exactIceProgram = std::any_of(
                material.shaderPasses.begin(), material.shaderPasses.end(),
                [](const sandbox::PhysicsSandboxShaderPass &pass) {
                    return pass.pixelProgram.sourcePath ==
                                   "Techno\\Media\\Text\\PHLSL\\"
                                   "Diff Fresnel X2 PC3.PHlsl.Txt" ||
                           pass.pixelProgram.sourcePath ==
                                   "Techno\\Media\\Text\\PHLSL\\"
                                   "Diff Fresnel DiffA X2 PC3.PHlsl.Txt";
                });
        if (exactIceProgram && fresnel != nullptr) {
            const auto *iceDiffuse = iceGrass != nullptr ? iceGrass : color;
            if (iceDiffuse != nullptr) {
                materialTextureIndices_[materialIndex] = uploadBitmap(
                        *iceDiffuse, true, textureMipSkipCount_);
                if (iceBorders != nullptr) {
                    materialBlend2TextureIndices_[materialIndex] =
                            uploadBitmap(*iceBorders, true,
                                         textureMipSkipCount_);
                    materialModes_[materialIndex] = 11;
                } else {
                    materialModes_[materialIndex] = 10;
                }
            }
        }
        const bool exactDiffuseBorderProgram = std::any_of(
                material.shaderPasses.begin(), material.shaderPasses.end(),
                [](const sandbox::PhysicsSandboxShaderPass &pass) {
                    return pass.pixelProgram.sourcePath ==
                            "Techno\\Media\\Text\\PHLSL\\"
                            "Diff DiffA X2 PC3.PHlsl.Txt";
                });
        if (exactDiffuseBorderProgram && iceGrass != nullptr &&
            iceBorders != nullptr) {
            materialTextureIndices_[materialIndex] = uploadBitmap(
                    *iceGrass, true, textureMipSkipCount_);
            materialBlend2TextureIndices_[materialIndex] = uploadBitmap(
                    *iceBorders, true, textureMipSkipCount_);
            materialModes_[materialIndex] = 29;
        }
        if (material.shaderPath ==
                "Techno\\Media\\Shader\\VSelfI PC0.Shader.Gbx" ||
                NativeUntexturedVertexColorMaterial(material)) {
            materialModes_[materialIndex] = 12;
        }
        if (((material.shaderPath ==
                      "Techno2\\Media\\Shader\\TSelfI Add PC0.Shader.Gbx" &&
              color != nullptr && color->samplerName == "Glow") ||
             (material.shaderPath ==
                      "Vehicles\\Media\\Shader\\SportCarBrakeDiscPC0.Shader.Gbx" &&
              color != nullptr && color->samplerName == "Diffuse")) &&
            material.shaderApplyField == 0x06000021u &&
            material.shaderApplyField2 == 0x007f007fu &&
            material.shaderTextureOperationConstant == 0x01010101u) {
            materialModes_[materialIndex] = 21;
        }
        if (material.sourcePath ==
                "Stadium\\Media\\Material\\"
                "StadiumStartSignGlow.Material.Gbx") {
            materialModes_[materialIndex] = 59;
        }
        if (color != nullptr &&
            (material.shaderPath ==
                     "Techno\\Media\\Shader\\TAdd.Shader.Gbx" ||
             material.shaderPath ==
                     "Techno\\Media\\Shader\\TAdd ZBias.Shader.Gbx")) {
            materialModes_[materialIndex] = 21;
        }
        if (material.shaderPath ==
                    "Techno2\\Media\\Shader\\VDep Fence PC3.Shader.Gbx" &&
            vdepDiffuse != nullptr && vdepFence != nullptr &&
            vdepFade != nullptr && vdepDiffuse->fileGenKind &&
            *vdepDiffuse->fileGenKind == 5u &&
            vdepDiffuse->fileGenIntegerParameters.size() >= 2u) {
            materialTextureIndices_[materialIndex] = uploadBitmap(
                    *vdepFence, true, textureMipSkipCount_);
            materialBlend2TextureIndices_[materialIndex] = uploadBitmap(
                    *vdepFade, false, textureMipSkipCount_);
            materialModes_[materialIndex] = 22;
            requestedVDepTargetWidth_ = std::max(
                    requestedVDepTargetWidth_, static_cast<int>(
                            vdepDiffuse->fileGenIntegerParameters[0]));
            requestedVDepTargetHeight_ = std::max(
                    requestedVDepTargetHeight_, static_cast<int>(
                            vdepDiffuse->fileGenIntegerParameters[1]));
            vdepCameraFlags_ = vdepDiffuse->cameraRenderFlags.value_or(0u);
            vdepGutterPassCount_ = foreverviewer::NativeVDepGutterPassCount(
                    vdepDiffuse->cameraRenderPostFlags.value_or(0x7800u));
            vdepVisibleFilters_ = vdepDiffuse->cameraRenderVisibleFilters.value_or(
                    std::array<std::uint16_t, 4u>{824u, 0u, 824u, 0u});
        }
        if (shadowSkirt != nullptr) {
            materialTextureIndices_[materialIndex] = uploadBitmap(
                    *shadowSkirt, true, textureMipSkipCount_);
            materialModes_[materialIndex] = 23;
        }
        if (displacementHeight != nullptr && color != nullptr &&
            material.shaderPath ==
                    "Techno\\Media\\Shader\\PDisp PDiff PX2 PC3.Shader.Gbx") {
            materialBlend2TextureIndices_[materialIndex] = uploadBitmap(
                    *displacementHeight, false, textureMipSkipCount_);
            materialModes_[materialIndex] = 24;
        }
        if (displacementHeight != nullptr && displacementBorders != nullptr &&
            color != nullptr && material.shaderPath ==
                    "Techno\\Media\\Shader\\PDisp PDiff TDiffA PX2 PC3.Shader.Gbx") {
            materialBlend2TextureIndices_[materialIndex] = uploadBitmap(
                    *displacementHeight, false, textureMipSkipCount_);
            materialBlendMaskTextureIndices_[materialIndex] = uploadBitmap(
                    *displacementBorders, true, textureMipSkipCount_);
            materialModes_[materialIndex] = 25;
        }
        if (material.shaderPath ==
                    "Vehicles\\Media\\Shader\\SportCarRearLightsPC2.Shader.Gbx" &&
            rearLightSpecularCube != nullptr) {
            materialModes_[materialIndex] = 26;
        }
        const bool exactBayBuildingProgram = std::any_of(
                material.shaderPasses.begin(), material.shaderPasses.end(),
                [](const sandbox::PhysicsSandboxShaderPass &pass) {
                    return pass.pixelProgram.sourcePath ==
                            "Techno\\Media\\Text\\PHLSL\\"
                            "DiffG_SelfI X2 Spec FCOut PC3.PHlsl.Txt";
                });
        if (exactBayBuildingProgram && color != nullptr &&
            selfIllum != nullptr && fresnel != nullptr &&
            reflection != nullptr && specularLut != nullptr) {
            materialModes_[materialIndex] = 31;
        }
        const bool exactBayFlatProgram = std::any_of(
                material.shaderPasses.begin(), material.shaderPasses.end(),
                [](const sandbox::PhysicsSandboxShaderPass &pass) {
                    return pass.pixelProgram.sourcePath ==
                            "Techno\\Media\\Text\\PHLSL\\"
                            "DiffG X2 Spec FCOut Trans FCInSph PC3.PHlsl.Txt";
                });
        if (exactBayFlatProgram && color != nullptr &&
            transluRgb != nullptr && fresnel != nullptr &&
            reflection != nullptr && paraSphere != nullptr &&
            rotate3D != nullptr && specularLut != nullptr) {
            materialModes_[materialIndex] = 32;
        }
        const bool exactOriginalTunnelProgram = std::any_of(
                material.shaderPasses.begin(), material.shaderPasses.end(),
                [](const sandbox::PhysicsSandboxShaderPass &pass) {
                    return pass.pixelProgram.sourcePath ==
                            "Techno\\Media\\Text\\PHLSL\\"
                            "OriginalTunnelPC3.PHlsl.Txt";
                });
        if (exactOriginalTunnelProgram && color != nullptr &&
            lighting != nullptr) {
            if (fakeSpec != nullptr) {
                materialBlend2TextureIndices_[materialIndex] = uploadBitmap(
                        *fakeSpec, true, textureMipSkipCount_);
                materialModes_[materialIndex] = 27;
                const bool nativeTunnelVertex = std::any_of(
                        material.shaderPasses.begin(), material.shaderPasses.end(),
                        [](const auto &pass) {
                            return pass.vertexProgram.sourcePath ==
                                    "Techno\\Media\\Text\\VHLSL\\OriginalTunnelPC3.VHlsl.Txt";
                        });
                // Cubic/projective generators and runtime UV functions need
                // their own proven transport. Retain the existing fallback.
                materialNativeTunnelReflection_[materialIndex] = nativeTunnelVertex &&
                        fakeSpec->generatedUv && NativeShaderUvGenerateMode(*fakeSpec->generatedUv) == 9u &&
                        (fakeSpec->archivedFlags4c & 0x80000u) == 0u &&
                        !fakeSpec->textureCoordinateMatrix && material.shaderUvFunctions.empty();
                materialTunnelReflectionXy_[materialIndex] = fakeSpec->textureCoordinateTransform;
            } else {
                materialModes_[materialIndex] = 28;
            }
        }
        if (material.shaderPath ==
                    "Techno\\Media\\Shader\\TDiffG PX2 CSpecL PC3.Shader.Gbx" &&
            specularCube != nullptr) {
            materialModes_[materialIndex] = 13;
        }
        if (material.shaderPath ==
                    "Techno\\Media\\Shader\\TDiffG PX2 CSpecL Trans PC3.Shader.Gbx" &&
            specularCube != nullptr) {
            materialModes_[materialIndex] = 15;
        }
        if (material.shaderPath ==
                    "Techno\\Media\\Shader\\TDiffG_SelfI CSpecL PC3.Shader.Gbx" &&
            specularCube != nullptr && selfIllum != nullptr) {
            materialModes_[materialIndex] = 13;
            materialSelfIllumCSpecL_[materialIndex] = true;
        }
        if (material.shaderPath ==
                    "Techno\\Media\\Shader\\TDiffG PX2 CSpecL_Pixel PC3.Shader.Gbx" &&
            specularLut != nullptr) {
            materialModes_[materialIndex] = 14;
        }
        if (material.shaderPath ==
                    "Techno\\Media\\Shader\\TDiffG PX2 CSpecL_Pixel TurboRoulette PC3.Shader.Gbx" &&
            color != nullptr && turboMask != nullptr &&
            specularLut != nullptr) {
            materialBlend2TextureIndices_[materialIndex] = uploadBitmap(
                    *turboMask, true, textureMipSkipCount_);
            materialModes_[materialIndex] = 34;
        }
        if (IsWorldSpecularMaterialShader(material.shaderPath)) {
            materialModes_[materialIndex] = 5;
        }
        if (material.shaderPath ==
                "Techno2\\Media\\Shader\\TDiff_Spec_Nrm TOcc CSpecSoft TurboRoulette PC3.Shader.Gbx") {
            materialModes_[materialIndex] = 36;
        }
        if (material.shaderPath ==
                "Techno2\\Media\\Shader\\Tween TDiff_Spec CSpecSoft PC3.Shader.Gbx") {
            materialModes_[materialIndex] = 37;
        }
        if (material.shaderPath ==
                    "Alpine\\Media\\Shader\\AlpineSignsSelfIllumPC0.Shader.Gbx" &&
            selfIllum != nullptr && alpineSignsAnim != nullptr) {
            materialBlend2TextureIndices_[materialIndex] = uploadBitmap(
                    *alpineSignsAnim, true, textureMipSkipCount_);
            materialModes_[materialIndex] = 35;
        }
        if (material.shaderPath ==
                    "Island\\Media\\Shader\\IslandLightSignsPC0.Shader.Gbx" &&
            selfIllum != nullptr && alpineSignsAnim != nullptr) {
            materialBlend2TextureIndices_[materialIndex] = uploadBitmap(
                    *alpineSignsAnim, true, textureMipSkipCount_);
            materialModes_[materialIndex] = 56;
        }
        if (color != nullptr && tunnelEnvmap != nullptr &&
            color->samplerName == "Diffuse" &&
            color->archivedTextureOperation == 17u &&
            tunnelEnvmap->archivedTextureOperation == 2u &&
            material.shaderPath ==
                    "Alpine\\Media\\Shader\\AlpineTunnelGlowVolumePC2."
                    "Shader.Gbx") {
            materialBlend2TextureIndices_[materialIndex] = uploadBitmap(
                    *tunnelEnvmap, true, textureMipSkipCount_);
            materialModes_[materialIndex] = 57;
        }
        if (color != nullptr && color->samplerName == "Diffuse" &&
            color->textureCoordinateIndex.value_or(0u) == 1u &&
            material.shaderPath ==
                    "Rally\\Media\\Shader\\RallyTunnelGlowVolumePC2."
                    "Shader.Gbx") {
            materialModes_[materialIndex] = 58;
        }
        if (material.shaderPath ==
                "Techno\\Media\\Shader\\TDiff PX2 PC3.Shader.Gbx") {
            materialModes_[materialIndex] = 16;
        }
        const bool authoredPreLightMaterial = material.shaderPath ==
                "Techno\\Media\\Shader\\PreLight PC3.Shader.Gbx";
        const bool authoredPreLightAnimation = material.shaderPath ==
                "Techno\\Media\\Shader\\PreLightAnim PC3.Shader.Gbx";
        bool authoredCloudMaterial = false;
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
        authoredCloudMaterial = AuthoredTSelfI::Supports(material);
#endif
        if (authoredPreLightMaterial) materialModes_[materialIndex] = 39;
        if (authoredPreLightMaterial || authoredPreLightAnimation || authoredCloudMaterial) {
            const auto index = materialTextureIndices_[materialIndex];
            if (color != nullptr && color->samplerName == "Diffuse" && index >= 0 &&
                    !textures_[static_cast<std::size_t>(index)].cube) {
                const VkFormat format =
                        gpu_->ImageOf(textures_[static_cast<std::size_t>(index)].name).Desc().format;
                if (format == VK_FORMAT_BC1_RGBA_UNORM_BLOCK || format == VK_FORMAT_BC2_UNORM_BLOCK ||
                        format == VK_FORMAT_BC3_UNORM_BLOCK) {
                    // DDS_ImportFromBuffer (008793c0) calls DDS_InvertY before
                    // GPU upload. Keep the legacy resource for other passes;
                    // authored main-camera programs consume unmodified UVs.
                    materialNativeDiffuseTextureIndices_[materialIndex] =
                            uploadBitmapResource(*color, true, textureMipSkipCount_, true);
                }
            }
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
            if (materialNativeDiffuseTextureIndices_[materialIndex] >= 0 &&
                    AuthoredPreLight::Supports(material)) {
                loadAuthoredCommon();
                const auto &pass = material.shaderPasses.front();
                const auto key = std::to_string(pass.vertexProgram.source.size()) + ":" +
                        pass.vertexProgram.source + pass.pixelProgram.source;
                const auto [cached, inserted] = authoredPreLightCache.try_emplace(key);
                if (inserted) {
                    std::string diagnostic;
                    cached->second = AuthoredPreLight::Create(*gpu_, material,
                            authoredCommon[0], authoredCommon[1], &diagnostic);
                    if (!cached->second)
                        std::fprintf(stderr, "Authored PreLight fallback: %s\n", diagnostic.c_str());
                }
                // The collector already emits a classic ordered draw for
                // authored passes. Batching is not a shader specialization.
                materialAuthoredPreLight_[materialIndex] = cached->second;
            }
            if (authoredCloudMaterial && materialCloudUvCaches_[materialIndex].Value() &&
                    materialNativeDiffuseTextureIndices_[materialIndex] >= 0 && nativeCloudTexture_ != 0u &&
                    !NativeWorldSkipsPlainSampler(material.shaderPasses.size(), cloudFileGenKind_) &&
                    moodCloudBitmap && moodCloudBitmap->archivedFlags54 && material.bitmaps[0].archivedFlags54 &&
                    (material.bitmaps[0].archivedSamplerFlags & 0x80u) == 0u &&
                    (material.bitmaps[1].archivedSamplerFlags & 0x80u) == 0u) {
                loadAuthoredCommon();
                const auto &pass = material.shaderPasses.front();
                const auto key = std::to_string(pass.vertexProgram.source.size()) + ":" +
                        pass.vertexProgram.source + pass.pixelProgram.source;
                const auto [cached, inserted] = authoredTSelfICache.try_emplace(key);
                if (inserted) {
                    std::string diagnostic;
                    cached->second = AuthoredTSelfI::Create(*gpu_, material, authoredCommon[0], authoredCommon[1], &diagnostic);
                    if (!cached->second)
                        std::fprintf(stderr, "Authored TSelfI fallback: %s\n", diagnostic.c_str());
                }
                materialAuthoredTSelfI_[materialIndex] = cached->second;
                if (cached->second) {
                    float maximumAnisotropy = 1.0f;
                    const bool anisotropySupported = gpu_->GetDevice().Capabilities().samplerAnisotropy;
                    if (anisotropySupported) maximumAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
                    auto &samplers = materialAuthoredTSelfISamplers_[materialIndex];
                    for (std::size_t slot = 0; slot < samplers.size(); ++slot) {
                        const auto &bitmap = material.bitmaps[slot];
                        // Stage/address flags stay with the material, while
                        // automatic filtering/addressing use the mood replacement.
                        const auto state = NativeWorldSampler(bitmap.archivedSamplerFlags,
                                slot == 0 ? bitmap.archivedFlags4c : moodCloudBitmap->archivedFlags4c,
                                slot == 0 ? bitmap.archivedFlags50 : moodCloudBitmap->archivedFlags50,
                                slot == 0 ? *bitmap.archivedFlags54 : *moodCloudBitmap->archivedFlags54,
                                bitmap.archivedMipMapLodBias,
                                slot == 0 ? bitmap.archivedBitmapMipMapLodBias : moodCloudBitmap->archivedBitmapMipMapLodBias,
                                bitmap.archivedSamplerBorderColor,
                                NativeWorldMaximumFiltering(systemDisplay.anisotropicFilterQuality));
                        samplers[slot] = SharedWorldSampler(state, anisotropySupported,
                                static_cast<float>(anisotropicSampleCount_), maximumAnisotropy);
                    }
                }
            }
            if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
                std::fprintf(stderr, "authored-prelight-material material=%zu supported=%d ready=%d passes=%zu\n",
                        materialIndex, AuthoredPreLight::Supports(material),
                        materialAuthoredPreLight_[materialIndex] != nullptr, material.shaderPasses.size());
            if (materialNativeDiffuseTextureIndices_[materialIndex] >= 0 &&
                    (!authoredCloudMaterial || materialAuthoredTSelfI_[materialIndex])) {
                materialAuthoredWorld_[materialIndex] = retainedBasePass(material);
                if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
                    std::fprintf(stderr, "authored-world-material material=%zu ready=%d path=%s\n",
                            materialIndex, materialAuthoredWorld_[materialIndex] != nullptr,
                            material.sourcePath.c_str());
            }
#endif
        }
        if (color != nullptr && material.shaderPath ==
                    "Clouds\\Media\\Shader\\CloudsPC2.Shader.Gbx") {
            materialModes_[materialIndex] = 60;
        }
        if (color != nullptr &&
            material.sourcePath.find("BayShopsSigns") != std::string::npos &&
            material.shaderPath ==
                    "Techno\\Media\\Shader\\PreLightAnim PC3.Shader.Gbx") {
            materialModes_[materialIndex] = 54;
        }
        if (color != nullptr && material.shaderPath ==
                    "Techno\\Media\\Shader\\TDiff TSelfI PX2 PC3.Shader.Gbx") {
            materialModes_[materialIndex] = 46;
        }
        if (color != nullptr && material.shaderPath ==
                    "Techno\\Media\\Shader\\TSelfI PX2 PC3.Shader.Gbx") {
            materialModes_[materialIndex] = 47;
        }
        if (color != nullptr && color->generatedUv == 0x000f9004u &&
            material.shaderPath ==
                    "Techno\\Media\\Shader\\PDiff PX2 PC3.Shader.Gbx") {
            materialModes_[materialIndex] = 48;
        }
        if (color != nullptr && normal != nullptr && specular != nullptr &&
            occlusion != nullptr && preLight != nullptr &&
            fresnel != nullptr && reflection != nullptr &&
            material.shaderPath ==
                    "Techno2\\Media\\Shader\\TDiff_Occ TSpec_Nrm "
                    "CSpecSoft PC3.Shader.Gbx") {
            materialModes_[materialIndex] = 52;
        }
        if (color != nullptr && normal != nullptr && specular != nullptr &&
            lighting != nullptr && preLight != nullptr &&
            fresnel != nullptr && reflection != nullptr &&
            IsWorldSeparateSpecularRgbMaterialShader(material.shaderPath)) {
            materialModes_[materialIndex] = 61;
        }
        if (color != nullptr && color->generatedUv == 0x000f9004u &&
            normal != nullptr && specular != nullptr && preLight != nullptr &&
            fresnel != nullptr && reflection != nullptr &&
            material.shaderPath ==
                    "Techno2\\Media\\Shader\\PDiff_Spec_Nrm CSpecSoft "
                    "PC3.Shader.Gbx") {
            materialModes_[materialIndex] = 53;
        }
        if (specular != nullptr && fresnel != nullptr &&
            reflection != nullptr &&
            (material.shaderPath ==
                    "Island\\Media\\Shader\\IslandWindowsMipPC3.Shader.Gbx" ||
             // The night mood's shader runs the same IslandWindows programs.
             material.shaderPath ==
                    "Island\\Media\\Shader\\IslandWindowsMipNightPC3.Shader.Gbx")) {
            materialModes_[materialIndex] = 55;
        }
        if (color != nullptr && color->generatedUv == 0x000f9004u &&
            normal != nullptr && specular != nullptr && preLight != nullptr &&
            occlusion == nullptr && lighting == nullptr &&
            fresnel != nullptr && reflection != nullptr &&
            IsWorldProjectedRgbMaterialShader(material.shaderPath)) {
            materialModes_[materialIndex] = 62;
        }
        if (color != nullptr && blend2 != nullptr && blendMask != nullptr &&
            preLight != nullptr &&
            color->generatedUv == 0x000f9004u &&
            blend2->generatedUv == 0x000f9004u &&
            blendMask->generatedUv == 0x000f9004u &&
            ((occlusion != nullptr && material.shaderPath ==
                    "Techno2\\Media\\Shader\\SoilGen21 PC3.Shader.Gbx") ||
             // The NoOcc shader runs the same programs without an Occlusion
             // bitmap (TerrainModifier grass).
             material.shaderPath ==
                    "Techno2\\Media\\Shader\\SoilGen21NoOcc PC3.Shader.Gbx")) {
            materialModes_[materialIndex] = 49;
        }
        if (soil != nullptr && occlusion != nullptr && preLight != nullptr &&
            material.shaderPath ==
                    "Techno2\\Media\\Shader\\SoilFix PC3.Shader.Gbx") {
            materialTextureIndices_[materialIndex] = uploadBitmap(
                    *soil, true, textureMipSkipCount_);
            materialModes_[materialIndex] = 50;
        }
        if (color != nullptr && blend2 != nullptr && blendMask != nullptr &&
            soilFix != nullptr && occlusion != nullptr &&
            preLight != nullptr && color->generatedUv == 0x000f9004u &&
            blend2->generatedUv == 0x000f9004u &&
            blendMask->generatedUv == 0x000f9004u &&
            material.shaderPath ==
                    "Techno2\\Media\\Shader\\SoilFixToGen21 PC3.Shader.Gbx") {
            materialStripeTextureIndices_[materialIndex] = uploadBitmap(
                    *soilFix, true, textureMipSkipCount_);
            materialModes_[materialIndex] = 51;
        }
        if (material.shaderPath ==
                    "Island\\Media\\Shader\\IslandBeachFoamPC3.Shader.Gbx" &&
            foam1 != nullptr && foam2 != nullptr && foam3 != nullptr &&
            foamClouds != nullptr &&
            foam1->archivedTextureOperation == 0u &&
            foam3->archivedTextureOperation == 3u &&
            foam2->archivedTextureOperation == 1u &&
            foamClouds->archivedTextureOperation == 2u) {
            const auto vertexColor = std::find_if(
                    material.bitmaps.begin(), material.bitmaps.end(),
                    [](const auto &bitmap) {
                        return bitmap.samplerName == "VertexColor";
                    });
            if (vertexColor != material.bitmaps.end() &&
                vertexColor->archivedTextureOperation == 0x801u) {
                materialTextureIndices_[materialIndex] = uploadBitmap(
                        *foam1, true, textureMipSkipCount_);
                materialBlend2TextureIndices_[materialIndex] = uploadBitmap(
                        *foam3, true, textureMipSkipCount_);
                materialBlendMaskTextureIndices_[materialIndex] = uploadBitmap(
                        *foam2, true, textureMipSkipCount_);
                materialStripeTextureIndices_[materialIndex] = uploadBitmap(
                        *foamClouds, true, textureMipSkipCount_);
                materialModes_[materialIndex] = 40;
            }
        }
        const bool exactYachtAlphaProgram = std::any_of(
                material.shaderPasses.begin(), material.shaderPasses.end(),
                [](const sandbox::PhysicsSandboxShaderPass &pass) {
                    return pass.pixelProgram.sourcePath ==
                            "Techno\\Media\\Text\\PHLSL\\"
                            "DiffG X2 Spec FCOut Trans PC3.PHlsl.Txt";
                });
        if (exactYachtAlphaProgram && color != nullptr &&
            reflection != nullptr && specular != nullptr &&
            fresnel != nullptr) {
            materialParaSphereTextureIndices_[materialIndex] = uploadBitmap(
                    *specular, false, textureMipSkipCount_);
            materialModes_[materialIndex] = 41;
        }
        const bool exactYachtProgram = std::any_of(
                material.shaderPasses.begin(), material.shaderPasses.end(),
                [](const sandbox::PhysicsSandboxShaderPass &pass) {
                    return pass.pixelProgram.sourcePath ==
                            "Techno\\Media\\Text\\PHLSL\\"
                            "DiffG X2 CSpecL FCOut PC3.PHlsl.Txt";
                });
        if (exactYachtProgram && color != nullptr &&
            reflection != nullptr && specular != nullptr &&
            fresnel != nullptr) {
            materialModes_[materialIndex] = 42;
        }
        if ((material.shaderPath ==
                     "Island\\Media\\Shader\\IslandSkyPC1.Shader.Gbx" ||
             material.shaderPath ==
                     "Techno\\Media\\Shader\\SkyPC0.Shader.Gbx") &&
            foamClouds != nullptr && panorama != nullptr &&
            foamClouds->archivedTextureOperation == 0u &&
            panorama->archivedTextureOperation == 4u) {
            materialTextureIndices_[materialIndex] = uploadBitmap(
                    *foamClouds, true, textureMipSkipCount_);
            materialBlend2TextureIndices_[materialIndex] = uploadBitmap(
                    *panorama, true, textureMipSkipCount_);
            if (foamClouds->textureCoordinateTransform) {
                materialSkyCloudTransforms_[materialIndex] =
                        *foamClouds->textureCoordinateTransform;
            }
            materialModes_[materialIndex] = 43;
            hasNativeSkyMaterial_ = true;
            for (const auto &function : material.shaderUvFunctions) {
                const auto action = NativeShaderUvSelectType4(
                        function.hasLayerBinding, function.layerName, "Clouds",
                        function.decoded, function.signalFlags, function.inputId);
                if (action == NativeShaderUvSelectionAction::Ignore) continue;
                materialSkyCloudFunctions_[materialIndex].reset();
                if (action == NativeShaderUvSelectionAction::Invalidate) continue;
                materialSkyCloudFunctions_[materialIndex] = NativeShaderUvType4Parameters{
                        function.base, function.velocity, function.scale,
                        function.period, function.signalFlags};
            }
        }
        if (material.shaderPath ==
                    "Island\\Media\\Shader\\IslandTrafficLightPC1.Shader.Gbx" &&
            trafficDiffuse != nullptr && foamClouds != nullptr &&
            glow != nullptr &&
            trafficDiffuse->archivedTextureOperation == 1u &&
            foamClouds->archivedTextureOperation == 2u &&
            glow->archivedTextureOperation == 3u) {
            materialTextureIndices_[materialIndex] = uploadBitmap(
                    *trafficDiffuse, true, textureMipSkipCount_);
            materialBlendMaskTextureIndices_[materialIndex] = uploadBitmap(
                    *glow, true, textureMipSkipCount_);
            materialModes_[materialIndex] = 44;
        }
        if (material.shaderPath ==
                    "Speed\\Media\\Shader\\SpeedAnimatedTrafficLight.Shader.Gbx" &&
            trafficDiffuse != nullptr && envmap != nullptr && glow != nullptr &&
            trafficDiffuse->archivedTextureOperation == 1u &&
            envmap->archivedTextureOperation == 2u &&
            glow->archivedTextureOperation == 3u) {
            materialTextureIndices_[materialIndex] = uploadBitmap(
                    *trafficDiffuse, true, textureMipSkipCount_);
            materialBlend2TextureIndices_[materialIndex] = uploadBitmap(
                    *envmap, true, textureMipSkipCount_);
            materialBlendMaskTextureIndices_[materialIndex] = uploadBitmap(
                    *glow, true, textureMipSkipCount_);
            materialModes_[materialIndex] = 45;
        }
        if (material.shaderPath ==
                "Techno\\Media\\Shader\\TDiff PX2 Trans NormY PC3.Shader.Gbx") {
            materialModes_[materialIndex] = 38;
        }
        if (NativeIndexedWorldOutputAlphaShader(material.shaderPath) &&
            material.shaderPath != "Techno\\Media\\Shader\\TDiffG PX2 CSpecL Trans PC3.Shader.Gbx") {
            materialModes_[materialIndex] = 17;
        }
        if (material.shaderPath ==
                "Techno\\Media\\Shader\\PDiff PDiff PA PX2 PC3.Shader.Gbx") {
            materialModes_[materialIndex] = 18;
        }
        if (material.shaderPath ==
                "Techno\\Media\\Shader\\PDiff PDiff PA TDiffA PX2 PC3.Shader.Gbx") {
            materialModes_[materialIndex] = 19;
        }
        if (material.shaderPath ==
                    "Techno\\Media\\Shader\\SeaTransPC3.Shader.Gbx" &&
            waterReflect != nullptr && waterRefract != nullptr &&
            normal != nullptr && fresnel != nullptr) {
            materialModes_[materialIndex] = 20;
            const auto setWaterSize = [&](const auto *bitmap) {
                if (bitmap->fileGenKind && *bitmap->fileGenKind == 5u &&
                    bitmap->fileGenIntegerParameters.size() >= 2u) {
                    requestedWaterTargetWidth_ = std::max(
                            requestedWaterTargetWidth_,
                            static_cast<int>(
                                    bitmap->fileGenIntegerParameters[0]));
                    requestedWaterTargetHeight_ = std::max(
                            requestedWaterTargetHeight_,
                            static_cast<int>(
                                    bitmap->fileGenIntegerParameters[1]));
                }
            };
            setWaterSize(waterReflect);
            setWaterSize(waterRefract);
        }
        if (material.shaderPath ==
                    "Techno\\Media\\Shader\\SeaTransMultiY_PC3.Shader.Gbx" &&
            waterReflect != nullptr && waterRefract != nullptr &&
            normal != nullptr && fresnel != nullptr) {
            materialModes_[materialIndex] = 30;
            const auto setWaterSize = [&](const auto *bitmap) {
                if (bitmap->fileGenKind && *bitmap->fileGenKind == 5u &&
                    bitmap->fileGenIntegerParameters.size() >= 2u) {
                    requestedWaterTargetWidth_ = std::max(
                            requestedWaterTargetWidth_,
                            static_cast<int>(
                                    bitmap->fileGenIntegerParameters[0]));
                    requestedWaterTargetHeight_ = std::max(
                            requestedWaterTargetHeight_,
                            static_cast<int>(
                                    bitmap->fileGenIntegerParameters[1]));
                }
            };
            setWaterSize(waterReflect);
            setWaterSize(waterRefract);
        }
        if (material.shaderPath ==
                    "Rally\\Media\\Shader\\RallyWarpLakePC3.Shader.Gbx" &&
            lakeRenderEnvironment != nullptr) {
            materialModes_[materialIndex] = 33;
            if (lakeRenderEnvironment->fileGenKind &&
                *lakeRenderEnvironment->fileGenKind == 5u &&
                lakeRenderEnvironment->fileGenIntegerParameters.size() >= 2u) {
                requestedWaterTargetWidth_ = std::max(
                        requestedWaterTargetWidth_,
                        static_cast<int>(lakeRenderEnvironment
                                                 ->fileGenIntegerParameters[0]));
                requestedWaterTargetHeight_ = std::max(
                        requestedWaterTargetHeight_,
                        static_cast<int>(lakeRenderEnvironment
                                                 ->fileGenIntegerParameters[1]));
            }
        }
        if (IsVehicleDetailsMaterialShader(material.shaderPath)) {
            materialModes_[materialIndex] = 6;
        } else if (material.shaderPath ==
                "Vehicles\\Media\\Shader\\SportCarSkinPC3.Shader.Gbx") {
            materialModes_[materialIndex] = 7;
            // NewApplyGeomSkin replaces the Skin material's Diffuse bitmap
            // for every environment, not only Stadium's named material.
            materialUsesVehicleSkin_[materialIndex] = true;
        } else if (material.shaderPath ==
                "Vehicles\\Media\\Shader\\SportCarGlassPC3.Shader.Gbx") {
            materialModes_[materialIndex] = 8;
        } else if (skyGradient != nullptr && skyHorizon != nullptr &&
                   skyColorTexture_ != 0u &&
                   materialSkyHorizonTextureIndices_[materialIndex] >= 0 &&
                   material.shaderPath ==
                           "Sky\\Media\\Shader\\SkyDayPC2.Shader.Gbx") {
            // CMotionWeather replaces GradientV with the active mood's
            // SkyColor image before the native sky corpus is rendered.
            materialModes_[materialIndex] = 9;
            hasNativeSkyMaterial_ = true;
            // The captured GradientV and HorizonClouds descriptors both use
            // D3D clamp/clamp. UploadBitmap otherwise retains the world
            // texture default (wrap), which changes samples on the authored
            // zero TEXCOORD1 channel and at the dome's vertical endpoints.
            gpu_->Sampling(skyColorTexture_).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            gpu_->Sampling(skyColorTexture_).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            const std::int32_t horizonIndex =
                    materialSkyHorizonTextureIndices_[materialIndex];
            gpu_->Sampling(textures_[static_cast<std::size_t>(
                                  horizonIndex)].name).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            gpu_->Sampling(textures_[static_cast<std::size_t>(
                                  horizonIndex)].name).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            if (RenderDiagnostics::Get().diagnostics) {
                const auto &transform =
                        materialSkyGradientTransforms_[materialIndex];
                std::fprintf(stderr,
                             "native sky material index=%zu transform="
                             "%g,%g,%g,%g,%g,%g\n",
                             materialIndex, transform[0], transform[1],
                             transform[2], transform[3], transform[4],
                             transform[5]);
            }
        }
        const auto effectiveApply = NativeWorldEffectiveShaderApplyField(
                material.shaderApplyField, outputAlphaEligibility,
                outputAlphaBitmap != nullptr ? outputAlphaBitmap->archivedFlags54
                                             : std::nullopt);
        materialEffectiveShaderApplyFields_[materialIndex] = effectiveApply;
        if (CACHED_GETENV("FOREVERVIEWER_TRACE_OPACITY_NORMALIZATION") != nullptr) {
            std::fprintf(stderr,
                    "native-opacity-material material=%zu raw=%08x effective=%08x "
                    "known=%d eligible=%d flags54=%08x flags54-known=%d bitmap=%s\n",
                    materialIndex, material.shaderApplyField,
                    effectiveApply.value_or(material.shaderApplyField),
                    effectiveApply.has_value(), outputAlphaEligibility
                            ? (*outputAlphaEligibility ? 1 : 0) : -1,
                    outputAlphaBitmap != nullptr
                            ? outputAlphaBitmap->archivedFlags54.value_or(0u) : 0u,
                    outputAlphaBitmap != nullptr && outputAlphaBitmap->archivedFlags54.has_value(),
                    outputAlphaBitmap != nullptr ? outputAlphaBitmap->sourcePath.c_str() : "");
        }
        // Normalize only after replacement images and their selected mips have
        // been resolved. The raw scene field remains the authored archive value.
        const auto effectiveRequirements = NativeWorldPreparedShaderRequirements(
                material, outputAlphaEligibility);
        materialPreparedShaderRequirements_[materialIndex] = effectiveRequirements;
        // Undirty applies the same requirement/pass rule to sky and world shaders.
        materialDoubleSided_[materialIndex] = NativeWorldDisablesFaceCulling(
                effectiveRequirements.value_or(material.shaderRequirementFlags),
                material.shaderPasses.empty()
                        ? 0u : material.shaderPasses.front().renderState);
        auto shadowShader = NativeShadowShaderForMaterial(
                material, effectiveRequirements, outputAlphaEligibility);
        if (shadowShader.kind == NativeShadowShaderKind::Alpha && shadowBitmap) {
            // The forced shader samples source slot zero with unchanged UV0.
            // DDS_ImportFromBuffer owns compressed-row inversion, including
            // the partial mip tails that a vertex-side V flip cannot match.
            shadowTextureIndex = uploadBitmapResource(
                    *shadowBitmap, false, textureMipSkipCount_, true);
        }
        if (shadowShader.kind == NativeShadowShaderKind::Alpha &&
            (!effectiveApply || shadowTextureIndex < 0 || !shadowBitmap ||
             textures_[static_cast<std::size_t>(shadowTextureIndex)].cube ||
             !shadowBitmap->archivedFlags54 || (shadowBitmap->archivedSamplerFlags & 0x80u) != 0u)) {
            // Unresolved resources and per-tree LOD producers remain unknown.
            shadowShader = {};
        }
        materialShadowShaders_[materialIndex] = shadowShader;
        materialShadowTextureIndices_[materialIndex] = shadowTextureIndex;
        const auto classicBindings = NativeWorldClassicSamplerBindings(materialModes_[materialIndex]);
        for (std::size_t slot = 0u; slot < classicBindings.size(); ++slot) {
            if (classicBindings[slot].samplerName.empty()) continue;
            const auto bitmap = std::find_if(material.bitmaps.begin(), material.bitmaps.end(),
                    [&](const auto &value) { return value.samplerName == classicBindings[slot].samplerName; });
            if (bitmap == material.bitmaps.end() || !bitmap->archivedFlags54 ||
                (bitmap->archivedSamplerFlags & 0x80u) != 0u) continue;
            // Keep shared texture defaults intact; tree-dependent LOD remains
            // on the existing path until its per-draw producer is available.
            const auto state = NativeWorldSampler(bitmap->archivedSamplerFlags,
                    bitmap->archivedFlags4c, bitmap->archivedFlags50, *bitmap->archivedFlags54,
                    bitmap->archivedMipMapLodBias, bitmap->archivedBitmapMipMapLodBias,
                    bitmap->archivedSamplerBorderColor,
                    NativeWorldMaximumFiltering(systemDisplay.anisotropicFilterQuality));
            float maximumAnisotropy = 1.0f;
            const bool anisotropySupported = gpu_->GetDevice().Capabilities().samplerAnisotropy;
            if (anisotropySupported) maximumAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
            auto &sampler = materialClassicSamplers_[materialIndex][slot];
            sampler = SharedWorldSampler(state, anisotropySupported,
                    static_cast<float>(anisotropicSampleCount_), maximumAnisotropy);
        }
        const auto surfaceBindings = NativeWorldSurfaceSamplerBindings(materialModes_[materialIndex]);
        for (std::size_t slot = 0; slot < surfaceBindings.size(); ++slot) {
            const auto &binding = surfaceBindings[slot];
            if (binding.samplerName.empty()) continue;
            const auto bitmap = std::find_if(material.bitmaps.begin(), material.bitmaps.end(),
                    [&](const auto &value) { return value.samplerName == binding.samplerName; });
            if (bitmap == material.bitmaps.end() || !bitmap->archivedFlags54 ||
                (bitmap->archivedSamplerFlags & 0x80u) != 0u) continue;
            const auto state = NativeWorldSampler(bitmap->archivedSamplerFlags,
                    bitmap->archivedFlags4c, bitmap->archivedFlags50, *bitmap->archivedFlags54,
                    bitmap->archivedMipMapLodBias, bitmap->archivedBitmapMipMapLodBias,
                    bitmap->archivedSamplerBorderColor,
                    NativeWorldMaximumFiltering(systemDisplay.anisotropicFilterQuality));
            float maximum = 1;
            const bool anisotropy = gpu_->GetDevice().Capabilities().samplerAnisotropy;
            if (anisotropy) maximum = gpu_->GetDevice().Capabilities().maxAnisotropy;
            const vk::SamplerDesc sampler = SharedWorldSampler(state, anisotropy,
                    static_cast<float>(anisotropicSampleCount_), maximum);
            materialSurfaceSamplers_[materialIndex][slot] = sampler;
            if (CACHED_GETENV("FOREVERVIEWER_TRACE_SURFACE_SAMPLERS") != nullptr) {
                std::fprintf(stderr, "surface-sampler material=%zu mode=%d unit=%u name=%s "
                        "filter=%u mip=%u aniso=%g bias=%g minlod=%g vkfilter=%d,%d mipmap=%d wrap=%d,%d\n",
                        materialIndex, materialModes_[materialIndex], binding.textureUnit,
                        bitmap->samplerName.c_str(), state.filtering, state.mipFiltering,
                        sampler.anisotropy, sampler.lodBias, sampler.minLod, sampler.minFilter, sampler.magFilter,
                        sampler.mipmaps ? sampler.mipmap : -1, sampler.addressU, sampler.addressV);
            }
        }
        const auto waterBindings = NativeWorldWaterSamplerBindings(materialModes_[materialIndex]);
        for (std::size_t slot = 0u; slot < waterBindings.size(); ++slot) {
            if (waterBindings[slot].samplerName.empty()) continue;
            const auto bitmap = std::find_if(material.bitmaps.begin(), material.bitmaps.end(),
                    [&](const auto &value) { return value.samplerName == waterBindings[slot].samplerName; });
            if (bitmap == material.bitmaps.end() || !bitmap->archivedFlags54 ||
                (bitmap->archivedSamplerFlags & 0x80u) != 0u) continue;
            const auto state = NativeWorldSampler(bitmap->archivedSamplerFlags,
                    bitmap->archivedFlags4c, bitmap->archivedFlags50, *bitmap->archivedFlags54,
                    bitmap->archivedMipMapLodBias, bitmap->archivedBitmapMipMapLodBias,
                    bitmap->archivedSamplerBorderColor,
                    NativeWorldMaximumFiltering(systemDisplay.anisotropicFilterQuality));
            float maximumAnisotropy = 1.0f;
            const bool anisotropySupported = gpu_->GetDevice().Capabilities().samplerAnisotropy;
            if (anisotropySupported) maximumAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
            auto &sampler = materialWaterSamplers_[materialIndex][slot];
            sampler = SharedWorldSampler(state, anisotropySupported,
                    static_cast<float>(anisotropicSampleCount_), maximumAnisotropy);
        }
        if (shadowShader.kind == NativeShadowShaderKind::Alpha) {
            const auto samplerState = NativeWorldSampler(
                    shadowBitmap->archivedSamplerFlags, shadowBitmap->archivedFlags4c,
                    shadowBitmap->archivedFlags50, *shadowBitmap->archivedFlags54,
                    shadowBitmap->archivedMipMapLodBias, shadowBitmap->archivedBitmapMipMapLodBias,
                    shadowBitmap->archivedSamplerBorderColor,
                    NativeWorldMaximumFiltering(systemDisplay.anisotropicFilterQuality));
            float maximumAnisotropy = 1.0f;
            const bool anisotropySupported = gpu_->GetDevice().Capabilities().samplerAnisotropy;
            if (anisotropySupported) maximumAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
            materialShadowSamplers_[materialIndex] = SharedWorldSampler(samplerState,
                    anisotropySupported, static_cast<float>(anisotropicSampleCount_), maximumAnisotropy);
        }
        // FogRender binds the output-alpha bitmap with the replacement
        // shader's bitmap-default sampler, not the original diffuse sampler.
        if ((effectiveRequirements.value_or(material.shaderRequirementFlags) & 0x80u) != 0u &&
                outputAlphaBitmap && outputAlphaBitmap->archivedFlags54) {
            const auto index = uploadBitmapResource(*outputAlphaBitmap, false, textureMipSkipCount_, true);
            if (index >= 0 && !textures_[index].cube &&
                    textures_[index].nativeBlendFromOpacityEligible.value_or(false)) {
                materialWaterFogAlphaTextureIndices_[materialIndex] = index;
                const auto state = NativeWorldSampler(1u, outputAlphaBitmap->archivedFlags4c,
                        outputAlphaBitmap->archivedFlags50, *outputAlphaBitmap->archivedFlags54,
                        0.0f, outputAlphaBitmap->archivedBitmapMipMapLodBias,
                        0u,
                        NativeWorldMaximumFiltering(systemDisplay.anisotropicFilterQuality));
                float maximumAnisotropy = 1.0f;
                const bool supported = gpu_->GetDevice().Capabilities().samplerAnisotropy;
                if (supported) maximumAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
                auto &sampler = materialWaterFogAlphaSamplers_[materialIndex];
                sampler = SharedWorldSampler(state, supported,
                        static_cast<float>(anisotropicSampleCount_), maximumAnisotropy);
            }
        }
        const bool indexedOpacity = NativeIndexedWorldOpacityShader(material.shaderPath) &&
                (material.shaderApplyField & 0x400000u) != 0u &&
                effectiveRequirements && NativeWorldMainDelayedBufferForRequirementFlags(
                        *effectiveRequirements) == NativeWorldMainDelayedBuffer::Distance424;
        const bool fixedFunctionAdditive = NativeFixedFunctionWorldAdditiveShader(material.shaderPath) &&
                (materialModes_[materialIndex] == 21 || materialModes_[materialIndex] == 35 ||
                 materialModes_[materialIndex] == 40 || materialModes_[materialIndex] == 56 ||
                 materialModes_[materialIndex] == 59) &&
                material.shaderPasses.empty() &&
                effectiveRequirements &&
                NativeWorldMainDelayedBufferForRequirementFlags(
                        *effectiveRequirements) == NativeWorldMainDelayedBuffer::Distance424;
        // Admit the implemented SkyDay program only in its proved custom
        // phase. Other special programs/phases still need their own bindings.
        const bool specialSky = NativeIndexedWorldSpecialShader(material.shaderPath) &&
                materialModes_[materialIndex] == 9 && effectiveRequirements &&
                NativeSpecialShaderDelayedPhase(*effectiveRequirements) ==
                        NativeSpecialShaderPhase::BeforeOutputAlpha412;
        if ((NativeWorldSpriteShader(material.shaderPath) ||
             ((NativeIndexedWorldOutputAlphaShader(material.shaderPath) || indexedOpacity || fixedFunctionAdditive || specialSky) &&
              effectiveApply.has_value())) &&
                material.shaderPassesComplete &&
                (material.shaderPasses.size() == 1u || fixedFunctionAdditive) &&
                effectiveRequirements &&
                (specialSky || NativeWorldMainDelayedBufferForRequirementFlags(*effectiveRequirements) ==
                        NativeWorldMainDelayedBuffer::OutputAlpha415 ||
                 ((indexedOpacity || fixedFunctionAdditive) && NativeWorldMainDelayedBufferForRequirementFlags(
                        *effectiveRequirements) == NativeWorldMainDelayedBuffer::Distance424))) {
            const auto outputAlpha = NativeWorldOutputAlphaAvailable(material, effectiveRequirements);
            if (outputAlpha) {
                NativeWorldRenderStateInput input;
                input.effectiveRequirementFlags = *effectiveRequirements;
                input.shaderApplyField = effectiveApply.value_or(material.shaderApplyField);
                input.provenOutputAlphaAvailable = *outputAlpha;
                input.viewportShadowQuality = systemDisplay.shadowQuality;
                // Undirty creates its default SPassDesc even when the
                // fixed-function shader has no archived programmable pass.
                if (!material.shaderPasses.empty()) {
                    input.passRenderState = material.shaderPasses.front().renderState;
                    input.passRenderStateAvailable = true;
                }
                const auto state = NativeWorldAutomaticRenderState(input);
                if (state.IsSupported()) materialNativeWorldStates_[materialIndex] = state;
            }
        }
    }
    // The projected-night program publishes the shader-load FresnelSpec at
    // stage 5 even when the resolved material inherits GrassFresnel. Reuse a
    // decoded FresnelSpec binding after all authored bitmaps have established
    // their shared texture state.
    std::int32_t projectedFresnelTextureIndex = -1;
    const sandbox::PhysicsSandboxMaterialBitmap *projectedFresnel = nullptr;
    constexpr std::string_view projectedFresnelPath =
            NativeWorldFresnelSpecImageSourcePath;
    for (std::size_t materialIndex = 0u;
         materialIndex < scene_->materials.size(); ++materialIndex) {
        for (const auto &bitmap : scene_->materials[materialIndex].bitmaps) {
            if (bitmap.samplerName != "Fresnel") continue;
            if (bitmap.imageSourcePath == projectedFresnelPath &&
                materialFresnelTextureIndices_[materialIndex] >= 0) {
                projectedFresnelTextureIndex =
                        materialFresnelTextureIndices_[materialIndex];
            }
            if (projectedFresnel == nullptr &&
                IsWorldProjectedRgbMaterialShader(
                        scene_->materials[materialIndex].shaderPath)) {
                projectedFresnel = &bitmap;
            }
        }
    }
    if (projectedFresnelTextureIndex < 0 && projectedFresnel != nullptr) {
        auto bitmap = *projectedFresnel;
        bitmap.imageSourcePath = projectedFresnelPath;
        bitmap.replacementImage.reset();
        projectedFresnelTextureIndex = uploadBitmap(
                bitmap, false,
                (bitmap.archivedFlags50 & 1u) != 0u
                        ? textureMipSkipCount_ : 0u);
    }
    for (std::size_t materialIndex = 0u;
         materialIndex < scene_->materials.size(); ++materialIndex) {
        materialFresnelTextureIndices_[materialIndex] =
                NativeWorldFresnelTextureIndex(
                        scene_->materials[materialIndex].shaderPath,
                        materialFresnelTextureIndices_[materialIndex],
                        projectedFresnelTextureIndex);
    }
    for (std::size_t materialIndex = 0u;
         materialIndex < materialModes_.size(); ++materialIndex) {
        const int mode = materialModes_[materialIndex];
        if (mode == 43 &&
            (skyCeilingTexture_ == 0u || skyTexture_ == 0u)) {
            if (error != nullptr) {
                *error = "native mood sky textures are missing for " +
                        scene_->materials[materialIndex].sourcePath;
            }
            return false;
        }
        if (mode < 6 || mode > 8) {
            continue;
        }
        const std::int32_t cubeIndex =
                materialCubeInvHemiTextureIndices_[materialIndex];
        const bool hasNativeHemiLookup = cubeIndex >= 0 &&
                static_cast<std::size_t>(cubeIndex) < textures_.size() &&
                textures_[static_cast<std::size_t>(cubeIndex)].name != 0u &&
                textures_[static_cast<std::size_t>(cubeIndex)].cube;
        if (!hasNativeHemiLookup) {
            if (error != nullptr) {
                *error = "native vehicle CubeInvHemi texture is missing: " +
                        scene_->materials[materialIndex].sourcePath;
            }
            return false;
        }
    }
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr, "native sky material=%d\n",
                     hasNativeSkyMaterial_ ? 1 : 0);
        for (const auto &instance : scene_->instances) {
            if (instance.materialIndex >= materialModes_.size() ||
                (materialModes_[instance.materialIndex] != 9 &&
                 materialModes_[instance.materialIndex] != 43) ||
                instance.meshIndex >= scene_->meshes.size()) {
                continue;
            }
            const auto &skyMesh = scene_->meshes[instance.meshIndex];
            glm::vec3 minimum(std::numeric_limits<float>::max());
            glm::vec3 maximum(std::numeric_limits<float>::lowest());
            glm::vec2 uv0Minimum(std::numeric_limits<float>::max());
            glm::vec2 uv0Maximum(std::numeric_limits<float>::lowest());
            glm::vec2 uv1Minimum(std::numeric_limits<float>::max());
            glm::vec2 uv1Maximum(std::numeric_limits<float>::lowest());
            for (const auto &vertex : skyMesh.vertices) {
                minimum = glm::min(minimum, glm::vec3(
                        vertex.position.x, vertex.position.y,
                        vertex.position.z));
                maximum = glm::max(maximum, glm::vec3(
                        vertex.position.x, vertex.position.y,
                        vertex.position.z));
                uv0Minimum = glm::min(uv0Minimum, glm::vec2(
                        vertex.uv0.x, vertex.uv0.y));
                uv0Maximum = glm::max(uv0Maximum, glm::vec2(
                        vertex.uv0.x, vertex.uv0.y));
                uv1Minimum = glm::min(uv1Minimum, glm::vec2(
                        vertex.uv1.x, vertex.uv1.y));
                uv1Maximum = glm::max(uv1Maximum, glm::vec2(
                        vertex.uv1.x, vertex.uv1.y));
            }
            std::fprintf(stderr,
                         "native sky instance mesh=%u bounds="
                         "%g,%g,%g..%g,%g,%g translation=%g,%g,%g "
                         "basisY=%g,%g,%g uv0=%g,%g..%g,%g "
                         "uv1=%g,%g..%g,%g has=%d,%d\n",
                         instance.meshIndex, minimum.x, minimum.y, minimum.z,
                         maximum.x, maximum.y, maximum.z,
                         instance.worldTransform.translation.x,
                         instance.worldTransform.translation.y,
                         instance.worldTransform.translation.z,
                         instance.worldTransform.basisY.x,
                         instance.worldTransform.basisY.y,
                         instance.worldTransform.basisY.z,
                         uv0Minimum.x, uv0Minimum.y,
                         uv0Maximum.x, uv0Maximum.y,
                         uv1Minimum.x, uv1Minimum.y,
                         uv1Maximum.x, uv1Maximum.y,
                         skyMesh.hasUv0 ? 1 : 0,
                         skyMesh.hasUv1 ? 1 : 0);
        }
    }

    // GrassFresnel is declared by the grass shader model and TMUF binds it to
    // every grass permutation, although older archived material variants omit
    // the bitmap slot. Reuse the copy carried by the companion Grass material.
    std::int32_t grassFresnelTextureIndex = -1;
    for (std::size_t materialIndex = 0u;
         materialIndex < scene_->materials.size(); ++materialIndex) {
        if (scene_->materials[materialIndex].shaderPath.find("Grass") !=
                    std::string::npos &&
            materialFresnelTextureIndices_[materialIndex] >= 0) {
            grassFresnelTextureIndex =
                    materialFresnelTextureIndices_[materialIndex];
            break;
        }
    }
    if (grassFresnelTextureIndex >= 0) {
        for (std::size_t materialIndex = 0u;
             materialIndex < scene_->materials.size(); ++materialIndex) {
            if (scene_->materials[materialIndex].shaderPath.find("Grass") ==
                    std::string::npos) {
                continue;
            }
            if (materialFresnelTextureIndices_[materialIndex] < 0) {
                materialFresnelTextureIndices_[materialIndex] =
                        grassFresnelTextureIndex;
            }
            if (materialBlend2TextureIndices_[materialIndex] >= 0 &&
                materialBlendMaskTextureIndices_[materialIndex] >= 0 &&
                materialStripeTextureIndices_[materialIndex] >= 0) {
                if (materialLightingTextureIndices_[materialIndex] >= 0) {
                    materialModes_[materialIndex] = 1;
                } else if (lightMapTexture_ != 0u &&
                           materialOcclusionTextureIndices_[materialIndex] >=
                                   0) {
                    materialModes_[materialIndex] = 3;
                } else if (lightMapTexture_ != 0u) {
                    materialModes_[materialIndex] = 2;
                }
            }
        }
    }
    if (CACHED_GETENV("FOREVERVIEWER_SHADER_COVERAGE") != nullptr) {
        std::array<std::size_t, 64u> modeMaterials{};
        std::array<std::size_t, 64u> modeInstances{};
        std::unordered_map<std::string, std::size_t> pixelPrograms;
        std::unordered_map<std::string, std::size_t> firstProgramMaterial;
        std::vector<std::size_t> firstMaterialInstance(
                scene_->materials.size(), scene_->instances.size());
        for (std::size_t instanceIndex = 0u;
             instanceIndex < scene_->instances.size(); ++instanceIndex) {
            const auto &instance = scene_->instances[instanceIndex];
            if (!instance.visible ||
                instance.materialIndex >= scene_->materials.size() ||
                !HasRaceColorMaterialDefinition(
                        scene_->materials[instance.materialIndex]) ||
                IsRaceColorHiddenMaterial(
                        scene_->materials[instance.materialIndex])) {
                continue;
            }
            const std::size_t materialIndex = instance.materialIndex;
            if (materialIndex < firstMaterialInstance.size()) {
                firstMaterialInstance[materialIndex] = std::min(
                        firstMaterialInstance[materialIndex], instanceIndex);
            }
        }
        for (std::size_t materialIndex = 0u;
             materialIndex < scene_->materials.size(); ++materialIndex) {
            const int mode = materialModes_[materialIndex];
            if (mode >= 0 && static_cast<std::size_t>(mode) <
                                     modeMaterials.size()) {
                ++modeMaterials[static_cast<std::size_t>(mode)];
            }
            for (const auto &pass :
                 scene_->materials[materialIndex].shaderPasses) {
                ++pixelPrograms[pass.pixelProgram.sourcePath];
                firstProgramMaterial.emplace(
                        pass.pixelProgram.sourcePath, materialIndex);
            }
        }
        for (const auto &instance : scene_->instances) {
            if (!instance.visible ||
                instance.materialIndex >= materialModes_.size() ||
                !HasRaceColorMaterialDefinition(
                        scene_->materials[instance.materialIndex]) ||
                IsRaceColorHiddenMaterial(
                        scene_->materials[instance.materialIndex])) {
                continue;
            }
            const int mode = materialModes_[instance.materialIndex];
            if (mode >= 0 && static_cast<std::size_t>(mode) <
                                     modeInstances.size()) {
                ++modeInstances[static_cast<std::size_t>(mode)];
            }
        }
        for (std::size_t mode = 0u; mode < modeMaterials.size(); ++mode) {
            std::fprintf(stderr,
                         "shader coverage mode=%zu materials=%zu instances=%zu\n",
                         mode, modeMaterials[mode], modeInstances[mode]);
        }
        for (std::size_t materialIndex = 0u;
             materialIndex < scene_->materials.size(); ++materialIndex) {
            if (materialModes_[materialIndex] != 0 ||
                firstMaterialInstance[materialIndex] ==
                        scene_->instances.size()) {
                continue;
            }
            const auto &material = scene_->materials[materialIndex];
            std::fprintf(stderr,
                         "shader coverage generic material=%zu instance=%zu "
                         "source=%s shader=%s bitmaps=",
                         materialIndex,
                         firstMaterialInstance[materialIndex],
                         material.sourcePath.c_str(),
                         material.shaderPath.c_str());
            for (const auto &bitmap : material.bitmaps) {
                std::fprintf(stderr, "%s:%s(op=%u),",
                             bitmap.samplerName.c_str(),
                             bitmap.sourcePath.c_str(),
                             bitmap.archivedTextureOperation);
            }
            std::fprintf(stderr,
                         " apply=%08x,%08x,%08x genericFlags=%08x generic=",
                         material.shaderApplyField,
                         material.shaderApplyField2,
                         material.shaderTextureOperationConstant,
                         material.genericMaterialFlags);
            for (const float value : material.genericMaterialValues) {
                std::fprintf(stderr, "%g,", value);
            }
            std::fputc('\n', stderr);
        }
        std::vector<std::pair<std::string, std::size_t>> orderedPrograms(
                pixelPrograms.begin(), pixelPrograms.end());
        std::sort(orderedPrograms.begin(), orderedPrograms.end(),
                  [](const auto &lhs, const auto &rhs) {
                      return lhs.second > rhs.second;
                  });
        for (const auto &[path, count] : orderedPrograms) {
            const std::size_t materialIndex = firstProgramMaterial[path];
            const auto &material = scene_->materials[materialIndex];
            std::fprintf(stderr,
                         "shader coverage pixel=%s materials=%zu firstMaterial=%zu "
                         "mode=%d firstInstance=%zu source=%s bitmaps=",
                         path.empty() ? "<none>" : path.c_str(), count,
                         materialIndex, materialModes_[materialIndex],
                         firstMaterialInstance[materialIndex],
                         material.sourcePath.c_str());
            for (const auto &bitmap : material.bitmaps) {
                std::fprintf(stderr, "%s:%s,", bitmap.samplerName.c_str(),
                             bitmap.sourcePath.c_str());
            }
            std::fputc('\n', stderr);
        }
    }
    loadMarks.Next("materials");
    preLightMappings_ = BuildPreLightMappings(*scene_, lightMapAtlasSize);
    const bool standaloneLightMapEnabled =
            systemDisplay.lightMapCompute != 0u || forceStandaloneLightMap;
    if (lightMapTexture_ == 0u && lightMapAtlasSize != 0u &&
        standaloneLightMapEnabled && !scene_->preLightCorpuses.empty()) {
        StandaloneLightMapBakeOptions bakeOptions;
        bakeOptions.atlasSize = lightMapAtlasSize;
        bakeOptions.shadowMapSize = lightMapAtlasSize;
        bakeOptions.lightMapCompute = systemDisplay.lightMapCompute;
        bakeOptions.sunDirection = {
            sunDirection_[0], sunDirection_[1], sunDirection_[2]};
        bakeOptions.directionalColor = {
            sunColor_[0], sunColor_[1], sunColor_[2]};
        bakeOptions.ambientDirectionalAsRedGreen = !moodIsNight_;
        if (moodIsNight_) {
            // ApplyFidParameters(IsNight) selects RGB, replaces the sampled
            // ambient dome with the mood cube base pass, and changes both
            // direct-light sample requests to 25.
            bakeOptions.ambientSampleCount = 1u;
            bakeOptions.directionalSampleCount = 25u;
            bakeOptions.pointLightSampleCount = 25u;
            std::vector<unsigned char> ambientCubeBytes;
            const assets::GameFile ambientCubePath =
                    moodDirectory / "AmbCubeP.dds";
            bool loadedAmbientCube =
                    ReadFileBytes(ambientCubePath, &ambientCubeBytes);
            if (!loadedAmbientCube) {
                loadedAmbientCube = ReadFileBytes(
                        moodDirectory / "AmbCube.dds", &ambientCubeBytes);
            }
            auto decodedAmbientCube = loadedAmbientCube
                    ? DdsFormat::DecodeRgbaCubeMipChains(
                              ambientCubeBytes.data(), ambientCubeBytes.size())
                    : std::nullopt;
            if (!decodedAmbientCube) {
                if (error != nullptr) {
                    *error = "standalone RGB ambient cube could not be decoded from " +
                            moodDirectory.string();
                }
                return false;
            }
            for (std::size_t face = 0u;
                 face < decodedAmbientCube->size(); ++face) {
                auto &destination = bakeOptions.rgbAmbientCubeFaces[face];
                destination.reserve((*decodedAmbientCube)[face].size());
                for (auto &level : (*decodedAmbientCube)[face]) {
                    destination.push_back({
                            level.width, level.height,
                            std::move(level.pixels)});
                }
            }
        }
        bakeOptions.ambientPower = lightMapMood.ambientRenderScale;
        bakeOptions.directionalPower = lightMapMood.directionalRenderScale;
        std::vector<unsigned char> directionalLightBytes;
        forevervalidator::config::DirectionalSceneLight directionalLight;
        std::string directionalLightError;
        const bool extractedDirectionalLight =
                ExtractInstalledDirectionalSceneLight(
                        files, environment, moodName,
                        &directionalLightBytes);
        const bool decodedDirectionalLight = extractedDirectionalLight &&
                forevervalidator::config::DecodeDirectionalSceneLightGbx(
                        directionalLightBytes.data(), directionalLightBytes.size(),
                        &directionalLight, &directionalLightError);
        if (!decodedDirectionalLight && environment == "Stadium") {
            if (error != nullptr) {
                *error = "native directional-light asset could not be decoded";
                if (!directionalLightError.empty()) {
                    *error += ": " + directionalLightError;
                }
            }
            return false;
        }
        if (decodedDirectionalLight) {
            bakeOptions.directionalHalfAngleDegrees =
                    directionalLight.halfAngleDegrees;
        }
        std::vector<unsigned char> pointsInSphereBytes;
        forevervalidator::config::PointsInSphereSampleSet ambientSampleSet;
        std::string pointsInSphereError;
        const bool extractedPointsInSphere = ExtractInstalledPackFile(
                files, environment.c_str(),
                "Techno\\Media\\PointsInSphere\\Std.PointsInSphere.Gbx",
                &pointsInSphereBytes);
        const bool decodedPointsInSphere = extractedPointsInSphere &&
                forevervalidator::config::DecodePointsInSphereGbx(
                        pointsInSphereBytes.data(), pointsInSphereBytes.size(),
                        bakeOptions.ambientSampleCount, 1u,
                        &ambientSampleSet, &pointsInSphereError);
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr,
                         "standalone ambient sphere source pack=%s "
                         "extract=%u bytes=%zu decode=%u error=%s\n",
                         environment.c_str(),
                         extractedPointsInSphere ? 1u : 0u,
                         pointsInSphereBytes.size(),
                         decodedPointsInSphere ? 1u : 0u,
                         pointsInSphereError.c_str());
        }
        if (decodedPointsInSphere) {
            bakeOptions.ambientSamples = std::move(ambientSampleSet.points);
            if (RenderDiagnostics::Get().diagnostics) {
                std::fprintf(stderr,
                             "standalone ambient sphere requested=%u actual=%zu\n",
                             bakeOptions.ambientSampleCount,
                             bakeOptions.ambientSamples.size());
            }
        } else if (environment == "Stadium") {
            if (error != nullptr) {
                *error = "native Stadium ambient sample set could not be decoded";
                if (!pointsInSphereError.empty()) {
                    *error += ": " + pointsInSphereError;
                }
            }
            return false;
        }
        constexpr float Pi = 3.14159265358979323846f;
        const float directionalRadians =
                bakeOptions.directionalHalfAngleDegrees * Pi / 180.0f;
        const float capFraction =
                (1.0f - std::cos(directionalRadians)) * 0.5f;
        if (bakeOptions.directionalHalfAngleDegrees > 19.5f &&
            capFraction > 0.0f) {
            const std::uint32_t requestedSphereCount =
                    static_cast<std::uint32_t>(
                            static_cast<float>(
                                    bakeOptions.directionalSampleCount) /
                            capFraction);
            forevervalidator::config::PointsInSphereSampleSet directionalSet;
            std::string directionalPointsError;
            if (forevervalidator::config::DecodePointsInSphereGbx(
                        pointsInSphereBytes.data(), pointsInSphereBytes.size(),
                        requestedSphereCount, 1u, &directionalSet,
                        &directionalPointsError)) {
                bakeOptions.directionalSphereMaximumCount =
                        directionalSet.maximumCount;
                bakeOptions.directionalSphereSamples =
                        std::move(directionalSet.points);
            } else if (environment == "Stadium") {
                if (error != nullptr) {
                    *error = "native Stadium directional sample set could not "
                            "be decoded";
                    if (!directionalPointsError.empty()) {
                        *error += ": " + directionalPointsError;
                    }
                }
                return false;
            }
        }
        bakeOptions.threadCount = lightMapBakeThreadCount_;
        bakeOptions.shadowExtentScale = lightMapShadowExtentScale_;
        if (const char *threads = CACHED_GETENV(
                    "FOREVERVIEWER_STANDALONE_LIGHTMAP_THREADS")) {
            char *end = nullptr;
            const unsigned long parsed = std::strtoul(threads, &end, 10);
            if (end != threads && *end == '\0' && parsed > 0u) {
                bakeOptions.threadCount = static_cast<std::uint32_t>(
                        std::min<unsigned long>(parsed, 64u));
            }
        }
        if (const char *gutterTexels = CACHED_GETENV(
                    "FOREVERVIEWER_STANDALONE_LIGHTMAP_GUTTER_TEXELS")) {
            char *end = nullptr;
            const unsigned long parsed =
                    std::strtoul(gutterTexels, &end, 10);
            if (end != gutterTexels && *end == '\0') {
                bakeOptions.gutterTexelCount = static_cast<std::uint32_t>(
                        std::min<unsigned long>(parsed, 64u));
            }
        }
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr,
                         "standalone light map computation started "
                         "atlas=%u compute=%u directionalAngle=%g "
                         "directionalSphere=%zu\n",
                         lightMapAtlasSize, systemDisplay.lightMapCompute,
                         bakeOptions.directionalHalfAngleDegrees,
                         bakeOptions.directionalSphereSamples.size());
        }
        const std::uint32_t lightMapLevelCount = NativeLightMapMipLevelCount(lightMapAtlasSize);
        const bool packedLightMap = bakeOptions.ambientDirectionalAsRedGreen;
        LightMapBakeRequest bakeRequest;
        bakeRequest.scene = scene_;
        bakeRequest.cachePath = lightMapCachePath_;
        // Timed runs: a light map missing from the cache fails the load.
        bakeRequest.cacheOnly = CACHED_GETENV("FOREVERVIEWER_LIGHTMAP_NO_BAKE") != nullptr;
        if (const char *capture = CACHED_GETENV("FOREVERVIEWER_STANDALONE_LIGHTMAP_CAPTURE")) {
            bakeRequest.capturePath = capture;
        }
        bakeOptions.gpuChunkMs = lightMapBakeInBackground_ ? 2.0f : 0.0f;
        bakeRequest.options = std::move(bakeOptions);
        UseRuntimeLightMapBake(gpu_->GetDevice(), &bakeRequest);
        const char *background = CACHED_GETENV("FOREVERVIEWER_LIGHTMAP_BACKGROUND");
        const bool bakeInBackground = background != nullptr
                ? std::strcmp(background, "0") != 0 : lightMapBakeInBackground_;
        std::string bakeDiagnostic;
        std::vector<std::vector<std::uint8_t>> compressedLightMapLevels;
        if (bakeInBackground) {
            // Neutral until the bake arrives: full ambient and sun for the
            // packed masks, mid grey for RGB.
            compressedLightMapLevels = ConstantLightMapLevels(lightMapAtlasSize,
                    packedLightMap ? std::array<std::uint8_t, 3u>{255u, 255u, 0u}
                                   : std::array<std::uint8_t, 3u>{128u, 128u, 128u});
            bakeRequest.progressive = true;
            bakeDiagnostic = "standalone light map baking in the background";
            // The job starts with the first frame, once the scene is uploaded.
            pendingLightMapBake_ = std::move(bakeRequest);
        } else {
            LightMapBakeOutput baked;
            if (!RunLightMapBake(bakeRequest, &baked, &bakeDiagnostic)) {
                if (error != nullptr) {
                    *error = "standalone light-map computation failed: " + bakeDiagnostic;
                }
                return false;
            }
            bakeDiagnostic = baked.fromCache ? "standalone light map read from cache"
                                             : "standalone light map baked";
            if (RenderDiagnostics::Get().diagnostics && !baked.fromCache) {
                std::fprintf(stderr, "standalone light map bake wall=%.6fs compress=%.6fs backend=%s\n",
                             baked.bakeSeconds, baked.compressSeconds, baked.backend.c_str());
            }
            preLightMappings_ = std::move(baked.instanceMappings);
            compressedLightMapLevels = std::move(baked.levels);
        }
        if (compressedLightMapLevels.size() != lightMapLevelCount) {
            if (error != nullptr) *error = "standalone light map has the wrong level count";
            return false;
        }
        vk::ImageDesc lightMapDesc;
        lightMapDesc.format = VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        lightMapDesc.width = lightMapDesc.height = lightMapAtlasSize;
        lightMapDesc.mipLevels = lightMapLevelCount;
        lightMapTexture_ = gpu_->CreateTexture(lightMapDesc, "light map");
        for (std::size_t level = 0u; level < compressedLightMapLevels.size(); ++level) {
            const auto size = std::max(lightMapAtlasSize >> level, 1u);
            const auto &bytes = compressedLightMapLevels[level];
            gpu_->Upload(lightMapTexture_, static_cast<std::uint32_t>(level), 0u, 0u, 0u, size, size, bytes.data(),
                         bytes.size());
        }
        gpu_->Sampling(lightMapTexture_).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(lightMapTexture_).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(lightMapTexture_).minFilter = VK_FILTER_LINEAR; gpu_->Sampling(lightMapTexture_).mipmaps = true; gpu_->Sampling(lightMapTexture_).mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        gpu_->Sampling(lightMapTexture_).magFilter = VK_FILTER_LINEAR;
        gpu_->Tex(lightMapTexture_).baseLevel = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::min(lightMapMipSkip,
                                lightMapLevelCount - 1u)));
        gpu_->Tex(lightMapTexture_).maxLevel = lightMapLevelCount - 1u;
        lightMapTexturePackedAd_ = packedLightMap;
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr, "%s encoding=%s DXT1 levels=%zu\n",
                         bakeDiagnostic.c_str(),
                         lightMapTexturePackedAd_ ? "packed-AD" : "RGB",
                         compressedLightMapLevels.size());
        }
    }
    loadMarks.Next("lightmap");
    if (const char *value = CACHED_GETENV("FOREVERVIEWER_VERTEX_SEARCH")) {
        glm::vec3 target{};
        float tolerance = 0.001f;
        const int count = std::sscanf(value, "%f,%f,%f,%f", &target.x,
                                      &target.y, &target.z, &tolerance);
        if (count >= 3) {
            std::size_t matches = 0u;
            for (std::size_t instanceIndex = 0u;
                 instanceIndex < scene_->instances.size(); ++instanceIndex) {
                const auto &instance = scene_->instances[instanceIndex];
                if (instance.meshIndex >= scene_->meshes.size()) {
                    continue;
                }
                const auto &mesh = scene_->meshes[instance.meshIndex];
                const glm::mat4 model = ToMatrix(instance.worldTransform);
                for (std::size_t vertexIndex = 0u;
                     vertexIndex < mesh.vertices.size(); ++vertexIndex) {
                    const auto &vertex = mesh.vertices[vertexIndex];
                    const glm::vec3 world = glm::vec3(
                            model * glm::vec4(vertex.position.x,
                                              vertex.position.y,
                                              vertex.position.z, 1.0f));
                    if (glm::distance(world, target) > tolerance) {
                        continue;
                    }
                    std::fprintf(
                            stderr,
                            "viewer vertex match instance=%zu mesh=%u "
                            "material=%u vertex=%zu block=%s descriptor=%s "
                            "local=%g,%g,%g world=%g,%g,%g "
                            "normal=%g,%g,%g color=%g,%g,%g,%g "
                            "uv0=%g,%g uv1=%g,%g "
                            "uv2=%g,%g\n",
                            instanceIndex, instance.meshIndex,
                            instance.materialIndex, vertexIndex,
                            instance.provenance.blockName.c_str(),
                            instance.provenance.descriptorPath.c_str(),
                            vertex.position.x, vertex.position.y,
                            vertex.position.z, world.x, world.y, world.z,
                            vertex.normal.x, vertex.normal.y, vertex.normal.z,
                            vertex.color.x, vertex.color.y, vertex.color.z,
                            vertex.color.w,
                            vertex.uv0.x, vertex.uv0.y, vertex.uv1.x,
                            vertex.uv1.y, vertex.uv2.x, vertex.uv2.y);
                    ++matches;
                }
            }
            std::fprintf(stderr,
                         "viewer vertex search target=%g,%g,%g "
                         "tolerance=%g matches=%zu\n",
                         target.x, target.y, target.z, tolerance, matches);
        }
    }
    if (const char *value = RenderDiagnostics::Get().instanceInfo) {
        const std::size_t instanceIndex = static_cast<std::size_t>(
                std::strtoull(value, nullptr, 10));
        if (instanceIndex < scene_->instances.size()) {
            const auto &instance = scene_->instances[instanceIndex];
            if (instance.meshIndex < scene_->meshes.size()) {
                const auto &mesh = scene_->meshes[instance.meshIndex];
                sandbox::PhysicsSandboxVector2 uvMin{
                        std::numeric_limits<float>::max(),
                        std::numeric_limits<float>::max()};
                sandbox::PhysicsSandboxVector2 uvMax{
                        std::numeric_limits<float>::lowest(),
                        std::numeric_limits<float>::lowest()};
                sandbox::PhysicsSandboxVector2 uv1Min = uvMin;
                sandbox::PhysicsSandboxVector2 uv1Max = uvMax;
                sandbox::PhysicsSandboxVector2 uv2Min = uvMin;
                sandbox::PhysicsSandboxVector2 uv2Max = uvMax;
                for (const auto &vertex : mesh.vertices) {
                    uvMin.x = std::min(uvMin.x, vertex.uv0.x);
                    uvMin.y = std::min(uvMin.y, vertex.uv0.y);
                    uvMax.x = std::max(uvMax.x, vertex.uv0.x);
                    uvMax.y = std::max(uvMax.y, vertex.uv0.y);
                    uv1Min.x = std::min(uv1Min.x, vertex.uv1.x);
                    uv1Min.y = std::min(uv1Min.y, vertex.uv1.y);
                    uv1Max.x = std::max(uv1Max.x, vertex.uv1.x);
                    uv1Max.y = std::max(uv1Max.y, vertex.uv1.y);
                    uv2Min.x = std::min(uv2Min.x, vertex.uv2.x);
                    uv2Min.y = std::min(uv2Min.y, vertex.uv2.y);
                    uv2Max.x = std::max(uv2Max.x, vertex.uv2.x);
                    uv2Max.y = std::max(uv2Max.y, vertex.uv2.y);
                }
                const auto &mapping = preLightMappings_[instanceIndex];
                std::fprintf(stderr,
                             "viewer instance[%zu] vertices=%zu indices=%zu "
                             "uv=%g,%g..%g,%g uv1=%g,%g..%g,%g "
                             "uv2=%g,%g..%g,%g mapping=%g,%g,%g,%g\n",
                             instanceIndex, mesh.vertices.size(),
                             mesh.indices.size(), uvMin.x, uvMin.y, uvMax.x,
                             uvMax.y, uv1Min.x, uv1Min.y, uv1Max.x, uv1Max.y,
                             uv2Min.x, uv2Min.y, uv2Max.x, uv2Max.y,
                             mapping[0], mapping[1], mapping[2], mapping[3]);
                for (std::size_t vertexIndex = 0u;
                     vertexIndex < mesh.vertices.size(); ++vertexIndex) {
                    const auto &vertex = mesh.vertices[vertexIndex];
                    std::fprintf(stderr,
                                 "viewer instance[%zu] vertex[%zu] "
                                 "p=%g,%g,%g n=%g,%g,%g uv0=%g,%g uv1=%g,%g "
                                 "uv2=%g,%g\n",
                                 instanceIndex, vertexIndex,
                                 vertex.position.x, vertex.position.y,
                                 vertex.position.z, vertex.normal.x,
                                 vertex.normal.y, vertex.normal.z,
                                 vertex.uv0.x, vertex.uv0.y,
                                 vertex.uv1.x, vertex.uv1.y,
                                 vertex.uv2.x, vertex.uv2.y);
                }
                for (std::size_t index = 0u; index < mesh.indices.size();
                     index += 3u) {
                    std::fprintf(stderr,
                                 "viewer instance[%zu] triangle[%zu] "
                                 "indices=%u,%u,%u\n",
                                 instanceIndex, index / 3u,
                                 mesh.indices[index], mesh.indices[index + 1u],
                                 mesh.indices[index + 2u]);
                }
            }
        }
    }
    if (RenderDiagnostics::Get().diagnostics) {
        for (std::size_t instanceIndex = 0u;
             instanceIndex < scene_->instances.size(); ++instanceIndex) {
            const auto &instance = scene_->instances[instanceIndex];
            if (instance.provenance.blockName !=
                        "StadiumRoadMainStartLine" ||
                instance.meshIndex >= scene_->meshes.size() ||
                instance.materialIndex >= scene_->materials.size()) {
                continue;
            }
            const auto &mesh = scene_->meshes[instance.meshIndex];
            const auto &material = scene_->materials[instance.materialIndex];
            std::fprintf(stderr,
                         "start visual instance=%zu mesh=%u material=%u "
                         "vertices=%zu indices=%zu transparent=%d additive=%d "
                         "prelightGen=%d visible=%d\n",
                         instanceIndex, instance.meshIndex,
                         instance.materialIndex, mesh.vertices.size(),
                         mesh.indices.size(), material.transparent ? 1 : 0,
                         material.additive ? 1 : 0,
                         instance.materialIndex < materialHasPreLightGen_.size() &&
                                 materialHasPreLightGen_[instance.materialIndex]
                                 ? 1 : 0,
                         instance.visible ? 1 : 0);
        }
        for (std::size_t materialIndex = 0u;
             materialIndex < scene_->materials.size(); ++materialIndex) {
            if (materialIndex >= 128u && materialIndex <= 142u) {
                std::fprintf(stderr,
                             "viewer material[%zu] gpu color=%d normal=%d specular=%d lighting=%d fresnel=%d reflection=%d\n",
                             materialIndex,
                             materialTextureIndices_[materialIndex],
                             materialNormalTextureIndices_[materialIndex],
                             materialSpecularTextureIndices_[materialIndex],
                             materialLightingTextureIndices_[materialIndex],
                             materialFresnelTextureIndices_[materialIndex],
                             materialReflectionTextureIndices_[materialIndex]);
            }
        }
    }

    const std::array<GpuVertex, 8> vehicleVertices{{
            {{-1.0f, -1.0f, -1.0f}, {0.0f, 1.0f, 0.0f}, {1, 1, 1, 1}, {0, 0}, {1, 0, 0, 1}, {0, 0}, {0, 0, 0}, {0, 0}},
            {{ 1.0f, -1.0f, -1.0f}, {0.0f, 1.0f, 0.0f}, {1, 1, 1, 1}, {1, 0}, {1, 0, 0, 1}, {0, 0}, {0, 0, 0}, {0, 0}},
            {{ 1.0f,  1.0f, -1.0f}, {0.0f, 1.0f, 0.0f}, {1, 1, 1, 1}, {1, 1}, {1, 0, 0, 1}, {0, 0}, {0, 0, 0}, {0, 0}},
            {{-1.0f,  1.0f, -1.0f}, {0.0f, 1.0f, 0.0f}, {1, 1, 1, 1}, {0, 1}, {1, 0, 0, 1}, {0, 0}, {0, 0, 0}, {0, 0}},
            {{-1.0f, -1.0f,  1.0f}, {0.0f, 1.0f, 0.0f}, {1, 1, 1, 1}, {0, 0}, {1, 0, 0, 1}, {0, 0}, {0, 0, 0}, {0, 0}},
            {{ 1.0f, -1.0f,  1.0f}, {0.0f, 1.0f, 0.0f}, {1, 1, 1, 1}, {1, 0}, {1, 0, 0, 1}, {0, 0}, {0, 0, 0}, {0, 0}},
            {{ 1.0f,  1.0f,  1.0f}, {0.0f, 1.0f, 0.0f}, {1, 1, 1, 1}, {1, 1}, {1, 0, 0, 1}, {0, 0}, {0, 0, 0}, {0, 0}},
            {{-1.0f,  1.0f,  1.0f}, {0.0f, 1.0f, 0.0f}, {1, 1, 1, 1}, {0, 1}, {1, 0, 0, 1}, {0, 0}, {0, 0, 0}, {0, 0}},
    }};
    const std::array<std::uint32_t, 36> vehicleIndices{{
            0, 1, 2, 2, 3, 0, 5, 4, 7, 7, 6, 5,
            4, 0, 3, 3, 7, 4, 1, 5, 6, 6, 2, 1,
            3, 2, 6, 6, 7, 3, 4, 5, 1, 1, 0, 4}};
    vehicleVertexBuffer_ = gpu_->CreateBuffer(sizeof(vehicleVertices), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                              vk::MemoryUse::Device, vehicleVertices.data());
    vehicleIndexBuffer_ = gpu_->CreateBuffer(sizeof(vehicleIndices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                                             vk::MemoryUse::Device, vehicleIndices.data());
    vk::VertexInputState &vehicle = vehicleVertexInput_;
    vehicle.Clear();
    vehicle.Binding(VertexBinding, gpu_->Handle(vehicleVertexBuffer_), 0u, sizeof(GpuVertex));
    vehicle.Attribute(0u, VertexBinding, VK_FORMAT_R32G32B32_SFLOAT, offsetof(GpuVertex, position));
    vehicle.Attribute(1u, VertexBinding, VK_FORMAT_R32G32B32_SFLOAT, offsetof(GpuVertex, normal));
    vehicle.Attribute(2u, VertexBinding, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GpuVertex, color));
    vehicle.Attribute(3u, VertexBinding, VK_FORMAT_R32G32_SFLOAT, offsetof(GpuVertex, uv));
    vehicle.Constant(4u, 1.0f, 0.0f, 0.0f, 1.0f);
    vehicle.Constant(5u, 0.0f, 0.0f, 0.0f, 1.0f);
    vehicle.Constant(6u, 0.0f, 0.0f, 0.0f, 1.0f);
    vehicle.Constant(7u, 0.0f, 0.0f, 0.0f, 1.0f);
    vehicle.indexBuffer = gpu_->Handle(vehicleIndexBuffer_);
    vehicle.indexType = VK_INDEX_TYPE_UINT32;
    loadMarks.Next("diagnostics+vehicle");
    ApplyInstalledTextureFiltering();
    loadMarks.Next("texture filtering");
    BuildStaticLightInteractions();
    loadMarks.Next("static light interactions");
    BuildInstanceFrustumBoxes();
    if (!BuildWorldVertexPrelight(files, moodDirectory,
                                  moodImageRemaps, systemDisplay.shaderQuality,
                                  error)) return false;
    loadMarks.Next("vertex prelight");
    FinishPipelinePrewarm(earlyPipelines);
    loadMarks.Next("pipelines");
    frameClock_.Reset();
    return true;
}

bool Renderer::BuildWorldVertexPrelight(
    const assets::Provider &files,
    const assets::GameFile &moodDirectory,
    const std::vector<GameSkinImageRemap> &imageRemaps,
    std::uint32_t shaderQuality, std::string *error) {
    LoadMarks marks("prelight");
    worldVertexPrelightOffsets_.assign(scene_->instances.size(),
                                       std::numeric_limits<std::size_t>::max());
    worldPackedInstances_.assign(scene_->instances.size(), false);
    worldIdentityPackedInstances_.assign(scene_->instances.size(), false);
    const auto packedGroups = NativeVpackerPackedPrelightGroups(*scene_);
    auto packedSprites = BuildNativePackedSpriteCenters(*scene_, packedGroups);
    worldPackedSpriteCenters_ = std::move(packedSprites.positions);
    worldPackedSpriteOffsets_ = std::move(packedSprites.instanceOffsets);
    auto packedPositions = BuildNativePackedVisualPositions(*scene_, packedGroups);
    worldPackedPositionOffsets_ = std::move(packedPositions.instanceOffsets);
    worldPackedPositionFrames_ = std::move(packedPositions.instanceFrames);
    worldPackedPositionBoxes_.assign(scene_->instances.size(), {});
    for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
        const std::size_t first = worldPackedPositionOffsets_[index];
        const auto meshIndex = scene_->instances[index].meshIndex;
        if (first == NativePackedWorldPositions::Missing || meshIndex >= scene_->meshes.size()) continue;
        const std::size_t end = std::min(packedPositions.positions.size(),
                                         first + scene_->meshes[meshIndex].vertices.size());
        if (end <= first) continue;
        std::array<float, 3> low{}, high{};
        low.fill(std::numeric_limits<float>::max());
        high.fill(std::numeric_limits<float>::lowest());
        for (std::size_t vertex = first; vertex < end; ++vertex) {
            for (int axis = 0; axis < 3; ++axis) {
                low[axis] = std::min(low[axis], packedPositions.positions[vertex][axis]);
                high[axis] = std::max(high[axis], packedPositions.positions[vertex][axis]);
            }
        }
        auto &box = worldPackedPositionBoxes_[index];
        for (int axis = 0; axis < 3; ++axis) {
            box[axis] = 0.5f * (low[axis] + high[axis]);
            box[4 + axis] = 0.5f * (high[axis] - low[axis]) +
                    1.0e-6f * (std::fabs(low[axis]) + std::fabs(high[axis])) + 1.0e-7f;
        }
        box[7] = std::isfinite(box[4] + box[5] + box[6]) ? 1.0f : 0.0f;
    }
    gpu_->DestroyBuffer(worldPackedPositionBuffer_);
    worldPackedPositionBuffer_ = 0u;
    if (!packedPositions.positions.empty()) {
        worldPackedPositionBuffer_ = gpu_->CreateBuffer(
                packedPositions.positions.size() * sizeof(packedPositions.positions[0]),
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, vk::MemoryUse::Device,
                packedPositions.positions.data());
    }
    std::vector<const NativeVpackerPackedPrelightGroup *> packedPrelightGroups(
            scene_->instances.size(), nullptr);
    for (const auto &group : packedGroups) {
        for (const auto index : group.sourceInstanceIndices) {
            if (index >= scene_->instances.size()) continue;
            worldPackedInstances_[index] = true;
            worldIdentityPackedInstances_[index] = group.packingMode == 0u;
        }
        // Mode 2 uses a plane-relative merge transform. Only mode 0's
        // identity TreePacked and complete source split ranges are handled.
        if (!NativePackedPrelightGroupComplete(*scene_, group)) continue;
        for (const auto index : group.sourceInstanceIndices)
            packedPrelightGroups[index] = &group;
    }
    marks.Next("packed groups");
    tunnelPackedNormalOffsets_.assign(scene_->instances.size(), NativePackedWorldPositions::Missing);
    std::vector<std::uint32_t> tunnelNormals;
    for (std::size_t index = 0; index < scene_->instances.size(); ++index) {
        const auto &instance = scene_->instances[index];
        if (!worldIdentityPackedInstances_[index] ||
            worldPackedPositionOffsets_[index] == NativePackedWorldPositions::Missing ||
            instance.materialIndex >= materialNativeTunnelReflection_.size() ||
            !materialNativeTunnelReflection_[instance.materialIndex]) continue;
        const auto world = NativeVisualWorldPose(ToMatrix(instance.worldTransform));
        const auto first = tunnelNormals.size();
        bool complete = true;
        for (const auto &vertex : scene_->meshes[instance.meshIndex].vertices) {
            const auto packed = NativeTunnelPackedNormal(
                    {vertex.normal.x, vertex.normal.y, vertex.normal.z}, world);
            if (!packed) { complete = false; break; }
            tunnelNormals.push_back(*packed);
        }
        if (complete) tunnelPackedNormalOffsets_[index] = first;
        else tunnelNormals.resize(first);
    }
    gpu_->DestroyBuffer(tunnelPackedNormalBuffer_);
    tunnelPackedNormalBuffer_ = 0u;
    if (!tunnelNormals.empty()) {
        tunnelPackedNormalBuffer_ = gpu_->CreateBuffer(
                tunnelNormals.size() * sizeof(tunnelNormals[0]),
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, vk::MemoryUse::Device,
                tunnelNormals.data());
    }
    marks.Next("tunnel normals");
    worldMipRefreshCells_ = BuildNativeVpackerMipRefreshCells(*scene_);
    marks.Next("mip refresh cells");
    worldPlaneCullScene_ = BuildNativeVpackerWorldPlaneCullScene(*scene_);
    marks.Next("plane cull scene");
    worldShadowPhysicalSources_ = worldPlaneCullScene_
            ? BuildNativeShadowPhysicalSources(*worldPlaneCullScene_)
            : std::vector<std::optional<NativeShadowPhysicalSource>>{};
    worldOutsideOnlySources_ = worldPlaneCullScene_
            ? NativeWorldOutsideOnlySources(*worldPlaneCullScene_) : std::vector<std::uint8_t>{};
    worldBaseFrameCache_ = {};
    worldMipRuntime_ = worldPlaneCullScene_
            ? BuildNativeVpackerWorldMipRuntime(*scene_, worldPlaneCullScene_->grid, worldMipRefreshCells_)
            : std::nullopt;
    if (RenderDiagnostics::Get().traceWorldPrelight) {
        std::fprintf(stderr,
                "world-prelight cells=%zu supported=%zu collection-mode=%u shader-quality=%u\n",
                worldMipRefreshCells_.size(),
                static_cast<std::size_t>(std::count_if(
                        worldMipRefreshCells_.begin(), worldMipRefreshCells_.end(),
                        [](const auto &cell) { return cell.supported; })),
                scene_->collectionPrelightMode, shaderQuality);
    }
    // SetCreateParams selects quality 2 only for mode 1 on a PC3 device.
    // Quality 1 folds authored COLOR1 into the CPU stream instead.
    marks.Next("shadow sources+mip runtime");
    if (scene_->collectionPrelightMode != 1u || shaderQuality < 3u)
        return true;
    const auto lightTree = BuildNativeVpackerLightTree(*scene_, moodIsNight_);
    if (!lightTree) return true;
    const auto instanceCells = NativeVpackerPrelightInstanceCells(*scene_, worldMipRefreshCells_);
    const std::array<float, 3u> finestCellHalf{{
            ((scene_->vpackerBoundsMax.x - scene_->vpackerBoundsMin.x) * 0.5f) /
                    static_cast<float>(1u << scene_->vpackerLevelX),
            ((scene_->vpackerBoundsMax.y - scene_->vpackerBoundsMin.y) * 0.5f) /
                    static_cast<float>(1u << scene_->vpackerLevelY),
            ((scene_->vpackerBoundsMax.z - scene_->vpackerBoundsMin.z) * 0.5f) /
                    static_cast<float>(1u << scene_->vpackerLevelZ)}};
    std::vector<NativeWorldLightGatherResult> cellLights(worldMipRefreshCells_.size());
    for (std::size_t index = 0u; index < worldMipRefreshCells_.size(); ++index) {
        const auto &cell = worldMipRefreshCells_[index];
        // PrecalcLighting (0x562200) always shades the overflow cell, but
        // gathers its local lights only when the mood's create flag is set.
        if (!cell.supported ||
            (cell.key[0] == 1u && !moodAmbientSettings_.lightOutsideVpacker)) continue;
        cellLights[index] = NativeGatherWorldLights(*lightTree,
                {{cell.center[0], cell.center[1], cell.center[2],
                  cell.halfExtents[0], cell.halfExtents[1], cell.halfExtents[2]}}, 1u);
    }
    const auto *ambient = scene_->ambient ? &*scene_->ambient : nullptr;
    const std::array<float, 3> runtimeAmbient{ambientColor_[0], ambientColor_[1], ambientColor_[2]};
    const auto readImage = [&](const std::string &path,
                               std::vector<unsigned char> *bytes) {
        const auto installed = InstalledPath(files, path);
        const auto resolved =
            ResolveMoodImagePath(path, installed, moodDirectory, imageRemaps, false);
        if (ReadFileBytes(resolved, bytes))
            return true;
        const std::string collection = path.substr(0u, path.find('\\'));
        return ExtractInstalledPackFile(files, collection.c_str(),
                                        path.c_str(), bytes);
    };
    std::optional<NativePrelightCubeMipChains> cube;
    std::optional<TgaFormat::RgbaImage> gradient;
    std::vector<unsigned char> bytes;
    if (ambient && !ambient->cubeImagePath.empty()) {
        if (readImage(ambient->cubeImagePath, &bytes))
            cube = DdsFormat::DecodeRgbaCubeMipChains(bytes.data(), bytes.size());
        if (!cube) {
            if (error)
                *error = "native prelight cube could not be decoded: " +
                         ambient->cubeImagePath;
            return false;
        }
    }
    if (ambient && !ambient->gradientImagePath.empty()) {
        bytes.clear();
        if (readImage(ambient->gradientImagePath, &bytes))
            gradient = DdsFormat::DecodeRgba(bytes.data(), bytes.size());
        if (!gradient) {
            if (error)
                *error = "native prelight gradient could not be decoded: " +
                         ambient->gradientImagePath;
            return false;
        }
    }
    // Instances are shaded in parallel, each into its own colors; their
    // streams are then laid out in instance order as before.
    marks.Next("lights+images");
    std::vector<std::vector<std::uint32_t>> instanceColors(scene_->instances.size());
    std::vector<std::uint8_t> instanceShaded(scene_->instances.size(), 0u);
    std::vector<std::optional<NativeWorldVertexOctree>> vertexOctrees(scene_->meshes.size());
    std::vector<std::once_flag> vertexOctreesBuilt(scene_->meshes.size());
    LoadParallelFor(scene_->instances.size(), 16u, [&](std::size_t index) {
        const auto &instance = scene_->instances[index];
        const auto *packedGroup = packedPrelightGroups[index];
        // Moving trees (CFuncTree) keep the dynamic vertex-light program:
        // vertex color x (ambient + sun N.L), never a prelight stream.
        if (instance.dynamicVehicle || instance.dynamicCloud || instance.funcTreeAnimation ||
            instance.meshIndex >= scene_->meshes.size() ||
            instance.materialIndex >= materialModes_.size() ||
            ((materialModes_[instance.materialIndex] < 13 ||
              materialModes_[instance.materialIndex] > 15) &&
             materialModes_[instance.materialIndex] != 16 &&
             materialModes_[instance.materialIndex] != 17 &&
             materialModes_[instance.materialIndex] != 18 &&
             materialModes_[instance.materialIndex] != 19 &&
             materialModes_[instance.materialIndex] != 24 &&
             materialModes_[instance.materialIndex] != 25 &&
             materialModes_[instance.materialIndex] != 29 &&
             materialModes_[instance.materialIndex] != 31 &&
             materialModes_[instance.materialIndex] != 32 &&
             materialModes_[instance.materialIndex] != 38 &&
             materialModes_[instance.materialIndex] != 42 &&
             materialModes_[instance.materialIndex] != 46 &&
             materialModes_[instance.materialIndex] != 48) ||
            (worldPackedInstances_[index] && !packedGroup) ||
            instanceCells[index] >= worldMipRefreshCells_.size())
            return;
        const auto &transform = instance.worldTransform;
        const auto &mesh = scene_->meshes[instance.meshIndex];
        const auto &material = scene_->materials[instance.materialIndex];
        if ((materialModes_[instance.materialIndex] == 31 ||
             materialModes_[instance.materialIndex] == 32) &&
            !NativeBayProgramPairMatches(material.shaderPasses,
                    materialModes_[instance.materialIndex]))
            return;
        // Mode-0 TDiff uses the same merged prelight stream as other PC3
        // diffuse shaders. Faded variants still need their alpha witness.
        if (materialModes_[instance.materialIndex] == 16 &&
            material.shaderTransTreeMipEnabled)
            return;
        if ((materialModes_[instance.materialIndex] == 18 ||
             materialModes_[instance.materialIndex] == 24 ||
             materialModes_[instance.materialIndex] == 25 ||
             materialModes_[instance.materialIndex] == 46 ||
             materialModes_[instance.materialIndex] == 48) &&
            material.shaderTransTreeMipEnabled)
            return;
        // TDiffG_SelfI CSpecL's vertex program reads the same streams.
        if (materialModes_[instance.materialIndex] == 13 && material.shaderPath !=
                    "Techno\\Media\\Shader\\TDiffG PX2 CSpecL PC3.Shader.Gbx" &&
            !materialSelfIllumCSpecL_[instance.materialIndex])
            return;
        if (packedGroup && materialModes_[instance.materialIndex] == 38 &&
            !NativeWorldPackedNormYPrelightShader(material))
            return;
        const bool twoSided = materialModes_[instance.materialIndex] == 17 &&
                NativeWorldTwoSidedDiffusePrelightShader(material);
        // NoDot ignores the material's fade request because its source does
        // not declare TransTreeMip. Ordinary faded shaders remain separate.
        if (materialModes_[instance.materialIndex] == 17 &&
            !twoSided &&
            (material.shaderTransTreeMipEnabled || material.shaderPath !=
                    "Techno\\Media\\Shader\\TDiff PX2 Trans PC3.Shader.Gbx"))
            return;
        const auto ambientNormal = NativeWorldVertexPrelightUsesNormal(material);
        if (twoSided && !ambientNormal.has_value()) return;
        // The image path is controlled by SMaterial's authored normal bit,
        // not by NormY or the presence of a visual normal declaration.
        const bool useNormals = (material.genericMaterialFlags & 4u) != 0u;
        if (!mesh.boundsCenter || !mesh.boundsHalfExtents ||
            !NativeWorldCanVertexPrelight(mesh, material) ||
            (!useNormals && !twoSided))
            return;
        const bool usesAmbient = NativeWorldVertexPrelightUsesAmbient(material);
        // Mode 1 on PC3 clears packer +0xf8 bit 0x10, so neither the
        // non-normal nor the no-image path adds directional RGB on the CPU.
        if (usesAmbient && !ambient)
            return;
        GmIso4 world;
        world.rotation.basisX = {transform.basisX.x, transform.basisX.y,
                                 transform.basisX.z};
        world.rotation.basisY = {transform.basisY.x, transform.basisY.y,
                                 transform.basisY.z};
        world.rotation.basisZ = {transform.basisZ.x, transform.basisZ.y,
                                 transform.basisZ.z};
        world.translation = {transform.translation.x, transform.translation.y,
                             transform.translation.z};
        GmIso4 inverse;
        GmIso4 identity;
        identity.SetIdentity();
        const bool identityTransform = packedGroup ||
                world.IsNearlyEqual(identity) != 0u;
        if (identityTransform) inverse.SetIdentity();
        else inverse.SetInverse(world);
        std::array<float, 6u> visualBounds{{
                mesh.boundsCenter->x, mesh.boundsCenter->y, mesh.boundsCenter->z,
                mesh.boundsHalfExtents->x, mesh.boundsHalfExtents->y, mesh.boundsHalfExtents->z}};
        std::array<float, 6u> splitBounds{};
        if (packedGroup) {
            GmBoxAligned sourceBox;
            sourceBox.center = {mesh.boundsCenter->x, mesh.boundsCenter->y,
                                mesh.boundsCenter->z};
            sourceBox.halfExtents = {mesh.boundsHalfExtents->x,
                                     mesh.boundsHalfExtents->y,
                                     mesh.boundsHalfExtents->z};
            GmBoxAligned splitBox;
            splitBox.SetMult(sourceBox, world);
            splitBounds = {{splitBox.center.x, splitBox.center.y, splitBox.center.z,
                            splitBox.halfExtents.x, splitBox.halfExtents.y,
                            splitBox.halfExtents.z}};
            visualBounds = {{packedGroup->center[0], packedGroup->center[1],
                             packedGroup->center[2], packedGroup->halfExtents[0],
                             packedGroup->halfExtents[1], packedGroup->halfExtents[2]}};
        }
        const auto &gathered = cellLights[instanceCells[index]];
        const NativeWorldVertexOctree *vertexOctree = nullptr;
        bool authoredSplitTraversal = false;
        if (!packedGroup && !gathered.spots.empty()) {
            if (!mesh.nativeVertexPrelightSplitCount) return;
            if (!NativeWorldPrelightUsesDirectSpotTraversal(mesh.vertices.size(),
                    *mesh.nativeVertexPrelightSplitCount,
                    {{mesh.boundsHalfExtents->x, mesh.boundsHalfExtents->y,
                      mesh.boundsHalfExtents->z}}, finestCellHalf)) {
                if (*mesh.nativeVertexPrelightSplitCount > 1u) {
                    // The classic archive parser rejects referenced streams.
                    // Native wrapping gives these visuals an octree-free stream;
                    // more than one authored split prevents octree construction.
                    if (mesh.nativeVisualSplits.size() != *mesh.nativeVertexPrelightSplitCount ||
                        !NativeWorldPrelightSplitRangesValid(mesh.vertices.size(), mesh.nativeVisualSplits)) return;
                    authoredSplitTraversal = true;
                } else {
                    auto &cached = vertexOctrees[instance.meshIndex];
                    std::call_once(vertexOctreesBuilt[instance.meshIndex], [&] {
                        std::vector<std::array<float, 3u>> positions;
                        positions.reserve(mesh.vertices.size());
                        for (const auto &vertex : mesh.vertices)
                            positions.push_back({{vertex.position.x, vertex.position.y,
                                                  vertex.position.z}});
                        cached.emplace();
                        cached->Build(positions);
                    });
                    vertexOctree = &*cached;
                }
            }
        }
        std::vector<std::vector<std::uint32_t>> vertexSpotLights;
        const bool selectSpotVertices = vertexOctree || authoredSplitTraversal;
        if (selectSpotVertices) vertexSpotLights.resize(mesh.vertices.size());
        std::vector<NativeWorldLocalPrelightLight> ballLights, spotLights;
        const auto appendLight = [&](std::uint32_t lightIndex, bool spot) {
            const auto &light = scene_->lights[lightIndex];
            GmVec3 position{light.position.x, light.position.y, light.position.z};
            if (!identityTransform) position = GmMath::TransformPoint(inverse, position);
            // AddLight copies and negates GetLine(2); it does not normalize
            // the stored direction as the runtime projector path does.
            const auto &forward = light.worldTransform.basisZ;
            GmVec3 direction{-forward.x, -forward.y, -forward.z};
            if (!identityTransform)
                direction = GmMath::TransformDirection(inverse.rotation, direction);
            const std::array<float, 6u> bounds = spot
                    ? NativeWorldSpotRegistrationBounds(
                            {{position.x, position.y, position.z}},
                            {{-direction.x, -direction.y, -direction.z}},
                            light.outerCosine, light.radius)
                    : std::array<float, 6u>{{position.x, position.y, position.z,
                                             light.radius, light.radius, light.radius}};
            NativeWorldVertexOctreeQuery spotVertices;
            if (spot && vertexOctree) {
                // Native bypasses the visual AABB once its position stream has
                // an octree. Query leaves are broad-phase candidates, not a
                // replacement per-vertex box test.
                spotVertices = vertexOctree->Query(bounds);
                if (!spotVertices.allIncluded && spotVertices.indices.empty()) return;
            } else if (!NativeWorldLightBoundsIntersect(visualBounds, bounds)) return;
            if (spot && authoredSplitTraversal) {
                spotVertices.indices = NativeWorldPrelightSplitSpotVertices(
                        mesh.vertices.size(), mesh.nativeVisualSplits, bounds);
                if (spotVertices.indices.empty()) return;
            }
            // SetMerge creates one split per source visual and no octree.
            // Above 200 vertices the native spot loop visits only intersecting
            // split ranges, even when the complete merged bounds intersect.
            if (spot && packedGroup && packedGroup->vertexCount > 200u &&
                !NativeWorldLightBoundsIntersect(splitBounds, bounds)) return;
            NativeWorldLocalPrelightLight local;
            local.position = {position.x, position.y, position.z};
            local.inverseForward = {direction.x, direction.y, direction.z};
            local.color = {light.color.x, light.color.y, light.color.z};
            local.ambientColor = {light.ambientColor.x, light.ambientColor.y,
                                  light.ambientColor.z};
            local.baseColor = {light.baseColor.x, light.baseColor.y, light.baseColor.z};
            local.intensity = light.intensity;
            local.radius = light.radius;
            local.attenuationFlags = light.attenuationFlags;
            local.attenuationLinear = light.attenuationLinear;
            local.attenuationQuadratic = light.attenuationQuadratic;
            local.innerCosine = light.innerCosine;
            local.outerCosine = light.outerCosine;
            local.falloff = light.falloff;
            if (spot && selectSpotVertices) {
                const auto spotIndex = static_cast<std::uint32_t>(spotLights.size());
                if (spotVertices.allIncluded) {
                    for (auto &lights : vertexSpotLights) lights.push_back(spotIndex);
                } else {
                    for (const auto vertex : spotVertices.indices)
                        vertexSpotLights[vertex].push_back(spotIndex);
                }
            }
            (spot ? spotLights : ballLights).push_back(local);
        };
        for (const auto light : gathered.balls) appendLight(light, false);
        for (const auto light : gathered.spots) appendLight(light, true);
        instanceShaded[index] = 1u;
        instanceColors[index].reserve(mesh.vertices.size());
        for (std::size_t vertexIndex = 0u; vertexIndex < mesh.vertices.size(); ++vertexIndex) {
            const auto &vertex = mesh.vertices[vertexIndex];
            const float worldY = transform.basisX.y * vertex.position.x +
                                 transform.basisY.y * vertex.position.y +
                                 transform.basisZ.y * vertex.position.z +
                                 transform.translation.y;
            NativeWorldLocalPrelight prelight{{{0.0f, 0.0f, 0.0f}}, 1.0f};
            if (usesAmbient) {
                // NoDot follows the original shader's effective requirement,
                // independently of its compiled vertex inputs. Preserve the
                // existing normal contracts for the other qualified paths.
                GmVec3 ambientDirection{0.0f, 1.0f, 0.0f};
                if (useNormals && (twoSided ? *ambientNormal : materialModes_[instance.materialIndex] != 38)) {
                    ambientDirection = GmMath::TransformDirection(world.rotation,
                            {vertex.normal.x, vertex.normal.y, vertex.normal.z});
                }
                prelight.rgb = NativeSampleWorldAmbientPrelight(
                    cube ? &*cube : nullptr, gradient ? &*gradient : nullptr,
                    worldY, ambient->heightMin, ambient->heightMax,
                    runtimeAmbient,
                    {{ambientDirection.x, ambientDirection.y,
                      ambientDirection.z}}, useNormals).rgb;
            }
            NativeWorldPrelightVertex input{
                {vertex.position.x, vertex.position.y, vertex.position.z},
                {vertex.normal.x, vertex.normal.y, vertex.normal.z}};
            if (packedGroup) {
                const auto position = GmMath::TransformPoint(world,
                        {vertex.position.x, vertex.position.y, vertex.position.z});
                const auto normal = GmMath::TransformDirection(world.rotation,
                        {vertex.normal.x, vertex.normal.y, vertex.normal.z});
                input.position = {{position.x, position.y, position.z}};
                input.normal = {{normal.x, normal.y, normal.z}};
            }
            // The native packer uses every interacting ball, then every spot.
            // Runtime projector selection's per-type cap is not a prelight cap.
            for (const auto &light : ballLights)
                NativeAddWorldBallPrelight(light, input, useNormals, &prelight);
            if (selectSpotVertices) {
                for (const auto light : vertexSpotLights[vertexIndex])
                    NativeAddWorldSpotPrelight(spotLights[light], input, useNormals, &prelight);
            } else {
                for (const auto &light : spotLights)
                    NativeAddWorldSpotPrelight(light, input, useNormals, &prelight);
            }
            instanceColors[index].push_back(NativePackWorldPrelight(
                prelight.rgb, prelight.alpha, material.genericMaterialValues[6]));
        }
    });
    std::vector<std::uint32_t> colors;
    for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
        if (!instanceShaded[index]) continue;
        worldVertexPrelightOffsets_[index] = colors.size() * sizeof(colors[0]);
        colors.insert(colors.end(), instanceColors[index].begin(), instanceColors[index].end());
    }
    if (!colors.empty()) {
        worldVertexPrelightBuffer_ = gpu_->CreateBuffer(
                colors.size() * sizeof(colors[0]), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                vk::MemoryUse::Device, colors.data());
    }
    return true;
}

void Renderer::BuildStaticLightInteractions() {
    staticLightInteractions_.clear();
    staticLightInteractions_.resize(scene_->instances.size());
    // Each instance's candidates are its own: instances run in parallel.
    LoadParallelFor(scene_->instances.size(), 64u, [&](std::size_t instanceIndex) {
        const auto &instance = scene_->instances[instanceIndex];
        if (instance.dynamicVehicle || instance.dynamicCloud ||
            instance.meshIndex >= scene_->meshes.size()) {
            return;
        }
        auto &cache = staticLightInteractions_[instanceIndex];
        cache.valid = true;
        const auto &mesh = scene_->meshes[instance.meshIndex];
        const glm::mat4 model = ToMatrix(instance.worldTransform);
        const glm::vec3 localCenter{
                (mesh.boundsMin.x + mesh.boundsMax.x) * 0.5f,
                (mesh.boundsMin.y + mesh.boundsMax.y) * 0.5f,
                (mesh.boundsMin.z + mesh.boundsMax.z) * 0.5f};
        const glm::vec3 worldCenter = glm::vec3(
                model * glm::vec4(localCenter, 1.0f));
        const glm::vec3 localHalfExtent{
                (mesh.boundsMax.x - mesh.boundsMin.x) * 0.5f,
                (mesh.boundsMax.y - mesh.boundsMin.y) * 0.5f,
                (mesh.boundsMax.z - mesh.boundsMin.z) * 0.5f};
        const glm::mat3 corpusRotation(model);
        const glm::vec3 corpusWorldHalf =
                glm::mat3(glm::abs(corpusRotation[0]),
                          glm::abs(corpusRotation[1]),
                          glm::abs(corpusRotation[2])) * localHalfExtent;
        for (unsigned axis = 0u; axis < 3u; ++axis) {
            cache.boundsCenter[axis] = worldCenter[axis];
            cache.boundsHalfExtent[axis] = corpusWorldHalf[axis];
        }
        const float corpusRadius = glm::length(localHalfExtent);
        for (std::size_t lightIndex = 0u;
             lightIndex < scene_->lights.size(); ++lightIndex) {
            const auto &light = scene_->lights[lightIndex];
            const float lightRadius = light.radius;
            if (light.dynamicVehicle || (light.nightOnly && !moodIsNight_) ||
                (light.flags & 1u) == 0u || !(lightRadius > 0.0f) ||
                !(light.interactionBoundsRadius > 0.0f)) {
                continue;
            }
            const glm::vec3 lightPosition{
                    light.position.x, light.position.y, light.position.z};
            const glm::vec3 centerDelta = glm::abs(
                    lightPosition - worldCenter);
            if (glm::any(glm::greaterThan(
                        centerDelta,
                        corpusWorldHalf + glm::vec3(lightRadius)))) {
                continue;
            }
            const float centerDistance = glm::length(
                    lightPosition - worldCenter);
            bool intersects = centerDistance < lightRadius + corpusRadius;
            if (intersects && light.type ==
                        sandbox::PhysicsSandboxRenderLightType::Spot) {
                intersects = NativeSphereIntersectsSpotCapCone(
                        light, worldCenter, corpusRadius);
            }
            const bool spotMiss = light.type ==
                            sandbox::PhysicsSandboxRenderLightType::Spot &&
                    !intersects;
            auto &candidates = light.type ==
                            sandbox::PhysicsSandboxRenderLightType::Spot
                    ? cache.spot : cache.point;
            candidates.push_back({
                    static_cast<std::uint32_t>(lightIndex),
                    spotMiss ? std::numeric_limits<float>::max()
                             : centerDistance / lightRadius,
                    1.0f, intersects});
            cache.hasMipBindings |= !light.mipBindings.empty();
        }
        cache.pointBroadphaseCount = cache.point.size();
        cache.spotBroadphaseCount = cache.spot.size();
        const auto sortAndFade = [&](auto *candidates) {
            std::stable_sort(candidates->begin(), candidates->end(),
                             [](const auto &lhs, const auto &rhs) {
                                 return lhs.score < rhs.score;
                             });
            if (cache.hasMipBindings) return;
            const std::size_t intersectingCount = static_cast<std::size_t>(
                    std::count_if(candidates->begin(), candidates->end(),
                                  [](const auto &candidate) {
                                      return candidate.intersects;
                                  }));
            const std::size_t selectedCount = std::min<std::size_t>(
                    8u, intersectingCount);
            for (std::size_t index = 1u;
                 index < selectedCount && index + 1u < candidates->size();
                 ++index) {
                const float range = (*candidates)[index + 1u].score -
                        (*candidates)[index - 1u].score;
                (*candidates)[index].weight = range <= 1e-5f ? 0.0f :
                        ((*candidates)[index + 1u].score -
                         (*candidates)[index].score) / range;
            }
            candidates->resize(selectedCount);
        };
        sortAndFade(&cache.point);
        sortAndFade(&cache.spot);
    });
}

}  // namespace foreverviewer
