#include "app/viewer/shadows/shadow_cascades.h"

#include "app/viewer/draw/material_helpers.h"
#include "app/viewer/native_directional_shadow.h"
#include "app/viewer/native_shadow_caster_cache.h"
#include "app/viewer/native_shadow_volume.h"
#include "app/viewer/native_visual_projection.h"
#include "app/viewer/renderer.h"
#include "app/viewer/vehicle_root_transform.h"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <optional>
#include <vector>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

ShadowCascades Renderer::PlanShadowCascades(const FrameCamera &camera, const InstancePoses &poses,
                                            const InstanceVisibility &visibility,
                                            std::uint32_t activeVehicleLod,
                                            const sandbox::PhysicsSandboxCarState &car,
                                            const GhostCarPose &ghost) {
    glm::vec3 casterWorldMinimum(std::numeric_limits<float>::max());
    glm::vec3 casterWorldMaximum(std::numeric_limits<float>::lowest());
    bool hasCasterBounds = false;
    auto casterBox = NativeShadowCasterCache::Invalid;
    if (scene_->hasNativeShadowCasterInputs) {
        casterBox = NativeShadowCasterCache::WorldGroup(
                worldShadowCasterCache_, scene_->worldShadowCorpuses);
        std::array<bool, 2> addedVehicle{};
        for (const std::uint32_t vehicleInstance : lists_.vehicleInstances) {
            const auto &instance = scene_->instances[vehicleInstance];
            const auto index = instance.dynamicVehicleIndex;
            if (!instance.dynamicVehicle || !instance.hasVehicleShadowBounds ||
                index >= addedVehicle.size() || addedVehicle[index] ||
                (index == 1u && !ghost.present)) continue;
            addedVehicle[index] = true;
            const auto local = NativeVehicleShadowLocalBox(instance);
            const auto pose = index == 0u
                    ? NativeVehicleRootTransform(car.rotationW, car.rotationX,
                            car.rotationY, car.rotationZ, car.position.x,
                            car.position.y, car.position.z)
                    : NativeVehicleRootTransform(ghost.rotation.w, ghost.rotation.x,
                            ghost.rotation.y, ghost.rotation.z, ghost.position.x,
                            ghost.position.y, ghost.position.z);
            NativeShadowCasterCache::AddCorpus(casterBox,
                    {{local.center.x, local.center.y, local.center.z,
                      local.half.x, local.half.y, local.half.z}}, NativeVisualWorldPose(pose));
        }
        hasCasterBounds = casterBox[3] >= 0.0f;
    } else for (const sandbox::PhysicsSandboxRenderInstance &instance : scene_->instances) {
        if (!CastsWhileShown(instance) || !CastsShadows(instance) ||
            instance.meshIndex >= scene_->meshes.size() ||
            instance.materialIndex >= scene_->materials.size() ||
            !CastsInShadowPass(scene_->materials[instance.materialIndex]) ||
            !visibility.LodActive(instance, activeVehicleLod)) {
            continue;
        }
        const auto &mesh = scene_->meshes[instance.meshIndex];
        if (mesh.sprite && mesh.spriteRecordStride == 28u) continue;
        const glm::mat4 worldModel = poses.Model(instance);
        for (unsigned corner = 0u; corner < 8u; ++corner) {
            const glm::vec4 local{
                    (corner & 1u) ? mesh.boundsMax.x : mesh.boundsMin.x,
                    (corner & 2u) ? mesh.boundsMax.y : mesh.boundsMin.y,
                    (corner & 4u) ? mesh.boundsMax.z : mesh.boundsMin.z, 1.0f};
            const glm::vec3 world = glm::vec3(worldModel * local);
            casterWorldMinimum = glm::min(casterWorldMinimum, world);
            casterWorldMaximum = glm::max(casterWorldMaximum, world);
            hasCasterBounds = true;
        }
    }
    // The vpacker objects' receiver bounds, without a plane cull scene.
    const auto legacyShadowReceivers = [&]() -> std::optional<NativeDirectionalShadowBounds> {
        if (worldPlaneCullScene_) return std::nullopt;
        std::vector<NativeShadowVpackerObject> vpackerObjects;
        vpackerObjects.reserve(scene_->vpackerObjects.size());
        for (const auto &object : scene_->vpackerObjects) {
            if (!object.contributesToShadowBounds) continue;
            const NativeDirectionalShadowBounds bounds{
                    {object.boundsMin.x, object.boundsMin.y, object.boundsMin.z},
                    {object.boundsMax.x, object.boundsMax.y, object.boundsMax.z}};
            std::optional<NativeDirectionalShadowBounds> packingBounds;
            if (object.hasPackingBounds) {
                packingBounds = NativeDirectionalShadowBounds{
                        {object.packingBoundsMin.x, object.packingBoundsMin.y,
                         object.packingBoundsMin.z},
                        {object.packingBoundsMax.x, object.packingBoundsMax.y,
                         object.packingBoundsMax.z}};
            }
            vpackerObjects.emplace_back(bounds, packingBounds,
                                        object.incrementsPackedShadowCount);
        }
        const NativeDirectionalShadowBounds vpackerGrid{
                {scene_->vpackerBoundsMin.x, scene_->vpackerBoundsMin.y,
                 scene_->vpackerBoundsMin.z},
                {scene_->vpackerBoundsMax.x, scene_->vpackerBoundsMax.y,
                 scene_->vpackerBoundsMax.z}};
        return NativeShadowVpackerAllBounds(
                vpackerObjects, scene_->hasVpackerBounds ? &vpackerGrid : nullptr,
                {scene_->vpackerLevelX, scene_->vpackerLevelY, scene_->vpackerLevelZ});
    }();
    const std::optional<NativeShadowFrame::Box> worldShadowReceivers = worldPlaneCullScene_
            ? (NativeShadowReceiversIncludeOutside(scene_->collectionShadowReceiverMode)
                    ? worldPlaneCullScene_->grid.shadowAllBounds
                    : worldPlaneCullScene_->grid.shadowPackedBounds)
            : (legacyShadowReceivers ? std::optional<NativeShadowFrame::Box>{NativeShadowFrame::BoxFromBounds(
                    {{legacyShadowReceivers->minimum.x, legacyShadowReceivers->minimum.y, legacyShadowReceivers->minimum.z}},
                    {{legacyShadowReceivers->maximum.x, legacyShadowReceivers->maximum.y, legacyShadowReceivers->maximum.z}})}
                    : std::nullopt);
    const auto receiverBox = worldShadowReceivers.value_or(NativeShadowFrame::Box{});
    const NativePssmSettings shadowSettings;
    const auto shadowSplits = BuildNativePssmSplits(shadowSettings);
    std::array<glm::vec2, ShadowCascadeCount - 1u> shadowSplitWeights{};
    for (std::size_t i = 0u; i < shadowSplitWeights.size(); ++i) {
        shadowSplitWeights[i] = {shadowSplits.values[i].weightScale,
                                shadowSplits.values[i].weightOffset};
    }
    std::array<float, 2> baseShadowTexelsPerMeter{};
    std::int32_t shadowFirstSplit = 0;
    std::array<glm::mat4, ShadowCascadeCount> lightViewProjections{};
    std::array<glm::mat4, ShadowCascadeCount> shadowTextureProjections{};
    std::array<bool, ShadowCascadeCount> shadowCascadeActive{};
    std::array<NativeWorldFrustum, ShadowCascadeCount> shadowFrusta{};
    // Each active cascade's native projection of its volume.
    std::array<NativeFrustumMath::Matrix, ShadowCascadeCount> shadowProjections{};
    std::array<NativeCameraView::Pose, ShadowCascadeCount> shadowViews{};
    std::array<std::array<NativeWorldCullPlane, 6>, ShadowCascadeCount> nativeShadowPlanes{};
    auto shadowCameraWorld = NativeVisualWorldPose(camera.cameraToWorld);
    for (const auto index : {2u, 5u, 8u}) shadowCameraWorld[index] = -shadowCameraWorld[index];
    if (!scene_->hasNativeShadowCasterInputs && hasCasterBounds) {
        casterBox = NativeShadowFrame::BoxFromBounds(
            {{casterWorldMinimum.x, casterWorldMinimum.y, casterWorldMinimum.z}},
            {{casterWorldMaximum.x, casterWorldMaximum.y, casterWorldMaximum.z}});
    }
    const auto baseShadowView = NativeShadowFrame::BaseView(
            {{mood_.sunDirection[0], mood_.sunDirection[1], mood_.sunDirection[2]}},
            {{casterBox[0], casterBox[1], casterBox[2]}});
    const auto pssmShadowView = NativeShadowFrame::CascadeView(baseShadowView,
            {{shadowCameraWorld[0], shadowCameraWorld[3], shadowCameraWorld[6]}},
            {{shadowCameraWorld[1], shadowCameraWorld[4], shadowCameraWorld[7]}});
    for (std::size_t cascade = 0u; cascade < ShadowCascadeCount; ++cascade) {
        lightViewProjections[cascade] = glm::mat4(1.0f);
        shadowTextureProjections[cascade] = glm::mat4(1.0f);
        if (!options_.worldShadowMapsEnabled || !mood_.directionalLightCastsShadows || lowSunWithoutWorldShadows_ ||
            (scene_->hasNativeShadowCasterInputs && !hasCasterBounds)) continue;
        float volumeNear = shadowSplits.values[0].farDistance *
                (1.0f - shadowSettings.overlap);
        float splitFar = std::min(std::max(camera.farDistance, volumeNear + 1.0f),
                                  1000.0f);
        if (cascade > 0u) {
            const auto &split = shadowSplits.values[cascade - 1u];
            if (!NativePssmSplitIsActive(baseShadowTexelsPerMeter,
                                        shadowSettings.textureSize, split.farDistance)) {
                ++shadowFirstSplit;
                continue;
            }
            volumeNear = split.nearDistance;
            splitFar = split.farDistance;
        }
        const auto &nativeLightView = cascade == 0u && hasCasterBounds
                ? baseShadowView : pssmShadowView;
        auto receiverFrustum = camera.frustum;
        receiverFrustum[2] = static_cast<float>(NativeFloat::Add(camera.nearDistance, volumeNear));
        receiverFrustum[5] = static_cast<float>(NativeFloat::Add(camera.nearDistance, splitFar));
        const auto corners = NativeShadowFrame::ReceiverCorners(
                nativeLightView, shadowCameraWorld, receiverFrustum);
        glm::vec3 minimum(std::numeric_limits<float>::max());
        glm::vec3 maximum(std::numeric_limits<float>::lowest());
        for (const auto &corner : corners) {
            const glm::vec3 lightCorner(corner[0], corner[1], corner[2]);
            minimum = glm::min(minimum, lightCorner);
            maximum = glm::max(maximum, lightCorner);
        }
        const std::uint32_t shadowSize = cascade == 0u
                ? baseWorldShadowMapSize_ : shadowSettings.textureSize;
        const auto *shadowFarPoint = scene_->directionalLight &&
                scene_->directionalLight->shadowFarPointEnabled
                ? &scene_->directionalLight->shadowFarPoint : nullptr;
        const auto shadowBox = hasCasterBounds
                ? NativeShadowVolume::Directional(casterBox, nativeLightView,
                        cascade == 0u && worldShadowReceivers ? &receiverBox : nullptr,
                        cascade == 0u ? nullptr : &corners, shadowSize, shadowSize,
                        false, 0u, shadowFarPoint)
                : NativeShadowFrame::BoxFromBounds(
                        {{minimum.x, minimum.y, minimum.z}}, {{maximum.x, maximum.y, maximum.z}});
        if (!(shadowBox[3] > 0.0f && shadowBox[4] > 0.0f && shadowBox[5] > 0.0f)) {
            // Native rejects a volume with no caster/receiver intersection.
            lightViewProjections[cascade] = glm::mat4(1.0f);
            continue;
        }
        if (cascade == 0u) {
            baseShadowTexelsPerMeter = NativeShadowTexelsPerMeter({{shadowBox[3], shadowBox[4]}},
                    shadowSize, shadowSize);
        }
        const auto nativeLightProjection = NativeFrustumMath::Projection(true, shadowBox, true, 1u);
        const auto projectedView = NativeShadowFrame::Project(nativeLightView, nativeLightProjection);
        lightViewProjections[cascade] = glm::transpose(glm::make_mat4(projectedView.data()));
        const auto receiverProjection = NativeShadowVolume::ReceiverProjection(
                shadowBox, nativeLightView, directionalShadowBias_.receiver, shadowSize, shadowSize);
        shadowTextureProjections[cascade] = glm::transpose(glm::make_mat4(receiverProjection.data()));
        shadowFrusta[cascade] = {true, shadowBox};
        shadowProjections[cascade] = NativeFrustumMath::Projection(true, shadowFrusta[cascade].values, true, 1u);
        shadowViews[cascade] = nativeLightView;
        // Shadow_ComputeDepthRangeAndBias clips the unshifted native volume,
        // before the raster projection's pixel border, depth and bias changes.
        const auto shadowLocation = NativeCameraView::Inverse(nativeLightView);
        nativeShadowPlanes[cascade] = NativeWorldFrustumPlanes(shadowFrusta[cascade], &shadowLocation);
        shadowCascadeActive[cascade] = true;
    }
    // Every PSSM cascade native draws is drawn. FOREVERVIEWER_SHADOW_CASCADES=N
    // (measurements only) keeps the N nearest splits: the base map and the
    // farther splits stay cleared (lit), and the receivers' blend starts at
    // the first kept split (as for splits native leaves out).
    static const std::uint32_t keptCascades = [] {
        const char *value = std::getenv("FOREVERVIEWER_SHADOW_CASCADES");
        return value != nullptr ? static_cast<std::uint32_t>(std::atoi(value)) : 0u;
    }();
    if (keptCascades != 0u) {
        const std::uint32_t splits = shadowSplits.count;
        const std::uint32_t firstKept = splits >= keptCascades ? splits - keptCascades + 1u : 1u;
        for (std::size_t cascade = 0u; cascade < ShadowCascadeCount; ++cascade) {
            if (cascade == 0u || cascade < firstKept) shadowCascadeActive[cascade] = false;
        }
        shadowFirstSplit = std::max(shadowFirstSplit, static_cast<std::int32_t>(firstKept) - 1);
    }
    ShadowCascades result;
    result.splitWeights = shadowSplitWeights;
    result.firstSplit = shadowFirstSplit;
    result.lightViewProjections = lightViewProjections;
    result.textureProjections = shadowTextureProjections;
    result.active = shadowCascadeActive;
    result.frusta = shadowFrusta;
    result.projections = shadowProjections;
    result.views = shadowViews;
    result.planes = nativeShadowPlanes;
    result.pssmView = pssmShadowView;
    return result;
}

}  // namespace foreverviewer
