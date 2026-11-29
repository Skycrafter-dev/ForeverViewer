#pragma once

#include <array>
#include <string>

struct StaticSceneAmbient {
    float heightMin = 0.0f;
    float heightMax = 500.0f;
    std::array<float, 3> intensityRgb{1.0f, 1.0f, 1.0f};
    std::string cubeBitmapPath;
    std::string cubeImagePath;
    std::string gradientBitmapPath;
    std::string gradientImagePath;
};
