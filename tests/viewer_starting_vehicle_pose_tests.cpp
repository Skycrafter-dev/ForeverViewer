#include "app/viewer/starting_vehicle_pose.h"

#include <iostream>

namespace {

bool Check(bool condition, const char *message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}

bool TestStartingWheelPoseKeepsArmSuspension() {
    forevervalidator::experimental::PhysicsSandboxStateView presentation;
    forevervalidator::experimental::PhysicsSandboxStateView settled;
    presentation.timeMs = 0u;
    presentation.car.wheelVisuals[0].suspensionOffsetY = -0.2f;
    presentation.car.wheelCorpusOffsetY[0] = -0.2f;
    settled.car.wheelVisuals[0].suspensionOffsetY = -0.01f;
    settled.car.wheelCorpusOffsetY[0] = -0.01f;

    foreverviewer::ApplyStartingWheelCorpusPose(presentation, settled);
    return Check(
            presentation.car.wheelVisuals[0].suspensionOffsetY == -0.2f,
            "starting pose replaced the authoritative arm suspension") &&
            Check(presentation.car.wheelCorpusOffsetY[0] == -0.01f,
                  "starting pose did not settle the independent wheel corpus");
}

bool TestSettlingWindowEndsAfter150Milliseconds() {
    forevervalidator::experimental::PhysicsSandboxStateView presentation;
    forevervalidator::experimental::PhysicsSandboxStateView settled;
    presentation.timeMs = foreverviewer::StartingWheelContactSettleMs + 1u;
    presentation.car.wheelVisuals[0].suspensionOffsetY = -0.2f;
    presentation.car.wheelCorpusOffsetY[0] = -0.2f;
    settled.car.wheelVisuals[0].suspensionOffsetY = -0.01f;
    settled.car.wheelCorpusOffsetY[0] = -0.01f;

    foreverviewer::ApplyStartingWheelCorpusPose(presentation, settled);
    return Check(presentation.car.wheelVisuals[0].suspensionOffsetY == -0.2f &&
                         presentation.car.wheelCorpusOffsetY[0] == -0.2f,
                 "starting wheel settling continued past its native window");
}

} // namespace

int main() {
    return TestStartingWheelPoseKeepsArmSuspension() &&
                    TestSettlingWindowEndsAfter150Milliseconds()
            ? 0 : 1;
}
