#pragma once

#include <array>

struct StaticSceneDirectionalLight {
    bool shadowFarPointEnabled = false;
    std::array<float, 3> shadowFarPoint{};
};
