#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace forevervalidator::config {

struct WeatherLightImages {
    std::string ambient;
    std::string sun;
    std::string moon;
    std::string doubleSided;
    std::string sunFlare;
    std::string moonSprite;
    float sunHalfAngle = 0.0f;
    float moonHalfAngle = 0.0f;
};

// Installed daytime managers contain one inline CFuncWeather. Unknown node
// layouts and multi-weather managers fail rather than selecting a weather.
bool DecodeWeatherLightImagesGbx(
        const std::uint8_t *bytes, std::size_t byteCount,
        std::string_view sourcePath, WeatherLightImages *out);

} // namespace forevervalidator::config
