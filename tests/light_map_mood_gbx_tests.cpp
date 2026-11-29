#include "format/config/light_map_mood_gbx_reader.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>

int main() {
    constexpr std::array<std::uint8_t, 53> bytes{{
        0x47, 0x42, 0x58, 0x06, 0x00, 0x42, 0x55, 0x55,
        0x52, 0x00, 0x30, 0x02, 0x06, 0x00, 0x00, 0x00,
        0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x30, 0x02, 0x06, 0xcd, 0xcc, 0x4c,
        0x3f, 0x00, 0x00, 0xa0, 0x3f, 0x00, 0x00, 0x00,
        0x3f, 0xcd, 0xcc, 0x8c, 0x3f, 0x9a, 0x99, 0x99,
        0x3f, 0x01, 0xde, 0xca, 0xfa}};
    forevervalidator::config::LightMapMood mood;
    std::string error;
    if (!forevervalidator::config::DecodeLightMapMoodGbx(
                bytes.data(), bytes.size(), &mood, &error)) {
        std::cerr << error << '\n';
        return 1;
    }
    const auto near = [](float left, float right) {
        return std::abs(left - right) < 1.0e-6f;
    };
    if (!near(mood.ambientRenderScale, 0.8f) ||
        !near(mood.directionalRenderScale, 1.25f) ||
        !near(mood.ambientMinimum, 0.5f) ||
        !near(mood.ambientMaximum, 1.1f) ||
        !near(mood.directionalScale, 1.2f) ||
        forevervalidator::config::DecodeLightMapMoodGbx(
                bytes.data(), bytes.size() - 1u, &mood, nullptr)) {
        std::cerr << "light-map mood values differ from the installed GBX\n";
        return 1;
    }
    return 0;
}
