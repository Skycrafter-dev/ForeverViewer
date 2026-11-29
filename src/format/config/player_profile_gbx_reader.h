#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace forevervalidator::config {

struct PlayerVehicleProfile {
    std::string vehicleModel;
    std::string collection;
    std::string author;
    std::string skinPath;
    std::uint32_t cameraIndex = std::numeric_limits<std::uint32_t>::max();
};

bool DecodePlayerVehicleProfilesGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        std::vector<PlayerVehicleProfile> *vehicles,
        std::string *error);

bool DecodePlayerProfileLoginGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        std::string *login,
        std::string *error);

} // namespace forevervalidator::config
