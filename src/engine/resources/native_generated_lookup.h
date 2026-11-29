#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace NativeGeneratedLookup {

// The original generators run with x87 PC24, rounding each arithmetic step.
inline float Multiply(float a, float b) {
    volatile float result = a * b;
    return result;
}
inline float Add(float a, float b) {
    volatile float result = a + b;
    return result;
}

inline std::array<float, 3> CubeDirection(unsigned face, unsigned x, unsigned y, unsigned size) {
    const float extent = static_cast<float>(size);
    const float step = 2.0f / (extent - 1.0f);
    const float shrink = (extent - 0.5f) / extent;
    const float u = Multiply(Add(Multiply(static_cast<float>(x), step), -1.0f), shrink);
    const float v = Multiply(Add(Multiply(static_cast<float>(y), step), -1.0f), shrink);
    std::array<float, 3> normal{};
    switch (face) {
    case 0: normal = {1.0f, -v, -u}; break;
    case 1: normal = {-1.0f, -v, u}; break;
    case 2: normal = {u, 1.0f, v}; break;
    case 3: normal = {u, -1.0f, -v}; break;
    case 4: normal = {u, -v, 1.0f}; break;
    case 5: normal = {-u, -v, -1.0f}; break;
    }
    const float squared = Add(Add(Multiply(normal[1], normal[1]), Multiply(normal[0], normal[0])),
                              Multiply(normal[2], normal[2]));
    // Valid cube directions always exceed the native normalization threshold.
    const float inverse = 1.0f / std::sqrt(squared);
    for (auto &component : normal) component = Multiply(component, inverse);
    return normal;
}

inline std::array<std::uint16_t, 3> Normal16(const std::array<float, 3> &normal) {
    std::array<std::uint16_t, 3> result{};
    for (unsigned i = 0; i < 3; ++i) {
        const float value = Multiply(Add(normal[i], 1.0f), 32767.0f);
        result[i] = static_cast<std::uint16_t>(std::clamp(value, 0.0f, 65535.0f));
    }
    return result;
}

inline unsigned char Specular(float coordinate, float exponent) {
    const float value = std::pow(coordinate, exponent);
    return static_cast<unsigned char>(Multiply(value, 255.0f));
}

} // namespace NativeGeneratedLookup
