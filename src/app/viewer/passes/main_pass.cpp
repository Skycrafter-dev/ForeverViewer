#include "app/viewer/passes/main_pass.h"

#include "app/viewer/clouds/cloud_cull.h"
#include "app/viewer/draw/instance_recording.h"
#include "app/viewer/draw/main_queue.h"
#include "app/viewer/draw/material_helpers.h"
#include "app/viewer/draw/sprite_sorting.h"
#include "app/viewer/draw_profile.h"
#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/frame_scheduler.h"
#include "app/viewer/frame/instance_poses.h"
#include "app/viewer/frame/instance_visibility.h"
#include "app/viewer/frame/main_view_culling.h"
#include "app/viewer/frame_side_work.h"
#include "app/viewer/lighting/headlights.h"
#include "app/viewer/native_deferred_real_queue.h"
#include "app/viewer/native_visual_projection.h"
#include "app/viewer/native_vehicle_shadow.h"
#include "app/viewer/passes/off_scene.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_resident_window.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/renderer_transparent.h"
#include "app/viewer/renderer_vehicle_shadows.h"
#include "app/viewer/renderer_water_capture.h"
#include "app/viewer/shadows/shadow_cascades.h"
#include "app/viewer/standalone_lightmap_baker.h"
#include "app/viewer/vehicle_particle_sprite.h"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

// CHmsItem::GetCorpusCat assigns authored background items to their own
// corpus category, rendered with an independent depth field whose depth is
// then discarded so every world corpus is in front of it. Its lists draw
// whole (as programs): opaque, transparent, additive, alpha additive.
void Renderer::DrawBackground(vk::DrawState &ds, const FrameContext &frame) {
    const bool sceneBackground = frame.pass.sceneBackground;
    frame.pass.sceneBackground = frame.pass.water.capture == nullptr;
    const auto everyInstance = [](const sandbox::PhysicsSandboxRenderInstance &) { return true; };
    DrawVisibleAfter(frame, lists_.classifiedLists.backgroundOpaque, everyInstance, [](auto &, const auto &) {});
    ds.BlendEnable(true);
    ds.DepthWrite(false);
    ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
    DrawVisibleAfter(frame, lists_.classifiedLists.backgroundTransparent, everyInstance, [](auto &, const auto &) {});
    ds.BlendFunc(VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE);
    DrawVisibleAfter(frame, lists_.classifiedLists.backgroundAdditive, everyInstance, [](auto &, const auto &) {});
    ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE);
    DrawVisibleAfter(frame, lists_.classifiedLists.backgroundAlphaAdditive, everyInstance, [](auto &, const auto &) {});
    ds.BlendEnable(false);
    ds.DepthWrite(true);
    frame.pass.sceneBackground = sceneBackground;
}

// The main view's opaque instance tests: CellCullAndRenderObjects and
// RenderTree reject geometry before RenderVisual selects +406, +415 or
// +424 (opaque is not exempt). Each instance's result is memoized in
// MainViewCulling::opaqueVisible (1: visible, 2: not), the same whichever
// test asks first; each test touches only its own instance's entries, so
// workers make them.
struct Renderer::MainOpaqueTests {
    Renderer &renderer;
    const FrameContext &frame;
    MainViewCulling &culling;

    bool Visible(const sandbox::PhysicsSandboxRenderInstance &instance) const {
        const auto test = [&] {
            return !renderer.MainWorldGeometryRejected(culling, frame, instance) &&
                    !renderer.OutsideSceneFrustum(frame, &instance, culling.disableScene, !culling.disableFence);
        };
        const auto index = static_cast<std::size_t>(&instance - renderer.scene_->instances.data());
        if (index >= culling.opaqueVisible.size()) return test();
        std::atomic<std::uint8_t> &known = culling.opaqueVisible[index];
        std::uint8_t value = known.load(std::memory_order_relaxed);
        if (value == 0u) {
            value = test() ? 1u : 2u;
            known.store(value, std::memory_order_relaxed);
        }
        return value == 1u;
    }
    // The same but for the frustum test of the box the geometry lies in
    // (fences' boxes are deformed with the eye: their test stays here).
    bool VisibleButBox(const sandbox::PhysicsSandboxRenderInstance &instance) const {
        const std::size_t index = static_cast<std::size_t>(&instance - renderer.scene_->instances.data());
        const bool fence = index < renderer.instanceFrustumBoxes_.size() &&
                renderer.instanceFrustumBoxes_[index].kind == InstanceFrustumBox::Fence;
        return !renderer.MainWorldGeometryRejected(culling, frame, instance) &&
                (!fence || !renderer.OutsideSceneFrustum(frame, &instance, culling.disableScene, !culling.disableFence));
    }
    bool Boxed(const sandbox::PhysicsSandboxRenderInstance &instance) const {
        const std::size_t index = static_cast<std::size_t>(&instance - renderer.scene_->instances.data());
        return !culling.disableScene && index < renderer.instanceFrustumBoxes_.size() &&
                renderer.instanceFrustumBoxes_[index].kind == InstanceFrustumBox::Box;
    }
    // A master's records in its order, made again when it changes.
    const std::vector<OpaqueTestRecords::Record> &Records(
            OpaqueTestRecords &kept, const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &master,
            std::uint64_t version) const {
        if (kept.version != version || kept.master != master.data() || kept.size != master.size()) {
            kept.version = version;
            kept.master = master.data();
            kept.size = master.size();
            kept.records.resize(master.size());
            for (std::size_t index = 0u; index < master.size(); ++index) {
                auto &record = kept.records[index];
                record.scene = static_cast<std::uint32_t>(master[index] - renderer.scene_->instances.data());
                record.box = record.scene < renderer.instanceFrustumBoxes_.size()
                        ? renderer.instanceFrustumBoxes_[record.scene] : InstanceFrustumBox{};
            }
        }
        return kept.records;
    }
    // Visible by master index, from the master's records (the same test
    // and memo as Visible).
    bool VisibleAt(const std::vector<OpaqueTestRecords::Record> &records,
                   const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &master, std::size_t index) const {
        const auto &record = records[index];
        const auto &instance = *master[index];
        if (record.scene >= culling.opaqueVisible.size()) return Visible(instance);
        std::atomic<std::uint8_t> &known = culling.opaqueVisible[record.scene];
        std::uint8_t value = known.load(std::memory_order_relaxed);
        if (value == 0u) {
            bool visible = !renderer.MainWorldGeometryRejected(culling, frame, instance);
            if (visible && !culling.disableScene) {
                if (record.box.kind == InstanceFrustumBox::Box) {
                    visible = !OutsideBoxPlanes(glm::vec3(record.box.center[0], record.box.center[1], record.box.center[2]),
                                                glm::vec3(record.box.half[0], record.box.half[1], record.box.half[2]),
                                                frame.camera.scenePlanes);
                } else if (record.box.kind == InstanceFrustumBox::Fence) {
                    visible = !renderer.OutsideSceneFrustum(frame, &instance, false, !culling.disableFence);
                }
            }
            value = visible ? 1u : 2u;
            known.store(value, std::memory_order_relaxed);
        }
        return value == 1u;
    }
};

// The opaque world: the background (before, or after the opaque world
// where it left the target cleared), the deferred occlusion pre-passes, the
// occluders, the main opaque window, the +412 queue and the native world's
// opaque draws. Prepares `mainCulling` for the passes after.
void Renderer::DrawOpaqueWorld(vk::DrawState &ds, const FrameContext &frame, ResidentWindowFrame &residentFrame,
                               MainViewCulling &mainCulling, const ShadowCascades &shadowCascades, bool fullQuality,
                               bool reorderBackground) {
    // The frame's headlight: its receivers draw their projector programs.
    frameHeadlight_ = FindHeadlightPass(frame.vehicle, frame.activeVehicleLod);
    // Batched, the background lists draw after the main opaque window,
    // only where it left the target as cleared (it marks what it draws in
    // the stencil, which the scene's clear zeroed), and then the depth
    // there goes back to the cleared value: the image and depth of the
    // native order, without shading background under opaque geometry,
    // which covers it whole (opaque materials neither blend nor skip their
    // depth writes; the sky before them writes no depth).
    const bool backgroundAfterOpaque = reorderBackground &&
            !(lists_.classifiedLists.backgroundOpaque.empty() && lists_.classifiedLists.backgroundTransparent.empty() && lists_.classifiedLists.backgroundAdditive.empty() &&
              lists_.classifiedLists.backgroundAlphaAdditive.empty());
    // (FOREVERVIEWER_EAGER_BRANCHES: every branch tested up front.)
    static const bool eagerBranches = std::getenv("FOREVERVIEWER_EAGER_BRANCHES") != nullptr;
    PrepareMainViewCulling(mainCulling, frame, frame.scheduler, residentFrame.residentGpuItems && !eagerBranches);
    // The opaque instances the native world binding leaves to this pass,
    // the same from frame to frame; those visible now draw. Each test
    // touches only its own instance's entries, so workers make them.
    // The game draws the alpha-tested ones after the vehicle marks (which
    // they then cover), the others before.
    if (resident_.mainOpaqueInput != lists_.classifiedLists.worldOpaque) {
        resident_.mainOpaqueInput = lists_.classifiedLists.worldOpaque;
        ++resident_.mainOpaqueVersion;
        resident_.mainOpaqueMaster.clear();
        resident_.mainSolidMaster.clear();
        resident_.mainAlphaTestMaster.clear();
        for (const sandbox::PhysicsSandboxRenderInstance *instance : lists_.classifiedLists.worldOpaque) {
            if (NativeWorldBinding(*instance) != nullptr) continue;
            resident_.mainOpaqueMaster.push_back(instance);
            const auto &material = scene_->materials[instance->materialIndex];
            const bool alphaTested = NativeAlphaTest(material, true, EffectiveShaderApplyFor(instance->materialIndex)).compare != 6;
            (alphaTested ? resident_.mainAlphaTestMaster : resident_.mainSolidMaster).push_back(instance);
        }
    }
    const MainOpaqueTests tests{*this, frame, mainCulling};
    const auto mainOpaqueVisible = [&](const sandbox::PhysicsSandboxRenderInstance &instance) { return tests.Visible(instance); };
    const auto mainOpaqueVisibleButBox = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
        return tests.VisibleButBox(instance);
    };
    const auto mainOpaqueBoxed = [&](const sandbox::PhysicsSandboxRenderInstance &instance) { return tests.Boxed(instance); };
    const auto opaqueRecords = [&](OpaqueTestRecords &kept,
                                   const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &master,
                                   std::uint64_t version) -> const std::vector<OpaqueTestRecords::Record> & {
        return tests.Records(kept, master, version);
    };
    const auto opaqueVisibleAt = [&](const std::vector<OpaqueTestRecords::Record> &records,
                                     const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &master) {
        return [&records, &master, &tests](std::size_t index) { return tests.VisibleAt(records, master, index); };
    };
    // DeferedShadow_RenderImageSpace runs from shadow quality 4 with world
    // shadows; its occlusion (the only part the world programs read here:
    // they shade their own shadow lookups exactly as the resolve does) from
    // quality 5. A mood without its own CHmsAmbientOcc takes the defaults
    // (Bay and Coast draw OccZCmp with radius 0.024); a mood lit by a
    // light-map pack (Stadium) draws none.
    // From quality 4 the pass resolves the world shadows into the mask the
    // game's receivers read; its occlusion is drawn from quality 5, on a
    // mood without a light-map pack (the hand-written programs read the
    // mask only for that occlusion).
    const bool deferredShadows = deferred_.imageSpace && !frame.worldGpuCulling && deferred_.depthTexture != 0u &&
            options_.worldShadowMapsEnabled && mood_.directionalLightCastsShadows && !lowSunWithoutWorldShadows_;
    const bool deferredOcclusion = deferredShadows && options_.particleViewportShadowQuality >= 5u &&
            mood_.ambientSettings.lightMapPackPath.empty();
    // (Not in a light-map pack's RGB context, Sunset and Night: its
    // permutations have no shadow stage.)
    const bool deferredMask = deferredShadows &&
            options_.particleViewportShadowQuality >= 4u &&
            !(mood_.vehicleRgbLightFromMap && !mood_.ambientSettings.lightMapPackPath.empty());
    if (deferredOcclusion || deferredMask) {
        // The main window's instances through the game pre-pass programs'
        // windows (0: depth, 1: face normals).
        const auto drawMainWindow = [&](int game) {
            // (Its master as the pre-pass made it.)
            const auto deferredAt = opaqueVisibleAt(
                    opaqueRecords(deferredTestRecords_, resident_.deferredMaster, resident_.deferredMasterVersion),
                    resident_.deferredMaster);
            const IndexTest deferredTest(deferredAt);
            DrawResidentMain(residentFrame, resident_.deferredGame[static_cast<std::size_t>(game)],
                             MainState(), resident_.deferredMasterVersion, nullptr, true, resident_.deferredMaster, mainOpaqueVisible, mainOpaqueVisibleButBox, mainOpaqueBoxed,
                             !mainCulling.disableScene && !mainCulling.disableFence, &frame.camera.scenePlanes,
                             &mainCulling.worldPlaneVisibility, mainCulling.lazyBranches ? nullptr : &mainCulling.highMipBranchRejected,
                             nullptr, &deferredTest);
        };
        DrawDeferredOcclusion(ds, frame, mainCulling, shadowCascades, mainOpaqueVisible, drawMainWindow,
                              deferredOcclusion);
    }
    if (backgroundAfterOpaque) {
        ds.BlendEnable(false);
        ds.DepthWrite(true);
    } else {
        DrawBackground(ds, frame);
    }
    // The scene pass culls its batched world draws on the GPU when it
    // begins here (the cull is recorded before the pass).
    if (frame.worldGpuCulling && gpu_->CurrentPass() == nullptr) gpu_->CullNextPass();
    ds.ClearDepthStencil(true, 1.0f);
    frame.pass.mainSceneColor = true;
    frame.pass.useMainMipLevels = true;
    // Occluder pre-pass: the depth of the opaque draws large on screen
    // first, colour off and without fragment stage, so that the draws they
    // hide fail their depth test early. Exact: an occluder lays down the
    // depth its own draw writes below (same pipeline but for colour and the
    // fragment stage, which only computes colour: DepthOnlyRule), the depth
    // test is LEQUAL, so it still draws, and whatever it hides would have
    // ended under it (opaque draws only overwrite). A draw at its depth
    // (a tie) passes LEQUAL as it would have, before or after it.
    // On by default in full quality only: in default quality the GPU gains
    // ~0.1 ms from it (Disintegration, A01) while its CPU list test costs
    // 0.3 to 1 ms.
    static const float occluderAreaSet = [] {
        const char *value = std::getenv("FOREVERVIEWER_OCCLUDER_AREA");
        return value != nullptr ? static_cast<float>(std::atof(value)) : -1.0f;
    }();
    const float occluderArea = occluderAreaSet >= 0.0f ? occluderAreaSet : fullQuality ? 0.03f : 0.0f;
    if (occluderArea > 0.0f && !backgroundAfterOpaque && occluderRule_.program != nullptr) {
        // A box covering at least occluderArea of the screen (a box reaching
        // behind the eye counts as large).
        const auto large = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
            const std::size_t index = static_cast<std::size_t>(&instance - scene_->instances.data());
            if (index >= instanceFrustumBoxes_.size()) return false;
            const InstanceFrustumBox &box = instanceFrustumBoxes_[index];
            if (box.kind != InstanceFrustumBox::Box) return false;
            float x0 = 1.0f, y0 = 1.0f, x1 = -1.0f, y1 = -1.0f;
            for (int k = 0; k < 8; ++k) {
                const glm::vec4 c = frame.camera.viewProjection * glm::vec4(box.center[0] + ((k & 1) ? box.half[0] : -box.half[0]),
                                                               box.center[1] + ((k & 2) ? box.half[1] : -box.half[1]),
                                                               box.center[2] + ((k & 4) ? box.half[2] : -box.half[2]),
                                                               1.0f);
                if (c.w <= 1.0e-4f) return true;
                x0 = std::min(x0, c.x / c.w);
                x1 = std::max(x1, c.x / c.w);
                y0 = std::min(y0, c.y / c.w);
                y1 = std::max(y1, c.y / c.w);
            }
            x0 = std::max(x0, -1.0f);
            x1 = std::min(x1, 1.0f);
            y0 = std::max(y0, -1.0f);
            y1 = std::min(y1, 1.0f);
            return x1 > x0 && y1 > y0 && (x1 - x0) * (y1 - y0) * 0.25f >= occluderArea;
        };
        // The opaque window starts from the state it would without the
        // pre-pass (its packets are keyed by that state).
        vk::DrawState &main = MainState();
        main.RecordInto(nullptr);
        const vk::DrawState::Saved occluderSaved = main.Save();
        if (!occluderStart_) occluderStart_ = std::make_unique<vk::DrawState>(*gpu_);
        occluderStart_->KeepValuesOf(main);
        gpu_->DepthOnly(&occluderRule_);
        DrawVisibleAfter(frame, resident_.mainSolidMaster, [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
            return !MainWorldGeometryRejected(mainCulling, frame, instance) &&
                    !OutsideSceneFrustum(frame, &instance, mainCulling.disableScene, !mainCulling.disableFence) && large(instance);
        }, [](auto &, const auto &) {});
        gpu_->DepthOnly(nullptr);
        main.RestoreFrom(*occluderStart_, occluderSaved);
    }
    if (backgroundAfterOpaque) {
        ds.Stencil(true);
        ds.StencilWriteMask(0xffu);
        ds.StencilFunction(VK_COMPARE_OP_ALWAYS, 1, 0xffu);
        ds.StencilOperation(VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE);
    }
    const auto mainAt = opaqueVisibleAt(opaqueRecords(mainTestRecords_, resident_.mainSolidMaster, resident_.mainOpaqueVersion),
                                        resident_.mainSolidMaster);
    const IndexTest mainTest(mainAt);
    DrawResidentMain(residentFrame, resident_.main, MainState(), resident_.mainOpaqueVersion, resident_.commands.get(), true, resident_.mainSolidMaster,
                     mainOpaqueVisible,
                     mainOpaqueVisibleButBox, mainOpaqueBoxed, !mainCulling.disableScene && !mainCulling.disableFence,
                     &frame.camera.scenePlanes,
                     &mainCulling.worldPlaneVisibility, mainCulling.lazyBranches ? nullptr : &mainCulling.highMipBranchRejected,
                     nullptr, &mainTest);
    if (backgroundAfterOpaque) {
        ds.StencilFunction(VK_COMPARE_OP_EQUAL, 0, 0xffu);
        ds.StencilOperation(VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP);
        ds.StencilWriteMask(0u);
        frame.pass.mainSceneColor = false;
        frame.pass.useMainMipLevels = false;
        DrawBackground(ds, frame);
        frame.pass.mainSceneColor = true;
        frame.pass.useMainMipLevels = true;
        ResetUncoveredDepth(ds);
        ds.StencilWriteMask(0xffu);
        ds.Stencil(false);
    }
    // Custom +412 follows opaque geometry and precedes +415. Visibility is
    // decided before qsort: even an invisible equal-key entry changes ties.
    lists_.drawFrameLists.worldSpecial412.erase(std::remove_if(lists_.drawFrameLists.worldSpecial412.begin(), lists_.drawFrameLists.worldSpecial412.end(),
            [&](const auto &entry) {
                const auto &instance = scene_->instances[entry.instanceIndex];
                return !frame.visibility.DrawEligible(instance, true) || MainWorldGeometryRejected(mainCulling, frame, instance);
            }), lists_.drawFrameLists.worldSpecial412.end());
    SortNativeSpecialShaderQueue(lists_.drawFrameLists.worldSpecial412);
    if (!lists_.drawFrameLists.worldSpecial412.empty()) {
        const VkCompareOp previousDepthFunction = ds.DepthCompareOp();
        const bool previousDepthWrite = ds.DepthWriteEnabled();
        frame.pass.nativeWorld = true;
        lists_.drawFrameLists.windowInstances.clear();
        for (const auto &entry : lists_.drawFrameLists.worldSpecial412) {
            lists_.drawFrameLists.windowInstances.push_back(&scene_->instances[entry.instanceIndex]);
        }
        DrawInstances(frame, lists_.drawFrameLists.windowInstances);
        frame.pass.nativeWorld = false;
        ds.DepthCompare(previousDepthFunction);
        ds.DepthWrite(previousDepthWrite);
    }
    if (mood_.directionalBodyEnabled && sceneTextures_.moonFlareTexture != 0u) {
        DrawDirectionalBody(ds, frame);
    }
    // Native +415 precedes ShadowRender and writes depth without blending.
    // Its sorted keeper table/history is not yet transported; retain registration
    // order here rather than substituting an unrelated material/path order.
    // World cell/object and tree-box rejection precedes RenderVisual's choice
    // of delayed queue, so output-alpha providers share these geometry gates.
    frame.pass.nativeWorld = true;
    lists_.drawFrameLists.windowInstances.clear();
    for (const auto *instance : lists_.drawFrameLists.worldOutputAlpha) {
        if (!MainWorldGeometryRejected(mainCulling, frame, *instance)) lists_.drawFrameLists.windowInstances.push_back(instance);
    }
    DrawInstances(frame, lists_.drawFrameLists.windowInstances);
    frame.pass.nativeWorld = false;
    ds.BlendEnable(false);
    ds.DepthWrite(true);
    ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    ds.BlendEquation(VK_BLEND_OP_ADD);
}

// The alpha-tested part of the main opaque window. The game draws it
// after the vehicle marks (and the sky), before the directional shadow
// receivers: it covers the marks wherever it lies over them. Its pixels
// are tagged in the stencil (AlphaTestedOpaqueStencilBit) for marks drawn
// after it (after the weather fog's resolve), which leave them out.
void Renderer::DrawAlphaTestedOpaque(vk::DrawState &ds, const FrameContext &frame, ResidentWindowFrame &residentFrame,
                                     MainViewCulling &mainCulling) {
    if (resident_.mainAlphaTestMaster.empty()) return;
    const MainOpaqueTests tests{*this, frame, mainCulling};
    const auto visible = [&](const sandbox::PhysicsSandboxRenderInstance &instance) { return tests.Visible(instance); };
    const auto visibleButBox = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
        return tests.VisibleButBox(instance);
    };
    const auto boxed = [&](const sandbox::PhysicsSandboxRenderInstance &instance) { return tests.Boxed(instance); };
    const auto &records = tests.Records(alphaTestTestRecords_, resident_.mainAlphaTestMaster, resident_.mainOpaqueVersion);
    const auto visibleAt = [&](std::size_t index) { return tests.VisibleAt(records, resident_.mainAlphaTestMaster, index); };
    const IndexTest test(visibleAt);
    // The state the main window drew with.
    const bool mainSceneColor = frame.pass.mainSceneColor, useMainMipLevels = frame.pass.useMainMipLevels;
    frame.pass.mainSceneColor = true;
    frame.pass.useMainMipLevels = true;
    ds.Stencil(false);
    ds.BlendEnable(false);
    ds.BlendEquation(VK_BLEND_OP_ADD);
    ds.DepthTest(true);
    ds.DepthWrite(true);
    ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    ds.Stencil(true);
    ds.StencilWriteMask(AlphaTestedOpaqueStencilBit);
    ds.StencilFunction(VK_COMPARE_OP_ALWAYS, AlphaTestedOpaqueStencilBit, 0xffu);
    ds.StencilOperation(VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE);
    DrawResidentMain(residentFrame, resident_.mainAlphaTest, MainState(), resident_.mainOpaqueVersion, nullptr, true,
                     resident_.mainAlphaTestMaster, visible, visibleButBox, boxed,
                     !mainCulling.disableScene && !mainCulling.disableFence, &frame.camera.scenePlanes,
                     &mainCulling.worldPlaneVisibility, mainCulling.lazyBranches ? nullptr : &mainCulling.highMipBranchRejected,
                     nullptr, &test);
    ds.StencilWriteMask(0xffu);
    ds.Stencil(false);
    frame.pass.mainSceneColor = mainSceneColor;
    frame.pass.useMainMipLevels = useMainMipLevels;
}

// The passes after the opaque world: the vehicle shadows, the main queue
// (built as side work), the vehicles and the real-key queue, the clouds,
// the transparent and additive lists. Returns what the particle pass draws
// later.
ParticleDeferral Renderer::DrawQueuesAndTranslucents(vk::DrawState &ds, const FrameContext &frame,
                                                     ResidentWindowFrame &residentFrame, MainViewCulling &mainCulling,
                                                     const CloudCull &cloudCull, FrameSideWork &sideWork,
                                                     OffSceneRun &offScene,
                                                     const std::vector<LiveVehicleShadow> &liveVehicleShadows) {
    // Keep auxiliary views and projected receivers on their existing paths.
    // Only the main-camera distance phase admits normalized-opacity draws.
    lists_.drawFrameLists.transparent.insert(lists_.drawFrameLists.transparent.end(), lists_.drawFrameLists.worldDistance.begin(), lists_.drawFrameLists.worldDistance.end());
    // Retain legacy sort inputs so moving the proven +415 draws does not
    // also permute unrelated equal-distance legacy entries. Skip their
    // duplicate draw below; reflection/refraction keep their existing path.
    // The transparent instances' geometry tests (the queues below ask them
    // in order), made on the workers first: each instance's result and the
    // branches it reads are memoized, the same whoever asks first.
    frame.scheduler.Chunks(lists_.drawFrameLists.transparent.size(), 64u, [&](std::size_t, std::size_t first, std::size_t last) {
        for (std::size_t index = first; index < last; ++index) (void)MainWorldGeometryRejected(mainCulling, frame, *lists_.drawFrameLists.transparent[index]);
    });
    // The queues' preparation below is side steps (see FrameSideWork),
    // added in the order they ran in before: they run while the vehicle
    // shadows' and vehicle windows wait for their last jobs, or where their
    // results are first read. They read the frame's lists, camera and mip
    // levels, which nothing changes until then, and write what no worker's
    // job reads. (The transparent instances sort last: nothing before
    // depends on their order.)
    std::vector<NativeDeferredRealProvider> mainRealProviders;
    std::vector<NativeDeferredRealKey> mainRealQueue;
    std::vector<std::uint8_t> &mainRealSelected = lists_.mainRealSelected;
    bool mainRealSupported = false;
    // What the steps read and write (FOREVERVIEWER_SIDE_WORK=check runs
    // them again on copies).
    MainQueueLists queueLists{&lists_.drawFrameLists.transparent, &lists_.drawFrameLists.clouds, &mainRealSelected, &lists_.mainRealEligible, &mainRealProviders,
                              &mainRealQueue, &mainRealSupported};
    const auto cullClouds = [&] { CullClouds(frame, queueLists, cloudCull); };
    const auto findRealEligible = [&] { FindRealEligible(frame, queueLists, mainCulling); };
    const auto checkRealSupport = [&] { CheckRealSupport(frame, queueLists); };
    const auto buildRealProviders = [&] { BuildRealProviders(frame, queueLists); };
    const auto buildRealQueue = [&] { BuildRealQueue(frame, queueLists); };
    const auto sortClouds = [&] { SortClouds(frame, queueLists); };
    const auto sortTransparent = [&] { SortTransparent(frame, queueLists); };
    // Check mode: the inputs as the steps are added.
    const bool sideCheck = FrameSideWork::Check();
    MainQueueStore checkStore;
    if (sideCheck) {
        checkStore.transparent = lists_.drawFrameLists.transparent;
        checkStore.clouds = lists_.drawFrameLists.clouds;
    }
    sideWork.Add(cullClouds);
    sideWork.Add(findRealEligible);
    sideWork.Add(checkRealSupport);
    sideWork.Add(buildRealProviders);
    const std::size_t realQueueStep = sideWork.Add(buildRealQueue);
    const std::size_t sortCloudsStep = sideWork.Add(sortClouds);
    const std::size_t sortTransparentStep = sideWork.Add(sortTransparent);
    FinishOffScene(offScene, frame.profile, "vehicle-shadows");
    // The vehicle shadow maps were drawn before the opaque scene (see
    // there); the state their last draws set is the state here.
    if (!liveVehicleShadows.empty()) {
        constexpr std::int32_t ShadowSize = static_cast<std::int32_t>(NativeDirectionalVehicleShadowTextureSize);
        ds.Scissor(false);
        ds.BlendEnable(false);
        ds.CullEnable(false);
        ds.DepthTest(false);
        ds.DepthWrite(true);
        ds.DepthCompare(VK_COMPARE_OP_LESS);
        ds.UseProgram(vehicleShadowPrograms_.blurProgram.get());
        ds.Vertices() = vehicleShadow_.vertexInput;
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        ds.Viewport(0.0f, 0.0f, static_cast<float>(ShadowSize), static_cast<float>(ShadowSize));
    }
    gpu_->SetTarget(TextureTarget(*gpu_, targets_.sceneColorTexture, targets_.sceneDepthTexture));
    ReserveGameValues();
    // The scene pass culls its batched world draws on the GPU (recorded
    // before the pass begins, so only when it has not begun yet).
    if (frame.worldGpuCulling && gpu_->CurrentPass() == nullptr) gpu_->CullNextPass();

    if (frame.worldGpuCulling && frame.profile != nullptr) {
        // Counted (atomics on the GPU) only while profiling; frames late.
        vk::Culler &culler = gpu_->Culling();
        culler.Count(true);
        const vk::Culler::Counts counts = culler.LastCounts();
        frame.profile->Count("gpu cull tested", static_cast<long>(counts.tested));
        frame.profile->Count("gpu culled", static_cast<long>(counts.frustum + counts.occlusion));
        static const char *const reasons[] = {"cull eligible", "cull no box", "cull sprite", "cull dynamic vertices",
                                              "cull cloud", "cull fence"};
        for (std::size_t reason = 0u; reason < (*frame.worldCullReasons).size(); ++reason)
            frame.profile->Count(reasons[reason], (*frame.worldCullReasons)[reason].exchange(0));
    }
    ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(frame.width), static_cast<float>(frame.height));
    ds.DepthTest(true);
    ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    const bool resolveWeatherFog = scene_->fog.has_value() &&
            ((scene_->fog->flags >> 1u) & 3u) != 0u;
    const bool deferStandardParticles =
            NativeVehicleParticleUsesFogResolvedTarget(
                    resolveWeatherFog,
                    NativeVehicleSmokeFixedFunctionStateDword2);
    const bool fixedFunctionFog = scene_->fog.has_value();
    const bool deferVehicleMarks =
            NativeVehicleParticleUsesFogResolvedTarget(
                    resolveWeatherFog,
                    NativeVehicleMarkFixedFunctionStateDword2);
    const glm::vec3 fixedFunctionFogColor = fixedFunctionFog
            ? glm::vec3(frame.fog.packedColor[0], frame.fog.packedColor[1], frame.fog.packedColor[2])
            : glm::vec3(0.0f);
    DrawVehicleParticles(
            frame.effectsState, deferVehicleMarks
                    ? nullptr
                    : glm::value_ptr(frame.camera.viewProjection),
            glm::value_ptr(frame.camera.right),
            glm::value_ptr(frame.camera.up),
            glm::value_ptr(frame.camera.position), frame.particleEmitterState,
            VehicleParticleRenderPass::BeforeDirectionalReceiver, false,
            fixedFunctionFog && NativeD3D9FixedFunctionFogEnabled(
                    NativeVehicleMarkFixedFunctionStateDword2),
            glm::value_ptr(fixedFunctionFogColor));
    DrawAlphaTestedOpaque(ds, frame, residentFrame, mainCulling);
    const std::optional<HeadlightPass> headlightPass = frameHeadlight_;
    const auto drawHeadlightPass = [&](const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &list) {
        if (headlightPass) DrawHeadlightPass(ds, frame, *headlightPass, list);
    };
    // With the headlight pass the car's shadows darken the scene after it
    // and the lamp reflections, as the game draws them: here the water and
    // the state their receivers leave (vehicleShadowsPart_).
    const bool lateVehicleShadows = headlightPass && CACHED_GETENV("FOREVERVIEWER_EARLY_VEHICLE_SHADOWS") == nullptr;
    const auto drawVehicleShadows = [&](int part) {
        VehicleShadowsFrame vehicleShadowsFrame{frame, liveVehicleShadows};
        vehicleShadow_.sPart = part;
        DrawVehicleShadows(vehicleShadowsFrame);
        vehicleShadow_.sPart = 0;
    };
    drawVehicleShadows(lateVehicleShadows ? 1 : 0);
    if (frame.profile != nullptr) frame.profile->Mark("vehicle-shadows");
    if (sideCheck) {
        // The steps' results from their inputs as they are here, where they
        // ran before they were side steps (compared once they all ran).
        const MainQueueLists live = queueLists;
        queueLists = checkStore.Lists();
        cullClouds();
        findRealEligible();
        checkRealSupport();
        buildRealProviders();
        buildRealQueue();
        sortClouds();
        sortTransparent();
        queueLists = live;
    }
    // CSceneFxNod chunk 0x0a03a001 archives the installed chain as
    // HeadTrack(SSAA(Stereoscopy(Bloom(Colors(DOF(MotionBlur(camera))))))).
    // CameraOrSceneFxToTexture reaches the camera only at the innermost
    // input, so the player corpus belongs in the camera render target and is
    // subsequently processed by every active outer effect. It is not a
    // post-SceneFx overlay.
    ds.BlendEnable(false);
    ds.DepthWrite(true);
    if (frame.profile != nullptr) frame.profile->Mark("main-queue-build");
    // Native D3D keeps LEQUAL for both player and replay vehicle submissions.
    // Keep the inclusive compare local to the vehicle corpus rather than
    // changing coplanar scene-material ordering.
    ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    frame.pass.localVehicleCamera = true;
    // Native Play Against submits both the player and replay vehicle to the
    // backbuffer through the ordinary textured queue. The replay submission
    // can therefore replace an exactly coincident player pose: drawn in
    // order.
    DrawInstancesAfter(frame, lists_.drawFrameLists.vehicleOpaque, [](vk::DrawState &, const auto &) {}, InstanceRecording::VehicleChunkDraws);
    frame.pass.localVehicleCamera = false;
    ds.DepthCompare(VK_COMPARE_OP_LESS);
    if (!vehicle_.hasVehicleVisual) {
        DrawVehicle(frame.state, glm::value_ptr(frame.camera.viewProjection));
    }
    ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    // Preserve the depth field that transparent draws see. Sampling the
    // attached scene depth texture would form a framebuffer feedback loop;
    // this copy lets WarpGlass distinguish a clear sky background from an
    // opaque surface before it blends.
    // With the stencil: the vehicle marks drawn into the fog target leave
    // out the alpha-tested opaque pixels (DrawAlphaTestedOpaque).
    gpu_->CopyImage(gpu_->ImageOf(targets_.sceneDepthTexture), 0u, 0u, 0, 0, gpu_->ImageOf(targets_.backgroundDepthTexture), 0u, 0u,
                    0, 0, static_cast<std::uint32_t>(frame.width), static_cast<std::uint32_t>(frame.height),
                    VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    ds.Set(worldProgram_.backgroundDepthReadySlot, true);
    ds.BlendEnable(true);
    ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
    // The native real-key queue mixes world providers, vehicle and clouds.
    // Draw each packed provider's source splits consecutively in native order.
    ds.DepthWrite(false);
    frame.pass.nativeWorld = true;
    sideWork.Finish(realQueueStep);
    // The falling leaves' visual (CSceneMobilLeaves) enters the queue last,
    // when its update drew any leaf: its quads are in world space and its
    // centre the origin, so its key is the eye's distance to the origin. The
    // births have run by now (the particle pass above); a frame without them
    // updates its leaves here.
    RunFallingLeafUpdates(true);
    const bool leavesQueued = mainRealSupported && FallingLeavesDrawn();
    std::vector<NativeDeferredRealKey> realDrawQueue = mainRealQueue;
    const auto leavesRecord = static_cast<std::uint32_t>(mainRealProviders.size());
    if (leavesQueued)
        realDrawQueue.push_back(MakeNativeDeferredRealKey(leavesRecord, {0.0f, 0.0f, 0.0f},
                                                          NativeVisualViewPose(frame.camera.view)));
    SortNativeDeferredRealQueue(realDrawQueue);
    for (const auto &key : realDrawQueue) {
        if (key.recordIndex == leavesRecord) {
            frame.pass.localVehicleCamera = false;
            const auto saved = ds.Save();
            DrawFallingLeaves(frame.effectsState, glm::value_ptr(frame.camera.viewProjection),
                              glm::value_ptr(frame.camera.right), glm::value_ptr(frame.camera.up),
                              glm::value_ptr(frame.camera.position), fixedFunctionFog,
                              glm::value_ptr(fixedFunctionFogColor), nullptr, nullptr);
            ds.Restore(saved);
            continue;
        }
        for (const auto source : mainRealProviders[key.recordIndex].sources) {
            const auto &instance = scene_->instances[source];
            frame.pass.localVehicleCamera = instance.dynamicVehicle;
            DrawInstance(instance, MainState(), frame);
        }
    }
    if (frame.profile != nullptr) frame.profile->Count("real-key draws", static_cast<long>(mainRealQueue.size()));
    frame.pass.localVehicleCamera = false;
    if (frame.profile != nullptr) frame.profile->Mark("vehicle+main-queue");
    // Captured CloudsPC2 streams face the current presentation camera,
    // independently of the weather clock. Keep the frame's billboard axes.
    sideWork.Finish(sortCloudsStep);
    lists_.drawFrameLists.windowInstances.clear();
    for (const sandbox::PhysicsSandboxRenderInstance *instance : lists_.drawFrameLists.clouds) {
        if (!mainRealSelected[instance - scene_->instances.data()]) lists_.drawFrameLists.windowInstances.push_back(instance);
    }
    DrawInstancesAfter(frame, lists_.drawFrameLists.windowInstances, [&](auto &state, const sandbox::PhysicsSandboxRenderInstance &instance) {
        if (instance.meshIndex < geometry_.meshes.size() &&
            instance.meshIndex < scene_->meshes.size() &&
            !geometry_.meshes[instance.meshIndex].spritePositionStream) {
            SortLegacySpriteMesh(state, &geometry_.meshes[instance.meshIndex], geometry_.meshes[instance.meshIndex].sprite,
                                 scene_->meshes[instance.meshIndex],
                                 frame.poses.Model(instance), frame.camera.forward,
                                 frame.camera.position, frame.spriteFrame);
        }
    }, InstanceRecording::CloudChunkDraws());
    ds.DepthWrite(false);
    // FOREVERVIEWER_GPU_PROFILE_SPLIT (diagnostic): the scene pass ends at
    // the clouds and transparent marks, so the GPU profile times them apart
    // (a mark inside a pass has no timestamp: the pass counts to the stage
    // it began in). Each split adds a pass.
    static const bool splitTail = std::getenv("FOREVERVIEWER_GPU_PROFILE_SPLIT") != nullptr;
    if (splitTail) gpu_->EndPass();
    if (frame.profile != nullptr) frame.profile->Mark("clouds");
    sideWork.Finish(sortTransparentStep);
    if (sideCheck) {
        const auto sameProviders = [](const NativeDeferredRealProvider &a, const NativeDeferredRealProvider &b) {
            return std::memcmp(a.center.data(), b.center.data(), sizeof a.center) == 0 &&
                    std::memcmp(&a.modelView, &b.modelView, sizeof a.modelView) == 0 && a.sources == b.sources;
        };
        const auto sameKeys = [](const NativeDeferredRealKey &a, const NativeDeferredRealKey &b) {
            return std::memcmp(&a.key, &b.key, sizeof a.key) == 0 && a.recordIndex == b.recordIndex;
        };
        const char *differs = lists_.drawFrameLists.transparent != checkStore.transparent ? "transparent order"
                : lists_.drawFrameLists.clouds != checkStore.clouds ? "clouds"
                : mainRealSupported != checkStore.supported ? "real-key support"
                : mainRealSelected != checkStore.selected ? "real-key selection"
                : !std::equal(mainRealProviders.begin(), mainRealProviders.end(), checkStore.providers.begin(),
                              checkStore.providers.end(), sameProviders) ? "real-key providers"
                : !std::equal(mainRealQueue.begin(), mainRealQueue.end(), checkStore.queue.begin(),
                              checkStore.queue.end(), sameKeys) ? "real-key queue" : nullptr;
        if (differs != nullptr) {
            std::fprintf(stderr, "side work check: the main queue's %s differs from its computation in place\n",
                         differs);
            std::abort();
        }
    }
    {
        TransparentFrame transparentFrame{frame, residentFrame, mainCulling, deferStandardParticles, fixedFunctionFog,
                                          fixedFunctionFogColor, !mainRealSupported && FallingLeavesDrawn()};
        // After the main queue's world draws (native-bound instances draw
        // there), before the transparent lists.
        // The IsNight moods (Sunset, Night) add the lamp reflections every
        // frame, with or without the car, where the scene's alpha holds a
        // mask: each opaque program leaves its own output alpha there, the
        // DiffG CSpecL ones LightReflect * gloss (LightReflect = 1), as do
        // the headlight pass's receivers.
        const bool lampReflections = mood_.isNight && CACHED_GETENV("FOREVERVIEWER_NO_LAMP_REFLECTIONS") == nullptr;
        drawHeadlightPass(lists_.classifiedLists.worldOpaque);
        if (lampReflections) DrawLampReflections(frame.camera.viewProjection, frame.camera.position, frame.camera.right, frame.camera.up, frame.camera.forward);
        if (lateVehicleShadows) {
            vk::DrawState &shadowState = MainState();
            const auto savedShadowState = shadowState.Save();
            drawVehicleShadows(2);
            shadowState.Restore(savedShadowState);
        }
        DrawTransparent(transparentFrame);
        drawHeadlightPass(lists_.drawFrameLists.transparent);
    }
    if (splitTail) gpu_->EndPass();
    return {deferStandardParticles, deferVehicleMarks};
}

}  // namespace foreverviewer
