#include "app/viewer/frame/frame_context.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_resident_window.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/standalone_lightmap_baker.h"
#include "app/viewer/vdep_fence.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <utility>

#include <glm/gtc/type_ptr.hpp>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

// The VDep capture (the depth the vehicle and water materials read the world
// through): the world opaque instances its visible filters keep, drawn from
// their recordings into the VDep target, then its gutter passes.
void Renderer::RecordVdepCapture(vk::DrawState &ds, const FrameContext &frame, ResidentWindowFrame &residentFrame,
                                 bool disableVdepCulling) {
    gpu_->SetTarget(TextureTarget(*gpu_, vdep_.colorTexture, vdep_.depthTexture));
    ReserveGameValues();
    ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(vdep_.targetWidth), static_cast<float>(vdep_.targetHeight));
    ds.UseProgram(worldProgram_.program.get());
    ds.Set(worldProgram_.inverseViewportSlot, 1.0f / static_cast<float>(vdep_.targetWidth), 1.0f / static_cast<float>(vdep_.targetHeight));
    ds.Scissor(false);
    ds.ClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    ds.ClearDepthStencil(true, 1.0f);
    ds.BlendEnable(false);
    ds.DepthTest(true);
    ds.DepthWrite(true);
    frame.pass.vdepCapture = true;
    // The instances the capture's filters keep are the window's master
    // list, drawn from its recordings (as the main window), those the
    // camera may see (FOREVERVIEWER_NO_VDEP_CULLING: all).
    const std::array<std::uint64_t, 5> key{lists_.classifiedGeneration, vdep_.visibleFilters[0], vdep_.visibleFilters[1],
                                           vdep_.visibleFilters[2], vdep_.visibleFilters[3]};
    if (key != resident_.vdepMasterKey) {
        resident_.vdepMaster.clear();
        for (const auto *instance : lists_.classifiedLists.worldOpaque) {
            if (foreverviewer::NativeVDepInstanceVisible(vdep_.visibleFilters, instance->visibleId,
                                                         instance->shaderVisibleId)) resident_.vdepMaster.push_back(instance);
        }
        resident_.vdepMasterKey = key;
        ++resident_.vdepMasterVersion;
    }
    // (Its test is a box's alone: the GPU's, as the main window's.)
    const auto vdepVisible = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
        return disableVdepCulling || !OutsideFrustumPlanes(frame, &instance, false, frame.camera.scenePlanes);
    };
    const auto vdepBoxed = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
        const std::size_t index = static_cast<std::size_t>(&instance - scene_->instances.data());
        return !disableVdepCulling && index < instanceFrustumBoxes_.size() &&
                instanceFrustumBoxes_[index].kind == InstanceFrustumBox::Box;
    };
    DrawResidentMain(residentFrame, resident_.vdep, MainState(), resident_.vdepMasterVersion, resident_.vdepCommands.get(), true, resident_.vdepMaster,
                     vdepVisible, [](const sandbox::PhysicsSandboxRenderInstance &) { return true; }, vdepBoxed,
                     false, &frame.camera.scenePlanes, nullptr, nullptr);
    frame.pass.vdepCapture = false;
    // Then its particles (RenderZoneElems' sorted queue, 0099eda0): the
    // marks' fence intensity, added where the wheels flattened the grass.
    const bool particles = std::any_of(scene_->vehicleParticleModels.begin(), scene_->vehicleParticleModels.end(),
            [&](const auto &model) {
                return std::any_of(model.particleTypes.begin(), model.particleTypes.end(),
                        [&](const auto &type) { return VDepParticleMaterial(type.materialIndex); });
            });
    if (particles) {
        const bool cull = ds.CullEnabled();
        DrawVehicleParticles(frame.effectsState, glm::value_ptr(frame.vdepViewProjection),
                glm::value_ptr(frame.camera.right), glm::value_ptr(frame.camera.up),
                glm::value_ptr(frame.camera.position), frame.particleEmitterState,
                VehicleParticleRenderPass::VDep, false, false, nullptr);
        ds.UseProgram(worldProgram_.program.get());
        ds.Viewport(0.0f, 0.0f, static_cast<float>(vdep_.targetWidth), static_cast<float>(vdep_.targetHeight));
        ds.BlendEnable(false);
        ds.PolygonOffsetEnable(false);
        ds.CullEnable(cull);
    }
    if (vdep_.gutterPassCount != 0u) {
        const bool cullEnabled = ds.CullEnabled();
        ds.CullEnable(false);
        ds.DepthTest(false);
        ds.DepthWrite(false);
        ds.UseProgram(vdepGutterProgram_.program.get());
        ds.Vertices() = geometry_.skyVertexInput;
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        for (unsigned int pass = 0u; pass < vdep_.gutterPassCount; ++pass) {
            gpu_->SetTarget(TextureTarget(*gpu_, vdep_.gutterTexture, vdep_.depthTexture));
            ds.SetTexture(vdepGutterProgram_.sourceSlot, vdep_.colorTexture);
            ds.Draw(3u);
            std::swap(vdep_.colorTexture, vdep_.gutterTexture);
        }
        if (cullEnabled) ds.CullEnable(true);
        ds.DepthTest(true);
        ds.DepthWrite(true);
    }
    gpu_->SetTarget(TextureTarget(*gpu_, targets_.sceneColorTexture, targets_.sceneDepthTexture));
    ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(frame.width), static_cast<float>(frame.height));
    ds.UseProgram(worldProgram_.program.get());
    ds.Set(worldProgram_.inverseViewportSlot, 1.0f / static_cast<float>(frame.width), 1.0f / static_cast<float>(frame.height));
}

}  // namespace foreverviewer
