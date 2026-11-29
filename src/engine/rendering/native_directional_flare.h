#pragma once

#include "engine/core/native_float.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace NativeDirectionalFlare {

inline float WeatherParameter(std::uint32_t phase) {
    // ChangeWeatherAt (005722a0), not every UpdateAsync or phase change.
    return phase != 0u ? 0.99f : 0.0f;
}

namespace detail {
inline float PositivePower(float base, float power) {
    // TMUF disables the SSE2 CRT path at 00aed880. The x87 _CIpow path
    // uses FYL2X, FRNDINT, F2XM1, a PC24 add and FSCALE, then stores float.
    const long double logarithm = std::log2(static_cast<long double>(base)) * power;
    if (std::isnan(logarithm)) return std::numeric_limits<float>::quiet_NaN();
    const long double integral = std::nearbyint(logarithm);
    if (integral > 128) return std::numeric_limits<float>::infinity();
    if (integral < -150) return 0.0f;
    const double fraction = -NativeFloat::Add(
            static_cast<double>(integral), -static_cast<double>(logarithm));
    const long double exponential = std::expm1(
            static_cast<long double>(fraction) * std::log(2.0L));
    return static_cast<float>(std::ldexp(NativeFloat::Add(
            static_cast<double>(exponential), 1.0), static_cast<int>(integral)));
}
} // namespace detail

inline std::array<float, 3> Color(const std::array<float, 3> &baseRgb,
                                float parameter, float factor = 1.0f) {
    using namespace NativeFloat;
    // GxLightDirectional::ComputeFlareRGB (00835ca0) uses base RGB, not
    // GetIntensRGB. The exponent, power result and factor have float stores.
    if (parameter != 0.0f) {
        const float power = std::max(0.001f, static_cast<float>(Add(1.0, -parameter)));
        const float maximum = std::max(baseRgb[0], std::max(baseRgb[1], baseRgb[2]));
        if (maximum > 0.001f) {
            const float powered = detail::PositivePower(maximum, power);
            factor = static_cast<float>(Multiply(Divide(powered, maximum), factor));
        }
    }
    return {static_cast<float>(Multiply(baseRgb[0], factor)),
            static_cast<float>(Multiply(baseRgb[1], factor)),
            static_cast<float>(Multiply(factor, baseRgb[2]))};
}

} // namespace NativeDirectionalFlare
