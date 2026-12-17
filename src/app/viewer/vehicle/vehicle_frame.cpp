#include "app/viewer/vehicle/vehicle_frame.h"

#include "app/viewer/native_vehicle_raster.h"
#include "app/viewer/vehicle_light_from_map.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstdio>
#include <limits>

namespace foreverviewer {

VehicleFrame MakeVehicleFrame(const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
                              const std::vector<std::uint32_t> &vehicleInstances, std::uint32_t activeVehicleLod,
                              const forevervalidator::experimental::PhysicsSandboxStateView &state,
                              const forevervalidator::experimental::PhysicsSandboxStateView &effectsState,
                              const forevervalidator::experimental::PhysicsSandboxCarState *flareCar,
                              const InstancePoses &poses, bool printBounds) {
    const auto &car = state.car;
    const glm::quat carRotation(car.rotationW, car.rotationX,
                                car.rotationY, car.rotationZ);
    const glm::mat4 vehicleToWorld =
            glm::translate(glm::mat4(1.0f),
                           glm::vec3(car.position.x, car.position.y,
                                     car.position.z)) *
            glm::mat4_cast(carRotation);
    const glm::mat4 vehicleWorldToLocal = glm::inverse(vehicleToWorld);
    const auto &effectCar = effectsState.car;
    const glm::mat4 effectVehicleToWorld =
            glm::translate(glm::mat4(1.0f),
                           glm::vec3(effectCar.position.x, effectCar.position.y,
                                     effectCar.position.z)) *
            glm::mat4_cast(glm::quat(effectCar.rotationW, effectCar.rotationX,
                                    effectCar.rotationY, effectCar.rotationZ));
    const auto &flareVehicle = flareCar != nullptr ? *flareCar : effectCar;
    const glm::mat4 flareVehicleToWorld =
            glm::translate(glm::mat4(1.0f),
                           glm::vec3(flareVehicle.position.x, flareVehicle.position.y,
                                     flareVehicle.position.z)) *
            glm::mat4_cast(glm::quat(flareVehicle.rotationW, flareVehicle.rotationX,
                                    flareVehicle.rotationY, flareVehicle.rotationZ));
    glm::vec3 vehicleLocalBoundsMin(std::numeric_limits<float>::max());
    glm::vec3 vehicleLocalBoundsMax(std::numeric_limits<float>::lowest());
    glm::vec3 effectLocalBoundsMin(std::numeric_limits<float>::max());
    glm::vec3 effectLocalBoundsMax(std::numeric_limits<float>::lowest());
    glm::vec3 effectWorldBoundsMin(std::numeric_limits<float>::max());
    glm::vec3 effectWorldBoundsMax(std::numeric_limits<float>::lowest());
    const glm::mat4 effectWorldToLocal = glm::inverse(effectVehicleToWorld);
    glm::vec3 vehicleCollisionBoundsMin(
            std::numeric_limits<float>::max());
    glm::vec3 vehicleCollisionBoundsMax(
            std::numeric_limits<float>::lowest());
    glm::vec3 vehicleDirectionalShadowBoundsMin(
            std::numeric_limits<float>::max());
    glm::vec3 vehicleDirectionalShadowBoundsMax(
            std::numeric_limits<float>::lowest());
    glm::vec3 vehicleSolidBoundsMin(std::numeric_limits<float>::max());
    glm::vec3 vehicleSolidBoundsMax(std::numeric_limits<float>::lowest());
    bool hasVehicleBounds = false;
    bool hasVehicleCollisionBounds = false;
    bool hasVehicleDirectionalShadowBounds = false;
    bool hasVehicleSolidBounds = false;
    for (const std::uint32_t vehicleInstance : vehicleInstances) {
        const auto &instance = scene.instances[vehicleInstance];
        if (!instance.dynamicVehicle || instance.dynamicVehicleIndex != 0u) {
            continue;
        }
        if (instance.dynamicVehicle && instance.hasCorpusBounds) {
            vehicleCollisionBoundsMin = glm::vec3(
                    instance.corpusBoundsMin.x,
                    instance.corpusBoundsMin.y,
                    instance.corpusBoundsMin.z);
            vehicleCollisionBoundsMax = glm::vec3(
                    instance.corpusBoundsMax.x,
                    instance.corpusBoundsMax.y,
                    instance.corpusBoundsMax.z);
            hasVehicleCollisionBounds = true;
        }
        if (instance.dynamicVehicle) {
            vehicleSolidBoundsMin = glm::vec3(
                    instance.vehicleShadowBoundsMin.x,
                    instance.vehicleShadowBoundsMin.y,
                    instance.vehicleShadowBoundsMin.z);
            vehicleSolidBoundsMax = glm::vec3(
                    instance.vehicleShadowBoundsMax.x,
                    instance.vehicleShadowBoundsMax.y,
                    instance.vehicleShadowBoundsMax.z);
            hasVehicleSolidBounds = true;
        }
        if (!instance.visible || instance.lodLevel != activeVehicleLod ||
            instance.meshIndex >= scene.meshes.size()) {
            continue;
        }
        const auto &mesh = scene.meshes[instance.meshIndex];
        // Newly decoded packed-color sprites have no implemented caster path.
        if (mesh.sprite && mesh.spriteRecordStride == 28u) continue;
        const glm::mat4 worldModel = poses.Model(instance);
        const glm::mat4 localModel = vehicleWorldToLocal * worldModel;
        const glm::mat4 effectWorldModel =
                poses.ModelForState(instance, effectsState);
        const glm::mat4 effectLocalModel = effectWorldToLocal * effectWorldModel;
        for (const auto &corner : std::array<glm::vec3, 8>{
                     glm::vec3{mesh.boundsMin.x, mesh.boundsMin.y,
                               mesh.boundsMin.z},
                     glm::vec3{mesh.boundsMax.x, mesh.boundsMin.y,
                               mesh.boundsMin.z},
                     glm::vec3{mesh.boundsMin.x, mesh.boundsMax.y,
                               mesh.boundsMin.z},
                     glm::vec3{mesh.boundsMax.x, mesh.boundsMax.y,
                               mesh.boundsMin.z},
                     glm::vec3{mesh.boundsMin.x, mesh.boundsMin.y,
                               mesh.boundsMax.z},
                     glm::vec3{mesh.boundsMax.x, mesh.boundsMin.y,
                               mesh.boundsMax.z},
                     glm::vec3{mesh.boundsMin.x, mesh.boundsMax.y,
                               mesh.boundsMax.z},
                     glm::vec3{mesh.boundsMax.x, mesh.boundsMax.y,
                               mesh.boundsMax.z}}) {
            const glm::vec3 transformed = glm::vec3(
                    localModel * glm::vec4(corner, 1.0f));
            vehicleLocalBoundsMin = glm::min(
                    vehicleLocalBoundsMin, transformed);
            vehicleLocalBoundsMax = glm::max(
                    vehicleLocalBoundsMax, transformed);
            const glm::vec3 effectLocal = glm::vec3(
                    effectLocalModel * glm::vec4(corner, 1.0f));
            const glm::vec3 effectWorld = glm::vec3(
                    effectWorldModel * glm::vec4(corner, 1.0f));
            effectLocalBoundsMin = glm::min(effectLocalBoundsMin, effectLocal);
            effectLocalBoundsMax = glm::max(effectLocalBoundsMax, effectLocal);
            effectWorldBoundsMin = glm::min(effectWorldBoundsMin, effectWorld);
            effectWorldBoundsMax = glm::max(effectWorldBoundsMax, effectWorld);
            hasVehicleBounds = true;
        }
    }
    if (!scene.vehicleCorpusShapes.empty()) {
        vehicleCollisionBoundsMin =
                glm::vec3(std::numeric_limits<float>::max());
        vehicleCollisionBoundsMax =
                glm::vec3(std::numeric_limits<float>::lowest());
        for (const auto &shape : scene.vehicleCorpusShapes) {
            glm::vec3 shapeMin(shape.restBoundsMin.x,
                               shape.restBoundsMin.y,
                               shape.restBoundsMin.z);
            glm::vec3 shapeMax(shape.restBoundsMax.x,
                               shape.restBoundsMax.y,
                               shape.restBoundsMax.z);
            vehicleDirectionalShadowBoundsMin = glm::min(
                    vehicleDirectionalShadowBoundsMin, shapeMin);
            vehicleDirectionalShadowBoundsMax = glm::max(
                    vehicleDirectionalShadowBoundsMax, shapeMax);
            hasVehicleDirectionalShadowBounds = true;
            if (shape.wheelIndex >= 0 &&
                static_cast<std::size_t>(shape.wheelIndex) <
                        car.wheelCorpusOffsetY.size()) {
                const float offset = car.wheelCorpusOffsetY[
                        static_cast<std::size_t>(shape.wheelIndex)];
                shapeMin.y += offset;
                shapeMax.y += offset;
            }
            vehicleCollisionBoundsMin = glm::min(
                    vehicleCollisionBoundsMin, shapeMin);
            vehicleCollisionBoundsMax = glm::max(
                    vehicleCollisionBoundsMax, shapeMax);
        }
        hasVehicleCollisionBounds = true;
    }
    // ComputeCamera_DovObjectY reads the target CHmsItem's CPlugSolid box.
    // ReplaySimulationSession preserves that collision corpus on every
    // vehicle render instance; do not substitute the visual-vertex union.
    const glm::vec3 vehicleVisualBoundsCenter = hasVehicleBounds
            ? (vehicleLocalBoundsMin + vehicleLocalBoundsMax) * 0.5f
            : glm::vec3(0.0f);
    const glm::vec3 vehicleVisualBoundsHalf = hasVehicleBounds
            ? (vehicleLocalBoundsMax - vehicleLocalBoundsMin) * 0.5f
            : glm::vec3(1.0f);
    const glm::vec3 vehicleLocalCenter = hasVehicleCollisionBounds
            ? (vehicleCollisionBoundsMin + vehicleCollisionBoundsMax) * 0.5f
            : vehicleVisualBoundsCenter;
    const glm::vec3 vehicleLocalHalf = hasVehicleCollisionBounds
            ? (vehicleCollisionBoundsMax - vehicleCollisionBoundsMin) * 0.5f
            : vehicleVisualBoundsHalf;
    const auto lightFromMapBox = BuildVehicleLightFromMapBox(
            hasVehicleSolidBounds,
            {vehicleSolidBoundsMin.x, vehicleSolidBoundsMin.y,
             vehicleSolidBoundsMin.z},
            {vehicleSolidBoundsMax.x, vehicleSolidBoundsMax.y,
             vehicleSolidBoundsMax.z},
            {vehicleLocalCenter.x - vehicleLocalHalf.x,
             vehicleLocalCenter.y - vehicleLocalHalf.y,
             vehicleLocalCenter.z - vehicleLocalHalf.z},
            {vehicleLocalCenter.x + vehicleLocalHalf.x,
             vehicleLocalCenter.y + vehicleLocalHalf.y,
             vehicleLocalCenter.z + vehicleLocalHalf.z});
    const glm::vec3 lightFromMapLocalCenter{
            lightFromMapBox.center[0], lightFromMapBox.center[1],
            lightFromMapBox.center[2]};
    const glm::vec3 lightFromMapLocalHalf{
            lightFromMapBox.half[0], lightFromMapBox.half[1],
            lightFromMapBox.half[2]};
    const glm::vec3 vehicleLightLocalCenter = hasVehicleCollisionBounds
            ? (vehicleCollisionBoundsMin + vehicleCollisionBoundsMax) * 0.5f
            : vehicleLocalCenter;
    const glm::vec3 vehicleLightLocalHalf = hasVehicleCollisionBounds
            ? (vehicleCollisionBoundsMax - vehicleCollisionBoundsMin) * 0.5f
            : vehicleLocalHalf;
    const glm::vec3 vehicleLightPosition = glm::vec3(
            vehicleToWorld * glm::vec4(vehicleLightLocalCenter, 1.0f));
    // Hemisphere and LightFromMap both use the owning CPlugSolid's box.
    const glm::vec3 vehicleHemiLocalCenter =
            NativeVehicleHemiCorpusCenter(
                    vehicleCollisionBoundsMin,
                    vehicleCollisionBoundsMax,
                    vehicleLocalBoundsMin,
                    vehicleLocalBoundsMax,
                    hasVehicleCollisionBounds, hasVehicleBounds,
                    hasVehicleSolidBounds, lightFromMapLocalCenter);
    if (printBounds) {
        std::fprintf(stderr,
                     "vehicle bounds collision center=%.9g,%.9g,%.9g "
                     "half=%.9g,%.9g,%.9g visual center=%.9g,%.9g,%.9g "
                     "half=%.9g,%.9g,%.9g hemi=%.9g,%.9g,%.9g\n",
                     vehicleLightLocalCenter.x, vehicleLightLocalCenter.y,
                     vehicleLightLocalCenter.z, vehicleLightLocalHalf.x,
                     vehicleLightLocalHalf.y, vehicleLightLocalHalf.z,
                     vehicleVisualBoundsCenter.x,
                     vehicleVisualBoundsCenter.y,
                     vehicleVisualBoundsCenter.z,
                     vehicleVisualBoundsHalf.x,
                     vehicleVisualBoundsHalf.y,
                     vehicleVisualBoundsHalf.z,
                     vehicleHemiLocalCenter.x, vehicleHemiLocalCenter.y,
                     vehicleHemiLocalCenter.z);
    }
    const glm::vec3 vehicleHemiPosition = glm::vec3(
            vehicleToWorld * glm::vec4(vehicleHemiLocalCenter, 1.0f));

    VehicleFrame result;
    result.toWorld = vehicleToWorld;
    result.worldToLocal = vehicleWorldToLocal;
    result.effectToWorld = effectVehicleToWorld;
    result.flareToWorld = flareVehicleToWorld;
    result.effectLocalBoundsMin = effectLocalBoundsMin;
    result.effectLocalBoundsMax = effectLocalBoundsMax;
    result.effectWorldBoundsMin = effectWorldBoundsMin;
    result.effectWorldBoundsMax = effectWorldBoundsMax;
    result.collisionBoundsMin = vehicleCollisionBoundsMin;
    result.collisionBoundsMax = vehicleCollisionBoundsMax;
    result.directionalShadowBoundsMin = vehicleDirectionalShadowBoundsMin;
    result.directionalShadowBoundsMax = vehicleDirectionalShadowBoundsMax;
    result.hasBounds = hasVehicleBounds;
    result.hasCollisionBounds = hasVehicleCollisionBounds;
    result.hasDirectionalShadowBounds = hasVehicleDirectionalShadowBounds;
    result.lightFromMapLocalCenter = lightFromMapLocalCenter;
    result.lightFromMapLocalHalf = lightFromMapLocalHalf;
    result.lightLocalHalf = vehicleLightLocalHalf;
    result.lightPosition = vehicleLightPosition;
    result.lightLocalCenter = vehicleLightLocalCenter;
    result.hemiLocalCenter = vehicleHemiLocalCenter;
    // (The ghost car's parts share its own light box, as the car's share
    // the car's: InstancePoses poses them so.)
    const GhostCarPose &ghost = poses.Ghost();
    result.ghostLightPosition = ghost.present
            ? glm::vec3((glm::translate(glm::mat4(1.0f), ghost.position) * glm::mat4_cast(ghost.rotation)) *
                        glm::vec4(vehicleLightLocalCenter, 1.0f))
            : vehicleLightPosition;
    result.hemiPosition = vehicleHemiPosition;
    return result;
}

}  // namespace foreverviewer
