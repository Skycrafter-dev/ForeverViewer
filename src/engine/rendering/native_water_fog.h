#pragma once

#include "engine/core/native_float.h"

#include <array>
#include <cstdint>
#include <optional>

namespace NativeWaterFog {

inline bool Tiled(bool hasZone, float tileHeight) {
    // FogRender (0096ff30), including the unordered comparison case.
    return hasZone && tileHeight > 0.001f;
}

inline unsigned Shader(bool gpuVisual, bool tiled, std::uint32_t requirements,
                       bool outputAlphaImage) {
    return (tiled ? 30u : gpuVisual ? 26u : 28u) +
            ((requirements & 0x80u) != 0u && outputAlphaImage ? 1u : 0u);
}

struct Constants {
    std::array<float, 4> plane{-0.0f, -1.0f, -0.0f, -0.0f};
    std::array<float, 4> fractionPlane = plane;
    std::array<float, 4> depth{1.0f, 1.0f, 0.0f, 1.0f};
};

// GPU_LoadCstFloats (009b8ca0), definitions 40-42. The optional pair is
// RenderWater +184/+188; it is not the surface's normal-map scale.
inline Constants Load(bool hasZone, const std::array<float, 3> &position,
                      const std::array<float, 3> &normal, float fraction,
                      std::optional<std::array<float, 2>> depth) {
    using namespace NativeFloat;
    Constants result;
    if (!hasZone) return result;
    auto &plane = result.plane;
    for (std::size_t i = 0; i < 3; ++i) plane[i] = -normal[i];
    plane[3] = -static_cast<float>(Add(Add(Multiply(position[1], plane[1]),
            Multiply(position[0], plane[0])), Multiply(plane[2], position[2])));
    if (!depth) return result;
    auto &tiled = result.fractionPlane;
    tiled = plane;
    tiled[3] = -static_cast<float>(Add(Add(Multiply(-normal[0], position[0]),
            -Multiply(position[1], normal[1])), -Multiply(position[2], normal[2])));
    tiled[3] = static_cast<float>(Add((*depth)[1], tiled[3]));
    const float reciprocal = static_cast<float>(Divide(1.0, fraction));
    for (auto &value : tiled) value = static_cast<float>(Multiply(value, reciprocal));
    result.depth = {(*depth)[0], static_cast<float>(Divide(1.0, (*depth)[0])),
                    fraction, -(*depth)[1]};
    return result;
}

} // namespace NativeWaterFog
