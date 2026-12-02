#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace forevervalidator::config {

struct AmbientOcclusionSettings {
    float radius = 0.024f;
    float power = 3.0f;
    std::uint32_t blurTapCount = 15u;
    std::array<float, 3> midGray{{0.5f, 0.5f, 0.5f}};
};

struct DecorationMoodAmbientSettings {
    AmbientOcclusionSettings parameters;
    std::string ambientPath;
    std::string lightMapPackPath;
    // DecorationMood +0x44 -> SHmsVPackerCreate +0x10 -> packer bit 6.
    bool lightOutsideVpacker = false;
    // DecorationMood +0x34 ShadowCountCarHuman (chunk 0x0303a002): the
    // player car's shadow count. Day moods keep 1 (the sun's); Sunset and
    // Night moods 4 (the sun and three positional lights).
    std::uint32_t vehicleShadowCount = 1u;
    // DecorationMood +0x3c ShadowCarIntensity: the car's CHmsItemShadow
    // strength (+0x14), which scales its projected shadows.
    float vehicleShadowStrength = 1.0f;
};

bool DecodeAmbientOcclusionGbx(
        const std::uint8_t *bytes, std::size_t byteCount,
        AmbientOcclusionSettings *out);

// An external ambientPath must be loaded before using parameters. A light-map
// reference describes the archive, not whether the native pack was installed.
bool DecodeDecorationMoodAmbientSettingsGbx(
        const std::uint8_t *bytes, std::size_t byteCount,
        std::string_view logicalPath, DecorationMoodAmbientSettings *out);

} // namespace forevervalidator::config
