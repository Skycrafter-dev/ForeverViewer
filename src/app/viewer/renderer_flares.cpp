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

#include "app/viewer/renderer_flares.h"
#include "app/viewer/renderer_shared.h"

namespace foreverviewer {
namespace sandbox = forevervalidator::experimental;

namespace {

glm::vec3 transformFlarePosition(const glm::mat4 &transform, const glm::vec3 &point) {
    const auto result = NativeVehicleFlareWorldPosition(
            {transform[3].x, transform[3].y, transform[3].z},
            {transform[0].x, transform[1].x, transform[2].x,
             transform[0].y, transform[1].y, transform[2].y,
             transform[0].z, transform[1].z, transform[2].z},
            {point.x, point.y, point.z});
    return glm::vec3(result[0], result[1], result[2]);
}

}  // namespace

void Renderer::UpdateFlares(FlareFrame &frame) {
    // The frame's state and Draw's helpers, by the names Draw gives them.
    vk::DrawState &ds = MainState();
    auto &flaresActive = frame.values.flaresActive;
    auto &flareColorTarget = frame.values.flareColorTarget;
    auto &flareViewProjection = frame.values.flareViewProjection;
    auto &flareCameraPosition = frame.values.flareCameraPosition;
    auto &flareCameraRight = frame.values.flareCameraRight;
    auto &flareCameraUp = frame.values.flareCameraUp;
    auto &directionalDistance = frame.values.directionalDistance;
    auto &directionalSourcePosition = frame.values.directionalSourcePosition;
    const glm::mat4 &view = frame.view;
    const glm::mat4 &vehicleView = frame.vehicleView;
    const glm::mat4 &projection = frame.projection;
    const glm::mat4 &vehicleProjection = frame.vehicleProjection;
    const glm::mat4 &viewProjection = frame.viewProjection;
    const glm::mat4 &vehicleViewProjection = frame.vehicleViewProjection;
    const glm::vec3 &position = frame.position;
    const glm::vec3 &cameraRight = frame.cameraRight;
    const glm::vec3 &cameraUp = frame.cameraUp;
    const glm::vec3 &vehicleCameraPosition = frame.vehicleCameraPosition;
    const glm::vec3 &vehicleCameraRight = frame.vehicleCameraRight;
    const glm::vec3 &vehicleCameraUp = frame.vehicleCameraUp;
    const forevervalidator::camera::RaceCameraOutput *const vehicleCamera = frame.vehicleCamera;
    const float farDistance = frame.farDistance;
    const float vehicleFarDistance = frame.vehicleFarDistance;
    const float requestedFarDistance = frame.requestedFarDistance;
    const int width = frame.width;
    const int height = frame.height;
    const forevervalidator::experimental::PhysicsSandboxStateView &state = frame.state;
    const bool hasGhostPose = frame.hasGhostPose;
    const glm::vec3 &flareGhostPosition = frame.flareGhostPosition;
    const glm::quat &flareGhostRotation = frame.flareGhostRotation;
    const float flareGhostBrakeInput = frame.flareGhostBrakeInput;
    const glm::mat4 &flareVehicleToWorld = frame.flareVehicleToWorld;
    const std::uint32_t activeVehicleLod = frame.activeVehicleLod;
    const bool advanceFlareQueries = frame.advanceFlareQueries;
    const bool synchronizeInitialFlareQuery = frame.synchronizeInitialFlareQuery;
    const bool animationClockOverride = frame.animationClockOverride;
    const auto &mipBindingsActive = frame.mipBindingsActive;
    const auto &flarePresentation = flarePresentation_.Value();

    flareViewProjection =
            NativeVehicleFlareCameraSample(
                    NativeDirectionalFlareCameraDomain, viewProjection,
                    vehicleCamera != nullptr
                            ? &vehicleViewProjection
                            : nullptr);
    flareCameraPosition =
            NativeVehicleFlareCameraSample(
                    NativeDirectionalFlareCameraDomain, position,
                    vehicleCamera != nullptr
                            ? &vehicleCameraPosition
                            : nullptr);
    flareCameraRight =
            NativeVehicleFlareCameraSample(
                    NativeDirectionalFlareCameraDomain, cameraRight,
                    vehicleCamera != nullptr ? &vehicleCameraRight
                                             : nullptr);
    flareCameraUp = NativeVehicleFlareCameraSample(
            NativeDirectionalFlareCameraDomain, cameraUp,
            vehicleCamera != nullptr ? &vehicleCameraUp : nullptr);
    if (flarePresentation) {
        // Registration uses the current game camera for bias and facing.
        // Point queries and sprites retain the viewport's prepared view.
        const auto &publishedCamera = flarePresentation->camera;
        const auto &p = publishedCamera.transform.position;
        flareCameraPosition = {p.x, p.y, p.z};
    }
    flaresActive =
            advanceFlareQueries &&
            CACHED_GETENV("FOREVERVIEWER_NO_FLARES") == nullptr &&
            (vehicleFlareTexture_ != 0u || sunFlareTexture_ != 0u) &&
            vehicleFlareStates_.size() == scene_->lights.size();
    flareColorTarget =
            NativeVehicleFlareColorTarget(
                    scene_->fog.has_value(),
                    scene_->fog.has_value() ? scene_->fog->flags : 0u);
    directionalDistance = requestedFarDistance * 0.95f;
    directionalSourcePosition = glm::vec3(0.0f);
    glm::vec3 directionalOcclusionPosition{0.0f};
    if (flaresActive) {
        const glm::vec3 directionalSourceDirection = glm::normalize(glm::vec3(
                sunDirection_[0], sunDirection_[1], sunDirection_[2]));
        // sunDirection_ already points from the scene toward the source. Put
        // the visibility point on that ray at 95 percent of the camera FarZ.
        directionalSourcePosition = flareCameraPosition +
                directionalSourceDirection * directionalDistance;
        const std::array<float, 3> currentCameraPosition{
                flareCameraPosition.x, flareCameraPosition.y,
                flareCameraPosition.z};
        // LensFlareAdd uses the live camera. An explicitly configured delay
        // is separate from converting the engine clock to race time.
        const auto occlusionCameraPosition =
                NativeDirectionalFlareOcclusionCameraPosition(
                        directionalFlareCameraPositionHistory_, state.timeMs,
                        directionalFlareCameraDelayMs_, currentCameraPosition);
        directionalOcclusionPosition = glm::make_vec3(
                                               occlusionCameraPosition.data()) +
                directionalSourceDirection * directionalDistance;
        const double flareFrameTime = animationClockOverride
                ? *animationClockSeconds_
                : window_.IsOpen()
                ? window_.TimeSeconds()
                : std::chrono::duration<double>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
        const bool firstFlareFrame = !lastVehicleFlareFrameTime_.has_value();
        const float historyElapsed =
                prestartFlareFirstInterfaceTimeMs_.has_value() &&
                        prestartFlareLastInterfaceTimeMs_.has_value()
                ? NativeVehicleFlareHistoryElapsedSeconds(
                          *prestartFlareFirstInterfaceTimeMs_,
                          *prestartFlareLastInterfaceTimeMs_,
                          prestartFlareHistoryPending_)
                : 0.0f;
        const float fallbackFlareDelta = NativeVehicleFlareFallbackFrameDelta(
                lastVehicleFlareFrameTime_, flareFrameTime);
        const float flareDelta = NativeVehicleFlareFrameDelta(
                presentationFrameDeltaSeconds_, fallbackFlareDelta) +
                historyElapsed;
        lastVehicleFlareFrameTime_ = flareFrameTime;
        prestartFlareHistoryPending_ = false;

        // CDx9FlareOcc renders a single depth-tested point at the light
        // position, moved toward the camera by GxLightPoint::FlareZBias.
        // Its four-query wheel consumes completed results without stalling,
        // except when all four slots are still in flight.
        ds.UseProgram(vehicleFlareOcclusionProgram_.get());
        ds.SetMatrix4(vehicleFlareOcclusionViewProjectionSlot_, glm::value_ptr(projection), 1, false);
        ds.Set(vehicleFlareOcclusionInverseViewportSlot_, 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height));
        ds.Vertices() = vehicleFlareOcclusionVertexInput_;
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_POINT_LIST);
        // The guarded native RenderDoc group-35 point draws use depth test
        // and write with LESSEQUAL; event 2720 changes the bound depth pixel.
        const VehicleFlareOcclusionDepthState flareOcclusionDepth =
                NativeVehicleFlareOcclusionDepthState();
        if (flareOcclusionDepth.test) {
            ds.DepthTest(true);
        } else {
            ds.DepthTest(false);
        }
        ds.DepthWrite(flareOcclusionDepth.write ? true : false);
        if (flareOcclusionDepth.compare ==
                VehicleFlareOcclusionDepthCompare::LessEqual) {
            ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
        }
        ds.BlendEnable(false);
        ds.ColorMask(false, false, false, false);
        // A query's samples; waiting for one of this frame ends the pass
        // and runs the frame so far.
        const auto flareQuerySamples = [this](const std::pair<std::uint64_t, std::uint32_t> &query, bool wait) {
            if (wait && gpu_->CurrentFrame() != nullptr && gpu_->CurrentFrame()->Number() == query.first) {
                gpu_->EndPass();
            }
            return gpu_->Vulkan().OcclusionResult(query.first, query.second, wait);
        };
        const auto issueFlareQuery = [&](VehicleFlareState &flare, std::uint32_t issue) {
            const std::uint32_t query = gpu_->CurrentFrame()->OcclusionQuery();
            flare.queries[issue] = {gpu_->CurrentFrame()->Number(), query};
            ds.BeginQuery(query);
            ds.Draw(1u);
            ds.EndQuery(query);
        };
        const auto consumeFlareQuery = [&flareQuerySamples](VehicleFlareState *flare,
                                                            bool wait) {
            VehicleFlareOcclusionQueryWheel &wheel = flare->queryWheel;
            if (wheel.pendingCount == 0u) {
                return false;
            }
            const std::uint32_t read = wheel.readIndex;
            const auto samples = flareQuerySamples(flare->queries[read], wait);
            if (!samples) return false;
            flare->visible = *samples != 0u;
            NativeVehicleFlareQueryMarkConsumed(&wheel);
            return true;
        };
        // Batched draws read light-from-map colors without waiting for the
        // GPU (see ReadLightFromMapColors), which lets it run further behind:
        // each flare then waits for its oldest query, a frame old, rather
        // than take it only once done, keeping the visibility the classic
        // path's waits give.
        const bool waitFlareQueries = lightFromMapAsync_;
        const auto prepareFlareQueryIssue = [&consumeFlareQuery, waitFlareQueries](
                                                    VehicleFlareState *flare) {
            VehicleFlareOcclusionQueryWheel &wheel = flare->queryWheel;
            if (NativeVehicleFlareQueryHasReadSlot(wheel)) {
                consumeFlareQuery(flare, waitFlareQueries);
            } else {
                NativeVehicleFlareQueryInitializeReadSlot(&wheel);
            }
            if (NativeVehicleFlareQueryIssueSlotIsPending(wheel)) {
                consumeFlareQuery(flare, true);
            }
        };
        for (std::size_t lightIndex = 0u;
             lightIndex < scene_->lights.size(); ++lightIndex) {
            const sandbox::PhysicsSandboxRenderLight &light =
                    scene_->lights[lightIndex];
            if (!light.visible ||
                !light.lensFlareEnabled ||
                (light.nightOnly && !moodIsNight_) ||
                (light.dynamicVehicle &&
                 (!localVehicleVisible_ ||
                  light.dynamicVehicleIndex != 0u ||
                  light.lodLevel != activeVehicleLod)) ||
                !mipBindingsActive(light.mipBindings) ||
                (light.flags & 0x10u) == 0u ||
                !(light.flareSize > 0.0f)) {
                continue;
            }
            const std::size_t paintCount = NativeVehicleFlarePaintCount(
                    light.dynamicVehicle, hasGhostPose);
            for (std::size_t queryIndex = 0; queryIndex < paintCount;
                 ++queryIndex) {
                const auto owner = NativeVehicleFlareQueryOwnerForIndex(
                        light.dynamicVehicle, hasGhostPose, queryIndex);
                const bool ghostOwner = owner == VehicleFlarePaintOwner::GhostVehicle;
                VehicleFlareState &flare = NativeVehicleFlareOwnerState(
                        owner, vehicleFlareStates_[lightIndex],
                        ghostVehicleFlareStates_[lightIndex]);
                const glm::mat4 lightToWorld = ghostOwner
                        ? glm::translate(glm::mat4(1.0f), flareGhostPosition) *
                                glm::mat4_cast(flareGhostRotation)
                        : flareVehicleToWorld;
                VehicleFlareOcclusionQueryWheel &queryWheel = flare.queryWheel;
                prepareFlareQueryIssue(&flare);

                const float sourceIntensity = light.vehicleBrakeInput
                        ? NativeVehicleBrakeFlareIntensity(
                                  NativeVehicleFlareOwnerState<const float>(
                                          owner, state.brake, flareGhostBrakeInput),
                                  vehicleRearRunningLightEnabled_)
                        : light.intensity * light.flareIntensity;
                const glm::vec3 storedPosition{
                        light.position.x, light.position.y, light.position.z};
                const glm::vec3 worldPosition = light.dynamicVehicle
                        ? transformFlarePosition(lightToWorld, storedPosition)
                        : storedPosition;
                const glm::mat4 &lightViewProjection =
                        flarePresentation ? flareViewProjection :
                        NativeVehicleFlareCameraSample(
                                light.dynamicVehicle, viewProjection,
                                vehicleCamera != nullptr
                                        ? &vehicleViewProjection : nullptr);
                const glm::vec3 &lightCameraPosition =
                        flarePresentation ? flareCameraPosition :
                        NativeVehicleFlareCameraSample(
                                light.dynamicVehicle, position,
                                vehicleCamera != nullptr
                                        ? &vehicleCameraPosition : nullptr);
                const glm::vec3 toCamera = lightCameraPosition - worldPosition;
                const float distanceSquared = glm::dot(toCamera, toCamera);
                const bool inRange = distanceSquared > 1.0e-8f &&
                        (!(light.flareMaximumDistance > 0.0f) ||
                         distanceSquared <= light.flareMaximumDistance *
                                 light.flareMaximumDistance);
                bool facing = true;
                if (inRange && light.type ==
                            sandbox::PhysicsSandboxRenderLightType::Spot) {
                    const glm::vec3 storedDirection{
                            light.direction.x, light.direction.y,
                            light.direction.z};
                    const glm::vec3 worldDirection = glm::normalize(
                            light.dynamicVehicle
                                    ? glm::mat3(lightToWorld) * storedDirection
                                    : storedDirection);
                    facing = glm::dot(
                            worldDirection,
                            toCamera / std::sqrt(distanceSquared)) >=
                            light.flareFacingCosine;
                }
                const glm::vec4 flareClip = lightViewProjection *
                        glm::vec4(worldPosition, 1.0f);
                const bool inFrustum = flareClip.w > 0.0f &&
                        std::abs(flareClip.x) <= flareClip.w &&
                        std::abs(flareClip.y) <= flareClip.w &&
                        std::abs(flareClip.z) <= flareClip.w;
                const bool issueVisibility = inRange && facing && inFrustum &&
                        sourceIntensity > 0.01f;
                const bool sceneFlare = flarePresentation.has_value() ||
                        !light.dynamicVehicle || vehicleCamera == nullptr;
                if (!inRange) {
                    // LensFlaresFindVisible does not carry records which fall
                    // outside the point-light distance category into this frame.
                    flare.visible = false;
                    flare.visibleIntensity = 0.0f;
                } else if (!issueVisibility) {
                    flare.visible = false;
                } else {
                    const glm::vec3 queryPosition = worldPosition +
                            toCamera / std::sqrt(distanceSquared) *
                                    light.flareZBias;
                    // D3D fixed-function point vertices use a CPU WorldView
                    // transform before the shader applies Projection.
                    const glm::vec3 queryViewPosition = transformFlarePosition(
                            sceneFlare ? view : vehicleView, queryPosition);
                    ds.SetFloats(vehicleFlareOcclusionPositionSlot_, glm::value_ptr(queryViewPosition), 3u, 1);
                    ds.SetMatrix4(vehicleFlareOcclusionViewProjectionSlot_, glm::value_ptr(
                                    sceneFlare ? projection : vehicleProjection), 1, false);
                    if (CACHED_GETENV("FOREVERVIEWER_FLARE_DIAGNOSTICS") != nullptr) {
                        std::fprintf(stderr,
                                     "flare query index=%zu owner=%u world=%.9g,%.9g,%.9g eye=%.9g,%.9g,%.9g\n",
                                     lightIndex, ghostOwner ? 1u : 0u,
                                     queryPosition.x, queryPosition.y, queryPosition.z,
                                     queryViewPosition.x, queryViewPosition.y,
                                     queryViewPosition.z);
                    }
                    const std::uint32_t issue = queryWheel.issueIndex;
                    issueFlareQuery(flare, issue);
                    NativeVehicleFlareQueryMarkIssued(&queryWheel);
                    if (NativeVehicleFlareSynchronizeInitialQuery(
                                firstFlareFrame,
                                synchronizeInitialFlareQuery)) {
                        flare.visible = flareQuerySamples(flare.queries[issue], true).value_or(0u) != 0u;
                        NativeVehicleFlareQueryMarkConsumed(&queryWheel);
                    }
                }

                if (CACHED_GETENV("FOREVERVIEWER_FLARE_DIAGNOSTICS") != nullptr) {
                    std::fprintf(stderr,
                                 "flare index=%zu vehicle=%u lod=%u flags=0x%08x "
                                 "position=%g,%g,%g world=%g,%g,%g "
                                 "clip=%g,%g,%g,%g "
                                 "base=%g,%g,%g brake=%g source=%g range=%u "
                                 "facing=%u frustum=%u issue=%u visible=%u "
                                 "pending=%u\n",
                                 lightIndex, light.dynamicVehicle ? 1u : 0u,
                                 light.lodLevel, light.flags,
                                 storedPosition.x, storedPosition.y,
                                 storedPosition.z, worldPosition.x,
                                 worldPosition.y, worldPosition.z, flareClip.x,
                                 flareClip.y, flareClip.z, flareClip.w,
                                 light.baseColor.x, light.baseColor.y,
                                 light.baseColor.z, state.brake, sourceIntensity,
                                 inRange ? 1u : 0u, facing ? 1u : 0u,
                                 inFrustum ? 1u : 0u,
                                 issueVisibility ? 1u : 0u,
                                 flare.visible ? 1u : 0u,
                                 queryWheel.pendingCount);
                }

                // CVisionViewport::LensFlareAdd rises by 3*dt*target and falls
                // by 3*dt, clamping to the archived light intensity or zero.
                if (flare.visible && issueVisibility) {
                    flare.visibleIntensity = NativeVehicleFlareAdvanceIntensity(
                            flare.visibleIntensity, sourceIntensity,
                            flareDelta, true);
                    const float viewDepth = NativePointFlareViewDepth(
                            NativeVisualViewPose(sceneFlare ? view : vehicleView),
                            {worldPosition.x, worldPosition.y, worldPosition.z});
                    flare.visibleIntensity = NativePointFlareDepthIntensity(
                            flare.visibleIntensity, viewDepth,
                            sceneFlare ? farDistance : vehicleFarDistance);
                } else {
                    flare.visibleIntensity = std::max(
                            flare.visibleIntensity - flareDelta * 3.0f, 0.0f);
                }
            }
        }
        if (directionalFlareEnabled_) {
            VehicleFlareState &flare = directionalFlareState_;
            ds.SetMatrix4(vehicleFlareOcclusionViewProjectionSlot_, glm::value_ptr(flareViewProjection), 1, false);
            VehicleFlareOcclusionQueryWheel &queryWheel = flare.queryWheel;
            prepareFlareQueryIssue(&flare);
            const glm::vec4 clip = flareViewProjection *
                    glm::vec4(directionalOcclusionPosition, 1.0f);
            const bool inFrustum = clip.w > 0.0f &&
                    std::abs(clip.x) <= clip.w &&
                    std::abs(clip.y) <= clip.w &&
                    std::abs(clip.z) <= clip.w;
            if (CACHED_GETENV("FOREVERVIEWER_FLARE_DIAGNOSTICS") != nullptr) {
                std::fprintf(stderr,
                             "directional flare clip=%g,%g,%g,%g "
                             "inFrustum=%u\n",
                             clip.x, clip.y, clip.z, clip.w,
                             inFrustum ? 1u : 0u);
            }
            if (inFrustum) {
                const glm::vec3 queryViewPosition = transformFlarePosition(
                        view, directionalOcclusionPosition);
                ds.SetFloats(vehicleFlareOcclusionPositionSlot_, glm::value_ptr(queryViewPosition), 3u, 1);
                ds.SetMatrix4(vehicleFlareOcclusionViewProjectionSlot_, glm::value_ptr(projection), 1, false);
                const std::uint32_t issue = queryWheel.issueIndex;
                issueFlareQuery(flare, issue);
                NativeVehicleFlareQueryMarkIssued(&queryWheel);
                if (NativeVehicleFlareSynchronizeInitialQuery(
                            firstFlareFrame,
                            synchronizeInitialFlareQuery)) {
                    flare.visible = flareQuerySamples(flare.queries[issue], true).value_or(0u) != 0u;
                    NativeVehicleFlareQueryMarkConsumed(&queryWheel);
                }
            } else {
                flare.visible = false;
            }
            const float directionalFlareDelta = NativeVehicleFlareFrameDelta(
                    presentationFrameDeltaSeconds_,
                    NativeDirectionalFlarePresentationDelta(
                            flareFrameTime,
                            directionalFlarePresentationTimeMs_.value_or(0u),
                            directionalFlarePresentationTimeMs_.has_value(),
                            flareDelta));
            if (flare.visible && inFrustum) {
                flare.visibleIntensity = NativeVehicleFlareAdvanceIntensity(
                        flare.visibleIntensity, 1.0f,
                        directionalFlareDelta, true);
            } else {
                flare.visibleIntensity = NativeVehicleFlareAdvanceIntensity(
                        flare.visibleIntensity, 1.0f,
                        directionalFlareDelta, false);
            }
        }
        ds.ColorMask(true, true, true, true);
    }
}

void Renderer::DrawFlares(const FlareFrame &frame) {
    // The frame's state and Draw's helpers, by the names Draw gives them.
    vk::DrawState &ds = MainState();
    const auto &flaresActive = frame.values.flaresActive;
    const auto &flareViewProjection = frame.values.flareViewProjection;
    const auto &flareCameraPosition = frame.values.flareCameraPosition;
    const auto &flareCameraRight = frame.values.flareCameraRight;
    const auto &flareCameraUp = frame.values.flareCameraUp;
    const auto &directionalDistance = frame.values.directionalDistance;
    const auto &directionalSourcePosition = frame.values.directionalSourcePosition;
    const glm::mat4 &viewProjection = frame.viewProjection;
    const glm::mat4 &vehicleViewProjection = frame.vehicleViewProjection;
    const glm::vec3 &position = frame.position;
    const glm::vec3 &cameraRight = frame.cameraRight;
    const glm::vec3 &cameraUp = frame.cameraUp;
    const glm::vec3 &vehicleCameraPosition = frame.vehicleCameraPosition;
    const glm::vec3 &vehicleCameraRight = frame.vehicleCameraRight;
    const glm::vec3 &vehicleCameraUp = frame.vehicleCameraUp;
    const forevervalidator::camera::RaceCameraOutput *const vehicleCamera = frame.vehicleCamera;
    const int width = frame.width;
    const int height = frame.height;
    const bool hasGhostPose = frame.hasGhostPose;
    const glm::vec3 &flareGhostPosition = frame.flareGhostPosition;
    const glm::quat &flareGhostRotation = frame.flareGhostRotation;
    const glm::mat4 &flareVehicleToWorld = frame.flareVehicleToWorld;
    const std::uint32_t activeVehicleLod = frame.activeVehicleLod;
    const bool cloudLightOccReady = frame.cloudLightOccReady;
    const auto &mipBindingsActive = frame.mipBindingsActive;
    const auto &flarePresentation = flarePresentation_.Value();

        if (!flaresActive) {
            return;
        }
        ds.UseProgram(vehicleFlareProgram_.get());
        ds.Set(directionalBodySlot_, false);
        ds.SetMatrix4(vehicleFlareViewProjectionSlot_, glm::value_ptr(flareViewProjection), 1, false);
        ds.SetFloats(vehicleFlareCameraRightSlot_, glm::value_ptr(flareCameraRight), 3u, 1);
        ds.SetFloats(vehicleFlareCameraUpSlot_, glm::value_ptr(flareCameraUp), 3u, 1);
        ds.Set(vehicleFlareInverseViewportSlot_, 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height));
        ds.SetTexture(vehicleFlareLightOccTextureSlot_, cloudLightOccTexture_);
        ds.Set(vehicleFlareUseLightOccSlot_, false);
        ds.DepthTest(false);
        // Lens flares are camera-facing sprites. Do not inherit the final
        // solid material's cull state from the scene pass.
        ds.CullEnable(false);
        ds.BlendEnable(true);
        ds.BlendFunc(VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE);
        ds.DepthWrite(false);
        ds.Vertices() = vehicleFlareVertexInput_;
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        for (std::size_t lightIndex = 0u;
             lightIndex < scene_->lights.size(); ++lightIndex) {
            const sandbox::PhysicsSandboxRenderLight &light =
                    scene_->lights[lightIndex];
            if (!light.visible ||
                !light.lensFlareEnabled ||
                (light.nightOnly && !moodIsNight_) ||
                (light.dynamicVehicle &&
                 (!localVehicleVisible_ ||
                  light.dynamicVehicleIndex != 0u ||
                  light.lodLevel != activeVehicleLod)) ||
                !mipBindingsActive(light.mipBindings) ||
                (light.flags & 0x10u) == 0u ||
                !(light.flareSize > 0.0f)) {
                continue;
            }
            // Installed Stadium point and spot lights reference the same
            // SunFlare bitmap as the directional weather light. Lights
            // without an authored flare retain the viewport WhiteFlare
            // fallback used by LensFlareAdd.
            const std::uint32_t flareTexture = light.dynamicVehicle
                    ? vehicleFlareTexture_
                    : (!light.flareBitmapPath.empty()
                               ? sunFlareTexture_ : defaultFlareTexture_);
            ds.SetTexture(vehicleFlareTextureSlot_, flareTexture);
            const glm::vec3 storedPosition{
                    light.position.x, light.position.y, light.position.z};
            const glm::vec3 localWorldPosition = light.dynamicVehicle
                    ? transformFlarePosition(flareVehicleToWorld, storedPosition)
                    : storedPosition;
            const glm::vec3 ghostWorldPosition = light.dynamicVehicle &&
                            hasGhostPose
                    ? transformFlarePosition(
                              glm::translate(glm::mat4(1.0f), flareGhostPosition) *
                                      glm::mat4_cast(flareGhostRotation),
                              storedPosition)
                    : localWorldPosition;
            const std::size_t paintCount = NativeVehicleFlarePaintCount(
                    light.dynamicVehicle, hasGhostPose);
            for (std::size_t paintIndex = 0u;
                 paintIndex < paintCount; ++paintIndex) {
                const auto owner = NativeVehicleFlarePaintOwnerForIndex(
                        light.dynamicVehicle, hasGhostPose, paintIndex);
                const VehicleFlareState &flare = NativeVehicleFlareOwnerState(
                        owner, vehicleFlareStates_[lightIndex],
                        ghostVehicleFlareStates_[lightIndex]);
                if (!(flare.visibleIntensity > 0.0f)) continue;
                const glm::vec3 unclampedColor = glm::clamp(
                        glm::vec3(light.baseColor.x, light.baseColor.y,
                                  light.baseColor.z) * flare.visibleIntensity,
                        glm::vec3(0.0f), glm::vec3(1.0f));
                // CDx9Flare stores its per-vertex modulation as D3DCOLOR. The
                // float-to-byte conversion truncates, so an authored 0.5 becomes
                // the 127/255 value observed in the native flare draw.
                const glm::vec3 color = glm::floor(unclampedColor * 255.0f) /
                        255.0f;
                ds.SetFloats(vehicleFlareColorSlot_, glm::value_ptr(color), 3u, 1);
                const glm::vec3 &worldPosition =
                        NativeVehicleFlarePaintOwnerForIndex(
                                light.dynamicVehicle, hasGhostPose,
                                paintIndex) ==
                                VehicleFlarePaintOwner::GhostVehicle
                        ? ghostWorldPosition : localWorldPosition;
                const VehicleFlareCameraDomain cameraDomain =
                        NativeVehicleFlarePaintCameraDomain(
                                light.dynamicVehicle, paintIndex);
                const glm::mat4 &lightViewProjection =
                        flarePresentation ? flareViewProjection :
                        NativeVehicleFlareCameraSample(
                                cameraDomain, viewProjection,
                                vehicleCamera != nullptr
                                        ? &vehicleViewProjection : nullptr);
                const glm::vec3 &lightCameraPosition =
                        flarePresentation ? flareCameraPosition :
                        NativeVehicleFlareCameraSample(
                                cameraDomain, position,
                                vehicleCamera != nullptr
                                        ? &vehicleCameraPosition : nullptr);
                const glm::vec3 &lightCameraRight =
                        flarePresentation ? flareCameraRight :
                        NativeVehicleFlareCameraSample(
                                cameraDomain, cameraRight,
                                vehicleCamera != nullptr
                                        ? &vehicleCameraRight : nullptr);
                const glm::vec3 &lightCameraUp =
                        flarePresentation ? flareCameraUp :
                        NativeVehicleFlareCameraSample(
                                cameraDomain, cameraUp,
                                vehicleCamera != nullptr
                                        ? &vehicleCameraUp : nullptr);
                const glm::vec3 toCamera =
                        lightCameraPosition - worldPosition;
                const float distanceSquared = glm::dot(toCamera, toCamera);
                if (!(distanceSquared > 1.0e-8f) ||
                    (light.flareMaximumDistance > 0.0f &&
                     distanceSquared > light.flareMaximumDistance *
                             light.flareMaximumDistance)) {
                    continue;
                }
                if (light.type ==
                            sandbox::PhysicsSandboxRenderLightType::Spot) {
                    const glm::vec3 storedDirection{
                            light.direction.x, light.direction.y,
                            light.direction.z};
                    const glm::vec3 worldDirection = glm::normalize(
                            light.dynamicVehicle
                                    ? (owner == VehicleFlarePaintOwner::GhostVehicle
                                               ? glm::mat3_cast(flareGhostRotation)
                                               : glm::mat3(flareVehicleToWorld)) *
                                            storedDirection
                                    : storedDirection);
                    if (glm::dot(worldDirection,
                                 toCamera / std::sqrt(distanceSquared)) <
                            light.flareFacingCosine) {
                        continue;
                    }
                }
                ds.SetMatrix4(vehicleFlareViewProjectionSlot_, glm::value_ptr(lightViewProjection), 1, false);
                ds.SetFloats(vehicleFlareCameraRightSlot_, glm::value_ptr(lightCameraRight), 3u, 1);
                ds.SetFloats(vehicleFlareCameraUpSlot_, glm::value_ptr(lightCameraUp), 3u, 1);
                if (CACHED_GETENV("FOREVERVIEWER_FLARE_DIAGNOSTICS") !=
                            nullptr) {
                    const glm::vec4 flareClip = lightViewProjection *
                            glm::vec4(worldPosition, 1.0f);
                    std::fprintf(stderr,
                                 "flare draw index=%zu paint=%zu vehicle=%u "
                                 "clip=%g,%g,%g,%g screen=%g,%g intensity=%g "
                                 "color=%g,%g,%g size=%g texture=%u\n",
                                 lightIndex, paintIndex,
                                 light.dynamicVehicle ? 1u : 0u,
                                 flareClip.x, flareClip.y, flareClip.z,
                                 flareClip.w,
                                 (flareClip.x / flareClip.w * 0.5f + 0.5f) *
                                         static_cast<float>(width),
                                 (0.5f - flareClip.y / flareClip.w * 0.5f) *
                                         static_cast<float>(height),
                                 flare.visibleIntensity, color.r,
                                 color.g, color.b, light.flareSize,
                                 flareTexture);
                }
                ds.Set(vehicleFlareCenterSizeSlot_, worldPosition.x, worldPosition.y, worldPosition.z, light.flareSize);
                ds.Draw(6u);
            }
        }
        if (directionalFlareEnabled_ && directionalFlareState_.visibleIntensity > 0.0f) {
            ds.Set(vehicleFlareUseLightOccSlot_, cloudLightOccReady ? true : false);
            ds.SetMatrix4(vehicleFlareViewProjectionSlot_, glm::value_ptr(flareViewProjection), 1, false);
            ds.SetFloats(vehicleFlareCameraRightSlot_, glm::value_ptr(flareCameraRight), 3u, 1);
            ds.SetFloats(vehicleFlareCameraUpSlot_, glm::value_ptr(flareCameraUp), 3u, 1);
            // CFuncWeather chunk 0x0503400c serializes 18 degrees for the
            // sun and 2.25 degrees for the moon. LensFlaresFindVisible turns
            // that half-angle into a camera-facing quad at 0.95 * FarZ.
            const float flareSize = std::tan(glm::radians(directionalFlareHalfAngle_)) *
                    directionalDistance;
            ds.SetTexture(vehicleFlareTextureSlot_, sunFlareTexture_);
            ds.Set(vehicleFlareCenterSizeSlot_, directionalSourcePosition.x, directionalSourcePosition.y, directionalSourcePosition.z, flareSize);
            const auto packedColor = NativeDirectionalFlarePackedColor(
                    {sunColor_[0], sunColor_[1], sunColor_[2]},
                    directionalFlareParameter_,
                    directionalFlareState_.visibleIntensity);
            const glm::vec3 color{
                    packedColor[0], packedColor[1], packedColor[2]};
            ds.SetFloats(vehicleFlareColorSlot_, glm::value_ptr(color), 3u, 1);
            ds.Draw(6u);
            ds.Set(vehicleFlareUseLightOccSlot_, false);
        }
        ds.DepthTest(true);
        ds.DepthWrite(true);
        ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
}

}  // namespace foreverviewer
