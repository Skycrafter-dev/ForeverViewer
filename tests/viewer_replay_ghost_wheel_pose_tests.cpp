#include "app/viewer/replay_ghost_wheel_pose.h"
#include "app/viewer/vehicle_root_transform.h"

#include <cmath>
#include <iostream>
#include <vector>

namespace {

bool Near(float lhs, float rhs, float tolerance = 1.0e-6f) {
    return std::fabs(lhs - rhs) <= tolerance;
}

bool Check(bool condition, const char *message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}

bool TestNativePackedWheelDecode() {
    std::uint8_t encoded[35]{};
    encoded[6] = 6u;
    encoded[8] = 6u;
    encoded[10] = 6u;
    encoded[12] = 6u;
    encoded[22] = 128u;
    encoded[19] = 121u;
    encoded[20] = 127u;
    encoded[16] = 153u;
    encoded[23] = 134u;
    encoded[25] = 134u;
    encoded[27] = 134u;
    encoded[29] = 134u;
    ReplayGhostWheelState state;
    return Check(DecodeReplayGhostWheelStateAfter170806(
                         encoded, sizeof(encoded), &state),
                 "native packed wheel state did not decode") &&
           Check(Near(state.spinAngle[0], 0.147264406f) &&
                         Near(state.damperAbsorb[0], 0.101960897f) &&
                         Near(state.frontSteerAngle, 0.012319971f) &&
                         Near(state.pilotHeadRotateX, -0.050980389f) &&
                         Near(state.pilotHeadRotateZ, -0.003921568f) &&
                         Near(state.brakeInput, 0.6f),
                 "native packed wheel quantization changed");
}

ReplayGhostTrajectory TestTrajectory() {
    ReplayGhostWheelState second;
    second.damperAbsorb = {0.101960897f, 0.101960897f,
                           0.101960897f, 0.101960897f};
    second.spinAngle = {0.147264406f, 0.147264406f,
                        0.147264406f, 0.147264406f};
    second.frontSteerAngle = 0.012319971f;
    second.pilotHeadRotateX = -0.050980389f;
    second.pilotHeadRotateZ = -0.003921568f;
    ReplayGhostWheelState third;
    third.damperAbsorb = {0.007843256f, 0.007843256f,
                          0.007843256f, 0.007843256f};
    third.spinAngle = {0.711777985f, 0.711777985f,
                       0.711777985f, 0.711777985f};

    ReplayGhostTrajectory trajectory;
    const auto result = ReplayGhostTrajectory::CreateFixedStep(
            100u, {{1.0f, 2.0f, 3.0f},
                   {171.255401611f, 90.0969467163f, 688.0f},
                   {7.0f, 8.0f, 9.0f}},
            {{1.0f, 0.0f, 0.0f, 0.0f},
             {0.707132160664f, -0.000779634691f,
              0.707080483437f, 0.000813511608f},
             {0.6f, 0.2f, 0.3f, 0.4f}},
            {{}, second, third}, &trajectory);
    if (result != ReplayGhostTrajectoryCreateResult::Success) {
        std::cerr << "failed to build ghost wheel fixture\n";
    }
    return trajectory;
}

bool TestNativeNinetyMillisecondWheelPose() {
    forevervalidator::experimental::PhysicsSandboxStateView presentation;
    const ReplayGhostTrajectory trajectory = TestTrajectory();
    if (!foreverviewer::ApplyReplayGhostVehiclePose(
                presentation, trajectory, 90u)) {
        return Check(false, "90 ms ghost wheel pose was not applied");
    }
    const auto &front = presentation.car.wheelVisuals[0];
    const auto &rear = presentation.car.wheelVisuals[2];
    return Check(Near(presentation.car.position.x, 171.255401611f) &&
                         Near(presentation.car.position.y, 90.0969467163f) &&
                         Near(presentation.car.position.z, 688.0f) &&
                         Near(presentation.car.rotationW, 0.707132160664f) &&
                         Near(presentation.car.rotationX, -0.000779634691f) &&
                         Near(presentation.car.rotationY, 0.707080483437f) &&
                         Near(presentation.car.rotationZ, 0.000813511608f) &&
                         Near(presentation.car.pilotHeadRotateX,
                              -0.050980389f) &&
                         Near(presentation.car.pilotHeadRotateZ,
                              -0.003921568f),
                 "90 ms native replay root pose was not preserved") &&
           Check(Near(front.suspensionOffsetY, -0.101960897f) &&
                         Near(rear.suspensionOffsetY, -0.101960897f),
                 "90 ms native damper pose was not preserved") &&
           Check(Near(front.spinAngle, 0.147264406f) &&
                         Near(rear.spinAngle, 0.147264406f),
                 "90 ms native wheel spin was not preserved") &&
           Check(Near(front.surfaceRotation.basisX.z,
                      -std::sin(0.012319971f)) &&
                         Near(rear.surfaceRotation.basisX.z, 0.0f),
                 "native front-only steering pose was not preserved");
}

bool TestGhostSampleBoundaryUsesUpcomingState() {
    const ReplayGhostTrajectory trajectory = TestTrajectory();
    forevervalidator::experimental::PhysicsSandboxStateView start;
    forevervalidator::experimental::PhysicsSandboxStateView at;
    forevervalidator::experimental::PhysicsSandboxStateView after;
    foreverviewer::ApplyReplayGhostVehiclePose(start, trajectory, 0u);
    foreverviewer::ApplyReplayGhostVehiclePose(at, trajectory, 100u);
    foreverviewer::ApplyReplayGhostVehiclePose(after, trajectory, 101u);
    return Check(Near(start.car.position.x, 1.0f) &&
                         Near(start.car.rotationW, 1.0f) &&
                         Near(start.car.wheelVisuals[0].spinAngle, 0.0f),
                 "ghost wheel skipped the exact race-start sample") &&
           Check(Near(at.car.position.x, 171.255401611f) &&
                         Near(at.car.rotationW, 0.707132160664f) &&
                         Near(at.car.rotationX, -0.000779634691f) &&
                         Near(at.car.wheelVisuals[0].spinAngle, 0.147264406f),
                 "ghost wheel did not hold the upcoming state through its timestamp") &&
           Check(Near(after.car.position.x, 7.0f) &&
                         Near(after.car.rotationW, 0.6f) &&
                         Near(after.car.wheelVisuals[0].spinAngle, 0.711777985f) &&
                         Near(at.car.wheelVisuals[0].suspensionOffsetY,
                              -0.101960897f),
                 "ghost wheel did not advance after the state boundary");
}

bool TestReplayWheelAnimationExplicitLead() {
    const ReplayGhostTrajectory trajectory = TestTrajectory();
    forevervalidator::experimental::PhysicsSandboxStateView presentation;
    if (!foreverviewer::SynchronizeReplayWheelAnimation(
                presentation, trajectory, 140u, 10u)) {
        return Check(false, "replay wheel animation was not synchronized");
    }
    const float expected = 0.147264406f +
            (0.711777985f - 0.147264406f) * 0.5f;
    return Check(Near(presentation.car.wheelVisuals[0].spinAngle, expected),
                 "explicit replay wheel animation lead changed");
}

bool TestLocalRaceWheelAnimationUsesPresentationClock() {
    const ReplayGhostTrajectory trajectory = TestTrajectory();
    forevervalidator::experimental::PhysicsSandboxStateView presentation;
    presentation.car.position = {11.0f, 12.0f, 13.0f};
    presentation.car.wheelVisuals[0].suspensionOffsetY = -0.2f;
    for (const std::uint64_t time : {0u, 100u, 140u, 200u, 250u}) {
        if (!foreverviewer::SynchronizeReplayWheelAnimation(
                    presentation, trajectory, time)) {
            return Check(false, "local RACE wheel sample was not synchronized");
        }
        const float expected = time == 0u ? 0.0f :
                (time >= 200u ? 0.711777985f :
                 0.147264406f + (0.711777985f - 0.147264406f) *
                         (static_cast<float>(time) - 100.0f) / 100.0f);
        for (const auto &wheel : presentation.car.wheelVisuals) {
            if (!Check(Near(wheel.spinAngle, expected),
                       "local wheel animation added a second simulation period"))
                return false;
        }
    }
    const ReplayGhostTrajectory empty;
    return Check(!foreverviewer::SynchronizeReplayWheelAnimation(
                         presentation, empty, 140u) &&
                         Near(presentation.car.wheelVisuals[0].spinAngle, 0.711777985f),
                 "missing packed wheel states did not preserve fallback state") &&
           Check(presentation.car.position.x == 11.0f &&
                         presentation.car.position.y == 12.0f &&
                         presentation.car.position.z == 13.0f &&
                         presentation.car.wheelVisuals[0].suspensionOffsetY == -0.2f,
                 "wheel animation changed the synchronized placement");
}

bool TestNativeReplayQuaternionMatrixOrdering() {
    const glm::mat4 transform = foreverviewer::NativeVehicleRootTransform(
            0.707132160664f, -0.000779634691f,
            0.707080483437f, 0.000813511608f,
            171.255401611f, 90.0969467163f, 688.0f);
    return Check(transform[0][0] == 0.0000730629909f &&
                         transform[1][0] == -0.00225304952f &&
                         transform[2][0] == 0.999997437f &&
                         transform[0][1] == 0.0000479914015f &&
                         transform[1][1] == 0.999997497f &&
                         transform[2][1] == 0.00225304579f &&
                         transform[0][2] == -0.99999994f &&
                         transform[1][2] == 0.0000478267903f &&
                         transform[2][2] == 0.0000731945038f,
                 "native replay quaternion matrix operation order changed");
}

}  // namespace

int main() {
    return TestNativePackedWheelDecode() &&
                    TestNativeNinetyMillisecondWheelPose() &&
                    TestGhostSampleBoundaryUsesUpcomingState() &&
                    TestReplayWheelAnimationExplicitLead() &&
                    TestLocalRaceWheelAnimationUsesPresentationClock() &&
                    TestNativeReplayQuaternionMatrixOrdering()
            ? 0 : 1;
}
