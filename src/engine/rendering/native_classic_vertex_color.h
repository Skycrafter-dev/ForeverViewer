#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "engine/core/native_float.h"

namespace NativeClassicVertexColor {

inline std::uint16_t Component(float value, bool dynamic) {
    double scaled = static_cast<double>(value) * 255.0;
    if (dynamic) {
        // LoadAndPrepareGeometry_Dynamic changes RC before the multiply,
        // not just FISTP. Keep the x87 exponent while truncating to PC24.
        std::uint64_t bits;
        std::memcpy(&bits, &scaled, sizeof bits);
        bits &= ~((std::uint64_t{1} << 29u) - 1u);
        std::memcpy(&scaled, &bits, sizeof scaled);
        scaled = std::trunc(scaled);
    } else {
        scaled = NativeFloat::RoundMantissa(scaled);
        if (std::isfinite(scaled) && scaled >= -32769.0 && scaled <= 32768.0) {
            const double floor = std::floor(scaled);
            const double fraction = scaled - floor;
            scaled = floor + (fraction > 0.5 ||
                    (fraction == 0.5 && static_cast<std::int32_t>(floor) % 2 != 0));
        }
    }
    if (!std::isfinite(scaled) || scaled < -32768.0 || scaled > 32767.0)
        return 0x8000u; // Masked x87 FISTP m16 integer-indefinite result.
    return static_cast<std::uint16_t>(static_cast<std::int32_t>(scaled));
}

inline std::uint32_t Pack(const std::array<float, 4u> &rgba, bool dynamic) {
    // RecordVertex3InVB/LoadStaticGeometry pack full 16-bit stores with OR.
    // Do not clamp or mask channels to bytes: out-of-range values overlap.
    const std::uint32_t red = Component(rgba[0], dynamic);
    const std::uint32_t green = Component(rgba[1], dynamic);
    const std::uint32_t blue = Component(rgba[2], dynamic);
    const std::uint32_t alpha = Component(rgba[3], dynamic);
    return blue | (green << 8u) | (red << 16u) | (alpha << 24u);
}

} // namespace NativeClassicVertexColor
