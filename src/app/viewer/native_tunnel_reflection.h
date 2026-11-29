#pragma once

#include "app/viewer/native_unit_vectors.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

namespace foreverviewer {

inline std::optional<std::uint32_t> NativeTunnelPackedNormal(
        const std::array<float, 3> &normal,
        const std::array<float, 12> &world) {
    using namespace NativeFloat;
    std::array<float, 3> transformed{};
    for (std::size_t row = 0; row < 3; ++row) {
        // SDataDecl::SetMult (00884360), vector branch, followed by
        // SNormalDec3N (00972be0). Neither stage normalizes or clamps.
        transformed[row] = static_cast<float>(Add(Add(
                Multiply(world[row * 3], normal[0]),
                Multiply(world[row * 3 + 1], normal[1])),
                Multiply(world[row * 3 + 2], normal[2])));
    }
    return NativePackUnitVector(transformed);
}

} // namespace foreverviewer
