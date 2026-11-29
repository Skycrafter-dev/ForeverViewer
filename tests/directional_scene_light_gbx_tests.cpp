#include "format/config/directional_scene_light_gbx_reader.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>

int main() {
    constexpr std::array<std::uint8_t, 37> bytes{{
        0x47, 0x42, 0x58, 0x06, 0x00, 0x42, 0x55, 0x55,
        0x52, 0x00, 0xb0, 0x00, 0x0a, 0x00, 0x00, 0x00,
        0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x05, 0x70, 0x00, 0x04, 0x00, 0x00, 0x20,
        0x42, 0x00, 0x00, 0x90, 0x41}};
    forevervalidator::config::DirectionalSceneLight light;
    std::string error;
    if (!forevervalidator::config::DecodeDirectionalSceneLightGbx(
                bytes.data(), bytes.size(), &light, &error)) {
        std::cerr << error << '\n';
        return 1;
    }
    if (std::abs(light.halfAngleDegrees - 40.0f) > 1.0e-6f ||
        std::abs(light.secondaryAngleDegrees - 18.0f) > 1.0e-6f ||
        forevervalidator::config::DecodeDirectionalSceneLightGbx(
                bytes.data(), bytes.size() - 1u, &light, nullptr)) {
        std::cerr << "directional scene-light angles were not decoded exactly\n";
        return 1;
    }
    return 0;
}
