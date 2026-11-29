#pragma once

#include "engine/core/engine_types.h"
#include "engine/core/native_float.h"

#include <cmath>
#include <cstdint>

namespace NativeBitmapClear {

inline u32 PixelCoordinate(u32 extent, float uv) {
    if (uv > 1.0f) uv = 1.0f;
    if (uv < 0.0f) uv = 0.0f;
    using namespace NativeFloat;
    const double dimension = extent < 0x80000000u ? static_cast<double>(extent) :
            Add(static_cast<double>(static_cast<std::int64_t>(extent) - 0x100000000ll), 4294967296.0);
    const float scaled = static_cast<float>(Multiply(dimension, uv));
    const float shifted = static_cast<float>(Add(scaled, -0.5));
    // 0087c44f/0087c497: FISTP under the game's PC24, nearest-even CW.
    // Invalid conversions yield INT_MIN, then the signed lower clamp yields 0.
    if (!std::isfinite(shifted) || shifted <= 0.0f || shifted >= 2147483648.0f) return 0u;
    const double lower = std::floor(static_cast<double>(shifted));
    const double fraction = static_cast<double>(shifted) - lower;
    u32 coordinate = static_cast<u32>(lower);
    if (fraction > 0.5 || (fraction == 0.5 && (coordinate & 1u))) ++coordinate;
    if (coordinate == 0u) return 0u;
    const auto maximum = static_cast<std::int64_t>(extent - 1u);
    const auto signedMaximum = maximum < 0x80000000ll ? maximum : maximum - 0x100000000ll;
    return static_cast<std::int64_t>(coordinate) < signedMaximum ? coordinate : extent - 1u;
}

} // namespace NativeBitmapClear
