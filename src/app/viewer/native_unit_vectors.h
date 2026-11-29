#pragma once

#include "engine/core/native_float.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

namespace foreverviewer {

inline std::optional<std::uint32_t> NativePackUnitVector(
        const std::array<float, 3> &vector) {
    // SNormalDec3N (00972be0) neither normalizes nor clamps before packing.
    std::uint32_t packed = 0u;
    for (std::size_t component = 0; component < 3; ++component) {
        const float scaled = static_cast<float>(NativeFloat::Multiply(vector[component], 511.0f));
        if (!std::isfinite(scaled) ||
            static_cast<double>(scaled) < std::numeric_limits<std::int32_t>::min() ||
            static_cast<double>(scaled) > std::numeric_limits<std::int32_t>::max())
            return std::nullopt;
        packed |= (static_cast<std::uint32_t>(static_cast<std::int32_t>(scaled)) & 1023u)
                << (10u * component);
    }
    return packed;
}

} // namespace foreverviewer
