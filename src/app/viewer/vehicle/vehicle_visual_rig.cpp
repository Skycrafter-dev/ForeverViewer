#include "app/viewer/vehicle/vehicle_visual_rig.h"

#include "app/viewer/renderer_shared.h"
#include "app/viewer/vehicle_root_transform.h"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

float VehicleTurboBodyPitch(const sandbox::PhysicsSandboxStateView &effectsState, std::uint32_t &randomState) {
    // CSceneVehicleCar::VehicleUpdateAsync (0x7c1540) drives the first
    // configured visual handler with a small random X rotation while turbo is
    // active, once per drawn frame, before that frame's particles. It draws
    // from the same CRT rand() stream as the particle births (0x9c1f4d, one
    // per-thread state), so randomState is the particles' generator. The game
    // seeds it from the clock; a fixed seed keeps replays deterministic.
    if (!(effectsState.car.turbo > 0.0f)) return 0.0f;
    const float progress = effectsState.car.turboProgressRatio;
    float envelope = 1.0f;
    if (progress < 0.3f) {
        envelope = std::sin(progress * glm::half_pi<float>() / 0.3f);
    } else if (progress >= 0.7f) {
        envelope = progress >= 1.0f
                ? 0.0f
                : 1.0f - std::sin((progress - 0.7f) * glm::half_pi<float>() / 0.3f);
    }
    const float amplitude = envelope * 0.04908738657832146f;
    randomState = randomState * 214013u + 2531011u;
    const float unit = static_cast<float>((randomState >> 16u) & 0x7fffu) / 32767.0f;
    const float randomAngle = (amplitude - 0.005f) + 0.01f * unit;
    return -randomAngle;
}

glm::mat4 VehicleTargetTransform(const sandbox::PhysicsSandboxStateView &pose,
                                 sandbox::PhysicsSandboxVehicleVisualTarget target,
                                 std::uint32_t wheelIndex,
                                 const sandbox::PhysicsSandboxTransform &localRestTransform,
                                 bool followsSurfaceRotation, bool absoluteTransform, float bodyPitch) {
    const glm::mat4 restTarget = ToMatrix(localRestTransform);
    glm::mat4 animatedTarget(1.0f);
    if (wheelIndex >= pose.car.wheelVisuals.size()) {
        return restTarget;
    }
    const auto &wheel = pose.car.wheelVisuals[wheelIndex];
    const glm::mat4 surfaceRotation = ToMatrix(wheel.surfaceRotation);
    switch (target) {
    case sandbox::PhysicsSandboxVehicleVisualTarget::Body:
        // Native SetMult(shake, rest) maps to rest * shake in the
        // renderer's column-vector convention.
        animatedTarget = restTarget * glm::rotate(
                glm::mat4(1.0f), bodyPitch,
                glm::vec3(1.0f, 0.0f, 0.0f));
        break;
    case sandbox::PhysicsSandboxVehicleVisualTarget::PilotHead: {
        // VisualUpdateAsync copies the authored target transform, then
        // pre-rotates it about Z and X without rotating its translation.
        const glm::mat4 rotateZ = glm::rotate(
                glm::mat4(1.0f), pose.car.pilotHeadRotateZ,
                glm::vec3(0.0f, 0.0f, 1.0f));
        const glm::mat4 rotateX = glm::rotate(
                glm::mat4(1.0f), pose.car.pilotHeadRotateX,
                glm::vec3(1.0f, 0.0f, 0.0f));
        animatedTarget = rotateX * rotateZ * restTarget;
        animatedTarget[3] = restTarget[3];
        break;
    }
    case sandbox::PhysicsSandboxVehicleVisualTarget::Wheel:
        animatedTarget = glm::rotate(
                glm::mat4(1.0f), wheel.spinAngle,
                glm::vec3(1.0f, 0.0f, 0.0f));
        if (followsSurfaceRotation) {
            animatedTarget = surfaceRotation * animatedTarget;
        }
        if (!absoluteTransform) {
            animatedTarget = restTarget * animatedTarget;
            animatedTarget[3].y += wheel.suspensionOffsetY;
        }
        break;
    case sandbox::PhysicsSandboxVehicleVisualTarget::SecondaryWheel:
        if (!absoluteTransform) {
            animatedTarget = restTarget * animatedTarget;
            animatedTarget[3].y += wheel.suspensionOffsetY;
        }
        break;
    case sandbox::PhysicsSandboxVehicleVisualTarget::Guard:
        if (followsSurfaceRotation) {
            animatedTarget = surfaceRotation * animatedTarget;
        }
        animatedTarget = restTarget * animatedTarget;
        animatedTarget[3].y += wheel.suspensionOffsetY;
        break;
    case sandbox::PhysicsSandboxVehicleVisualTarget::None:
    case sandbox::PhysicsSandboxVehicleVisualTarget::Arm:
        animatedTarget = restTarget;
        break;
    }
    return animatedTarget;
}

glm::mat4 VehicleEndpointTransform(const sandbox::PhysicsSandboxStateView &pose,
                                   const sandbox::PhysicsSandboxTransform &endpointRest,
                                   const sandbox::PhysicsSandboxVehicleVisualDriver &driver,
                                   float bodyPitch) {
    const glm::mat4 rest = ToMatrix(endpointRest);
    if (driver.target ==
                sandbox::PhysicsSandboxVehicleVisualTarget::None) {
        return rest;
    }
    const glm::mat4 targetParent = ToMatrix(
            driver.targetParentRestTransform);
    const glm::mat4 targetLocalRest = ToMatrix(
            driver.targetLocalRestTransform);
    const glm::mat4 animatedLocal = VehicleTargetTransform(
            pose, driver.target, driver.wheelIndex,
            driver.targetLocalRestTransform,
            driver.followsSurfaceRotation,
            driver.absoluteTransform, bodyPitch);
    return targetParent * animatedLocal *
            glm::inverse(targetLocalRest) *
            glm::inverse(targetParent) * rest;
}

glm::mat4 VehiclePartModel(const sandbox::PhysicsSandboxRenderInstance &instance,
                           const sandbox::PhysicsSandboxRenderScene &scene,
                           const sandbox::PhysicsSandboxStateView &pose,
                           float bodyPitch, glm::mat4 model) {
    const auto &car = pose.car;
    if (instance.vehicleVisualTarget ==
                sandbox::PhysicsSandboxVehicleVisualTarget::Arm &&
        instance.vehicleArmIndex <
                scene.vehicleVisualArms.size()) {
        const auto &arm =
                scene.vehicleVisualArms[instance.vehicleArmIndex];
        const glm::mat4 firstEndpoint = VehicleEndpointTransform(
                pose, arm.firstEndpointRestTransform,
                arm.firstEndpointDriver, bodyPitch);
        const glm::mat4 secondEndpoint = VehicleEndpointTransform(
                pose, arm.secondEndpointRestTransform,
                arm.secondEndpointDriver, bodyPitch);
        const glm::vec3 first = glm::vec3(
                firstEndpoint * glm::vec4(
                        arm.firstAnchorLocal.x,
                        arm.firstAnchorLocal.y,
                        arm.firstAnchorLocal.z, 1.0f));
        const glm::vec3 second = glm::vec3(
                secondEndpoint * glm::vec4(
                        arm.secondAnchorLocal.x,
                        arm.secondAnchorLocal.y,
                        arm.secondAnchorLocal.z, 1.0f));
        const glm::vec3 delta = second - first;
        const float length = glm::length(delta);
        if (length >= 1.0e-5f) {
            const glm::vec3 direction = delta / length;
            const glm::vec3 up(0.0f, 1.0f, 0.0f);
            // GmMat3::SetDOVandUpV stores Up x DOV in line 0,
            // DOV x line0 in line 1, and DOV in line 2.
            const glm::vec3 sideSeed = glm::cross(up, direction);
            const float sideLength = glm::length(sideSeed);
            if (sideLength >= 1.0e-5f) {
                const glm::vec3 side = sideSeed / sideLength;
                const glm::vec3 armUp =
                        glm::cross(direction, side);
                glm::vec3 forward = direction;
                if (arm.scalesToEndpoints &&
                    arm.restLength > 0.0f) {
                    forward *= length / arm.restLength;
                }
                glm::mat4 animatedArm(1.0f);
                animatedArm[0] = glm::vec4(side, 0.0f);
                animatedArm[1] = glm::vec4(armUp, 0.0f);
                animatedArm[2] = glm::vec4(forward, 0.0f);
                animatedArm[3] = glm::vec4(first, 1.0f);
                if (arm.followsWheelRotation &&
                    arm.wheelIndex < car.wheelVisuals.size()) {
                    const auto &wheel =
                            car.wheelVisuals[arm.wheelIndex];
                    const glm::mat4 spin = glm::rotate(
                            glm::mat4(1.0f), wheel.spinAngle,
                            glm::vec3(0.0f, 0.0f, 1.0f));
                    animatedArm *=
                            ToMatrix(wheel.surfaceRotation) * spin;
                }
                const glm::mat4 armRest = ToMatrix(
                        arm.visualRestTransform);
                model = animatedArm * glm::inverse(armRest) * model;
            }
        }
    } else if (instance.vehicleVisualTarget !=
                       sandbox::PhysicsSandboxVehicleVisualTarget::
                               None) {
        const glm::mat4 targetParent = ToMatrix(
                instance.vehicleTargetParentRestTransform);
        const glm::mat4 targetLocalRest = ToMatrix(
                instance.vehicleTargetLocalRestTransform);
        const glm::mat4 animatedLocal = VehicleTargetTransform(
                pose,
                instance.vehicleVisualTarget,
                instance.vehicleWheelIndex,
                instance.vehicleTargetLocalRestTransform,
                instance.vehicleTargetFollowsSurfaceRotation,
                instance.vehicleTargetAbsolute, bodyPitch);
        // SVisualHandler::Init stores CPlugTree+92 (LocalIso), and
        // UpdateVisual replaces that local transform. Preserve the
        // target's authored parent instead of treating its composed
        // vehicle-space pose as the mutable node.
        model = targetParent * animatedLocal *
                glm::inverse(targetLocalRest) *
                glm::inverse(targetParent) * model;
    }
    model = NativeVehicleRootTransform(
                    car.rotationW, car.rotationX,
                    car.rotationY, car.rotationZ,
                    car.position.x, car.position.y, car.position.z) *
            model;
    return model;
}

}  // namespace foreverviewer
