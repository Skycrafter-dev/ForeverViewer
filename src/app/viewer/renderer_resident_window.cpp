#include "app/viewer/renderer_resident_window.h"

#include "app/viewer/authored_prelight.h"
#include "app/viewer/authored_tselfi.h"
#include "app/viewer/authored_world_pass.h"
#include "app/viewer/block_skin_images.h"
#include "app/viewer/cloud_composition.h"
#include "app/viewer/draw/instance_recording.h"
#include "app/viewer/draw_profile.h"
#include "app/viewer/frame/sub_visual_animation.h"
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
#include "app/viewer/renderer.h"
#include "app/viewer/renderer_shared.h"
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


namespace {

// The resident windows' settings.
// FOREVERVIEWER_RESIDENT_STATS=1 prints their resets and recordings.
const bool residentStats = std::getenv("FOREVERVIEWER_RESIDENT_STATS") != nullptr;
// The GPU writes the runs' commands (vk::ResidentCommands), from the
// instances' boxes and the CPU's other tests, and the per-frame record
// words of the instances it can; FOREVERVIEWER_RESIDENT_STRICT=1 stops
// when a visible draw was left out of the recorded set.
const bool residentStrict = std::getenv("FOREVERVIEWER_RESIDENT_STRICT") != nullptr;
// FOREVERVIEWER_RESIDENT_VERIFY=N: every N frames, the GPU's
// test results and the records it wrote are read back and compared with
// the CPU's (STRICT aborts on a difference).
const int residentVerify = [] {
    const char *value = std::getenv("FOREVERVIEWER_RESIDENT_VERIFY");
    return value != nullptr ? std::max(std::atoi(value), 0) : 0;
}();
// The margin of the GPU's box test: the CPU's own (outsideFrustumPlanes),
// with the same arithmetic, so that the GPU keeps the instances the
// usual way draws (the planes are the game's culling frustum, not the
// clip volume: an instance outside them by less than a larger margin
// can make fragments). And the larger margin of the CPU's test of runs'
// bounds (runs that may draw: always a superset of those the GPU draws).
// (FOREVERVIEWER_RESIDENT_RUN_MARGIN sets the latter, to check that a
// too small one is caught.)
constexpr float ResidentBoxMargin = 0.5f;
const float ResidentRunMargin = [] {
    const char *value = std::getenv("FOREVERVIEWER_RESIDENT_RUN_MARGIN");
    return value != nullptr ? static_cast<float>(std::atof(value)) : 8.0f;
}();
// Instances per range (FOREVERVIEWER_RESIDENT_RANGE=N: N, to test windows
// of many ranges), and a new range's first arena (FOREVERVIEWER_RESIDENT_
// ARENA_KB=N: N KB, to test recordings out of room).
const std::size_t ResidentRangeInstances = [] {
    const char *value = std::getenv("FOREVERVIEWER_RESIDENT_RANGE");
    const long range = value != nullptr ? std::atol(value) : 0;
    return range > 0 ? static_cast<std::size_t>(range) : std::size_t{1024u};
}();
const std::uint64_t ResidentArenaBytes = [] {
    const char *value = std::getenv("FOREVERVIEWER_RESIDENT_ARENA_KB");
    const long kilobytes = value != nullptr ? std::atol(value) : 0;
    return kilobytes > 0 ? static_cast<std::uint64_t>(kilobytes) << 10u : std::uint64_t{4u} << 20u;
}();
// Bundles: ranges per bundle at most, and the frames a run stays in a
// bundle's set without drawing. FOREVERVIEWER_RESIDENT_COUNT=1 draws
// counted runs.
constexpr std::size_t ResidentBundleRanges = 8u;
constexpr std::uint32_t ResidentStaleFrames = 60u;
// (Default: wherever the device counts draws, see residentCountedDraws;
// even where empty indirect draws are cheap, hundreds of thousands of
// them are not. =0 / =1 decide.)
const int residentCountSet = [] {
    const char *value = std::getenv("FOREVERVIEWER_RESIDENT_COUNT");
    return value == nullptr ? -1 : std::strcmp(value, "0") != 0 ? 1 : 0;
}();
constexpr std::size_t ResidentCapturesPerFrame = 2048u;

// The values the GPU writes, by draw record (RecordValues) and by
// constant block (BlockValues); a GPU-posed instance's block key:
// the values of its blocks are those of every instance of the key
// (requirements, its material for the water captures' projections,
// the block values it has).
using V = WorldDynamicValues;
constexpr std::uint32_t RecordValues = V::VisualProjection | V::FogPlane | V::CloudPhase |
        V::MaterialAnimation | V::SlotEye | V::VDepTreeMipMaxZ | V::CloudUvRows | V::SubVisual;
constexpr std::uint32_t BlockValues = V::ViewProjection | V::CameraPosition |
        V::VDepViewProjection | V::TunnelEye | V::WaterReflectionProjection |
        V::WaterRefractionProjection;

using Instance = sandbox::PhysicsSandboxRenderInstance;

}  // namespace

std::uint8_t Renderer::ResidentExactKept(ResidentWindowRun &win, std::size_t index) {
    if (!win.gpuCommands) return win.kept[index];
    std::uint8_t &known = win.resident.exact[index];
    if (known == 0u) {
        const auto &instance = *win.master[index];
        known = static_cast<std::uint8_t>(1u + (!win.visible(instance) ? 0u : win.context.visibility.DrawEligible(instance) ? 2u : 1u));
    }
    return static_cast<std::uint8_t>(known - 1u);
}

// Every part of the window starts from the state the window starts
// with, as the usual way's chunks do: taken back after anything drew
// through main.
// (Taken where the window's draw-state work begins: the work before
// it, up to the ranges' commands, reads neither main nor the pass.
// Captures and recordings, when any, begin it earlier.)
inline void Renderer::TakeResidentState(ResidentWindowRun &win) {
    if (win.stateTaken) return;
    win.stateTaken = true;
    win.windowSaved = win.main.Save();
    if (!win.resident.start) win.resident.start = std::make_unique<vk::DrawState>(*gpu_);
    win.resident.start->KeepValuesOf(win.main);
}

inline vk::Pass & Renderer::BeginResidentWork(ResidentWindowRun &win) {
    TakeResidentState(win);
    if (win.windowPass == nullptr) win.windowPass = &gpu_->EnsurePass();
    return *win.windowPass;
}

inline void Renderer::RestartResidentMain(ResidentWindowRun &win) {
    if (!win.mainMoved) return;
    win.main.RestoreFrom(*win.resident.start, win.windowSaved);
    win.mainMoved = false;
}

// Without packets (FOREVERVIEWER_PACKETS=0, the instance filters):
// every visible instance by its code; without resident windows (see
// ResidentChoice), by its packets.
// An ordered window's instances by their packets, in its order.
inline void Renderer::DrawResidentInOrder(ResidentWindowRun &win) {
    lists_.drawFrameLists.visibleInstances.clear();
    for (const std::uint32_t at : *win.order) {
        if (ResidentExactKept(win, at) != 0u) lists_.drawFrameLists.visibleInstances.push_back(win.master[at]);
    }
    DrawInstances(win.context, lists_.drawFrameLists.visibleInstances);
}

inline std::size_t Renderer::ResidentPacketScene(ResidentWindowRun &win, std::size_t index) {
    return static_cast<std::size_t>(win.master[index] - scene_->instances.data());
}

// The instances' boxes for the GPU's test (made once per master list).
void Renderer::MakeResidentBoxes(ResidentWindowRun &win) {
    win.resident.boxes = std::make_unique<vk::Arena>(gpu_->Vulkan(), std::max<std::size_t>(win.master.size(), 1u) * 32u,
                                                 win.deviceArenas);
    const vk::RingSpan span = win.resident.boxes->Allocate(std::max<std::size_t>(win.master.size(), 1u) * 32u, 16u);
    auto *out = reinterpret_cast<float *>(span.data);
    for (std::size_t index = 0u; index < win.master.size(); ++index) {
        const std::size_t scene = static_cast<std::size_t>(win.master[index] - scene_->instances.data());
        float *box = out + index * 8u;
        std::fill(box, box + 8, 0.0f);
        if (!win.boxed(*win.master[index])) continue;
        const InstanceFrustumBox &frustumBox = instanceFrustumBoxes_[scene];
        std::copy(frustumBox.center.begin(), frustumBox.center.end(), box);
        box[3] = 1.0f;
        std::copy(frustumBox.half.begin(), frustumBox.half.end(), box + 4);
    }
    win.resident.boxes->Flush();
    // The tests' tables (see ResidentCommands' Tested).
    constexpr std::size_t EntryWords = 8u;
    std::vector<std::uint32_t> entries(std::max<std::size_t>(win.master.size(), 1u) * EntryWords, 0u);
    win.resident.cpuTested.clear();
    win.resident.mayEver.assign(win.master.size(), 0u);
    // Fences' deformed boxes (see ResidentCommands' FenceOutside):
    // per fence (entry word 6) its model's columns, its inverse's
    // rows x and z, its class; per class (mesh, far distance) its
    // mesh's bounds.
    std::vector<std::uint32_t> fences, classes;
    win.resident.fenceFar.clear();
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> classOf;
    const auto floatWord = [](float value) {
        std::uint32_t word;
        std::memcpy(&word, &value, 4u);
        return word;
    };
    // The GPU's high-MIP tests (residentGpuItems): an item per branch,
    // then per leaf of the list (8 words: first pose, pose count, box
    // center and half extents), their poses (12 words each).
    std::vector<std::uint32_t> items, itemPoses;
    const auto addItem = [&](const float *poses, std::uint32_t count, const float *box) {
        const std::uint32_t first = static_cast<std::uint32_t>(itemPoses.size() / 12u);
        itemPoses.resize(itemPoses.size() + 12u * count);
        std::memcpy(itemPoses.data() + 12u * first, poses, 48u * count);
        items.push_back(first);
        items.push_back(count);
        for (int k = 0; k < 6; ++k) {
            std::uint32_t bits;
            std::memcpy(&bits, box + k, 4u);
            items.push_back(bits);
        }
        return static_cast<std::uint32_t>(items.size() / 8u - 1u);
    };
    if (win.frame.residentGpuItems && win.mainTests) {
        for (const BranchPoses &range : branches_.poseRanges) {
            addItem(branches_.poses[range.first].data(), range.count, range.box.data());
        }
    }
    for (std::size_t index = 0u; index < win.master.size(); ++index) {
        const auto &instance = *win.master[index];
        const std::size_t scene = static_cast<std::size_t>(&instance - scene_->instances.data());
        if (win.context.visibility.DrawEligibleAnyLevel(instance)) win.resident.mayEver[index] = 2u;
        const InstanceHot *hot = win.context.visibility.Entry(instance);
        const std::size_t box = scene;
        const bool fence = box < instanceFrustumBoxes_.size() &&
                instanceFrustumBoxes_[box].kind == InstanceFrustumBox::Fence;
        std::uint32_t *entry = entries.data() + index * EntryWords;
        entry[0] = static_cast<std::uint32_t>(scene);
        entry[4] = entry[5] = ~0u;
        if (!win.mainTests) {
            // (As raceDrawEligible outside the main pass's
            // window.)
            if (hot == nullptr || (hot->flags & InstanceHot::Vehicle) != 0u) {
                entry[1] = 8u;
                win.resident.cpuTested.push_back(static_cast<std::uint32_t>(index));
                continue;
            }
            entry[1] = (hot->flags & InstanceHot::Drawable) != 0u &&
                    !(win.context.pass.mainSceneColor && (hot->flags & InstanceHot::MainRejected) != 0u) ? 1u : 0u;
            entry[2] = hot->mipFirst;
            entry[3] = hot->mipCount;
            continue;
        }
        const std::uint8_t cpuFlags = InstanceHot::Vehicle | (win.frame.residentGpuItems ? 0u : InstanceHot::HighMipLeaf);
        // (With the GPU's items, a fence's tests are the GPU's, its
        // deformed box too: flag 32.)
        if (hot == nullptr || (hot->flags & cpuFlags) != 0u || (fence && !win.frame.residentGpuItems)) {
            entry[1] = 8u;
            win.resident.cpuTested.push_back(static_cast<std::uint32_t>(index));
            continue;
        }
        std::uint32_t flags = 0u;
        if (fence && win.fencesCulled) {
            flags |= 32u;
            entry[6] = static_cast<std::uint32_t>(fences.size() / 21u);
            const glm::mat4 model = ToMatrix(instance.worldTransform);
            const glm::mat4 inverse = glm::inverse(model);
            for (int column = 0; column < 4; ++column) {
                for (int row = 0; row < 3; ++row) fences.push_back(floatWord(model[column][row]));
            }
            for (int row : {0, 2}) {
                for (int column = 0; column < 4; ++column) fences.push_back(floatWord(inverse[column][row]));
            }
            const auto key = std::make_pair(instance.meshIndex, floatWord(instance.lodFarDistance));
            const auto found = classOf.emplace(key, static_cast<std::uint32_t>(win.resident.fenceFar.size()));
            if (found.second) {
                const auto &mesh = scene_->meshes[instance.meshIndex];
                for (const float value : {mesh.boundsMin.x, mesh.boundsMax.x, mesh.boundsMin.y, mesh.boundsMax.y,
                                          mesh.boundsMin.z, mesh.boundsMax.z, 0.0f, 0.0f}) {
                    classes.push_back(floatWord(value));
                }
                win.resident.fenceFar.push_back(instance.lodFarDistance);
            }
            fences.push_back(found.first->second);
        }
        if ((hot->flags & InstanceHot::Drawable) != 0u && (hot->flags & InstanceHot::MainRejected) == 0u) flags |= 1u;
        if (!instance.dynamicVehicle && !instance.dynamicCloud && !instance.funcTreeAnimation &&
            instance.renderLayer == sandbox::PhysicsSandboxRenderLayer::World) {
            flags |= 2u;
            if (instance.staticVisionCorpus) flags |= 4u;
            if (win.frame.residentGpuItems && instance.staticVisionCorpus) {
                entry[5] = branches_.instanceBranch[scene];
                if (instance.highMipLeaf) {
                    // (As mainWorldGeometryTest: its box through its
                    // parent's model-view.)
                    const auto &leaf = *instance.highMipLeaf;
                    const auto pose = NativeVisualWorldPose(ToMatrix(leaf.parentTransform));
                    const float box[6] = {leaf.boundsCenter.x, leaf.boundsCenter.y, leaf.boundsCenter.z,
                                          leaf.boundsHalfExtents.x, leaf.boundsHalfExtents.y,
                                          leaf.boundsHalfExtents.z};
                    entry[4] = addItem(pose.data(), 1u, box);
                    flags |= 16u;
                }
            }
        }
        entry[1] = flags;
        entry[2] = hot->mipFirst;
        entry[3] = hot->mipCount;
    }
    const std::size_t mipWords = std::max<std::size_t>(instanceTable_.AllMips().size(), 1u) * 2u;
    if (items.empty()) items.assign(8u, 0u);
    if (itemPoses.empty()) itemPoses.assign(12u, 0u);
    std::vector<std::uint32_t> parents = win.frame.residentGpuItems ? branches_.parent : std::vector<std::uint32_t>{};
    if (parents.empty()) parents.push_back(~0u);
    if (fences.empty()) fences.assign(21u, 0u);
    if (classes.empty()) classes.assign(8u, 0u);
    win.resident.fences = static_cast<std::uint32_t>(win.resident.fenceFar.empty() ? 0u : fences.size() / 21u);
    win.resident.items = static_cast<std::uint32_t>(win.frame.residentGpuItems && win.mainTests ? items.size() / 8u : 0u);
    win.resident.tests = std::make_unique<vk::Arena>(
            gpu_->Vulkan(), (entries.size() + mipWords + items.size() + itemPoses.size() + parents.size() +
                             fences.size() + classes.size()) * 4u + 192u, win.deviceArenas);
    const vk::RingSpan entrySpan = win.resident.tests->Allocate(entries.size() * 4u, 16u);
    std::memcpy(entrySpan.data, entries.data(), entries.size() * 4u);
    const vk::RingSpan mipSpan = win.resident.tests->Allocate(mipWords * 4u, 16u);
    for (std::size_t mip = 0u; mip < instanceTable_.AllMips().size(); ++mip) {
        const std::uint32_t pair[2] = {instanceTable_.AllMips()[mip].selector, instanceTable_.AllMips()[mip].level};
        std::memcpy(mipSpan.data + mip * 8u, pair, 8u);
    }
    const auto put = [&](const std::vector<std::uint32_t> &words) {
        const vk::RingSpan span = win.resident.tests->Allocate(words.size() * 4u, 16u);
        std::memcpy(span.data, words.data(), words.size() * 4u);
        return win.commands->Address(win.resident.tests->Handle(), span.offset);
    };
    win.resident.testItems = put(items);
    win.resident.testItemPoses = put(itemPoses);
    win.resident.testParents = put(parents);
    win.resident.testFences = put(fences);
    win.resident.testFenceClasses = put(classes);
    win.resident.tests->Flush();
    win.resident.testEntries = win.commands->Address(win.resident.tests->Handle(), entrySpan.offset);
    win.resident.testMips = win.commands->Address(win.resident.tests->Handle(), mipSpan.offset);
}

// An instance's eye poses (see ResidentCommands' WriteValues): the
// specular frame's inverse, the terrain world's inverse, its terrain
// layers (count, bit 8 + layer: rebased) and per layer its uv rows
// before the rebase. Its words: none without either value.
inline std::size_t Renderer::ResidentEyePoseWords(ResidentWindowRun &win, std::size_t index) {
    const WorldPacket &packet = (*win.packets)[ResidentPacketScene(win, index)];
    if (!win.frame.residentGpuPoses || !packet.inputs || (packet.hot.set & (V::Specular | V::TerrainUvRows)) == 0u) return 0u;
    return 25u + 8u * packet.inputs->terrainLayerCount;
}

inline void Renderer::WriteResidentEyePoses(ResidentWindowRun &win, std::size_t index, std::uint32_t *out) {
    const WorldPacket &packet = (*win.packets)[ResidentPacketScene(win, index)];
    const InstanceReplayInputs &hot = packet.hot;
    const InstanceDynamics &in = *packet.inputs;
    std::fill(out, out + ResidentEyePoseWords(win, index), 0u);
    if ((hot.set & V::Specular) != 0u) {
        const NativeWorldSpecularFrame &frame = instanceDerived_->SpecularFrame(
                hot.instanceIndex, in.worldSpaceSpecular ? glm::mat4(1.0f) : hot.model, win.context.specularLightRotation);
        std::memcpy(out, frame.inverse.data(), 48u);
    }
    if ((hot.set & V::TerrainUvRows) == 0u) return;
    const auto inverse = NativeShaderTransform::Inverse(in.terrainWorld);
    std::memcpy(out + 12, inverse.data(), 48u);
    std::uint32_t layers = static_cast<std::uint32_t>(in.terrainLayerCount);
    for (std::size_t layer = 0; layer < in.terrainLayerCount; ++layer) {
        const auto &bitmap = *in.terrainBitmaps[layer];
        const auto address = NativeWorldSamplerAddress(bitmap.archivedSamplerFlags, bitmap.archivedFlags4c);
        const auto flags = (bitmap.archivedSamplerFlags & ~0x78u) | (address[0] << 3u) | (address[1] << 5u);
        if ((flags & 0x78u) == 0u) layers |= 256u << layer;
        const auto rows = NativeTerrainUvRows(in.terrainWorld, bitmap.textureCoordinateTransform,
                                              {0.0f, 0.0f, 0.0f}, flags, false);
        std::memcpy(out + 25 + 8 * layer, rows[0].data(), 16u);
        std::memcpy(out + 29 + 8 * layer, rows[1].data(), 16u);
    }
    out[24] = layers;
}

inline std::array<std::uint32_t, 3> Renderer::ResidentSpanKey(ResidentWindowRun &win, std::size_t index) {
    const InstanceReplayInputs &hot = (*win.packets)[ResidentPacketScene(win, index)].hot;
    const bool water = (hot.set & (V::WaterReflectionProjection | V::WaterRefractionProjection)) != 0u;
    return std::array<std::uint32_t, 3>{hot.requirements, water ? win.master[index]->materialIndex : ~0u,
                                        hot.set & BlockValues};
}

// With GPU-written commands: whether a recorded instance may draw
// (a run of its draws may).
inline bool Renderer::ResidentCandidate(ResidentWindowRun &win, std::size_t index) {
    if (win.kept[index] != 2u || win.resident.firstDraw[index] == ~0u) return false;
    const auto &entry = win.resident.ranges[index / ResidentRangeInstances];
    const auto &recording = entry.window->Recording(0u);
    for (std::uint32_t at = 0u; at < win.resident.drawCount[index]; ++at) {
        if (entry.mayDraw[recording.draws[win.resident.firstDraw[index] + at].run] != 0u) return true;
    }
    return false;
}

// Packets that no longer fit the frame (their values cannot be made
// now) are captured again, and their ranges record again, this frame.
inline void Renderer::MarkResidentUnfit(ResidentWindowRun &win, std::size_t index) {
    WorldPacket &packet = (*win.packets)[ResidentPacketScene(win, index)];
    if (packet.stale) return;
    packet.stale = true;
    CountResidentPacketChange(packet);
    win.unfit.store(true, std::memory_order_relaxed);
}

// A block key whose values cannot be made: its instances.
inline void Renderer::MarkResidentKeyUnfit(ResidentWindowRun &win, std::size_t key) {
    bool any = false;
    for (std::size_t index = 0u; index < win.master.size(); ++index) {
        if (win.resident.firstDraw[index] == ~0u || win.resident.gpuValues[index] == 0u ||
            ResidentSpanKey(win, index) != win.resident.spanKeys[key]) continue;
        MarkResidentUnfit(win, index);
        any = true;
    }
    // (None: no instance has the key any longer.)
    if (!any) win.resident.spanKeyInstance[key] = ~0u;
}

inline bool Renderer::ResidentRecordable(ResidentWindowRun &win, const WorldPacket &packet) {
    if (!packet.valid || packet.draws.empty() || packet.draws.front().generation != win.generation) return false;
    for (const auto &draw : packet.draws) {
        if (!vk::DrawState::ResidentBatchable(draw)) return false;
    }
    return true;
}

// Instances whose capture at a level they draw at drew nothing draw
// nothing (a capture of an instance left out for its level says
// nothing of other levels).
inline bool Renderer::ResidentDrawsNothing(ResidentWindowRun &win, std::size_t index) {
    const WorldPacket &packet = (*win.packets)[ResidentPacketScene(win, index)];
    return !packet.valid && packet.drewNothingEligible;
}

// Instances to capture (at any level) before their range records:
// not captured yet, captured for other resources or no longer
// fitting the frame.
inline bool Renderer::ResidentToCapture(ResidentWindowRun &win, std::size_t index) {
    const WorldPacket &packet = (*win.packets)[ResidentPacketScene(win, index)];
    return win.resident.repeated[index] == 0u && !DrawNeedsFrameThread(win.context, *win.master[index]) &&
            win.context.visibility.DrawEligibleAnyLevel(*win.master[index]) &&
            (packet.captures == 0u || packet.stale ||
             (packet.valid && packet.draws.front().generation != win.generation) ||
             (!packet.valid && packet.drewNothing && !ResidentDrawsNothing(win, index)));
}

// Whether a range's recording covers what it draws now.
// (With the GPU's tests the instances that may draw are the same
// every frame: then a range's answer holds until a packet is
// captured again or the window records.)
inline bool Renderer::ResidentRangeCovered(ResidentWindowRun &win, std::size_t range) {
    auto &entry = win.resident.ranges[range];
    if (!entry.window || !entry.window->Valid()) return false;
    if (win.gpuTests && entry.coveredCaptures == win.capturesNow && entry.coveredBuild == entry.window->Build()) {
        return entry.coveredResult;
    }
    entry.coveredCaptures = win.capturesNow;
    entry.coveredBuild = entry.window->Build();
    entry.coveredResult = false;
    const std::size_t first = range * ResidentRangeInstances;
    const std::size_t last = std::min(win.master.size(), first + ResidentRangeInstances);
    const auto instanceCovered = [&](std::size_t index) {
        const std::size_t scene = ResidentPacketScene(win, index);
        const WorldPacket &packet = (*win.packets)[scene];
        if (win.resident.firstDraw[index] != ~0u) {
            return packet.valid && !packet.stale && packet.captures == win.resident.captures[index];
        }
        return win.resident.boundaryOf[index] != ~0u || ResidentDrawsNothing(win, index);
    };
    // With the CPU's tests the kept instances change every frame, but
    // are among those that may ever draw: when the recording covers all
    // of them it covers the frame's (checked again only after captures
    // or a new recording).
    if (!win.gpuTests && win.resident.mayEver.size() == win.master.size()) {
        if (entry.everCapturesKey != win.capturesNow || entry.everBuild != entry.window->Build()) {
            entry.everCapturesKey = win.capturesNow;
            entry.everBuild = entry.window->Build();
            entry.everCovered = true;
            for (std::size_t index = first; index < last && entry.everCovered; ++index) {
                if (win.resident.mayEver[index] == 2u && !instanceCovered(index)) entry.everCovered = false;
            }
        }
        if (entry.everCovered) {
            entry.coveredResult = true;
            return true;
        }
    }
    for (std::size_t index = first; index < last; ++index) {
        if (win.kept[index] != 2u) continue;
        const std::size_t scene = ResidentPacketScene(win, index);
        const WorldPacket &packet = (*win.packets)[scene];
        if (win.resident.firstDraw[index] != ~0u) {
            if (!packet.valid || packet.stale || packet.captures != win.resident.captures[index]) return false;
        } else if (win.resident.boundaryOf[index] == ~0u && !ResidentDrawsNothing(win, index)) {
            return false;
        }
    }
    entry.coveredResult = true;
    return true;
}

// Records a range: every instance of it with a packet, in order;
// those drawn now without one are drawn by the frame thread between
// the recording's parts.
// (Several ranges record at once, each on one thread: the window was
// cleared before, on the frame thread; a failed recording is cleared
// after.)
bool Renderer::RecordResidentRange(ResidentWindowRun &win, std::size_t range) {
    auto &entry = win.resident.ranges[range];
    entry.boundaries.clear();
    entry.boundaryMaster.clear();
    const std::size_t first = range * ResidentRangeInstances;
    const std::size_t last = std::min(win.master.size(), first + ResidentRangeInstances);
    for (std::size_t index = first; index < last; ++index) {
        const std::size_t scene = ResidentPacketScene(win, index);
        win.resident.firstDraw[index] = ~0u;
        win.resident.boundaryOf[index] = ~0u;
        const WorldPacket &packet = (*win.packets)[scene];
        // Those that cannot be recorded but may draw (uncacheable,
        // drawn by the frame thread, not batchable) are drawn by their
        // code where they are, in any frame that draws them. Those
        // whose capture drew nothing draw nothing.
        // (Instances that draw at no level of detail are not.)
        if (!win.context.visibility.DrawEligibleAnyLevel(*win.master[index])) continue;
        // (Animated sub-visuals draw at the frame of the time: their
        // vertex offsets follow it, so they are drawn by their code.)
        // (Recorded only where the GPU writes the commands and values.)
        const bool animated = packet.valid && (packet.hot.set & WorldDynamicValues::SubVisual) != 0u &&
                win.resident.subVisualBoundary[index] != 0u;
        if (win.resident.repeated[index] != 0u || DrawNeedsFrameThread(win.context, *win.master[index]) || animated ||
            (packet.captures != 0u && !ResidentRecordable(win, packet) && !ResidentDrawsNothing(win, index))) {
            // FOREVERVIEWER_RESIDENT_BY_CODE: why each is.
            static const bool explain = std::getenv("FOREVERVIEWER_RESIDENT_BY_CODE") != nullptr;
            if (explain) {
                std::fprintf(stderr, "resident by code: window of %zu, material %u:%s%s%s%s\n", win.master.size(),
                             win.master[index]->materialIndex, win.resident.repeated[index] != 0u ? " repeated" : "",
                             DrawNeedsFrameThread(win.context, *win.master[index]) ? " frame-thread" : "", animated ? " animated" : "",
                             packet.captures != 0u && !ResidentRecordable(win, packet) ? (packet.valid ? " unbatchable" : " uncacheable") : "");
            }
            win.resident.boundaryOf[index] = static_cast<std::uint32_t>(entry.boundaries.size());
            entry.boundaries.push_back(scene);
            entry.boundaryMaster.push_back(static_cast<std::uint32_t>(index));
        }
    }
    // Without GPU-written commands nothing reads the table below: the
    // arenas shrink to the recording (FOREVERVIEWER_RESIDENT_FIT=0 keeps
    // them whole).
    static const bool fitArenas = [] {
        const char *value = std::getenv("FOREVERVIEWER_RESIDENT_FIT");
        return value == nullptr || std::string(value) != "0";
    }();
    const bool fit = fitArenas && !win.commands;
    // Slot 0 records; the others take a copy (ResidentWindow::End).
    for (std::uint32_t slot = 0u; slot < 1u; ++slot) {
        if (entry.arenaBytes == 0u) entry.arenaBytes = ResidentArenaBytes;
        vk::DrawState &state = entry.window->Begin(slot, win.main, entry.arenaBytes, fit);
        BindStreams(state, true);
        std::uint32_t draws = 0u;
        for (std::size_t index = first; index < last; ++index) {
            const std::size_t scene = ResidentPacketScene(win, index);
            if (win.resident.boundaryOf[index] != ~0u) {
                // Drawn between this part and the next.
                entry.window->Split(slot);
                BindStreams(state, true);
                continue;
            }
            const WorldPacket &packet = (*win.packets)[scene];
            if (!ResidentRecordable(win, packet)) continue;
            WorldDynamicValues values;
            if (!EvaluateInstanceDynamics(win.context, packet, values)) {
                // (Captured again, then the range records again.)
                MarkResidentUnfit(win, index);
                BindStreams(state, false);
                entry.window->End(fit);
                return false;
            }
            std::uint32_t real = 0u;
            for (const auto &captureDraw : packet.draws) {
                if (captureDraw.end) {
                    state.ReplayEnd(captureDraw);
                    continue;
                }
                state.Replay(captureDraw, [&](vk::DrawState &into) { ApplyInstanceDynamics(into, values); });
                ++real;
            }
            if (slot == 0u) {
                win.resident.firstDraw[index] = draws;
                win.resident.drawCount[index] = static_cast<std::uint8_t>(std::min(real, 255u));
                win.resident.captures[index] = packet.captures;
            }
            draws += real;
        }
        BindStreams(state, false);
    }
    const bool recorded = entry.window->End(fit);
    entry.linked = win.linked;
    if (!recorded) {
        for (std::size_t index = first; index < last; ++index) win.resident.firstDraw[index] = ~0u;
        if (entry.window->Full()) entry.arenaBytes *= 2u;
        return false;
    }
    {
        // For GPU-written commands: the draw table, each run's
        // first draw and its instances' bounds.
        const auto &recording = entry.window->Recording(0u);
        const std::size_t runCount = recording.runs.size();
        entry.runFirst.assign(runCount, 0u);
        entry.runBounds.assign(runCount, {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                                          std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest(),
                                          std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()});
        entry.runAlways.assign(runCount, 0u);
        for (std::size_t draw = recording.draws.size(); draw-- > 0u;) entry.runFirst[recording.draws[draw].run] = static_cast<std::uint32_t>(draw);
        constexpr std::uint32_t DrawWords = vk::ResidentCommands::DrawWords;
        // The model-view chains the GPU composes (after the draws: per
        // instance, its poses, first composed onto the camera's): an
        // instance's own pose, or a high-mip leaf's parent and locals.
        const auto chainOf = [&](std::size_t index, std::vector<NativeVisualTransform::Pose> &chain) {
            chain.clear();
            const auto &instanceRef = *win.master[index];
            const InstanceReplayInputs &hot = (*win.packets)[ResidentPacketScene(win, index)].hot;
            if (!win.frame.residentGpuPoses || hot.visualCoordinates != 1 || hot.preparedSprite ||
                hot.packedLowQualitySprite || instanceRef.dynamicCloud) {
                return false;
            }
            // (As evaluateInstanceDynamics: in the main scene pass and the
            // water captures, a leaf's pose replaces its own.)
            const bool nativeScenePass = win.context.pass.mainSceneColor || win.context.pass.water.viewProjection != nullptr;
            if (nativeScenePass && instanceRef.staticVisionCorpus && instanceRef.highMipVisualPose &&
                instanceRef.renderLayer == sandbox::PhysicsSandboxRenderLayer::World) {
                const auto &pose = *instanceRef.highMipVisualPose;
                chain.push_back(NativeVisualWorldPose(ToMatrix(pose.parentTransform)));
                for (const auto &local : pose.localTransforms) chain.push_back(NativeVisualWorldPose(ToMatrix(local)));
            } else {
                chain.push_back(NativeVisualWorldPose(hot.model));
            }
            return chain.size() <= 0xffffffu / 12u;
        };
        // Then (after the chains) the eye poses of the instances
        // with specular or terrain uv values the GPU may write (see
        // eyePosesOf).
        // Then the bits of the words each block's draws wrote (see
        // ResidentCommands' blocks).
        std::size_t chainWords = 0u, eyeWords = 0u, writtenWords = 0u;
        {
            std::vector<NativeVisualTransform::Pose> chain;
            for (std::size_t index = first; index < last; ++index) {
                if (win.resident.firstDraw[index] == ~0u) continue;
                if (chainOf(index, chain)) chainWords += chain.size() * 12u;
                eyeWords += ResidentEyePoseWords(win, index);
            }
            entry.spanWritten.assign(recording.spans.size(), 0u);
            for (std::size_t span = 0u; span < recording.spans.size(); ++span) {
                entry.spanWritten[span] = static_cast<std::uint32_t>(writtenWords);
                writtenWords += (recording.spans[span].bytes / 4u + 31u) / 32u;
            }
        }
        const std::size_t drawBytes = std::max<std::size_t>(recording.draws.size(), 1u) * DrawWords * 4u;
        const VkDeviceSize tableBytes = drawBytes + (chainWords + eyeWords + writtenWords) * 4u;
        std::vector<std::uint32_t> scratch;
        if (fit) scratch.resize(static_cast<std::size_t>(tableBytes / 4u) + 1u);
        const vk::RingSpan table = fit ? vk::RingSpan{VK_NULL_HANDLE, 0u, reinterpret_cast<std::byte *>(scratch.data())}
                                       : entry.window->Table(tableBytes);
        if (table.data == nullptr) {
            // No room: recorded again with a larger arena.
            for (std::size_t index = first; index < last; ++index) win.resident.firstDraw[index] = ~0u;
            entry.arenaBytes *= 2u;
            return false;
        }
        {
            auto *words = reinterpret_cast<std::uint32_t *>(table.data);
            std::memset(words, 0, recording.draws.size() * DrawWords * 4u);
            // The instances whose values the GPU may write: visual
            // coordinates 2 (pose of the camera), values it knows,
            // every value of theirs in their draws' records but
            // those of their constant blocks, which every such
            // instance of a block must give alike (same
            // requirements and material).
            std::vector<std::array<std::uint32_t, 3>> spanOwner(recording.spans.size(), {~0u, ~0u, ~0u});
            std::vector<std::uint32_t> spanOwnerInstance(recording.spans.size(), ~0u);
            const auto inRecord = [&](const vk::Program &program, const vk::Constant &slot, std::uint32_t bytes) {
                if (!slot.Valid()) return ~0u;
                for (const vk::RecordCopy &copy : program.RecordCopies()) {
                    if (slot.offset >= copy.from && slot.offset + bytes <= copy.from + copy.size) {
                        return copy.to + (slot.offset - copy.from);
                    }
                }
                return ~0u;
            };
            std::vector<NativeVisualTransform::Pose> chain;
            std::size_t chainAt = 0u, chainNext = 0u, eyeAt = 0u;
            bool subVisualFailed = false;
            const VkDeviceAddress chainAddress = win.commands
                    ? win.commands->Address(entry.window->Buffer(0u), table.offset) + drawBytes : 0u;
            for (std::size_t index = first; index < last; ++index) {
                if (win.resident.firstDraw[index] == ~0u) continue;
                chainAt = chainNext;
                const std::size_t scene = ResidentPacketScene(win, index);
                const bool hasBox = win.boxed(*win.master[index]);
                const WorldPacket &packet = (*win.packets)[scene];
                const InstanceReplayInputs &hot = packet.hot;
                // Visual coordinates 1: the model's own pose, composed
                // on the GPU (not clouds, not the high-mip poses,
                // binary32-exact).
                const bool ownPose = chainOf(index, chain);
                bool gpu = packet.inputs && (hot.visualCoordinates == 2 || ownPose) &&
                        !hot.preparedSprite && (hot.set & ~(win.gpuRecordValues | BlockValues)) == 0u &&
                        (!(hot.set & V::CloudUvRows) || materials_.cloudUvCaches.size() > win.master[index]->materialIndex);
                for (std::uint32_t at = 0u; gpu && at < win.resident.drawCount[index]; ++at) {
                    const auto &recorded = recording.draws[win.resident.firstDraw[index] + at];
                    const auto &span = recording.spans[recording.runs[recorded.run].span];
                    const vk::Program *records = span.program->Resident();
                    if (records == nullptr) {
                        gpu = false;
                        break;
                    }
                    const auto need = [&](std::uint32_t bit, const vk::Constant &slot, std::uint32_t bytes) {
                        if ((hot.set & bit) != 0u && inRecord(*records, slot, bytes) == ~0u) gpu = false;
                    };
                    need(V::VisualProjection, worldProgram_.visualProjectionSlot, 64u);
                    need(V::FogPlane, worldProgram_.nativeFogPlaneSlot, 16u);
                    need(V::CloudUvRows, worldProgram_.cloudUvRowsSlot, 16u);
                    need(V::MaterialAnimation, worldProgram_.materialAnimationSlot, 8u);
                    need(V::CloudPhase, worldProgram_.cloudPhaseSlot, 4u);
                    need(V::SlotEye, worldProgram_.vdepEyeVisualSlot, 12u);
                    need(V::VDepTreeMipMaxZ, worldProgram_.vdepTreeMipMaxZSlot, 4u);
                    need(V::SubVisual, worldProgram_.subVisualWeightSlot, 4u);
                    need(V::Specular, worldProgram_.specularEyeVisualSlot, 12u);
                    need(V::Specular, worldProgram_.specularLightDirectionVisualSlot, 12u);
                    need(V::Specular, worldProgram_.specularVisualToLightSlot, 44u);
                    need(V::TerrainUvRows, worldProgram_.terrainUvRowsSlot, 7u * worldProgram_.terrainUvRowsSlot.arrayStride + 16u);
                    const std::uint32_t spanIndex = recording.runs[recorded.run].span;
                    auto &owner = spanOwner[spanIndex];
                    const std::array<std::uint32_t, 3> mine = ResidentSpanKey(win, index);
                    if (spanOwnerInstance[spanIndex] == ~0u) {
                        owner = mine;
                        spanOwnerInstance[spanIndex] = static_cast<std::uint32_t>(index);
                    } else if (owner != mine) {
                        gpu = false;
                    }
                }
                win.resident.gpuValues[index] = gpu ? 1u : 0u;
                // (An animated sub-visual the GPU cannot write: drawn by its
                // code, once the range records again.)
                if (!gpu && packet.inputs && (hot.set & V::SubVisual) != 0u) {
                    win.resident.subVisualBoundary[index] = 1u;
                    subVisualFailed = true;
                }
                std::uint32_t subVisualKey = 0u;
                std::uint32_t keys[5] = {0u, 0u, 0u, 0u, 0u};
                if (gpu) {
                    const InstanceDynamics &in = *packet.inputs;
                    std::lock_guard<std::mutex> lock(win.resident.keysMutex);
                    const auto intern = [](auto &list, const auto &value) {
                        const auto found = std::find(list.begin(), list.end(), value);
                        if (found != list.end()) return static_cast<std::uint32_t>(found - list.begin());
                        list.push_back(value);
                        return static_cast<std::uint32_t>(list.size() - 1u);
                    };
                    keys[0] = intern(win.resident.requirementKeys, hot.requirements);
                    keys[1] = intern(win.resident.animationKeys, std::pair<float, int>{hot.signPeriod, hot.materialMode == 59 ? 1 : 0});
                    keys[2] = intern(win.resident.farKeys, win.master[index]->lodFarDistance);
                    keys[3] = in.coastRoadCloudPhase ? 1u : 0u;
                    if ((hot.set & V::CloudUvRows) != 0u) keys[4] = intern(win.resident.cloudUvKeys, win.master[index]->materialIndex);
                    if ((hot.set & V::SubVisual) != 0u) {
                        const auto &sub = in.subVisual;
                        subVisualKey = intern(win.resident.subVisualKeys,
                                              std::array<float, 4>{sub.initialPhase, sub.period,
                                                                   static_cast<float>(sub.frames),
                                                                   static_cast<float>(sub.vertices)});
                    }
                    win.resident.valueKeys[index] = {keys[0], keys[1], keys[2], keys[3]};
                }
                if (gpu && ownPose) {
                    std::memcpy(words + recording.draws.size() * DrawWords + chainAt, chain.data(), chain.size() * 48u);
                    chainNext = chainAt + chain.size() * 12u;
                }
                const std::size_t eyes = ResidentEyePoseWords(win, index);
                const std::size_t eyeFirst = eyeAt;
                if (eyes != 0u) {
                    WriteResidentEyePoses(win, index, words + recording.draws.size() * DrawWords + chainWords + eyeAt);
                    eyeAt += eyes;
                }
                for (std::uint32_t at = 0u; at < win.resident.drawCount[index]; ++at) {
                    const std::uint32_t draw = win.resident.firstDraw[index] + at;
                    const auto &recorded = recording.draws[draw];
                    std::uint32_t *out = words + draw * DrawWords;
                    out[0] = static_cast<std::uint32_t>(index);
                    out[1] = recorded.count;
                    out[2] = recorded.first;
                    std::memcpy(&out[3], &recorded.vertexOffset, 4u);
                    if (gpu) {
                        const InstanceDynamics &in = *packet.inputs;
                        out[4] = ownPose ? 3u | static_cast<std::uint32_t>(chain.size() << 8u) : 1u;
                        if (ownPose) {
                            const VkDeviceAddress address = chainAddress + 4u * chainAt;
                            out[10] = static_cast<std::uint32_t>(address);
                            out[11] = static_cast<std::uint32_t>(address >> 32u);
                        }
                        if (eyes != 0u) {
                            const VkDeviceAddress address = chainAddress + 4u * (chainWords + eyeFirst);
                            out[40] = static_cast<std::uint32_t>(address);
                            out[41] = static_cast<std::uint32_t>(address >> 32u);
                        }
                        out[5] = keys[0];
                        out[6] = keys[1];
                        out[7] = keys[2];
                        out[8] = keys[3];
                        out[9] = keys[4];
                        std::memcpy(&out[12], glm::value_ptr(in.inverseModel), 64u);
                        std::memcpy(&out[28], in.cloudWorld.data(), 48u);
                        out[52] = hot.set;
                        if ((hot.set & V::SubVisual) != 0u) {
                            // Its vertex offset at frame 0 (the
                            // recording's is the capture's frame).
                            const auto &sub = in.subVisual;
                            out[4] |= 16u;
                            out[53] = subVisualKey;
                            const std::int32_t frameZero = recorded.vertexOffset -
                                    static_cast<std::int32_t>(sub.capturedFrame * sub.vertices);
                            std::memcpy(&out[54], &frameZero, 4u);
                        }
                    }
                    auto &bounds = entry.runBounds[recorded.run];
                    if (!hasBox) {
                        entry.runAlways[recorded.run] = 1u;
                        continue;
                    }
                    const InstanceFrustumBox &box = instanceFrustumBoxes_[scene];
                    for (unsigned axis = 0u; axis < 3u; ++axis) {
                        bounds[axis] = std::min(bounds[axis], box.center[axis] - box.half[axis]);
                        bounds[3u + axis] = std::max(bounds[3u + axis], box.center[axis] + box.half[axis]);
                    }
                }
            }
            // The blocks' keys.
            entry.spanKey.assign(recording.spans.size(), ~0u);
            {
                std::lock_guard<std::mutex> lock(win.resident.keysMutex);
                for (std::size_t span = 0u; span < recording.spans.size(); ++span) {
                    if (spanOwnerInstance[span] == ~0u) continue;
                    const auto found = std::find(win.resident.spanKeys.begin(), win.resident.spanKeys.end(), spanOwner[span]);
                    if (found != win.resident.spanKeys.end()) {
                        // (An instance of the key recorded now gives its values.)
                        entry.spanKey[span] = static_cast<std::uint32_t>(found - win.resident.spanKeys.begin());
                        win.resident.spanKeyInstance[entry.spanKey[span]] = spanOwnerInstance[span];
                        continue;
                    }
                    win.resident.spanKeys.push_back(spanOwner[span]);
                    win.resident.spanKeyInstance.push_back(spanOwnerInstance[span]);
                    entry.spanKey[span] = static_cast<std::uint32_t>(win.resident.spanKeys.size() - 1u);
                }
            }
            {
                std::uint32_t *bits = words + recording.draws.size() * DrawWords + chainWords + eyeWords;
                std::memset(bits, 0, writtenWords * 4u);
                for (std::size_t span = 0u; span < recording.spans.size(); ++span) {
                    const auto &written = recording.spans[span].written;
                    const std::uint32_t spanWords = recording.spans[span].bytes / 4u;
                    for (std::uint32_t word = 0u; word < spanWords; ++word) {
                        if (word / 64u < written.size() && (written[word / 64u] >> (word % 64u) & 1u) != 0u) {
                            bits[entry.spanWritten[span] + word / 32u] |= 1u << (word % 32u);
                        }
                    }
                }
            }
            entry.window->Flush(0u);
            entry.drawTable = win.commands
                    ? win.commands->Address(entry.window->Buffer(0u), table.offset) : 0u;
            entry.writtenTable = win.commands
                    ? chainAddress + 4u * (chainWords + eyeWords) : 0u;
            if (subVisualFailed) return false;
        }
    }
    return true;
}

// (Each value's words marked written, for device arenas.)
inline void Renderer::WriteResidentSpanValues(const vk::ResidentWindow &window, std::uint32_t slot, const vk::ResidentRecording::Span &span, const ResidentSpanValues &values) {
    vk::RecordWriter block(window.Data(slot) + span.offset, span.bytes);
    const auto touch = [&](const vk::Constant &field, std::uint32_t bytes) {
        if (!field.Valid() || field.offset >= span.bytes) return;
        window.Touch(slot, span.offset + field.offset, std::min<std::uint32_t>(bytes, span.bytes - field.offset));
    };
    const auto rows = [](const vk::Constant &field, std::uint32_t count) {
        return (count - 1u) * std::max(field.arrayStride, 16u) + 16u;
    };
    using V = WorldDynamicValues;
    if ((values.set & V::CameraPosition) != 0u) {
        block.SetFloats(worldProgram_.cameraPositionSlot, values.cameraPosition.data(), 3u, 1);
        touch(worldProgram_.cameraPositionSlot, 12u);
    }
    if ((values.set & V::WaterReflectionProjection) != 0u) {
        block.SetFloats(worldProgram_.waterReflectionProjectionSlot, values.waterReflection.data(), 4u, 3);
        touch(worldProgram_.waterReflectionProjectionSlot, rows(worldProgram_.waterReflectionProjectionSlot, 3u));
    }
    if ((values.set & V::WaterRefractionProjection) != 0u) {
        block.SetFloats(worldProgram_.waterRefractionProjectionSlot, values.waterRefraction.data(), 4u, 3);
        touch(worldProgram_.waterRefractionProjectionSlot, rows(worldProgram_.waterRefractionProjectionSlot, 3u));
    }
    if ((values.set & V::ViewProjection) != 0u) {
        block.SetMatrix4(worldProgram_.viewProjectionSlot, values.viewProjection.data(), 1, false);
        touch(worldProgram_.viewProjectionSlot, 3u * std::max(worldProgram_.viewProjectionSlot.matrixStride, 16u) + 16u);
    }
    if ((values.set & V::TunnelEye) != 0u) {
        block.SetFloats(worldProgram_.tunnelEyeVisualSlot, values.tunnelEye.data(), 3u, 1);
        touch(worldProgram_.tunnelEyeVisualSlot, 12u);
    }
    if ((values.set & V::VDepViewProjection) != 0u) {
        block.SetMatrix4(worldProgram_.vdepViewProjectionSlot, values.vdepViewProjection.data(), 1, false);
        touch(worldProgram_.vdepViewProjectionSlot, 3u * std::max(worldProgram_.vdepViewProjectionSlot.matrixStride, 16u) + 16u);
    }
}

inline void Renderer::ResidentSpanValuesOf(const WorldDynamicValues &values, ResidentSpanValues &out) {
    using V = WorldDynamicValues;
    out = {};
    out.set = values.set & (V::CameraPosition | V::WaterReflectionProjection | V::WaterRefractionProjection |
                            V::ViewProjection | V::TunnelEye | V::VDepViewProjection);
    if ((out.set & V::CameraPosition) != 0u) out.cameraPosition = values.cameraPosition;
    if ((out.set & V::WaterReflectionProjection) != 0u) out.waterReflection = values.waterReflectionProjection;
    if ((out.set & V::WaterRefractionProjection) != 0u) out.waterRefraction = values.waterRefractionProjection;
    if ((out.set & V::ViewProjection) != 0u) out.viewProjection = values.viewProjection;
    if ((out.set & V::TunnelEye) != 0u) out.tunnelEye = values.tunnelEye;
    if ((out.set & V::VDepViewProjection) != 0u) out.vdepViewProjection = values.vdepViewProjection;
}

// An instance's per-frame values as the CPU writes them (records of
// the instances it poses; constant blocks of those whose blocks no
// key wrote this frame).
inline void Renderer::ResidentInstanceDynamics(ResidentWindowRun &win, std::size_t index, WorldDynamicValues &values) {
    if (win.kept[index] != 2u || win.resident.fromRecording[index / ResidentRangeInstances] == 0u) return;
    if (win.gpuCommands && !ResidentCandidate(win, index)) return;
    const std::size_t scene = ResidentPacketScene(win, index);
    if (win.resident.firstDraw[index] == ~0u) return;
    // (With the GPU's tests, the CPU's own instances pass them here
    // first, as the GPU will.)
    if (win.gpuTests && win.resident.gpuValues[index] == 0u &&
        !(win.visibleButBox(*win.master[index]) && win.context.visibility.DrawEligible(*win.master[index]))) {
        return;
    }
    const bool posedByGpu = win.gpuCommands && win.resident.gpuValues[index] != 0u;
    if (posedByGpu) {
        // The GPU writes its records; the CPU only its blocks'
        // values, once a frame per block.
        auto &entry = win.resident.ranges[index / ResidentRangeInstances];
        const auto &recording = entry.window->Recording(0u);
        bool blocksDone = entry.spanFrame.size() == recording.spans.size();
        for (std::uint32_t at = 0u; blocksDone && at < win.resident.drawCount[index]; ++at) {
            const auto &recorded = recording.draws[win.resident.firstDraw[index] + at];
            blocksDone = entry.spanFrame[recording.runs[recorded.run].span] == win.frameNumber;
        }
        if (blocksDone) return;
    }
    const WorldPacket &packet = (*win.packets)[scene];
    if (!EvaluateInstanceDynamics(win.context, packet, values)) {
        MarkResidentUnfit(win, index);
        return;
    }
    vk::ResidentWindow &window = *win.resident.ranges[index / ResidentRangeInstances].window;
    const std::uint32_t slot = window.Slot();
    std::byte *const data = window.Data(slot);
    const auto &recording = window.Recording(slot);
    std::uint32_t draw = win.resident.firstDraw[index];
    for (const auto &captureDraw : packet.draws) {
        if (captureDraw.end) continue;
        const auto &recorded = recording.draws[draw++];
        const auto &run = recording.runs[recorded.run];
        const std::size_t recordAt = run.records + static_cast<std::size_t>(recorded.index) * run.recordBytes;
        vk::RecordWriter writer(captureDraw.state->program->Resident()->RecordCopies(), data + recordAt);
        if ((values.set & V::GameRegisters) != 0u)
            ApplyGameDynamics(writer, values, *packet.inputs->game, draw - 1u - win.resident.firstDraw[index]);
        else
            ApplyInstanceDynamics(writer, values);
        window.Touch(slot, recordAt, run.recordBytes);
        // The values the same for a run's instances, in its
        // constant block: written by the first instance drawn
        // this frame; the others must have the same, else the
        // range records again (its runs break where they differ).
        ResidentSpanValues spanValues;
        ResidentSpanValuesOf(values, spanValues);
        auto &entry = win.resident.ranges[index / ResidentRangeInstances];
        if (entry.spanFrame.size() != recording.spans.size()) {
            entry.spanFrame.assign(recording.spans.size(), ~std::uint64_t(0));
            entry.spanValues.resize(recording.spans.size());
        }
        if (entry.spanFrame[run.span] == win.frameNumber) {
            if (std::memcmp(&entry.spanValues[run.span], &spanValues, sizeof spanValues) != 0) {
                entry.spanMismatch = true;
            }
            continue;
        }
        entry.spanFrame[run.span] = win.frameNumber;
        entry.spanValues[run.span] = spanValues;
        WriteResidentSpanValues(window, slot, recording.spans[run.span], spanValues);
    }
}

// With GPU-written commands: the instance whose state is left before
// range `end` (the last recorded one drawn before it; null when the
// frame thread drew after it, or none drew), found backwards (an
// instance's exact visibility is known once tested).
inline const sandbox::PhysicsSandboxRenderInstance * Renderer::ResidentLastBefore(ResidentWindowRun &win, std::size_t end) {
    for (std::size_t range = end; range-- > 0u;) {
        const std::size_t first = range * ResidentRangeInstances;
        const std::size_t last = std::min(win.master.size(), first + ResidentRangeInstances);
        if (win.resident.fromRecording[range] == 0u) continue;
        for (std::size_t index = last; index-- > first;) {
            if (ResidentExactKept(win, index) != 2u) continue;
            if (win.resident.boundaryOf[index] != ~0u) return nullptr;
            if (win.resident.firstDraw[index] != ~0u) return win.master[index];
        }
    }
    return nullptr;
}

inline void Renderer::DrawResidentOrdered(ResidentWindowRun &win, vk::Recorder &segment, std::uint32_t index) {
    const vk::ResidentWindow &window = *win.resident.ranges[index / ResidentRangeInstances].window;
    const std::uint32_t slot = window.Slot();
    const auto &recording = window.Recording(slot);
    const std::uint32_t firstDraw = win.resident.firstDraw[index];
    std::uint32_t lastRun = ~0u;
    for (std::uint32_t at = 0u; at < win.resident.drawCount[index]; ++at) {
        const std::uint32_t run = recording.draws[firstDraw + at].run;
        if (run != lastRun) window.DrawRun(segment, slot, run, win.residentCounted);
        lastRun = run;
    }
}

// The window's start: its packets, commands and flags, and the visible and
// eligible instances tested (on the CPU, or their bits for the GPU's tests).
void Renderer::StartResidentWindow(ResidentWindowRun &win) {
    win.residentCounted = residentCountSet >= 0 ? residentCountSet == 1
            : gpu_->GetDevice().Capabilities().residentCountedDraws;
    win.dt0 = std::chrono::steady_clock::now();
    win.packets = WindowPackets(win.context, win.main, &win.resident);
    // (Reserved here when it was not before the pass: the pass ends.)
    if (win.commands != nullptr && !win.commands->Reserved()) win.commands->Reserve();
    if (win.commands != nullptr) win.commands->Refresh();
    win.gpuCommands = win.commands != nullptr;
    // The window's recordings and tables in the GPU's memory alone
    // (Arena): what the CPU writes later is uploaded before the
    // commands (see uploadWindow). Mapped where its verification
    // reads them back.
    win.deviceArenas = win.gpuCommands && residentVerify == 0;
    // The main pass's tests (else only drawability at the window's level
    // of detail, and boxes).
    win.mainTests = win.planeVisibility != nullptr;
    win.kept.assign(win.master.size(), 0u);
    if (win.gpuCommands) {
        win.resident.bits.assign((win.master.size() + 31u) / 32u, 0u);
        win.resident.exact.assign(win.master.size(), 0u);
    }
    // (With the GPU's tests: the instances that may draw at all, and the
    // bits of those the CPU tests.)
    if (win.resident.hotVersion != instanceTable_.Version()) {
        // (Its tests' tables are made of the instances' hot facts.)
        win.resident.hotVersion = instanceTable_.Version();
        if (win.resident.tests) {
            auto held = std::shared_ptr<vk::Arena>(std::move(win.resident.tests));
            gpu_->Vulkan().Retire([held] {});
        }
        if (win.resident.boxes) {
            auto held = std::shared_ptr<vk::Arena>(std::move(win.resident.boxes));
            gpu_->Vulkan().Retire([held] {});
        }
        win.resident.mayEver.clear();
    }
    // (Branches not tested by the CPU: the GPU's items must test them.)
    win.gpuTests = win.gpuCommands && win.testsOnGpu && win.resident.mayEver.size() == win.master.size() &&
            (!win.mainTests || win.branchRejected != nullptr || win.resident.items != 0u);
    if (win.gpuTests) {
        win.kept = win.resident.mayEver;
        for (const std::uint32_t index : win.resident.cpuTested) {
            const auto &instance = *win.master[index];
            if (win.visibleButBox(instance) && win.context.visibility.DrawEligible(instance)) win.resident.bits[index / 32u] |= 1u << (index % 32u);
        }
    } else {
        win.context.scheduler.Chunks(win.master.size(), VisibleChunk, [&](std::size_t, std::size_t first, std::size_t last) {
            for (std::size_t index = first; index < last; ++index) {
                const auto &instance = *win.master[index];
                if (win.gpuCommands) {
                    if (win.visibleButBox(instance) && win.context.visibility.DrawEligible(instance)) {
                        win.kept[index] = 2u;
                        win.resident.bits[index / 32u] |= 1u << (index % 32u);
                    }
                    continue;
                }
                if (!win.visible(instance)) continue;
                win.kept[index] = win.context.visibility.DrawEligible(instance) ? 2u : 1u;
            }
        });
    }
    win.dt1 = std::chrono::steady_clock::now();
}

// Recordings invalidated by what they depend on (packets, master list,
// resources, pipelines, target): the window's ranges start again.
void Renderer::ResetResidentRecordings(ResidentWindowRun &win) {
    win.generation = gpu_->ResourceGeneration();
    // Pipelines destroyed invalidate recordings; pipelines replaced by
    // their optimized links are swapped into them (Relink).
    const std::uint64_t pipelines = gpu_->Vulkan().GetPipelines().Destroyed();
    win.linked = gpu_->Vulkan().GetPipelines().Generation();
    // (The pass's target: the one EnsurePass begins it with.)
    const vk::PassTarget &target = gpu_->CurrentTarget();
    // What every recording depends on.
    if (win.resident.packets != win.packets || win.resident.masterVersion != win.masterVersion ||
        win.resident.generation != win.generation || win.resident.pipelines != pipelines || win.resident.width != target.width ||
        win.resident.height != target.height || win.resident.firstDraw.size() != win.master.size()) {
        if (residentStats) {
            std::fprintf(stderr, "resident: reset: packets %d master %d generation %d pipelines %d size %d\n",
                         win.resident.packets != win.packets, win.resident.masterVersion != win.masterVersion,
                         win.resident.generation != win.generation, win.resident.pipelines != pipelines,
                         win.resident.width != target.width || win.resident.height != target.height);
        }
        for (auto &range : win.resident.ranges) {
            if (range.window) range.window->Clear();
        }
        win.resident.bundles.clear();
        win.resident.ranges.clear();
        win.resident.ranges.resize((win.master.size() + ResidentRangeInstances - 1u) / ResidentRangeInstances);
        win.resident.firstDraw.assign(win.master.size(), ~0u);
        win.resident.drawCount.assign(win.master.size(), 0u);
        win.resident.captures.assign(win.master.size(), 0u);
        win.resident.boundaryOf.assign(win.master.size(), ~0u);
        win.resident.allCaptured = false;
        win.resident.gpuValues.assign(win.master.size(), 0u);
        win.resident.valueKeys.assign(win.master.size(), {});
        win.resident.requirementKeys.clear();
        win.resident.animationKeys.clear();
        win.resident.farKeys.clear();
        win.resident.cloudUvKeys.clear();
        win.resident.subVisualKeys.clear();
        win.resident.subVisualBoundary.assign(win.master.size(), 0u);
        win.resident.spanKeys.clear();
        win.resident.spanKeyInstance.clear();
        // An instance twice in the list draws the second time as the
        // usual way does: through its code (a boundary).
        win.resident.repeated.assign(win.master.size(), 0u);
        {
            std::vector<std::uint8_t> seen(scene_->instances.size(), 0u);
            for (std::size_t index = 0u; index < win.master.size(); ++index) {
                const std::size_t scene = static_cast<std::size_t>(win.master[index] - scene_->instances.data());
                if (seen[scene] != 0u) win.resident.repeated[index] = 1u;
                seen[scene] = 1u;
            }
        }
        // The instances' boxes, for the GPU's test (the GPU may still
        // read the old ones).
        if (win.resident.boxes) {
            auto held = std::shared_ptr<vk::Arena>(std::move(win.resident.boxes));
            gpu_->Vulkan().Retire([held] {});
        }
        if (win.resident.tests) {
            auto held = std::shared_ptr<vk::Arena>(std::move(win.resident.tests));
            gpu_->Vulkan().Retire([held] {});
        }
        win.resident.mayEver.clear();
        win.resident.packets = win.packets;
        win.resident.masterVersion = win.masterVersion;
        win.resident.generation = win.generation;
        win.resident.pipelines = pipelines;
        win.resident.width = target.width;
        win.resident.height = target.height;
    }
}

// The values the GPU writes this frame, and the check of a verification
// made some frames before (its results read back).
void Renderer::CheckResidentVerification(ResidentWindowRun &win) {
    // (The specular and terrain uv values too, where the GPU poses
    // with binary64: their eyes are computed so.)
    win.gpuRecordValues = RecordValues | (win.frame.residentGpuPoses ? V::Specular | V::TerrainUvRows : 0u);
    // This frame: per range, drawn from its recording.
    // The recorded instances' per-frame record words, in slices.
    win.frameNumber = gpu_->Vulkan().Current()->Number();
    if (win.resident.verify.frame != ~std::uint64_t(0) && win.resident.verify.frame + vk::FramesInFlight <= win.frameNumber) {
        auto &verify = win.resident.verify;
        const std::uint32_t *checks = win.commands->Checks(verify.slot, verify.tested.size());
        if (checks != nullptr && verify.frame + vk::FramesInFlight == win.frameNumber && verify.tested.size() == win.master.size()) {
            std::size_t tested = 0u, testDiffers = 0u, notInside = 0u, notVisible = 0u, records = 0u, recordDiffers = 0u;
            int shown = 0;
            for (std::size_t index = 0u; index < win.master.size(); ++index) {
                const std::uint32_t found = checks[index];
                if ((found & 1u) == 0u) continue;
                ++tested;
                if (((found >> 1u) & 1u) != verify.tested[index]) {
                    ++testDiffers;
                    if (shown++ < 8) {
                        const auto &instance = *win.master[index];
                        const std::size_t scene = ResidentPacketScene(win, index);
                        const InstanceHot *hot = win.context.visibility.Entry(instance);
                        std::fprintf(stderr, "resident verify: entry %zu (scene %zu): GPU tests %u, CPU %u "
                                             "(now: eligible %d visible %d hot %d vehicle %d cloud %d layer %d static %d "
                                             "leaf %d planes %d branch %d box kind %d)\n", index,
                                     scene, (found >> 1u) & 1u, verify.tested[index], (int)win.context.visibility.DrawEligible(instance),
                                     (int)win.visibleButBox(instance), hot ? (int)hot->flags : -1, (int)instance.dynamicVehicle,
                                     (int)instance.dynamicCloud, (int)instance.renderLayer, (int)instance.staticVisionCorpus,
                                     (int)instance.highMipLeaf.has_value(),
                                     win.planeVisibility && win.planeVisibility->size() > scene ? (int)(*win.planeVisibility)[scene] : -1,
                                     win.branchRejected && win.branchRejected->size() > scene ? (int)(*win.branchRejected)[scene] : -1,
                                     scene < instanceFrustumBoxes_.size() ? (int)instanceFrustumBoxes_[scene].kind : -1);
                    }
                }
                if (verify.exact[index] != 0u && (found & 4u) == 0u) {
                    ++notInside;
                    if (shown++ < 8) std::fprintf(stderr, "resident verify: entry %zu visible, not inside on the GPU\n", index);
                }
                // (The GPU keeps exactly what the CPU keeps: never more.)
                if (verify.exact[index] == 0u && (found & 4u) != 0u) {
                    ++notVisible;
                    if (shown++ < 8) std::fprintf(stderr, "resident verify: entry %zu inside on the GPU, not visible\n", index);
                }
            }
            std::vector<const vk::ResidentWindow *> invalidated;
            for (const auto &record : verify.records) {
                if (!record.drawing || record.window->Build() != record.build || (checks[record.master] & 4u) == 0u) continue;
                ++records;
                if (std::find(invalidated.begin(), invalidated.end(), record.window) == invalidated.end()) {
                    record.window->Invalidate(verify.slot);
                    invalidated.push_back(record.window);
                }
                const std::byte *gpuBytes = record.window->Data(verify.slot) + record.offset;
                const std::byte *cpuBytes = verify.expected.data() + record.expected;
                if (std::memcmp(gpuBytes, cpuBytes, record.bytes) == 0) continue;
                ++recordDiffers;
                for (std::uint32_t word = 0u; word < record.bytes / 4u && shown < 8; ++word) {
                    std::uint32_t a, b;
                    std::memcpy(&a, gpuBytes + 4u * word, 4u);
                    std::memcpy(&b, cpuBytes + 4u * word, 4u);
                    if (a == b) continue;
                    ++shown;
                    float fa, fb;
                    std::memcpy(&fa, &a, 4u);
                    std::memcpy(&fb, &b, 4u);
                    std::fprintf(stderr, "resident verify: entry %u (scene %zu) record word %u: GPU %08x (%.9g) CPU %08x (%.9g)\n",
                                 record.master, ResidentPacketScene(win, record.master), word, a, fa, b, fb);
                }
            }
            std::fprintf(stderr, "resident verify: frame %llu: %zu tested (%zu differ, %zu visible not inside, "
                                 "%zu inside not visible), %zu records (%zu differ)\n",
                         static_cast<unsigned long long>(verify.frame), tested, testDiffers, notInside, notVisible,
                         records, recordDiffers);
            if (residentStrict && (testDiffers != 0u || notInside != 0u || notVisible != 0u || recordDiffers != 0u)) {
                std::abort();
            }
        }
        verify.frame = ~std::uint64_t(0);
    }
    win.verifyNow = residentVerify > 0 && win.gpuCommands &&
            win.resident.verify.frame == ~std::uint64_t(0) && win.frameNumber % static_cast<std::uint64_t>(residentVerify) == 0u;
}

// This frame: the ranges whose recording does not cover what they
// draw now capture what they lack and record, then the recorded
// instances' values are made; until every range draws from its
// recording. Instances of the window without a packet are captured
// ahead too (as drawn at their level of detail), a share per frame:
// so that what comes into view is mostly captured already.
void Renderer::RecordResidentRanges(ResidentWindowRun &win) {
    win.ranges = win.resident.ranges.size();
    win.dt2 = std::chrono::steady_clock::now();
    win.dt3 = win.dt2;
    constexpr int ResidentPasses = 4;
    for (int pass = 0;; ++pass) {
        win.unfit.store(false, std::memory_order_relaxed);
        win.capturesNow = capture_.packetCaptures.load(std::memory_order_relaxed);
        const auto recordStarted = std::chrono::steady_clock::now();
        win.resident.fromRecording.assign(win.ranges, 0u);
        win.resident.toRecord.clear();
        for (std::size_t range = 0u; range < win.ranges; ++range) {
            if (!ResidentRangeCovered(win, range)) {
                win.resident.toRecord.push_back(range);
                continue;
            }
            win.resident.fromRecording[range] = 1u;
            // Pipelines replaced by their optimized links: the recording
            // takes them (its bundles record again).
            auto &entry = win.resident.ranges[range];
            if (entry.linked != win.linked) {
                entry.window->Relink(gpu_->Vulkan().GetPipelines());
                entry.linked = win.linked;
            }
        }
        win.resident.pending.clear();
        for (const std::size_t range : win.resident.toRecord) {
            const std::size_t first = range * ResidentRangeInstances;
            const std::size_t last = std::min(win.master.size(), first + ResidentRangeInstances);
            for (std::size_t index = first; index < last; ++index) {
                if (ResidentToCapture(win, index)) win.resident.pending.push_back(index);
            }
        }
        if (pass == 0) {
            // (Once every instance was captured, only a reset or a
            // packet no longer fitting starts these again.)
            std::size_t ahead = 0u;
            for (std::size_t index = win.resident.allCaptured ? win.master.size() : 0u;
                 index < win.master.size() && ahead < ResidentCapturesPerFrame; ++index) {
                if (win.resident.fromRecording[index / ResidentRangeInstances] != 0u && ResidentToCapture(win, index)) {
                    win.resident.pending.push_back(index);
                    ++ahead;
                }
            }
            if (ahead == 0u) win.resident.allCaptured = true;
        }
        if (!win.resident.pending.empty()) {
            BeginResidentWork(win);
            if (!win.resident.scratch) win.resident.scratch = std::make_unique<vk::CaptureScratch>(*gpu_);
            win.main.RecordInto(nullptr);
            // (On the workers, as drawInstancesAfter captures: those left
            // to the frame thread are not captured.)
            win.context.scheduler.Chunks(win.resident.pending.size(), 256u, [&](std::size_t, std::size_t first, std::size_t last) {
                vk::DrawState &ds = gpu_->Worker(vk::Context::ThreadSlot());
                ds.CopyStateFrom(win.main);
                ds.RecordInto(&win.resident.scratch->Begin());
                BindStreams(ds, true);
                ds.Batch(InstanceRecording::WorldBatching());
                captureAnyLevel = true;
                for (std::size_t at = first; at < last; ++at) {
                    const std::size_t index = win.resident.pending[at];
                    WorldPacket &packet = (*win.packets)[ResidentPacketScene(win, index)];
                    CapturePacket(win.context, packet, *win.master[index], ds);
                }
                captureAnyLevel = false;
                ds.Batch(false);
                BindStreams(ds, false);
                ds.RecordInto(nullptr);
            });
            win.resident.scratch->Trim();
        }
        if (!win.resident.toRecord.empty()) {
            BeginResidentWork(win);
            win.main.RecordInto(nullptr);
            for (const std::size_t range : win.resident.toRecord) {
                auto &entry = win.resident.ranges[range];
                if (!entry.window) entry.window = std::make_unique<vk::ResidentWindow>(*gpu_, win.deviceArenas);
                entry.window->Clear();
                entry.window->RunPerDraw(win.order != nullptr);
            }
            // (Recordings out of room record again at once, with twice
            // the room.)
            std::vector<std::uint8_t> &recorded = win.resident.recorded;
            std::vector<std::size_t> &recording = win.resident.recording;
            recording = win.resident.toRecord;
            while (!recording.empty()) {
                recorded.assign(recording.size(), 0u);
                win.context.scheduler.Chunks(recording.size(), 1u, [&](std::size_t, std::size_t first, std::size_t last) {
                    for (std::size_t at = first; at < last; ++at) recorded[at] = RecordResidentRange(win, recording[at]) ? 1u : 0u;
                });
                std::size_t full = 0u;
                for (std::size_t at = 0u; at < recording.size(); ++at) {
                    const std::size_t range = recording[at];
                    vk::ResidentWindow &window = *win.resident.ranges[range].window;
                    ++win.resident.builds;
                    ++win.recordedNow;
                    const bool again = recorded[at] == 0u && window.Full();
                    if (recorded[at] == 0u) window.Clear();
                    if (again) recording[full++] = range;
                    win.resident.fromRecording[range] = recorded[at] != 0u && ResidentRangeCovered(win, range) ? 1u : 0u;
                }
                recording.resize(full);
            }
        }
        win.rangesDrawn = 0u;
        for (std::size_t range = 0u; range < win.ranges; ++range) win.rangesDrawn += win.resident.fromRecording[range];
        if (residentStats && (!win.resident.toRecord.empty() || win.rangesDrawn != win.ranges)) {
            std::fprintf(stderr, "resident: frame %llu pass %d: %zu ranges, %zu captured, %zu recorded (%.1f ms), "
                                 "%zu not covered\n",
                         static_cast<unsigned long long>(win.frameNumber), pass, win.ranges, win.resident.pending.size(), win.resident.toRecord.size(),
                         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - recordStarted).count(),
                         win.ranges - win.rangesDrawn);
        }
        win.dt2 = std::chrono::steady_clock::now();
        // GPU-written commands: the runs that may draw (their instances'
        // bounds near the view; any run with an instance without a box).
        if (win.gpuCommands) {
            win.context.scheduler.Chunks(win.ranges, 1u, [&](std::size_t, std::size_t firstRange, std::size_t lastRange) {
                for (std::size_t range = firstRange; range < lastRange; ++range) {
                    if (win.resident.fromRecording[range] == 0u) continue;
                    auto &entry = win.resident.ranges[range];
                    const std::size_t runCount = entry.runBounds.size();
                    entry.mayDraw.assign(runCount, 0u);
                    for (std::size_t run = 0u; run < runCount; ++run) {
                        bool may = entry.runAlways[run] != 0u || win.planes == nullptr;
                        const auto &bounds = entry.runBounds[run];
                        if (!may && bounds[0] <= bounds[3]) {
                            const glm::vec3 center((bounds[0] + bounds[3]) * 0.5f, (bounds[1] + bounds[4]) * 0.5f,
                                                   (bounds[2] + bounds[5]) * 0.5f);
                            const glm::vec3 half((bounds[3] - bounds[0]) * 0.5f, (bounds[4] - bounds[1]) * 0.5f,
                                                 (bounds[5] - bounds[2]) * 0.5f);
                            may = true;
                            for (const glm::vec4 &plane : *win.planes) {
                                const glm::vec3 normal(plane);
                                if (glm::dot(normal, center) + plane.w + glm::dot(glm::abs(normal), half) <
                                    -ResidentRunMargin) {
                                    may = false;
                                    break;
                                }
                            }
                        }
                        entry.mayDraw[run] = may ? 1u : 0u;
                    }
                }
            });
        }
        win.dt3 = std::chrono::steady_clock::now();
        if (win.gpuCommands) {
            // The blocks of instances whose values the GPU writes: their
            // values once per key, which the GPU writes into every block
            // of the key that may draw (blockValues).
            const std::size_t keys = win.resident.spanKeys.size();
            win.resident.spanKeyValues.resize(keys);
            win.resident.spanKeyValid.assign(keys, 0u);
            win.context.scheduler.Chunks(keys, 64u, [&](std::size_t, std::size_t first, std::size_t last) {
                WorldDynamicValues values;
                for (std::size_t key = first; key < last; ++key) {
                    const std::uint32_t index = win.resident.spanKeyInstance[key];
                    if (index == ~0u) continue;
                    const WorldPacket &packet = (*win.packets)[ResidentPacketScene(win, index)];
                    if (!packet.valid || !packet.inputs || !EvaluateInstanceDynamics(win.context, packet, values)) continue;
                    ResidentSpanValuesOf(values, win.resident.spanKeyValues[key]);
                    win.resident.spanKeyValid[key] = 1u;
                }
            });
            for (std::size_t key = 0u; key < keys; ++key) {
                if (win.resident.spanKeyValid[key] == 0u && win.resident.spanKeyInstance[key] != ~0u) MarkResidentKeyUnfit(win, key);
            }
            win.context.scheduler.Chunks(win.ranges, 1u, [&](std::size_t, std::size_t firstRange, std::size_t lastRange) {
                for (std::size_t range = firstRange; range < lastRange; ++range) {
                    if (win.resident.fromRecording[range] == 0u) continue;
                    auto &entry = win.resident.ranges[range];
                    vk::ResidentWindow &window = *entry.window;
                    const std::uint32_t slot = window.Slot();
                    const auto &recording = window.Recording(slot);
                    if (entry.spanFrame.size() != recording.spans.size()) {
                        entry.spanFrame.assign(recording.spans.size(), ~std::uint64_t(0));
                        entry.spanValues.resize(recording.spans.size());
                    }
                    // (Only the blocks of runs that may draw: the others'
                    // are written in a frame they may.)
                    std::vector<std::uint8_t> &drawing = entry.spanDrawing;
                    drawing.assign(recording.spans.size(), 0u);
                    for (std::size_t run = 0u; run < entry.mayDraw.size() && run < recording.runs.size(); ++run) {
                        if (entry.mayDraw[run] != 0u) drawing[recording.runs[run].span] = 1u;
                    }
                    for (std::size_t span = 0u; span < entry.spanKey.size() && span < recording.spans.size(); ++span) {
                        const std::uint32_t key = entry.spanKey[span];
                        if (key == ~0u || win.resident.spanKeyValid[key] == 0u || drawing[span] == 0u) continue;
                        // (Written by the GPU, see blockValues: noted for
                        // the CPU's instances of the block.)
                        entry.spanFrame[span] = win.frameNumber;
                        entry.spanValues[span] = win.resident.spanKeyValues[key];
                    }
                }
            });
        }
        // The frame's values by key for the GPU (before the CPU writes the
        // others' records: an instance the GPU cannot pose this frame is the
        // CPU's).
        if (win.gpuCommands) {
            {
                const std::uint32_t requirementBase = 40u;
                const std::uint32_t animationBase = requirementBase + 37u * static_cast<std::uint32_t>(win.resident.requirementKeys.size());
                const std::uint32_t farBase = animationBase + 2u * static_cast<std::uint32_t>(win.resident.animationKeys.size());
                const std::uint32_t uvBase = farBase + static_cast<std::uint32_t>(win.resident.farKeys.size());
                const std::uint32_t subVisualBase = uvBase + 6u * static_cast<std::uint32_t>(win.resident.cloudUvKeys.size());
                const std::uint32_t total = subVisualBase + 2u * static_cast<std::uint32_t>(win.resident.subVisualKeys.size());
                vk::Frame &frame = *gpu_->Vulkan().Current();
                const vk::RingSpan span = frame.Data().Allocate(4u * std::max<std::uint32_t>(total, 1u), 16u);
                auto *words = reinterpret_cast<std::uint32_t *>(span.data);
                auto *floats = reinterpret_cast<float *>(span.data);
                std::memset(words, 0, 4u * total);
                std::memcpy(floats + 37, glm::value_ptr(win.windowEye), 12u);
                floats[0] = win.context.camera.position.x;
                floats[1] = win.context.camera.position.y;
                floats[2] = win.context.camera.position.z;
                // As NativeProjectedCloudUvRows's basis.
                const float inverseSqrt2 = 1.0f / std::sqrt(2.0f);
                const float inverseSqrt6 = 1.0f / std::sqrt(6.0f);
                const float basis[12] = {0.0f, -inverseSqrt2, inverseSqrt2, inverseSqrt6 + inverseSqrt6, inverseSqrt6,
                                         -inverseSqrt6, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
                std::memcpy(floats + 4, basis, sizeof basis);
                // The camera's pose and the fog's range, for the instances
                // posed on the GPU (NativeVisualClipMatrix, NativeWorldFogPlane).
                const NativeVisualTransform::Pose viewPose = NativeVisualViewPose(win.windowView);
                std::memcpy(floats + 22, viewPose.data(), 48u);
                floats[34] = static_cast<float>(NativeFloat::Divide(1.0,
                        NativeFloat::Add(win.context.fog.end, -static_cast<double>(win.context.fog.start))));
                floats[35] = win.context.fog.end;
                for (std::size_t key = 0u; key < win.resident.requirementKeys.size(); ++key) {
                    const auto applied = NativeShaderProjection::ApplyDepth(win.windowProjection, win.resident.requirementKeys[key]);
                    std::memcpy(floats + requirementBase + 37u * key + 20u, applied.data(), 64u);
                }
                words[18] = requirementBase;
                words[19] = animationBase;
                words[20] = farBase;
                words[21] = uvBase;
                // The keys' values, as evaluateInstanceDynamics computes them
                // (the window's view and projection).
                for (std::size_t key = 0u; key < win.resident.requirementKeys.size(); ++key) {
                    const glm::mat4 clip = NativeVisualClipMatrix(win.windowProjection, NativeVisualViewPose(win.windowView),
                                                                  win.resident.requirementKeys[key]);
                    std::memcpy(floats + requirementBase + 37u * key, glm::value_ptr(clip), 64u);
                    const auto fog = NativeWorldFogPlane({clip[0][3], clip[1][3], clip[2][3], clip[3][3]},
                                                         win.context.fog.start, win.context.fog.end);
                    std::memcpy(floats + requirementBase + 37u * key + 16u, fog.data(), 16u);
                }
                for (std::size_t key = 0u; key < win.resident.animationKeys.size(); ++key) {
                    auto animation = BaySignAnimationWithPeriod(win.resident.animationKeys[key].first, shaderFunctionAdapterTimeMs_);
                    if (win.resident.animationKeys[key].second != 0) {
                        animation[0] = NativeStadiumStartLightPhase(win.context.state.racePresentationTimeMs);
                    }
                    std::memcpy(floats + animationBase + 2u * key, animation.data(), 8u);
                }
                for (std::size_t key = 0u; key < win.resident.farKeys.size(); ++key) {
                    floats[farBase + key] = foreverviewer::NativeVDepMipMaximum(win.resident.farKeys[key], win.context.mips.projectionFactor);
                }
                // Animated sub-visuals: the frame's vertex offset (frame times
                // vertices per frame) and blend weight.
                words[36] = subVisualBase;
                for (std::size_t key = 0u; key < win.resident.subVisualKeys.size(); ++key) {
                    const auto &sub = win.resident.subVisualKeys[key];
                    std::uint32_t frame = 0u;
                    float weight = 0.0f;
                    SubVisualAt(win.context.times.subVisualTimeSeconds, sub[0], sub[1], static_cast<std::uint32_t>(sub[2]), frame, weight);
                    words[subVisualBase + 2u * key] = frame * static_cast<std::uint32_t>(sub[3]);
                    floats[subVisualBase + 2u * key + 1u] = weight;
                }
                {
                    constexpr float CoastRoadCloudInitialPhase = 0.406f;
                    floats[16] = win.context.cloudPhase;
                    floats[17] = std::fmod(CoastRoadCloudInitialPhase +
                                                   0.001f * static_cast<float>(std::max(win.context.state.racePresentationTimeMs, 0)),
                                           1.0f);
                }
                for (std::size_t key = 0u; key < win.resident.cloudUvKeys.size(); ++key) {
                    const std::uint32_t material = win.resident.cloudUvKeys[key];
                    if (material == ~0u) continue;
                    const auto &cloudUv = materials_.cloudUvCaches[material].Value();
                    if (cloudUv) {
                        std::memcpy(floats + uvBase + 6u * key, cloudUv->data(), 24u);
                        continue;
                    }
                    // Missing: the key's instances no longer fit the frame
                    // (none: no instance has the key any longer).
                    bool any = false;
                    for (std::size_t index = 0u; index < win.master.size(); ++index) {
                        if (win.resident.firstDraw[index] == ~0u || win.resident.gpuValues[index] == 0u ||
                            win.master[index]->materialIndex != material) continue;
                        const WorldPacket &packet = (*win.packets)[ResidentPacketScene(win, index)];
                        if ((packet.hot.set & WorldDynamicValues::CloudUvRows) == 0u) continue;
                        MarkResidentUnfit(win, index);
                        any = true;
                    }
                    if (!any) win.resident.cloudUvKeys[key] = ~0u;
                }
                win.frameValues = win.commands->Address(span.buffer, span.offset);
            }
        }
        // The GPU-posed instances' blocks are all written (their spans have
        // keys), so only the CPU's own instances of each range need a look
        // (once every key's values were made: else the key's instances
        // capture again first).
        if (win.gpuCommands && !win.unfit.load()) {
            win.context.scheduler.Chunks(win.ranges, 1u, [&](std::size_t, std::size_t firstRange, std::size_t lastRange) {
                WorldDynamicValues values;
                for (std::size_t range = firstRange; range < lastRange; ++range) {
                    if (win.resident.fromRecording[range] == 0u) continue;
                    auto &entry = win.resident.ranges[range];
                    if (entry.cpuValuedBuild != entry.window->Build()) {
                        entry.cpuValuedBuild = entry.window->Build();
                        entry.cpuValued.clear();
                        const std::size_t first = range * ResidentRangeInstances;
                        const std::size_t last = std::min(win.master.size(), first + ResidentRangeInstances);
                        for (std::size_t index = first; index < last; ++index) {
                            if (win.resident.firstDraw[index] != ~0u && win.resident.gpuValues[index] == 0u) {
                                entry.cpuValued.push_back(static_cast<std::uint32_t>(index));
                            }
                        }
                    }
                    for (const std::uint32_t index : entry.cpuValued) {
                        if (!ResidentCandidate(win, index)) continue;
                        ResidentInstanceDynamics(win, index, values);
                    }
                    // (FOREVERVIEWER_RESIDENT_DYNAMICS_CHECK: every GPU-posed
                    // candidate's blocks were written.)
                    static const bool checkBlocks = std::getenv("FOREVERVIEWER_RESIDENT_DYNAMICS_CHECK") != nullptr;
                    if (!checkBlocks) continue;
                    const auto &recording = entry.window->Recording(0u);
                    const std::size_t first = range * ResidentRangeInstances;
                    const std::size_t last = std::min(win.master.size(), first + ResidentRangeInstances);
                    for (std::size_t index = first; index < last; ++index) {
                        if (!ResidentCandidate(win, index) || win.resident.gpuValues[index] == 0u) continue;
                        for (std::uint32_t at = 0u; at < win.resident.drawCount[index]; ++at) {
                            const auto &recorded = recording.draws[win.resident.firstDraw[index] + at];
                            if (entry.spanFrame.size() == recording.spans.size() &&
                                entry.spanFrame[recording.runs[recorded.run].span] == win.frameNumber) continue;
                            std::fprintf(stderr, "resident: entry %zu's block not written this frame\n", index);
                            std::abort();
                        }
                    }
                }
            });
        } else if (!win.gpuCommands) {
            // Without the GPU: each instance's values made and its
            // records written in small parallel chunks (each draw has
            // its own record), then its runs' blocks in master order,
            // as instanceDynamics does them (the first instance drawn
            // writes a block; the others must agree).
            win.resident.evaluated.resize(win.master.size());
            win.resident.evaluatedOk.assign(win.master.size(), 0u);
            win.context.scheduler.Chunks(win.master.size(), 32u, [&](std::size_t, std::size_t first, std::size_t last) {
                for (std::size_t index = first; index < last; ++index) {
                    if (win.kept[index] != 2u || win.resident.fromRecording[index / ResidentRangeInstances] == 0u ||
                        win.resident.firstDraw[index] == ~0u) continue;
                    const WorldPacket &packet = (*win.packets)[ResidentPacketScene(win, index)];
                    WorldDynamicValues &values = win.resident.evaluated[index];
                    if (!EvaluateInstanceDynamics(win.context, packet, values)) {
                        win.resident.evaluatedOk[index] = 2u;
                        continue;
                    }
                    win.resident.evaluatedOk[index] = 1u;
                    vk::ResidentWindow &window = *win.resident.ranges[index / ResidentRangeInstances].window;
                    const std::uint32_t slot = window.Slot();
                    std::byte *const data = window.Data(slot);
                    const auto &recording = window.Recording(slot);
                    std::uint32_t draw = win.resident.firstDraw[index];
                    std::size_t gameDraw = 0u;
                    for (const auto &captureDraw : packet.draws) {
                        if (captureDraw.end) continue;
                        const auto &recorded = recording.draws[draw++];
                        const auto &run = recording.runs[recorded.run];
                        vk::RecordWriter writer(captureDraw.state->program->Resident()->RecordCopies(),
                                                data + run.records +
                                                        static_cast<std::size_t>(recorded.index) * run.recordBytes);
                        if ((values.set & WorldDynamicValues::GameRegisters) != 0u)
                            ApplyGameDynamics(writer, values, *packet.inputs->game, gameDraw++);
                        else
                            ApplyInstanceDynamics(writer, values);
                    }
                }
            });
            for (std::size_t index = 0u; index < win.master.size(); ++index) {
                if (win.resident.evaluatedOk[index] == 0u) continue;
                if (win.resident.evaluatedOk[index] == 2u) {
                    MarkResidentUnfit(win, index);
                    continue;
                }
                const WorldPacket &packet = (*win.packets)[ResidentPacketScene(win, index)];
                vk::ResidentWindow &window = *win.resident.ranges[index / ResidentRangeInstances].window;
                const std::uint32_t slot = window.Slot();
                const auto &recording = window.Recording(slot);
                auto &entry = win.resident.ranges[index / ResidentRangeInstances];
                std::uint32_t draw = win.resident.firstDraw[index];
                for (const auto &captureDraw : packet.draws) {
                    if (captureDraw.end) continue;
                    const auto &run = recording.runs[recording.draws[draw++].run];
                    ResidentSpanValues spanValues;
                    ResidentSpanValuesOf(win.resident.evaluated[index], spanValues);
                    if (entry.spanFrame.size() != recording.spans.size()) {
                        entry.spanFrame.assign(recording.spans.size(), ~std::uint64_t(0));
                        entry.spanValues.resize(recording.spans.size());
                    }
                    if (entry.spanFrame[run.span] == win.frameNumber) {
                        if (std::memcmp(&entry.spanValues[run.span], &spanValues, sizeof spanValues) != 0) {
                            entry.spanMismatch = true;
                        }
                        continue;
                    }
                    entry.spanFrame[run.span] = win.frameNumber;
                    entry.spanValues[run.span] = spanValues;
                    WriteResidentSpanValues(window, slot, recording.spans[run.span], spanValues);
                }
            }
        }
        for (auto &entry : win.resident.ranges) {
            // Recorded again (its runs break where the values differ now).
            if (!entry.spanMismatch) continue;
            entry.spanMismatch = false;
            if (entry.window) entry.window->Clear();
            win.unfit.store(true, std::memory_order_relaxed);
        }
        if (win.unfit.load()) win.resident.allCaptured = false;
        if (!win.unfit.load() && win.rangesDrawn == win.ranges) break;
        if (pass + 1 == ResidentPasses) {
            // (Not met: the window draws its instances' packets.)
            std::fprintf(stderr, "resident: frame %llu: %zu of %zu ranges not drawn from their recordings\n",
                         static_cast<unsigned long long>(win.frameNumber), win.ranges - win.rangesDrawn, win.ranges);
            if (residentStrict) std::abort();
            break;
        }
    }
}

// A verification of the window this frame: the CPU's tests and draw
// records, compared with the GPU's when they are read back.
void Renderer::VerifyResidentWindow(ResidentWindowRun &win) {
    if (win.verifyNow && win.unfit.load() == false && win.rangesDrawn == win.ranges) {
        auto &verify = win.resident.verify;
        verify.frame = win.frameNumber;
        verify.slot = static_cast<std::uint32_t>(win.frameNumber % vk::FramesInFlight);
        verify.tested.assign(win.master.size(), 0u);
        verify.exact.assign(win.master.size(), 0u);
        verify.records.clear();
        verify.expected.clear();
        win.context.scheduler.Chunks(win.master.size(), VisibleChunk, [&](std::size_t, std::size_t first, std::size_t last) {
            for (std::size_t index = first; index < last; ++index) {
                // (Every recorded instance: the GPU tests those of runs
                // not drawing too.)
                if (win.resident.fromRecording[index / ResidentRangeInstances] == 0u || win.resident.firstDraw[index] == ~0u) continue;
                const auto &instance = *win.master[index];
                verify.tested[index] = win.visibleButBox(instance) && win.context.visibility.DrawEligible(instance) ? 1u : 0u;
                verify.exact[index] = ResidentExactKept(win, index) == 2u ? 1u : 0u;
            }
        });
        WorldDynamicValues values;
        for (std::size_t index = 0u; index < win.master.size(); ++index) {
            if (win.resident.fromRecording[index / ResidentRangeInstances] == 0u || win.resident.firstDraw[index] == ~0u ||
                !ResidentCandidate(win, index) || win.resident.gpuValues[index] == 0u) {
                continue;
            }
            const WorldPacket &packet = (*win.packets)[ResidentPacketScene(win, index)];
            if (!EvaluateInstanceDynamics(win.context, packet, values)) continue;
            auto &entry = win.resident.ranges[index / ResidentRangeInstances];
            vk::ResidentWindow &window = *entry.window;
            const std::uint32_t slot = window.Slot();
            const auto &recording = window.Recording(slot);
            std::uint32_t draw = win.resident.firstDraw[index];
            for (const auto &captureDraw : packet.draws) {
                if (captureDraw.end) continue;
                const auto &recorded = recording.draws[draw++];
                const auto &run = recording.runs[recorded.run];
                ResidentMain::VerifyRecord record;
                record.window = &window;
                record.build = window.Build();
                record.offset = run.records + static_cast<std::size_t>(recorded.index) * run.recordBytes;
                record.bytes = run.recordBytes;
                record.master = static_cast<std::uint32_t>(index);
                record.drawing = recorded.run < entry.mayDraw.size() && entry.mayDraw[recorded.run] != 0u;
                record.expected = verify.expected.size();
                verify.expected.resize(record.expected + record.bytes);
                std::memcpy(verify.expected.data() + record.expected, window.Data(slot) + record.offset, record.bytes);
                vk::RecordWriter writer(captureDraw.state->program->Resident()->RecordCopies(),
                                        verify.expected.data() + record.expected);
                ApplyInstanceDynamics(writer, values);
                verify.records.push_back(record);
            }
        }
    }
}

// The recorded ranges' commands and constants for this frame, and the
// values the windows refresh their blocks by.
void Renderer::PrepareResidentRangeCommands(ResidentWindowRun &win) {
    win.dt4 = std::chrono::steady_clock::now();
    // The recorded ranges' commands and constants for this frame, each
    // range on its own (in slices); which of their boundaries draw, and
    // after which recorded instance.
    win.fromBefore = reinterpret_cast<const Instance *>(&win.resident);  // "the range before's"
    win.context.scheduler.Chunks(win.ranges, 1u, [&](std::size_t, std::size_t firstRange, std::size_t lastRange) {
        for (std::size_t range = firstRange; range < lastRange; ++range) {
            if (win.resident.fromRecording[range] == 0u) continue;
            auto &entry = win.resident.ranges[range];
            vk::ResidentWindow &window = *entry.window;
            const std::size_t first = range * ResidentRangeInstances;
            const std::size_t last = std::min(win.master.size(), first + ResidentRangeInstances);
            window.BeginFrame();
            entry.boundaryDrawn.assign(entry.boundaries.size(), 0u);
            entry.boundaryAfter.assign(entry.boundaries.size(), nullptr);
            const Instance *lastRecorded = win.fromBefore;
            if (win.gpuCommands) {
                // The GPU draws the recorded instances. The frame thread
                // draws the boundaries it finds kept, after the last
                // recorded instance kept before them (found backwards).
                const auto drawnBefore = [&](std::size_t end) -> const Instance * {
                    for (std::size_t index = end; index-- > first;) {
                        if (ResidentExactKept(win, index) != 2u) continue;
                        if (win.resident.boundaryOf[index] != ~0u) return nullptr;
                        if (win.resident.firstDraw[index] != ~0u) return win.master[index];
                    }
                    return win.fromBefore;
                };
                for (std::size_t at = 0u; at < entry.boundaryMaster.size(); ++at) {
                    const std::size_t index = entry.boundaryMaster[at];
                    if (ResidentExactKept(win, index) != 2u) continue;
                    entry.boundaryDrawn[at] = 1u;
                    entry.boundaryAfter[at] = drawnBefore(index);
                }
                // (The ranges' last drawn instances: found when needed,
                // see lastBefore.)
                entry.lastRecorded = win.fromBefore;
                window.SetMayDraw(entry.mayDraw);
                continue;
            }
            for (std::size_t index = first; index < last; ++index) {
                if (win.kept[index] != 2u) continue;
                if (win.resident.boundaryOf[index] != ~0u) {
                    // Drawn after the recorded instance before it (null:
                    // after one drawn by the frame thread).
                    entry.boundaryDrawn[win.resident.boundaryOf[index]] = 1u;
                    entry.boundaryAfter[win.resident.boundaryOf[index]] = lastRecorded;
                    lastRecorded = nullptr;
                    continue;
                }
                const std::uint32_t firstDraw = win.resident.firstDraw[index];
                if (firstDraw == ~0u) continue;
                for (std::uint32_t draw = 0u; draw < win.resident.drawCount[index]; ++draw) window.Add(firstDraw + draw);
                lastRecorded = win.master[index];
            }
            entry.lastRecorded = lastRecorded;
        }
    });
    // The window's draw-state work: from here on (the start state).
    BeginResidentWork(win);
    // The start values of this frame (and of the frames before) the
    // windows refresh their blocks by.
    {
        std::vector<const vk::Program *> &programs = win.resident.startPrograms;
        programs.clear();
        for (std::size_t range = 0u; range < win.ranges; ++range) {
            if (win.resident.fromRecording[range] == 0u) continue;
            for (const vk::Program *program : win.resident.ranges[range].window->Programs()) {
                if (std::find(programs.begin(), programs.end(), program) == programs.end()) programs.push_back(program);
            }
        }
        win.resident.startValues.Update(*win.resident.start, gpu_->Vulkan().Current()->Number(), programs);
    }
    win.context.scheduler.Chunks(win.ranges, 1u, [&](std::size_t, std::size_t firstRange, std::size_t lastRange) {
        for (std::size_t range = firstRange; range < lastRange; ++range) {
            if (win.resident.fromRecording[range] == 0u) continue;
            vk::ResidentWindow &window = *win.resident.ranges[range].window;
            window.RefreshConstants(*win.resident.start, win.resident.startValues, win.gpuCommands);
            window.EndFrame(gpu_->Vulkan().Current()->Number(), win.residentCounted, win.gpuCommands);
        }
    });
}

// The recorded parts in groups (bundles), each drawn by its bundle's
// command buffer, with the instances between them drawn by their code.
void Renderer::DrawResidentBundles(ResidentWindowRun &win) {
    vk::Pass &pass = *win.windowPass;
    win.dt5 = std::chrono::steady_clock::now();
    // The instances between recorded parts drawn by their code.
    // In order: the ranges from their recordings, the instances between
    // their parts by the frame thread.
    // The recorded parts in groups (bundles), each drawn by its bundle's
    // command buffer (recorded once, executed every frame); a group ends
    // where the frame thread may draw an instance, and after a few
    // ranges.
    win.resident.bundleCommands.clear();
    {
        const std::uint64_t frameNumber = gpu_->Vulkan().Current()->Number();
        const auto slot = static_cast<std::uint32_t>(frameNumber % vk::FramesInFlight);
        std::vector<std::vector<vk::ResidentBundle::Item>> &groups = win.resident.groups;
        std::size_t groupCount = 0u, groupRanges = 0u;
        bool open = false;
        for (std::size_t range = 0u; range < win.ranges; ++range) {
            if (win.resident.fromRecording[range] == 0u) {
                open = false;
                continue;
            }
            auto &entry = win.resident.ranges[range];
            const vk::ResidentWindow &window = *entry.window;
            entry.partGroup.assign(window.Parts(), ~0u);
            for (std::uint32_t part = 0u; part < window.Parts(); ++part) {
                if (!open) {
                    if (groups.size() <= groupCount) groups.emplace_back();
                    groups[groupCount++].clear();
                    groupRanges = 0u;
                    open = true;
                }
                groups[groupCount - 1u].push_back({&window, part, window.Build()});
                entry.partGroup[part] = static_cast<std::uint32_t>(groupCount - 1u);
                if (part < entry.boundaries.size()) open = false;
            }
            if (open && ++groupRanges >= ResidentBundleRanges) open = false;
        }
        win.resident.bundles.resize(groupCount);
        for (std::size_t group = 0u; group < groupCount; ++group) {
            if (!win.resident.bundles[group]) win.resident.bundles[group] = std::make_unique<vk::ResidentBundle>(*gpu_);
            if (win.resident.bundles[group]->Items() != groups[group]) win.resident.bundles[group]->SetItems(groups[group]);
        }
        win.resident.bundleCommands.assign(groupCount, VK_NULL_HANDLE);
        // With GPU commands, the bundles may hold only the runs that
        // may draw (the CPU's run test, mayDraw), kept a while after (see
        // ResidentBundle::Commands): the GPU leaves the others' draws
        // out anyway.
        // Where indirect draw packets are cheap (see
        // costlyEmptyIndirectDraws), every run instead: the bundles then
        // never re-record as the view moves.
        // FOREVERVIEWER_RESIDENT_EVERY_RUN=0 / =1 decide.
        static const int everyRunSet = [] {
            const char *value = std::getenv("FOREVERVIEWER_RESIDENT_EVERY_RUN");
            return value == nullptr ? -1 : std::strcmp(value, "0") != 0 ? 1 : 0;
        }();
        const bool everyRun = everyRunSet >= 0 ? everyRunSet == 1
                : !gpu_->GetDevice().Capabilities().costlyEmptyIndirectDraws;
        win.context.scheduler.Chunks(groupCount, 1u, [&](std::size_t, std::size_t first, std::size_t last) {
            for (std::size_t group = first; group < last; ++group) {
                win.resident.bundleCommands[group] = win.resident.bundles[group]->Commands(frameNumber, slot, ResidentStaleFrames,
                                                                           pass, win.residentCounted,
                                                                           win.gpuCommands && everyRun);
            }
        });
        for (auto &bundle : win.resident.bundles) bundle->Retire();
        if (win.gpuCommands) {
            // The runs whose commands the GPU writes: those in a bundle's
            // set; the others only count what they would draw.
            if (!win.resident.boxes) MakeResidentBoxes(win);
            std::vector<vk::ResidentCommands::Run> &runs = win.resident.gpuRuns;
            runs.clear();
            // The programs' record offsets of the values the GPU writes.
            std::vector<const vk::Program *> &tablePrograms = win.resident.tablePrograms;
            tablePrograms.clear();
            std::vector<std::uint32_t> programWords;
            const auto programTable = [&](const vk::Program *program) {
                const auto found = std::find(tablePrograms.begin(), tablePrograms.end(), program);
                if (found != tablePrograms.end()) return static_cast<std::uint32_t>(found - tablePrograms.begin());
                tablePrograms.push_back(program);
                const vk::Program *records = program->Resident();
                const auto blockOffset = [](const vk::Constant &slot) { return slot.Valid() ? slot.offset : ~0u; };
                const auto inRecord = [&](const vk::Constant &slot, std::uint32_t bytes) {
                    if (records == nullptr || !slot.Valid()) return ~0u;
                    for (const vk::RecordCopy &copy : records->RecordCopies()) {
                        if (slot.offset >= copy.from && slot.offset + bytes <= copy.from + copy.size) {
                            return copy.to + (slot.offset - copy.from);
                        }
                    }
                    return ~0u;
                };
                const std::uint32_t rows = inRecord(worldProgram_.cloudUvRowsSlot, 16u);
                const std::uint32_t words[vk::ResidentCommands::ProgramTableWords] = {
                        inRecord(worldProgram_.visualProjectionSlot, 64u), inRecord(worldProgram_.nativeFogPlaneSlot, 16u), rows,
                        worldProgram_.cloudUvRowsSlot.arrayStride, inRecord(worldProgram_.materialAnimationSlot, 8u),
                        inRecord(worldProgram_.cloudPhaseSlot, 4u), inRecord(worldProgram_.vdepEyeVisualSlot, 12u),
                        inRecord(worldProgram_.vdepTreeMipMaxZSlot, 4u), inRecord(worldProgram_.subVisualWeightSlot, 4u),
                        inRecord(worldProgram_.specularEyeVisualSlot, 12u), inRecord(worldProgram_.terrainUvRowsSlot, 16u),
                        worldProgram_.terrainUvRowsSlot.arrayStride,
                        // The block values' offsets in its constant block (as writeSpanValues).
                        blockOffset(worldProgram_.cameraPositionSlot), blockOffset(worldProgram_.waterReflectionProjectionSlot),
                        worldProgram_.waterReflectionProjectionSlot.arrayStride, blockOffset(worldProgram_.waterRefractionProjectionSlot),
                        worldProgram_.waterRefractionProjectionSlot.arrayStride, blockOffset(worldProgram_.viewProjectionSlot),
                        blockOffset(worldProgram_.tunnelEyeVisualSlot), blockOffset(worldProgram_.vdepViewProjectionSlot), ~0u, ~0u, ~0u, ~0u,
                        0u, 0u, 0u, 0u, 0u, ~0u, ~0u, ~0u};
                programWords.insert(programWords.end(), std::begin(words), std::end(words));
                // The window's start values this frame, and the words
                // the blocks take from them (ResidentStartValues::Skipped's
                // others).
                {
                    std::uint32_t *at = programWords.data() + programWords.size() - vk::ResidentCommands::ProgramTableWords;
                    const std::vector<std::byte> &now = win.resident.start->ValuesOf(*program);
                    std::vector<std::uint32_t> &list = win.resident.refreshWords[program];
                    if (list.empty()) {
                        for (std::uint32_t word = 0u; word < now.size() / 4u; ++word) {
                            if (!vk::ResidentStartValues::Skipped(program, word)) list.push_back(word);
                        }
                    }
                    vk::Frame &frame = *gpu_->Vulkan().Current();
                    const vk::RingSpan values = frame.Data().Allocate(std::max<std::size_t>(now.size(), 4u), 16u);
                    if (!now.empty()) std::memcpy(values.data, now.data(), now.size());
                    const vk::RingSpan listSpan = frame.Data().Allocate(std::max<std::size_t>(list.size(), 1u) * 4u, 16u);
                    if (!list.empty()) std::memcpy(listSpan.data, list.data(), list.size() * 4u);
                    const VkDeviceAddress valuesAddress = win.commands->Address(values.buffer, values.offset);
                    const VkDeviceAddress listAddress = win.commands->Address(listSpan.buffer, listSpan.offset);
                    at[24] = static_cast<std::uint32_t>(valuesAddress);
                    at[25] = static_cast<std::uint32_t>(valuesAddress >> 32u);
                    at[26] = static_cast<std::uint32_t>(listAddress);
                    at[27] = static_cast<std::uint32_t>(listAddress >> 32u);
                    at[28] = static_cast<std::uint32_t>(list.size());
                }
                return static_cast<std::uint32_t>(tablePrograms.size() - 1u);
            };
            for (std::size_t range = 0u; range < win.ranges; ++range) {
                if (win.resident.fromRecording[range] == 0u) continue;
                auto &entry = win.resident.ranges[range];
                const vk::ResidentWindow &window = *entry.window;
                const auto &recording = window.Recording(slot);
                const VkDeviceAddress arena = win.commands->Address(window.Buffer(slot), 0u);
                for (std::uint32_t part = 0u; part < window.Parts(); ++part) {
                    const std::vector<std::uint8_t> *included =
                            win.resident.bundles[entry.partGroup[part]]->Included(&window, part);
                    const std::uint32_t firstRun = window.PartRuns(part);
                    for (std::uint32_t run = firstRun; run < window.PartRuns(part + 1u); ++run) {
                        vk::ResidentCommands::Run out;
                        out.commands = arena + recording.runs[run].commands;
                        out.draws = entry.drawTable + 4u * vk::ResidentCommands::DrawWords * entry.runFirst[run];
                        out.drawCount = recording.runs[run].draws;
                        out.indexed = recording.runs[run].indexed;
                        // (In a bundle's set: every run, the GPU's
                        // commands; drawing: those the CPU may draw.)
                        out.inSet = included != nullptr && (*included)[run - firstRun] != 0u &&
                                window.RunDraws(run);
                        out.records = arena + recording.runs[run].records;
                        out.recordWords = recording.runs[run].recordBytes / 4u;
                        const std::uint32_t spanIndex = recording.runs[run].span;
                        out.programTable = programTable(recording.spans[spanIndex].program);
                        if (win.residentCounted) out.count = arena + window.CountOffset(slot, run);
                        // Its block: the window's start values, and its key's.
                        out.block = arena + recording.spans[spanIndex].offset;
                        out.blockBytes = recording.spans[spanIndex].bytes;
                        out.blockWritten = entry.writtenTable + 4u * entry.spanWritten[spanIndex];
                        const std::uint32_t key = spanIndex < entry.spanKey.size() ? entry.spanKey[spanIndex] : ~0u;
                        if (key != ~0u && win.resident.spanKeyInstance[key] != ~0u) out.blockKey = key;
                        runs.push_back(out);
                    }
                }
            }
            std::array<std::array<float, 4>, 6> gpuPlanes{};
            if (win.planes != nullptr) {
                for (std::size_t plane = 0u; plane < 6u; ++plane) {
                    for (unsigned axis = 0u; axis < 4u; ++axis) gpuPlanes[plane][axis] = (*win.planes)[plane][axis];
                }
            }
            VkDeviceAddress programTables = 0u;
            {
                const vk::RingSpan tables = gpu_->Vulkan().Current()->Data().Allocate(
                        std::max<std::size_t>(programWords.size(), 1u) * 4u, 16u);
                std::memcpy(tables.data, programWords.data(), programWords.size() * 4u);
                programTables = win.commands->Address(tables.buffer, tables.offset);
            }
            // The GPU's tests: this frame's mip levels, plane visibility,
            // branch rejections and the CPU's bits.
            VkDeviceAddress tests = 0u;
            if (win.gpuTests) {
                vk::Frame &frame = *gpu_->Vulkan().Current();
                const auto upload = [&](const void *bytes, std::size_t size) {
                    const vk::RingSpan span = frame.Data().Allocate(std::max<std::size_t>(size, 4u), 16u);
                    if (size != 0u) std::memcpy(span.data, bytes, size);
                    return win.commands->Address(span.buffer, span.offset);
                };
                const std::size_t sceneCount = scene_->instances.size();
                const bool planesKnown = win.planeVisibility != nullptr && win.planeVisibility->size() == sceneCount;
                const bool branchesKnown = win.branchRejected != nullptr && win.branchRejected->size() == sceneCount;
                const bool gpuItems = win.branchRejected == nullptr;
                const std::vector<std::uint8_t> none(branchesKnown || gpuItems ? 0u : sceneCount, 0u);
                // (The levels the window's instances draw at, as hotMipsActive picks them.)
                const bool mainLevels = win.context.pass.useMainMipLevels && !RecordingOffScene();
                const auto &windowLevels = mainLevels ? win.context.mips.main
                        : win.context.mips.waterCapture && !RecordingOffScene() ? *win.context.mips.waterCapture : win.context.mips.active;
                const VkDeviceAddress levels = upload(windowLevels.data(), windowLevels.size() * 4u);
                const VkDeviceAddress planeBytes = upload(planesKnown ? win.planeVisibility->data() : nullptr,
                                                          planesKnown ? sceneCount : 0u);
                const VkDeviceAddress branchBytes = upload(branchesKnown ? win.branchRejected->data() : none.data(),
                                                           gpuItems ? 0u : sceneCount);
                const VkDeviceAddress cpuBits = upload(win.resident.bits.data(), win.resident.bits.size() * 4u);
                std::uint32_t header[48] = {};
                const auto put = [&](std::size_t at, VkDeviceAddress address) {
                    header[at] = static_cast<std::uint32_t>(address);
                    header[at + 1u] = static_cast<std::uint32_t>(address >> 32u);
                };
                put(0u, win.resident.testEntries);
                put(2u, win.resident.testMips);
                put(4u, levels);
                put(6u, planeBytes);
                put(8u, branchBytes);
                put(10u, cpuBits);
                header[12] = static_cast<std::uint32_t>(windowLevels.size());
                header[13] = planesKnown ? 1u : 0u;
                if (gpuItems) {
                    // The items' results (written by the GPU before the
                    // commands): 1 rejected.
                    const vk::RingSpan results = frame.Data().Allocate(4u * std::max<std::uint32_t>(win.resident.items, 1u), 16u);
                    header[14] = 1u;
                    header[16] = win.resident.items;
                    put(18u, win.resident.testItems);
                    put(20u, win.resident.testItemPoses);
                    put(22u, win.commands->Address(results.buffer, results.offset));
                    std::memcpy(header + 24, win.context.camera.frustum.data(), 24u);
                    put(30u, win.resident.testParents);
                }
                // The fences' tables, their classes' maximum depths this
                // frame, the camera.
                std::vector<float> &depths = win.resident.fenceDepths;
                depths.assign(std::max<std::size_t>(win.resident.fenceFar.size(), 1u), 0.0f);
                for (std::size_t kind = 0u; kind < win.resident.fenceFar.size(); ++kind) {
                    depths[kind] = NativeVDepMipMaximum(win.resident.fenceFar[kind], win.context.mips.projectionFactor);
                }
                put(32u, win.resident.testFences);
                put(34u, win.resident.testFenceClasses);
                put(36u, upload(depths.data(), depths.size() * 4u));
                std::memcpy(header + 38, glm::value_ptr(win.context.camera.position), 12u);
                tests = upload(header, sizeof header);
            }
            // What the CPU wrote into the device arenas this frame, sent
            // before the commands.
            if (win.deviceArenas) {
                for (std::size_t range = 0u; range < win.ranges; ++range) {
                    const auto &window = win.resident.ranges[range].window;
                    if (!window) continue;
                    for (std::uint32_t slot = 0u; slot < vk::FramesInFlight; ++slot) {
                        if (vk::Arena *arena = window->SlotArena(slot)) win.commands->Upload(*arena);
                    }
                }
                if (win.resident.boxes) win.commands->Upload(*win.resident.boxes);
                if (win.resident.tests) win.commands->Upload(*win.resident.tests);
            }
            // The blocks' values by key (ResidentCommands' WriteBlock).
            VkDeviceAddress blockValues = 0u;
            {
                constexpr std::size_t KeyWords = 72u;
                const std::size_t keys = win.resident.spanKeyValues.size();
                const vk::RingSpan span =
                        gpu_->Vulkan().Current()->Data().Allocate(std::max<std::size_t>(keys, 1u) * KeyWords * 4u, 16u);
                auto *words = reinterpret_cast<std::uint32_t *>(span.data);
                std::memset(words, 0, std::max<std::size_t>(keys, 1u) * KeyWords * 4u);
                for (std::size_t key = 0u; key < keys; ++key) {
                    if (win.resident.spanKeyValid[key] == 0u) continue;
                    const ResidentSpanValues &values = win.resident.spanKeyValues[key];
                    std::uint32_t *out = words + key * KeyWords;
                    out[0] = values.set;
                    std::memcpy(out + 4, values.cameraPosition.data(), 12u);
                    std::memcpy(out + 8, values.waterReflection.data(), 48u);
                    std::memcpy(out + 20, values.waterRefraction.data(), 48u);
                    std::memcpy(out + 32, values.viewProjection.data(), 64u);
                    std::memcpy(out + 48, values.tunnelEye.data(), 12u);
                    std::memcpy(out + 52, values.vdepViewProjection.data(), 64u);
                }
                blockValues = win.commands->Address(span.buffer, span.offset);
            }
            win.commands->Write(runs, win.commands->Address(win.resident.boxes->Handle(), 0u), win.resident.bits, gpuPlanes,
                            win.planes != nullptr ? ResidentBoxMargin : 1.0e30f, win.frameValues, programTables, blockValues,
                            tests,
                            win.resident.verify.frame == frameNumber ? win.master.size() : 0u,
                            win.gpuTests && win.branchRejected == nullptr ? win.resident.items : 0u);

            const std::uint32_t missing = win.commands->Missing();
            if (missing != 0u && missing != ~0u) {
                std::fprintf(stderr, "resident: %u visible draws outside the recorded set\n", missing);
                if (residentStrict) std::abort();
                NoteResidentFailure("visible draws outside the recorded set");
            }
        }
    }
}

// The window's ranges drawn in order (by instance where `order` is set),
// with the boundaries the frame thread draws between them; the state the
// window's last draw left made the main state's.
void Renderer::DrawResidentRanges(ResidentWindowRun &win) {
    vk::Pass &pass = *win.windowPass;
    // In `order`: each instance's runs alone, into segments of the pass;
    // boundaries by the frame thread between them, after the values the
    // instance drawn before them left.
    const bool ordered = win.order != nullptr;
    // (Without boundaries: in slices, each a segment, on the workers.)
    bool orderedBoundaries = false;
    win.resident.orderedDrawn.clear();
    if (ordered) {
        for (const std::uint32_t at : *win.order) {
            if (ResidentExactKept(win, at) != 2u) continue;
            if (win.resident.boundaryOf[at] != ~0u) orderedBoundaries = true;
            else if (win.resident.firstDraw[at] != ~0u) win.resident.orderedDrawn.push_back(at);
        }
    }
    constexpr std::size_t OrderedSlice = 96u;
    if (ordered && !orderedBoundaries) {
        win.main.RecordInto(nullptr);
        const std::size_t slices = (win.resident.orderedDrawn.size() + OrderedSlice - 1u) / OrderedSlice;
        const std::vector<vk::Recorder *> segments = pass.Segments(static_cast<std::uint32_t>(slices));
        win.context.scheduler.Chunks(win.resident.orderedDrawn.size(), OrderedSlice, [&](std::size_t slice, std::size_t first, std::size_t last) {
            for (std::size_t at = first; at < last; ++at) DrawResidentOrdered(win, *segments[slice], win.resident.orderedDrawn[at]);
            segments[slice]->Finish();
        });
        win.lastRecorded = win.resident.orderedDrawn.empty() ? nullptr : win.master[win.resident.orderedDrawn.back()];
    } else if (ordered) {
        vk::Recorder *segment = nullptr;
        const Instance *previous = nullptr;
        bool lastByCode = false;
        for (const std::uint32_t at : *win.order) {
            if (ResidentExactKept(win, at) != 2u) continue;
            if (win.resident.boundaryOf[at] != ~0u) {
                if (segment != nullptr) {
                    segment->Finish();
                    segment = nullptr;
                }
                // Its code sees the values the instance drawn before it
                // left, as when drawn in order by one state.
                RestartResidentMain(win);
                if (previous != nullptr) {
                    const WorldPacket &packet = (*win.packets)[static_cast<std::size_t>(previous - scene_->instances.data())];
                    WorldDynamicValues values;
                    if (EvaluateInstanceDynamics(win.context, packet, values)) {
                        for (const auto &captureDraw : packet.draws) {
                            if (captureDraw.end) {
                                win.main.ReplayEnd(captureDraw);
                                continue;
                            }
                            win.main.ReplayWithoutDraw(captureDraw,
                                                   [&](vk::DrawState &into) { ApplyInstanceDynamics(into, values); });
                        }
                    }
                }
                win.mainMoved = true;
                win.main.RecordInto(nullptr);
                BindStreams(win.main, true);
                win.main.Batch(InstanceRecording::WorldBatching());
                DrawInstance(*win.master[at], win.main, win.context);
                win.main.Batch(false);
                BindStreams(win.main, false);
                win.main.RecordInto(nullptr);
                previous = nullptr;
                lastByCode = true;
                continue;
            }
            if (win.resident.firstDraw[at] == ~0u) continue;
            if (segment == nullptr) {
                win.main.RecordInto(nullptr);
                segment = &pass.Segment();
            }
            DrawResidentOrdered(win, *segment, at);
            previous = win.master[at];
            lastByCode = false;
        }
        if (segment != nullptr) segment->Finish();
        win.lastRecorded = lastByCode ? nullptr : previous;
    }
    for (std::size_t range = 0u; range < win.ranges && !ordered; ++range) {
        if (win.resident.fromRecording[range] == 0u) continue;
        auto &entry = win.resident.ranges[range];
        vk::ResidentWindow &window = *entry.window;
        for (std::uint32_t part = 0u; part < window.Parts(); ++part) {
            const std::uint32_t group = entry.partGroup[part];
            if (win.resident.groups[group].front().window == &window && win.resident.groups[group].front().part == part) {
                win.main.RecordInto(nullptr);
                pass.Execute(win.resident.bundleCommands[group]);
            }
            if (part < entry.boundaries.size() && entry.boundaryDrawn[part] != 0u) {
                const auto boundaryStart = std::chrono::steady_clock::now();
                ++win.boundariesDrawn;
                // Its code sees the values the instance drawn before it
                // left, as when drawn in order by one state.
                const Instance *before = entry.boundaryAfter[part] != win.fromBefore ? entry.boundaryAfter[part]
                        : win.gpuCommands ? ResidentLastBefore(win, range) : win.lastRecorded;
                if (before != nullptr) {
                    RestartResidentMain(win);
                    const WorldPacket &packet = (*win.packets)[static_cast<std::size_t>(before - scene_->instances.data())];
                    WorldDynamicValues values;
                    if (EvaluateInstanceDynamics(win.context, packet, values)) {
                        for (const auto &captureDraw : packet.draws) {
                            if (captureDraw.end) {
                                win.main.ReplayEnd(captureDraw);
                                continue;
                            }
                            win.main.ReplayWithoutDraw(captureDraw,
                                                   [&](vk::DrawState &into) { ApplyInstanceDynamics(into, values); });
                        }
                    }
                }
                win.mainMoved = true;
                win.main.RecordInto(nullptr);
                BindStreams(win.main, true);
                win.main.Batch(InstanceRecording::WorldBatching());
                DrawInstance(scene_->instances[entry.boundaries[part]], win.main, win.context);
                win.main.Batch(false);
                BindStreams(win.main, false);
                win.boundaryTime += std::chrono::steady_clock::now() - boundaryStart;
            }
        }
        if (entry.lastRecorded != win.fromBefore) win.lastRecorded = entry.lastRecorded;
        win.main.RecordInto(nullptr);
    }
    win.dt6 = std::chrono::steady_clock::now();
    if (win.gpuCommands && !ordered) win.lastRecorded = ResidentLastBefore(win, win.ranges);
    // Later draws see the state the window's last draw left, as drawing
    // its instances in order by one state leaves it.
    if (win.lastRecorded != nullptr) {
        RestartResidentMain(win);
        const WorldPacket &packet = (*win.packets)[static_cast<std::size_t>(win.lastRecorded - scene_->instances.data())];
        WorldDynamicValues values;
        if (EvaluateInstanceDynamics(win.context, packet, values)) {
            vk::DrawState &after = gpu_->Snapshot();
            after.CopyStateFrom(win.main);
            BindStreams(after, true);
            for (const auto &captureDraw : packet.draws) {
                if (captureDraw.end) {
                    after.ReplayEnd(captureDraw);
                    continue;
                }
                after.ReplayWithoutDraw(captureDraw, [&](vk::DrawState &into) { ApplyInstanceDynamics(into, values); });
            }
            BindStreams(after, false);
            win.main.AdoptStateFrom(after);
        }
    }
}

// The window's counts and step times in the frame's profile.
void Renderer::ProfileResidentWindow(ResidentWindowRun &win) {
    if (win.context.profile != nullptr) {
        win.context.profile->Count("resident ranges", static_cast<long>(win.rangesDrawn));
        win.context.profile->Count("ranges recorded", static_cast<long>(win.recordedNow));
        // The recordings' runs and commands, and those drawing.
        std::array<std::uint64_t, 4> fs{};
        for (std::size_t range = 0u; range < win.ranges; ++range) {
            if (win.resident.fromRecording[range] == 0u) continue;
            const auto one = win.resident.ranges[range].window->FrameStats();
            for (std::size_t item = 0u; item < fs.size(); ++item) fs[item] += one[item];
        }
        win.context.profile->Count("runs drawing", static_cast<long>(fs[0]));
        win.context.profile->Count("runs", static_cast<long>(fs[1]));
        win.context.profile->Count("commands drawing", static_cast<long>(fs[2]));
        win.context.profile->Count("commands", static_cast<long>(fs[3]));
        long bundleRuns = 0, bundleRecordings = 0;
        for (const auto &bundle : win.resident.bundles) {
            bundleRuns += static_cast<long>(bundle->Runs());
            bundleRecordings += static_cast<long>(bundle->Recordings());
        }
        win.context.profile->Count("bundles", static_cast<long>(win.resident.bundles.size()));
        win.context.profile->Count("bundle runs", bundleRuns);
        // (Since the bundles were made: the mean over a report rises
        // by the report's re-records.)
        win.context.profile->Count("bundle recordings so far", bundleRecordings);
        win.context.profile->Count("gpu commands", win.gpuCommands ? 1 : 0);
        // Where the window's frame-thread time goes.
        const auto us = [](auto a, auto c) { return static_cast<long>(std::chrono::duration_cast<std::chrono::microseconds>(c - a).count()); };
        const auto dt7 = std::chrono::steady_clock::now();
        win.context.profile->Count("us kept", us(win.dt0, win.dt1));
        win.context.profile->Count("us setup", us(win.dt1, win.dt2));
        win.context.profile->Count("us candidates", us(win.dt2, win.dt3));
        win.context.profile->Count("us dynamics", us(win.dt3, win.dt4));
        win.context.profile->Count("us ranges", us(win.dt4, win.dt5));
        win.context.profile->Count("us draw", us(win.dt5, win.dt6));
        win.context.profile->Count("by code", win.boundariesDrawn);
        win.context.profile->Count("us by code", static_cast<long>(std::chrono::duration_cast<std::chrono::microseconds>(win.boundaryTime).count()));
        win.context.profile->Count("us after", us(win.dt6, dt7));
        win.context.profile->Count("gpu runs", win.gpuCommands ? static_cast<long>(win.resident.gpuRuns.size()) : 0);
        win.context.profile->Count("gpu items", win.gpuCommands ? static_cast<long>(win.resident.items) : 0);
        win.context.profile->Count("cpu tested", static_cast<long>(win.resident.cpuTested.size()));
        win.context.profile->Count("fences", static_cast<long>(win.resident.fences));

        if (win.gpuCommands) {
            // (The instances the CPU poses that may draw.)
            long cpuValues = 0;
            for (std::size_t range = 0u; range < win.ranges; ++range) {
                if (win.resident.fromRecording[range] == 0u) continue;
                for (const std::uint32_t index : win.resident.ranges[range].cpuValued) cpuValues += ResidentCandidate(win, index);
            }
            win.context.profile->Count("cpu values", cpuValues);
        }
        win.context.profile->Count("bundle runs", bundleRuns);
        win.context.profile->Count("bundle recordings", bundleRecordings);
    }
}

// A resident window: its instances drawn from the recordings of its ranges
// (recorded again where they no longer cover what draws), the instances
// between their parts by the frame thread; without packets or recordings,
// every visible instance by its code.
void Renderer::DrawResidentWindow(ResidentWindowRun &win) {
    StartResidentWindow(win);
    if (win.order != nullptr && (win.packets == nullptr || !resident_.choice.on || win.commands == nullptr)) {
        DrawResidentInOrder(win);
        return;
    }
    if (win.packets == nullptr || !resident_.choice.on) {
        if (DrawGameWindow(win)) return;
        lists_.drawFrameLists.visibleInstances.clear();
        for (std::size_t index = 0u; index < win.master.size(); ++index) {
            if (ResidentExactKept(win, index) != 0u) lists_.drawFrameLists.visibleInstances.push_back(win.master[index]);
        }
        DrawInstances(win.context, lists_.drawFrameLists.visibleInstances);
        return;
    }
    ResetResidentRecordings(win);
    CheckResidentVerification(win);
    RecordResidentRanges(win);
    if (win.rangesDrawn != win.ranges && win.order != nullptr) {
        NoteResidentFailure("ranges not drawn from their recordings");
        RestartResidentMain(win);
        win.main.RecordInto(nullptr);
        DrawResidentInOrder(win);
        return;
    }
    if (win.rangesDrawn != win.ranges) {
        NoteResidentFailure("ranges not drawn from their recordings");
        RestartResidentMain(win);
        lists_.drawFrameLists.visibleInstances.clear();
        for (std::size_t index = 0u; index < win.master.size(); ++index) {
            if (ResidentExactKept(win, index) != 0u) lists_.drawFrameLists.visibleInstances.push_back(win.master[index]);
        }
        win.main.RecordInto(nullptr);
        DrawInstances(win.context, lists_.drawFrameLists.visibleInstances);
        return;
    }
    VerifyResidentWindow(win);
    PrepareResidentRangeCommands(win);
    DrawResidentBundles(win);
    DrawResidentRanges(win);
    ProfileResidentWindow(win);
}

// A window (DrawResidentWindow); its failure (a lost device apart) noted
// and its visible instances drawn by their packets instead.
void Renderer::DrawResidentMain(ResidentWindowFrame &frame, ResidentMain &resident, vk::DrawState &main,
                                std::uint64_t masterVersion, vk::ResidentCommands *commands, bool testsOnGpu,
                                const std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> &master,
                                InstanceTest visible, InstanceTest visibleButBox, InstanceTest boxed, bool fencesCulled,
                                const std::array<glm::vec4, 6u> *planes, const std::vector<std::uint8_t> *planeVisibility,
                                const std::vector<std::uint8_t> *branchRejected,
                                const std::vector<std::uint32_t> *order) {
    const FrameContext &context = frame.context;
    const auto &windowProjection = context.pass.water.viewProjection != nullptr ? context.pass.water.capture->nativeProjection
            : context.pass.vdepCapture ? context.nativeVdepProjection : context.camera.nativeProjection;
    ResidentWindowRun win{frame, context, resident, main, masterVersion, commands, testsOnGpu, master,
                          visible, visibleButBox, boxed, fencesCulled, planes, planeVisibility, branchRejected, order,
                          lists_.drawFrameLists.visibleKept, windowProjection,
                          context.pass.water.viewProjection != nullptr ? *context.pass.water.view : context.camera.view,
                          context.pass.water.cameraPosition != nullptr ? *context.pass.water.cameraPosition
                                                                       : context.camera.position};
    try {
        DrawResidentWindow(win);
    } catch (const vk::DeviceLost &) {
        throw;
    } catch (const std::exception &failure) {
        std::fprintf(stderr, "resident: %s\n", failure.what());
        NoteResidentFailure(failure.what());
        main.RecordInto(nullptr);
        lists_.drawFrameLists.visibleInstances.clear();
        if (order != nullptr) {
            for (const std::uint32_t at : *order) {
                if (visible(*master[at]) && frame.context.visibility.DrawEligible(*master[at])) lists_.drawFrameLists.visibleInstances.push_back(master[at]);
            }
        } else {
            for (const auto *instance : master) {
                if (visible(*instance) && frame.context.visibility.DrawEligible(*instance)) lists_.drawFrameLists.visibleInstances.push_back(instance);
            }
        }
        DrawInstances(frame.context, lists_.drawFrameLists.visibleInstances);
    }
}

}  // namespace foreverviewer
