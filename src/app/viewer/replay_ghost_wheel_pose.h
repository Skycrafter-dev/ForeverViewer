#ifndef FOREVERVIEWER_REPLAY_GHOST_WHEEL_POSE_H
#define FOREVERVIEWER_REPLAY_GHOST_WHEEL_POSE_H

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "forevervalidator/experimental/physics_sandbox.h"
#include "format/replay/replay_ghost_trajectory.h"

namespace foreverviewer {

inline bool SynchronizeReplayWheelAnimation(
        forevervalidator::experimental::PhysicsSandboxStateView &presentation,
        const ReplayGhostTrajectory &trajectory,
        std::uint64_t raceTimeMs,
        std::uint32_t animationLeadMs = 0u) {
    if (!trajectory.HasWheelStates() || trajectory.Empty() ||
        trajectory.FixedStepMs() == 0u) {
        return false;
    }

    // Local RACE supplies the asynchronous presentation clock, already ahead
    // of the synchronized hierarchy. Adding another physics period advances
    // the wheels twice. Explicit lead sampling remains available to callers.
    const std::uint64_t animationTimeMs = raceTimeMs + animationLeadMs;
    const std::uint64_t fixedStepMs = trajectory.FixedStepMs();
    const std::size_t fromIndex = std::min<std::size_t>(
            static_cast<std::size_t>(animationTimeMs / fixedStepMs),
            trajectory.SampleCount() - 1u);
    const std::size_t toIndex = std::min<std::size_t>(
            fromIndex + 1u, trajectory.SampleCount() - 1u);
    const float blend = fromIndex == toIndex
            ? 0.0f
            : static_cast<float>(animationTimeMs % fixedStepMs) /
                      static_cast<float>(fixedStepMs);
    const ReplayGhostWheelState &from = trajectory.WheelStateAt(fromIndex);
    const ReplayGhostWheelState &to = trajectory.WheelStateAt(toIndex);
    constexpr float WheelSpinPeriod = 1608.495483398438f;
    for (std::size_t wheelIndex = 0u;
         wheelIndex < presentation.car.wheelVisuals.size(); ++wheelIndex) {
        float fromSpin = from.spinAngle[wheelIndex];
        float toSpin = to.spinAngle[wheelIndex];
        const float difference = toSpin - fromSpin;
        if (difference >= WheelSpinPeriod * 0.5f) {
            fromSpin += WheelSpinPeriod;
        } else if (difference <= -WheelSpinPeriod * 0.5f) {
            toSpin += WheelSpinPeriod;
        }
        presentation.car.wheelVisuals[wheelIndex].spinAngle =
                fromSpin + (toSpin - fromSpin) * blend;
    }
    return true;
}

inline bool ApplyReplayGhostVehiclePose(
        forevervalidator::experimental::PhysicsSandboxStateView &presentation,
        const ReplayGhostTrajectory &trajectory,
        std::uint64_t raceTimeMs) {
    if (!trajectory.HasWheelStates() || trajectory.Empty() ||
        trajectory.FixedStepMs() == 0u) {
        return false;
    }
    // Replay ghosts publish the next fixed-step state as the current zombie
    // state for the interval leading up to its timestamp. Sample zero is the
    // exact race-start state; every positive time therefore uses ceil(t/step).
    const std::uint64_t sampleNumber = raceTimeMs == 0u
            ? 0u
            : 1u + (raceTimeMs - 1u) / trajectory.FixedStepMs();
    const std::size_t sampleIndex = std::min<std::size_t>(
            static_cast<std::size_t>(sampleNumber),
            trajectory.SampleCount() - 1u);
    const ReplayGhostWheelState &sample =
            trajectory.WheelStateAt(sampleIndex);
    const GmVec3 &position = trajectory.PositionAt(sampleIndex);
    const GmQuat &rotation = trajectory.RotationAt(sampleIndex);
    presentation.car.position = {position.x, position.y, position.z};
    // RestoreFromStruct publishes the packed replay quaternion directly.
    // Do not normalize it: native GmMat3::Set uses these decoded components
    // as stored, and the tiny length residual is visible in the draw matrix.
    presentation.car.rotationW = rotation.w;
    presentation.car.rotationX = rotation.x;
    presentation.car.rotationY = rotation.y;
    presentation.car.rotationZ = rotation.z;
    presentation.car.pilotHeadRotateX = sample.pilotHeadRotateX;
    presentation.car.pilotHeadRotateZ = sample.pilotHeadRotateZ;
    for (std::size_t wheelIndex = 0u;
         wheelIndex < presentation.car.wheelVisuals.size(); ++wheelIndex) {
        forevervalidator::experimental::PhysicsSandboxWheelVisualState &wheel =
                presentation.car.wheelVisuals[wheelIndex];
        wheel.spinAngle = sample.spinAngle[wheelIndex];
        wheel.suspensionOffsetY = -sample.damperAbsorb[wheelIndex];
        GmMat3 rotation;
        rotation.SetIdentity();
        if (wheelIndex < 2u) {
            rotation.RotateY(sample.frontSteerAngle);
        }
        wheel.surfaceRotation.basisX = {
                rotation.basisX.x, rotation.basisX.y, rotation.basisX.z};
        wheel.surfaceRotation.basisY = {
                rotation.basisY.x, rotation.basisY.y, rotation.basisY.z};
        wheel.surfaceRotation.basisZ = {
                rotation.basisZ.x, rotation.basisZ.y, rotation.basisZ.z};
        wheel.surfaceRotation.translation = {};
    }
    return true;
}

}  // namespace foreverviewer

#endif
