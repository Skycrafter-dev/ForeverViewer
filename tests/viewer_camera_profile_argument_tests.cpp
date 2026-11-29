#include "app/viewer/camera_profile_argument.h"
#include "app/viewer/capture_camera_argument.h"

#include "engine/camera/race_camera_config.h"
#include "engine/camera/race_camera_internal.h"

#include <iostream>
#include <utility>

namespace camera = forevervalidator::camera;

namespace {

bool Check(bool condition, const char *message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}

bool TestArgumentNames() {
    using foreverviewer::ParseRaceCameraProfileArgument;
    const auto race = ParseRaceCameraProfileArgument("race");
    const auto race2 = ParseRaceCameraProfileArgument("race2");
    const auto race3 = ParseRaceCameraProfileArgument("race3");
    const auto internal = ParseRaceCameraProfileArgument("internal");
    return Check(race == camera::RaceCameraProfile::Race,
                 "--camera race did not select Race") &&
            Check(race2 == camera::RaceCameraProfile::Race2,
                  "--camera race2 did not select Race2") &&
            Check(race3 == camera::RaceCameraProfile::Race3,
                  "--camera race3 did not select Race3") &&
            Check(internal == camera::RaceCameraProfile::Internal &&
                          foreverviewer::ParseRaceCameraModeArgument("1") == 0u &&
                          foreverviewer::ParseRaceCameraModeArgument("2") == 1u &&
                          foreverviewer::ParseRaceCameraModeArgument("3") == 2u &&
                          !foreverviewer::ParseRaceCameraModeArgument("4"),
                  "numbered cameras did not select collector slots 0/1/2") &&
            Check(!ParseRaceCameraProfileArgument("Race2"),
                  "camera profile parsing became case-insensitive") &&
            Check(!ParseRaceCameraProfileArgument("race4"),
                  "unknown camera profile was accepted") &&
            Check(!ParseRaceCameraProfileArgument(""),
                  "empty camera profile was accepted");
}

bool TestExplicitSelectionDoesNotFallBack() {
    forevervalidator::camera::detail::EnvironmentConfig config;
    config.sourceName = "camera-argument-test";
    config.race2 = forevervalidator::camera::detail::Race2Config{};
    const camera::RaceCameraEnvironment environment =
            forevervalidator::camera::detail::RaceCameraEnvironmentFactory::
                    Create(std::move(config));
    const auto selected = foreverviewer::SelectExplicitRaceCameraProfile(
            environment, camera::RaceCameraProfile::Race2);
    return Check(selected.has_value() &&
                         selected->profile == camera::RaceCameraProfile::Race2 &&
                         selected->resourceIndex == 0u,
                 "available explicit profile was not selected") &&
            Check(!foreverviewer::SelectExplicitRaceCameraProfile(
                          environment, camera::RaceCameraProfile::Race),
                  "unavailable explicit profile silently fell back");
}

bool TestNumberedSlotsKeepSameClassResourcesDistinct() {
    forevervalidator::camera::detail::EnvironmentConfig config;
    config.sourceName = "numbered-camera-test";
    config.raceResources = {
            {"CameraNormal.gbx", 0u, {}},
            {"CameraClose.gbx", 1u, {}},
    };
    const auto environment =
            forevervalidator::camera::detail::RaceCameraEnvironmentFactory::
                    Create(std::move(config));
    const auto first = environment.ResourceForCollectorIndex(0u);
    const auto second = environment.ResourceForCollectorIndex(1u);
    return Check(first && second &&
                         first->profile == camera::RaceCameraProfile::Race &&
                         second->profile == camera::RaceCameraProfile::Race &&
                         first->resourceIndex != second->resourceIndex,
                 "numbered camera slots collapsed same-class resources");
}

} // namespace

int main() {
    const auto captured = foreverviewer::ParseCaptureCameraArgument(
            "75 100 200 300 1 0 0 0 0.99999994 0 0 0 1");
    if (!Check(captured && captured->nativeBasis && captured->transform.position.z == 300 &&
               captured->lens.fieldOfViewDegrees == 75 && (*captured->nativeBasis)[4] == 0.99999994f,
               "Captured camera lost the raw native matrix")) return 1;
    for (const auto *invalid : {"", "75 1 2", "nan 0 0 0 1 0 0 0 1 0 0 0 1",
            "0 0 0 0 1 0 0 0 1 0 0 0 1", "75 0 0 0 1 0 0 0 1 0 0 0 1 extra"})
        if (!Check(!foreverviewer::ParseCaptureCameraArgument(invalid), "Invalid captured camera accepted")) return 1;
    return TestArgumentNames() && TestExplicitSelectionDoesNotFallBack() &&
                   TestNumberedSlotsKeepSameClassResourcesDistinct()
            ? 0
            : 1;
}
