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

#include "app/viewer/renderer_shared.h"
#include "app/viewer/renderer_transparent.h"

namespace foreverviewer {
namespace sandbox = forevervalidator::experimental;

void Renderer::DrawTransparent(TransparentFrame &frame) {
    // The frame's state and Draw's helpers, by the names Draw gives them.
    vk::DrawState &ds = MainState();
    const auto &transparent = frame.transparent, &vehicleDistance = frame.vehicleDistance;
    const auto &additive = frame.additive, &vehicleAdditive = frame.vehicleAdditive;
    const auto &alphaAdditive = frame.alphaAdditive, &vehicleAlphaAdditive = frame.vehicleAlphaAdditive;
    const auto &mainRealSelected = frame.mainRealSelected;
    bool &localVehicleCameraPass = frame.localVehicleCameraPass;
    bool &nativeWorldPassActive = frame.nativeWorldPassActive;
    auto &windowInstances = frame.windowInstances;
    const auto &effectsState = frame.effectsState;
    const auto *const particleEmitterState = frame.particleEmitterState;
    const bool deferStandardParticles = frame.deferStandardParticles;
    const auto *const vehicleCamera = frame.vehicleCamera;
    const glm::mat4 &viewProjection = frame.viewProjection, &vehicleViewProjection = frame.vehicleViewProjection;
    const glm::vec3 &vehicleCameraRight = frame.vehicleCameraRight, &vehicleCameraUp = frame.vehicleCameraUp,
                    &vehicleCameraPosition = frame.vehicleCameraPosition;
    const bool fixedFunctionFog = frame.fixedFunctionFog;
    const glm::vec3 &fixedFunctionFogColor = frame.fixedFunctionFogColor;
    const auto &nativeWorldBinding = frame.nativeWorldBinding;
    const auto &mainWorldPlaneRejected = frame.mainWorldPlaneRejected;
    const auto &drawInstance = frame.drawInstance;
    const auto &drawInstances = frame.drawInstances;
    windowInstances.clear();
    for (const sandbox::PhysicsSandboxRenderInstance *instance : transparent) {
        if (mainRealSelected[instance - scene_->instances.data()]) continue;
        if (const auto *binding = nativeWorldBinding(*instance)) {
            if (binding->delayedBuffer != NativeWorldMainDelayedBuffer::Distance424) continue;
        }
        // CellCullAndRenderObjects rejects physical providers before +424
        // enqueue. Keep legacy sort inputs and all other passes unchanged.
        if (mainWorldPlaneRejected(*instance)) continue;
        windowInstances.push_back(instance);
    }
    // As a resident window of the scene's classified list, drawn in this
    // frame's order: each recorded draw a run of its own, drawn alone where
    // its instance draws. Instances bound to the world's queues or of the
    // real-key queue's kind are left out of it (their recordings would not
    // hold the values they take per frame), and frames drawing any of them
    // draw the list by their packets. Only with
    // FOREVERVIEWER_RESIDENT_TRANSPARENT=1: with water captures in the frame
    // the window leaves visible instances out (Bay's start platform), and
    // drawing by packets costs no more.
    static const bool residentTransparent = [] {
        const char *value = std::getenv("FOREVERVIEWER_RESIDENT_TRANSPARENT");
        return value != nullptr && std::strcmp(value, "0") != 0;
    }();
    if (residentTransparent && residentSorted_.commands && !windowInstances.empty()) {
        ResidentAdditive &window = residentSorted_;
        std::vector<std::uint32_t> &masterIndex = sortedMasterIndex_;
        const std::uint64_t key = reinterpret_cast<std::uint64_t>(scene_.get()) ^ classifiedGeneration_ << 1u;
        if (window.masterKey != key || masterIndex.size() != scene_->instances.size()) {
            window.masterKey = key;
            ++window.masterVersion;
            window.master.clear();
            masterIndex.assign(scene_->instances.size(), ~0u);
            for (const auto *instance : classifiedLists_.transparent) {
                std::uint32_t &at = masterIndex[instance - scene_->instances.data()];
                if (at != ~0u || nativeWorldBinding(*instance) != nullptr || frame.mainRealKey(*instance)) continue;
                at = static_cast<std::uint32_t>(window.master.size());
                window.master.push_back(instance);
            }
        }
        std::vector<std::uint32_t> &order = sortedOrder_;
        order.clear();
        bool byCode = false;
        for (const auto *instance : windowInstances) {
            const std::uint32_t at = masterIndex[instance - scene_->instances.data()];
            byCode = byCode || at == ~0u;
            order.push_back(at);
        }
        if (byCode) {
            drawInstances(windowInstances);
        } else {
            std::vector<std::uint8_t> &drawn = sortedDrawn_;
            drawn.assign(window.master.size(), 0u);
            for (const std::uint32_t at : order) drawn[at] = 1u;
            const auto visible = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
                const std::uint32_t at = masterIndex[&instance - scene_->instances.data()];
                return at != ~0u && drawn[at] != 0u;
            };
            frame.drawResidentOrdered(window.window, window.commands.get(), window.masterVersion, window.master,
                                      visible, order);
        }
    } else {
        drawInstances(windowInstances);
    }
    localVehicleCameraPass = true;
    for (const sandbox::PhysicsSandboxRenderInstance *instance :
         vehicleDistance) {
        if (mainRealSelected[instance - scene_->instances.data()]) continue;
        drawInstance(*instance);
    }
    localVehicleCameraPass = false;
    nativeWorldPassActive = false;
    ds.BlendFunc(VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE);
    ds.PolygonOffsetEnable(true);
    ds.PolygonOffsetValues(-1.0f, -1.0f);
    // The additive list (the scene's classification): a resident window of
    // those not bound to the world's queues.
    const auto drawResidentList = [&](ResidentAdditive &window,
                                      const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &list) {
        const std::uint64_t key = reinterpret_cast<std::uint64_t>(scene_.get()) ^ classifiedGeneration_ << 1u;
        if (window.masterKey != key) {
            window.masterKey = key;
            ++window.masterVersion;
            window.master.clear();
            for (const auto *instance : list) {
                if (nativeWorldBinding(*instance) == nullptr) window.master.push_back(instance);
            }
        }
        const auto all = [](const sandbox::PhysicsSandboxRenderInstance &) { return true; };
        frame.drawResidentList(window.window, window.commands.get(), window.masterVersion, window.master, all);
    };
    drawResidentList(residentAdditive_, additive);
    localVehicleCameraPass = true;
    for (const sandbox::PhysicsSandboxRenderInstance *instance :
         vehicleAdditive) {
        if (nativeWorldBinding(*instance) != nullptr) continue;
        drawInstance(*instance);
    }
    localVehicleCameraPass = false;
    ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE);
    windowInstances.clear();
    for (const sandbox::PhysicsSandboxRenderInstance *instance :
         alphaAdditive) {
        if (nativeWorldBinding(*instance) == nullptr) windowInstances.push_back(instance);
    }
    drawInstances(windowInstances);
    localVehicleCameraPass = true;
    for (const sandbox::PhysicsSandboxRenderInstance *instance :
         vehicleAlphaAdditive) {
        if (nativeWorldBinding(*instance) != nullptr) continue;
        drawInstance(*instance);
    }
    localVehicleCameraPass = false;
    ds.PolygonOffsetEnable(false);
    DrawVehicleParticles(
            effectsState, glm::value_ptr(vehicleCamera != nullptr
                                          ? vehicleViewProjection
                                          : viewProjection),
            glm::value_ptr(vehicleCameraRight),
            glm::value_ptr(vehicleCameraUp),
            glm::value_ptr(vehicleCameraPosition), particleEmitterState,
            deferStandardParticles
                    ? VehicleParticleRenderPass::
                              AfterDirectionalReceiverWithoutStandard
                    : VehicleParticleRenderPass::AfterDirectionalReceiver,
            true, fixedFunctionFog,
            glm::value_ptr(fixedFunctionFogColor));
}

}  // namespace foreverviewer
