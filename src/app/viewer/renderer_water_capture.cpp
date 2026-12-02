#include "app/viewer/renderer.h"
#include "app/viewer/parity_display.h"
#include "app/viewer/vehicle_particle_source.h"
#include "app/viewer/vehicle_particle_slots.h"
#include "app/viewer/frame_side_work.h"
#include "engine/resources/plug_file_img.h"
#include "engine/rendering/native_image_filter.h"
#include "engine/rendering/native_directional_flare.h"
#include "engine/rendering/native_shader_bitmap_updates.h"
#include "app/viewer/authored_prelight.h"
#include "app/viewer/authored_tselfi.h"
#include "app/viewer/authored_world_pass.h"
#include "app/viewer/draw_profile.h"
#include "app/vk/load_profile.h"
#include "app/viewer/load_parallel.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fid_parameter_types.h"
#include "app/viewer/native_bink_color.h"
#include "app/viewer/native_video_clock.h"
#include "app/viewer/native_jpeg_image.h"
#include "app/viewer/native_projector_color.h"
#include "app/viewer/native_world_sampler_desc.h"
#include "app/viewer/native_surface_sampler.h"
#include "app/viewer/native_directional_body.h"
#include "app/viewer/native_shadow_group.h"
#include "app/viewer/native_untextured_vertex_material.h"
#include "app/viewer/native_fixed_sky.h"
#include "app/viewer/native_capture_lighting.h"
#include "app/viewer/native_texture_post.h"
#include "app/viewer/native_water_stencil.h"
#include "world_frag.h"
#include "world_vert.h"
#include "engine/rendering/native_water_fog.h"
#include "app/viewer/native_normalization_cube.h"
#include "app/viewer/native_jpeg_texture.h"
#include "app/viewer/native_scene_texture.h"
#include "app/viewer/native_projector_image_gpu.h"
#include "app/viewer/native_tga_texture.h"
#include "app/viewer/native_height_normal_texture.h"
#include "app/viewer/native_height_effects_texture.h"
#include "app/viewer/native_bink_texture.h"
#include "app/viewer/native_specular_lut_texture.h"
#include "app/viewer/native_scene_target.h"
#include "app/viewer/native_camera_projection.h"
#include "app/viewer/native_visual_projection.h"
#include "app/viewer/native_main_raster.h"
#include "app/viewer/native_cloud_light_occ.h"
#include "app/viewer/native_cloud_motion.h"
#include "app/viewer/native_cloud_visibility.h"
#include "app/viewer/native_render_radix_sort.h"
#include "engine/rendering/native_sprite_geometry.h"
#include "engine/rendering/native_classic_vertex_color.h"
#include "app/viewer/native_camera_transform.h"
#include "engine/physics/geometry/geometry_helpers.h"
#include "app/viewer/native_world_local_prelight.h"
#include "app/viewer/native_world_vertex_octree.h"
#include "app/viewer/native_world_split_prelight.h"
#include "app/viewer/native_world_prelight.h"
#include "app/viewer/native_scene_fx_runtime.h"
#include "app/viewer/native_scene_fx_graph.h"
#include "app/viewer/block_skin_images.h"
#include "app/viewer/cloud_composition.h"
#include "app/viewer/native_shader_uv.h"
#include "app/viewer/native_shader_pass_samplers.h"
#include "app/viewer/native_world_sprite.h"
#include "app/viewer/native_deferred_real_queue.h"
#include "app/viewer/native_main_shader_visibility.h"
#include "app/viewer/hud_layout.h"
#include "app/viewer/native_vehicle_shadow.h"
#include "app/viewer/native_directional_shadow.h"
#include "app/viewer/native_shadow_caster_scene.h"
#include "app/viewer/standalone_lightmap_baker.h"
#include "app/viewer/standalone_lightmap_cache.h"
#include "app/viewer/native_lightmap_layout.h"
#include "app/viewer/native_packed_geometry.h"
#include "app/viewer/world_texture_units.h"
#include "app/viewer/world_packets.h"
#include "app/viewer/stadium_grass_mapping.h"
#include "app/viewer/vdep_fence.h"
#include "app/viewer/world_light_binding.h"
#include "app/viewer/water_height_normal.h"
#include "app/viewer/mood_image_binding.h"
#include "format/config/weather_light_gbx_reader.h"
#include "app/viewer/material_mood.h"
#include "app/viewer/world_fog.h"
#include "app/viewer/native_world_specular.h"
#include "app/viewer/native_water_eye.h"
#include "app/viewer/native_water_camera.h"
#include "app/viewer/native_water_plane.h"
#include "engine/rendering/native_water_geometry.h"
#include "app/viewer/native_water_coordinates.h"
#include "app/viewer/native_screen_texture.h"
#include "app/viewer/native_water_coordinates.h"
#include "app/viewer/native_water_multisample_target.h"
#include "app/viewer/native_water_targets.h"
#include "app/viewer/native_water_row_copy.h"
#include "app/viewer/native_water_resolve_shader.h"
#include "app/viewer/native_tunnel_reflection.h"
#include "app/viewer/native_water_parameters.h"
#include "app/viewer/native_bay_interior.h"
#include "app/viewer/native_shadow_cascades.h"
#include "app/viewer/native_shadow_volume.h"
#include "app/viewer/native_dxt_texture.h"
#include "app/viewer/native_dds_texture.h"
#include "app/viewer/native_vehicle_raster.h"
#include "app/viewer/vehicle_flare_composition.h"
#include "app/viewer/native_shadow_caster_cache.h"
#include "app/viewer/vehicle_flare_occlusion.h"
#include "app/viewer/vehicle_light_from_map.h"
#include "app/viewer/vehicle_particle_emitter_state.h"
#include "app/viewer/vehicle_particle_line.h"
#include "app/viewer/vehicle_particle_sprite.h"
#include "app/viewer/vehicle_particle_birth.h"
#include "app/viewer/vehicle_particle_sort.h"
#include "app/viewer/vehicle_particle_chain.h"
#include "app/viewer/native_texture_stage.h"
#include "app/viewer/particle_pass_scope.h"
#include "app/viewer/native_world_shader_constants.h"
#include "app/viewer/native_render_device.h"
#include "app/viewer/native_world_fixed_state.h"
#include "app/viewer/vehicle_particle_ring.h"
#include "app/viewer/vehicle_particle_random.h"
#include "app/viewer/vehicle_particle_birth_basis.h"
#include "app/viewer/vehicle_particle_schedule.h"
#include "app/viewer/vehicle_root_transform.h"
#include "app/viewer/hud_speed_distance.h"
#include "app/viewer/hud_timer.h"
#include "app/viewer/installed_user_content.h"
#include "app/viewer/lightmap_cache_identity.h"
#include "app/viewer/native_colors_arithmetic.h"
#include "app/viewer/scene_animation_clock.h"
#include "app/viewer/scene_adapter_time.h"
#include "app/viewer/native_colors_tile.h"
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <array>
#include <exception>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <numeric>
#include <sstream>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include "engine/rendering/native_shadow_factor.h"
#include "app/viewer/native_warp_screen.h"
#include "app/viewer/video_playback.h"
#include "format/config/system_config_display_gbx_reader.h"
#include "format/config/directional_scene_light_gbx_reader.h"
#include "engine/rendering/plug_tree_visual_mip_selection.h"
#include "format/config/light_map_cache_gbx_reader.h"
#include "format/config/points_in_sphere_gbx_reader.h"
#include "format/config/light_map_mood_gbx_reader.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/materials/skin_material_remap_catalog.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/effects/colors_gbx_reader.h"
#include "format/effects/depth_of_field_gbx_reader.h"
#include "format/materials/tga_image.h"
#include "format/materials/dds_image.h"
#include "format/materials/native_bitmap_opacity.h"
#include "format/materials/dxt1_compressor.h"
#include "format/pack/block_info_catalog/decoration_mood_lighting.h"
#include "format/pack/installed/installed_pack_session.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/static_solid_light_gbx_decoder.h"
#include "format/static_solid/static_scene_archive_loader.h"
#include "app/viewer/instance_derived_values.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/renderer_texture.h"
#include "app/viewer/renderer_water_capture.h"

namespace foreverviewer {
namespace sandbox = forevervalidator::experimental;

void Renderer::DrawWaterCapture(WaterCaptureFrame &frame, WaterCapture &capture, std::uint32_t stencilBits) {
    // The frame's state and Draw's helpers, by the names Draw gives them.
    vk::DrawState &ds = MainState();
    DrawProfile *const profile = frame.profile;
    WaterPassState &pass = frame.pass;
    const glm::mat4 *&waterCaptureViewProjection = pass.viewProjection;
    const glm::mat4 *&waterCaptureView = pass.view;
    const WaterCapture *&activeWaterCapture = pass.capture;
    int &waterCaptureWidth = pass.width, &waterCaptureHeight = pass.height;
    CPlugBitmap *&waterCaptureBitmap = pass.bitmap;
    const glm::vec3 *&waterCaptureCameraPosition = pass.cameraPosition;
    const std::array<std::uint16_t, 4u> *&waterCaptureVisibleFilters = pass.visibleFilters;
    bool &waterCaptureReflection = pass.reflection;
    bool &waterCaptureMirrored = pass.mirrored;
    bool &waterCaptureStencilMask = pass.stencilMask;
    bool &waterCaptureTopOrigin = pass.topOrigin;
    bool &waterFogPass = pass.fogPass;
    float &nativeFogStart = frame.fog.start;
    float &nativeFogEnd = frame.fog.end;
    bool &nativeFogEnabled = frame.fog.enabled;
    bool &nativeWorldFogEnabled = frame.fog.worldEnabled;
    std::array<float, 3> &packedFogColor = frame.fog.packedColor;
    auto &waterCaptureMipLevels = frame.mipLevels;
    bool &nativeWorldPassActive = frame.nativeWorldPassActive;
    auto &worldSpecial412 = frame.worldSpecial412;
    auto &drawnWaterCaptures = frame.drawnWaterCaptures;
    auto &keptWaterCaptures = frame.keptWaterCaptures;
    std::uint64_t &waterCaptureGroups = frame.waterCaptureGroups;
    const auto &mainCameraLocation = frame.mainCameraLocation;
    const auto &waterZone = frame.waterZone;
    const auto &waterPlane = frame.waterPlane;
    const auto &mainMipLevels = frame.mainMipLevels;
    auto &activeMipLevels = frame.activeMipLevels;
    const char *const forcedMipLevel = frame.forcedMipLevel;
    const std::uint32_t activeVehicleLod = frame.activeVehicleLod;
    const bool mainSceneColorPass = frame.mainSceneColorPass;
    const bool useMainMipLevels = frame.useMainMipLevels;
    const bool nativeMainRasterSupported = frame.nativeMainRasterSupported;
    const bool nativeWaterPassesSupported = frame.nativeWaterPassesSupported;
    const bool worldGpuCulling = frame.worldGpuCulling;
    const bool disableCaptureCulling = frame.disableCaptureCulling;
    const bool amortizeWaterCaptures = frame.amortizeWaterCaptures;
    const std::uint32_t keptCaptureFrames = frame.keptCaptureFrames;
    const bool waterCaptureCopies = frame.waterCaptureCopies;
    const bool reorderBackground = frame.reorderBackground;
    // Per material, whether a capture can draw one of its instances.
    std::vector<std::uint8_t> &captureDrawableMaterials = captureDrawableMaterials_;
    // The frame's lists: the scene's classification and this frame's.
    const auto &backgroundOpaque = classifiedLists_.backgroundOpaque;
    const auto &backgroundTransparent = classifiedLists_.backgroundTransparent;
    const auto &backgroundAdditive = classifiedLists_.backgroundAdditive;
    const auto &backgroundAlphaAdditive = classifiedLists_.backgroundAlphaAdditive;
    const auto &worldOpaque = classifiedLists_.worldOpaque;
    const auto &additive = classifiedLists_.additive;
    const auto &alphaAdditive = classifiedLists_.alphaAdditive;
    DrawFrameLists &frameLists = drawFrameLists_;
    auto &transparent = frameLists.transparent;
    auto &clouds = frameLists.clouds;
    auto &vehicleOpaque = frameLists.vehicleOpaque;
    auto &vehicleDistance = frameLists.vehicleDistance;
    auto &vehicleAdditive = frameLists.vehicleAdditive;
    auto &vehicleAlphaAdditive = frameLists.vehicleAlphaAdditive;
    auto &windowInstances = frameLists.windowInstances;
    const auto &parallelChunks = frame.parallelChunks;
    const auto &raceDrawEligible = frame.raceDrawEligible;
    const auto &captureOmits = frame.captureOmits;
    const auto &outsideFrustumPlanes = frame.outsideFrustumPlanes;
    const auto &drawInstance = frame.drawInstance;
    const auto &drawInstances = frame.drawInstances;
    const auto &drawInstancesAfter = frame.drawInstancesAfter;
    const auto &flushWaterMips = frame.flushWaterMips;
    const auto &publishWaterCapture = frame.publishWaterCapture;
    const auto &resetUncoveredDepth = frame.resetUncoveredDepth;
    auto &target = *capture.target;
    const auto *metadata = capture.metadata;
    const bool reflection = capture.reflection;
    const auto &baseViewProjection = capture.viewProjection;
    const glm::vec3 baseCameraPosition(capture.camera.world[9], capture.camera.world[10], capture.camera.world[11]);
    const auto baseClipPlane = NativeWaterCaptureClipPlane(metadata->waterFlags.value_or(0u),
            metadata->waterMinimumHeight.value_or(0.0f), waterPlane);
    auto clearColor = metadata->waterClearColor.value_or(0u);
    const auto *waterFogRender = capture.bitmap
            ? dynamic_cast<CPlugBitmapRenderWater *>(capture.bitmap->RenderPayload()) : nullptr;
    const auto waterFogConstants = NativeWaterFog::Load(scene_->water.has_value(),
            waterZone.position, waterZone.normal, waterZone.renderTileHeight,
            waterFogRender ? waterFogRender->FogDepthParameters()
                    : std::array<float, 2>{metadata->waterFogDepth.value_or(1.0f), 0.1f});
    const auto waterFogTextureIndex = capture.fogTextureIndex;
    const NativeWaterStencilScope stencilScope(ds);
    const bool environmentCapture = reflection && foreverviewer::NativeWaterUsesEnvironment(
            metadata->waterFlags.value_or(0u), waterGeometry_);
    std::optional<NativePlanarClear::State> planarClear;
    if (!environmentCapture && capture.bitmap != nullptr) {
        auto resources = nativeWorldResources_->Enter();
        NativePlanarClear::Context context;
        if (scene_->fog) {
            const auto &fog = *scene_->fog;
            context.fog = {{fog.color.x, fog.color.y, fog.color.z}, fog.start, fog.end, fog.flags};
        }
        context.cameraHeight = mainCameraLocation[10];
        context.waterHeight = waterZone.position[1];
        context.imageSampleU = waterFogDayTime_;
        // The retained material graph is compiled for PC3 / High above.
        // This is render quality, not the SystemConfig shader-quality index.
        context.renderQuality = PlugRenderQuality_High;
        context.stencilBits = stencilBits;
        planarClear = capture.bitmap->RenderPayload()->PreparePlanarClear(context, reflection);
        clearColor = planarClear->clearColor;
    }
    // The mip levels a capture pass draws with. Collecting them advances
    // the mip selectors' refresh state, as each native pass does.
    const auto collectCaptureMips = [&](const NativeWaterCamera &captureCamera,
                                        const std::optional<std::array<float, 4>> &clipPlane) {
        std::optional<std::vector<std::uint32_t>> levels;
        const auto *render = capture.bitmap ? capture.bitmap->RenderPayload() : nullptr;
        if (nativeWaterPassesSupported && render && worldMipRuntime_ && forcedMipLevel == nullptr &&
                NativeWaterGeometry::CaptureForcesLowMip(render->NativeFlags()[0])) {
            const NativeWorldFrustum frustum{false, capture.frustum};
            const auto planes = NativeWorldFrustumPlanes(frustum, &captureCamera.world);
            const auto inputs = BuildNativeWorldClipInputs(frustum, planes, true,
                    clipPlane ? std::vector<std::array<float, 4>>{*clipPlane}
                              : std::vector<std::array<float, 4>>{});
            const auto filter = static_cast<std::uint16_t>(
                    metadata->waterVisibleFilters[0] & metadata->waterVisibleFilters[1]);
            const auto frame = CollectNativeWorldMipFrame(worldPlaneCullScene_->grid, *worldMipRuntime_,
                    inputs.planes, filter, false,
                    {2u, inputs.nearPlane, inputs.projectionFactor, treeMipScaleZ_});
            levels = activeMipLevels;
            for (std::size_t index = 0; index < levels->size(); ++index)
                if (worldMipRuntime_->registered[index]) (*levels)[index] = frame.levels[index];
        }
        return levels;
    };
    std::vector<std::uint32_t> captureKey;
    std::vector<std::uint32_t> captureInputs;
    const auto copyAdmission = NativeWaterGeometry::AdmitCapture(stencilBits,
            metadata->waterFlags.value_or(0u), false, scene_->water.has_value(),
            waterZone.enabled != 0u, waterGeometry_,
            {mainCameraLocation[9], mainCameraLocation[10], mainCameraLocation[11]},
            waterZone.position[1], waterZone.geometryPlanes);
    const auto copyPasses = NativeWaterGeometry::CapturePasses(
            copyAdmission, nativeWaterPassesSupported && capture.bitmap != nullptr);
    const bool basePassesOnly = std::all_of(copyPasses.begin(), copyPasses.end(),
            [](const auto &pass) { return pass.stencil == UINT32_MAX; });
    if (waterCaptureCopies && !environmentCapture && capture.bitmap != nullptr && basePassesOnly) {
        const auto addKey = [&captureKey](const void *data, std::size_t size) {
            const auto *bytes = static_cast<const unsigned char *>(data);
            for (std::size_t offset = 0u; offset < size; offset += 4u) {
                std::uint32_t word = 0u;
                std::memcpy(&word, bytes + offset, std::min<std::size_t>(4u, size - offset));
                captureKey.push_back(word);
            }
        };
        const auto *render = capture.bitmap->RenderPayload();
        const std::array<std::uint32_t, 8> words{
                static_cast<std::uint32_t>(target.width), static_cast<std::uint32_t>(target.height),
                reflection, capture.bitmap->NativeFlags()[2], render->NativeFlags()[0],
                render->NativeFlags()[1], render->ShaderControl(),
                waterFogRender ? waterFogRender->WaterFlags() : 0u};
        addKey(words.data(), sizeof words);
        addKey(&waterFogConstants, sizeof waterFogConstants);
        addKey(&waterFogTextureIndex, sizeof waterFogTextureIndex);
        addKey(&planarClear->fog.color, sizeof planarClear->fog.color);
        addKey(&planarClear->fog.start, sizeof planarClear->fog.start);
        addKey(&planarClear->fog.end, sizeof planarClear->fog.end);
        addKey(&planarClear->fog.flags, sizeof planarClear->fog.flags);
        addKey(&planarClear->clearMask, sizeof planarClear->clearMask);
        addKey(&planarClear->clearColor, sizeof planarClear->clearColor);
        const std::array<std::uint32_t, 7> metadataWords{
                metadata->waterVisibleFilters[0], metadata->waterVisibleFilters[1],
                metadata->waterVisibleFilters[2], metadata->waterVisibleFilters[3],
                metadata->waterFlags.value_or(0u), metadata->waterFlags.has_value(),
                static_cast<std::uint32_t>(copyPasses.size())};
        addKey(metadataWords.data(), sizeof metadataWords);
        const float minimumHeight = metadata->waterMinimumHeight.value_or(0.0f);
        addKey(&minimumHeight, sizeof minimumHeight);
        addKey(&stencilBits, sizeof stencilBits);
        // The materials drawn through a replacement or omitted because
        // their shader renders into this capture's bitmap, among those a
        // capture can draw: instances of water materials in the world
        // layer go to the water list, which captures never draw (nor
        // its low-quality sprite loop, by shader).
        if (captureDrawableMaterials.size() != scene_->materials.size()) {
            captureDrawableMaterials.assign(scene_->materials.size(), 0u);
            for (const auto &instance : scene_->instances) {
                if (instance.materialIndex >= scene_->materials.size()) continue;
                const auto &material = scene_->materials[instance.materialIndex];
                const bool waterList = !instance.dynamicVehicle && !instance.dynamicCloud &&
                        instance.renderLayer != sandbox::PhysicsSandboxRenderLayer::Background &&
                        material.water && !NativeLowQualityWorldSpriteShader(material.shaderPath);
                if (!waterList) captureDrawableMaterials[instance.materialIndex] = 1u;
            }
        }
        for (std::size_t materialIndex = 0u; materialIndex < materialNativeShaders_.size(); ++materialIndex) {
            auto *shader = materialNativeShaders_[materialIndex];
            if (shader != nullptr && materialIndex < captureDrawableMaterials.size() &&
                captureDrawableMaterials[materialIndex] != 0u &&
                NativeShaderBitmapUpdates::ContainsPreparedTarget(*shader, capture.bitmap)) {
                captureKey.push_back(static_cast<std::uint32_t>(materialIndex));
            }
        }
        // The inputs but the camera, then the camera's.
        captureInputs = captureKey;
        addKey(&capture.frustum, sizeof capture.frustum);
        addKey(&capture.nativeProjection, sizeof capture.nativeProjection);
        addKey(&capture.camera, sizeof capture.camera);
        addKey(glm::value_ptr(capture.projection), sizeof(float) * 16u);
        addKey(glm::value_ptr(capture.view), sizeof(float) * 16u);
        addKey(glm::value_ptr(capture.viewProjection), sizeof(float) * 16u);
        // At high frame rates a capture drawn in a recent frame from the
        // same inputs but the camera is kept, with the coordinates it was
        // drawn with: every other frame, or above 333 frames a second in
        // as many frames as keep it no older than 4 ms (keptCaptureFrames).
        // The reflection it shows is then under 8 ms old and shifts a few
        // pixels from where a new capture would put it. Captures take
        // turns, and a copy of a kept capture is kept too.
        bool groupKept = false;
        for (const auto &key : keptWaterCaptures) groupKept = groupKept || key == captureKey;
        bool groupDrawn = false;
        for (const auto &[key, source] : drawnWaterCaptures) groupDrawn = groupDrawn || key == captureKey;
        const bool previous = amortizeWaterCaptures && target.capturedFrame != 0u &&
                target.capturedFrame + keptCaptureFrames >= waterCaptureFrame_ &&
                target.capturedInputs == captureInputs;
        bool keep = groupKept && previous;
        if (!groupKept && !groupDrawn) {
            keep = previous && (waterCaptureFrame_ + waterCaptureGroups) % (keptCaptureFrames + 1u) != 0u;
            if (keep) keptWaterCaptures.push_back(captureKey);
            ++waterCaptureGroups;
        }
        if (keep) {
            for (std::size_t pass = 0u; pass < copyPasses.size(); ++pass) {
                collectCaptureMips(capture.camera, baseClipPlane);
            }
            capture.coordinates = target.capturedCoordinates;
            waterCaptureWidth = target.width;
            waterCaptureHeight = target.height;
            // The state a drawn capture leaves (see publishWaterCapture).
            ds.UseProgram(program_.get());
            ds.SetFloats(nativeFogColorSlot_, packedFogColor.data(), 3u, 1);
            if (profile != nullptr) profile->Count("kept captures");
            return;
        }
        for (const auto &[key, source] : drawnWaterCaptures) {
            if (key != captureKey || source->target->width != target.width ||
                source->target->height != target.height) continue;
            flushWaterMips();
            const vk::TextureId sources[]{source->target->color, source->target->nativeColor};
            const vk::TextureId destinations[]{target.color, target.nativeColor};
            for (std::size_t texture = 0u; texture < 2u; ++texture) {
                std::int32_t width = target.width, height = target.height;
                for (std::uint32_t level = 0u; ; ++level) {
                    gpu_->CopyImage(gpu_->ImageOf(sources[texture]), level, 0u, 0, 0,
                                    gpu_->ImageOf(destinations[texture]), level, 0u, 0, 0,
                                    static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
                    if (width == 1 && height == 1) break;
                    width = std::max(1, width / 2);
                    height = std::max(1, height / 2);
                }
            }
            for (std::size_t pass = 0u; pass < copyPasses.size(); ++pass) {
                collectCaptureMips(capture.camera, baseClipPlane);
            }
            capture.coordinates = source->coordinates;
            target.capturedFrame = waterCaptureFrame_;
            target.capturedCoordinates = capture.coordinates;
            target.capturedInputs = captureInputs;
            waterCaptureWidth = target.width;
            waterCaptureHeight = target.height;
            // The state a drawn capture leaves (see publishWaterCapture).
            ds.UseProgram(program_.get());
            ds.SetFloats(nativeFogColorSlot_, packedFogColor.data(), 3u, 1);
            if (profile != nullptr) profile->Count("copied captures");
            return;
        }
    }
    // Its resident windows' commands written by the GPU, before its pass.
    for (auto &[key, resident] : residentCaptures_) {
        if (resident->target == &target && resident->commands) resident->commands->Reserve();
    }
    gpu_->SetTarget(target.Capture());
    waterCaptureWidth = target.width;
    waterCaptureHeight = target.height;
    const auto sampleFlags = capture.bitmap != nullptr
            ? capture.bitmap->NativeFlags()[2] : 0u;
    const auto samples = nativeMainRasterSupported
            ? NativeWaterSampleCount(sampleFlags, waterResolveState_, waterSupportedSamples_) : 0u;
    auto &multisample = target.multisample;
    if (!EnsureNativeWaterMultisampleTarget(*gpu_, multisample,
            waterCaptureWidth, waterCaptureHeight, samples)) return;
    waterCaptureTopOrigin = NativeWaterNeedsResolve(sampleFlags, samples);
    const NativeWaterMultisampleScope multisampleScope(ds, waterCaptureTopOrigin);
    if (waterCaptureTopOrigin) {
        vk::PassTarget multisampleTarget;
        multisampleTarget.colors[0] = &gpu_->ImageOf(multisample.color);
        multisampleTarget.colorCount = 1u;
        multisampleTarget.depth = &gpu_->ImageOf(multisample.depth);
        gpu_->SetTarget(multisampleTarget);
    }
    ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(waterCaptureWidth), static_cast<float>(waterCaptureHeight));
    // The capture's batched world draws are culled on the GPU too.
    if (worldGpuCulling && gpu_->CurrentPass() == nullptr) gpu_->CullNextPass();
    ClearNativeSceneBuffers(ds, static_cast<std::uint32_t>(waterCaptureWidth), static_cast<std::uint32_t>(waterCaptureHeight),
            planarClear ? planarClear->clearMask : 3u, clearColor);
    if (environmentCapture) {
        const auto rays = foreverviewer::NativeWaterEnvironmentProjection(
                capture.projection, glm::make_mat4(NativeWaterCameraOpenGlWorld(capture.camera).data()));
        ds.UseProgram(skyProgram_.get());
        ds.Set(skyWaterEnvironmentSlot_, true);
        ds.SetMatrix4(skyInverseViewProjectionSlot_, glm::value_ptr(rays), 1, false);
        vk::SamplerDesc environment = gpu_->Sampling(materialEnvironmentTexture_);
        environment.minFilter = VK_FILTER_LINEAR;
        environment.mipmaps = true;
        environment.mipmap = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        ds.SetTexture(skyEnvironmentTextureSlot_, materialEnvironmentTexture_, environment);
        ds.DepthTest(false);
        ds.CullEnable(false);
        ds.BlendEnable(false);
        ds.Vertices() = skyVertexInput_;
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        ds.Draw(3u);
        publishWaterCapture(capture);
        waterCaptureTopOrigin = false;
        return;
    }
    const float savedFogStart = nativeFogStart, savedFogEnd = nativeFogEnd;
    const bool savedFogEnabled = nativeFogEnabled, savedWorldFogEnabled = nativeWorldFogEnabled;
    const auto savedFogColor = packedFogColor;
    if (planarClear) {
        const auto &fog = planarClear->fog;
        nativeFogStart = fog.start;
        nativeFogEnd = fog.end;
        if ((fog.flags & 8u) == 0u) {
            const float captureFar = capture.frustum[5];
            nativeFogStart = static_cast<float>(NativeFloat::Multiply(nativeFogStart, captureFar));
            nativeFogEnd = static_cast<float>(NativeFloat::Multiply(nativeFogEnd, captureFar));
        }
        nativeFogEnabled = ((fog.flags >> 1u) & 3u) != 0u && nativeFogEnd > nativeFogStart;
        nativeWorldFogEnabled = nativeFogEnabled && NativeWorldUsesVertexFog(fog.flags);
        packedFogColor = NativeWorldFogColor(fog.color);
    }
    const auto drawPlanarScene = [&](const NativeWaterCamera &captureCamera, const glm::mat4 &captureView,
            const glm::mat4 &captureViewProjection, const glm::vec3 &captureCameraPosition,
            const std::optional<std::array<float, 4>> &clipPlane,
            NativeWaterGeometry::CapturePass pass, bool mirrored) {
        // Each capture pass replays the classified scene. An instance
        // wholly outside the capture's side planes rasterizes nothing
        // there; near and far are left out, so the test holds for any
        // corpus depth range.
        const auto captureRow = [&](unsigned row) {
            return glm::vec4(captureViewProjection[0][row], captureViewProjection[1][row],
                             captureViewProjection[2][row], captureViewProjection[3][row]);
        };
        std::array<glm::vec4, 4u> capturePlanes{{
                captureRow(3u) + captureRow(0u), captureRow(3u) - captureRow(0u),
                captureRow(3u) + captureRow(1u), captureRow(3u) - captureRow(1u)}};
        for (glm::vec4 &plane : capturePlanes) {
            plane /= glm::length(glm::vec3(plane));
        }
        // While the water clip plane is enabled, geometry wholly on its
        // clipped side writes nothing either.
        bool captureClipEnabled = false;
        std::array<glm::vec4, 1u> captureClipPlane{};
        if (clipPlane) {
            const glm::vec4 plane((*clipPlane)[0], (*clipPlane)[1], (*clipPlane)[2], (*clipPlane)[3]);
            captureClipPlane[0] = plane / glm::length(glm::vec3(plane));
        }
        const auto capturedVisible = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
            if (instance.materialIndex >= scene_->materials.size()) return false;
            const auto requirements = materialPreparedShaderRequirements_[instance.materialIndex].value_or(
                    scene_->materials[instance.materialIndex].effectiveShaderRequirementFlags.value_or(
                            scene_->materials[instance.materialIndex].shaderRequirementFlags));
            return disableCaptureCulling ||
                    !(outsideFrustumPlanes(&instance, false, capturePlanes) ||
                      (captureClipEnabled && !NativeShaderProjection::IgnoresUserClipPlanes(requirements) &&
                       outsideFrustumPlanes(&instance, false, captureClipPlane)));
        };
        // What the capture's lists draw: eligible visible instances the
        // pass does not omit, left out before they reach a worker (as
        // drawInstanceWith would draw nothing for them).
        // Per material, whether the pass's shader selection omits it (the
        // first test of captureOmits), set once the pass's state is.
        std::vector<std::uint8_t> passOmittedMaterials;
        // The packed tests, split in those fixed for the pass (eligible,
        // omitted materials, fog, visibility filters) and those of the
        // frame (level of detail, frustum and clip planes).
        const auto capturedFixed = [&](const NativeWaterCaptureCullEntry &entry) {
            using Entry = NativeWaterCaptureCullEntry;
            if ((entry.flags & Entry::Eligible) == 0u) return false;
            if (passOmittedMaterials[entry.material] != 0u) return false;
            if (waterFogPass && (entry.flags & Entry::FogSkips) != 0u) return false;
            return waterCaptureVisibleFilters == nullptr ||
                    foreverviewer::NativeWaterInstanceVisible(*waterCaptureVisibleFilters, waterCaptureReflection,
                            entry.visibleId, captureCullShaderVisibleIds_[entry.material]);
        };
        const auto capturedNow = [&](const NativeWaterCaptureCullEntry &entry) {
            using Entry = NativeWaterCaptureCullEntry;
            if ((entry.flags & Entry::Vehicle) != 0u) {
                if (entry.lod != activeVehicleLod) return false;
            } else {
                const auto &levels = useMainMipLevels ? mainMipLevels
                        : waterCaptureMipLevels ? *waterCaptureMipLevels : activeMipLevels;
                for (std::uint32_t binding = 0u; binding < entry.mipCount; ++binding) {
                    const auto &mip = captureCullMips_[entry.mipFirst + binding];
                    if (mip.selector >= levels.size() || levels[mip.selector] != mip.level) return false;
                }
            }
            return disableCaptureCulling || (entry.flags & Entry::Cullable) == 0u ||
                    !(NativeWaterCaptureOutside(entry, capturePlanes.data(), capturePlanes.size()) ||
                      (captureClipEnabled && (entry.flags & Entry::IgnoresClip) == 0u &&
                       NativeWaterCaptureOutside(entry, captureClipPlane.data(), captureClipPlane.size())));
        };
        const auto capturedDrawn = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
            if (mainSceneColorPass)
                return raceDrawEligible(instance) && capturedVisible(instance) && !captureOmits(instance, nullptr);
            // The same tests from the scene's packed entry.
            using Entry = NativeWaterCaptureCullEntry;
            const Entry &entry = captureCullEntries_[static_cast<std::size_t>(&instance - scene_->instances.data())];
            return capturedFixed(entry) && capturedNow(entry);
        };

        const auto drawCaptured = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
            if (capturedDrawn(instance)) drawInstance(instance);
        };
        // The lists hold every instance of their kind: workers test them
        // in slices, and those kept draw in list order.
        thread_local std::vector<std::uint8_t> capturedKeptStore;
        thread_local std::vector<const sandbox::PhysicsSandboxRenderInstance *> capturedInstancesStore;
        // Bound here, not named in the generic lambda (MSVC's cl fails
        // on thread_local locals used there).
        std::vector<std::uint8_t> &capturedKept = capturedKeptStore;
        std::vector<const sandbox::PhysicsSandboxRenderInstance *> &capturedInstances = capturedInstancesStore;
        const auto drawCapturedAfter = [&](const auto &instances, const auto &beforeEach) {
            // The frame thread's vector: workers write their slices of it.
            std::vector<std::uint8_t> &kept = capturedKept;
            capturedInstances.clear();
            if (!mainSceneColorPass) {
                // The instances passing the pass's fixed tests, kept from
                // frame to frame (by list and pass); the frame's tests
                // on those only.
                std::uint64_t key = 0xcbf29ce484222325ull;
                const auto mix = [&](std::uint64_t word) { key = (key ^ word) * 0x100000001b3ull; };
                mix(captureCullVersion_);
                mix(reinterpret_cast<std::uint64_t>(instances.data()));
                mix(instances.size());
                mix(instances.empty() ? 0u : reinterpret_cast<std::uint64_t>(instances.back()));
                mix(reinterpret_cast<std::uint64_t>(waterCaptureVisibleFilters));
                mix(static_cast<std::uint64_t>(waterCaptureReflection) | static_cast<std::uint64_t>(waterFogPass) << 1u);
                for (const std::uint8_t omitted : passOmittedMaterials) mix(omitted);
                if (captureCandidatesScene_ != scene_.get()) {
                    captureCandidates_.clear();
                    captureCandidatesScene_ = scene_.get();
                }
                auto found = captureCandidates_.find(key);
                if (found == captureCandidates_.end()) {
                    std::vector<std::uint32_t> candidates;
                    for (std::size_t index = 0u; index < instances.size(); ++index) {
                        const auto &entry = captureCullEntries_[static_cast<std::size_t>(instances[index] - scene_->instances.data())];
                        if (capturedFixed(entry)) candidates.push_back(static_cast<std::uint32_t>(index));
                    }
                    found = captureCandidates_.emplace(key, std::move(candidates)).first;
                }
                const std::vector<std::uint32_t> &candidates = found->second;
                kept.assign(candidates.size(), 0u);
                parallelChunks(candidates.size(), 2048u, [&](std::size_t, std::size_t first, std::size_t last) {
                    for (std::size_t at = first; at < last; ++at) {
                        const auto *instance = instances[candidates[at]];
                        kept[at] = capturedNow(captureCullEntries_[static_cast<std::size_t>(instance - scene_->instances.data())]) ? 1u : 0u;
                    }
                });
                for (std::size_t at = 0u; at < candidates.size(); ++at)
                    if (kept[at] != 0u) capturedInstances.push_back(instances[candidates[at]]);
                if (profile != nullptr) profile->Count("tested", static_cast<long>(candidates.size()));
            } else {
                kept.assign(instances.size(), 0u);
                parallelChunks(instances.size(), 2048u, [&](std::size_t, std::size_t first, std::size_t last) {
                    for (std::size_t index = first; index < last; ++index)
                        kept[index] = capturedDrawn(*instances[index]) ? 1u : 0u;
                });
                for (std::size_t index = 0u; index < instances.size(); ++index)
                    if (kept[index] != 0u) capturedInstances.push_back(instances[index]);
                if (profile != nullptr) profile->Count("tested", static_cast<long>(instances.size()));
            }
            drawInstancesAfter(capturedInstances, beforeEach);
        };
        const auto drawAllCaptured = [&](const auto &instances) {
            drawCapturedAfter(instances, [](auto &, const auto &) {});
        };
        // A list's first `stable` instances (the scene's classification,
        // the same from frame to frame) as a resident window per capture
        // target, pass and list (as the main window), of those the
        // pass's fixed tests keep, drawn where its frame's tests do; the
        // others after them, as before.
        const auto drawCapturedResident = [&](const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &list,
                                              std::size_t stable, std::uint32_t listId, const auto &beforeEach) {
            if (stable != 0u) {
                std::uint64_t key = 0xcbf29ce484222325ull;
                const auto mix = [&](std::uint64_t word) { key = (key ^ word) * 0x100000001b3ull; };
                mix(reinterpret_cast<std::uint64_t>(&target));
                mix(pass.stencil);
                mix(mirrored ? 1u : 0u);
                mix(listId);
                std::unique_ptr<ResidentCapture> &resident = residentCaptures_[key];
                if (!resident) resident = std::make_unique<ResidentCapture>();
                resident->target = &target;
                if (!resident->commands && gpu_->GetDevice().Capabilities().bufferDeviceAddress) {
                    resident->commands = std::make_unique<vk::ResidentCommands>(*gpu_);
                }
                std::uint64_t fixed = 0xcbf29ce484222325ull;
                const auto fix = [&](std::uint64_t word) { fixed = (fixed ^ word) * 0x100000001b3ull; };
                fix(captureCullVersion_);
                fix(classifiedGeneration_);
                fix(reinterpret_cast<std::uint64_t>(scene_.get()));
                fix(reinterpret_cast<std::uint64_t>(list.data()));
                fix(stable);
                fix(reinterpret_cast<std::uint64_t>(list[stable - 1u]));
                fix(reinterpret_cast<std::uint64_t>(waterCaptureVisibleFilters));
                fix(static_cast<std::uint64_t>(waterCaptureReflection));
                for (const std::uint8_t omitted : passOmittedMaterials) fix(omitted);
                if (fixed != resident->masterKey) {
                    resident->masterKey = fixed;
                    ++resident->masterVersion;
                    resident->master.clear();
                    for (std::size_t at = 0u; at < stable; ++at) {
                        const auto *instance = list[at];
                        if (capturedFixed(captureCullEntries_[static_cast<std::size_t>(instance - scene_->instances.data())])) {
                            resident->master.push_back(instance);
                        }
                    }
                }
                const auto captureVisible = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
                    return capturedNow(captureCullEntries_[static_cast<std::size_t>(&instance - scene_->instances.data())]);
                };
                if (profile != nullptr) profile->Count("tested", static_cast<long>(resident->master.size()));
                frame.drawResidentList(resident->window, resident->commands.get(), resident->masterVersion,
                                       resident->master, captureVisible);
            }
            if (stable < list.size()) {
                captureTail_.assign(list.begin() + static_cast<std::ptrdiff_t>(stable), list.end());
                drawCapturedAfter(captureTail_, beforeEach);
            }
        };
        if (profile != nullptr) profile->Count("planar passes");
        waterCaptureViewProjection = &captureViewProjection;
        waterCaptureView = &captureView;
        waterCaptureBitmap = capture.bitmap;
        waterCaptureCameraPosition = &captureCameraPosition;
        waterCaptureVisibleFilters = &metadata->waterVisibleFilters;
        activeWaterCapture = &capture;
        waterCaptureReflection = reflection;
        waterCaptureMirrored = mirrored;
        waterCaptureStencilMask = pass.stencil == 0u;
        waterCaptureMipLevels = collectCaptureMips(captureCamera, clipPlane);
        passOmittedMaterials.assign(scene_->materials.size(), 0u);
        if (waterCaptureBitmap != nullptr) {
            const auto *render = waterCaptureBitmap->RenderPayload();
            for (std::size_t material = 0u;
                 material < std::min(scene_->materials.size(), materialNativeShaders_.size()); ++material) {
                auto *shader = materialNativeShaders_[material];
                bool omitted = waterCaptureStencilMask;
                if (shader != nullptr && render != nullptr) {
                    const auto selection = NativeWaterGeometry::SelectShader(render->ShaderControl() != 0u,
                            NativeShaderBitmapUpdates::ContainsPreparedTarget(*shader, waterCaptureBitmap),
                            true, waterCaptureStencilMask);
                    omitted = selection == NativeWaterGeometry::ShaderSelection::Omit ||
                            (selection == NativeWaterGeometry::ShaderSelection::Replacement &&
                             !waterCaptureStencilMask);
                }
                passOmittedMaterials[material] = omitted ? 1u : 0u;
            }
        }
        if (pass.stencil != UINT32_MAX) {
            ds.Stencil(true); ds.StencilWriteMask(0xffu);
            ds.StencilFunction(pass.stencil == 0u ? VK_COMPARE_OP_ALWAYS : VK_COMPARE_OP_EQUAL, pass.stencil, 0xffu);
            ds.StencilOperation(VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE);
            ds.ColorMask(pass.stencil != 0u, pass.stencil != 0u, pass.stencil != 0u, pass.stencil != 0u, 0u);
        }
        ds.UseProgram(program_.get());
        ds.SetFloats(nativeFogColorSlot_, packedFogColor.data(), 3u, 1);
        ds.Set(inverseViewportSlot_, 1.0f / static_cast<float>(waterCaptureWidth), 1.0f / static_cast<float>(waterCaptureHeight));
        ds.SetMatrix4(viewProjectionSlot_, glm::value_ptr(captureViewProjection), 1, false);
        ds.SetFloats(cameraPositionSlot_, glm::value_ptr(captureCameraPosition), 3u, 1);
        ds.Set(waterFogPassSlot_, false);
        if (waterCaptureStencilMask) {
            // StdShader9 replaces only shaders whose prepared keeper contains
            // this exact target. It is double-sided and ignores user planes.
            for (const auto &instance : scene_->instances) drawCaptured(instance);
            return;
        }
        const bool hasWaterFog = !reflection &&
                foreverviewer::NativeWaterFogEnabled(
                        metadata->waterFlags.value_or(0u)) &&
                metadata->waterFogDepth.value_or(0.0f) > 0.0f &&
                waterFogTextureIndex >= 0 &&
                static_cast<std::size_t>(waterFogTextureIndex) < textures_.size();
        if (hasWaterFog) {
            // Fog is a separate native shader pass. Its color sampler must
            // not replace the depth sampler retained for world shadows.
            const auto address = NativeWorldSamplerAddress(
                    1u, metadata->waterFogBitmapFlags4c);
            constexpr VkSamplerAddressMode addresses[]{
                    VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
                    VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER};
            const vk::TextureId fog = textures_[waterFogTextureIndex].name;
            vk::SamplerDesc fogSampling = gpu_->Sampling(fog);
            fogSampling.addressU = addresses[address[0]];
            fogSampling.addressV = addresses[address[1]];
            ds.SetTexture(waterFogTextureSlot_, fog, fogSampling);
            ds.SetFloats(waterFogPlaneSlot_, waterFogConstants.plane.data(), 4u, 1);
            ds.SetFloats(waterFogFractionPlaneSlot_, waterFogConstants.fractionPlane.data(), 4u, 1);
            ds.SetFloats(waterFogDepthSlot_, waterFogConstants.depth.data(), 4u, 1);
            ds.Set(waterFogDayTimeSlot_, waterFogDayTime_);
        }
        // Consecutive fog passes take the same state: their lists draw in
        // one window, in order.
        thread_local std::vector<const sandbox::PhysicsSandboxRenderInstance *> fogInstances;
        const auto drawWaterFog = [&](std::initializer_list<const std::vector<
                                              const sandbox::PhysicsSandboxRenderInstance *> *> lists) {
            if (!hasWaterFog) return;
            fogInstances.clear();
            for (const auto *list : lists) fogInstances.insert(fogInstances.end(), list->begin(), list->end());
            const auto &instances = fogInstances;
            waterFogPass = true;
            ds.Set(waterFogPassSlot_, true);
            ds.BlendEnable(true);
            ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
            ds.DepthWrite(true);
            const VkCompareOp previousDepthFunction = ds.DepthCompareOp();
            drawCapturedAfter(instances, [](vk::DrawState &state, const auto &) {
                state.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
            });
            ds.DepthCompare(previousDepthFunction);
            waterFogPass = false;
            ds.Set(waterFogPassSlot_, false);
        };
        const auto bindWaterClipPlane = [&](bool enabled) {
            captureClipEnabled = enabled;
            ds.Set(clipEnabledSlot_, enabled ? true : false);
            if (enabled) ds.ClipPlaneEnable(0, true);
            else ds.ClipPlaneEnable(0, false);
        };
        if (clipPlane) {
            ds.SetFloats(clipPlaneSlot_, clipPlane->data(), 4u, 1);
        }
        const auto *waterBitmap = metadata;
        const auto drawCapturedBackground = [&]() {
            bindWaterClipPlane(clipPlane.has_value() &&
                    NativeWaterBackgroundClips(waterBitmap->waterFlags.value_or(0u)));
            ds.BlendEnable(false);
            ds.DepthWrite(true);
            drawAllCaptured(backgroundOpaque);
            ds.BlendEnable(true);
            ds.DepthWrite(false);
            ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
            drawAllCaptured(backgroundTransparent);
            ds.BlendFunc(VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE);
            drawAllCaptured(backgroundAdditive);
            ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE);
            drawAllCaptured(backgroundAlphaAdditive);
            drawWaterFog({&backgroundOpaque, &backgroundTransparent, &backgroundAdditive, &backgroundAlphaAdditive});
            bindWaterClipPlane(clipPlane.has_value());
            ds.BlendEnable(false);
            ds.DepthWrite(true);
        };
        // As in the main pass, the background lists may draw after the
        // opaque world when the capture uses no stencil passes and its
        // clear set the depth they would have tested against.
        const bool backgroundAfterOpaque = reorderBackground && basePassesOnly &&
                ((planarClear ? planarClear->clearMask : 3u) & 2u) != 0u &&
                !(backgroundOpaque.empty() && backgroundTransparent.empty() && backgroundAdditive.empty() &&
                  backgroundAlphaAdditive.empty());
        ds.DepthTest(true);
        ds.CullEnable(true);
        ds.CullFace(mirrored ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_BACK_BIT);
        if (backgroundAfterOpaque) {
            bindWaterClipPlane(clipPlane.has_value());
            ds.BlendEnable(false);
            ds.DepthWrite(true);
        } else {
            drawCapturedBackground();
        }
        ClearNativeSceneBuffers(ds, static_cast<std::uint32_t>(waterCaptureWidth), static_cast<std::uint32_t>(waterCaptureHeight), backgroundAfterOpaque ? 6u : 2u);
        if (backgroundAfterOpaque) {
            ds.Stencil(true);
            ds.StencilWriteMask(0xffu);
            ds.StencilFunction(VK_COMPARE_OP_ALWAYS, 1, 0xffu);
            ds.StencilOperation(VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE);
        }
        drawCapturedResident(worldOpaque, worldOpaque.size(), 0u, [](auto &, const auto &) {});
        if (backgroundAfterOpaque) {
            ds.StencilFunction(VK_COMPARE_OP_EQUAL, 0, 0xffu);
            ds.StencilOperation(VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP);
            ds.StencilWriteMask(0u);
            drawCapturedBackground();
            resetUncoveredDepth();
            ds.StencilWriteMask(0xffu);
            ds.Stencil(false);
        }
        nativeWorldPassActive = true;
        windowInstances.clear();
        for (const std::uint32_t sprite : lowQualitySpriteInstances_) {
            const auto &instance = scene_->instances[sprite];
            if (capturedDrawn(instance)) windowInstances.push_back(&instance);
        }
        drawInstances(windowInstances);
        nativeWorldPassActive = false;
        // RenderZoneElems (UF 009a2ab0) visits the dynamic corpuses in
        // planar captures too; the capture filters and planes still apply.
        ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
        ds.BlendEnable(false);
        ds.DepthWrite(true);
        drawAllCaptured(vehicleOpaque);
        // RenderZoneElems drains +412 in planar cameras too (009a2d30).
        // Filter before the native qsort, independently of the main view.
        const auto captureSpecial412 = NativeSpecialShaderQueueForView(worldSpecial412,
                [&](std::size_t index) {
                    const auto &instance = scene_->instances[index];
                    return raceDrawEligible(instance) && capturedVisible(instance);
                });
        const VkCompareOp specialDepthFunction = ds.DepthCompareOp();
        const bool specialDepthWrite = ds.DepthWriteEnabled();
        nativeWorldPassActive = true;
        windowInstances.clear();
        for (const auto &entry : captureSpecial412)
            windowInstances.push_back(&scene_->instances[entry.instanceIndex]);
        drawInstances(windowInstances);
        nativeWorldPassActive = false;
        ds.DepthCompare(specialDepthFunction);
        ds.DepthWrite(specialDepthWrite);
        ds.BlendEquation(VK_BLEND_OP_ADD);
        ds.BlendEnable(true);
        ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
        ds.DepthWrite(false);
        drawAllCaptured(clouds);
        ds.DepthWrite(false);
        drawCapturedResident(transparent, std::min(transparent.size(), classifiedLists_.transparent.size()), 1u,
                             [](auto &, const auto &) {});
        drawAllCaptured(vehicleDistance);
        ds.BlendFunc(VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE);
        drawCapturedResident(additive, additive.size(), 2u, [](auto &, const auto &) {});
        drawAllCaptured(vehicleAdditive);
        ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE);
        drawCapturedResident(alphaAdditive, alphaAdditive.size(), 3u, [](auto &, const auto &) {});
        drawAllCaptured(vehicleAlphaAdditive);
        // The world's fog pass: its lists in order, each its window (the
        // classified ones resident), every instance at LEQUAL.
        if (hasWaterFog) {
            waterFogPass = true;
            ds.Set(waterFogPassSlot_, true);
            ds.BlendEnable(true);
            ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
            ds.DepthWrite(true);
            const VkCompareOp previousDepthFunction = ds.DepthCompareOp();
            const auto lequal = [](vk::DrawState &state, const auto &) {
                state.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
            };
            const auto resident = [&](const auto &list, std::size_t stable, std::uint32_t listId) {
                ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
                drawCapturedResident(list, stable, listId, lequal);
            };
            resident(worldOpaque, worldOpaque.size(), 10u);
            drawCapturedAfter(vehicleOpaque, lequal);
            drawCapturedAfter(clouds, lequal);
            resident(transparent, std::min(transparent.size(), classifiedLists_.transparent.size()), 11u);
            drawCapturedAfter(vehicleDistance, lequal);
            resident(additive, additive.size(), 12u);
            drawCapturedAfter(vehicleAdditive, lequal);
            resident(alphaAdditive, alphaAdditive.size(), 13u);
            drawCapturedAfter(vehicleAlphaAdditive, lequal);
            ds.DepthCompare(previousDepthFunction);
            waterFogPass = false;
            ds.Set(waterFogPassSlot_, false);
        }
        ds.BlendEnable(false);
        ds.DepthWrite(true);
        bindWaterClipPlane(false);
    };
    const auto admission = NativeWaterGeometry::AdmitCapture(stencilBits,
            metadata->waterFlags.value_or(0u), false, scene_->water.has_value(),
            waterZone.enabled != 0u, waterGeometry_,
            {mainCameraLocation[9], mainCameraLocation[10], mainCameraLocation[11]},
            waterZone.position[1], waterZone.geometryPlanes);
    // Keep the existing base-plane path on platforms without retained
    // shader identities or the GLSL/raster support needed for StdShader9.
    const bool nativeWaterPasses = nativeWaterPassesSupported && capture.bitmap != nullptr;
    for (const auto pass : NativeWaterGeometry::CapturePasses(admission, nativeWaterPasses)) {
        if (pass.stencil == UINT32_MAX) {
            drawPlanarScene(capture.camera, capture.view, baseViewProjection,
                    baseCameraPosition, baseClipPlane, pass, reflection);
        } else {
            const auto *plane = pass.stencil == 0u ? nullptr : &waterZone.geometryPlanes[pass.stencil - 1u];
            const auto camera = BuildNativeWaterCamera(mainCameraLocation, reflection ? plane : nullptr);
            const auto captureView = glm::make_mat4(NativeWaterCameraOpenGlView(camera).data());
            const auto &captureProjection = capture.projection;
            const auto clip = plane ? NativeWaterCaptureClipPlane(metadata->waterFlags.value_or(0u),
                    metadata->waterMinimumHeight.value_or(0.0f), *plane) : std::nullopt;
            if (pass.stencil != 0u)
                ClearNativeSceneBuffers(ds, static_cast<std::uint32_t>(waterCaptureWidth), static_cast<std::uint32_t>(waterCaptureHeight),
                        NativeWaterGeometry::CaptureClearMask(planarClear ? planarClear->clearMask : 3u, pass.stencil), clearColor);
            drawPlanarScene(camera, captureView, captureProjection * captureView,
                    glm::vec3(camera.world[9], camera.world[10], camera.world[11]), clip, pass,
                    reflection && plane != nullptr);
            capture.coordinates = NativeWaterDirectionProjection(
                    camera, capture.frustum, metadata->waterFlags.value_or(0u));
            if (pass.lastPlane && (metadata->waterFlags.value_or(0u) & 0x20u) == 0u) {
                if (!waterStencil_) waterStencil_ = std::make_unique<NativeWaterStencil>(*gpu_);
                waterStencil_->FillAlpha(waterCaptureWidth, waterCaptureHeight, waterCaptureTopOrigin);
            }
        }
    }
    ds.Stencil(false); ds.ColorMask(true, true, true, true, 0u);
    ds.DepthWrite(true); ds.BlendEnable(false);
    publishWaterCapture(capture);
    target.capturedFrame = captureKey.empty() ? 0u : waterCaptureFrame_;
    target.capturedCoordinates = capture.coordinates;
    target.capturedInputs = std::move(captureInputs);
    if (!captureKey.empty()) drawnWaterCaptures.emplace_back(std::move(captureKey), &capture);
    waterCaptureTopOrigin = false;
    // (The passes after it must not look like a capture: the packet
    // windows' keys read these.)
    waterCaptureReflection = false;
    waterCaptureMirrored = false;
    waterCaptureViewProjection = nullptr;
    waterCaptureView = nullptr;
    waterCaptureStencilMask = false;
    waterCaptureBitmap = nullptr;
    activeWaterCapture = nullptr;
    waterCaptureCameraPosition = nullptr;
    waterCaptureVisibleFilters = nullptr;
    waterCaptureMipLevels.reset();
    nativeFogStart = savedFogStart;
    nativeFogEnd = savedFogEnd;
    nativeFogEnabled = savedFogEnabled;
    nativeWorldFogEnabled = savedWorldFogEnabled;
    packedFogColor = savedFogColor;
    ds.UseProgram(program_.get());
    ds.SetFloats(nativeFogColorSlot_, packedFogColor.data(), 3u, 1);
}

}  // namespace foreverviewer
