#include "app/viewer/block_skin_images.h"
#include "app/viewer/draw/render_targets.h"
#include "app/viewer/draw/texture_upload.h"
#include "app/viewer/installed_user_content.h"
#include "app/viewer/material_mood.h"
#include "app/viewer/mood_image_binding.h"
#include "app/viewer/native_bay_interior.h"
#include "app/viewer/native_directional_body.h"
#include "app/viewer/native_directional_shadow.h"
#include "app/viewer/native_scene_fx_graph.h"
#include "app/viewer/native_scene_fx_runtime.h"
#include "app/viewer/native_shadow_caster_cache.h"
#include "app/viewer/native_vehicle_shadow.h"
#include "app/viewer/parity_display.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/scene/installed_assets.h"
#include "app/viewer/scene/scene_upload.h"
#include "app/viewer/vehicle/car_hologram.h"
#include "app/viewer/vehicle_flare_composition.h"
#include "app/viewer/vehicle_light_from_map.h"
#include "app/viewer/world_light_binding.h"
#include "engine/rendering/native_directional_flare.h"
#include "engine/rendering/native_shadow_factor.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/config/light_map_mood_gbx_reader.h"
#include "format/config/system_config_display_gbx_reader.h"
#include "format/config/weather_light_gbx_reader.h"
#include "format/effects/colors_gbx_reader.h"
#include "format/effects/depth_of_field_gbx_reader.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/materials/skin_material_remap_catalog.h"
#include "format/materials/tga_image.h"
#include "format/pack/block_info_catalog/decoration_mood_lighting.h"
#include "format/pack/installed/installed_pack_session.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/static_scene_archive_loader.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

// The SystemConfig's display settings, the light map's size, the mood (its
// decoration mood, weather, sky, clouds and lights), the HUD's controls, the
// Colors and SceneFx effects and the directional flares.
// The mood's name, the SystemConfig's display settings (installed or given)
// and what they select: shadow, water and background quality, the vehicle
// lights and the scene's vehicle particle models.
bool Renderer::ApplySceneSystemConfig(SceneUpload &upload) {
    upload.moodName = upload.mood;
    while (!upload.moodName.empty() &&
           std::isspace(static_cast<unsigned char>(upload.moodName.back()))) {
        upload.moodName.pop_back();
    }
    const std::size_t moodStart = static_cast<std::size_t>(std::distance(
            upload.moodName.begin(), std::find_if(
                    upload.moodName.begin(), upload.moodName.end(), [](unsigned char c) {
                        return !std::isspace(c);
                    })));
    upload.moodName.erase(0u, moodStart);
    upload.gameData = assets::GameFile(upload.files, assets::Area::GameData);
    // The mood and skin passes below adjust the scene. A caller handing over
    // its only reference spares a copy of hundreds of megabytes of textures.
    upload.configuredScene = upload.scene.use_count() == 1
            ? std::const_pointer_cast<sandbox::PhysicsSandboxRenderScene>(
                      std::move(upload.scene))
            : std::make_shared<sandbox::PhysicsSandboxRenderScene>(*upload.scene);
    ApplyMaterialMood(upload.configuredScene.get(),
                      upload.moodName == "Sunset" || upload.moodName == "Night");
    ApplyInstalledMoodLightRemapping(
            upload.configuredScene.get(), upload.files,
            upload.environment, upload.environment, upload.moodName);
    ApplyInstalledBlockSkinImages(upload.configuredScene.get(), upload.files);
    for (auto &material : upload.configuredScene->materials) {
        if (NativeBayInteriorHasOpaqueState(material)) material.transparent = false;
    }
    const char *systemConfigOverride = parityDisplayTarget_ ? nullptr :
            CACHED_GETENV("FOREVERVIEWER_SYSTEM_CONFIG");
    std::vector<unsigned char> systemConfigBytes;
    const bool systemConfigRead = systemConfigOverride != nullptr
            ? ReadFileBytes(std::filesystem::path(systemConfigOverride), &systemConfigBytes)
            : ReadFileBytes(ResolveUserContent(upload.files, "Config\\Default.SystemConfig.Gbx"),
                            &systemConfigBytes);
    std::string systemConfigError;
    // The parity target pins every rendering setting, so an install whose
    // player never ran the game (no profile yet) renders the same.
    const bool defaultSystemConfig = !systemConfigRead && systemConfigOverride == nullptr;
    if (!defaultSystemConfig &&
        (!systemConfigRead ||
         !forevervalidator::config::DecodeSystemConfigDisplayGbx(
                 systemConfigBytes.data(), systemConfigBytes.size(),
                 &upload.systemDisplay, &systemConfigError))) {
        if (upload.error != nullptr) {
            *upload.error = "active TMUF system display config could not be decoded";
            if (!systemConfigError.empty()) {
                *upload.error += ": " + systemConfigError;
            }
        }
        return false;
    }
    if (systemConfigOverride == nullptr) ApplyParityDisplayTarget(upload.systemDisplay);
    // The decoration shows its "Low" tree below the High background quality,
    // and that tree casts the shadows: the hidden High tree casts none.
    if (upload.systemDisplay.backgroundQuality < 2u) {
        for (auto &instance : upload.configuredScene->instances) {
            if (instance.backgroundBranch == 1u) {
                instance.visible = false;
                instance.castsShadows = false;
            }
            if (instance.backgroundBranch == 2u) {
                instance.visible = instance.backgroundBranchVisible;
                instance.castsShadows = instance.backgroundBranchVisible;
            }
        }
    }
    scene_ = upload.configuredScene;
    ++lists_.sceneGeneration;
    vehicle_.undergroundQuery = UndergroundProbeQuery(scene_->undergroundProbe);
    vehicle_.underground = {};
    vehicle_.undergroundObservedTimeMs.reset();
    {
        std::vector<RaceHologramOverlay::Vertex> vertices;
        std::vector<std::uint32_t> indices;
        BuildCarHologram(*scene_, vertices, indices);
        raceHolograms_.SetCarMesh(vertices, indices);
    }
    shadow_.staticKey.clear();
    shadow_.casterCandidatesReady = false;
    shadow_.casterCandidatesSorted = false;
    for (auto &key : shadow_.builtKeys) key.clear();
    for (auto &key : shadow_.recordKeys) key.clear();
    for (auto &records : shadow_.casterRecords) records.clear();
    for (auto &builds : shadow_.recordBuilds) ++builds;
    shadow_.baseLists.clear();
    shadow_.baseOthersKey.clear();
    shadow_.baseStaticKey.clear();
    for (auto &casters : shadow_.builtCasters) casters.clear();
    worldShadowCasterCache_ = NativeShadowCasterCache::Build(scene_->vpackerHistory);
    directionalShadowBias_ = NativeDefaultDirectionalShadowBias(upload.environment);
    // Occlusion queries are taken from each frame's pool as flares draw.
    directionalFlare_.state = {};
    vehicleFlare_.states.clear();
    vehicle_.flarePresentation.Reset();
    vehicleFlare_.states.resize(scene_->lights.size());
    ghost_.vehicleFlareStates.clear();
    ghost_.vehicleFlareStates.resize(scene_->lights.size());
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
    vehicle_.lastVehicleFlareFrameTime.reset();
    vehicle_.prestartFlareFirstInterfaceTimeMs.reset();
    vehicle_.prestartFlareLastInterfaceTimeMs.reset();
    vehicle_.prestartFlareHistoryPending = false;
    vehicleParticle_.randomState = vehicleParticle_.initialRandomState;
    vehicleParticle_.birthSequence = 0u;
    vehicleParticle_.timeline.Reset();
    vehicle_.vehicleWaterPresentation.Reset();
    vehicleParticle_.preparedDrawCount = 0u;
    vehicleParticle_.lightingPrepared = false;
    vehicleParticle_.publishedCachedEmitterLightFromMapColors.reset();
    vehicle_.deferredVehicleParticlePresentations.clear();
    vehicle_.deferredVehicleParticleEmitterPresentations.clear();
    vehicle_.deferredVehicleParticleDistanceReactivationDeferrals.clear();
    vehicle_.deferredVehicleParticleGeometryTimes.clear();
    vehicle_.deferredVehicleParticlePreparedDrawCount = 0u;
    vehicleParticle_.priorPreparedParticles.clear();
    vehicleParticle_.priorPreparedPresentationTimeMs.reset();
    vehicleParticle_.particles.clear();
    vehicleParticle_.emissionAccumulators.assign(
            scene_->vehicleParticleEmitters.size(), {});
    vehicleParticle_.emitterLastPositions.assign(
            scene_->vehicleParticleEmitters.size(), {});
    vehicleParticle_.emitterLastEmissionTimes.assign(
            scene_->vehicleParticleEmitters.size(), {});
    vehicleParticle_.emitterScheduleStates.assign(
            scene_->vehicleParticleEmitters.size(), {});
    vehicleParticle_.groupNextSlots.assign(
            scene_->vehicleParticleModels.size(), {});
    vehicleParticle_.groupBirthSequences.assign(
            scene_->vehicleParticleModels.size(), 0u);
    vehicleParticle_.emitterBirthSequences.assign(
            scene_->vehicleParticleEmitters.size(), 0u);
    for (std::size_t modelIndex = 0u;
         modelIndex < scene_->vehicleParticleModels.size(); ++modelIndex) {
        vehicleParticle_.groupNextSlots[modelIndex].assign(
                scene_->vehicleParticleModels[modelIndex].particleTypes.size(),
                0u);
    }
    // Native Stadium/Sunset supplies IsNight=1 to CPlugTreeLight, as observed
    // from the live candidate buffer for the night-only checkpoint lights.
    mood_.isNight = upload.moodName == "Sunset" || upload.moodName == "Night";
    // Sunset keeps the opponent trail's default red, but actual Race samples
    // show that it still supplies the idle 0.5 input to CarRearLight.
    mood_.vehicleNightLightsEnabled = upload.moodName == "Night";
    mood_.vehicleRearRunningLightEnabled =
            VehicleRearRunningLightEnabled(upload.moodName);
    // CGameCtnDecoration pushes that same IsNight parameter while loading the
    // vehicle tree. It selects the RGB LightFromMap shader permutation for
    // every vehicle environment, not a Stadium-specific material path.
    mood_.vehicleRgbLightFromMap = mood_.isNight;
    mood_.vehicleLightFromMapAdMapping[0] = 1.0f;
    mood_.vehicleLightFromMapAdMapping[1] = 1.0f;
    mood_.vehicleLightFromMapAdMapping[2] = 0.0f;
    mood_.vehicleLightFromMapAdMapping[3] = 0.0f;
    mood_.vehicleLightFromMapRgbScaleTrans[0] = 1.0f;
    mood_.vehicleLightFromMapRgbScaleTrans[1] = 0.0f;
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
            mood_.vehicleLightFromMapAdMapping[0] = mapping.ambientScale;
            mood_.vehicleLightFromMapAdMapping[1] = mapping.directionalScale;
            mood_.vehicleLightFromMapAdMapping[2] =
                    mapping.directionalTranslation;
            mood_.vehicleLightFromMapAdMapping[3] = mapping.ambientTranslation;
            if (bitmap.lightFromMapRgbRange) {
                const auto rgb = ScaleTransFromMinMax(*bitmap.lightFromMapRgbRange);
                mood_.vehicleLightFromMapRgbScaleTrans[0] = rgb[0];
                mood_.vehicleLightFromMapRgbScaleTrans[1] = rgb[1];
            }
            hasVehicleLightFromMapAdMapping = true;
            break;
        }
        if (hasVehicleLightFromMapAdMapping) break;
    }
    mood_.directionalBodyEnabled = false;
    directionalFlare_.enabled = false;
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr, "viewer mood=%s night=%u rgb-light-map=%u\n",
                     upload.moodName.c_str(), mood_.isNight ? 1u : 0u,
                     mood_.vehicleRgbLightFromMap ? 1u : 0u);
        std::fprintf(stderr,
                     "viewer vehicle light-map AD=%g,%g,%g,%g\n",
                     mood_.vehicleLightFromMapAdMapping[0],
                     mood_.vehicleLightFromMapAdMapping[1],
                     mood_.vehicleLightFromMapAdMapping[2],
                     mood_.vehicleLightFromMapAdMapping[3]);
    }
    ReportInstanceSource();
    ReportMaterialUse();
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr,
                     "display config: shadow=%u lightmap=%u compute=%u lightFromMap=%u texture=%u shader=%u "
                     "aniso=%u vehicle=%u particles=%u post=%u postEffects=%d bloom=%d colors=%d motionBlur=%d "
                     "aa=%u water=%d/%d treeHq=%d zclip=%u detail=%g\n",
                     upload.systemDisplay.shadowQuality, upload.systemDisplay.lightMapQuality, upload.systemDisplay.lightMapCompute,
                     upload.systemDisplay.lightFromMap, upload.systemDisplay.textureQuality, upload.systemDisplay.shaderQuality,
                     upload.systemDisplay.anisotropicFilterQuality, upload.systemDisplay.vehicleQuality,
                     upload.systemDisplay.vehicleParticleQuality, upload.systemDisplay.postProcessQuality,
                     upload.systemDisplay.postProcessEffects ? 1 : 0, upload.systemDisplay.bloom ? 1 : 0,
                     upload.systemDisplay.colorEffects ? 1 : 0, upload.systemDisplay.motionBlur ? 1 : 0,
                     upload.systemDisplay.antiAliasQuality, upload.systemDisplay.waterGeometry ? 1 : 0,
                     upload.systemDisplay.stadiumWaterGeometry ? 1 : 0, upload.systemDisplay.treeAlwaysHighQuality ? 1 : 0,
                     upload.systemDisplay.zClipMode, upload.systemDisplay.geometryDetailScale);
    }
    options_.worldShadowMapsEnabled =
            NativeWorldShadowMapsEnabled(upload.systemDisplay.shadowQuality);
    // With Z-clip off the game draws no background item but the sky dome:
    // Bay's and Coast's far sea quads, Alpine's 45x45FarClip snow plane.
    options_.farClipBackground = upload.systemDisplay.zClipMode != 0u;
    options_.directionalVehicleShadowProjectorEnabled =
            UsesDirectionalVehicleShadowProjector(
                    upload.systemDisplay.shadowQuality);
    options_.directionalVehicleShadowNeedsShadowRecords =
            DirectionalVehicleShadowNeedsShadowRecords(
                    upload.systemDisplay.shadowQuality);
    options_.vehicleContactShadowProjectorEnabled =
            UsesVehicleContactShadowProjector(upload.systemDisplay.shadowQuality);
    options_.directionalVehicleShadowLayerCount =
            NativeDirectionalVehicleShadowLayerCount(
                    upload.systemDisplay.shadowQuality);
    water_.geometry = upload.systemDisplay.WaterGeometryEnabled(upload.environment == "Stadium");
    options_.positionalVehicleShadowProjectorsEnabled =
            UsesPositionalVehicleShadowProjectors(
                    upload.systemDisplay.shadowQuality);
    options_.positionalVehicleShadowFaded =
            UsesFadedPositionalVehicleShadowProjectors(
                    upload.systemDisplay.shadowQuality);
    return true;
}

// The post effects the SystemConfig allows and the light map's size and
// archive.
void Renderer::ConfigureScenePostEffectsAndLightMap(SceneUpload &upload) {
    const bool postProcessCapable = upload.systemDisplay.postProcessEffects;
    options_.postEffectsEnabled = postProcessCapable &&
            CACHED_GETENV("FOREVERVIEWER_DISABLE_POST") == nullptr;
    options_.colorsEffectsEnabled = upload.systemDisplay.colorEffects ||
            CACHED_GETENV("FOREVERVIEWER_FORCE_COLORS") != nullptr;
    // Bloom follows the selected profile/target, independently of authored
    // additive lamp-flare sprites.
    options_.bloomEnabled = upload.systemDisplay.bloom ||
            CACHED_GETENV("FOREVERVIEWER_FORCE_BLOOM") != nullptr;
    // Enabled modes still require a LightFromMap resource in the selected
    // local vehicle shader; check that owner after visual selection below.
    lightFromMap_.enabled =
            upload.systemDisplay.LightFromMapAppliesToLocalVehicle();
    options_.textureMipSkipCount = 3u - upload.systemDisplay.textureQuality;
    hemi_.specTargetSize = static_cast<std::int32_t>(upload.systemDisplay.HemiSpecTargetSize());
    gpu_->DestroyTexture(hemi_.specTexture);
    hemi_.specTexture = CreateRenderTexture(*gpu_, VK_FORMAT_R8G8B8A8_UNORM,
                                           static_cast<std::uint32_t>(hemi_.specTargetSize),
                                           static_cast<std::uint32_t>(hemi_.specTargetSize), VK_FILTER_LINEAR,
                                           VK_SAMPLER_ADDRESS_MODE_REPEAT, "hemisphere specular");
    cloudLightOcc_.targetSize = static_cast<int>(
            upload.systemDisplay.CloudLightOccTargetSize());
    // CPlugBitmapRenderLightOcc starts from a 256-square render bitmap and
    // applies at most two launcher texture-quality mip skips. Native captures
    // expose 64 at low quality and 256 for the active quality-three profile.
    gpu_->DestroyTexture(cloudLightOcc_.texture);
    cloudLightOcc_.texture = CreateRenderTexture(*gpu_, VK_FORMAT_A2B10G10R10_UNORM_PACK32,
                                                static_cast<std::uint32_t>(cloudLightOcc_.targetSize),
                                                static_cast<std::uint32_t>(cloudLightOcc_.targetSize),
                                                VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                                "cloud light occlusion");
    options_.anisotropicSampleCount = upload.systemDisplay.AnisotropicSampleCount();
    options_.treeMipScaleZ = upload.systemDisplay.geometryDetailScale;
    options_.carProjector = upload.systemDisplay.carProjector != 0u;
    ReportMipSelectors();
    vehicleParticle_.quality = upload.systemDisplay.vehicleParticleQuality;
    vehicle_.activeVehicleVisualIndex = 0u;
    for (std::size_t index = 0u;
         index < scene_->vehicleVisualQualities.size(); ++index) {
        if (scene_->vehicleVisualQualities[index] ==
            upload.systemDisplay.vehicleQuality) {
            vehicle_.activeVehicleVisualIndex = static_cast<std::uint32_t>(index);
            break;
        }
    }
    if (const char *overrideIndex =
                CACHED_GETENV("FOREVERVIEWER_VEHICLE_VISUAL_INDEX")) {
        char *end = nullptr;
        const unsigned long value = std::strtoul(overrideIndex, &end, 10);
        if (end != overrideIndex && *end == '\0' &&
            value < scene_->vehicleVisualQualities.size()) {
            vehicle_.activeVehicleVisualIndex = static_cast<std::uint32_t>(value);
        }
    }
    lightFromMap_.enabled = lightFromMap_.enabled &&
            NativeVehicleHasLightFromMapSource(*scene_, vehicle_.activeVehicleVisualIndex);
    ReportVehicleParticleModels();
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr,
                     "system display texture=%u shader=%u lightmap=%u "
                     "lightMapCompute=%u lightFromMap=%u "
                     "shadow=%u antialias=%u anisotropy=%u vehicle=%u particles=%u "
                     "vehicleVisual=%u post=%d postQuality=%u zclip=%u,%u,%u colors=%d motionBlur=%d "
                     "gamma=%d,%g "
                     "bloom=%d\n",
                     upload.systemDisplay.textureQuality, upload.systemDisplay.shaderQuality,
                     upload.systemDisplay.lightMapQuality,
                     upload.systemDisplay.lightMapCompute, upload.systemDisplay.lightFromMap,
                     upload.systemDisplay.shadowQuality,
                     upload.systemDisplay.AntiAliasSampleCount(),
                     options_.anisotropicSampleCount, upload.systemDisplay.vehicleQuality,
                     upload.systemDisplay.vehicleParticleQuality,
                     vehicle_.activeVehicleVisualIndex, postProcessCapable ? 1 : 0,
                     upload.systemDisplay.postProcessQuality,
                     upload.systemDisplay.zClipMode, upload.systemDisplay.zClipAutoMode,
                     upload.systemDisplay.zClipBlockCount,
                     options_.colorsEffectsEnabled ? 1 : 0,
                     upload.systemDisplay.motionBlur ? 1 : 0,
                     upload.systemDisplay.fullScreenGammaEnabled ? 1 : 0,
                     upload.systemDisplay.fullScreenGamma,
                     options_.bloomEnabled ? 1 : 0);
    }
    const std::uint32_t qualityAtlasSize =
            LightMapQualitySize(upload.systemDisplay.lightMapQuality);
    upload.lightMapAtlasSize = lightMap_.atlasLimit != 0u
            ? std::min(qualityAtlasSize, lightMap_.atlasLimit)
            : qualityAtlasSize;
    upload.forceStandaloneLightMap = CACHED_GETENV("FOREVERVIEWER_FORCE_STANDALONE_LIGHTMAP") != nullptr;
    const assets::GameFile lightMapArchive = upload.forceStandaloneLightMap
            ? assets::GameFile{}
            : FindInstalledLightMap(
                      upload.files, upload.mapName, upload.mapAuthor, upload.challengeUid, upload.moodName, *scene_,
                      upload.lightMapAtlasSize);
    std::vector<unsigned char> lightMapBytes;
    // The light-map keeper caps launcher texture reduction at one level.
    // With the active quality-zero config, native materializes the archived
    // 2048-square A01 atlas as a 1024-square BC1 resource.
    upload.lightMapMipSkip = std::min(options_.textureMipSkipCount, 1u);
    if (!lightMapArchive.empty() &&
        ExtractZipFile(lightMapArchive, "LightMap0.dds", &lightMapBytes) &&
        UploadDdsBytes(*gpu_, lightMapBytes, false, &lightMap_.texture,
                       upload.lightMapMipSkip)) {
        gpu_->Sampling(lightMap_.texture).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(lightMap_.texture).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(lightMap_.texture).minFilter = VK_FILTER_LINEAR; gpu_->Sampling(lightMap_.texture).mipmaps = true; gpu_->Sampling(lightMap_.texture).mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        gpu_->Sampling(lightMap_.texture).magFilter = VK_FILTER_LINEAR;
        // Installed Stadium caches use the native packed ambient/directional
        // mask representation for Day/Sunrise and RGB lighting for
        // Sunset/Night. The standalone baker follows the packed mask path.
        lightMap_.texturePackedAd =
                upload.moodName == "Day" || upload.moodName == "Sunrise";
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr, "light map uploaded: %s atlas=%u\n",
                         lightMapArchive.c_str(), upload.lightMapAtlasSize);
        }
    } else if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr,
                     "light map cache unavailable for %s.%s.%s%s\n",
                     upload.mapAuthor.c_str(), upload.mapName.c_str(), upload.moodName.c_str(),
                     upload.forceStandaloneLightMap ? " (standalone forced)" : "");
    }
}

// The decoration mood (its lighting and references), the weather's fog and
// images, and the clouds' bitmap and colors.
bool Renderer::LoadMoodWeatherAndClouds(SceneUpload &upload) {
    auto mutableScene = std::const_pointer_cast<
            sandbox::PhysicsSandboxRenderScene>(scene_);
    // CGameCtnDecoration::Init installs its mood's GameSkin and weather;
    // the challenge's block collection does not select these resources.
    upload.moodEnvironment = &(DecorationMoodEnvironment(*scene_, upload.environment));
    upload.moodDirectory = upload.gameData / (*upload.moodEnvironment) / "Media" / "Moods" / upload.moodName;
    const assets::GameFile moodRoot = upload.moodDirectory.parent_path();
    const std::string decorationMoodFile = (*upload.moodEnvironment) == "Stadium"
            ? upload.moodName + ".TMDecorationMood.Gbx"
            : (*upload.moodEnvironment) + upload.moodName + ".TMDecorationMood.Gbx";
    upload.decorationMoodPath = (*upload.moodEnvironment) +
            "\\ConstructionDecorationMood\\" + decorationMoodFile;
    
    if (!ExtractInstalledPackFile(
                upload.files, (*upload.moodEnvironment).c_str(),
                upload.decorationMoodPath.c_str(), &upload.decorationMoodBytes) ||
        !DecodeDecorationMoodLightingGbx(
                upload.decorationMoodBytes.data(), upload.decorationMoodBytes.size(),
                &upload.decorationMood) ||
        !ComputeDecorationMoodDirectionalState(
                upload.decorationMood, &upload.directionalState)) {
        if (upload.error != nullptr) {
            *upload.error = "installed decoration mood lighting could not be decoded "
                    "from " + upload.decorationMoodPath;
        }
        return false;
    }
    forevervalidator::config::DecorationMoodAmbientSettings ambientSettings;
    if (!forevervalidator::config::DecodeDecorationMoodAmbientSettingsGbx(
                upload.decorationMoodBytes.data(), upload.decorationMoodBytes.size(),
                upload.decorationMoodPath, &ambientSettings)) {
        if (upload.error != nullptr) {
            *upload.error = "installed decoration mood ambient settings could not be decoded "
                    "from " + upload.decorationMoodPath;
        }
        return false;
    }
    if (!ambientSettings.ambientPath.empty()) {
        std::vector<unsigned char> ambientBytes;
        if (!ExtractInstalledPackFile(
                    upload.files, (*upload.moodEnvironment).c_str(),
                    ambientSettings.ambientPath.c_str(), &ambientBytes) ||
            !forevervalidator::config::DecodeAmbientOcclusionGbx(
                    ambientBytes.data(), ambientBytes.size(), &ambientSettings.parameters)) {
            if (upload.error != nullptr) {
                *upload.error = "installed ambient-occlusion settings could not be decoded from " +
                        ambientSettings.ambientPath;
            }
            return false;
        }
    }
    mood_.ambientSettings = std::move(ambientSettings);
    if (RenderDiagnostics::Get().diagnostics) {
        const auto &parameters = mood_.ambientSettings.parameters;
        std::fprintf(stderr,
                     "mood AO parameters radius=%.9g power=%.9g taps=%u midgray=%.9g %.9g %.9g light-map-pack=%s\n",
                     parameters.radius, parameters.power, parameters.blurTapCount,
                     parameters.midGray[0], parameters.midGray[1], parameters.midGray[2],
                     mood_.ambientSettings.lightMapPackPath.c_str());
    }
    
    u32 moodClass = 0u;
    if (GbxBodyOffsetReader::TryParseWithReferences(
                upload.decorationMoodBytes.data(),
                static_cast<u32>(upload.decorationMoodBytes.size()),
                &moodClass, &upload.moodReferences)) {
        for (const auto &reference : upload.moodReferences.externalReferences) {
            std::string skinPath;
            if (!upload.moodReferences.ResolvePlainPathForReference(
                        upload.decorationMoodPath, reference, &skinPath)) continue;
            std::string lowerPath = skinPath;
            std::transform(lowerPath.begin(), lowerPath.end(), lowerPath.begin(),
                           [](unsigned char value) {
                               return static_cast<char>(std::tolower(value));
                           });
            if (lowerPath.find(".gameskin.gbx") == std::string::npos) continue;
            std::vector<unsigned char> skinBytes;
            if (!ExtractInstalledPackFile(
                        upload.files, (*upload.moodEnvironment).c_str(), skinPath.c_str(),
                        &skinBytes) ||
                !DecodeGameSkinImageRemaps(skinBytes.data(), skinBytes.size(),
                                          &upload.moodImageRemaps)) {
                if (upload.error != nullptr) {
                    *upload.error = "could not decode mood image aliases: " + skinPath;
                }
                return false;
            }
            break;
        }
    }
    ApplyInstalledProjectorLightColors(*gpu_, upload.configuredScene.get(), upload.files,
            upload.environment, upload.moodDirectory, upload.moodImageRemaps);
    upload.speedWeatherFamily = (*upload.moodEnvironment) == "Alpine" ||
            (*upload.moodEnvironment) == "Speed" || (*upload.moodEnvironment) == "Rally";
    const bool islandWeatherFamily = (*upload.moodEnvironment) == "Island" ||
            (*upload.moodEnvironment) == "Bay" || (*upload.moodEnvironment) == "Coast";
    const std::string weatherPath = (*upload.moodEnvironment) == "Stadium"
            ? "Clouds\\MotionManagerWeathers\\DayTime."
              "MotionManagerWeathers.Gbx"
            : upload.speedWeatherFamily
                    ? "Speed\\MotionManagerWeathers\\SpeedDayTime."
                      "MotionManagerWeathers.Gbx"
                    : islandWeatherFamily
                            ? "Island\\MotionManagerWeathers\\IslandDayTime."
                              "MotionManagerWeathers.Gbx"
                            : std::string{};
    std::vector<unsigned char> weatherBytes;
    mood_.cloudFunction = {};
    if (std::any_of(scene_->instances.begin(), scene_->instances.end(),
                    [](const auto &instance) { return instance.dynamicCloud; })) {
        const std::string cloudPath = (*upload.moodEnvironment) +
                "\\Media\\Moods\\" + upload.moodName + "\\Clouds.FuncClouds.Gbx";
        std::vector<unsigned char> cloudBytes;
        if (!ExtractInstalledPackFile(upload.files, (*upload.moodEnvironment).c_str(),
                                      cloudPath.c_str(), &cloudBytes) ||
            !forevervalidator::config::DecodeCloudFunctionGbx(
                    cloudBytes.data(), cloudBytes.size(), &mood_.cloudFunction)) {
            if (upload.error != nullptr) {
                *upload.error = "installed cloud function could not be decoded from " +
                        cloudPath;
            }
            return false;
        }
    }
    water_.fogDayTime = upload.directionalState.imageSampleU;
    DecorationWeatherFogCycle weatherCycle;
    DecorationWeatherFog weatherFog;
    if (weatherPath.empty() ||
        !ExtractInstalledPackFile(
                upload.files, (*upload.moodEnvironment).c_str(), weatherPath.c_str(),
                &weatherBytes) ||
        !DecodeDecorationWeatherFogGbx(
                weatherBytes.data(), weatherBytes.size(), &weatherCycle) ||
        !ComputeDecorationWeatherFog(
                weatherCycle, upload.directionalState.imageSampleU, &weatherFog)) {
        if (upload.error != nullptr) {
            *upload.error = "installed weather fog could not be decoded from " +
                    weatherPath;
        }
        return false;
    }
    mutableScene->fog = sandbox::PhysicsSandboxRenderFog{
            {weatherFog.color[0], weatherFog.color[1], weatherFog.color[2]},
            weatherFog.start, weatherFog.end, weatherFog.density,
            weatherFog.flags};
    if (!forevervalidator::config::DecodeWeatherLightImagesGbx(
                weatherBytes.data(), weatherBytes.size(), weatherPath, &upload.weatherImages)) {
        if (upload.error != nullptr) *upload.error = "could not decode weather light image references: " + weatherPath;
        return false;
    }
    mood_.directionalBodyHalfAngle = upload.weatherImages.moonHalfAngle;
    directionalFlare_.halfAngle = upload.weatherImages.sunHalfAngle;
    std::array<float, 3> moodFogColor{};
    if (LoadTgaWrappedSample(
                upload.moodDirectory / "CloudsMinColor.tga",
                upload.directionalState.imageSampleU,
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
                     upload.directionalState.imageSampleU,
                     weatherFog.color[0], weatherFog.color[1],
                     weatherFog.color[2], weatherFog.start, weatherFog.end,
                     weatherFog.density, weatherFog.flags,
                     weatherPath.c_str());
    }
    const assets::GameFile neutralCloudPath =
            moodRoot / ((*upload.moodEnvironment) + "FXCloudsNight.dds");
    cloudFileGenKind_ = ~0u;
    bool cloudMipmapped = true;
    const std::string cloudBitmapPath = (*upload.moodEnvironment) + "\\Media\\Moods\\" +
            upload.moodName + "\\Clouds.Texture.Gbx";
    std::vector<unsigned char> cloudBitmapBytes;
    if (ExtractInstalledPackFile(upload.files, (*upload.moodEnvironment).c_str(),
                                cloudBitmapPath.c_str(), &cloudBitmapBytes)) {
        upload.moodCloudBitmap = DecodeBitmapRenderArchive(
                cloudBitmapBytes.data(), static_cast<u32>(cloudBitmapBytes.size()),
                cloudBitmapPath.c_str());
        if (upload.moodCloudBitmap && upload.moodCloudBitmap->fileGen) {
            cloudFileGenKind_ = upload.moodCloudBitmap->fileGen->kind;
        }
        if (upload.moodCloudBitmap) {
            cloudMipmapped = NativeWorldBitmapUsesMipMaps(
                    upload.moodCloudBitmap->bitmapClassId, upload.moodCloudBitmap->archivedFlags4c);
        }
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr, "mood cloud bitmap=%s decoded=%u generator=%u mipmapped=%u\n",
                         cloudBitmapPath.c_str(), upload.moodCloudBitmap.has_value(),
                         cloudFileGenKind_, cloudMipmapped);
        }
    }
    const std::string fallbackCloudImage = (*upload.moodEnvironment) + "\\Media\\Moods\\" +
            (*upload.moodEnvironment) + (mood_.isNight && neutralCloudPath.Exists()
                    ? "FXCloudsNight.dds" : "FXClouds.dds");
    const std::string cloudImage = std::string(NativeMoodCloudImageSourcePath(
            upload.moodCloudBitmap ? upload.moodCloudBitmap->imagePlainPath : std::string{}, fallbackCloudImage));
    const assets::GameFile cloudPath = InstalledPath(upload.files, cloudImage);
    std::vector<unsigned char> cloudBytes;
    const std::string cloudPack = cloudImage.substr(0u, cloudImage.find('\\'));
    const bool cloudRead = ReadFileBytes(cloudPath, &cloudBytes) ||
            ExtractInstalledPackFile(upload.files, cloudPack.c_str(), cloudImage.c_str(), &cloudBytes);
    // The replacement bitmap owns mipmapping, not its DefaultClouds template
    // or the number of levels stored in the replacement DDS.
    if (!cloudRead || !UploadDdsBytes(*gpu_, cloudBytes, false, &sceneTextures_.cloudTexture, 0u)) {
        if (upload.error != nullptr) {
            *upload.error = "installed mood cloud lighting could not be loaded from " +
                    cloudPath.string();
        }
        return false;
    }
    // The scene permutations retain the complete mood resource, but the
    // active vehicle PC3 keeper materializes launcher-quality mip 3 as a
    // separate 64-square, seven-level texture. Rebase that mip chain so its
    // implicit derivatives and reported level zero match the native draw.
    if (!UploadDdsBytes(*gpu_, cloudBytes, false, &sceneTextures_.vehicleCloudTexture,
                        options_.textureMipSkipCount, false, true)) {
        if (upload.error != nullptr) {
            *upload.error =
                    "installed vehicle cloud lighting could not be loaded from " +
                    cloudPath.string();
        }
        return false;
    }
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    gpu_->DestroyTexture(sceneTextures_.nativeCloudTexture);
    sceneTextures_.nativeCloudTexture = 0u;
    const auto cloudFourCc = ReadU32Le(cloudBytes, 84u);
    if (cloudFourCc == 0x31545844u || cloudFourCc == 0x33545844u || cloudFourCc == 0x35545844u) {
        // Authored programs consume the original coordinates. DDS_InvertY
        // changes compressed rows before upload, including the narrow mips.
        UploadDdsBytes(*gpu_, cloudBytes, false, &sceneTextures_.nativeCloudTexture, 0u, false, false, true);
        if (sceneTextures_.nativeCloudTexture != 0u && !cloudMipmapped) {
            gpu_->Tex(sceneTextures_.nativeCloudTexture).baseLevel = static_cast<std::uint32_t>(0);
            gpu_->Tex(sceneTextures_.nativeCloudTexture).maxLevel = static_cast<std::uint32_t>(0);
            gpu_->Sampling(sceneTextures_.nativeCloudTexture).minFilter = VK_FILTER_LINEAR; gpu_->Sampling(sceneTextures_.nativeCloudTexture).mipmaps = false;
        }
    }
#endif
    if (!cloudMipmapped) {
        // CDx9TextureKeeper::Create (00966c60) exposes one level when the
        // remapped bitmap's bit 20 is clear; RecordSamplerStates disables
        // mip filtering. Keep any additional DDS levels inaccessible.
        gpu_->Tex(sceneTextures_.cloudTexture).baseLevel = static_cast<std::uint32_t>(0);
        gpu_->Tex(sceneTextures_.cloudTexture).maxLevel = static_cast<std::uint32_t>(0);
        gpu_->Sampling(sceneTextures_.cloudTexture).minFilter = VK_FILTER_LINEAR; gpu_->Sampling(sceneTextures_.cloudTexture).mipmaps = false;
    }
    // The installed DefaultClouds sampler is repeat-addressed. Generated
    // world UVs routinely cross the unit boundary; clamping them darkens
    // every consumer with the DDS edge row instead of the wrapped texel.
    gpu_->Sampling(sceneTextures_.cloudTexture).addressU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    gpu_->Sampling(sceneTextures_.cloudTexture).addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    // The live GradientV replacement is a 256x256, nine-level resource even
    // though the global launcher quality requests three skipped mips. The
    // weather path retains the 1024-square TGA's mip 2 as its physical base.
    mood_.skyHasColorTexture = UploadTga(*gpu_, 
            upload.moodDirectory / "SkyColor.tga", true,
            &sceneTextures_.skyColorTexture, std::min(options_.textureMipSkipCount, 2u));
    std::array<float, 3> skyCloudsMin{};
    std::array<float, 3> skyCloudsMax{};
    const auto loadInstalledColorImage = [&]
            (const char *plainPath, std::array<float, 3> *colorOut) {
        std::vector<unsigned char> bytes;
        return ExtractInstalledPackFile(
                       upload.files, (*upload.moodEnvironment).c_str(), plainPath,
                       &bytes) &&
               DecodeTgaWrappedSample(
                       bytes, upload.directionalState.imageSampleU, colorOut);
    };
    // CMotionManagerWeathers reads these two images through the DayTime
    // GameSkin, which remaps them to the Day mood's CloudsMin/MaxColor
    // day-cycle images whatever the map's mood (a track mod may replace
    // them); the Sky images are the fallback. The map mood's own loose
    // cloud color files are not used here.
    const assets::GameFile dayMoodDirectory = moodRoot / "Day";
    if (LoadTgaWrappedSample(dayMoodDirectory / "CloudsMinColor.tga",
                             upload.directionalState.imageSampleU, &skyCloudsMin) &&
        LoadTgaWrappedSample(dayMoodDirectory / "CloudsMaxColor.tga",
                             upload.directionalState.imageSampleU, &skyCloudsMax)) {
        std::copy(skyCloudsMin.begin(), skyCloudsMin.end(), mood_.skyCloudsMin);
        std::copy(skyCloudsMax.begin(), skyCloudsMax.end(), mood_.skyCloudsMax);
    } else if (loadInstalledColorImage(
                "Sky\\Media\\Texture\\Image\\CloudsMinRGBCloudy.tga",
                &skyCloudsMin) &&
        loadInstalledColorImage(
                "Sky\\Media\\Texture\\Image\\CloudsMaxRGBCloudy.tga",
                &skyCloudsMax)) {
        std::copy(skyCloudsMin.begin(), skyCloudsMin.end(), mood_.skyCloudsMin);
        std::copy(skyCloudsMax.begin(), skyCloudsMax.end(), mood_.skyCloudsMax);
    }
    return true;
}

// The sky's colors and whether a panorama or color texture draws it.
bool Renderer::LoadSkyColors(SceneUpload &upload) {
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr, "sky clouds min=%g,%g,%g max=%g,%g,%g sample=%g\n",
                     mood_.skyCloudsMin[0], mood_.skyCloudsMin[1], mood_.skyCloudsMin[2],
                     mood_.skyCloudsMax[0], mood_.skyCloudsMax[1], mood_.skyCloudsMax[2],
                     upload.directionalState.imageSampleU);
    }
    const bool hasSkyPanorama = UploadDds(*gpu_, 
            upload.moodDirectory / "SkyPanoramic.dds", true,
            &sceneTextures_.skyTexture, options_.textureMipSkipCount);
    UploadDds(*gpu_, 
            upload.moodDirectory / "SkyCeiling.dds", true,
            &sceneTextures_.skyCeilingTexture, options_.textureMipSkipCount);
    if (!hasSkyPanorama && !mood_.skyHasColorTexture) {
        if (upload.error != nullptr) {
            *upload.error = "installed mood sky could not be loaded from " +
                    upload.moodDirectory.string();
        }
        return false;
    }
    if (CACHED_GETENV("FOREVERVIEWER_CAPTURE_EMBEDDED_CONTROLS") != nullptr) {
        std::fprintf(stderr, "begin installed HUD archive decode\n");
    }
    if (!LoadInstalledRaceHudControlModel(
                upload.files, &raceHudControlModel_,
                &raceHudMasterTextScale_, upload.error)) {
        return false;
    }
    return true;
}

// FOREVERVIEWER_DUMP_HUD_CONTROLS, FOREVERVIEWER_DUMP_HUD_FONT: the race
// HUD's controls and font as installed.
void Renderer::DumpHudControls() {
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
}

// The light map's mood (the environment's, else the mood's).
bool Renderer::LoadLightMapMood(SceneUpload &upload) {
    std::vector<unsigned char> lightMapMoodBytes;
    std::string lightMapMoodError;
    const bool hasEnvironmentLightMapMood = ExtractInstalledLightMapMood(
            upload.files, (*upload.moodEnvironment), upload.moodName, &lightMapMoodBytes);
    // CHmsPackLightMap constructs a default CHmsPackLightMapMood when the
    // environment pack has no serialized mood asset. The six legacy packs
    // use that path; Stadium supplies an explicit override.
    if (hasEnvironmentLightMapMood &&
        !forevervalidator::config::DecodeLightMapMoodGbx(
            lightMapMoodBytes.data(), lightMapMoodBytes.size(),
            &upload.lightMapMood, &lightMapMoodError)) {
        if (upload.error != nullptr) {
            *upload.error = "installed light-map mood could not be decoded";
            if (!lightMapMoodError.empty()) *upload.error += ": " + lightMapMoodError;
        }
        return false;
    }
    mood_.lightGenScaleTrans[0] = upload.lightMapMood.ambientMaximum -
            upload.lightMapMood.ambientMinimum;
    mood_.lightGenScaleTrans[1] = upload.lightMapMood.directionalScale;
    mood_.lightGenScaleTrans[2] = 0.0f;
    mood_.lightGenScaleTrans[3] = upload.lightMapMood.ambientMinimum;
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr,
                     "light-map mood render=%g,%g ambient=%g,%g "
                     "directional=%g constant=%g,%g,%g,%g\n",
                     upload.lightMapMood.ambientRenderScale,
                     upload.lightMapMood.directionalRenderScale,
                     upload.lightMapMood.ambientMinimum,
                     upload.lightMapMood.ambientMaximum,
                     upload.lightMapMood.directionalScale,
                     mood_.lightGenScaleTrans[0], mood_.lightGenScaleTrans[1],
                     mood_.lightGenScaleTrans[2], mood_.lightGenScaleTrans[3]);
    }
    // The native RACE viewport presents its race target directly. The default
    // A01 start sequence does not attach DepthOfFieldMRT to this viewport;
    // its low-resolution map textures must not be mistaken for a scene blur.
    depthOfField_.enabled = false;
    return true;
}

// The SceneFx depth of field's settings.
bool Renderer::LoadDepthOfField(SceneUpload &upload) {
    if (depthOfField_.enabled) {
        std::vector<unsigned char> depthOfFieldBytes;
        forevervalidator::effects::DepthOfFieldConfig depthOfField;
        std::string depthOfFieldError;
        if (!ExtractInstalledPackFile(
                    upload.files, "Game",
                    "Effects\\SceneFx\\DepthOfFieldMRT.SceneFx.Gbx",
                    &depthOfFieldBytes) ||
            !forevervalidator::effects::DecodeDepthOfFieldGbx(
                    depthOfFieldBytes.data(), depthOfFieldBytes.size(),
                    &depthOfField, &depthOfFieldError)) {
            if (upload.error != nullptr) {
                *upload.error = "installed depth-of-field effect could not be decoded";
                if (!depthOfFieldError.empty()) {
                    *upload.error += ": " + depthOfFieldError;
                }
            }
            return false;
        }
        depthOfField_.focusDistance = depthOfField.focusDistance;
        // The race intro activates this node through
        // CGameCtnMediaBlockFxBlurDepth. Its SKeyVal::Reset value replaces
        // CSceneFxDepthOfField+100 (LensSize) with 1.5; the SceneFx
        // constructor's unarchived 3.0 is only the inactive-node default.
        depthOfField_.focalBlur = 1.5f;
        // DOF_MultiRT has twelve FilterTaps. FxRender uploads MaxCoC as the
        // serialized CoC scale times that fixed tap count and the base scene
        // effect intensity.
        constexpr float MultiRtDepthBlurTapCount = 12.0f;
        depthOfField_.maximumCoc =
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
                         depthOfField_.maximumCoc);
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
    return true;
}

// The Colors effect and its tile, and the SceneFx graph's binding.
bool Renderer::LoadColorsAndSceneFx(SceneUpload &upload) {
    std::vector<unsigned char> colorsTileBytes;
    forevervalidator::effects::ColorsConfig colors;
    std::string colorsError;
    if (!LoadInstalledColorsEffect(
                upload.files, &sceneFxArchive_, &colors,
                &colorsMaterialDeviceWords_, &colorsError) ||
        !colors.enabled ||
        !ExtractInstalledPackFile(
                upload.files, "Game",
                "Effects\\Media\\Texture\\Image\\ColorsTile.tga",
                &colorsTileBytes)) {
        if (upload.error != nullptr) {
            *upload.error = "installed Colors effect could not be decoded";
            if (!colorsError.empty()) {
                *upload.error += ": " + colorsError;
            }
        }
        return false;
    }
    const std::optional<TgaFormat::RgbaImage> colorsTile =
            TgaFormat::DecodeRgba(
                    colorsTileBytes.data(), colorsTileBytes.size());
    if (!colorsTile || colorsTile->width == 0u ||
        colorsTile->height == 0u) {
        if (upload.error != nullptr) {
            *upload.error = "installed ColorsTile image could not be decoded";
        }
        return false;
    }
    colorsTile_.spatialScale = colors.cameraVerticalInput;
    colorsTile_.weightRange = colors.tileWeightRange;
    colorsTile_.weight = colors.tileWeight;
    colorsTile_.channelRanges = colors.tileChannelRanges;
    colorsTile_.width = colorsTile->width;
    colorsTile_.height = colorsTile->height;
    colorsTile_.pixels = colorsTile->pixels;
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
            active = options_.colorsEffectsEnabled;
            break;
        case NativeSceneFxEffectKind::Bloom:
            active = options_.bloomEnabled;
            break;
        case NativeSceneFxEffectKind::DepthOfField:
            active = depthOfField_.enabled;
            break;
        default:
            break;
        }
        // Instance ids are exact values: no scene effect runs over them.
        sceneFxActivity.push_back(options_.postEffectsEnabled && active && !RenderDiagnostics::Get().instanceIds);
    }
    auto sceneFxBinding = NativeSceneFxBuildRuntimeGraph(
            sceneFxArchive_.archive.graph, sceneFxActivity);
    if (!sceneFxBinding.Complete() ||
        !sceneFxBinding.runtime.BindSceneAllInputs().Complete()) {
        if (upload.error != nullptr) {
            *upload.error = "installed Scene-FX graph could not bind renderer activity";
        }
        return false;
    }
    sceneFxRuntime_ = std::move(sceneFxBinding.runtime);
    if (RenderDiagnostics::Get().diagnostics) {
        const auto callback = sceneFxRuntime_.CallbackNode();
        std::fprintf(stderr,
                     "scene fx binding post=%d requestedColors=%d requestedBloom=%d callback=%d route=",
                     options_.postEffectsEnabled ? 1 : 0, options_.colorsEffectsEnabled ? 1 : 0,
                     options_.bloomEnabled ? 1 : 0,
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
    return true;
}

// The sun's and moon's flare bitmaps.
bool Renderer::LoadDirectionalFlares(SceneUpload &upload) {
    const auto loadDirectionalBitmap = [&](const std::string &path, std::uint32_t *texture) {
        if (path.empty()) return true;
        const auto read = [&](const std::string &name, std::vector<unsigned char> *bytes) {
            if (ReadFileBytes(InstalledPath(upload.files, name), bytes)) return true;
            if (ExtractInstalledPackFile(upload.files, (*upload.moodEnvironment).c_str(), name.c_str(), bytes) ||
                    ExtractInstalledPackFile(upload.files, "Game", name.c_str(), bytes)) return true;
            const std::string root = name.substr(0, name.find('\\'));
            return upload.files.Exists(assets::Area::Packs, root + ".pak") &&
                    ExtractInstalledPackFile(upload.files, root.c_str(), name.c_str(), bytes);
        };
        std::vector<unsigned char> bytes;
        if (!read(path, &bytes)) return false;
        const auto bitmap = DecodeBitmapRenderArchive(bytes.data(), bytes.size(), path.c_str());
        if (!bitmap || !read(bitmap->imagePlainPath, &bytes)) return false;
        return UploadDdsBytes(*gpu_, bytes, true, texture, options_.textureMipSkipCount);
    };
    const bool loadedDirectionalFlares =
            loadDirectionalBitmap(upload.weatherImages.sunFlare, &sceneTextures_.sunFlareTexture) &&
            loadDirectionalBitmap(upload.weatherImages.moonSprite, &sceneTextures_.moonFlareTexture);
    if (!loadedDirectionalFlares) {
        if (upload.error != nullptr) {
            *upload.error = "installed directional-light flare textures could not be "
                     "loaded from the packs";
        }
        return false;
    }
    for (const std::uint32_t flareTexture :
         {sceneTextures_.sunFlareTexture, sceneTextures_.moonFlareTexture}) {
        if (flareTexture == 0u) continue;
        gpu_->Sampling(flareTexture).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(flareTexture).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
    return true;
}

// The viewport's default lens flare and the vehicle's shadow projector.
bool Renderer::LoadDefaultFlareAndVehicleProjector(SceneUpload &upload) {
    // CVisionViewportDx9 loads resource 0x40000019 for its default lens-flare
    // bitmap. Resource.pak supplies that built-in as WhiteFlare1.Texture.gbx,
    // whose image is WhiteFlare1.tga. It is distinct from the directional
    // sky sun sprite above.
    if (!ExtractInstalledPackFile(
                upload.files, "Resource",
                "Media\\Texture\\Image\\WhiteFlare1.tga",
                &upload.defaultFlareBytes) ||
        !UploadTgaBytes(*gpu_, upload.defaultFlareBytes, true, &sceneTextures_.defaultFlareTexture,
                        options_.textureMipSkipCount)) {
        if (upload.error != nullptr) {
            *upload.error = "installed viewport default lens flare could not be "
                     "loaded from the packs";
        }
        return false;
    }
    gpu_->Sampling(sceneTextures_.defaultFlareTexture).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    gpu_->Sampling(sceneTextures_.defaultFlareTexture).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    const std::unordered_map<std::string, std::string> shadowNames{
            {"Stadium", "Stadium"}, {"Alpine", "Snow"},
            {"Speed", "Speed"}, {"Rally", "Rally"},
            {"Island", "Sport"}, {"Bay", "Bay"},
            {"Coast", "Coast"}};
    const auto shadowName = shadowNames.find(upload.vehicleEnvironment);
    if (shadowName != shadowNames.end()) {
        // Native applies the configured texture-quality skip to the vehicle
        // projector and samples the resulting DXT1 resource with
        // D3DSAMP_SRGBTEXTURE disabled. Keep the mask in its stored color
        // space: decoding it as sRGB makes its multiplicative penumbra much
        // too dark.
        if (UploadDds(*gpu_, 
                    upload.gameData / "Vehicles" / "Media" / "Texture" / "Image" /
                            (shadowName->second + "CarShadowProj.dds"),
                    false, &sceneTextures_.vehicleProjectorTexture, options_.textureMipSkipCount)) {
            const auto sampler = NativeVehicleProjectorSampler();
            vk::SamplerDesc &projector = gpu_->Sampling(sceneTextures_.vehicleProjectorTexture);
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
    gpu_->DestroyTexture(sceneTextures_.headlightTexture);
    sceneTextures_.headlightTexture = 0u;
    return true;
}

// The vehicle headlight projector's bitmap.
void Renderer::LoadHeadlightProjector(SceneUpload &upload) {
    for (const auto &light : scene_->lights) {
        if (!light.dynamicVehicle || light.type != sandbox::PhysicsSandboxRenderLightType::Frustum ||
            light.frustumOrthographic || light.projectorBitmapPath.empty()) continue;
        std::vector<unsigned char> bitmapBytes;
        if (!ExtractInstalledPackFile(upload.files, upload.vehicleEnvironment.c_str(), light.projectorBitmapPath.c_str(), &bitmapBytes) &&
            !ExtractInstalledPackFile(upload.files, "Game", light.projectorBitmapPath.c_str(), &bitmapBytes) &&
            !ExtractInstalledPackFile(upload.files, upload.environment.c_str(), light.projectorBitmapPath.c_str(), &bitmapBytes)) break;
        const auto bitmap = DecodeBitmapRenderArchive(bitmapBytes.data(), bitmapBytes.size(),
                                                      light.projectorBitmapPath.c_str());
        if (!bitmap || bitmap->imagePlainPath.empty()) break;
        std::vector<unsigned char> imageBytes;
        if (!ReadFileBytes(InstalledPath(upload.files, bitmap->imagePlainPath), &imageBytes) &&
            !ExtractInstalledPackFile(upload.files, upload.vehicleEnvironment.c_str(), bitmap->imagePlainPath.c_str(), &imageBytes) &&
            !ExtractInstalledPackFile(upload.files, "Game", bitmap->imagePlainPath.c_str(), &imageBytes)) break;
        if (UploadDdsBytes(*gpu_, imageBytes, false, &sceneTextures_.headlightTexture, options_.textureMipSkipCount)) {
            vk::SamplerDesc &sampling = gpu_->Sampling(sceneTextures_.headlightTexture);
            sampling.addressU = sampling.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            sampling.minFilter = sampling.magFilter = VK_FILTER_LINEAR;
            sampling.mipmaps = true;
            sampling.mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        }
        break;
    }
}

// The vehicle lights' flare texture.
void Renderer::LoadVehicleFxFlare(SceneUpload &upload) {
    UploadDds(*gpu_, upload.gameData / "Vehicles" / "Media" / "Texture" / "Image" /
                      "VehicleFXFlare.dds",
              true, &vehicleFlare_.texture, options_.textureMipSkipCount);
    if (vehicleFlare_.texture != 0u) {
        gpu_->Sampling(vehicleFlare_.texture).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(vehicleFlare_.texture).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
}

// The mood's environment cube.
bool Renderer::LoadMoodEnvironmentCube(SceneUpload &upload) {
    // The active texture-quality setting materializes the native vehicle
    // EnvCubic at 32 square from its authored 256-square base. Keep the
    // quality-selected skip here (three levels in the reference config); the
    // captured sampler starts at level zero of that physical resource.
    const std::uint32_t deferredEnvironmentCubeMipSkip =
            options_.textureMipSkipCount;
    if (!UploadDdsCube(*gpu_, upload.moodDirectory / "EnvCubic.dds", true,
                       &sceneTextures_.environmentTexture,
                       deferredEnvironmentCubeMipSkip) &&
        !UploadDdsCube(*gpu_, upload.moodDirectory / "EnvCubicPC1.dds", true,
                       &sceneTextures_.environmentTexture,
                       deferredEnvironmentCubeMipSkip)) {
        if (upload.error != nullptr) {
            *upload.error = "installed mood environment cube could not be loaded from " +
                    upload.moodDirectory.string();
        }
        return false;
    }
    return true;
}

bool Renderer::LoadSceneConfigMoodAndSky(SceneUpload &upload) {
    if (!ApplySceneSystemConfig(upload)) return false;
    ConfigureScenePostEffectsAndLightMap(upload);
    if (!LoadMoodWeatherAndClouds(upload)) return false;
    if (!LoadSkyColors(upload)) return false;
    DumpHudControls();
    if (!LoadLightMapMood(upload)) return false;
    if (!LoadDepthOfField(upload)) return false;
    if (!LoadColorsAndSceneFx(upload)) return false;
    if (!LoadDirectionalFlares(upload)) return false;
    if (!LoadDefaultFlareAndVehicleProjector(upload)) return false;
    LoadHeadlightProjector(upload);
    LoadVehicleFxFlare(upload);
    if (!LoadMoodEnvironmentCube(upload)) return false;
    return true;
}

// The mood's environment and ambient cubes, its directional and ambient
// lights, and the interface's textures (HUD, fonts, avatar).
bool Renderer::LoadSceneEnvironmentAndHud(SceneUpload &upload) {
    constexpr std::uint32_t DeferredAmbientCubeMipSkip = 0u;
    // World reflections start at level 3 of the environment cube (see the
    // world draws), which samples as this copy of those levels does: a draw
    // binding it does not change the cube's base level, which the GL takes
    // as a change of every draw's texture state.
    sceneTextures_.environmentTextureFromLevel3 = CopyCubeLevels(*gpu_, sceneTextures_.environmentTexture, 3);
    // Mode-5's sampler is named EnvCubicSoft in the shader source, but its
    // live t4 resource matches EnvCubicSpecA byte-for-byte after decoding.
    // Keep it separate because the vehicle sampler intentionally starts at
    // mip 5 of plain EnvCubic.
    if (!UploadDdsCube(*gpu_, upload.moodDirectory / "EnvCubicSpecA.dds", true,
                       &sceneTextures_.materialEnvironmentTexture)) {
        if (upload.error != nullptr) {
            *upload.error = "installed mood material environment cube could not be loaded from " +
                    upload.moodDirectory.string();
        }
        return false;
    }
    // Stadium and Highlands ship a viewport-level EnvCubicSoft override.
    // The six original United environments do not: their mode-5 materials
    // retain the cube referenced by the material itself. Keep zero here so
    // the draw-time selection falls through to that authored texture rather
    // than rejecting an otherwise complete installed mood.
    UploadDdsCube(*gpu_, upload.moodDirectory / "EnvCubicSoft.dds", true,
                  &sceneTextures_.softEnvironmentTexture);
    if (!UploadDdsCube(*gpu_, upload.moodDirectory / "AmbCubeP.dds", false,
                       &sceneTextures_.ambientCubeTexture, DeferredAmbientCubeMipSkip) &&
        !UploadDdsCube(*gpu_, upload.moodDirectory / "AmbCube.dds", false,
                       &sceneTextures_.ambientCubeTexture, DeferredAmbientCubeMipSkip)) {
        if (upload.error != nullptr) {
            *upload.error = "installed mood ambient cube could not be loaded from " +
                    upload.moodDirectory.string();
        }
        return false;
    }
    if (sceneTextures_.skyTexture != 0u) {
        gpu_->Sampling(sceneTextures_.skyTexture).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
    if (sceneTextures_.skyCeilingTexture != 0u) {
        gpu_->Sampling(sceneTextures_.skyCeilingTexture).addressU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        gpu_->Sampling(sceneTextures_.skyCeilingTexture).addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    }
    std::array<float, 3> sun{};
    std::array<float, 3> moon{};
    std::array<float, 3> ambient{};
    const std::string weatherEnvironment = upload.speedWeatherFamily
            ? "Speed" : "Island";
    const auto loadMoodLight = [&](const char *localName,
                                   const char *weatherSuffix,
                                   std::array<float, 3> *colorOut) {
        if ((*upload.moodEnvironment) != "Stadium") {
            const assets::GameFile weatherPath = upload.gameData /
                    weatherEnvironment / "Media" / "Texture" / "Image" /
                    (weatherEnvironment + "FXLight" + weatherSuffix +
                     "Sunny.tga");
            if (LoadTgaWrappedSample(
                        weatherPath, upload.directionalState.imageSampleU,
                        colorOut)) {
                return true;
            }
            const std::string plainPath = weatherEnvironment +
                    "\\Media\\Texture\\Image\\" + weatherEnvironment +
                    "FXLight" + weatherSuffix + "Sunny.tga";
            std::vector<unsigned char> bytes;
            if (ExtractInstalledPackFile(
                           upload.files, (*upload.moodEnvironment).c_str(),
                           plainPath.c_str(), &bytes) &&
                   DecodeTgaWrappedSample(
                           bytes, upload.directionalState.imageSampleU, colorOut)) {
                return true;
            }
        }
        return LoadTgaWrappedSample(
                upload.moodDirectory / localName,
                upload.directionalState.imageSampleU, colorOut);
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
        if (upload.error != nullptr) {
            *upload.error = "installed mood light color images could not be sampled "
                    "from " + upload.moodDirectory.string();
        }
        return false;
    }
    mood_.directionalLightCastsShadows =
            DecorationMoodDirectionalLightCastsShadows(sun, moon);
    const bool moonDominant = !mood_.directionalLightCastsShadows;
    const std::array<float, 3> &direct = moonDominant ? moon : sun;
    const auto directionalPresentation = NativeDirectionalPresentationFor(upload.directionalState.phase,
            moonDominant, !upload.weatherImages.sunFlare.empty(), !upload.weatherImages.moonSprite.empty());
    mood_.directionalBodyEnabled = directionalPresentation.body;
    directionalFlare_.enabled = directionalPresentation.flare;
    // UpdateAsync uses the optional weather +0x84 image, otherwise sun, even
    // when the separate directional-light dominance test has selected moon.
    std::array<float, 3> doubleSided = sun;
    std::string ambientImagePath = upload.weatherImages.ambient;
    std::string doubleSidedImagePath = upload.weatherImages.doubleSided;
    {
        DecorationMoodSkinRemap moodSkin;
        std::shared_ptr<const CPlugFilePack> openedMoodPack;
        if (!DecodeDecorationMoodSkinRemapGbx(
                    upload.decorationMoodBytes.data(), upload.decorationMoodBytes.size(), &moodSkin) ||
                !(openedMoodPack = OpenInstalledPack(
                          upload.files, (*upload.moodEnvironment), (*upload.moodEnvironment)))) {
            if (upload.error != nullptr) *upload.error = "could not load weather light image pack: " + (*upload.moodEnvironment);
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
        const auto skinReference = std::find_if(upload.moodReferences.externalReferences.begin(),
                upload.moodReferences.externalReferences.end(), [&moodSkin](const auto &reference) {
                    return reference.nodeIndex == moodSkin.skinReference.Index();
                });
        if (skinReference != upload.moodReferences.externalReferences.end()) {
            std::string skinPath;
            ByteBuffer skinBytes;
            if (!upload.moodReferences.ResolvePlainPathForReference(upload.decorationMoodPath, *skinReference, &skinPath) ||
                    !extractImageOrSkin(skinPath, &skinBytes) ||
                    !DecodeGameSkinRemaps(skinBytes.Data(), skinBytes.Size(), TMNF_CLASS_CPlugFileImg,
                                         moodSkin.replacementFolder, &rules)) {
                if (upload.error != nullptr) *upload.error = "could not decode weather light image remaps: " + skinPath;
                return false;
            }
        }
        const auto sampleWeatherLight = [&](std::string *path, std::array<float, 3> *color) {
            if (path->empty()) return false;
            const auto replacement = ResolveGameSkinRemapPath(moodPack, *path, rules);
            if (replacement) {
                *path = *replacement;
            } else {
                // A replacement stored under a hashed pack name (Stadium
                // Sunrise's LightAmbient) is only found by its mood path.
                const assets::GameFile installed = InstalledPath(upload.files, *path);
                const assets::GameFile moodImage = ResolveMoodImagePath(
                        *path, installed, upload.moodDirectory, upload.moodImageRemaps, false);
                if (!(moodImage == installed) && LoadTgaWrappedSample(
                            moodImage, upload.directionalState.imageSampleU, color)) {
                    *path = moodImage.string();
                    return true;
                }
            }
            ByteBuffer imageBytes;
            return LoadTgaWrappedSample(InstalledPath(upload.files, *path), upload.directionalState.imageSampleU, color) ||
                    (extractImageOrSkin(*path, &imageBytes) && DecodeTgaWrappedSample(
                            std::vector<unsigned char>(imageBytes.Data(), imageBytes.Data() + imageBytes.Size()),
                            upload.directionalState.imageSampleU, color));
        };
        // GxLight_SetColorFromImage (00572010) sets ambient base RGB and
        // intensity 1 from the weather's +0x70 FID, not an archive default.
        if (!sampleWeatherLight(&ambientImagePath, &ambient)) {
            if (upload.error != nullptr) *upload.error = "could not sample ambient weather light image: " + ambientImagePath;
            return false;
        }
        if (!doubleSidedImagePath.empty() && !sampleWeatherLight(&doubleSidedImagePath, &doubleSided)) {
            // Unsupported resources are not evidence of a native regeneration failure.
            if (upload.error != nullptr) *upload.error = "could not sample two-sided weather light image: " + doubleSidedImagePath;
            return false;
        }
    }
    directionalFlare_.parameter = upload.directionalState.initialFlareParameter;
    const auto cloudFlare = NativeDirectionalFlare::Color(
            direct, upload.directionalState.initialFlareParameter);
    for (std::size_t channel = 0u; channel < 3u; ++channel) {
        mood_.sunColor[channel] = direct[channel];
        cloudLightOcc_.color[channel] = cloudFlare[channel];
        mood_.doubleSidedLightColor[channel] = doubleSided[channel];
        mood_.ambientColor[channel] = ambient[channel];
        mood_.sunDirection[channel] = upload.directionalState.direction[channel];
    }
    // The island weathers' low sun draws no world shadow maps and no
    // occlusion pre-pass: the game's Bay, Island and Coast Sunset frames
    // (sun y 0.042, 0.047, 0.077) have neither, while the Speed weathers
    // (Alpine, Rally, Speed) and Stadium keep both at the same height (Rally
    // Sunset, y 0.077). The car's own directional shadow stays.
    const bool islandWeather = (*upload.moodEnvironment) == "Island" ||
            (*upload.moodEnvironment) == "Bay" || (*upload.moodEnvironment) == "Coast";
    lowSunWithoutWorldShadows_ = !moonDominant && islandWeather &&
            upload.directionalState.direction[1] < 0.1f;
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr, "viewer mood directional direction=%.7g,%.7g,%.7g moon=%d lowSun=%d "
                     "sun=%g,%g,%g moonColor=%g,%g,%g ambient=%g,%g,%g\n",
                     upload.directionalState.direction[0], upload.directionalState.direction[1],
                     upload.directionalState.direction[2], moonDominant ? 1 : 0,
                     lowSunWithoutWorldShadows_ ? 1 : 0, sun[0], sun[1], sun[2], moon[0], moon[1], moon[2],
                     mood_.ambientColor[0], mood_.ambientColor[1], mood_.ambientColor[2]);
    }
    if (moonDominant) {
        // CMotionManagerWeathers initializes the moon DOV from
        // normalize(0.8,-0.4,0.8); LensFlaresFindVisible places a
        // directional source along its negated axis.
        mood_.sunDirection[0] = -2.0f / 3.0f;
        mood_.sunDirection[1] = 1.0f / 3.0f;
        mood_.sunDirection[2] = -2.0f / 3.0f;
    }
    // MotionManagerWeathers setup (005fe6d0) leaves shadow group 0, the car's
    // projected sun shadow, off at shadow quality four and above while the
    // remapped time is in (0.25, 0.75): Day and Sunrise moods (0.5-0.65) leave
    // the car to the world cascades, Sunset (0.75-0.88) and Night (0.03) keep it.
    mood_.daytimeCarSunShadowOff = upload.decorationMood.remappedTime > 0.25f &&
            upload.decorationMood.remappedTime < 0.75f;
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr, "ambient weather image=%s rgb=%.9g %.9g %.9g\n",
                ambientImagePath.c_str(), ambient[0], ambient[1], ambient[2]);
        std::fprintf(stderr, "two-sided weather image=%s rgb=%.9g %.9g %.9g\n",
                doubleSidedImagePath.empty() ? "<sun>" : doubleSidedImagePath.c_str(),
                doubleSided[0], doubleSided[1], doubleSided[2]);
        std::fprintf(stderr,
                     "mood light inclination=%.6f remapped=%.6f sample=%.6f moon=%u direction=%.6f %.6f %.6f sun=%.6f %.6f %.6f ambient=%.6f %.6f %.6f shadow-generator=%u\n",
                     upload.decorationMood.solarInclinationDegrees,
                     upload.decorationMood.remappedTime,
                     upload.directionalState.imageSampleU,
                     moonDominant ? 1u : 0u,
                     mood_.sunDirection[0], mood_.sunDirection[1], mood_.sunDirection[2],
                     mood_.sunColor[0], mood_.sunColor[1], mood_.sunColor[2],
                     mood_.ambientColor[0], mood_.ambientColor[1], mood_.ambientColor[2],
                     mood_.directionalLightCastsShadows ? 1u : 0u);
    }
    upload.interfaceDirectory = upload.gameData / "Interface" / "Media";
    const assets::GameFile menuDirectory = upload.gameData / "Menu" / "Media";
    const assets::GameFile menuForeverDirectory = upload.gameData / "MenuForever" / "Media";
    sceneTextures_.unitedFontTextures.clear();
    for (std::uint32_t page = 0u; page < 15u; ++page) {
        char pageName[32]{};
        std::snprintf(pageName, sizeof(pageName), "United_%02u.dds", page);
        std::uint32_t texture = 0u;
        if (!UploadDds(*gpu_, menuDirectory / "Font" / "United_Textures" /
                               pageName,
                       true, &texture)) {
            if (upload.error != nullptr) {
                *upload.error = "installed United font page could not be loaded: " +
                        std::string(pageName);
            }
            return false;
        }
        sceneTextures_.unitedFontTextures.push_back(texture);
    }
    if (!UploadDds(*gpu_, upload.interfaceDirectory / "Font" / "Led_Textures" /
                           "Led_00.dds",
                   true, &sceneTextures_.ledFontTexture) ||
        !UploadDds(*gpu_, upload.interfaceDirectory / "Texture" / "Image" /
                           "UiBgBottom.dds",
                   true, &hud_.bottomTexture) ||
        !UploadDds(*gpu_, upload.interfaceDirectory / "Texture" / "Image" /
                           "UiBgBottomCenterRace.dds",
                   true, &hud_.raceTimerTexture,
                   std::min(options_.textureMipSkipCount, 2u)) ||
        !UploadDds(*gpu_, menuForeverDirectory / "Texture" / "Image" /
                           "321Go.dds",
                   true, &hud_.countdownTexture,
                   std::min(options_.textureMipSkipCount, 2u)) ||
        !UploadDds(*gpu_, upload.interfaceDirectory / "Texture" / "Image" /
                           "UiBgCard.dds",
                   true, &hud_.challengeTexture) ||
        !UploadDds(*gpu_, menuForeverDirectory / "Texture" / "Image" /
                           "Bgs1.dds",
                   true, &hud_.bgs1Texture) ||
        !UploadDds(*gpu_, menuForeverDirectory / "Texture" / "Image" /
                           "Icons64x64_1.dds",
                   true, &hud_.iconsTexture) ||
        !UploadDds(*gpu_, menuForeverDirectory / "Texture" / "Image" /
                           "BgsPlayerCard.dds",
                   true, &hud_.playerCardTexture) ||
        !UploadDds(*gpu_, menuForeverDirectory / "Texture" / "Image" /
                           "BgsPlayerCard2.dds",
                   true, &hud_.playerCardSecondaryTexture) ||
        !UploadDds(*gpu_, upload.interfaceDirectory / "Texture" / "Image" /
                           "SilverMedal.dds",
                   true, &sceneTextures_.silverMedalTexture) ||
        !UploadDds(*gpu_, upload.interfaceDirectory / "Texture" / "Image" /
                           "GoldMedal.dds",
                   true, &sceneTextures_.goldMedalTexture) ||
        !UploadDds(*gpu_, upload.interfaceDirectory / "Texture" / "Image" /
                           "NadeoMedal.dds",
                   true, &sceneTextures_.authorMedalTexture)) {
        if (upload.error != nullptr) {
            *upload.error = "installed race HUD textures could not be loaded";
        }
        return false;
    }
    // CPlugMaterialUserInst's interface sampler is clamp/clamp. RenderDoc
    // confirms it on the native QuadSpeed, QuadChallengeName, QuadBottom,
    // and 321Go draws. The general DDS uploader deliberately defaults to
    // wrap for world materials; carrying that default into these screen
    // quads blended the opposite texture edge into each plate boundary.
    const std::uint32_t clampedHudTextures[]{
            sceneTextures_.ledFontTexture, hud_.raceTimerTexture, hud_.countdownTexture,
            hud_.challengeTexture, hud_.bgs1Texture, hud_.iconsTexture};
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
            sceneTextures_.ledFontTexture, hud_.bottomTexture, hud_.raceTimerTexture,
            hud_.countdownTexture, hud_.challengeTexture,
            hud_.playerCardTexture, hud_.playerCardSecondaryTexture,
            sceneTextures_.silverMedalTexture, sceneTextures_.goldMedalTexture, sceneTextures_.authorMedalTexture};
    for (const std::uint32_t texture : hudTextures) {
        gpu_->Sampling(texture).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(texture).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
    const assets::GameFile resolvedAvatar =
            ResolveUserContent(upload.files, upload.avatarPath);
    if (!resolvedAvatar.empty()) {
        UploadDds(*gpu_, resolvedAvatar, true, &sceneTextures_.avatarTexture);
    }
    if (sceneTextures_.avatarTexture == 0u) {
        UploadDds(*gpu_, upload.interfaceDirectory / "Texture" / "Image" /
                          "DefaultAvatar.dds",
                  true, &sceneTextures_.avatarTexture);
    }
    vehicle_.hasVehicleVisual = std::any_of(
            scene_->instances.begin(), scene_->instances.end(),
            [](const sandbox::PhysicsSandboxRenderInstance &instance) {
                return instance.dynamicVehicle;
            });
    ReportVehicleBounds();
    return true;
}

}  // namespace foreverviewer
