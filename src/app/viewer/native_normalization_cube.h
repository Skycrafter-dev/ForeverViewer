#ifndef FOREVERVIEWER_NATIVE_NORMALIZATION_CUBE_H
#define FOREVERVIEWER_NATIVE_NORMALIZATION_CUBE_H

#include "engine/resources/native_generated_lookup.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace foreverviewer {

inline float NativeCubeMul(float a, float b) {
    return NativeGeneratedLookup::Multiply(a, b);
}

inline float NativeCubeAdd(float a, float b) {
    return NativeGeneratedLookup::Add(a, b);
}

// GenCubeNormals (008750f0), depth 3, and SetPixelFromNormal (0084f110).
// Separate stores preserve the native x87 PC24 arithmetic before quantization.
inline std::array<std::uint16_t, 3> NativeCubeNormal(
        unsigned face, unsigned x, unsigned y, unsigned size) {
    return NativeGeneratedLookup::Normal16(NativeGeneratedLookup::CubeDirection(face, x, y, size));
}

// UpLoadTextureLevel (00964880), D3DFMT_A2W10V10U10.
inline std::uint32_t NativeCubePack(const std::array<std::uint16_t, 3> &normal) {
    std::uint32_t result = 0;
    for (unsigned i = 0; i < 3; ++i) {
        const int component = std::clamp((static_cast<int>(normal[i]) - 32767) / 64, -512, 511);
        result |= (static_cast<std::uint32_t>(component) & 1023u) << (10u * i);
    }
    return result;
}

// DXVK's mixed signed/unsigned conversion precedes the RGBA16F image store.
inline std::array<float, 4> NativeCubeUnpack(std::uint32_t packed) {
    std::array<float, 4> result{};
    for (unsigned i = 0; i < 3; ++i) {
        const unsigned bits = (packed >> (10u * i)) & 1023u;
        const int component = (bits & 512u) ? static_cast<int>(bits) - 1024 : static_cast<int>(bits);
        result[i] = std::max(static_cast<float>(component) / 511.0f, -1.0f);
    }
    result[3] = static_cast<float>(packed >> 30u) / 3.0f;
    return result;
}

} // namespace foreverviewer

#endif
