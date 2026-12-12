#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/instance_poses.h"
#include "app/viewer/native_camera_projection.h"
#include "app/viewer/native_packed_geometry.h"
#include "app/viewer/native_texture_post.h"
#include "app/viewer/native_water_camera.h"
#include "app/viewer/native_water_coordinates.h"
#include "app/viewer/native_water_multisample_target.h"
#include "app/viewer/native_water_row_copy.h"
#include "app/viewer/native_water_targets.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/renderer_water_capture.h"
#include "app/viewer/world_light_binding.h"
#include "engine/rendering/native_shader_projection.h"
#include "engine/rendering/native_water_geometry.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_bitmap_render.h"
#include "engine/resources/plug_file_img.h"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

// Makes the mips of the captures published since the last flush, the chains
// of several captures side by side (Gpu::GenerateMipmaps), before anything
// reads them.
void Renderer::FlushWaterMips() {
    if (lists_.pendingWaterMips.empty()) return;
    gpu_->GenerateMipmaps(lists_.pendingWaterMips.data(), lists_.pendingWaterMips.size());
    lists_.pendingWaterMips.clear();
}

// A drawn capture into the textures the materials sample: resolved or
// copied row-flipped to the native layout, post-processed as its bitmap
// asks, and queued for its mips. (`topOrigin`: the capture drew with the
// top-left origin into its multisample target.)
void Renderer::PublishWaterCapture(WaterCapture &capture, bool topOrigin) {
    auto &target = *capture.target;
    if (topOrigin) {
        if (!water_.resolve || !ResolveNativeWaterMultisampleTarget(*gpu_, target.multisample,
                target.nativeColor, *water_.resolve)) water_.resolveState = 2u;
    } else {
        CopyNativeWaterTextureRows(*gpu_, gpu_->ImageOf(target.color),
                gpu_->ImageOf(target.nativeColor), target.width, target.height);
    }
    const auto *bitmap = capture.bitmap;
    const auto *render = bitmap ? bitmap->RenderPayload() : nullptr;
    const auto flags = render ? render->NativeFlags() : std::array<std::uint32_t, 2>{};
    const bool postProcess = (flags[1] & 0xffu) != 0u || ((flags[0] >> 14u) & 0xffu) > 1u;
    if (postProcess) {
        if (!water_.texturePost) water_.texturePost = std::make_unique<NativeTexturePost>(*gpu_);
        const auto *waterRender = dynamic_cast<const CPlugBitmapRenderWater *>(render);
        const auto originFlags = NativePlanarTextureOriginFlags(bitmap->NativeFlags()[2], flags[0],
                waterRender ? waterRender->WaterFlags() : 0u);
        water_.texturePost->Apply(target.nativeColor, target.width,
                target.height, flags, (originFlags & 0x400u) != 0u);
    }
    if (topOrigin || postProcess) {
        CopyNativeWaterTextureRows(*gpu_, gpu_->ImageOf(target.nativeColor),
                gpu_->ImageOf(target.color), target.width, target.height);
    }
    lists_.pendingWaterMips.push_back(target.color);
    lists_.pendingWaterMips.push_back(target.nativeColor);
    // Diagnostic: with a raw stage dump active, the published capture too.
    if (!stageRawDumpPrefix_.empty()) {
        static int serial = 0;
        const std::string name = std::string(capture.reflection ? "water-reflect" : "water-refract") +
                std::to_string(serial++ % 8) + "-" + std::to_string(target.width) + "x" + std::to_string(target.height);
        DumpFrameStage(name.c_str(), target.color, 0u);
    }
}

// Background lists may draw after the opaque world where it left the target
// as cleared, marked by a zero stencil (see the main pass); this then writes
// the cleared depth back there, leaving the state as it found it.
void Renderer::ResetUncoveredDepth(vk::DrawState &ds) {
    const auto saved = ds.Save();
    ds.DepthTest(true);
    ds.DepthCompare(VK_COMPARE_OP_ALWAYS);
    ds.DepthWrite(true);
    ds.CullEnable(false);
    // The triangle writes no clip distance.
    ds.ClipPlaneEnable(0, false);
    ds.ColorMask(false, false, false, false);
    ds.UseProgram(depthResetProgram_.get());
    ds.Vertices() = geometry_.skyVertexInput;
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    ds.Draw(3u);
    ds.Restore(saved);
}

// Draws the frame's water captures (those the water admits, each once per
// bitmap) into their targets, then binds the scene target again with the
// captures' sampler address modes.
void Renderer::DrawWaterCaptures(vk::DrawState &ds, const FrameContext &frame, std::deque<WaterCapture> &waterCaptures,
                                 WaterCaptureFrame &waterCaptureFrame) {
    // (CaptureOmits' per-material selections, sized here, before workers ask.)
    if (captureSelections_.size() != materials_.nativeShaders.size())
        captureSelections_ = std::vector<std::atomic<std::uint64_t>>(materials_.nativeShaders.size());
    gpu_->SetTarget(TextureTarget(*gpu_, targets_.sceneColorTexture, targets_.sceneDepthTexture));
    const std::int32_t stencilBits =
            (vk::FormatAspect(gpu_->ImageOf(targets_.sceneDepthTexture).Desc().format) & VK_IMAGE_ASPECT_STENCIL_BIT) != 0u
            ? 8 : 0;
    // Water materials outside the water list draw in captures too, and
    // then sample the captures published before them, mips included.
    const auto readsCaptures = [&](const auto &list) {
        return std::any_of(list.begin(), list.end(), [&](const sandbox::PhysicsSandboxRenderInstance *instance) {
            return instance->materialIndex < scene_->materials.size() &&
                    scene_->materials[instance->materialIndex].water;
        });
    };
    bool capturesReadCaptures = false;
    if (capture_.cullEntries.size() != scene_->instances.size()) {
        using Entry = NativeWaterCaptureCullEntry;
        capture_.cullEntries.assign(scene_->instances.size(), Entry{});
        capture_.cullMips.clear();
        capture_.vehicleParts.clear();
        for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
            const auto &instance = scene_->instances[index];
            Entry &entry = capture_.cullEntries[index];
            const bool materialValid = instance.materialIndex < scene_->materials.size();
            entry.material = instance.materialIndex;
            entry.visibleId = instance.visibleId;
            entry.lod = instance.lodLevel;
            if (instance.visible && instance.meshIndex < geometry_.meshes.size() && materialValid &&
                materials_.drawFacts[instance.materialIndex].raceColorDrawable) entry.flags |= Entry::Eligible;
            if (instance.dynamicVehicle) entry.flags |= Entry::Vehicle;
            if (instance.dynamicVehicle && instance.dynamicVehicleIndex == 1u) entry.flags |= Entry::GhostVehicle;
            entry.mipFirst = static_cast<std::uint32_t>(capture_.cullMips.size());
            for (const auto &binding : instance.mipBindings)
                capture_.cullMips.push_back({binding.selectorIndex, binding.level});
            entry.mipCount = static_cast<std::uint32_t>(capture_.cullMips.size()) - entry.mipFirst;
            // outsideFrustumPlanes' instances (captures never cull deformed fences).
            const int materialMode = instance.materialIndex < materials_.modes.size()
                    ? materials_.modes[instance.materialIndex] : -1;
            if (index < staticLightInteractions_.size() && staticLightInteractions_[index].valid &&
                instance.meshIndex < scene_->meshes.size() && !scene_->meshes[instance.meshIndex].sprite &&
                materialMode != 37 && materialMode != 22) {
                entry.flags |= Entry::Cullable;
                entry.center = staticLightInteractions_[index].boundsCenter;
                entry.half = staticLightInteractions_[index].boundsHalfExtent;
            } else if (instance.dynamicVehicle && instance.meshIndex < scene_->meshes.size() &&
                       !scene_->meshes[instance.meshIndex].sprite && materialMode != 37 && materialMode != 22 &&
                       materialMode != 26 &&
                       !(materialMode == 6 && scene_->meshes[instance.meshIndex].indices.size() == 25812u)) {
                // Its mesh bounds as static instances' (BuildStaticLightInteractions),
                // moved with the part each frame. Not the rear lights (26)
                // nor the main body (nativeMainVehicleBody): their draws
                // leave depth compare and polygon offset state to the
                // draws after them.
                const auto &mesh = scene_->meshes[instance.meshIndex];
                capture_.vehicleParts.push_back({static_cast<std::uint32_t>(index),
                        {(mesh.boundsMin.x + mesh.boundsMax.x) * 0.5f, (mesh.boundsMin.y + mesh.boundsMax.y) * 0.5f,
                         (mesh.boundsMin.z + mesh.boundsMax.z) * 0.5f, (mesh.boundsMax.x - mesh.boundsMin.x) * 0.5f,
                         (mesh.boundsMax.y - mesh.boundsMin.y) * 0.5f, (mesh.boundsMax.z - mesh.boundsMin.z) * 0.5f}});
            }
            if (materialValid) {
                const auto &material = scene_->materials[instance.materialIndex];
                const auto requirements = materials_.preparedShaderRequirements[instance.materialIndex].value_or(
                        material.effectiveShaderRequirementFlags.value_or(material.shaderRequirementFlags));
                if (NativeShaderProjection::IgnoresUserClipPlanes(requirements)) entry.flags |= Entry::IgnoresClip;
                if (instance.renderLayer != sandbox::PhysicsSandboxRenderLayer::Background &&
                    (material.shaderRequirementFlags & 0x40000u) != 0u) entry.flags |= Entry::FogSkips;
            }
        }
        capture_.cullShaderVisibleIds.resize(scene_->materials.size());
        for (std::size_t material = 0u; material < scene_->materials.size(); ++material)
            capture_.cullShaderVisibleIds[material] = scene_->materials[material].shaderVisibleId;
    }
    for (const ClassifiedLists::List *list : std::initializer_list<const ClassifiedLists::List *>{&lists_.classifiedLists.backgroundOpaque, &lists_.classifiedLists.backgroundTransparent, &lists_.classifiedLists.backgroundAdditive,
             &lists_.classifiedLists.backgroundAlphaAdditive, &lists_.drawFrameLists.vehicleOpaque, &lists_.drawFrameLists.vehicleDistance, &lists_.drawFrameLists.vehicleAdditive, &lists_.drawFrameLists.vehicleAlphaAdditive,
             &lists_.drawFrameLists.clouds}) {
        capturesReadCaptures = capturesReadCaptures || readsCaptures(*list);
    }
    for (const auto &entry : lists_.drawFrameLists.worldSpecial412) {
        const auto &instance = scene_->instances[entry.instanceIndex];
        capturesReadCaptures = capturesReadCaptures || (instance.materialIndex < scene_->materials.size() &&
                scene_->materials[instance.materialIndex].water);
    }
    for (const std::uint32_t sprite : lists_.lowQualitySpriteInstances) {
        const auto &instance = scene_->instances[sprite];
        capturesReadCaptures = capturesReadCaptures || (instance.materialIndex < scene_->materials.size() &&
                scene_->materials[instance.materialIndex].water);
    }
    // The vehicle parts' boxes in this frame, so that the captures' plane
    // tests leave out the parts wholly outside them as other instances.
    for (const auto &[index, local] : capture_.vehicleParts) {
        const auto &instance = scene_->instances[index];
        if (instance.meshIndex < geometry_.meshes.size() && geometry_.meshes[instance.meshIndex].spritePositionStream) continue;
        if (index < worldPacked_.positionOffsets.size() &&
            worldPacked_.positionOffsets[index] != NativePackedWorldPositions::Missing) continue;
        const glm::mat4 model = frame.poses.Model(instance);
        const glm::vec3 center = glm::vec3(model * glm::vec4(local[0], local[1], local[2], 1.0f));
        const glm::mat3 rotation(model);
        const glm::vec3 half = glm::mat3(glm::abs(rotation[0]), glm::abs(rotation[1]), glm::abs(rotation[2])) *
                glm::vec3(local[3], local[4], local[5]);
        auto &entry = capture_.cullEntries[index];
        entry.center = {center.x, center.y, center.z};
        entry.half = {half.x, half.y, half.z};
        entry.flags |= NativeWaterCaptureCullEntry::Cullable;
    }
    for (auto &capture : waterCaptures) {
        if (capture.standIn != 0u || capture.target->width == 0 || capture.target->height == 0) continue;
        if (capturesReadCaptures) FlushWaterMips();
        // Admission is per bitmap, before binding its capture target.
        const auto admission = NativeWaterGeometry::AdmitCapture(static_cast<std::uint32_t>(stencilBits),
                capture.metadata->waterFlags.value_or(0u), false, scene_->water.has_value(),
                frame.waterZone.enabled != 0u, water_.geometry,
                {frame.camera.nativePose[9], frame.camera.nativePose[10], frame.camera.nativePose[11]},
                frame.waterZone.position[1], frame.waterZone.geometryPlanes);
        if (!admission.skip) DrawWaterCapture(waterCaptureFrame, capture, static_cast<std::uint32_t>(stencilBits));
    }
    FlushWaterMips();
    gpu_->SetTarget(TextureTarget(*gpu_, targets_.sceneColorTexture, targets_.sceneDepthTexture));
    ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(frame.width), static_cast<float>(frame.height));
    ds.UseProgram(worldProgram_.program.get());
    ds.Set(worldProgram_.inverseViewportSlot, 1.0f / static_cast<float>(frame.width), 1.0f / static_cast<float>(frame.height));
    ds.SetMatrix4(worldProgram_.viewProjectionSlot, glm::value_ptr(frame.camera.viewProjection), 1, false);
    ds.SetFloats(worldProgram_.cameraPositionSlot, glm::value_ptr(frame.camera.position), 3u, 1);
    ds.Set(worldProgram_.clipEnabledSlot, false);
    ds.DepthTest(true);
    ds.DepthWrite(true);
    ds.CullEnable(true);
    ds.CullFace(VK_CULL_MODE_BACK_BIT);
    constexpr VkSamplerAddressMode waterAddresses[]{
            VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER};
    for (const auto &capture : waterCaptures) {
        if (capture.standIn != 0u) continue;
        const auto &bitmap = *capture.metadata;
        const auto address = NativeWorldSamplerAddress(bitmap.archivedSamplerFlags, bitmap.archivedFlags4c);
        for (const auto texture : {capture.target->color, capture.target->nativeColor}) {
            gpu_->Sampling(texture).addressU = waterAddresses[address[0]];
            gpu_->Sampling(texture).addressV = waterAddresses[address[1]];
        }
    }
}

// The water materials' native render targets sized to the frame's viewport
// (InstallScene requires them before any retained resource is admitted).
void Renderer::PrepareWaterTargets(int width, int height) {
    if (nativeWorldResources_ &&
            (water_.targetViewportWidth != width || water_.targetViewportHeight != height)) {
        auto resources = nativeWorldResources_->Enter();
        std::unordered_set<CPlugBitmap *> prepared;
        for (const auto &targets : materials_.nativeWaterTargets) {
            for (auto *bitmap : targets) {
                if (bitmap != nullptr && prepared.insert(bitmap).second) {
                    // InstallScene requires a decoded SystemConfig before any
                    // retained resources are admitted. This is not WaterReflection.
                    bitmap->PrepareWaterRenderTarget(static_cast<u32>(width), static_cast<u32>(height), true);
                }
            }
        }
        water_.targetViewportWidth = width;
        water_.targetViewportHeight = height;
    }
}

// The frame's water captures, one per capture target (a stand-in per
// reflection with FOREVERVIEWER_WATER_STAND_IN), each material's reflection
// and refraction slots pointing at theirs. False when a target cannot be
// made: the frame is then not drawn.
bool Renderer::CollectWaterCaptures(const FrameCamera &camera, const std::array<float, 4> &waterPlane,
                                    std::deque<WaterCapture> &waterCaptures,
                                    std::vector<std::array<WaterCapture *, 2>> &materialWaterCaptures) {
    std::unordered_map<const void *, std::size_t> captureIdentities;
    if (!water_.targets) water_.targets = std::make_unique<NativeWaterTargets>(*gpu_);
    for (std::size_t materialIndex = 0; materialIndex < scene_->materials.size(); ++materialIndex) {
        const auto &material = scene_->materials[materialIndex];
        if (!material.water) continue;
        for (const auto &metadata : material.bitmaps) {
            if (!metadata.waterFrustum) continue;
            const unsigned slot = metadata.samplerName == "Refrac" ? 1u : 0u;
            if (slot == 0u && metadata.samplerName != "Reflect" && metadata.samplerName != "RenderEnv") continue;
            auto *bitmap = materials_.nativeWaterTargets[materialIndex][slot];
            const bool reflectionSlot = bitmap ? (metadata.waterFlags.value_or(0u) & 2u) != 0u : slot == 0u;
            // FOREVERVIEWER_WATER_STAND_IN=1 (for measurements) leaves the
            // reflection capture out: water samples its clear colour.
            static const bool reflectionStandIn = CACHED_GETENV("FOREVERVIEWER_WATER_STAND_IN") != nullptr;
            const bool standIn = reflectionSlot && reflectionStandIn;
            NativeWaterTarget *target = standIn ? nullptr : &water_.targets->Get(bitmap, slot);
            const auto inserted = captureIdentities.emplace(
                    standIn ? static_cast<const void *>(&metadata) : static_cast<const void *>(target),
                    waterCaptures.size());
            if (inserted.second) waterCaptures.emplace_back();
            // Missing retained identities keep the previous pair and its
            // last-material metadata, rather than allocating per material.
            if (inserted.second || bitmap == nullptr) {
                auto &capture = waterCaptures[inserted.first->second];
                capture.metadata = &metadata;
                capture.bitmap = bitmap;
                capture.target = target;
                capture.standIn = standIn ? WaterReflectionStandIn(metadata.waterClearColor.value_or(0u)) : 0u;
                capture.reflection = reflectionSlot;
                capture.fogTextureIndex = materials_.waterFogTextureIndices[materialIndex];
                const auto *image = bitmap ? bitmap->Image() : nullptr;
                const int targetWidth = image ? static_cast<int>(image->Width()) : water_.requestedWaterTargetWidth;
                const int targetHeight = image ? static_cast<int>(image->Height()) : water_.requestedWaterTargetHeight;
                if (!standIn && targetWidth > 0 && targetHeight > 0 && !capture.target->Ensure(targetWidth, targetHeight))
                    return false;
                // RenderWater +176 is constructor state, not archived.
                capture.frustum = NativeWaterCaptureFrustum(camera.frustum, camera.frustum, camera.nativePose,
                        metadata.waterFlags.value_or(0u), metadata.waterWaveStep.value_or(0.0f), 0.0f);
                capture.nativeProjection = NativeFrustumMath::Projection(false, capture.frustum, true, 1u);
                capture.projection = NativeCameraOpenGlProjection(capture.nativeProjection);
                capture.camera = BuildNativeWaterCamera(camera.nativePose, capture.reflection ? &waterPlane : nullptr);
                capture.view = glm::make_mat4(NativeWaterCameraOpenGlView(capture.camera).data());
                capture.viewProjection = capture.projection * capture.view;
                capture.coordinates = NativeWaterDirectionProjection(capture.camera, capture.frustum,
                        metadata.waterFlags.value_or(0u));
            }
            materialWaterCaptures[materialIndex][slot] = &waterCaptures[inserted.first->second];
        }
    }
    return true;
}

std::uint32_t Renderer::WaterSceneRenders(const FrameContext &frame, MainViewCulling &culling,
                                          std::deque<WaterCapture> &waterCaptures) {
    if (lists_.classifiedLists.water.empty()) return 0u;
    const std::uint32_t stencilBits =
            (vk::FormatAspect(gpu_->ImageOf(targets_.sceneDepthTexture).Desc().format) & VK_IMAGE_ASPECT_STENCIL_BIT) != 0u
            ? 8u : 0u;
    const auto ownInstances = [&](const WaterCapture &capture, const auto &visit) {
        for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
            const auto &instance = scene_->instances[index];
            if (instance.materialIndex >= frame.materialWaterCaptures.size()) continue;
            const auto &slots = frame.materialWaterCaptures[instance.materialIndex];
            if ((slots[0] == &capture || slots[1] == &capture) && visit(instance)) return true;
        }
        return false;
    };
    // An instance's mesh box partly inside a capture's view.
    const auto insideView = [&](const sandbox::PhysicsSandboxRenderInstance &instance, const glm::mat4 &viewProjection) {
        const auto &mesh = scene_->meshes[instance.meshIndex];
        const glm::mat4 model = ToMatrix(instance.worldTransform);
        const glm::mat4 rows = glm::transpose(viewProjection);
        const std::array<glm::vec4, 6> planes{rows[3] + rows[0], rows[3] - rows[0], rows[3] + rows[1],
                                              rows[3] - rows[1], rows[2], rows[3] - rows[2]};
        for (const auto &plane : planes) {
            bool any = false;
            for (int corner = 0; corner < 8 && !any; ++corner) {
                const glm::vec4 point = model * glm::vec4(corner & 1 ? mesh.boundsMax.x : mesh.boundsMin.x,
                        corner & 2 ? mesh.boundsMax.y : mesh.boundsMin.y,
                        corner & 4 ? mesh.boundsMax.z : mesh.boundsMin.z, 1.0f);
                any = glm::dot(plane, point) >= 0.0f;
            }
            if (!any) return false;
        }
        return true;
    };
    auto &seen = vehicleParticle_.fallingLeafFrame.waterSeen;
    std::vector<const WaterCapture *> rendered;
    std::uint32_t renders = 0u;
    for (auto &capture : waterCaptures) {
        if (capture.standIn != 0u || capture.target == nullptr || capture.target->width == 0 ||
            capture.target->height == 0) continue;
        const auto before = std::find_if(seen.begin(), seen.end(),
                [&](const auto &entry) { return entry.first == capture.metadata; });
        if (before == seen.end() || !before->second) continue;
        rendered.push_back(&capture);
        const auto admission = NativeWaterGeometry::AdmitCapture(stencilBits,
                capture.metadata->waterFlags.value_or(0u), false, scene_->water.has_value(),
                frame.waterZone.enabled != 0u, water_.geometry,
                {frame.camera.nativePose[9], frame.camera.nativePose[10], frame.camera.nativePose[11]},
                frame.waterZone.position[1], frame.waterZone.geometryPlanes);
        renders += static_cast<std::uint32_t>(
                NativeWaterGeometry::CapturePasses(admission, capture.bitmap != nullptr).size());
    }
    // Seen this frame: drawn in the main view or in a reflection rendered now.
    std::vector<std::pair<const void *, bool>> nowSeen;
    for (auto &capture : waterCaptures) {
        const bool visible = ownInstances(capture, [&](const auto &instance) {
            if (!MainWorldGeometryRejected(culling, frame, instance)) return true;
            return std::any_of(rendered.begin(), rendered.end(), [&](const WaterCapture *other) {
                return other != &capture && other->reflection && insideView(instance, other->viewProjection);
            });
        });
        nowSeen.emplace_back(capture.metadata, visible);
    }
    // The first frame: as if seen before.
    if (seen.empty()) {
        seen = nowSeen;
        return WaterSceneRenders(frame, culling, waterCaptures);
    }
    seen = std::move(nowSeen);
    return renders;
}

}  // namespace foreverviewer
