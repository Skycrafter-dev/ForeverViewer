#include "app/viewer/game_batch.h"
#include "app/viewer/renderer_resident_window.h"
#include "app/viewer/authored_stream_pull.h"
#include "app/viewer/draw/instance_recording.h"
#include "app/viewer/draw/world_vertex_layout.h"
#include "app/viewer/draw_profile.h"
#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_clock.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/frame_scheduler.h"
#include "app/viewer/frame/instance_poses.h"
#include "app/viewer/frame/instance_visibility.h"
#include "app/viewer/frame/mip_selection.h"
#include "app/viewer/frame/sub_visual_animation.h"
#include "app/viewer/hud_timer.h"
#include "app/viewer/instance_derived_values.h"
#include "app/viewer/native_camera_projection.h"
#include "app/viewer/native_cloud_light_occ.h"
#include "app/viewer/native_screen_texture.h"
#include "app/viewer/native_shader_uv.h"
#include "app/viewer/native_visual_projection.h"
#include "app/viewer/native_water_eye.h"
#include "app/viewer/native_world_specular.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/renderer_vehicle_shadows.h"
#include "app/viewer/renderer_water_capture.h"
#include "app/viewer/standalone_lightmap_baker.h"
#include "app/viewer/vdep_fence.h"
#include "app/viewer/world_fog.h"
#include "app/viewer/world_light_binding.h"
#include "app/viewer/world_packets.h"

#include <mutex>
#include <map>
#include <chrono>
#if !defined(_WIN32)
#include <dlfcn.h>
#endif
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <optional>
#include <type_traits>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <unordered_map>
#include <unordered_set>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

bool Renderer::DrawNeedsFrameThread(const FrameContext &frame, const sandbox::PhysicsSandboxRenderInstance &instance) const {
static const bool vehicleDrawsOnFrameThread =
        std::getenv("FOREVERVIEWER_VEHICLE_DRAWS_ON_FRAME_THREAD") != nullptr;
    if (instance.dynamicVehicle && vehicleDrawsOnFrameThread) return true;
    // Authored shaders draw in the scene's color pass (not in captures,
    // fog, headlight or deferred pre-passes): elsewhere their materials
    // take the world program, drawn anywhere.
    // The pre-pass and the water fog pass through the game's programs draw
    // every instance on it.
    static const bool authoredWorld = true;
    // (The fog passes are made by the first fog draw.)
    if (frame.pass.water.fogPass && authoredWorld && !water_.fogPassesTried) return true;
    if (!(frame.pass.mainSceneColor || frame.pass.water.capture != nullptr) || headlightPassActive_ ||
            deferred_.prepassActive)
        return false;
    const std::uint8_t needs = instance.materialIndex < materials_.drawsOnFrameThread.size()
            ? materials_.drawsOnFrameThread[instance.materialIndex] : 0u;
    // Vehicles take the authored passes only with the game's programs.
    return (instance.dynamicVehicle && !authoredWorld ? needs & 1u : needs) != 0u;
}


void Renderer::BindStreams(vk::DrawState &state, bool bind) {
    if (worldProgram_.drawDataBindings[1] < 0 || worldProgram_.drawDataBindings[2] < 0) return;
    streamBlocksBound = bind;
    state.StorageBuffer(static_cast<std::uint32_t>(worldProgram_.drawDataBindings[1]),
                        bind ? gpu_->Handle(geometry_.worldVertexPrelightBuffer) : VkBuffer{VK_NULL_HANDLE});
    state.StorageBuffer(static_cast<std::uint32_t>(worldProgram_.drawDataBindings[2]),
                        bind ? gpu_->Handle(worldPacked_.positionBuffer) : VkBuffer{VK_NULL_HANDLE});
}

void Renderer::PackedMerges(const FrameContext &frame, bool &prepassMerges, bool &colourMerges,
                            bool &captureMerges) const {
    // Only in the passes whose draws merge them: the scene's colour pass
    // (a material with its game programs' pass) and the depth pre-pass.
    prepassMerges = deferred_.prepassActive && deferred_.stdGpuMode != 0u;
    // (And the captures' colour passes: a member the capture omits keeps
    // its group from drawing whole.)
    captureMerges = frame.pass.water.capture != nullptr && !frame.pass.water.stencilMask &&
            !frame.pass.water.fogPass && !deferred_.prepassActive && !headlightPassActive_;
    colourMerges = (frame.pass.mainSceneColor && !deferred_.prepassActive && !frame.pass.water.fogPass &&
            !headlightPassActive_ && frame.pass.water.capture == nullptr) || captureMerges;
}

void Renderer::ChooseWindowPackedDraws(const FrameContext &frame, ResidentWindowRun &win, GameWindow &window) {
    const std::uint64_t packedList = ++packedDraws_.list;
    bool prepassMerges = false, colourMerges = false, captureMerges = false;
    PackedMerges(frame, prepassMerges, colourMerges, captureMerges);
    if (packedDraws_.groups.empty() || !(prepassMerges || colourMerges)) return;
    // Its groups' members in its master list's order, made once a list.
    if (window.packedVersion != win.masterVersion || window.packedFirst.empty()) {
        window.packedVersion = win.masterVersion;
        std::vector<std::vector<std::uint32_t>> members(packedDraws_.groups.size());
        window.packedGroups.clear();
        for (std::size_t index = 0u; index < win.master.size(); ++index) {
            const auto scene = static_cast<std::size_t>(win.master[index] - scene_->instances.data());
            if (scene >= packedDraws_.instanceGroup.size() || packedDraws_.instanceGroup[scene] < 0) continue;
            const auto group = static_cast<std::size_t>(packedDraws_.instanceGroup[scene]);
            if (members[group].empty()) window.packedGroups.push_back(static_cast<std::uint32_t>(group));
            members[group].push_back(static_cast<std::uint32_t>(index));
        }
        window.packedFirst.assign(1u, 0u);
        window.packedMembers.clear();
        for (const std::uint32_t group : window.packedGroups) {
            window.packedMembers.insert(window.packedMembers.end(), members[group].begin(), members[group].end());
            window.packedFirst.push_back(static_cast<std::uint32_t>(window.packedMembers.size()));
        }
    }
    // Each group's leader (its first visible member in the list), then
    // whether it draws whole: each group reads its members and writes its
    // own entries.
    frame.scheduler.Chunks(window.packedGroups.size(), 64u, [&](std::size_t, std::size_t first, std::size_t last) {
        for (std::size_t at = first; at < last; ++at) {
            const std::uint32_t group = window.packedGroups[at];
            std::uint32_t leader = ~0u;
            for (std::uint32_t member = window.packedFirst[at]; member < window.packedFirst[at + 1u]; ++member)
                if (ResidentExactKept(win, window.packedMembers[member]) != 0u) {
                    leader = window.packedMembers[member];
                    break;
                }
            if (leader == ~0u) continue;
            const auto *instance = win.master[leader];
            packedDraws_.counted[group] = packedList;
            packedDraws_.leader[group] = static_cast<std::uint32_t>(instance - scene_->instances.data());
            if (colourMerges) {
                const auto material = instance->materialIndex;
                const bool pass = material < materials_.authoredWorld.size() && materials_.authoredWorld[material];
                const bool prelit = material < materials_.authoredWorldPrelit.size() && materials_.authoredWorldPrelit[material];
                if (!pass || (prelit && (packedDraws_.groups[group].prelightOffset == std::numeric_limits<std::size_t>::max() ||
                                         packedDraws_.prelightBuffer == 0u)))
                    continue;
            }
            bool whole = true;
            for (const auto member : packedDraws_.groups[group].members)
                if (!frame.visibility.DrawEligible(scene_->instances[member]) ||
                        (captureMerges && CaptureOmits(scene_->instances[member], frame.pass.water, nullptr))) {
                    whole = false;
                    break;
                }
            if (whole) packedDraws_.whole[group] = packedList;
        }
    });
}

void Renderer::ChoosePackedDraws(const FrameContext &frame,
                                 const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &instances) {
    const std::uint64_t packedList = ++packedDraws_.list;
    bool prepassMerges = false, colourMerges = false, captureMerges = false;
    PackedMerges(frame, prepassMerges, colourMerges, captureMerges);
    if (!packedDraws_.groups.empty() && (prepassMerges || colourMerges)) {
        // Each group's leader (its first member in the list), then whether
        // it draws whole, on the workers (each group's test reads its
        // members alone and writes its own entry).
        std::vector<std::uint32_t> &candidates = packedDraws_.candidates;
        candidates.clear();
        for (const auto *instance : instances) {
            const auto index = static_cast<std::size_t>(instance - scene_->instances.data());
            if (index >= packedDraws_.instanceGroup.size() || packedDraws_.instanceGroup[index] < 0) continue;
            const auto group = static_cast<std::size_t>(packedDraws_.instanceGroup[index]);
            if (packedDraws_.counted[group] == packedList) continue;
            packedDraws_.counted[group] = packedList;
            packedDraws_.leader[group] = static_cast<std::uint32_t>(index);
            if (colourMerges) {
                const auto material = instance->materialIndex;
                const bool pass = material < materials_.authoredWorld.size() && materials_.authoredWorld[material];
                const bool prelit = material < materials_.authoredWorldPrelit.size() && materials_.authoredWorldPrelit[material];
                if (!pass || (prelit && (packedDraws_.groups[group].prelightOffset == std::numeric_limits<std::size_t>::max() ||
                                         packedDraws_.prelightBuffer == 0u)))
                    continue;
            }
            candidates.push_back(static_cast<std::uint32_t>(group));
        }
        const auto test = [&](std::size_t first, std::size_t last) {
            for (std::size_t at = first; at < last; ++at) {
                const std::uint32_t group = candidates[at];
                bool whole = true;
                for (const auto member : packedDraws_.groups[group].members)
                    if (!frame.visibility.DrawEligible(scene_->instances[member]) ||
                            (captureMerges && CaptureOmits(scene_->instances[member], frame.pass.water, nullptr))) {
                        whole = false;
                        break;
                    }
                if (whole) packedDraws_.whole[group] = packedList;
            }
        };
        if (candidates.size() >= 256u)
            frame.scheduler.Chunks(candidates.size(), 64u, [&](std::size_t, std::size_t first, std::size_t last) { test(first, last); });
        else
            test(0u, candidates.size());
    }
}

// (`minimumChunk`: the fewest draws a worker's chunk takes; lower for
// windows whose draws cost much each.)
namespace {
// FOREVERVIEWER_TRACE_DRAW_LISTS: DrawInstances' time per call site.
thread_local const void *drawListSite = nullptr;
struct DrawListSiteTimes {
    std::mutex mutex;
    std::map<const void *, std::array<double, 3>> sites;  // calls, instances, ms
    std::uint64_t frames = 0u;
};
DrawListSiteTimes &DrawListSites() {
    static DrawListSiteTimes times;
    return times;
}
}  // namespace

void Renderer::DrawInstancesAfter(const FrameContext &frame,
                                  const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &instances,
                                  FunctionRef<void(vk::DrawState &, const sandbox::PhysicsSandboxRenderInstance &)> beforeEach,
                                  std::size_t minimumChunkDraws) {
    static const bool traceSites = std::getenv("FOREVERVIEWER_TRACE_DRAW_LISTS") != nullptr;
    struct SiteTimer {
        bool on;
        const void *site;
        std::size_t count;
        std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        ~SiteTimer() {
            if (!on) return;
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            DrawListSiteTimes &times = DrawListSites();
            std::lock_guard<std::mutex> lock(times.mutex);
            auto &t = times.sites[site];
            t[0] += 1.0;
            t[1] += static_cast<double>(count);
            t[2] += ms;
        }
    } siteTimer{traceSites, drawListSite != nullptr ? drawListSite : __builtin_return_address(0), instances.size()};
    drawListSite = nullptr;
    const std::size_t minimumChunk = minimumChunkDraws != 0u ? minimumChunkDraws : InstanceRecording::MinimumChunkDraws;
    vk::DrawState &main = MainState();
    // (A game window chose its list's packed draws already.)
    if (!packedChosen_) ChoosePackedDraws(frame, instances);
    // (The depth pre-pass's draws: in any order.)
    const bool prepassMerges = deferred_.prepassActive && deferred_.stdGpuMode != 0u;
    if (frame.profile != nullptr && InstanceRecording::InstanceStats()) {
        // Diagnostic: the window's distinct mesh+material pairs.
        thread_local std::unordered_set<std::uint64_t> pairs;
        pairs.clear();
        for (const auto *instance : instances) {
            pairs.insert((static_cast<std::uint64_t>(instance->meshIndex) << 32u) | instance->materialIndex);
        }
        frame.profile->Count("imeshmat", static_cast<long>(pairs.size()));
    }
    // Water stencil masks draw through the frame thread's state.
    if (!drawWorkers_ || frame.pass.water.stencilMask || instances.size() < std::min(InstanceRecording::MinimumRecordedDraws, minimumChunk)) {
        BindStreams(main, true);
        main.Batch(true);
        std::optional<NativeWorldResources::Scope> engine;
        if (nativeWorldResources_) engine.emplace(nativeWorldResources_->Enter());
        {
            const GameBatchScope batchScope(main, prepassMerges);
            for (const auto *instance : instances) {
                beforeEach(main, *instance);
                DrawInstance(*instance, main, frame);
            }
        }
        main.Batch(false);
        BindStreams(main, false);
        if (frame.profile != nullptr) frame.profile->Count("draws", static_cast<long>(instances.size()));
        return;
    }
    const std::size_t chunkDraws = std::max<std::size_t>(
            (instances.size() + InstanceRecording::ChunksPerThread * drawWorkers_->Threads() - 1u) /
                    (InstanceRecording::ChunksPerThread * drawWorkers_->Threads()),
            minimumChunk);
    frame.recording.chunks.clear();
    for (std::size_t index = 0u; index < instances.size();) {
        InstanceRecording::DrawChunk chunk{index, index, DrawNeedsFrameThread(frame, *instances[index])};
        while (chunk.last < instances.size() && chunk.last - chunk.first < chunkDraws &&
               DrawNeedsFrameThread(frame, *instances[chunk.last]) == chunk.frameThread) {
            ++chunk.last;
        }
        frame.recording.chunks.push_back(chunk);
        index = chunk.last;
    }
    vk::Pass &pass = gpu_->EnsurePass();
    // The pass's GPU cull (Gpu::CullNextPass before it began), against
    // each draw's own clip matrix: the view gives the target's size and
    // a pixel of margin for the subpixel origin the shader adds.
    vk::CullPass *const cullPass = frame.worldGpuCulling ? gpu_->CurrentCullPass() : nullptr;
    std::uint32_t cullView = 0u;
    if (cullPass != nullptr) {
        vk::CullView view;
        // The pass's size: a target's own size fields may be unset.
        const vk::PassTarget &target = pass.Target();
        view.viewport = {0.0f, 0.0f, static_cast<float>(target.width), static_cast<float>(target.height)};
        view.marginPixels = 1.0f;
        view.depthPlanes = false;
        cullView = gpu_->Culling().View(cullPass, view);
    }
    const std::vector<vk::Recorder *> segments = pass.Segments(static_cast<std::uint32_t>(frame.recording.chunks.size()));
    if (frame.profile != nullptr) {
        frame.profile->Count("chunks", static_cast<long>(frame.recording.chunks.size()));
        long frameThreadChunks = 0;
        for (const InstanceRecording::DrawChunk &chunk : frame.recording.chunks) frameThreadChunks += chunk.frameThread ? 1 : 0;
        frame.profile->Count("frame-thread chunks", frameThreadChunks);
    }
    // The frame thread records its chunks through main while the workers
    // run; they start from a snapshot of main as the window begins.
    const bool frameThreadChunks = std::any_of(frame.recording.chunks.begin(), frame.recording.chunks.end(),
                                               [](const InstanceRecording::DrawChunk &chunk) { return chunk.frameThread; });
    vk::DrawState *start = &main;
    if (frameThreadChunks) {
        start = &gpu_->Snapshot();
        start->SnapshotOf(main);
    }
    // The state the window's last chunk left, when a worker drew it.
    vk::DrawState *lastChunkState = nullptr;
    drawWorkers_->Run(frame.recording.chunks.size(), [&](std::size_t index) {
        const InstanceRecording::DrawChunk &chunk = frame.recording.chunks[index];
        if (chunk.frameThread) return;
        vk::DrawState &ds = gpu_->Worker(vk::Context::ThreadSlot());
        if (index + 1u == frame.recording.chunks.size()) lastChunkState = &ds;
        ds.CopyStateFrom(*start);
        ds.RecordInto(segments[index]);
        BindStreams(ds, true);
        ds.Batch(true);
        ds.CullInto(cullPass != nullptr ? &gpu_->Culling() : nullptr, cullPass, cullView);
        // (The game's programs' draws enter the engine's resources once for
        // the chunk, not each.)
        std::optional<NativeWorldResources::Scope> engine;
        if (nativeWorldResources_) engine.emplace(nativeWorldResources_->Enter());
        // (The depth pre-pass's draws give the same depths in any order.)
        std::optional<GameBatchScope> batchScope(std::in_place, ds, prepassMerges);
        for (std::size_t draw = chunk.first; draw < chunk.last; ++draw) {
            const auto &instance = *instances[draw];
            beforeEach(ds, instance);
            DrawInstance(instance, ds, frame);
        }
        batchScope.reset();
        ds.Batch(false);
        ds.CullInto(nullptr, nullptr);
        ds.Bounds({}, {}, 0u);
        BindStreams(ds, false);
        ds.RecordInto(nullptr);
    });
    {
        // The workers finish before anything leaves this scope.
        RenderWorkers::Joined joined(*drawWorkers_);
        for (std::size_t index = 0u; index < frame.recording.chunks.size(); ++index) {
            const InstanceRecording::DrawChunk &chunk = frame.recording.chunks[index];
            if (!chunk.frameThread) continue;
            main.RecordInto(segments[index]);
            BindStreams(main, true);
            main.Batch(true);
            main.CullInto(cullPass != nullptr ? &gpu_->Culling() : nullptr, cullPass, cullView);
            std::optional<NativeWorldResources::Scope> engine;
            if (nativeWorldResources_) engine.emplace(nativeWorldResources_->Enter());
            {
                const GameBatchScope batchScope(main, prepassMerges);
                for (std::size_t draw = chunk.first; draw < chunk.last; ++draw) {
                    beforeEach(main, *instances[draw]);
                    DrawInstance(*instances[draw], main, frame);
                }
            }
            main.Batch(false);
            main.CullInto(nullptr, nullptr);
            main.Bounds({}, {}, 0u);
            BindStreams(main, false);
        }
        drawWorkers_->WaitAllWhile([&] { return frame.recording.scheduler.RunSideWork(); });
    }
    // Later draws see the state the window's draws left, as when the
    // frame thread draws them all (GL's state carries over).
    if (lastChunkState != nullptr) main.AdoptStateFrom(*lastChunkState);
    // Later draws take a segment after these.
    main.RecordInto(nullptr);
    if (frame.profile != nullptr) frame.profile->Count("draws", static_cast<long>(instances.size()));
}

// Draws instances in order (DrawInstancesAfter with nothing before each).

void Renderer::DrawInstances(const FrameContext &frame,
                             const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &instances) {
    drawListSite = __builtin_return_address(0);
    DrawInstancesAfter(frame, instances, [](vk::DrawState &, const sandbox::PhysicsSandboxRenderInstance &) {});
    drawListSite = nullptr;
}

void Renderer::ReportDrawListSites() {
    static const bool trace = std::getenv("FOREVERVIEWER_TRACE_DRAW_LISTS") != nullptr;
    if (!trace) return;
    DrawListSiteTimes &times = DrawListSites();
    std::lock_guard<std::mutex> lock(times.mutex);
    if (++times.frames % 100u != 0u) return;
#if !defined(_WIN32)
    Dl_info info{};
#endif
    std::vector<std::pair<double, const void *>> order;
    for (const auto &[site, t] : times.sites) order.push_back({t[2], site});
    std::sort(order.rbegin(), order.rend());
    for (const auto &[ms, site] : order) {
        const auto &t = times.sites[site];
        std::uintptr_t offset = reinterpret_cast<std::uintptr_t>(site);
#if !defined(_WIN32)
        if (dladdr(site, &info) != 0 && info.dli_fbase != nullptr) offset -= reinterpret_cast<std::uintptr_t>(info.dli_fbase);
#endif
        std::fprintf(stderr, "draw-list site 0x%zx: %.1f calls %.0f instances %.3f ms per frame\n", static_cast<std::size_t>(offset),
                     t[0] / 100.0, t[1] / 100.0, t[2] / 100.0);
    }
    times.sites.clear();
}

// Draws the instances of `master` that `visible` keeps, in order, as
// DrawInstancesAfter does. Big lists (the main opaque one) are tested by the
// workers in slices: `visible` must be safe to call from several threads.
void Renderer::DrawVisibleAfter(const FrameContext &frame, const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &master,
                                FunctionRef<bool(const sandbox::PhysicsSandboxRenderInstance &)> visible,
                                FunctionRef<void(vk::DrawState &, const sandbox::PhysicsSandboxRenderInstance &)> beforeEach) {
    lists_.drawFrameLists.visibleInstances.clear();
    if (master.size() < 2u * VisibleChunk) {
        for (const auto *instance : master) {
            if (visible(*instance)) lists_.drawFrameLists.visibleInstances.push_back(instance);
        }
    } else {
        // Big lists (the main opaque one) are tested by the workers in
        // slices; those kept draw in list order. visible must be safe to
        // call from several threads.
        std::vector<std::uint8_t> &kept = lists_.drawFrameLists.visibleKept;
        kept.assign(master.size(), 0u);
        frame.scheduler.Chunks(master.size(), VisibleChunk, [&](std::size_t, std::size_t first, std::size_t last) {
            for (std::size_t index = first; index < last; ++index) kept[index] = visible(*master[index]) ? 1u : 0u;
        });
        for (std::size_t index = 0u; index < master.size(); ++index) {
            if (kept[index] != 0u) lists_.drawFrameLists.visibleInstances.push_back(master[index]);
        }
    }
    DrawInstancesAfter(frame, lists_.drawFrameLists.visibleInstances, beforeEach);
}

}  // namespace foreverviewer
