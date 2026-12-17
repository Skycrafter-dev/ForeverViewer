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
#include "app/viewer/authored_std_gpu_pass.h"
#include "app/viewer/native_flare_programs.h"
#include "app/viewer/native_main_raster.h"
#include "engine/rendering/plug_shader_fixed_pixel.h"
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
    const FrameContext &context = frame.context;
    vk::DrawState &ds = MainState();
    const auto &flarePresentation = vehicle_.flarePresentation.Value();

    frame.values.flareViewProjection =
            NativeVehicleFlareCameraSample(
                    NativeDirectionalFlareCameraDomain, context.camera.viewProjection,
                    context.raceVehicleCamera != nullptr
                            ? &context.vehicleCamera.viewProjection
                            : nullptr);
    frame.values.flareCameraPosition =
            NativeVehicleFlareCameraSample(
                    NativeDirectionalFlareCameraDomain, context.camera.position,
                    context.raceVehicleCamera != nullptr
                            ? &context.vehicleCamera.position
                            : nullptr);
    frame.values.flareCameraRight =
            NativeVehicleFlareCameraSample(
                    NativeDirectionalFlareCameraDomain, context.camera.right,
                    context.raceVehicleCamera != nullptr ? &context.vehicleCamera.right
                                             : nullptr);
    frame.values.flareCameraUp = NativeVehicleFlareCameraSample(
            NativeDirectionalFlareCameraDomain, context.camera.up,
            context.raceVehicleCamera != nullptr ? &context.vehicleCamera.up : nullptr);
    if (flarePresentation) {
        // Registration uses the current game camera for bias and facing.
        // Point queries and sprites retain the viewport's prepared view.
        const auto &publishedCamera = flarePresentation->camera;
        const auto &p = publishedCamera.transform.position;
        frame.values.flareCameraPosition = {p.x, p.y, p.z};
    }
    frame.values.flaresActive =
            frame.advanceFlareQueries &&
            CACHED_GETENV("FOREVERVIEWER_NO_FLARES") == nullptr &&
            (vehicleFlare_.texture != 0u || sceneTextures_.sunFlareTexture != 0u) &&
            vehicleFlare_.states.size() == scene_->lights.size();
    frame.values.flareColorTarget =
            NativeVehicleFlareColorTarget(
                    scene_->fog.has_value(),
                    scene_->fog.has_value() ? scene_->fog->flags : 0u);
    frame.values.directionalDistance = context.camera.farDistance * 0.95f;
    frame.values.directionalSourcePosition = glm::vec3(0.0f);
    glm::vec3 directionalOcclusionPosition{0.0f};
    if (frame.values.flaresActive) {
        const glm::vec3 directionalSourceDirection = glm::normalize(glm::vec3(
                mood_.sunDirection[0], mood_.sunDirection[1], mood_.sunDirection[2]));
        // sunDirection_ already points from the scene toward the source. Put
        // the visibility point on that ray at 95 percent of the camera FarZ.
        frame.values.directionalSourcePosition = frame.values.flareCameraPosition +
                directionalSourceDirection * frame.values.directionalDistance;
        const std::array<float, 3> currentCameraPosition{
                frame.values.flareCameraPosition.x, frame.values.flareCameraPosition.y,
                frame.values.flareCameraPosition.z};
        // LensFlareAdd uses the live camera. An explicitly configured delay
        // is separate from converting the engine clock to race time.
        const auto occlusionCameraPosition =
                NativeDirectionalFlareOcclusionCameraPosition(
                        directionalFlare_.cameraPositionHistory, context.state.timeMs,
                        directionalFlare_.cameraDelayMs, currentCameraPosition);
        directionalOcclusionPosition = glm::make_vec3(
                                               occlusionCameraPosition.data()) +
                directionalSourceDirection * frame.values.directionalDistance;
        const double flareFrameTime = context.times.animationClockOverride
                ? *clock_.animationClockSeconds
                : host_.window.IsOpen()
                ? host_.window.TimeSeconds()
                : std::chrono::duration<double>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
        const bool firstFlareFrame = !vehicle_.lastVehicleFlareFrameTime.has_value();
        const float historyElapsed =
                vehicle_.prestartFlareFirstInterfaceTimeMs.has_value() &&
                        vehicle_.prestartFlareLastInterfaceTimeMs.has_value()
                ? NativeVehicleFlareHistoryElapsedSeconds(
                          *vehicle_.prestartFlareFirstInterfaceTimeMs,
                          *vehicle_.prestartFlareLastInterfaceTimeMs,
                          vehicle_.prestartFlareHistoryPending)
                : 0.0f;
        const float fallbackFlareDelta = NativeVehicleFlareFallbackFrameDelta(
                vehicle_.lastVehicleFlareFrameTime, flareFrameTime);
        const float flareDelta = NativeVehicleFlareFrameDelta(
                clock_.presentationFrameDeltaSeconds, fallbackFlareDelta) +
                historyElapsed;
        vehicle_.lastVehicleFlareFrameTime = flareFrameTime;
        vehicle_.prestartFlareHistoryPending = false;

        // Where the cars' glass hides flares: the points test a copy of the
        // scene's depth with the glass drawn in (the scene's own is left
        // as the passes after these read it).
        std::optional<vk::PassTarget> flareSceneTarget;
        if (flaresHiddenByCarGlass_ && targets_.flareGlassDepthTexture != 0u) {
            flareSceneTarget = gpu_->CurrentTarget();
            FlareGlassDepth(ds, context);
        }
        // CDx9FlareOcc renders a single depth-tested point at the light
        // position, moved toward the camera by GxLightPoint::FlareZBias.
        // Its four-query wheel consumes completed results without stalling,
        // except when all four slots are still in flight.
        ds.UseProgram(vehicleFlareProgram_.occlusionProgram.get());
        ds.SetMatrix4(vehicleFlareProgram_.occlusionViewProjectionSlot, glm::value_ptr(context.camera.projection), 1, false);
        ds.Set(vehicleFlareProgram_.occlusionInverseViewportSlot, 1.0f / static_cast<float>(context.width), 1.0f / static_cast<float>(context.height));
        ds.Vertices() = vehicleFlare_.occlusionVertexInput;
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
        const bool waitFlareQueries = lightFromMap_.async;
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
        // The first flare frame's queries (synchronizeInitialFlareQuery) are
        // waited for together, after all are issued (one flush, not one per
        // flare): each flare's visibility, then what follows from it, in the
        // order issued.
        struct InitialRead {
            VehicleFlareState *flare = nullptr;
            std::pair<std::uint64_t, std::uint32_t> query;
            std::function<void()> finish;
        };
        std::vector<InitialRead> initialReads;
        for (std::size_t lightIndex = 0u;
             lightIndex < scene_->lights.size(); ++lightIndex) {
            const sandbox::PhysicsSandboxRenderLight &light =
                    scene_->lights[lightIndex];
            if (!light.visible ||
                !light.lensFlareEnabled ||
                (light.nightOnly && !mood_.isNight) ||
                (light.dynamicVehicle &&
                 (!vehicle_.localVehicleVisible ||
                  light.dynamicVehicleIndex != 0u ||
                  light.lodLevel != context.activeVehicleLod)) ||
                !context.mips.BindingsActive(light.mipBindings) ||
                (light.flags & 0x10u) == 0u ||
                !(light.flareSize > 0.0f)) {
                continue;
            }
            const std::size_t paintCount = NativeVehicleFlarePaintCount(
                    light.dynamicVehicle, context.poses.Ghost().present);
            for (std::size_t queryIndex = 0; queryIndex < paintCount;
                 ++queryIndex) {
                const auto owner = NativeVehicleFlareQueryOwnerForIndex(
                        light.dynamicVehicle, context.poses.Ghost().present, queryIndex);
                const bool ghostOwner = owner == VehicleFlarePaintOwner::GhostVehicle;
                VehicleFlareState &flare = NativeVehicleFlareOwnerState(
                        owner, vehicleFlare_.states[lightIndex],
                        ghost_.vehicleFlareStates[lightIndex]);
                const glm::mat4 lightToWorld = ghostOwner
                        ? glm::translate(glm::mat4(1.0f), frame.flareGhostPosition) *
                                glm::mat4_cast(frame.flareGhostRotation)
                        : context.vehicle.flareToWorld;
                VehicleFlareOcclusionQueryWheel &queryWheel = flare.queryWheel;
                prepareFlareQueryIssue(&flare);

                const float sourceIntensity = light.vehicleBrakeInput
                        ? NativeVehicleBrakeFlareIntensity(
                                  NativeVehicleFlareOwnerState<const float>(
                                          owner, context.state.brake, frame.flareGhostBrakeInput),
                                  mood_.vehicleRearRunningLightEnabled)
                        : light.intensity * light.flareIntensity;
                const glm::vec3 storedPosition{
                        light.position.x, light.position.y, light.position.z};
                const glm::vec3 worldPosition = light.dynamicVehicle
                        ? transformFlarePosition(lightToWorld, storedPosition)
                        : storedPosition;
                const glm::mat4 &lightViewProjection =
                        flarePresentation ? frame.values.flareViewProjection :
                        NativeVehicleFlareCameraSample(
                                light.dynamicVehicle, context.camera.viewProjection,
                                context.raceVehicleCamera != nullptr
                                        ? &context.vehicleCamera.viewProjection : nullptr);
                const glm::vec3 &lightCameraPosition =
                        flarePresentation ? frame.values.flareCameraPosition :
                        NativeVehicleFlareCameraSample(
                                light.dynamicVehicle, context.camera.position,
                                context.raceVehicleCamera != nullptr
                                        ? &context.vehicleCamera.position : nullptr);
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
                        !light.dynamicVehicle || context.raceVehicleCamera == nullptr;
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
                            sceneFlare ? context.camera.view : context.vehicleCamera.view, queryPosition);
                    ds.SetFloats(vehicleFlareProgram_.occlusionPositionSlot, glm::value_ptr(queryViewPosition), 3u, 1);
                    ds.SetMatrix4(vehicleFlareProgram_.occlusionViewProjectionSlot, glm::value_ptr(
                                    sceneFlare ? context.camera.projection : context.vehicleCamera.projection), 1, false);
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
                                frame.synchronizeInitialFlareQuery)) {
                        initialReads.push_back({&flare, flare.queries[issue], {}});
                    }
                }
                const bool awaitsRead = !initialReads.empty() && initialReads.back().flare == &flare &&
                        !initialReads.back().finish;
                const auto finish = [=, this, &flare, &light, &context, &queryWheel] {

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
                                 light.baseColor.z, context.state.brake, sourceIntensity,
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
                            NativeVisualViewPose(sceneFlare ? context.camera.view : context.vehicleCamera.view),
                            {worldPosition.x, worldPosition.y, worldPosition.z});
                    flare.visibleIntensity = NativePointFlareDepthIntensity(
                            flare.visibleIntensity, viewDepth,
                            sceneFlare ? context.camera.farDistance : context.vehicleCamera.farDistance);
                } else {
                    flare.visibleIntensity = std::max(
                            flare.visibleIntensity - flareDelta * 3.0f, 0.0f);
                }
                };
                if (awaitsRead) {
                    initialReads.back().finish = finish;
                } else {
                    finish();
                }
            }
        }
        // The crowd's cars' flares, queried after the ghost car's.
        CrowdFlares(ds, frame, flareDelta, NativeVehicleFlareSynchronizeInitialQuery(firstFlareFrame,
                                                                                    frame.synchronizeInitialFlareQuery));
        // LensFlareAdd (00959260) takes the sun's flare from the scene's
        // directional light: only while its flags have 0x10 and its
        // Intensity x FlareIntensity (a float product) exceeds 0.01, which
        // is then the level the flare fades in to.
        float directionalTarget = 1.0f;
        bool directionalFlareShown = directionalFlare_.enabled;
        if (scene_->directionalLight) {
            const auto &sun = *scene_->directionalLight;
            directionalTarget = static_cast<float>(NativeFloat::Multiply(sun.intensity, sun.flareIntensity));
            directionalFlareShown = directionalFlareShown && (sun.flags & 0x10u) != 0u && directionalTarget > 0.01f;
        }
        if (!directionalFlareShown) directionalFlare_.state.visibleIntensity = 0.0f;
        if (directionalFlareShown) {
            VehicleFlareState &flare = directionalFlare_.state;
            ds.SetMatrix4(vehicleFlareProgram_.occlusionViewProjectionSlot, glm::value_ptr(frame.values.flareViewProjection), 1, false);
            VehicleFlareOcclusionQueryWheel &queryWheel = flare.queryWheel;
            prepareFlareQueryIssue(&flare);
            const glm::vec4 clip = frame.values.flareViewProjection *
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
                        context.camera.view, directionalOcclusionPosition);
                ds.SetFloats(vehicleFlareProgram_.occlusionPositionSlot, glm::value_ptr(queryViewPosition), 3u, 1);
                ds.SetMatrix4(vehicleFlareProgram_.occlusionViewProjectionSlot, glm::value_ptr(context.camera.projection), 1, false);
                const std::uint32_t issue = queryWheel.issueIndex;
                issueFlareQuery(flare, issue);
                NativeVehicleFlareQueryMarkIssued(&queryWheel);
                if (NativeVehicleFlareSynchronizeInitialQuery(
                            firstFlareFrame,
                            frame.synchronizeInitialFlareQuery)) {
                    initialReads.push_back({&flare, flare.queries[issue], {}});
                }
            } else {
                flare.visible = false;
            }
            const bool awaitsRead = !initialReads.empty() && initialReads.back().flare == &flare &&
                    !initialReads.back().finish;
            const auto finish = [=, this, &flare] {
            const float directionalFlareDelta = NativeVehicleFlareFrameDelta(
                    clock_.presentationFrameDeltaSeconds,
                    NativeDirectionalFlarePresentationDelta(
                            flareFrameTime,
                            directionalFlare_.presentationTimeMs.value_or(0u),
                            directionalFlare_.presentationTimeMs.has_value(),
                            flareDelta));
            flare.visibleIntensity = NativeVehicleFlareAdvanceIntensity(
                    flare.visibleIntensity, directionalTarget, directionalFlareDelta, flare.visible && inFrustum);
            };
            if (awaitsRead) {
                initialReads.back().finish = finish;
            } else {
                finish();
            }
        }
        if (!initialReads.empty()) {
            const std::uint64_t number = initialReads.front().query.first;
            std::vector<std::uint32_t> queries;
            for (const InitialRead &read : initialReads) queries.push_back(read.query.second);
            if (gpu_->CurrentFrame() != nullptr && gpu_->CurrentFrame()->Number() == number) gpu_->EndPass();
            const auto samples = gpu_->Vulkan().OcclusionResults(number, queries, true);
            for (std::size_t index = 0u; index < initialReads.size(); ++index) {
                InitialRead &read = initialReads[index];
                read.flare->visible = samples[index].value_or(0u) != 0u;
                NativeVehicleFlareQueryMarkConsumed(&read.flare->queryWheel);
                read.finish();
            }
        }
        if (flareSceneTarget) gpu_->SetTarget(*flareSceneTarget);
        ds.ColorMask(true, true, true, true);
    }
}

// The flares' depth with every car's glass in it (SetFlaresHiddenByCarGlass):
// the scene's depth copied, then the vehicles' glass and the crowd's drawn
// into it, depth only (as each draws in the transparent pass, but writing
// depth); the flares' points are then tested against it.
void Renderer::FlareGlassDepth(vk::DrawState &ds, const FrameContext &frame) {
    const vk::PassTarget scene = gpu_->CurrentTarget();
    vk::Image &glass = gpu_->ImageOf(targets_.flareGlassDepthTexture);
    if (scene.depth == nullptr || scene.depth->Width() != glass.Width() || scene.depth->Height() != glass.Height() ||
        scene.depth->Desc().format != glass.Desc().format)
        return;
    VkCommandBuffer commands = gpu_->Outside();
    scene.depth->Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    glass.Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageCopy copy{};
    const VkImageAspectFlags aspects = vk::FormatAspect(glass.Desc().format);
    copy.srcSubresource = {aspects, 0u, 0u, 1u};
    copy.dstSubresource = {aspects, 0u, 0u, 1u};
    copy.extent = {glass.Width(), glass.Height(), 1u};
    vkCmdCopyImage(commands, scene.depth->Handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, glass.Handle(),
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &copy);
    vk::PassTarget target = scene;
    target.depth = &glass;
    gpu_->SetTarget(target);
    const vk::DrawState::Saved saved = ds.Save();
    const vk::VertexInputState input = ds.Vertices();
    const bool nativeWorld = frame.pass.nativeWorld, localVehicleCamera = frame.pass.localVehicleCamera;
    // (As DrawTransparent draws the vehicles' glass.)
    frame.pass.nativeWorld = true;
    frame.pass.localVehicleCamera = true;
    glassDepthOnly_ = true;
    for (const sandbox::PhysicsSandboxRenderInstance *instance : lists_.drawFrameLists.vehicleDistance)
        DrawInstance(*instance, ds, frame);
    CrowdGlassDraws(ds, true);
    glassDepthOnly_ = false;
    frame.pass.nativeWorld = nativeWorld;
    frame.pass.localVehicleCamera = localVehicleCamera;
    ds.Vertices() = input;
    ds.Restore(saved);
}

// A lens flare through the game's programs: CDx9Flare's camera-facing quad
// (its corners made here, as the game's are), the vertex program the engine
// generates for that fixed-function pass and its stage (texture x diffuse).
// False when the pass is unavailable (the hand-written draw stands in).
bool Renderer::DrawFlareQuad(vk::DrawState &ds, const FrameContext &context, std::uint32_t texture,
                             const glm::vec3 &center, const glm::vec3 &right, const glm::vec3 &up, float size,
                             const glm::vec3 &color, const glm::mat4 &viewProjection, const glm::vec3 &eye) {
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    if (!nativeWorldResources_ || texture == 0u) return false;
    if (!flarePassTried_) {
        flarePassTried_ = true;
        PlugShaderFixedPixel record;
        PlugShaderFixedPixelStage stage;
        stage.colorOp = 4u;   // D3DTOP_MODULATE
        stage.colorArg1 = 2u; // D3DTA_TEXTURE
        stage.colorArg2 = 0u; // D3DTA_DIFFUSE
        stage.alphaOp = 4u;
        stage.alphaArg1 = 2u;
        stage.alphaArg2 = 0u;
        stage.layer = 0u;
        record.stages.push_back(stage);
        std::string diagnostic;
        const std::string pixel = PlugShaderFixedPHlsl(record, &diagnostic);
        if (!pixel.empty()) {
            auto scope = nativeWorldResources_->Enter();
            flarePass_ = AuthoredStdGpuPass::CreateFromText(*gpu_, *nativeWorldResources_, NativeFlareVertexProgram,
                                                            pixel.c_str(), &diagnostic);
        }
        if (!flarePass_) std::fprintf(stderr, "Flare programs unavailable: %s\n", diagnostic.c_str());
    }
    if (!flarePass_) return false;
    struct Vertex {
        float position[3];
        std::uint32_t color;
        float uv[2];
    };
    // D3DCOLOR (BGRA bytes), the color already on byte steps.
    const auto byte = [](float value) {
        return static_cast<std::uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
    };
    const std::uint32_t packed = 0xff000000u | (byte(color.r) << 16u) | (byte(color.g) << 8u) | byte(color.b);
    constexpr float corners[4][4]{{-1, -1, 0, 1}, {1, -1, 1, 1}, {1, 1, 1, 0}, {-1, 1, 0, 0}};
    std::array<Vertex, 4> vertices{};
    for (std::size_t i = 0; i < 4; ++i) {
        const glm::vec3 position = center + (right * corners[i][0] + up * corners[i][1]) * size;
        vertices[i] = {{position.x, position.y, position.z}, packed, {corners[i][2], corners[i][3]}};
    }
    constexpr std::array<std::uint32_t, 6> indices{0, 1, 2, 0, 2, 3};
    const vk::RingSpan vertexSpan = ds.Stream(vertices.data(), sizeof vertices);
    const vk::RingSpan indexSpan = ds.Stream(indices.data(), sizeof indices);
    const std::array<AuthoredVertexStream, 3> streams{{
            {EPlugVDcl_Position, EPlugVDclType_Float3, vertexSpan.buffer, sizeof(Vertex),
             static_cast<std::size_t>(vertexSpan.offset) + offsetof(Vertex, position)},
            {EPlugVDcl_Color0, EPlugVDclType_ColorD3D, vertexSpan.buffer, sizeof(Vertex),
             static_cast<std::size_t>(vertexSpan.offset) + offsetof(Vertex, color)},
            {EPlugVDcl_TexCoord0, EPlugVDclType_Float2, vertexSpan.buffer, sizeof(Vertex),
             static_cast<std::size_t>(vertexSpan.offset) + offsetof(Vertex, uv)}}};
    AuthoredStdGpuPass::Draw draw;
    draw.streams = streams.data();
    draw.streamCount = streams.size();
    draw.indices = indexSpan.buffer;
    draw.indexByteOffset = static_cast<std::size_t>(indexSpan.offset);
    draw.count = static_cast<std::uint32_t>(indices.size());
    draw.alphaTest = {8u, 0u, 0u};
    draw.value = [&](const NativeAuthoredValueRequest &request, NativeAuthoredWords *words, std::size_t count) {
        if (request.parameter != nullptr) {
            std::array<float, 4> value{1, 1, 1, 1};
            if (request.name == "FixedRows0") value = {0, 1, 0, 0};
            else if (request.name != "FixedTextureFactor") return false;
            std::memcpy(words, value.data(), sizeof value);
            return true;
        }
        if (request.name == "VisualPrCamera" && count == 4u) {
            // The corners are world positions: the camera's rows, D3D depth.
            std::array<std::array<float, 4>, 4> rows;
            for (std::size_t r = 0; r < 4; ++r)
                for (std::size_t c = 0; c < 4; ++c)
                    rows[r][c] = r == 2 ? 0.5f * (viewProjection[c][2] + viewProjection[c][3]) : viewProjection[c][r];
            std::memcpy(words, rows.data(), sizeof rows);
            return true;
        }
        if (request.name == "EyeInVisual" && count == 1u) {
            const std::array<float, 4> value{eye.x, eye.y, eye.z, 1.0f};
            std::memcpy(words, value.data(), sizeof value);
            return true;
        }
        return false;
    };
    draw.texture = [&](const NativeAuthoredSampler &) -> std::optional<AuthoredShaderTextureBinding> {
        return AuthoredShaderTextureBinding{0u, texture, std::nullopt};
    };
    std::string diagnostic;
    auto scope = nativeWorldResources_->Enter();
    NativeMainRasterScope raster(ds, true, context.width, context.height);
    const bool drawn = flarePass_->DrawElements(draw, &diagnostic);
    if (!drawn) std::fprintf(stderr, "Flare draw failed: %s\n", diagnostic.c_str());
    static bool tracedFlare = false;
    if (drawn && !tracedFlare && CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr) {
        tracedFlare = true;
        std::fprintf(stderr, "flare drawn through the game's programs\n");
    }
    // The hand-written flare program is current again for the next.
    ds.UseProgram(vehicleFlareProgram_.program.get());
    ds.Vertices() = vehicleFlare_.vertexInput;
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    return drawn;
#else
    (void)ds; (void)context; (void)texture; (void)center; (void)right; (void)up; (void)size; (void)color;
    (void)viewProjection; (void)eye;
    return false;
#endif
}

void Renderer::DrawFlares(const FlareFrame &frame) {
    const FrameContext &context = frame.context;
    vk::DrawState &ds = MainState();
    const auto &flarePresentation = vehicle_.flarePresentation.Value();

        if (!frame.values.flaresActive) {
            return;
        }
        ds.UseProgram(vehicleFlareProgram_.program.get());
        ds.Set(vehicleFlareProgram_.directionalBodySlot, false);
        ds.SetMatrix4(vehicleFlareProgram_.viewProjectionSlot, glm::value_ptr(frame.values.flareViewProjection), 1, false);
        ds.SetFloats(vehicleFlareProgram_.cameraRightSlot, glm::value_ptr(frame.values.flareCameraRight), 3u, 1);
        ds.SetFloats(vehicleFlareProgram_.cameraUpSlot, glm::value_ptr(frame.values.flareCameraUp), 3u, 1);
        ds.Set(vehicleFlareProgram_.inverseViewportSlot, 1.0f / static_cast<float>(context.width), 1.0f / static_cast<float>(context.height));
        ds.SetTexture(vehicleFlareProgram_.lightOccTextureSlot, cloudLightOcc_.texture);
        ds.Set(vehicleFlareProgram_.useLightOccSlot, false);
        ds.DepthTest(false);
        // Lens flares are camera-facing sprites. Do not inherit the final
        // solid material's cull state from the scene pass.
        ds.CullEnable(false);
        ds.BlendEnable(true);
        ds.BlendFunc(VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE);
        ds.DepthWrite(false);
        ds.Vertices() = vehicleFlare_.vertexInput;
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        // (The crowd's cars' paints first, as the ghost car's are.)
        CrowdPaintFlares(ds);
        for (std::size_t lightIndex = 0u;
             lightIndex < scene_->lights.size(); ++lightIndex) {
            const sandbox::PhysicsSandboxRenderLight &light =
                    scene_->lights[lightIndex];
            if (!light.visible ||
                !light.lensFlareEnabled ||
                (light.nightOnly && !mood_.isNight) ||
                (light.dynamicVehicle &&
                 (!vehicle_.localVehicleVisible ||
                  light.dynamicVehicleIndex != 0u ||
                  light.lodLevel != context.activeVehicleLod)) ||
                !context.mips.BindingsActive(light.mipBindings) ||
                (light.flags & 0x10u) == 0u ||
                !(light.flareSize > 0.0f)) {
                continue;
            }
            // Installed Stadium point and spot lights reference the same
            // SunFlare bitmap as the directional weather light. Lights
            // without an authored flare retain the viewport WhiteFlare
            // fallback used by LensFlareAdd.
            const std::uint32_t flareTexture = light.dynamicVehicle
                    ? vehicleFlare_.texture
                    : (!light.flareBitmapPath.empty()
                               ? sceneTextures_.sunFlareTexture : sceneTextures_.defaultFlareTexture);
            ds.SetTexture(vehicleFlareProgram_.textureSlot, flareTexture);
            const glm::vec3 storedPosition{
                    light.position.x, light.position.y, light.position.z};
            const glm::vec3 localWorldPosition = light.dynamicVehicle
                    ? transformFlarePosition(context.vehicle.flareToWorld, storedPosition)
                    : storedPosition;
            const glm::vec3 ghostWorldPosition = light.dynamicVehicle &&
                            context.poses.Ghost().present
                    ? transformFlarePosition(
                              glm::translate(glm::mat4(1.0f), frame.flareGhostPosition) *
                                      glm::mat4_cast(frame.flareGhostRotation),
                              storedPosition)
                    : localWorldPosition;
            const std::size_t paintCount = NativeVehicleFlarePaintCount(
                    light.dynamicVehicle, context.poses.Ghost().present);
            for (std::size_t paintIndex = 0u;
                 paintIndex < paintCount; ++paintIndex) {
                const auto owner = NativeVehicleFlarePaintOwnerForIndex(
                        light.dynamicVehicle, context.poses.Ghost().present, paintIndex);
                const VehicleFlareState &flare = NativeVehicleFlareOwnerState(
                        owner, vehicleFlare_.states[lightIndex],
                        ghost_.vehicleFlareStates[lightIndex]);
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
                ds.SetFloats(vehicleFlareProgram_.colorSlot, glm::value_ptr(color), 3u, 1);
                const glm::vec3 &worldPosition =
                        NativeVehicleFlarePaintOwnerForIndex(
                                light.dynamicVehicle, context.poses.Ghost().present,
                                paintIndex) ==
                                VehicleFlarePaintOwner::GhostVehicle
                        ? ghostWorldPosition : localWorldPosition;
                const VehicleFlareCameraDomain cameraDomain =
                        NativeVehicleFlarePaintCameraDomain(
                                light.dynamicVehicle, paintIndex);
                const glm::mat4 &lightViewProjection =
                        flarePresentation ? frame.values.flareViewProjection :
                        NativeVehicleFlareCameraSample(
                                cameraDomain, context.camera.viewProjection,
                                context.raceVehicleCamera != nullptr
                                        ? &context.vehicleCamera.viewProjection : nullptr);
                const glm::vec3 &lightCameraPosition =
                        flarePresentation ? frame.values.flareCameraPosition :
                        NativeVehicleFlareCameraSample(
                                cameraDomain, context.camera.position,
                                context.raceVehicleCamera != nullptr
                                        ? &context.vehicleCamera.position : nullptr);
                const glm::vec3 &lightCameraRight =
                        flarePresentation ? frame.values.flareCameraRight :
                        NativeVehicleFlareCameraSample(
                                cameraDomain, context.camera.right,
                                context.raceVehicleCamera != nullptr
                                        ? &context.vehicleCamera.right : nullptr);
                const glm::vec3 &lightCameraUp =
                        flarePresentation ? frame.values.flareCameraUp :
                        NativeVehicleFlareCameraSample(
                                cameraDomain, context.camera.up,
                                context.raceVehicleCamera != nullptr
                                        ? &context.vehicleCamera.up : nullptr);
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
                                               ? glm::mat3_cast(frame.flareGhostRotation)
                                               : glm::mat3(context.vehicle.flareToWorld)) *
                                            storedDirection
                                    : storedDirection);
                    if (glm::dot(worldDirection,
                                 toCamera / std::sqrt(distanceSquared)) <
                            light.flareFacingCosine) {
                        continue;
                    }
                }
                ds.SetMatrix4(vehicleFlareProgram_.viewProjectionSlot, glm::value_ptr(lightViewProjection), 1, false);
                ds.SetFloats(vehicleFlareProgram_.cameraRightSlot, glm::value_ptr(lightCameraRight), 3u, 1);
                ds.SetFloats(vehicleFlareProgram_.cameraUpSlot, glm::value_ptr(lightCameraUp), 3u, 1);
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
                                         static_cast<float>(context.width),
                                 (0.5f - flareClip.y / flareClip.w * 0.5f) *
                                         static_cast<float>(context.height),
                                 flare.visibleIntensity, color.r,
                                 color.g, color.b, light.flareSize,
                                 flareTexture);
                }
                if (DrawFlareQuad(ds, context, flareTexture, worldPosition, lightCameraRight, lightCameraUp,
                                  light.flareSize, color, lightViewProjection, lightCameraPosition)) continue;
                ds.Set(vehicleFlareProgram_.centerSizeSlot, worldPosition.x, worldPosition.y, worldPosition.z, light.flareSize);
                ds.Draw(6u);
            }
        }
        if (directionalFlare_.enabled && directionalFlare_.state.visibleIntensity > 0.0f) {
            ds.Set(vehicleFlareProgram_.useLightOccSlot, frame.cloudLightOccReady ? true : false);
            ds.SetMatrix4(vehicleFlareProgram_.viewProjectionSlot, glm::value_ptr(frame.values.flareViewProjection), 1, false);
            ds.SetFloats(vehicleFlareProgram_.cameraRightSlot, glm::value_ptr(frame.values.flareCameraRight), 3u, 1);
            ds.SetFloats(vehicleFlareProgram_.cameraUpSlot, glm::value_ptr(frame.values.flareCameraUp), 3u, 1);
            // CFuncWeather chunk 0x0503400c serializes 18 degrees for the
            // sun and 2.25 degrees for the moon. LensFlaresFindVisible turns
            // that half-angle into a camera-facing quad at 0.95 * FarZ.
            const float flareSize = std::tan(glm::radians(directionalFlare_.halfAngle)) *
                    frame.values.directionalDistance;
            ds.SetTexture(vehicleFlareProgram_.textureSlot, sceneTextures_.sunFlareTexture);
            ds.Set(vehicleFlareProgram_.centerSizeSlot, frame.values.directionalSourcePosition.x, frame.values.directionalSourcePosition.y, frame.values.directionalSourcePosition.z, flareSize);
            const auto packedColor = NativeDirectionalFlarePackedColor(
                    {mood_.sunColor[0], mood_.sunColor[1], mood_.sunColor[2]},
                    directionalFlare_.parameter,
                    directionalFlare_.state.visibleIntensity);
            const glm::vec3 color{
                    packedColor[0], packedColor[1], packedColor[2]};
            if (std::getenv("CLAUDE_TRACE_FLARE"))
                std::fprintf(stderr, "SUNCOLOR t=%lld int=%g color=%g,%g,%g size=%g dist=%g sun=%g,%g,%g param=%g\n", static_cast<long long>(context.state.timeMs),
                        directionalFlare_.state.visibleIntensity, color.r * 255.0f, color.g * 255.0f, color.b * 255.0f, flareSize,
                        frame.values.directionalDistance, mood_.sunColor[0], mood_.sunColor[1], mood_.sunColor[2], directionalFlare_.parameter);
            ds.SetFloats(vehicleFlareProgram_.colorSlot, glm::value_ptr(color), 3u, 1);
            ds.Draw(6u);
            ds.Set(vehicleFlareProgram_.useLightOccSlot, false);
        }
        ds.DepthTest(true);
        ds.DepthWrite(true);
        ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
}

}  // namespace foreverviewer
