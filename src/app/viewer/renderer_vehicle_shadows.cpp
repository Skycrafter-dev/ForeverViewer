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
#include "app/viewer/renderer_opaque_cells.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/renderer_texture.h"

#include "app/viewer/renderer_shared.h"
#include "app/viewer/renderer_vehicle_shadows.h"

namespace foreverviewer {
namespace sandbox = forevervalidator::experimental;

void Renderer::DrawVehicleShadowMaps(VehicleShadowMapsFrame &frame) {
    // The frame's state and Draw's helpers, by the names Draw gives them.
    vk::DrawState &ds = MainState();
    auto &liveVehicleShadows = frame.liveVehicleShadows;
    const auto &state = frame.state;
    const auto &effectsState = frame.effectsState;
    const std::uint32_t activeVehicleLod = frame.activeVehicleLod;
    const vk::DrawState::Saved &offSceneSaved = frame.offSceneSaved;
    const bool offSceneDeferred = frame.offSceneDeferred;
    const glm::mat4 &effectVehicleToWorld = frame.effectVehicleToWorld;
    const bool hasVehicleBounds = frame.hasVehicleBounds;
    const glm::vec3 &effectLocalBoundsMin = frame.effectLocalBoundsMin, &effectLocalBoundsMax = frame.effectLocalBoundsMax;
    const glm::vec3 &effectWorldBoundsMin = frame.effectWorldBoundsMin, &effectWorldBoundsMax = frame.effectWorldBoundsMax;
    const bool hasVehicleCollisionBounds = frame.hasVehicleCollisionBounds;
    const glm::vec3 &vehicleCollisionBoundsMin = frame.vehicleCollisionBoundsMin,
                    &vehicleCollisionBoundsMax = frame.vehicleCollisionBoundsMax;
    const bool hasVehicleDirectionalShadowBounds = frame.hasVehicleDirectionalShadowBounds;
    const glm::vec3 &vehicleDirectionalShadowBoundsMin = frame.vehicleDirectionalShadowBoundsMin,
                    &vehicleDirectionalShadowBoundsMax = frame.vehicleDirectionalShadowBoundsMax;
    const auto &instanceModelForState = frame.instanceModelForState;
    const auto &instanceLodActive = frame.instanceLodActive;
    const auto &drawWithModel = frame.drawWithModel;

    // The draw state and target they change are put back, and the state
    // they leave is restored where they were drawn before.
    const sandbox::PhysicsSandboxRenderInstance *vehicleCorpus = nullptr;
    const vk::DrawState::Saved beforeVehicleShadowMaps = ds.Save();
    const vk::PassTarget targetBeforeVehicleShadowMaps = gpu_->CurrentTarget();
    // Their draws set every state that decides what they cover.
    ds.PolygonMode(VK_POLYGON_MODE_FILL);
    ds.PolygonOffsetEnable(false);
    ds.DepthClamp(false);
    ds.Stencil(false);
    ds.AlphaToCoverage(false);
    ds.ClipPlanes(0u);
    ds.ZeroToOneDepth(false);
    ds.ColorMask(true, true, true, true);
    ds.TopOrigin(false);
    ds.DepthRange(0.0f, 1.0f);
    for (const std::uint32_t vehicleInstance : vehicleInstances_) {
        const auto &instance = scene_->instances[vehicleInstance];
        if (instance.dynamicVehicle && instance.dynamicVehicleIndex == 0u &&
            instance.hasVehicleShadowBounds) {
            vehicleCorpus = &instance;
            break;
        }
    }
    // Native quality four retains the directional vehicle receiver
    // alongside PSSM, but omits the nearby spot-light projectors. Treating
    // those two paths as one legacy switch removed the long sunset car shadow.
    if (((directionalVehicleShadowProjectorEnabled_ &&
          directionalLightCastsShadows_) ||
         positionalVehicleShadowProjectorsEnabled_) &&
        vehicleCorpus != nullptr &&
        CACHED_GETENV("FOREVERVIEWER_NO_LIVE_VEHICLE_SHADOWS") == nullptr) {
        const NativeShadowBox localCaster =
                NativeVehicleShadowLocalBox(*vehicleCorpus);
        const NativeShadowBox authoredWorldCaster = TransformNativeShadowBox(
                localCaster, effectVehicleToWorld);
        NativeShadowBox cachedAuthoredWorldCaster = authoredWorldCaster;
        cachedAuthoredWorldCaster.center =
                directionalVehicleShadowCenterHistory_.Observe(
                        state.timeMs, authoredWorldCaster.center);
        NativeShadowBox worldCaster = authoredWorldCaster;
        // Shadow_ComputeWorldPrVolume receives the selected tree's live box.
        // Build its oriented extent in vehicle space, while retaining the
        // exact world center contributed by independently animated children.
        if (hasVehicleBounds) {
            const NativeShadowBox liveLocalCaster{
                    0.5f * (effectLocalBoundsMin + effectLocalBoundsMax),
                    0.5f * (effectLocalBoundsMax - effectLocalBoundsMin)};
            worldCaster = NativeVehicleShadowBoxFromLiveTree(
                    liveLocalCaster, effectVehicleToWorld, effectWorldBoundsMin,
                    effectWorldBoundsMax);
        }
        NativeShadowBox suspendedCorpusCaster = worldCaster;
        if (hasVehicleCollisionBounds) {
            const NativeShadowBox collisionLocalCaster{
                    0.5f * (vehicleCollisionBoundsMin +
                            vehicleCollisionBoundsMax),
                    0.5f * (vehicleCollisionBoundsMax -
                            vehicleCollisionBoundsMin)};
            suspendedCorpusCaster = TransformNativeShadowBox(
                    collisionLocalCaster, effectVehicleToWorld);
        }
        NativeShadowBox authoredCorpusCaster = suspendedCorpusCaster;
        if (hasVehicleDirectionalShadowBounds) {
            const NativeShadowBox authoredLocalCaster{
                    0.5f * (vehicleDirectionalShadowBoundsMin +
                            vehicleDirectionalShadowBoundsMax),
                    0.5f * (vehicleDirectionalShadowBoundsMax -
                            vehicleDirectionalShadowBoundsMin)};
            authoredCorpusCaster = TransformNativeShadowBox(
                    authoredLocalCaster, effectVehicleToWorld);
        }
        const NativeShadowBox &collisionCorpusCaster =
                NativeDirectionalVehicleShadowCorpusCaster(
                        authoredCorpusCaster, suspendedCorpusCaster);
        const glm::vec3 casterCenter = worldCaster.center;
        const glm::vec3 casterBoundsMinimum =
                worldCaster.center - worldCaster.half;
        const glm::vec3 casterBoundsMaximum =
                worldCaster.center + worldCaster.half;
        std::array<glm::vec3, 8u> casterCorners{};
        for (std::size_t corner = 0u; corner < casterCorners.size(); ++corner) {
            casterCorners[corner] = {
                    (corner & 1u) != 0u ? casterBoundsMaximum.x
                                        : casterBoundsMinimum.x,
                    (corner & 2u) != 0u ? casterBoundsMaximum.y
                                        : casterBoundsMinimum.y,
                    (corner & 4u) != 0u ? casterBoundsMaximum.z
                                        : casterBoundsMinimum.z};
        }
        if (CACHED_GETENV("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "live vehicle shadow bounds=%g,%g,%g-%g,%g,%g "
                         "center=%g,%g,%g\n",
                         casterBoundsMinimum.x, casterBoundsMinimum.y,
                         casterBoundsMinimum.z, casterBoundsMaximum.x,
                         casterBoundsMaximum.y, casterBoundsMaximum.z,
                         casterCenter.x, casterCenter.y, casterCenter.z);
        }
        if (directionalVehicleShadowProjectorEnabled_ &&
            directionalLightCastsShadows_) {
            const glm::vec3 direction = glm::normalize(
                    glm::make_vec3(sunDirection_));
            glm::vec3 right = glm::cross(
                    direction, glm::vec3(0.0f, 1.0f, 0.0f));
            if (glm::dot(right, right) < 1e-8f) {
                right = glm::vec3(1.0f, 0.0f, 0.0f);
            } else {
                right = glm::normalize(right);
            }
            const glm::vec3 up = glm::normalize(
                    glm::cross(right, direction));
            for (std::uint32_t layerIndex = 0u;
                 layerIndex < directionalVehicleShadowLayerCount_;
                 ++layerIndex) {
                const NativeShadowBox &layerCaster =
                        NativeDirectionalVehicleShadowLayerCaster(
                                worldCaster, collisionCorpusCaster,
                                directionalVehicleShadowLayerCount_,
                                layerIndex);
                const glm::vec3 layerCenter = layerCaster.center;
                glm::mat4 lightView(1.0f);
                lightView[0] = glm::vec4(
                        right.x, up.x, -direction.x, 0.0f);
                lightView[1] = glm::vec4(
                        right.y, up.y, -direction.y, 0.0f);
                lightView[2] = glm::vec4(
                        right.z, up.z, -direction.z, 0.0f);
                lightView[3] = glm::vec4(
                        -glm::dot(right, layerCenter),
                        -glm::dot(up, layerCenter),
                        glm::dot(direction, layerCenter), 1.0f);
                // United passes this packed CHmsViewport world receiver box
                // to the legacy vehicle Shadow_ComputeWorldPrVolume call.
                constexpr NativeShadowBox NativeWorldReceiver{
                        {512.0f, 128.0f, 512.0f},
                        {1024.0f, 512.0f, 1024.0f}};
                const NativeShadowFrustumBounds frustum =
                        ComputeNativeVehicleShadowFrustum(
                                layerCaster, NativeWorldReceiver, lightView,
                                NativeDirectionalVehicleShadowTextureSize,
                                NativeDirectionalVehicleShadowTextureSize,
                                NativeDirectionalVehicleShadowBlurBorder);
                const glm::mat4 projection = glm::ortho(
                        frustum.minimum.x, frustum.maximum.x,
                        frustum.minimum.y, frustum.maximum.y,
                        -frustum.maximum.z, -frustum.minimum.z);
                if (CACHED_GETENV("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                    std::fprintf(
                            stderr,
                            "live vehicle shadow frustum layer=%u "
                            "center=%g,%g,%g half=%g,%g,%g "
                            "min=%g,%g,%g max=%g,%g,%g\n",
                            layerIndex, frustum.center.x, frustum.center.y,
                            frustum.center.z, frustum.half.x, frustum.half.y,
                            frustum.half.z, frustum.minimum.x,
                            frustum.minimum.y, frustum.minimum.z,
                            frustum.maximum.x, frustum.maximum.y,
                            frustum.maximum.z);
                }
                // With more than one car shadow (Sunset and Night moods) the
                // sun's is a 009ad7e0 record: the base scene's directional
                // light (its archived ShadowIntensity and ShadowColor, the
                // sampled sun color) scaled by the mood's car shadow strength.
                // A single shadow keeps the directional pass's fixed factor.
                glm::vec3 sunShadowFactor(NativeDirectionalVehicleShadowFactor);
                if (scene_->directionalLight && moodAmbientSettings_.vehicleShadowCount > 1u) {
                    const auto &sun = *scene_->directionalLight;
                    const GmVec3 factor = ComputeNativeDirectionalShadowFactor(
                            {sunColor_[0] * sun.intensity, sunColor_[1] * sun.intensity,
                             sunColor_[2] * sun.intensity},
                            sun.shadowIntensity,
                            {sun.shadowColor[0], sun.shadowColor[1], sun.shadowColor[2]},
                            moodAmbientSettings_.vehicleShadowStrength);
                    sunShadowFactor = glm::vec3(factor.x, factor.y, factor.z);
                }
                if (CACHED_GETENV("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                    std::fprintf(stderr, "live vehicle sun shadow factor=%g,%g,%g color=%g,%g,%g strength=%g\n",
                                 sunShadowFactor.x, sunShadowFactor.y, sunShadowFactor.z,
                                 sunColor_[0], sunColor_[1], sunColor_[2],
                                 moodAmbientSettings_.vehicleShadowStrength);
                }
                liveVehicleShadows.push_back(LiveVehicleShadow{
                        projection * lightView,
                        sunShadowFactor,
                        layerCaster.center - layerCaster.half,
                        layerCaster.center + layerCaster.half,
                        direction,
                        NativeDirectionalVehicleShadowDistanceFadePlane(
                                direction, cachedAuthoredWorldCaster, frustum.half.x),
                        -1.0f,
                        false,
                        NativeDirectionalVehicleShadowSurfaceAttenuation});
                if (CACHED_GETENV("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                    const glm::vec4 &plane =
                            liveVehicleShadows.back().distanceFadePlane;
                    std::fprintf(stderr,
                                 "live vehicle shadow distance fade plane="
                                 "%g,%g,%g,%g authoredCenter=%g,%g,%g\n",
                                 plane.x, plane.y, plane.z, plane.w,
                                 authoredWorldCaster.center.x,
                                 authoredWorldCaster.center.y,
                                 authoredWorldCaster.center.z);
                }
            }
        }
        // The projected shadows' records keep the authored caster center
        // (009b1ee0 copies it to +0xf4): the projector aims at it and the
        // fade starts from its box.
        const glm::vec3 spotCasterCenter = cachedAuthoredWorldCaster.center;
        std::array<glm::vec3, 8u> spotCasterCorners{};
        for (std::size_t corner = 0u; corner < spotCasterCorners.size(); ++corner) {
            const glm::vec3 half = cachedAuthoredWorldCaster.half;
            spotCasterCorners[corner] = cachedAuthoredWorldCaster.center + glm::vec3(
                    (corner & 1u) != 0u ? half.x : -half.x, (corner & 2u) != 0u ? half.y : -half.y,
                    (corner & 4u) != 0u ? half.z : -half.z);
        }
        for (const auto &light : scene_->lights) {
            if (!positionalVehicleShadowProjectorsEnabled_) break;
            if (!light.visible || light.dynamicVehicle ||
                (positionalVehicleShadowFaded_ && light.nightOnly && !moodIsNight_) ||
                light.type != sandbox::PhysicsSandboxRenderLightType::Spot ||
                !NativeLightIsShadowGenerator(light.flags) ||
                !(light.shadowRadius > 0.0f) ||
                !(light.shadowInnerCosine > light.shadowOuterCosine)) {
                continue;
            }
            const glm::vec3 lightPosition{
                    light.position.x, light.position.y, light.position.z};
            const glm::vec3 delta = spotCasterCenter - lightPosition;
            const float distanceSquared = glm::dot(delta, delta);
            if (!(distanceSquared > 0.0f) ||
                distanceSquared >= light.shadowRadius * light.shadowRadius) {
                continue;
            }
            const glm::vec3 lightDirection = glm::normalize(glm::vec3{
                    light.direction.x, light.direction.y, light.direction.z});
            // 009b1ee0 takes a spot whose unit direction to the caster is
            // within its shadow cone (not its lighting cone).
            const float coneCosine = glm::dot(
                    delta / std::sqrt(distanceSquared), lightDirection);
            if (coneCosine < light.shadowOuterCosine) continue;
            glm::vec3 up(0.0f, 1.0f, 0.0f);
            const glm::vec3 forward = glm::normalize(delta);
            if (std::fabs(glm::dot(forward, up)) > 0.98f) {
                up = glm::vec3(1.0f, 0.0f, 0.0f);
            }
            const glm::mat4 lightView = glm::lookAt(
                    lightPosition, spotCasterCenter, up);
            float minimumDepth = std::numeric_limits<float>::max();
            float maximumDepth = 0.0f;
            float minimumX = std::numeric_limits<float>::max();
            float maximumX = std::numeric_limits<float>::lowest();
            float minimumY = std::numeric_limits<float>::max();
            float maximumY = std::numeric_limits<float>::lowest();
            for (const glm::vec3 &corner : spotCasterCorners) {
                const glm::vec3 viewCorner = glm::vec3(
                        lightView * glm::vec4(corner, 1.0f));
                const float depth = -viewCorner.z;
                if (!(depth > 0.0f)) continue;
                minimumDepth = std::min(minimumDepth, depth);
                maximumDepth = std::max(maximumDepth, depth);
                minimumX = std::min(minimumX, viewCorner.x / depth);
                maximumX = std::max(maximumX, viewCorner.x / depth);
                minimumY = std::min(minimumY, viewCorner.y / depth);
                maximumY = std::max(maximumY, viewCorner.y / depth);
            }
            if (!(minimumDepth < maximumDepth && minimumX < maximumX &&
                  minimumY < maximumY)) {
                continue;
            }
            // The caster viewport is inset by one texel. Fit the corpus to
            // that 62-pixel region and leave the cleared one-pixel guard.
            // The native volume adds its corpus projection guard before the
            // one-texel viewport contraction: with the 512-square target the
            // combined scale is 1.01422 (fitted to the game's projector rows
            // of two Bay spots, exact to a texel).
            constexpr float InsetExpansion = 1.01422f;
            const float centerX = 0.5f * (minimumX + maximumX);
            const float centerY = 0.5f * (minimumY + maximumY);
            const float halfX = 0.5f * (maximumX - minimumX) *
                    InsetExpansion;
            const float halfY = 0.5f * (maximumY - minimumY) *
                    InsetExpansion;
            // The game's projector is centred on the caster's fit.
            const float projectorCenterY = centerY;
            const float nearPlane = std::max(minimumDepth * 0.99f, 0.01f);
            const float farPlane = maximumDepth * 1.01f;
            const glm::mat4 projection = glm::frustum(
                    (centerX - halfX) * nearPlane,
                    (centerX + halfX) * nearPlane,
                    (projectorCenterY - halfY) * nearPlane,
                    (projectorCenterY + halfY) * nearPlane,
                    nearPlane, farPlane);
            NativeShadowLightSample sample;
            sample.position = {light.position.x, light.position.y,
                               light.position.z};
            sample.direction = {light.direction.x, light.direction.y,
                                light.direction.z};
            sample.color = {light.color.x, light.color.y, light.color.z};
            sample.shadowColor = {light.shadowColor.x, light.shadowColor.y,
                                  light.shadowColor.z};
            sample.radius = light.shadowRadius;
            sample.innerCosine = light.shadowInnerCosine;
            sample.outerCosine = light.shadowOuterCosine;
            sample.intensity = light.intensity;
            sample.shadowIntensity = light.shadowIntensity;
            sample.spot = true;
            const GmVec3 factor = ComputeNativePositionalShadowFactor(
                    sample,
                    {spotCasterCenter.x, spotCasterCenter.y, spotCasterCenter.z},
                    moodAmbientSettings_.vehicleShadowStrength);
            liveVehicleShadows.push_back({
                    projection * lightView,
                    glm::vec3(factor.x, factor.y, factor.z),
                    casterBoundsMinimum,
                    casterBoundsMaximum,
                    lightDirection,
                    glm::vec4(0.0f),
                    // 009b1ee0 takes the lights in order of distance over
                    // shadow radius (squared here: the sort's key).
                    distanceSquared / (light.shadowRadius * light.shadowRadius)});
            if (positionalVehicleShadowFaded_) {
                // Unclipped; fades along the projector axis from the
                // caster's nearest depth over 23.5 m.
                const glm::vec3 axis = -glm::vec3(lightView[0][2], lightView[1][2], lightView[2][2]);
                constexpr float FadeLength = 23.5f;
                const float startDepth = glm::dot(axis, lightPosition) + minimumDepth;
                liveVehicleShadows.back().distanceFadePlane =
                        glm::vec4(axis / FadeLength, -startDepth / FadeLength);
                liveVehicleShadows.back().clipVolume = false;
            }
        }
        std::sort(liveVehicleShadows.begin(), liveVehicleShadows.end(),
                  [](const auto &left, const auto &right) {
                      return left.distanceSquared < right.distanceSquared;
                  });
        // 009b1ee0 records at most the mood's ShadowCountCarHuman shadows
        // for the car, the sun's first: Day moods keep the sun's alone, Sunset
        // and Night moods add up to three positional lights.
        const bool hasSun = !liveVehicleShadows.empty() && liveVehicleShadows.front().distanceSquared < 0.0f;
        const std::uint32_t moodCount = moodAmbientSettings_.vehicleShadowCount;
        std::size_t positionalAllowed = moodCount > (hasSun ? 1u : 0u)
                ? moodCount - (hasSun ? 1u : 0u) : 0u;
        liveVehicleShadows.erase(
                std::remove_if(liveVehicleShadows.begin(), liveVehicleShadows.end(),
                               [&](const LiveVehicleShadow &shadow) {
                                   if (shadow.distanceSquared < 0.0f) return false;
                                   if (positionalAllowed == 0u) return true;
                                   --positionalAllowed;
                                   return false;
                               }),
                liveVehicleShadows.end());
        const std::size_t shadowCap = positionalVehicleShadowFaded_ ? 4u : 2u;
        if (liveVehicleShadows.size() > shadowCap) {
            liveVehicleShadows.resize(shadowCap);
        }
    }
    for (std::size_t shadowIndex = 0u;
         shadowIndex < liveVehicleShadows.size(); ++shadowIndex) {
        const LiveVehicleShadow &shadow = liveVehicleShadows[shadowIndex];
        gpu_->SetTarget(TextureTarget(*gpu_, vehicleShadowTextures_[shadowIndex], vehicleShadowDepthTexture_));
        constexpr std::int32_t ShadowSize = static_cast<std::int32_t>(
                NativeDirectionalVehicleShadowTextureSize);
        constexpr std::int32_t ShadowInset = static_cast<std::int32_t>(
                NativeDirectionalVehicleShadowViewportInset);
        ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(ShadowSize), static_cast<float>(ShadowSize));
        ds.Scissor(false);
        ds.ClearColor(1.0f, 1.0f, 1.0f, NativeDirectionalVehicleShadowClearAlpha);
        ds.ClearDepthStencil(true, 1.0f);
        ds.Viewport(static_cast<float>(ShadowInset), static_cast<float>(ShadowInset), static_cast<float>(ShadowSize - 2 * ShadowInset), static_cast<float>(ShadowSize - 2 * ShadowInset));
        ds.BlendEnable(false);
        ds.CullEnable(false);
        ds.DepthTest(true);
        ds.DepthWrite(true);
        ds.DepthCompare(VK_COMPARE_OP_LESS);
        ds.UseProgram(vehicleShadowCasterProgram_.get());
        ds.SetMatrix4(vehicleShadowCasterViewProjectionSlot_, glm::value_ptr(shadow.projector), 1, false);
        ds.SetFloats(vehicleShadowCasterFactorSlot_, glm::value_ptr(shadow.factor), 3u, 1);
        // The first vehicle's casting instances, found once per scene.
        if (vehicleShadowCastersScene_ != scene_.get() || vehicleShadowCastersCount_ != scene_->instances.size()) {
            vehicleShadowCasters_.clear();
            vehicleShadowCastersCount_ = scene_->instances.size();
            for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
                const auto &instance = scene_->instances[index];
                if (instance.dynamicVehicle && instance.dynamicVehicleIndex == 0u && instance.castsShadows) {
                    vehicleShadowCasters_.push_back(static_cast<std::uint32_t>(index));
                }
            }
            vehicleShadowCastersScene_ = scene_.get();
        }
        ModelDraws casterDraws;
        casterDraws.modelLocation = vehicleShadowCasterModelSlot_;
        casterDraws.weightLocation = vehicleShadowCasterSubVisualWeightSlot_;
        for (const std::uint32_t index : vehicleShadowCasters_) {
            const auto &instance = scene_->instances[index];
            if (!instance.visible ||
                !instanceLodActive(instance, activeVehicleLod) ||
                instance.meshIndex >= meshes_.size()) {
                continue;
            }
            drawWithModel(casterDraws, instance, instanceModelForState(instance, effectsState));
        }
        ds.DepthTest(false);
        ds.UseProgram(vehicleShadowBlurProgram_.get());
        ds.Vertices() = vehicleShadowVertexInput_;
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        gpu_->SetTarget(TextureTarget(*gpu_, vehicleShadowScratchTexture_));
        ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(ShadowSize), static_cast<float>(ShadowSize));
        ds.SetTexture(vehicleShadowBlurTextureSlot_, vehicleShadowTextures_[shadowIndex]);
        ds.Set(vehicleShadowBlurDirectionSlot_, 1.0f / static_cast<float>(ShadowSize), 0.0f);
        ds.Draw(3u);
        gpu_->SetTarget(TextureTarget(*gpu_, vehicleShadowTextures_[shadowIndex], vehicleShadowDepthTexture_));
        ds.SetTexture(vehicleShadowBlurTextureSlot_, vehicleShadowScratchTexture_);
        ds.Set(vehicleShadowBlurDirectionSlot_, 0.0f, 1.0f / static_cast<float>(ShadowSize));
        ds.Draw(3u);
        if (const char *capturePath = CACHED_GETENV(
                    "FOREVERVIEWER_LIVE_SHADOW_CAPTURE")) {
            std::vector<unsigned char> pixels(
                    NativeDirectionalVehicleShadowTextureSize *
                    NativeDirectionalVehicleShadowTextureSize * 3u);
            const auto texels = gpu_->Read(gpu_->ImageOf(vehicleShadowTextures_[shadowIndex]), 0u, 0u, 0, 0,
                                           ShadowSize, ShadowSize);
            for (std::size_t texel = 0u; texel < pixels.size() / 3u; ++texel) {
                std::memcpy(pixels.data() + texel * 3u, texels.data() + texel * 4u, 3u);
            }
            std::ofstream output(
                    std::string(capturePath) + "-" +
                            std::to_string(shadowIndex) + ".ppm",
                    std::ios::binary);
            if (output) {
                output << "P6\n" << ShadowSize << ' ' << ShadowSize <<
                        "\n255\n";
                for (std::size_t y =
                             NativeDirectionalVehicleShadowTextureSize;
                     y-- > 0u;) {
                    output.write(reinterpret_cast<const char *>(
                                         pixels.data() + y *
                                                 NativeDirectionalVehicleShadowTextureSize *
                                                 3u),
                                 NativeDirectionalVehicleShadowTextureSize *
                                         3u);
                }
            }
        }
    }
    ds.Restore(beforeVehicleShadowMaps);
    gpu_->SetTarget(targetBeforeVehicleShadowMaps);
    if (!offSceneDeferred) ds.RestoreFrom(*offSceneStart_, offSceneSaved);
}

void Renderer::DrawVehicleShadows(VehicleShadowsFrame &frame) {
    // The frame's state and Draw's helpers, by the names Draw gives them.
    vk::DrawState &ds = MainState();
    const auto &liveVehicleShadows = frame.liveVehicleShadows;
    DrawProfile *const profile = frame.profile;
    const int width = frame.width, height = frame.height;
    const glm::mat4 &viewProjection = frame.viewProjection, &vehicleViewProjection = frame.vehicleViewProjection;
    const auto *const vehicleCamera = frame.vehicleCamera;
    const auto &worldOpaque = frame.worldOpaque;
    const auto &water = frame.water;
    const glm::mat4 &effectVehicleToWorld = frame.effectVehicleToWorld, &vehicleToWorld = frame.vehicleToWorld;
    const std::uint32_t activeVehicleLod = frame.activeVehicleLod;
    const auto &parallelChunks = frame.parallelChunks;
    const auto &visibleMipsActive = frame.visibleMipsActive;
    const auto &instanceModel = frame.instanceModel;
    const auto &useMeshInput = frame.useMeshInput;
    const auto &meshDrawFrame = frame.meshDrawFrame;
    const auto &drawWithModel = frame.drawWithModel;
    const auto &drawInstances = frame.drawInstances;

    // The vehicle shadows' receivers are surfaces the scene already drew,
    // drawn again to apply the shadow: native tests them LESSEQUAL against
    // the scene's depth through the same transform, so each passes where
    // it is visible. Here the depth test was the strict LESS the shadow
    // caster pass leaves, and the receiver programs place the surfaces a
    // few last bits away from where the scene's shaders did: the test
    // failed almost everywhere and passed pixel by pixel, differently each
    // frame, so the car's shadow mostly went missing and blinked. They now
    // test LEQUAL with a small offset toward the eye, independent of the
    // state earlier draws left, which returns after.
    struct ReceiverDepthOffset {
        bool enabled = false;
        float factor = 0.0f;
        float units = 0.0f;
        VkCompareOp function = VK_COMPARE_OP_LESS;
    };
    const auto beginReceiverDepthOffset = [&]() {
        ReceiverDepthOffset previous;
        const auto saved = ds.Save();
        previous.enabled = saved.desc.depthBias != 0u;
        previous.units = saved.depthBias[0];
        previous.factor = saved.depthBias[2];
        previous.function = ds.DepthCompareOp();
        ds.PolygonOffsetEnable(true);
        ds.PolygonOffsetValues(-1.0f, -4.0f);
        ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
        return previous;
    };
    const auto endReceiverDepthOffset = [&](const ReceiverDepthOffset &previous) {
        ds.PolygonOffsetValues(previous.factor, previous.units);
        if (!previous.enabled) ds.PolygonOffsetEnable(false);
        ds.DepthCompare(previous.function);
    };
    // vehicleShadowsPart_: 0 everything; 1 the water and the state the
    // receivers leave, without drawing them; 2 the shadows only (drawn
    // after the headlight pass and the lamp reflections).
    const int part = vehicleShadowsPart_;
    if (!liveVehicleShadows.empty()) {
        const bool reuseSceneDepth = VehicleGroundEffectCanReuseSceneDepth(
                vehicleCamera != nullptr);
        const ReceiverDepthOffset receiverOffset = beginReceiverDepthOffset();
        // The local-effect draw keeps the synchronous camera while the loaded
        // track depth belongs to the preceding scene camera. Native submits a
        // visibility-selected receiver list; do not reject that reconstructed
        // list against a depth image from a different projection.
        if (!reuseSceneDepth) ds.DepthTest(false);
        ds.DepthWrite(false);
        ds.CullEnable(true);
        ds.CullFace(VK_CULL_MODE_BACK_BIT);
        ds.BlendEnable(true);
        ds.BlendFunc(VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ZERO);
        ds.UseProgram(vehicleShadowReceiverProgram_.get());
        const glm::mat4 &groundEffectViewProjection =
                NativeVehicleGroundEffectCameraSample(
                        viewProjection,
                        vehicleCamera != nullptr
                                ? &vehicleViewProjection
                                : nullptr);
        ds.SetMatrix4(vehicleShadowReceiverViewProjectionSlot_, glm::value_ptr(groundEffectViewProjection), 1, false);
        ds.Set(vehicleShadowReceiverInverseViewportSlot_, 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height));
        ds.SetTexture(vehicleShadowReceiverDistanceRampTextureSlot_, vehicleShadowDistanceRampTexture_);
        if (receiverWorldBoxes_.size() != scene_->instances.size() ||
            receiverWorldBoxesScene_ != scene_.get()) {
            receiverWorldBoxes_.assign(scene_->instances.size(), NativeShadowBox{});
            receiverWorldBoxReady_.assign(scene_->instances.size(), 0u);
            // Whether an instance may receive, but for its visibility and
            // mip level. Generated arena geometry is absent from the native
            // item receiver list; it is still rendered in the opaque scene.
            receiverEligible_.assign(scene_->instances.size(), 0u);
            for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
                const auto &instance = scene_->instances[index];
                receiverEligible_[index] = !instance.dynamicVehicle && !instance.dynamicCloud &&
                        instance.purpose != sandbox::PhysicsSandboxScenePurpose::Generated &&
                        instance.meshIndex < meshes_.size() && instance.materialIndex < scene_->materials.size() &&
                        HasRaceColorMaterialDefinition(scene_->materials[instance.materialIndex]);
            }
            receiverWorldBoxesScene_ = scene_.get();
        }
        // Per chunk of the opaque instances, those each shadow reaches,
        // with their models, in order. A receiver may be eligible (the
        // scene's), visible, at an active mip level, inside a shadow's
        // footprint and on screen; the tests are independent, so the ones
        // reading compact per-instance arrays go first. Each touches only
        // its own instance's box, so chunks run in parallel.
        constexpr std::size_t ChunkReceivers = 512u;
        const std::size_t shadowCount = liveVehicleShadows.size();
        std::vector<std::vector<std::pair<std::uint32_t, glm::mat4>>> &receiverHits = receiverHits_;
        const std::size_t receiverChunks = (worldOpaque.size() + ChunkReceivers - 1u) / ChunkReceivers;
        // One more list per shadow after the opaque chunks: the +415
        // output-alpha receivers, drawn after the opaque ones.
        const std::size_t hitChunks = receiverChunks + 1u;
        receiverHits.resize(hitChunks * shadowCount);
        const auto reaches = [&](const NativeShadowBox &box, std::size_t shadowIndex) {
            const glm::mat4 &projector = liveVehicleShadows[shadowIndex].projector;
            return !NativeVehicleShadowReceiverClearlyOutsideFootprint(box, projector) &&
                    NativeVehicleShadowReceiverIntersectsFootprint(box, projector);
        };
        // One opaque instance's receiver tests: each hit goes to
        // hit(shadow, receiver, model), in shadow order.
        const auto testInstance = [&](const sandbox::PhysicsSandboxRenderInstance *instance, const auto &hit) {
            const std::size_t receiverIndex = static_cast<std::size_t>(
                    instance - scene_->instances.data());
            if (receiverEligible_[receiverIndex] == 0u) return;
            std::uint32_t reached = 0u;
            if (receiverWorldBoxReady_[receiverIndex]) {
                for (std::size_t shadowIndex = 0u; shadowIndex < shadowCount; ++shadowIndex) {
                    if (reaches(receiverWorldBoxes_[receiverIndex], shadowIndex)) reached |= 1u << shadowIndex;
                }
                if (reached == 0u) return;
            }
            if (!visibleMipsActive(*instance)) return;
            if (!receiverWorldBoxReady_[receiverIndex]) {
                // Static receivers' world boxes are the same in every
                // frame: model and mesh bounds come from the scene.
                const auto &boundsMesh = scene_->meshes[instance->meshIndex];
                const glm::vec3 boundsMinimum{
                        boundsMesh.boundsMin.x, boundsMesh.boundsMin.y,
                        boundsMesh.boundsMin.z};
                const glm::vec3 boundsMaximum{
                        boundsMesh.boundsMax.x, boundsMesh.boundsMax.y,
                        boundsMesh.boundsMax.z};
                receiverWorldBoxes_[receiverIndex] = TransformNativeShadowBox(
                        NativeShadowBox{0.5f * (boundsMinimum + boundsMaximum),
                                        0.5f * (boundsMaximum - boundsMinimum)},
                        instanceModel(*instance));
                receiverWorldBoxReady_[receiverIndex] = 1u;
                for (std::size_t shadowIndex = 0u; shadowIndex < shadowCount; ++shadowIndex) {
                    if (reaches(receiverWorldBoxes_[receiverIndex], shadowIndex)) reached |= 1u << shadowIndex;
                }
                if (reached == 0u) return;
            }
            const glm::mat4 model = instanceModel(*instance);
            const auto &sourceMesh = scene_->meshes[instance->meshIndex];
            const glm::vec3 localMinimum{
                    sourceMesh.boundsMin.x, sourceMesh.boundsMin.y,
                    sourceMesh.boundsMin.z};
            const glm::vec3 localMaximum{
                    sourceMesh.boundsMax.x, sourceMesh.boundsMax.y,
                    sourceMesh.boundsMax.z};
            const NativeShadowBox receiver{
                    0.5f * (localMinimum + localMaximum),
                    0.5f * (localMaximum - localMinimum)};
            const int materialMode =
                    instance->materialIndex < materialModes_.size()
                    ? materialModes_[instance->materialIndex] : 0;
            const Mesh &mesh = meshes_[instance->meshIndex];
            // Procedural and subvisual vertices may move beyond the
            // archived mesh box; leave those draws to GPU clipping.
            if (!mesh.sprite && materialMode != 22 &&
                materialMode != 37 &&
                !ShadowBoxIntersectsClipVolume(
                        receiver, groundEffectViewProjection * model)) {
                return;
            }
            for (std::size_t shadowIndex = 0u; shadowIndex < shadowCount; ++shadowIndex) {
                if ((reached & (1u << shadowIndex)) != 0u) hit(shadowIndex, static_cast<std::uint32_t>(receiverIndex), model);
            }
        };
        const auto testReceiver = [&](std::size_t opaque, const auto &hit) { testInstance(worldOpaque[opaque], hit); };
        const auto clearHits = [&](std::size_t chunk) {
            for (std::size_t shadowIndex = 0u; shadowIndex < shadowCount; ++shadowIndex) {
                receiverHits[chunk * shadowCount + shadowIndex].clear();
            }
        };
        // Receivers are static (their boxes the same in every frame): kept
        // in cells of the opaque list, a cell clearly outside every
        // shadow's footprint leaves all its receivers out, as their own
        // tests would (NativeVehicleShadowReceiverClearlyOutsideFootprint on
        // a box holding theirs). The others are tested in list order.
        if (receiverCells_.generation != classifiedGeneration_ || receiverCells_.scene != scene_.get()) {
            // Static receivers: a box from the mesh bounds and the world
            // transform, the one the receiver test builds (instanceModel is
            // that transform for them).
            BuildOpaqueCells(receiverCells_, worldOpaque, classifiedGeneration_, scene_.get(), [&](std::size_t position, NativeShadowBox *box) {
                const std::size_t index = static_cast<std::size_t>(worldOpaque[position] - scene_->instances.data());
                if (receiverEligible_[index] == 0u) return 0;
                if (!receiverWorldBoxReady_[index]) {
                    const auto &instance = scene_->instances[index];
                    const auto &mesh = scene_->meshes[instance.meshIndex];
                    const glm::vec3 minimum{mesh.boundsMin.x, mesh.boundsMin.y, mesh.boundsMin.z};
                    const glm::vec3 maximum{mesh.boundsMax.x, mesh.boundsMax.y, mesh.boundsMax.z};
                    receiverWorldBoxes_[index] = TransformNativeShadowBox(
                            NativeShadowBox{0.5f * (minimum + maximum), 0.5f * (maximum - minimum)},
                            instanceModel(instance));
                    receiverWorldBoxReady_[index] = 1u;
                }
                *box = receiverWorldBoxes_[index];
                return 1;
            });
        }
        for (std::size_t chunk = 0u; chunk < hitChunks; ++chunk) clearHits(chunk);
        std::vector<std::uint32_t> &candidates = opaqueCandidates_;
        OpaqueCandidates(receiverCells_, &candidates, [&](const NativeShadowBox &cellBox) {
            for (std::size_t shadowIndex = 0u; shadowIndex < shadowCount; ++shadowIndex) {
                if (!NativeVehicleShadowReceiverClearlyOutsideFootprint(cellBox, liveVehicleShadows[shadowIndex].projector))
                    return false;
            }
            return true;
        });
        // Ranges of candidates are tested in parallel, each keeping its hits
        // in candidate order; they join their chunks' lists range by range,
        // the order a serial pass gives.
        constexpr std::size_t RangeCandidates = 128u;
        const std::size_t ranges = (candidates.size() + RangeCandidates - 1u) / RangeCandidates;
        auto &rangeHits = receiverRangeHits_;
        if (rangeHits.size() < ranges) rangeHits.resize(ranges);
        parallelChunks(ranges, 1u, [&](std::size_t, std::size_t first, std::size_t last) {
            for (std::size_t range = first; range < last; ++range) {
                auto &hits = rangeHits[range];
                hits.clear();
                const std::size_t end = std::min(candidates.size(), (range + 1u) * RangeCandidates);
                for (std::size_t at = range * RangeCandidates; at < end; ++at) {
                    const std::uint32_t opaque = candidates[at];
                    testReceiver(opaque, [&](std::size_t shadowIndex, std::uint32_t receiver, const glm::mat4 &model) {
                        hits.push_back({static_cast<std::uint32_t>((opaque / ChunkReceivers) * shadowCount + shadowIndex),
                                        receiver, model});
                    });
                }
            }
        });
        for (std::size_t range = 0u; range < ranges; ++range) {
            for (const auto &hit : rangeHits[range]) receiverHits[hit.list].emplace_back(hit.receiver, hit.model);
        }
        for (const auto *instance : frame.outputAlphaReceivers) {
            testInstance(instance, [&](std::size_t shadowIndex, std::uint32_t receiver, const glm::mat4 &model) {
                receiverHits[receiverChunks * shadowCount + shadowIndex].emplace_back(receiver, model);
            });
        }
        if (profile != nullptr) profile->Count("receiver candidates", static_cast<long>(candidates.size()));
        for (std::size_t shadowIndex = 0u;
             shadowIndex < liveVehicleShadows.size(); ++shadowIndex) {
            ds.SetMatrix4(vehicleShadowReceiverProjectorSlot_, glm::value_ptr(
                                       liveVehicleShadows[shadowIndex].projector), 1, false);
            ds.SetFloats(vehicleShadowReceiverLightDirectionSlot_, glm::value_ptr(liveVehicleShadows[shadowIndex].
                                                lightDirection), 3u, 1);
            ds.SetFloats(vehicleShadowReceiverDistanceFadePlaneSlot_, glm::value_ptr(liveVehicleShadows[shadowIndex].
                                                distanceFadePlane), 4u, 1);
            ds.Set(vehicleShadowReceiverSurfaceAttenuationSlot_, liveVehicleShadows[shadowIndex].surfaceAttenuation
                            ? true : false);
            ds.SetFloats(vehicleShadowReceiverBoundsMinimumSlot_, glm::value_ptr(liveVehicleShadows[shadowIndex].
                                                boundsMinimum), 3u, 1);
            ds.SetFloats(vehicleShadowReceiverBoundsMaximumSlot_, glm::value_ptr(liveVehicleShadows[shadowIndex].
                                                boundsMaximum), 3u, 1);
            ds.Set(vehicleShadowReceiverClipVolumeSlot_, liveVehicleShadows[shadowIndex].clipVolume
                                ? true : false);
            ds.SetTexture(vehicleShadowReceiverTextureSlot_, vehicleShadowTextures_[shadowIndex]);
            // The receivers in order, each through its slot (see
            // VehicleShadowReceiverVertexShader); consecutive receivers with
            // the same vertex input draw as one indirect draw, which keeps
            // their order (the blend multiplies).
            constexpr std::size_t SlotWords = 20u;
            std::size_t count = 0u;
            for (std::size_t chunk = 0u; chunk < hitChunks; ++chunk) {
                count += receiverHits[chunk * shadowCount + shadowIndex].size();
            }
            if (count == 0u) continue;
            std::vector<std::uint32_t> &slotWords = receiverSlotWords_;
            std::vector<VkDrawIndexedIndirectCommand> &commands = receiverCommands_;
            std::vector<std::uint32_t> &meshOf = receiverMeshes_;
            slotWords.assign((count + 1u) * SlotWords, 0u);
            commands.resize(count);
            meshOf.resize(count);
            std::size_t next = 0u;
            for (std::size_t chunk = 0u; chunk < hitChunks; ++chunk) {
                for (const auto &[receiver, model] : receiverHits[chunk * shadowCount + shadowIndex]) {
                    const auto *instance = &scene_->instances[receiver];
                    const Mesh &mesh = meshes_[instance->meshIndex];
                    const auto [frameBaseVertex, frameWeight] = meshDrawFrame(mesh, instance->materialIndex, true);
                    std::uint32_t *words = slotWords.data() + (next + 1u) * SlotWords;
                    std::memcpy(words, glm::value_ptr(model), sizeof model);
                    std::memcpy(&words[16], &frameWeight, sizeof frameWeight);
                    words[17] = scene_->meshes[instance->meshIndex].hasNormals ? 1u : 0u;
                    VkDrawIndexedIndirectCommand &command = commands[next];
                    command.indexCount = mesh.indexCount;
                    command.instanceCount = 1u;
                    command.firstIndex = mesh.shared ? mesh.sharedFirstIndex : 0u;
                    command.vertexOffset = frameBaseVertex +
                            static_cast<std::int32_t>(mesh.shared ? mesh.sharedFirstVertex : 0u);
                    command.firstInstance = static_cast<std::uint32_t>(next + 1u);
                    // The program reads no vertex color: either shared
                    // array serves.
                    meshOf[next] = mesh.shared ? ~0u : instance->meshIndex;
                    ++next;
                }
            }
            const vk::RingSpan slotSpan = ds.Stream(slotWords.data(), slotWords.size() * sizeof(std::uint32_t));
            const vk::RingSpan commandSpan =
                    ds.Stream(commands.data(), commands.size() * sizeof(VkDrawIndexedIndirectCommand));
            ds.StorageBuffer(static_cast<std::uint32_t>(vehicleShadowReceiverSlotsBinding_), slotSpan.buffer,
                             slotSpan.offset);
            ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
            for (std::size_t first = 0u; first < count;) {
                std::size_t last = first + 1u;
                while (last < count && meshOf[last] == meshOf[first]) ++last;
                if (meshOf[first] == ~0u) {
                    ds.Vertices() = sharedVertexInputs_[0];
                } else {
                    useMeshInput(ds, meshes_[meshOf[first]]);
                }
                if (part != 1)
                ds.DrawIndexedIndirect(commandSpan.buffer,
                                       commandSpan.offset + first * sizeof(VkDrawIndexedIndirectCommand),
                                       static_cast<std::uint32_t>(last - first),
                                       sizeof(VkDrawIndexedIndirectCommand));
                if (profile != nullptr) profile->Count("receiver runs");
                first = last;
            }
            if (profile != nullptr) profile->Count("receivers", static_cast<long>(count));
        }
        ds.BlendEnable(false);
        if (!reuseSceneDepth) ds.DepthTest(true);
        ds.DepthWrite(true);
        ds.UseProgram(program_.get());
        endReceiverDepthOffset(receiverOffset);
    }
    ds.BlendEnable(false);
    ds.DepthWrite(true);
    if (part != 2) drawInstances(water);
    if (part != 1 && vehicleContactShadowProjectorEnabled_ &&
        vehicleProjectorTexture_ != 0u &&
        CACHED_GETENV("FOREVERVIEWER_NO_PROJECTOR") == nullptr) {
        const sandbox::PhysicsSandboxRenderLight *projector = nullptr;
        for (const auto &light : scene_->lights) {
            if (light.dynamicVehicle && light.visible && localVehicleVisible_ &&
                light.lodLevel == activeVehicleLod &&
                light.type ==
                        sandbox::PhysicsSandboxRenderLightType::Frustum &&
                light.frustumOrthographic &&
                light.frustumHalfExtents.x > 0.0f &&
                light.frustumHalfExtents.y > 0.0f &&
                light.frustumHalfExtents.z > 0.0f) {
                projector = &light;
                break;
            }
        }
        if (projector != nullptr) {
            // The static contact bitmap is a CPlugVolumeShadow attached to
            // the retained corpus. Its archived frame receives no wheel lift.
            const glm::mat4 &contactVehicleToWorld =
                    NativeVehicleContactShadowSample(
                            vehicleToWorld, &effectVehicleToWorld);
            const glm::mat4 projectorWorld = contactVehicleToWorld *
                    ToMatrix(projector->worldTransform);
            const glm::mat4 projectorWorldToLocal =
                    glm::inverse(projectorWorld);
            const glm::vec4 centerHalf{
                    projector->frustumCenter.x,
                    projector->frustumCenter.y,
                    projector->frustumHalfExtents.x,
                    projector->frustumHalfExtents.y};
            const glm::vec2 depthCenterHalf{
                    projector->frustumCenter.z,
                    projector->frustumHalfExtents.z};
            const glm::vec2 depthScaleOffset =
                    NativeVehicleContactShadowDepthScaleOffset(
                            depthCenterHalf.x, depthCenterHalf.y);
            const glm::vec4 projectorUvScaleOffset =
                    NativeVehicleProjectorUvScaleOffset(
                            glm::vec2(projector->frustumCenter.x,
                                      projector->frustumCenter.y),
                            glm::vec2(projector->frustumHalfExtents.x,
                                      projector->frustumHalfExtents.y));
            ds.UseProgram(vehicleProjectorProgram_.get());
            const glm::mat4 &groundEffectViewProjection =
                    NativeVehicleContactShadowSample(
                            viewProjection,
                            vehicleCamera != nullptr
                                    ? &vehicleViewProjection
                                    : nullptr);
            ds.SetMatrix4(vehicleProjectorViewProjectionSlot_, glm::value_ptr(
                                       groundEffectViewProjection), 1, false);
            ds.Set(vehicleProjectorViewportOffsetSlot_, NativeVehicleCommonViewportOriginScale / width, -NativeVehicleCommonViewportOriginScale / height);
            ds.SetMatrix4(vehicleProjectorWorldToLocalSlot_, glm::value_ptr(projectorWorldToLocal), 1, false);
            ds.SetFloats(vehicleProjectorCenterHalfSlot_, glm::value_ptr(centerHalf), 4u, 1);
            ds.SetFloats(vehicleProjectorDepthCenterHalfSlot_, glm::value_ptr(depthCenterHalf), 2u, 1);
            ds.SetFloats(vehicleProjectorDepthScaleOffsetSlot_, glm::value_ptr(depthScaleOffset), 2u, 1);
            ds.SetFloats(vehicleProjectorUvScaleOffsetSlot_, glm::value_ptr(projectorUvScaleOffset), 4u, 1);
            ds.SetTexture(vehicleProjectorTextureSlot_, vehicleProjectorTexture_);
            ds.BlendEnable(true);
            // GxLightFrustum archives one of the four native projector
            // blend pairs in flags bits 7..10.
            switch ((projector->frustumFlags >> 7u) & 0xfu) {
            case 0u:
                ds.BlendFunc(VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ONE);
                break;
            case 2u:
                ds.BlendFunc(VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE);
                break;
            case 3u:
                ds.BlendFunc(VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_SRC_COLOR);
                break;
            case 1u:
            default:
                ds.BlendFunc(VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ZERO);
                break;
            }
            ds.DepthWrite(false);
            // The fragment shader discards everything outside the projector
            // box, so an instance whose world box lies wholly outside it
            // draws nothing; the margin covers rounding.
            const glm::mat3 projectorRotation(projectorWorldToLocal);
            const glm::mat3 projectorExtent(glm::abs(projectorRotation[0]),
                                            glm::abs(projectorRotation[1]),
                                            glm::abs(projectorRotation[2]));
            const glm::vec3 projectorCenter(centerHalf.x, centerHalf.y,
                                            depthCenterHalf.x);
            const glm::vec3 projectorHalf(centerHalf.z, centerHalf.w,
                                          depthCenterHalf.y);
            const auto outsideProjectorBox = [&](const glm::vec3 &worldCenter, const glm::vec3 &worldHalf) {
                const glm::vec3 center = glm::vec3(projectorWorldToLocal * glm::vec4(worldCenter, 1.0f));
                const glm::vec3 half = projectorExtent * worldHalf;
                const glm::vec3 gap = glm::abs(center - projectorCenter) - half - projectorHalf;
                const glm::vec3 margin = 1e-3f * (glm::abs(center) + half + projectorHalf + 1.0f);
                return glm::any(glm::greaterThan(gap, margin));
            };
            const auto outsideProjector = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
                const auto &box = instanceWorldBoxes_[static_cast<std::size_t>(
                        &instance - scene_->instances.data())];
                if (box[3] < 0.0f) return false;
                return outsideProjectorBox(glm::vec3(box[0], box[1], box[2]), glm::vec3(box[3], box[4], box[5]));
            };
            // Whether an instance may receive, but for its visibility, mip
            // level and place: the scene's.
            if (projectorEligibleScene_ != scene_.get() || projectorEligible_.size() != scene_->instances.size()) {
                projectorEligible_.assign(scene_->instances.size(), 0u);
                for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
                    const auto &instance = scene_->instances[index];
                    projectorEligible_[index] = !instance.dynamicVehicle && !instance.dynamicCloud &&
                            instance.meshIndex < meshes_.size() &&
                            instance.materialIndex < scene_->materials.size() &&
                            HasRaceColorMaterialDefinition(scene_->materials[instance.materialIndex]);
                }
                projectorEligibleScene_ = scene_.get();
            }
            // The receivers, tested in parallel (each test reads only its
            // instance; the compact arrays first), draw in order.
            // Instances are static (their boxes the same in every frame): a
            // cell of them outside the projector's box leaves all out, as
            // their own tests would (see BuildOpaqueCells); the others are
            // tested in list order.
            if (projectorCells_.generation != classifiedGeneration_ || projectorCells_.scene != scene_.get()) {
                BuildOpaqueCells(projectorCells_, worldOpaque, classifiedGeneration_, scene_.get(), [&](std::size_t position, NativeShadowBox *box) {
                    const std::size_t index = static_cast<std::size_t>(worldOpaque[position] - scene_->instances.data());
                    if (projectorEligible_[index] == 0u) return 0;
                    const auto &bounds = instanceWorldBoxes_[index];
                    if (bounds[3] < 0.0f) return 2;
                    *box = {glm::vec3(bounds[0], bounds[1], bounds[2]), glm::vec3(bounds[3], bounds[4], bounds[5])};
                    return 1;
                });
            }
            std::vector<std::uint32_t> &projectorCandidates = opaqueCandidates_;
            OpaqueCandidates(projectorCells_, &projectorCandidates, [&](const NativeShadowBox &cellBox) {
                return outsideProjectorBox(cellBox.center, cellBox.half);
            });
            std::vector<std::uint8_t> projectorReceives(projectorCandidates.size(), 0u);
            parallelChunks(projectorCandidates.size(), 1024u, [&](std::size_t, std::size_t first, std::size_t last) {
                for (std::size_t candidate = first; candidate < last; ++candidate) {
                    const sandbox::PhysicsSandboxRenderInstance *instance = worldOpaque[projectorCandidates[candidate]];
                    projectorReceives[candidate] = !outsideProjector(*instance) && visibleMipsActive(*instance);
                }
            });
            // Fragments outside the box's screen rectangle are discarded
            // too: a scissor keeps them from being shaded. The rectangle
            // bounds the box's projected corners, widened by two pixels for
            // the viewport offset and rounding; a box reaching behind the
            // eye keeps the whole target.
            std::optional<std::array<std::int32_t, 4>> projectorScissor;
            {
                glm::vec2 low(std::numeric_limits<float>::max());
                glm::vec2 high(std::numeric_limits<float>::lowest());
                bool inFront = true;
                for (unsigned corner = 0u; corner < 8u && inFront; ++corner) {
                    const glm::vec3 local(
                            projectorCenter.x + ((corner & 1u) != 0u ? projectorHalf.x : -projectorHalf.x),
                            projectorCenter.y + ((corner & 2u) != 0u ? projectorHalf.y : -projectorHalf.y),
                            projectorCenter.z + ((corner & 4u) != 0u ? projectorHalf.z : -projectorHalf.z));
                    const glm::vec4 clip = groundEffectViewProjection * (projectorWorld * glm::vec4(local, 1.0f));
                    if (!(clip.w > 1e-4f)) {
                        inFront = false;
                        break;
                    }
                    const glm::vec2 pixel((clip.x / clip.w * 0.5f + 0.5f) * static_cast<float>(width),
                                          (clip.y / clip.w * 0.5f + 0.5f) * static_cast<float>(height));
                    low = glm::min(low, pixel);
                    high = glm::max(high, pixel);
                }
                if (inFront && glm::all(glm::lessThan(glm::abs(low), glm::vec2(1e6f))) &&
                    glm::all(glm::lessThan(glm::abs(high), glm::vec2(1e6f)))) {
                    const std::int32_t x0 = std::max(0, static_cast<std::int32_t>(std::floor(low.x)) - 2);
                    const std::int32_t y0 = std::max(0, static_cast<std::int32_t>(std::floor(low.y)) - 2);
                    const std::int32_t x1 = std::min(static_cast<std::int32_t>(width), static_cast<std::int32_t>(std::ceil(high.x)) + 2);
                    const std::int32_t y1 = std::min(static_cast<std::int32_t>(height), static_cast<std::int32_t>(std::ceil(high.y)) + 2);
                    projectorScissor = std::array<std::int32_t, 4>{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
                }
            }
            const ReceiverDepthOffset projectorOffset = beginReceiverDepthOffset();
            const bool scissorWasEnabled = ds.ScissorEnabled();
            std::array<std::int32_t, 4> previousScissor{};
            if (projectorScissor && !scissorWasEnabled) {
                previousScissor = ds.ScissorBox();
                ds.ScissorEnable(true);
                ds.ScissorBox((*projectorScissor)[0], (*projectorScissor)[1], (*projectorScissor)[2], (*projectorScissor)[3]);
            }
            ModelDraws projectorDraws;
            projectorDraws.modelLocation = vehicleProjectorModelSlot_;
            projectorDraws.weightLocation = vehicleProjectorSubVisualWeightSlot_;
            for (std::size_t candidate = 0u; candidate < projectorCandidates.size(); ++candidate) {
                if (projectorReceives[candidate] == 0u) continue;
                const sandbox::PhysicsSandboxRenderInstance *instance = worldOpaque[projectorCandidates[candidate]];
                const glm::mat4 model = instanceModel(*instance);
                if (const char *value =
                            CACHED_GETENV("FOREVERVIEWER_INSTANCE_INFO")) {
                    const std::size_t projectorInstanceIndex =
                            static_cast<std::size_t>(
                                    instance - scene_->instances.data());
                    if (projectorInstanceIndex == static_cast<std::size_t>(
                            std::strtoull(value, nullptr, 10))) {
                        const glm::mat4 local =
                                projectorWorldToLocal * model;
                        const glm::mat4 screen = groundEffectViewProjection * model;
                        const auto printProjectorRow = [&local](
                                const char *name, int row, float scale,
                                float translation) {
                            std::fprintf(stderr,
                                         "viewer projector %s="
                                         "%g,%g,%g,%g\n",
                                         name,
                                         scale * local[0][row],
                                         scale * local[1][row],
                                         scale * local[2][row],
                                         translation +
                                                 scale * local[3][row]);
                        };
                        printProjectorRow(
                                "u", 0, -0.5f / centerHalf.z,
                                0.5f + 0.5f * centerHalf.x /
                                               centerHalf.z);
                        printProjectorRow(
                                "v", 1, -0.5f / centerHalf.w,
                                0.5f + 0.5f * centerHalf.y /
                                               centerHalf.w);
                        printProjectorRow(
                                "depth", 2,
                                -0.5f / depthCenterHalf.y,
                                0.5f + 0.5f * depthCenterHalf.x /
                                               depthCenterHalf.y);
                        printProjectorRow(
                                "fade", 2, depthScaleOffset.x,
                                depthScaleOffset.y);
                        for (int row = 0; row < 4; ++row) {
                            std::fprintf(stderr,
                                         "viewer projector screen%d="
                                         "%g,%g,%g,%g\n",
                                         row, screen[0][row],
                                         screen[1][row], screen[2][row],
                                         screen[3][row]);
                        }
                    }
                }
                drawWithModel(projectorDraws, *instance, model);
            }
            if (projectorScissor && !scissorWasEnabled) {
                ds.ScissorEnable(false);
                ds.ScissorBox(previousScissor[0], previousScissor[1], previousScissor[2], previousScissor[3]);
            }
            endReceiverDepthOffset(projectorOffset);
            ds.DepthWrite(true);
            ds.BlendEnable(false);
            ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
            ds.UseProgram(program_.get());
        }
    }
}

}  // namespace foreverviewer
