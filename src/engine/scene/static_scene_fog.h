#pragma once

#include <cstdint>

struct StaticSceneFog {
    float color[3]{0.0f, 0.0f, 0.0f};
    float start = 0.0f;
    float end = 0.0f;
    float density = 0.0f;
    std::uint32_t flags = 0u;
};
