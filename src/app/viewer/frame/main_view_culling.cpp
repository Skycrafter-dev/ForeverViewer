#include "app/viewer/frame/main_view_culling.h"

#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/frame_scheduler.h"
#include "app/viewer/frame/mip_selection.h"
#include "app/viewer/native_cloud_visibility.h"
#include "app/viewer/native_visual_projection.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/vdep_fence.h"

#include <optional>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

namespace {

// RenderTree's box test (NativeCloudVisibility::Intersects of the box
// through the camera) decided from the box's world bounds alone where that
// is clearly right, in binary64: rejected (true) when a sphere around the
// box lies wholly outside the frustum's tests (they reject a box inside a
// rejected one), kept (false) when the box's centre, which the native box
// shares, lies within them (they keep every box around such a centre);
// empty otherwise. The margin (1e-4 of the magnitudes involved) is far
// beyond the native arithmetic's error (about 2^-19 of them).
std::optional<bool> WorldBoundsDecided(const std::array<double, 6> &world, const NativeVisualTransform::Pose &camera,
                                       const NativeWorldFrustum &frustum) {
    if (frustum.orthographic || !(world[3] >= 0.0)) return std::nullopt;
    double view[3];
    double magnitude = 1.0;
    for (std::size_t axis = 0u; axis < 3u; ++axis) {
        view[axis] = static_cast<double>(camera[axis * 3u]) * world[0] + static_cast<double>(camera[axis * 3u + 1u]) * world[1] +
                static_cast<double>(camera[axis * 3u + 2u]) * world[2] + static_cast<double>(camera[9u + axis]);
        magnitude += std::fabs(world[axis]) + std::fabs(static_cast<double>(camera[9u + axis])) + std::fabs(view[axis]);
    }
    const double radius = std::sqrt(world[3] * world[3] + world[4] * world[4] + world[5] * world[5]);
    magnitude += 2.0 * radius;
    if (!(magnitude < 1e12)) return std::nullopt;
    const auto &v = frustum.values;
    double slopes = 1.0;
    for (const std::size_t at : {0u, 1u, 3u, 4u}) slopes += std::fabs(static_cast<double>(v[at]));
    const double margin = 1e-4 * magnitude * slopes;
    // Rejected: the sphere's view box (the native box's bounds) fails a test.
    const double maximumZ = view[2] + radius, minimumZ = view[2] - radius;
    if (v[2] > maximumZ + margin || v[5] < minimumZ - margin) return true;
    const double left = (std::signbit(v[0]) ? maximumZ : minimumZ) * v[0];
    const double bottom = (std::signbit(v[1]) ? maximumZ : minimumZ) * v[1];
    const double right = (std::signbit(v[3]) ? minimumZ : maximumZ) * v[3];
    const double top = (std::signbit(v[4]) ? minimumZ : maximumZ) * v[4];
    if (view[0] - radius > right + margin || view[0] + radius < left - margin || view[1] - radius > top + margin ||
            view[1] + radius < bottom - margin)
        return true;
    // Kept: the centre within every test (the native bounds hold it).
    if (v[2] < view[2] - margin && v[5] > view[2] + margin && view[0] < view[2] * v[3] - margin &&
            view[0] > view[2] * v[0] + margin && view[1] < view[2] * v[4] - margin && view[1] > view[2] * v[1] + margin)
        return false;
    return std::nullopt;
}

// FOREVERVIEWER_CHECK_WORLD_BOUNDS: the exact way runs too, and any
// disagreement is reported.
bool CheckWorldBounds() {
    static const bool check = std::getenv("FOREVERVIEWER_CHECK_WORLD_BOUNDS") != nullptr;
    return check;
}

void NoteWorldBoundsCheck(bool decided, bool exact, const char *what, std::size_t index) {
    static std::atomic<std::uint64_t> tests{0}, differ{0};
    if (decided != exact) {
        ++differ;
        std::fprintf(stderr, "world bounds: %s %zu decided %d, exact %d\n", what, index, decided, exact);
    }
    if (++tests % 500000u == 0u)
        std::fprintf(stderr, "world bounds: %llu decided tests checked, %llu differ\n",
                     static_cast<unsigned long long>(tests.load()), static_cast<unsigned long long>(differ.load()));
}

}  // namespace

// Starts the frame's main-view culling: its switches, the plane cull
// scene's verdicts and, unless lazy, every high-MIP branch's test.
void Renderer::PrepareMainViewCulling(MainViewCulling &culling, const FrameContext &frame,
                                      const FrameScheduler &scheduler, bool lazyBranches) {
    culling.disableScene = CACHED_GETENV("FOREVERVIEWER_NO_SCENE_CULLING") != nullptr;
    culling.disableFence = CACHED_GETENV("FOREVERVIEWER_NO_FENCE_CULLING") != nullptr;
    culling.worldPlaneVisibility = worldPlaneCullScene_
            ? NativeWorldPlaneVisibility(*worldPlaneCullScene_, frame.camera.worldPlanes)
            : std::vector<std::uint8_t>{};
    culling.viewPose = NativeVisualViewPose(frame.camera.view);
    // With the resident window's GPU tests (which test the branches), the
    // CPU tests a branch only when asked (an instance's chain of branches,
    // each tested once); else every branch, each instance of the rejected
    // ones marked.
    culling.lazyBranches = lazyBranches;
    culling.highMipBranchRejected.assign(lazyBranches ? 0u : scene_->instances.size(), 0u);
    culling.branchKnown = std::vector<std::atomic<std::uint8_t>>(lazyBranches ? scene_->highMipBranches.size() : 0u);
    if (!culling.lazyBranches) {
        std::vector<std::uint8_t> mainBranchRejected(scene_->highMipBranches.size(), 0u);
        scheduler.Chunks(scene_->highMipBranches.size(), 128u, [&](std::size_t, std::size_t firstBranch,
                                                                 std::size_t lastBranch) {
            for (std::size_t branchIndex = firstBranch; branchIndex < lastBranch; ++branchIndex) {
                const auto &branch = scene_->highMipBranches[branchIndex];
                const std::size_t first = branch.firstInstanceIndex;
                if (first > scene_->instances.size() ||
                    branch.instanceCount > scene_->instances.size() - first) continue;
                mainBranchRejected[branchIndex] = MainBranchRejected(culling, frame, branchIndex) ? 1u : 0u;
            }
        });
        MarkRejectedBranches(mainBranchRejected, culling.highMipBranchRejected);
    }
    // Each instance's result, once tested (0 untested, 1 kept, 2 rejected);
    // workers test the main opaque list (drawVisibleAfter).
    culling.worldRejection = std::vector<std::atomic<std::uint8_t>>(scene_->instances.size());
    culling.opaqueVisible = std::vector<std::atomic<std::uint8_t>>(scene_->instances.size());
}

// A valid high-MIP branch rejected by the camera (RenderTree's test of
// its box through its parent's model-view).
bool Renderer::MainBranchRejected(const MainViewCulling &culling, const FrameContext &frame,
                                  std::size_t branchIndex) const {
    const BranchPoses &range = branches_.poseRanges[branchIndex];
    const NativeCloudVisibility::Box box{
            range.box[0], range.box[1], range.box[2], range.box[3], range.box[4], range.box[5]};
    const auto *pose = branches_.poses.data() + range.first;
    // Decided in binary64 when clearly so (see MainBranchFilterMode()).
    const int filter = MainBranchFilterMode();
    std::optional<bool> bounded;
    if (filter == 1 && branchIndex < branches_.highMipBranchWorldBoxes.size()) {
        bounded = WorldBoundsDecided(branches_.highMipBranchWorldBoxes[branchIndex], culling.viewPose,
                                     NativeWorldFrustum{false, frame.camera.frustum});
        if (bounded && !CheckWorldBounds()) return *bounded;
    }
    std::optional<bool> filtered;
    if (filter != 0) {
        filtered = NativeCloudVisibility::FilteredRejected(pose, range.count, culling.viewPose, box,
                                                           NativeWorldFrustum{false, frame.camera.frustum});
        if (filtered && filter == 1 && !bounded) return *filtered;
    }
    auto parentView = NativeVisualTransform::Compose(pose[0], culling.viewPose);
    for (std::uint32_t local = 1u; local < range.count; ++local) {
        parentView = NativeVisualTransform::Compose(pose[local], parentView);
    }
    const bool rejected = !NativeCloudVisibility::Intersects(
            NativeWorldFrustum{false, frame.camera.frustum}, NativeCloudVisibility::Transform(box, parentView));
    if (bounded) NoteWorldBoundsCheck(*bounded, rejected, "branch", branchIndex);
    if (filter == 2) {
        static std::atomic<long> tests{0}, decided{0};
        const long count = ++tests;
        if (filtered) {
            ++decided;
            if (*filtered != rejected) {
                std::fprintf(stderr, "branch filter: branch %zu decided %d, exact %d\n", branchIndex, *filtered, rejected);
                std::abort();
            }
        }
        if (count % 1000000 == 0) {
            std::fprintf(stderr, "branch filter: %ld tests, %ld decided, 0 differ\n", count, decided.load());
        }
    }
    return rejected;
}

bool Renderer::MainInRejectedBranch(MainViewCulling &culling, const FrameContext &frame, std::size_t scene) const {
    if (!culling.lazyBranches) return culling.highMipBranchRejected[scene] != 0u;
    // Outermost first: a rejected branch spares testing those it holds.
    std::array<std::uint32_t, 64> chain;
    std::size_t depth = 0u;
    for (std::uint32_t branch = branches_.instanceBranch[scene]; branch != ~0u; branch = branches_.parent[branch]) {
        if (depth == chain.size()) {
            // (Deeper than kept: the rest innermost first.)
            std::atomic<std::uint8_t> &known = culling.branchKnown[branch];
            std::uint8_t value = known.load(std::memory_order_relaxed);
            if (value == 0u) {
                value = MainBranchRejected(culling, frame, branch) ? 2u : 1u;
                known.store(value, std::memory_order_relaxed);
            }
            if (value == 2u) return true;
            continue;
        }
        chain[depth++] = branch;
    }
    while (depth-- > 0u) {
        std::atomic<std::uint8_t> &known = culling.branchKnown[chain[depth]];
        std::uint8_t value = known.load(std::memory_order_relaxed);
        if (value == 0u) {
            value = MainBranchRejected(culling, frame, chain[depth]) ? 2u : 1u;
            known.store(value, std::memory_order_relaxed);
        }
        if (value == 2u) return true;
    }
    return false;
}

bool Renderer::MainWorldGeometryTest(MainViewCulling &culling, const FrameContext &frame,
                                     const sandbox::PhysicsSandboxRenderInstance &instance) const {
    const std::size_t index = static_cast<std::size_t>(&instance - scene_->instances.data());
    // (Its flags packed where made, else from the instance.)
    std::uint8_t flags = 0u;
    if (index < branches_.cullFlags.size()) {
        flags = branches_.cullFlags[index];
    } else {
        if (instance.dynamicVehicle || instance.dynamicCloud ||
                instance.renderLayer != sandbox::PhysicsSandboxRenderLayer::World)
            flags |= BranchTree::CullNever;
        if (instance.staticVisionCorpus) flags |= BranchTree::CullCorpus;
        if (instance.highMipLeaf && instance.staticVisionCorpus) flags |= BranchTree::CullLeaf;
    }
    if ((flags & BranchTree::CullNever) != 0u) return false;
    if (culling.worldPlaneVisibility.size() == scene_->instances.size() &&
        culling.worldPlaneVisibility[index] == 0u) return true;
    if ((flags & BranchTree::CullCorpus) != 0u && MainInRejectedBranch(culling, frame, index)) return true;
    if ((flags & BranchTree::CullLeaf) != 0u) {
        std::optional<bool> bounded;
        if (MainBranchFilterMode() == 1 && index < branches_.leafWorldBoxes.size()) {
            bounded = WorldBoundsDecided(branches_.leafWorldBoxes[index], culling.viewPose,
                                         NativeWorldFrustum{false, frame.camera.frustum});
            if (bounded && !CheckWorldBounds()) return *bounded;
        }
        const auto &leaf = *instance.highMipLeaf;
        const NativeCloudVisibility::Box box{
                leaf.boundsCenter.x, leaf.boundsCenter.y, leaf.boundsCenter.z,
                leaf.boundsHalfExtents.x, leaf.boundsHalfExtents.y, leaf.boundsHalfExtents.z};
        const auto parentPose = NativeVisualWorldPose(ToMatrix(leaf.parentTransform));
        // (Decided in binary64 when clearly so, as the branches.)
        if (const auto rejected = NativeCloudVisibility::FilteredRejected(
                    &parentPose, 1u, culling.viewPose, box, NativeWorldFrustum{false, frame.camera.frustum});
            rejected && MainBranchFilterMode() == 1 && !bounded) {
            return *rejected;
        }
        const auto parentView = NativeVisualTransform::Compose(parentPose, NativeVisualViewPose(frame.camera.view));
        // RenderStaticGridTree -> RenderTree: test the retained tree box
        // through the parent camera pose, not the flattened visual pose.
        const bool rejected = !NativeCloudVisibility::Intersects(NativeWorldFrustum{false, frame.camera.frustum},
                NativeCloudVisibility::Transform(box, parentView));
        if (bounded) NoteWorldBoundsCheck(*bounded, rejected, "leaf", index);
        return rejected;
    }
    return false;
}

bool Renderer::MainWorldGeometryRejected(MainViewCulling &culling, const FrameContext &frame,
                                         const sandbox::PhysicsSandboxRenderInstance &instance) const {
    std::atomic<std::uint8_t> &known = culling.worldRejection[&instance - scene_->instances.data()];
    std::uint8_t value = known.load(std::memory_order_relaxed);
    if (value == 0u) {
        value = MainWorldGeometryTest(culling, frame, instance) ? 2u : 1u;
        known.store(value, std::memory_order_relaxed);
    }
    return value == 2u;
}

// True when an instance's conservative world box lies wholly outside one
// of the planes, so drawing it would rasterize nothing.
bool Renderer::OutsideFrustumPlanes(const FrameContext &frame, const sandbox::PhysicsSandboxRenderInstance *instance,
                                    bool cullDeformedFence, PlaneRange planes) const {
    const std::size_t index = static_cast<std::size_t>(
            instance - scene_->instances.data());
    // The packed box (BuildInstanceFrustumBoxes): sprites, morphs and
    // instances without bounds are never culled here.
    if (index >= instanceFrustumBoxes_.size()) return false;
    const InstanceFrustumBox &box = instanceFrustumBoxes_[index];
    if (box.kind == InstanceFrustumBox::Never ||
        (box.kind == InstanceFrustumBox::Fence && !cullDeformedFence)) {
        return false;
    }
    glm::vec3 center(box.center[0], box.center[1], box.center[2]);
    glm::vec3 half(box.half[0], box.half[1], box.half[2]);
    if (box.kind == InstanceFrustumBox::Fence) {
        const auto &mesh = scene_->meshes[instance->meshIndex];
        const glm::mat4 model = ToMatrix(instance->worldTransform);
        const glm::vec3 localEye = glm::vec3(
                glm::inverse(model) * glm::vec4(frame.camera.position, 1.0f));
        const float maximumDepth = NativeVDepMipMaximum(
                instance->lodFarDistance,
                frame.mips.projectionFactor);
        float minimumX = std::numeric_limits<float>::max();
        float maximumX = std::numeric_limits<float>::lowest();
        const auto testZ = [&](float z) {
            const float depth = std::abs(z - localEye.z);
            const float radius = depth > maximumDepth
                    ? 0.0f : depth * 0.5f;
            for (float x : {mesh.boundsMin.x, mesh.boundsMax.x}) {
                const float deformedX = localEye.x +
                        std::clamp(x - localEye.x, -radius, radius);
                minimumX = std::min(minimumX, deformedX);
                maximumX = std::max(maximumX, deformedX);
            }
        };
        testZ(mesh.boundsMin.z);
        testZ(mesh.boundsMax.z);
        for (float z : {localEye.z, localEye.z - maximumDepth,
                        localEye.z + maximumDepth}) {
            if (z >= mesh.boundsMin.z && z <= mesh.boundsMax.z) {
                testZ(z);
            }
        }
        if (mesh.boundsMin.z < localEye.z - maximumDepth ||
            mesh.boundsMax.z > localEye.z + maximumDepth) {
            minimumX = std::min(minimumX, localEye.x);
            maximumX = std::max(maximumX, localEye.x);
        }
        const glm::vec3 localMinimum(minimumX, mesh.boundsMin.y,
                                     mesh.boundsMin.z - 0.4f);
        const glm::vec3 localMaximum(maximumX, mesh.boundsMax.y,
                                     mesh.boundsMax.z + 0.4f);
        const glm::vec3 localCenter =
                (localMinimum + localMaximum) * 0.5f;
        const glm::vec3 localHalf =
                (localMaximum - localMinimum) * 0.5f;
        center = glm::vec3(model * glm::vec4(localCenter, 1.0f));
        const glm::mat3 rotation(model);
        half = glm::mat3(glm::abs(rotation[0]),
                         glm::abs(rotation[1]),
                         glm::abs(rotation[2])) * localHalf;
    }
    return OutsideBoxPlanes(center, half, planes);
}

bool Renderer::OutsideBoxPlanes(const glm::vec3 &center, const glm::vec3 &half, PlaneRange planes) {
    for (const glm::vec4 &plane : planes) {
        const glm::vec3 normal(plane);
        if (glm::dot(normal, center) + plane.w +
                    glm::dot(glm::abs(normal), half) < -0.5f) {
            return true;
        }
    }
    return false;
}

// Whether an instance lies outside the scene camera's frustum (never when
// `disabled`).
bool Renderer::OutsideSceneFrustum(const FrameContext &frame, const sandbox::PhysicsSandboxRenderInstance *instance, bool disabled,
                                   bool cullDeformedFence) const {
    if (disabled) return false;
    return OutsideFrustumPlanes(frame, instance, cullDeformedFence, frame.camera.scenePlanes);
}

}  // namespace foreverviewer
