#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace foreverviewer {

// The OccZCmp random-normal bitmap (MapRandNormal): FUN_00877c20 fills it
// from the CRT rand() stream, which is at state zero when the viewport
// creates it. Each texel takes three draws (z, y, x in that order),
// maps each to [-1, 1] by /32767, rejects a near-zero vector, normalizes,
// and packs (v + 1) * 127 with the x87 truncating store (0084f0f0) into
// B = z, G = y, R = x. Returned as RGBA8 (alpha 0, as X8R8G8B8 reads).
inline std::vector<std::uint8_t> NativeDeferredRandomNormals(std::uint32_t width, std::uint32_t height) {
    std::uint32_t state = 0u;
    const auto rand = [&state] {
        state = state * 214013u + 2531011u;
        return static_cast<int>((state >> 16u) & 0x7fffu);
    };
    // The products and sums run in double (x87 at 53 bits); every value the
    // original keeps in a float local is rounded to float there.
    const auto component = [](int value) {
        return static_cast<float>(static_cast<double>(value) / 32767.0 * 2.0 - 1.0);
    };
    const auto pack = [](float value) {
        const float scaled = static_cast<float>((static_cast<double>(value) + 1.0) * 127.0);
        const float clamped = scaled > 255.0f ? 255.0f : scaled < 0.0f ? 0.0f : scaled;
        return static_cast<std::uint8_t>(std::floor(clamped));
    };
    std::vector<std::uint8_t> texels(static_cast<std::size_t>(width) * height * 4u, 0u);
    for (std::size_t texel = 0; texel < static_cast<std::size_t>(width) * height; ++texel) {
        float x, y, z;
        do {
            z = component(rand());
            y = component(rand());
            x = component(rand());
        } while (static_cast<double>(y) * y + static_cast<double>(x) * x + static_cast<double>(z) * z <= 1e-10);
        const double length = std::sqrt(static_cast<double>(x) * x + static_cast<double>(y) * y +
                                        static_cast<double>(z) * z);
        const float inverse = static_cast<float>(1.0 / static_cast<double>(static_cast<float>(length)));
        texels[texel * 4u + 0u] = pack(static_cast<float>(static_cast<double>(inverse) * x));
        texels[texel * 4u + 1u] = pack(static_cast<float>(static_cast<double>(y) * inverse));
        texels[texel * 4u + 2u] = pack(static_cast<float>(static_cast<double>(inverse) * z));
    }
    return texels;
}

} // namespace foreverviewer
