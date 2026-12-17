#include "app/viewer/renderer_vehicle_shadows.h"

#include "app/viewer/authored_prelight.h"
#include "app/viewer/authored_tselfi.h"
#include "app/viewer/authored_world_pass.h"
#include "app/viewer/block_skin_images.h"
#include "app/viewer/cloud_composition.h"
#include "app/viewer/draw_profile.h"
#include "app/viewer/frame_side_work.h"
#include "app/viewer/hud_layout.h"
#include "app/viewer/hud_speed_distance.h"
#include "app/viewer/hud_timer.h"
#include "app/viewer/installed_user_content.h"
#include "app/viewer/instance_derived_values.h"
#include "app/viewer/lightmap_cache_identity.h"
#include "app/viewer/load_parallel.h"
#include "app/viewer/material_mood.h"
#include "app/viewer/mood_image_binding.h"
#include "app/viewer/native_bay_interior.h"
#include "app/viewer/native_bink_color.h"
#include "app/viewer/native_bink_texture.h"
#include "app/viewer/native_camera_projection.h"
#include "app/viewer/native_camera_transform.h"
#include "app/viewer/native_capture_lighting.h"
#include "app/viewer/native_cloud_light_occ.h"
#include "app/viewer/native_cloud_motion.h"
#include "app/viewer/native_cloud_visibility.h"
#include "app/viewer/native_colors_arithmetic.h"
#include "app/viewer/native_colors_tile.h"
#include "app/viewer/native_dds_texture.h"
#include "app/viewer/native_deferred_real_queue.h"
#include "app/viewer/native_directional_body.h"
#include "app/viewer/native_directional_shadow.h"
#include "app/viewer/native_dxt_texture.h"
#include "app/viewer/native_fixed_sky.h"
#include "app/viewer/native_height_effects_texture.h"
#include "app/viewer/native_height_normal_texture.h"
#include "app/viewer/native_jpeg_image.h"
#include "app/viewer/native_jpeg_texture.h"
#include "app/viewer/native_lightmap_layout.h"
#include "app/viewer/native_main_raster.h"
#include "app/viewer/native_main_shader_visibility.h"
#include "app/viewer/native_normalization_cube.h"
#include "app/viewer/native_packed_geometry.h"
#include "app/viewer/native_projector_color.h"
#include "app/viewer/native_projector_image_gpu.h"
#include "app/viewer/native_render_device.h"
#include "app/viewer/native_render_radix_sort.h"
#include "app/viewer/native_scene_fx_graph.h"
#include "app/viewer/native_scene_fx_runtime.h"
#include "app/viewer/native_scene_target.h"
#include "app/viewer/native_scene_texture.h"
#include "app/viewer/native_screen_texture.h"
#include "app/viewer/native_shader_pass_samplers.h"
#include "app/viewer/native_shader_uv.h"
#include "app/viewer/native_shadow_cascades.h"
#include "app/viewer/native_shadow_caster_cache.h"
#include "app/viewer/native_shadow_caster_scene.h"
#include "app/viewer/native_shadow_group.h"
#include "app/viewer/native_shadow_volume.h"
#include "app/viewer/native_specular_lut_texture.h"
#include "app/viewer/native_surface_sampler.h"
#include "app/viewer/native_texture_post.h"
#include "app/viewer/native_texture_stage.h"
#include "app/viewer/native_tga_texture.h"
#include "app/viewer/native_tunnel_reflection.h"
#include "app/viewer/native_untextured_vertex_material.h"
#include "app/viewer/native_vehicle_raster.h"
#include "app/viewer/native_vehicle_shadow.h"
#include "app/viewer/native_video_clock.h"
#include "app/viewer/native_visual_projection.h"
#include "app/viewer/native_warp_screen.h"
#include "app/viewer/native_water_camera.h"
#include "app/viewer/native_water_coordinates.h"
#include "app/viewer/native_water_eye.h"
#include "app/viewer/native_water_multisample_target.h"
#include "app/viewer/native_water_parameters.h"
#include "app/viewer/native_water_plane.h"
#include "app/viewer/native_water_resolve_shader.h"
#include "app/viewer/native_water_row_copy.h"
#include "app/viewer/native_water_stencil.h"
#include "app/viewer/native_water_targets.h"
#include "app/viewer/native_world_fixed_state.h"
#include "app/viewer/native_world_local_prelight.h"
#include "app/viewer/native_world_prelight.h"
#include "app/viewer/native_world_sampler_desc.h"
#include "app/viewer/native_world_shader_constants.h"
#include "app/viewer/native_world_specular.h"
#include "app/viewer/native_world_split_prelight.h"
#include "app/viewer/native_world_sprite.h"
#include "app/viewer/native_world_vertex_octree.h"
#include "app/viewer/parity_display.h"
#include "app/viewer/particle_pass_scope.h"
#include "app/viewer/passes/off_scene.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer.h"
#include "app/viewer/renderer_opaque_cells.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/renderer_texture.h"
#include "app/viewer/scene_adapter_time.h"
#include "app/viewer/scene_animation_clock.h"
#include "app/viewer/stadium_grass_mapping.h"
#include "app/viewer/standalone_lightmap_baker.h"
#include "app/viewer/standalone_lightmap_cache.h"
#include "app/viewer/vdep_fence.h"
#include "app/viewer/vehicle_flare_composition.h"
#include "app/viewer/vehicle_flare_occlusion.h"
#include "app/viewer/vehicle_light_from_map.h"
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
#include "app/viewer/vehicle_root_transform.h"
#include "app/viewer/video_playback.h"
#include "app/viewer/water_height_normal.h"
#include "app/viewer/world_fog.h"
#include "app/viewer/world_light_binding.h"
#include "app/viewer/world_packets.h"
#include "app/viewer/world_texture_units.h"
#include "app/vk/load_profile.h"
#include "engine/physics/geometry/geometry_helpers.h"
#include "engine/rendering/native_classic_vertex_color.h"
#include "engine/rendering/native_directional_flare.h"
#include "engine/rendering/native_image_filter.h"
#include "engine/rendering/native_shader_bitmap_updates.h"
#include "engine/rendering/native_shadow_factor.h"
#include "engine/rendering/native_sprite_geometry.h"
#include "engine/rendering/native_water_fog.h"
#include "engine/rendering/native_water_geometry.h"
#include "engine/rendering/plug_tree_visual_mip_selection.h"
#include "engine/resources/plug_file_img.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fid_parameter_types.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/config/directional_scene_light_gbx_reader.h"
#include "format/config/light_map_cache_gbx_reader.h"
#include "format/config/light_map_mood_gbx_reader.h"
#include "format/config/points_in_sphere_gbx_reader.h"
#include "format/config/system_config_display_gbx_reader.h"
#include "format/config/weather_light_gbx_reader.h"
#include "format/effects/colors_gbx_reader.h"
#include "format/effects/depth_of_field_gbx_reader.h"
#include "format/materials/dds_image.h"
#include "format/materials/dxt1_compressor.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/materials/native_bitmap_opacity.h"
#include "format/materials/skin_material_remap_catalog.h"
#include "format/materials/tga_image.h"
#include "format/pack/block_info_catalog/decoration_mood_lighting.h"
#include "format/pack/installed/installed_pack_session.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/static_scene_archive_loader.h"
#include "format/static_solid/static_solid_light_gbx_decoder.h"
#include "world_frag.h"
#include "world_vert.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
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
#include <exception>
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

namespace foreverviewer {
namespace sandbox = forevervalidator::experimental;

void Renderer::DrawVehicleShadowMaps(const OffSceneFrame &frame) {
    vk::DrawState &ds = MainState();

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
    for (const std::uint32_t vehicleInstance : lists_.vehicleInstances) {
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
    if (((options_.directionalVehicleShadowProjectorEnabled &&
          mood_.directionalLightCastsShadows) ||
         options_.positionalVehicleShadowProjectorsEnabled) &&
        vehicleCorpus != nullptr && vehicle_.localVehicleShadowVisible &&
        CACHED_GETENV("FOREVERVIEWER_NO_LIVE_VEHICLE_SHADOWS") == nullptr) {
        const NativeShadowBox localCaster =
                NativeVehicleShadowLocalBox(*vehicleCorpus);
        const NativeShadowBox authoredWorldCaster = TransformNativeShadowBox(
                localCaster, frame.vehicle.effectToWorld);
        NativeShadowBox cachedAuthoredWorldCaster = authoredWorldCaster;
        cachedAuthoredWorldCaster.center =
                vehicle_.directionalVehicleShadowCenterHistory.Observe(
                        frame.state.timeMs, authoredWorldCaster.center);
        NativeShadowBox worldCaster = authoredWorldCaster;
        // Shadow_ComputeWorldPrVolume receives the selected tree's live box.
        // Build its oriented extent in vehicle space, while retaining the
        // exact world center contributed by independently animated children.
        if (frame.vehicle.hasBounds) {
            const NativeShadowBox liveLocalCaster{
                    0.5f * (frame.vehicle.effectLocalBoundsMin + frame.vehicle.effectLocalBoundsMax),
                    0.5f * (frame.vehicle.effectLocalBoundsMax - frame.vehicle.effectLocalBoundsMin)};
            worldCaster = NativeVehicleShadowBoxFromLiveTree(
                    liveLocalCaster, frame.vehicle.effectToWorld, frame.vehicle.effectWorldBoundsMin,
                    frame.vehicle.effectWorldBoundsMax);
        }
        NativeShadowBox suspendedCorpusCaster = worldCaster;
        if (frame.vehicle.hasCollisionBounds) {
            const NativeShadowBox collisionLocalCaster{
                    0.5f * (frame.vehicle.collisionBoundsMin +
                            frame.vehicle.collisionBoundsMax),
                    0.5f * (frame.vehicle.collisionBoundsMax -
                            frame.vehicle.collisionBoundsMin)};
            suspendedCorpusCaster = TransformNativeShadowBox(
                    collisionLocalCaster, frame.vehicle.effectToWorld);
        }
        NativeShadowBox authoredCorpusCaster = suspendedCorpusCaster;
        if (frame.vehicle.hasDirectionalShadowBounds) {
            const NativeShadowBox authoredLocalCaster{
                    0.5f * (frame.vehicle.directionalShadowBoundsMin +
                            frame.vehicle.directionalShadowBoundsMax),
                    0.5f * (frame.vehicle.directionalShadowBoundsMax -
                            frame.vehicle.directionalShadowBoundsMin)};
            authoredCorpusCaster = TransformNativeShadowBox(
                    authoredLocalCaster, frame.vehicle.effectToWorld);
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
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr,
                         "live vehicle shadow bounds=%g,%g,%g-%g,%g,%g "
                         "center=%g,%g,%g\n",
                         casterBoundsMinimum.x, casterBoundsMinimum.y,
                         casterBoundsMinimum.z, casterBoundsMaximum.x,
                         casterBoundsMaximum.y, casterBoundsMaximum.z,
                         casterCenter.x, casterCenter.y, casterCenter.z);
        }
        // At quality five the sun's car shadow is a 009ad7e0 record, made
        // only while the mood's time keeps the car's sun shadow group on.
        const bool sunShadowRecord = options_.directionalVehicleShadowNeedsShadowRecords
                ? !mood_.daytimeCarSunShadowOff
                : mood_.ambientSettings.vehicleShadowCount > 1u;
        if (options_.directionalVehicleShadowProjectorEnabled &&
            mood_.directionalLightCastsShadows &&
            (!options_.directionalVehicleShadowNeedsShadowRecords || sunShadowRecord)) {
            const glm::vec3 direction = glm::normalize(
                    glm::make_vec3(mood_.sunDirection));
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
                 layerIndex < options_.directionalVehicleShadowLayerCount;
                 ++layerIndex) {
                const NativeShadowBox &layerCaster =
                        NativeDirectionalVehicleShadowLayerCaster(
                                worldCaster, collisionCorpusCaster,
                                options_.directionalVehicleShadowLayerCount,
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
                if (RenderDiagnostics::Get().diagnostics) {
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
                // A sun record (see sunShadowRecord) is the base scene's
                // directional light (its archived ShadowIntensity and
                // ShadowColor, the sampled sun color) scaled by the mood's car
                // shadow strength; otherwise the directional pass's fixed factor.
                glm::vec3 sunShadowFactor(NativeDirectionalVehicleShadowFactor);
                if (scene_->directionalLight && sunShadowRecord) {
                    const auto &sun = *scene_->directionalLight;
                    const GmVec3 factor = ComputeNativeDirectionalShadowFactor(
                            {mood_.sunColor[0] * sun.intensity, mood_.sunColor[1] * sun.intensity,
                             mood_.sunColor[2] * sun.intensity},
                            sun.shadowIntensity,
                            {sun.shadowColor[0], sun.shadowColor[1], sun.shadowColor[2]},
                            mood_.ambientSettings.vehicleShadowStrength);
                    sunShadowFactor = glm::vec3(factor.x, factor.y, factor.z);
                }
                if (RenderDiagnostics::Get().diagnostics) {
                    std::fprintf(stderr, "live vehicle sun shadow factor=%g,%g,%g color=%g,%g,%g strength=%g\n",
                                 sunShadowFactor.x, sunShadowFactor.y, sunShadowFactor.z,
                                 mood_.sunColor[0], mood_.sunColor[1], mood_.sunColor[2],
                                 mood_.ambientSettings.vehicleShadowStrength);
                }
                frame.liveVehicleShadows.push_back(LiveVehicleShadow{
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
                if (RenderDiagnostics::Get().diagnostics) {
                    const glm::vec4 &plane =
                            frame.liveVehicleShadows.back().distanceFadePlane;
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
        // fade starts from its box. That center is the car's two physics
        // ticks after the drawn state's tick (the spots aim where the car is
        // then, along its curving path in a loop), not the receiver's 50 ms
        // cache; before three states are known, along the car's velocity.
        const std::uint64_t spotLeadMs = frame.state.timeMs / NativeSpotVehicleShadowTickMs * NativeSpotVehicleShadowTickMs +
                NativeSpotVehicleShadowCasterLeadMs - frame.state.timeMs;
        const std::optional<glm::vec3> spotLead = vehicle_.spotVehicleShadowCenterHistory.Lead(spotLeadMs);
        const glm::vec3 spotCasterCenter = authoredWorldCaster.center +
                (spotLead ? *spotLead
                          : glm::vec3(frame.state.car.linearSpeed.x, frame.state.car.linearSpeed.y,
                                      frame.state.car.linearSpeed.z) *
                                    (static_cast<float>(spotLeadMs) * 0.001f));
        // That record is of the latest physics tick: the authored box turned
        // on by the car's angular velocity over the lead too, whose world
        // box the projectors fit (the car casts from its drawn pose).
        glm::mat3 spotTurn(1.0f);
        {
            const glm::vec3 angular(frame.state.car.angularSpeed.x, frame.state.car.angularSpeed.y,
                                    frame.state.car.angularSpeed.z);
            const float angle = glm::length(angular) * (static_cast<float>(spotLeadMs) * 0.001f);
            if (angle > 1e-6f) spotTurn = glm::mat3(glm::rotate(glm::mat4(1.0f), angle, glm::normalize(angular)));
        }
        std::array<glm::vec3, 8u> spotCasterCorners{};
        glm::vec3 spotCasterHalf(0.0f);
        {
            const glm::mat3 basis = spotTurn * glm::mat3(frame.vehicle.effectToWorld);
            const glm::mat3 absoluteBasis{glm::abs(basis[0]), glm::abs(basis[1]), glm::abs(basis[2])};
            const glm::vec3 half = absoluteBasis * localCaster.half;
            spotCasterHalf = half;
            for (std::size_t corner = 0u; corner < spotCasterCorners.size(); ++corner)
                spotCasterCorners[corner] = spotCasterCenter + glm::vec3(
                        (corner & 1u) != 0u ? half.x : -half.x, (corner & 2u) != 0u ? half.y : -half.y,
                        (corner & 4u) != 0u ? half.z : -half.z);
        }
        for (const auto &light : scene_->lights) {
            if (!options_.positionalVehicleShadowProjectorsEnabled) break;
            if (!light.visible || light.dynamicVehicle ||
                (options_.positionalVehicleShadowFaded && light.nightOnly && !mood_.isNight) ||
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
                    mood_.ambientSettings.vehicleShadowStrength);
            frame.liveVehicleShadows.push_back({
                    projection * lightView,
                    glm::vec3(factor.x, factor.y, factor.z),
                    casterBoundsMinimum,
                    casterBoundsMaximum,
                    lightDirection,
                    glm::vec4(0.0f),
                    // 009b1ee0 takes the lights in order of distance over
                    // shadow radius (squared here: the sort's key).
                    distanceSquared / (light.shadowRadius * light.shadowRadius)});
            if (options_.positionalVehicleShadowFaded) {
                // Unclipped; fades along the projector axis from the
                // caster's nearest depth over ten times the box's largest
                // half extent (Bay, Coast and Island cars, 24.5 to 27 m).
                const glm::vec3 axis = -glm::vec3(lightView[0][2], lightView[1][2], lightView[2][2]);
                const float FadeLength = NativeSpotVehicleShadowFadeLengthPerHalfExtent *
                        std::max(spotCasterHalf.x, std::max(spotCasterHalf.y, spotCasterHalf.z));
                const float startDepth = glm::dot(axis, lightPosition) + minimumDepth;
                frame.liveVehicleShadows.back().distanceFadePlane =
                        glm::vec4(axis / FadeLength, -startDepth / FadeLength);
                frame.liveVehicleShadows.back().clipVolume = false;
            }
        }
        std::sort(frame.liveVehicleShadows.begin(), frame.liveVehicleShadows.end(),
                  [](const auto &left, const auto &right) {
                      return left.distanceSquared < right.distanceSquared;
                  });
        // 009b1ee0 records at most the mood's ShadowCountCarHuman shadows
        // for the car, the sun's first: Day moods keep the sun's alone, Sunset
        // and Night moods add up to three positional lights.
        const bool hasSun = !frame.liveVehicleShadows.empty() && frame.liveVehicleShadows.front().distanceSquared < 0.0f;
        const std::uint32_t moodCount = mood_.ambientSettings.vehicleShadowCount;
        std::size_t positionalAllowed = moodCount > (hasSun ? 1u : 0u)
                ? moodCount - (hasSun ? 1u : 0u) : 0u;
        frame.liveVehicleShadows.erase(
                std::remove_if(frame.liveVehicleShadows.begin(), frame.liveVehicleShadows.end(),
                               [&](const LiveVehicleShadow &shadow) {
                                   if (shadow.distanceSquared < 0.0f) return false;
                                   if (positionalAllowed == 0u) return true;
                                   --positionalAllowed;
                                   return false;
                               }),
                frame.liveVehicleShadows.end());
        const std::size_t shadowCap = options_.positionalVehicleShadowFaded ? 4u : 2u;
        if (frame.liveVehicleShadows.size() > shadowCap) {
            frame.liveVehicleShadows.resize(shadowCap);
        }
    }
    for (std::size_t shadowIndex = 0u;
         shadowIndex < frame.liveVehicleShadows.size(); ++shadowIndex) {
        const LiveVehicleShadow &shadow = frame.liveVehicleShadows[shadowIndex];
        gpu_->SetTarget(TextureTarget(*gpu_, vehicleShadow_.textures[shadowIndex], vehicleShadow_.depthTexture));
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
        ds.UseProgram(vehicleShadowPrograms_.casterProgram.get());
        ds.SetMatrix4(vehicleShadowPrograms_.casterViewProjectionSlot, glm::value_ptr(shadow.projector), 1, false);
        ds.SetFloats(vehicleShadowPrograms_.casterFactorSlot, glm::value_ptr(shadow.factor), 3u, 1);
        // The first vehicle's casting instances, found once per scene.
        if (vehicleShadow_.castersScene != scene_.get() || vehicleShadow_.castersCount != scene_->instances.size()) {
            vehicleShadow_.casters.clear();
            vehicleShadow_.castersCount = scene_->instances.size();
            for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
                const auto &instance = scene_->instances[index];
                if (instance.dynamicVehicle && instance.dynamicVehicleIndex == 0u && instance.castsShadows) {
                    vehicleShadow_.casters.push_back(static_cast<std::uint32_t>(index));
                }
            }
            vehicleShadow_.castersScene = scene_.get();
        }
        ModelDraws casterDraws;
        casterDraws.modelLocation = vehicleShadowPrograms_.casterModelSlot;
        casterDraws.weightLocation = vehicleShadowPrograms_.casterSubVisualWeightSlot;
        for (const std::uint32_t index : vehicleShadow_.casters) {
            const auto &instance = scene_->instances[index];
            if (!instance.visible ||
                !frame.visibility.LodActive(instance, frame.activeVehicleLod) ||
                instance.meshIndex >= geometry_.meshes.size()) {
                continue;
            }
            DrawWithModel(casterDraws, instance, frame.poses.ModelForState(instance, frame.effectsState), frame.spriteFrame,
                          frame.subVisualTimeSeconds);
        }
        ds.DepthTest(false);
        ds.UseProgram(vehicleShadowPrograms_.blurProgram.get());
        ds.Vertices() = vehicleShadow_.vertexInput;
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        gpu_->SetTarget(TextureTarget(*gpu_, vehicleShadow_.scratchTexture));
        ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(ShadowSize), static_cast<float>(ShadowSize));
        ds.SetTexture(vehicleShadowPrograms_.blurTextureSlot, vehicleShadow_.textures[shadowIndex]);
        ds.Set(vehicleShadowPrograms_.blurDirectionSlot, 1.0f / static_cast<float>(ShadowSize), 0.0f);
        ds.Draw(3u);
        gpu_->SetTarget(TextureTarget(*gpu_, vehicleShadow_.textures[shadowIndex], vehicleShadow_.depthTexture));
        ds.SetTexture(vehicleShadowPrograms_.blurTextureSlot, vehicleShadow_.scratchTexture);
        ds.Set(vehicleShadowPrograms_.blurDirectionSlot, 0.0f, 1.0f / static_cast<float>(ShadowSize));
        ds.Draw(3u);
        if (const char *capturePath = CACHED_GETENV(
                    "FOREVERVIEWER_LIVE_SHADOW_CAPTURE")) {
            std::vector<unsigned char> pixels(
                    NativeDirectionalVehicleShadowTextureSize *
                    NativeDirectionalVehicleShadowTextureSize * 3u);
            const auto texels = gpu_->Read(gpu_->ImageOf(vehicleShadow_.textures[shadowIndex]), 0u, 0u, 0, 0,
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
    if (!frame.deferred) ds.RestoreFrom(*offScene_.start, frame.saved);
}

void Renderer::DrawVehicleShadows(VehicleShadowsFrame &frame) {
    const FrameContext &context = frame.context;
    vk::DrawState &ds = MainState();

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
    const int part = vehicleShadow_.sPart;
    if (!frame.liveVehicleShadows.empty()) {
        const bool reuseSceneDepth = VehicleGroundEffectCanReuseSceneDepth(
                context.raceVehicleCamera != nullptr);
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
        ds.UseProgram(vehicleShadowPrograms_.receiverProgram.get());
        const glm::mat4 &groundEffectViewProjection =
                NativeVehicleGroundEffectCameraSample(
                        context.camera.viewProjection,
                        context.raceVehicleCamera != nullptr
                                ? &context.vehicleCamera.viewProjection
                                : nullptr);
        ds.SetMatrix4(vehicleShadowPrograms_.receiverViewProjectionSlot, glm::value_ptr(groundEffectViewProjection), 1, false);
        ds.Set(vehicleShadowPrograms_.receiverInverseViewportSlot, 1.0f / static_cast<float>(context.width), 1.0f / static_cast<float>(context.height));
        ds.SetTexture(vehicleShadowPrograms_.receiverDistanceRampTextureSlot, vehicleShadow_.distanceRampTexture);
        if (receivers_.worldBoxes.size() != scene_->instances.size() ||
            receivers_.worldBoxesScene != scene_.get()) {
            receivers_.worldBoxes.assign(scene_->instances.size(), NativeShadowBox{});
            receivers_.worldBoxReady.assign(scene_->instances.size(), 0u);
            // Whether an instance may receive, but for its visibility and
            // mip level. Generated arena geometry is absent from the native
            // item receiver list; it is still rendered in the opaque scene.
            receivers_.eligible.assign(scene_->instances.size(), 0u);
            for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
                const auto &instance = scene_->instances[index];
                receivers_.eligible[index] = !instance.dynamicVehicle && !instance.dynamicCloud &&
                        instance.purpose != sandbox::PhysicsSandboxScenePurpose::Generated &&
                        instance.meshIndex < geometry_.meshes.size() && instance.materialIndex < scene_->materials.size() &&
                        HasRaceColorMaterialDefinition(scene_->materials[instance.materialIndex]);
            }
            receivers_.worldBoxesScene = scene_.get();
        }
        // Per chunk of the opaque instances, those each shadow reaches,
        // with their models, in order. A receiver may be eligible (the
        // scene's), visible, at an active mip level, inside a shadow's
        // footprint and on screen; the tests are independent, so the ones
        // reading compact per-instance arrays go first. Each touches only
        // its own instance's box, so chunks run in parallel.
        constexpr std::size_t ChunkReceivers = 512u;
        const std::size_t shadowCount = frame.liveVehicleShadows.size();
        std::vector<std::vector<std::pair<std::uint32_t, glm::mat4>>> &receiverHits = receivers_.hits;
        const std::size_t receiverChunks = (lists_.classifiedLists.worldOpaque.size() + ChunkReceivers - 1u) / ChunkReceivers;
        // One more list per shadow after the opaque chunks: the +415
        // output-alpha receivers, drawn after the opaque ones.
        const std::size_t hitChunks = receiverChunks + 1u;
        receiverHits.resize(hitChunks * shadowCount);
        const auto reaches = [&](const NativeShadowBox &box, std::size_t shadowIndex) {
            const glm::mat4 &projector = frame.liveVehicleShadows[shadowIndex].projector;
            return !NativeVehicleShadowReceiverClearlyOutsideFootprint(box, projector) &&
                    NativeVehicleShadowReceiverIntersectsFootprint(box, projector);
        };
        // One opaque instance's receiver tests: each hit goes to
        // hit(shadow, receiver, model), in shadow order.
        const auto testInstance = [&](const sandbox::PhysicsSandboxRenderInstance *instance, const auto &hit) {
            const std::size_t receiverIndex = static_cast<std::size_t>(
                    instance - scene_->instances.data());
            if (receivers_.eligible[receiverIndex] == 0u) return;
            std::uint32_t reached = 0u;
            if (receivers_.worldBoxReady[receiverIndex]) {
                for (std::size_t shadowIndex = 0u; shadowIndex < shadowCount; ++shadowIndex) {
                    if (reaches(receivers_.worldBoxes[receiverIndex], shadowIndex)) reached |= 1u << shadowIndex;
                }
                if (reached == 0u) return;
            }
            if (!context.visibility.VisibleMipsActive(*instance)) return;
            if (!receivers_.worldBoxReady[receiverIndex]) {
                // Static receivers' world boxes are the same in every
                // frame: model and mesh bounds come from the scene.
                const auto &boundsMesh = scene_->meshes[instance->meshIndex];
                const glm::vec3 boundsMinimum{
                        boundsMesh.boundsMin.x, boundsMesh.boundsMin.y,
                        boundsMesh.boundsMin.z};
                const glm::vec3 boundsMaximum{
                        boundsMesh.boundsMax.x, boundsMesh.boundsMax.y,
                        boundsMesh.boundsMax.z};
                receivers_.worldBoxes[receiverIndex] = TransformNativeShadowBox(
                        NativeShadowBox{0.5f * (boundsMinimum + boundsMaximum),
                                        0.5f * (boundsMaximum - boundsMinimum)},
                        context.poses.Model(*instance));
                receivers_.worldBoxReady[receiverIndex] = 1u;
                for (std::size_t shadowIndex = 0u; shadowIndex < shadowCount; ++shadowIndex) {
                    if (reaches(receivers_.worldBoxes[receiverIndex], shadowIndex)) reached |= 1u << shadowIndex;
                }
                if (reached == 0u) return;
            }
            const glm::mat4 model = context.poses.Model(*instance);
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
                    instance->materialIndex < materials_.modes.size()
                    ? materials_.modes[instance->materialIndex] : 0;
            const Mesh &mesh = geometry_.meshes[instance->meshIndex];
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
        const auto testReceiver = [&](std::size_t opaque, const auto &hit) { testInstance(lists_.classifiedLists.worldOpaque[opaque], hit); };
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
        if (receivers_.cells.generation != lists_.classifiedGeneration || receivers_.cells.scene != scene_.get()) {
            // Static receivers: a box from the mesh bounds and the world
            // transform, the one the receiver test builds (instanceModel is
            // that transform for them).
            BuildOpaqueCells(receivers_.cells, lists_.classifiedLists.worldOpaque, lists_.classifiedGeneration, scene_.get(), [&](std::size_t position, NativeShadowBox *box) {
                const std::size_t index = static_cast<std::size_t>(lists_.classifiedLists.worldOpaque[position] - scene_->instances.data());
                if (receivers_.eligible[index] == 0u) return 0;
                if (!receivers_.worldBoxReady[index]) {
                    const auto &instance = scene_->instances[index];
                    const auto &mesh = scene_->meshes[instance.meshIndex];
                    const glm::vec3 minimum{mesh.boundsMin.x, mesh.boundsMin.y, mesh.boundsMin.z};
                    const glm::vec3 maximum{mesh.boundsMax.x, mesh.boundsMax.y, mesh.boundsMax.z};
                    receivers_.worldBoxes[index] = TransformNativeShadowBox(
                            NativeShadowBox{0.5f * (minimum + maximum), 0.5f * (maximum - minimum)},
                            context.poses.Model(instance));
                    receivers_.worldBoxReady[index] = 1u;
                }
                *box = receivers_.worldBoxes[index];
                return 1;
            });
        }
        for (std::size_t chunk = 0u; chunk < hitChunks; ++chunk) clearHits(chunk);
        std::vector<std::uint32_t> &candidates = lists_.opaqueCandidates;
        OpaqueCandidates(receivers_.cells, &candidates, [&](const NativeShadowBox &cellBox) {
            for (std::size_t shadowIndex = 0u; shadowIndex < shadowCount; ++shadowIndex) {
                if (!NativeVehicleShadowReceiverClearlyOutsideFootprint(cellBox, frame.liveVehicleShadows[shadowIndex].projector))
                    return false;
            }
            return true;
        });
        // Ranges of candidates are tested in parallel, each keeping its hits
        // in candidate order; they join their chunks' lists range by range,
        // the order a serial pass gives.
        constexpr std::size_t RangeCandidates = 128u;
        const std::size_t ranges = (candidates.size() + RangeCandidates - 1u) / RangeCandidates;
        auto &rangeHits = receivers_.rangeHits;
        if (rangeHits.size() < ranges) rangeHits.resize(ranges);
        context.scheduler.Chunks(ranges, 1u, [&](std::size_t, std::size_t first, std::size_t last) {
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
        for (const auto *instance : lists_.drawFrameLists.worldOutputAlpha) {
            testInstance(instance, [&](std::size_t shadowIndex, std::uint32_t receiver, const glm::mat4 &model) {
                receiverHits[receiverChunks * shadowCount + shadowIndex].emplace_back(receiver, model);
            });
        }
        if (context.profile != nullptr) context.profile->Count("receiver candidates", static_cast<long>(candidates.size()));
        for (std::size_t shadowIndex = 0u;
             shadowIndex < frame.liveVehicleShadows.size(); ++shadowIndex) {
            ds.SetMatrix4(vehicleShadowPrograms_.receiverProjectorSlot, glm::value_ptr(
                                       frame.liveVehicleShadows[shadowIndex].projector), 1, false);
            ds.SetFloats(vehicleShadowPrograms_.receiverLightDirectionSlot, glm::value_ptr(frame.liveVehicleShadows[shadowIndex].
                                                lightDirection), 3u, 1);
            ds.SetFloats(vehicleShadowPrograms_.receiverDistanceFadePlaneSlot, glm::value_ptr(frame.liveVehicleShadows[shadowIndex].
                                                distanceFadePlane), 4u, 1);
            ds.Set(vehicleShadowPrograms_.receiverSurfaceAttenuationSlot, frame.liveVehicleShadows[shadowIndex].surfaceAttenuation
                            ? true : false);
            ds.SetFloats(vehicleShadowPrograms_.receiverBoundsMinimumSlot, glm::value_ptr(frame.liveVehicleShadows[shadowIndex].
                                                boundsMinimum), 3u, 1);
            ds.SetFloats(vehicleShadowPrograms_.receiverBoundsMaximumSlot, glm::value_ptr(frame.liveVehicleShadows[shadowIndex].
                                                boundsMaximum), 3u, 1);
            ds.Set(vehicleShadowPrograms_.receiverClipVolumeSlot, frame.liveVehicleShadows[shadowIndex].clipVolume
                                ? true : false);
            ds.SetTexture(vehicleShadowPrograms_.receiverTextureSlot, vehicleShadow_.textures[shadowIndex]);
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
            std::vector<std::uint32_t> &slotWords = receivers_.slotWords;
            std::vector<VkDrawIndexedIndirectCommand> &commands = receivers_.commands;
            std::vector<std::uint32_t> &meshOf = receivers_.meshes;
            slotWords.assign((count + 1u) * SlotWords, 0u);
            commands.resize(count);
            meshOf.resize(count);
            std::size_t next = 0u;
            for (std::size_t chunk = 0u; chunk < hitChunks; ++chunk) {
                for (const auto &[receiver, model] : receiverHits[chunk * shadowCount + shadowIndex]) {
                    const auto *instance = &scene_->instances[receiver];
                    const Mesh &mesh = geometry_.meshes[instance->meshIndex];
                    const auto [frameBaseVertex, frameWeight] = MeshDrawFrame(mesh, instance->materialIndex, true, context.times.subVisualTimeSeconds);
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
            ds.StorageBuffer(static_cast<std::uint32_t>(vehicleShadowPrograms_.receiverSlotsBinding), slotSpan.buffer,
                             slotSpan.offset);
            ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
            for (std::size_t first = 0u; first < count;) {
                std::size_t last = first + 1u;
                while (last < count && meshOf[last] == meshOf[first]) ++last;
                if (meshOf[first] == ~0u) {
                    ds.Vertices() = geometry_.sharedVertexInputs[0];
                } else {
                    UseMeshInput(ds, geometry_.meshes[meshOf[first]], context.spriteFrame);
                }
                if (part != 1)
                ds.DrawIndexedIndirect(commandSpan.buffer,
                                       commandSpan.offset + first * sizeof(VkDrawIndexedIndirectCommand),
                                       static_cast<std::uint32_t>(last - first),
                                       sizeof(VkDrawIndexedIndirectCommand));
                if (context.profile != nullptr) context.profile->Count("receiver runs");
                first = last;
            }
            if (context.profile != nullptr) context.profile->Count("receivers", static_cast<long>(count));
        }
        ds.BlendEnable(false);
        if (!reuseSceneDepth) ds.DepthTest(true);
        ds.DepthWrite(true);
        ds.UseProgram(worldProgram_.program.get());
        endReceiverDepthOffset(receiverOffset);
    }
    ds.BlendEnable(false);
    ds.DepthWrite(true);
    if (part != 2) DrawInstances(context, lists_.classifiedLists.water);
    if (part != 1 && options_.vehicleContactShadowProjectorEnabled &&
        sceneTextures_.vehicleProjectorTexture != 0u &&
        CACHED_GETENV("FOREVERVIEWER_NO_PROJECTOR") == nullptr) {
        const sandbox::PhysicsSandboxRenderLight *projector = nullptr;
        for (const auto &light : scene_->lights) {
            if (light.dynamicVehicle && light.visible && vehicle_.localVehicleVisible &&
                light.lodLevel == context.activeVehicleLod &&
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
                            context.vehicle.toWorld, &context.vehicle.effectToWorld);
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
            ds.UseProgram(vehicleProjectorProgram_.program.get());
            const glm::mat4 &groundEffectViewProjection =
                    NativeVehicleContactShadowSample(
                            context.camera.viewProjection,
                            context.raceVehicleCamera != nullptr
                                    ? &context.vehicleCamera.viewProjection
                                    : nullptr);
            ds.SetMatrix4(vehicleProjectorProgram_.viewProjectionSlot, glm::value_ptr(
                                       groundEffectViewProjection), 1, false);
            ds.Set(vehicleProjectorProgram_.viewportOffsetSlot, NativeVehicleCommonViewportOriginScale / context.width, -NativeVehicleCommonViewportOriginScale / context.height);
            ds.SetMatrix4(vehicleProjectorProgram_.worldToLocalSlot, glm::value_ptr(projectorWorldToLocal), 1, false);
            ds.SetFloats(vehicleProjectorProgram_.centerHalfSlot, glm::value_ptr(centerHalf), 4u, 1);
            ds.SetFloats(vehicleProjectorProgram_.depthCenterHalfSlot, glm::value_ptr(depthCenterHalf), 2u, 1);
            ds.SetFloats(vehicleProjectorProgram_.depthScaleOffsetSlot, glm::value_ptr(depthScaleOffset), 2u, 1);
            ds.SetFloats(vehicleProjectorProgram_.uvScaleOffsetSlot, glm::value_ptr(projectorUvScaleOffset), 4u, 1);
            ds.SetTexture(vehicleProjectorProgram_.textureSlot, sceneTextures_.vehicleProjectorTexture);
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
            if (receivers_.projectorEligibleScene != scene_.get() || receivers_.projectorEligible.size() != scene_->instances.size()) {
                receivers_.projectorEligible.assign(scene_->instances.size(), 0u);
                for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
                    const auto &instance = scene_->instances[index];
                    receivers_.projectorEligible[index] = !instance.dynamicVehicle && !instance.dynamicCloud &&
                            instance.meshIndex < geometry_.meshes.size() &&
                            instance.materialIndex < scene_->materials.size() &&
                            HasRaceColorMaterialDefinition(scene_->materials[instance.materialIndex]);
                }
                receivers_.projectorEligibleScene = scene_.get();
            }
            // The receivers, tested in parallel (each test reads only its
            // instance; the compact arrays first), draw in order.
            // Instances are static (their boxes the same in every frame): a
            // cell of them outside the projector's box leaves all out, as
            // their own tests would (see BuildOpaqueCells); the others are
            // tested in list order.
            if (receivers_.projectorCells.generation != lists_.classifiedGeneration || receivers_.projectorCells.scene != scene_.get()) {
                BuildOpaqueCells(receivers_.projectorCells, lists_.classifiedLists.worldOpaque, lists_.classifiedGeneration, scene_.get(), [&](std::size_t position, NativeShadowBox *box) {
                    const std::size_t index = static_cast<std::size_t>(lists_.classifiedLists.worldOpaque[position] - scene_->instances.data());
                    if (receivers_.projectorEligible[index] == 0u) return 0;
                    const auto &bounds = instanceWorldBoxes_[index];
                    if (bounds[3] < 0.0f) return 2;
                    *box = {glm::vec3(bounds[0], bounds[1], bounds[2]), glm::vec3(bounds[3], bounds[4], bounds[5])};
                    return 1;
                });
            }
            std::vector<std::uint32_t> &projectorCandidates = lists_.opaqueCandidates;
            OpaqueCandidates(receivers_.projectorCells, &projectorCandidates, [&](const NativeShadowBox &cellBox) {
                return outsideProjectorBox(cellBox.center, cellBox.half);
            });
            std::vector<std::uint8_t> projectorReceives(projectorCandidates.size(), 0u);
            context.scheduler.Chunks(projectorCandidates.size(), 1024u, [&](std::size_t, std::size_t first, std::size_t last) {
                for (std::size_t candidate = first; candidate < last; ++candidate) {
                    const sandbox::PhysicsSandboxRenderInstance *instance = lists_.classifiedLists.worldOpaque[projectorCandidates[candidate]];
                    projectorReceives[candidate] = !outsideProjector(*instance) && context.visibility.VisibleMipsActive(*instance);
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
                    const glm::vec2 pixel((clip.x / clip.w * 0.5f + 0.5f) * static_cast<float>(context.width),
                                          (clip.y / clip.w * 0.5f + 0.5f) * static_cast<float>(context.height));
                    low = glm::min(low, pixel);
                    high = glm::max(high, pixel);
                }
                if (inFront && glm::all(glm::lessThan(glm::abs(low), glm::vec2(1e6f))) &&
                    glm::all(glm::lessThan(glm::abs(high), glm::vec2(1e6f)))) {
                    const std::int32_t x0 = std::max(0, static_cast<std::int32_t>(std::floor(low.x)) - 2);
                    const std::int32_t y0 = std::max(0, static_cast<std::int32_t>(std::floor(low.y)) - 2);
                    const std::int32_t x1 = std::min(static_cast<std::int32_t>(context.width), static_cast<std::int32_t>(std::ceil(high.x)) + 2);
                    const std::int32_t y1 = std::min(static_cast<std::int32_t>(context.height), static_cast<std::int32_t>(std::ceil(high.y)) + 2);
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
            projectorDraws.modelLocation = vehicleProjectorProgram_.modelSlot;
            projectorDraws.weightLocation = vehicleProjectorProgram_.subVisualWeightSlot;
            for (std::size_t candidate = 0u; candidate < projectorCandidates.size(); ++candidate) {
                if (projectorReceives[candidate] == 0u) continue;
                const sandbox::PhysicsSandboxRenderInstance *instance = lists_.classifiedLists.worldOpaque[projectorCandidates[candidate]];
                const glm::mat4 model = context.poses.Model(*instance);
                if (const char *value =
                            RenderDiagnostics::Get().instanceInfo) {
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
                DrawWithModel(projectorDraws, *instance, model, context.spriteFrame, context.times.subVisualTimeSeconds);
            }
            if (projectorScissor && !scissorWasEnabled) {
                ds.ScissorEnable(false);
                ds.ScissorBox(previousScissor[0], previousScissor[1], previousScissor[2], previousScissor[3]);
            }
            endReceiverDepthOffset(projectorOffset);
            ds.DepthWrite(true);
            ds.BlendEnable(false);
            ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
            ds.UseProgram(worldProgram_.program.get());
        }
    }
}

}  // namespace foreverviewer
