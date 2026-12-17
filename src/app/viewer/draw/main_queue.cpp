#include "app/viewer/draw/main_queue.h"

#include "app/viewer/crowd/crowd.h"
#include "app/viewer/cloud_composition.h"
#include "app/viewer/clouds/cloud_cull.h"
#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/instance_poses.h"
#include "app/viewer/frame/instance_visibility.h"
#include "app/viewer/frame/main_view_culling.h"
#include "app/viewer/frame/mip_selection.h"
#include "app/viewer/native_cloud_visibility.h"
#include "app/viewer/native_deferred_real_queue.h"
#include "app/viewer/native_render_radix_sort.h"
#include "app/viewer/native_visual_projection.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/world_light_binding.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

void Renderer::SortTransparent(const FrameContext &frame, const MainQueueLists &lists) const {
    auto &transparent = *lists.transparent;
    SortByDescendingKey(transparent, [&](const auto *instance) {
        const glm::vec3 delta = frame.poses.Position(*instance) - frame.camera.position;
        return glm::dot(delta, delta);
    }, false);
}

float Renderer::CloudDistanceSquared(const FrameContext &frame, const sandbox::PhysicsSandboxRenderInstance *instance) const {
    const auto &mesh = scene_->meshes[instance->meshIndex];
    if (mesh.boundsCenter && instance->meshIndex < geometry_.meshes.size() &&
            geometry_.meshes[instance->meshIndex].spritePositionStream) {
        // RenderVisual (009a4870) measures the stored provider center
        // through SVisualLocation's retained camera pose with PC24 math.
        const auto &center = *mesh.boundsCenter;
        return NativeDeferredSortDistanceSquared({center.x, center.y, center.z},
                frame.poses.ModelView(*instance, frame.poses.Model(*instance),
                        NativeVisualViewPose(frame.camera.view)));
    }
    const glm::vec3 localCenter{
            (mesh.boundsMin.x + mesh.boundsMax.x) * 0.5f,
            (mesh.boundsMin.y + mesh.boundsMax.y) * 0.5f,
            (mesh.boundsMin.z + mesh.boundsMax.z) * 0.5f};
    const glm::vec3 worldCenter = glm::vec3(
            frame.poses.Model(*instance) * glm::vec4(localCenter, 1.0f));
    const glm::vec3 delta = worldCenter - frame.camera.position;
    return glm::dot(delta, delta);
}

bool Renderer::CloudOutsideFrustum(const FrameContext &frame, const sandbox::PhysicsSandboxRenderInstance *instance) const {
    const auto &mesh = scene_->meshes[instance->meshIndex];
    const glm::mat4 model = frame.poses.Model(*instance);
    const glm::mat4 clipFromLocal = frame.camera.cloudViewProjection * model;
    std::array<glm::vec4, 8u> boundsCorners{};
    for (unsigned corner = 0u; corner < boundsCorners.size(); ++corner) {
        const glm::vec4 local(
                (corner & 1u) != 0u ? mesh.boundsMax.x
                                    : mesh.boundsMin.x,
                (corner & 2u) != 0u ? mesh.boundsMax.y
                                    : mesh.boundsMin.y,
                (corner & 4u) != 0u ? mesh.boundsMax.z
                                    : mesh.boundsMin.z,
                1.0f);
        boundsCorners[corner] = clipFromLocal * local;
    }
    // GmFrustum::TestInter receives the generated solid's center AABB.
    // Sprite radius expands raster coverage later; using every expanded
    // quad here drops native far-plane submissions before CloudsPC2 can
    // apply its own opacity fade.
    for (unsigned plane = 0u; plane < 6u; ++plane) {
        std::array<float, 8u> signedDistances{};
        for (unsigned corner = 0u; corner < boundsCorners.size();
             ++corner) {
            const glm::vec4 &p = boundsCorners[corner];
            switch (plane) {
            case 0u: signedDistances[corner] = p.x + p.w; break;
            case 1u: signedDistances[corner] = p.w - p.x; break;
            case 2u: signedDistances[corner] = p.y + p.w; break;
            case 3u: signedDistances[corner] = p.w - p.y; break;
            case 4u: signedDistances[corner] = p.z + p.w; break;
            default: signedDistances[corner] = p.w - p.z; break;
            }
        }
        if (NativeCloudBoundsOutsidePlane(signedDistances)) return true;
    }
    return false;
}

void Renderer::CullClouds(const FrameContext &frame, const MainQueueLists &lists, const CloudCull &cloudCull) const {
    auto &clouds = *lists.clouds;
    const auto mainCloudVisibility = cloudCull.hierarchy
            ? NativeCloudVisibility::Cull(cloudCull.leaves, *cloudCull.hierarchy,
                    NativeVisualViewPose(frame.camera.view), NativeWorldFrustum{false, frame.camera.cloudFrustum})
            : std::vector<std::uint8_t>{};
    std::size_t visibleCloudCount = 0;
    for (std::size_t index = 0; index < clouds.size(); ++index) {
        const auto *instance = clouds[index];
        const bool nativeVisibility = mainCloudVisibility.size() == clouds.size() &&
                instance->meshIndex < geometry_.meshes.size() &&
                geometry_.meshes[instance->meshIndex].spritePositionStream;
        if (nativeVisibility ? mainCloudVisibility[index] != 0u : !CloudOutsideFrustum(frame, instance)) {
            clouds[visibleCloudCount++] = instance;
        }
    }
    clouds.resize(visibleCloudCount);
    if (frame.diagnostics.cloudDiagnostics) {
        std::fprintf(stderr, "cloud visible draws=%zu\n", clouds.size());
    }
}

bool Renderer::MainRealKey(const sandbox::PhysicsSandboxRenderInstance &instance) const {
    if (instance.materialIndex >= scene_->materials.size()) return false;
    if (const auto *binding = NativeWorldBinding(instance))
        return binding->delayedBuffer == NativeWorldMainDelayedBuffer::Distance424;
    const auto &material = scene_->materials[instance.materialIndex];
    return NativeDeferredUsesRealKey(materials_.preparedShaderRequirements[instance.materialIndex].value_or(
            material.effectiveShaderRequirementFlags.value_or(material.shaderRequirementFlags)));
}

bool Renderer::MainWorldPlaneRejected(MainViewCulling &culling, const FrameContext &frame, const sandbox::PhysicsSandboxRenderInstance &instance) const {
    return MainRealKey(instance) && MainWorldGeometryRejected(culling, frame, instance);
}

void Renderer::FindRealEligible(const FrameContext &frame, const MainQueueLists &lists, MainViewCulling &culling) const {
    auto &transparent = *lists.transparent;
    auto &mainRealSelected = *lists.selected;
    bool &mainRealSupported = *lists.supported;
    mainRealSelected.assign(scene_->instances.size(), 0u);
    mainRealSupported = worldPlaneCullScene_.has_value();
    if (!mainRealSupported) return;
    std::vector<std::uint8_t> &eligible = *lists.eligible;
    eligible.assign(scene_->instances.size(), 0u);
    for (const auto *instance : transparent) {
        if (!MainRealKey(*instance) || !frame.visibility.DrawEligible(*instance) ||
            !PackedWorldSpriteSupported(*instance) || MainWorldPlaneRejected(culling, frame, *instance)) continue;
        if (instance->renderLayer != sandbox::PhysicsSandboxRenderLayer::World) {
            mainRealSupported = false;
            break;
        }
        eligible[instance - scene_->instances.data()] = 1u;
    }
}

// RenderZoneElems (009a2d30) submits the static grid, then corpus categories
// 2 and 3: vehicle trees before the non-static cloud tree. Preserve their
// source traversal order until the single RenderDelayeds(+424) sort.
// (False when a corpus instance is not supported; `providers` null only
// checks.)
bool Renderer::AppendMainRealCorpus(const FrameContext &frame, const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &instances, bool vehicle,
                                    std::vector<NativeDeferredRealProvider> *providers) const {
    for (const auto *instance : instances) {
        if (!MainRealKey(*instance) || !frame.visibility.DrawEligible(*instance)) continue;
        const auto &mesh = scene_->meshes[instance->meshIndex];
        // Additional vehicle corpuses need their native category/lifetime
        // order transported before they can participate in this queue.
        if ((vehicle && instance->dynamicVehicleIndex != 0u) || !mesh.boundsCenter || (instance->dynamicCloud &&
                !geometry_.meshes[instance->meshIndex].spritePositionStream)) {
            return false;
        }
        if (providers == nullptr) continue;
        const auto &center = *mesh.boundsCenter;
        providers->push_back({{center.x, center.y, center.z},
                frame.poses.ModelView(*instance, frame.poses.Model(*instance),
                        NativeVisualViewPose(frame.camera.view)),
                {static_cast<std::uint32_t>(instance - scene_->instances.data())}});
    }
    return true;
}

// The queue's conditions that do not depend on its providers, before
// they are built: a frame they leave out (a ghost car's real-key parts)
// needs none.
void Renderer::CheckRealSupport(const FrameContext &frame, const MainQueueLists &lists) {
    const auto &clouds = *lists.clouds;
    bool &mainRealSupported = *lists.supported;
    if (!mainRealSupported) return;
    // (A crowd's glass is a ghost car's: the queue cannot order it either.)
    if (crowd_ && !crowd_->glass.empty() && !crowd_->failed) {
        mainRealSupported = false;
        return;
    }
    if (!AppendMainRealCorpus(frame, lists_.drawFrameLists.vehicleDistance, true, nullptr) || !AppendMainRealCorpus(frame, clouds, false, nullptr)) {
        mainRealSupported = false;
        return;
    }
    // A material classification must not silently leave part of +424 outside
    // the mixed sort. Retain the old path until those producers are supported.
    // Which world instances of those lists take a real key without a native
    // binding depends on the scene only: found with the lists.
    if (lists_.realKeyUnboundKey != lists_.classifiedKey) {
        lists_.realKeyUnbound.clear();
        for (const auto *instances : {&lists_.classifiedLists.worldOpaque, &lists_.classifiedLists.additive, &lists_.classifiedLists.alphaAdditive}) {
            for (const auto *instance : *instances) {
                if (MainRealKey(*instance) && NativeWorldBinding(*instance) == nullptr)
                    lists_.realKeyUnbound.push_back(instance);
            }
        }
        lists_.realKeyUnboundKey = lists_.classifiedKey;
    }
    if (std::any_of(lists_.realKeyUnbound.begin(), lists_.realKeyUnbound.end(),
                    [&](const auto *instance) { return frame.visibility.DrawEligible(*instance); })) {
        mainRealSupported = false;
    }
    for (const auto *instances : {&lists_.drawFrameLists.vehicleOpaque, &lists_.drawFrameLists.vehicleAdditive, &lists_.drawFrameLists.vehicleAlphaAdditive}) {
        if (std::any_of(instances->begin(), instances->end(), [&](const auto *instance) {
            return MainRealKey(*instance) && NativeWorldBinding(*instance) == nullptr &&
                    frame.visibility.DrawEligible(*instance);
        })) mainRealSupported = false;
    }
}

void Renderer::BuildRealProviders(const FrameContext &frame, const MainQueueLists &lists) const {
    bool &mainRealSupported = *lists.supported;
    auto &mainRealProviders = *lists.providers;
    if (!mainRealSupported) return;
    const std::vector<std::uint8_t> &eligible = *lists.eligible;
    auto providers = frame.mips.mainWorldDraws ? BuildNativeDeferredCollectedProviders(
            *frame.mips.mainWorldDraws, eligible, NativeVisualViewPose(frame.camera.view)) : BuildNativeDeferredWorldProviders(
            CollectNativeWorldPlaneObjects(*worldPlaneCullScene_, frame.camera.worldPlanes,
                    frame.diagnostics.forceMipLevel == nullptr ? &frame.mips.main : nullptr),
            eligible, NativeVisualViewPose(frame.camera.view),
            frame.diagnostics.forceMipLevel == nullptr ? &frame.mips.main : nullptr);
    if (providers) mainRealProviders = std::move(*providers);
    else mainRealSupported = false;
}

void Renderer::BuildRealQueue(const FrameContext &frame, const MainQueueLists &lists) const {
    const auto &clouds = *lists.clouds;
    auto &mainRealSelected = *lists.selected;
    const bool mainRealSupported = *lists.supported;
    auto &mainRealProviders = *lists.providers;
    auto &mainRealQueue = *lists.queue;
    if (!mainRealSupported) return;
    AppendMainRealCorpus(frame, lists_.drawFrameLists.vehicleDistance, true, &mainRealProviders);
    AppendMainRealCorpus(frame, clouds, false, &mainRealProviders);
    for (std::uint32_t index = 0u; index < mainRealProviders.size(); ++index) {
        const auto &provider = mainRealProviders[index];
        mainRealQueue.push_back(MakeNativeDeferredRealKey(index, provider.center, provider.modelView));
        for (const auto source : provider.sources) mainRealSelected[source] = 1u;
    }
    // (Sorted where it draws, with the falling leaves the frame's births
    // update after this runs.)
}

void Renderer::SortClouds(const FrameContext &frame, const MainQueueLists &lists) const {
    SortByDescendingKey(*lists.clouds, [&](const sandbox::PhysicsSandboxRenderInstance *instance) { return CloudDistanceSquared(frame, instance); }, true);
}

}  // namespace foreverviewer
