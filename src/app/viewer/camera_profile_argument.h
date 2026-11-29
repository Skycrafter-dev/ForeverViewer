#pragma once

#include <optional>
#include <string_view>

#include <forevervalidator/camera.h>

namespace foreverviewer {

inline std::optional<forevervalidator::camera::RaceCameraProfile>
ParseRaceCameraProfileArgument(std::string_view value) {
    using forevervalidator::camera::RaceCameraProfile;
    if (value == "race") return RaceCameraProfile::Race;
    if (value == "race2") return RaceCameraProfile::Race2;
    if (value == "race3") return RaceCameraProfile::Race3;
    if (value == "internal") return RaceCameraProfile::Internal;
    return std::nullopt;
}

inline std::optional<std::uint32_t> ParseRaceCameraModeArgument(
        std::string_view value) {
    if (value == "1") return 0u;
    if (value == "2") return 1u;
    if (value == "3") return 2u;
    return std::nullopt;
}

inline std::optional<forevervalidator::camera::RaceCameraResourceSelection>
SelectExplicitRaceCameraProfile(
        const forevervalidator::camera::RaceCameraEnvironment &environment,
        forevervalidator::camera::RaceCameraProfile profile) {
    if (!environment.HasProfile(profile)) return std::nullopt;
    return forevervalidator::camera::RaceCameraResourceSelection{
        profile, environment.ResourceCount(profile) - 1u, 0xffffffffu};
}

} // namespace foreverviewer
