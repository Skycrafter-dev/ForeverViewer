#pragma once

#include "engine/core/native_float.h"
#include "engine/rendering/native_bitmap_surface.h"
#include "engine/resources/plug_file_img.h"

#include <cmath>
#include <vector>

namespace NativeHeightNormal {

struct Image {
    PlugImageLayout layout;
    std::vector<unsigned char> pixels;
};

inline bool Usage(std::uint32_t usage) {
    return usage == 5u || usage == 6u || usage == 9u || usage == 19u || usage == 26u;
}

// ComputeBumpNormalFromHeightInt (00841aa0). The DIV instructions wrap an
// unsigned x-1/y-1, not a signed coordinate; this matters for NPOT images.
inline std::array<float, 3> At(const unsigned char *heights, std::uint32_t width,
                             std::uint32_t height, std::uint32_t x, std::uint32_t y,
                             float scale, bool yUp) {
    using namespace NativeFloat;
    const auto sample = [&](std::uint32_t sx, std::uint32_t sy) {
        return static_cast<float>(Multiply(heights[std::size_t(sy) * width + sx], 0.003921568859368563));
    };
    const float dx = static_cast<float>(Add(sample((x + 1u) % width, y), -sample((x - 1u) % width, y)));
    const float dy = static_cast<float>(Add(sample(x, (y + 1u) % height), -sample(x, (y - 1u) % height)));
    float nx = static_cast<float>(Add(Multiply(dy, 0.0), -Multiply(dx, 2.0)));
    float ny = static_cast<float>(Add(Multiply(0.0, dx), -Multiply(dy, 2.0)));
    float nz = 4.0f;
    nx = static_cast<float>(Multiply(nx, scale));
    ny = static_cast<float>(Multiply(scale, ny));
    if (yUp) { nz = -ny; ny = 4.0f; }
    // Follow the x87 stack, not the reassociated decompiler expression.
    const float length2 = static_cast<float>(Add(Add(Multiply(ny, ny), Multiply(nx, nx)), Multiply(nz, nz)));
    const float length = static_cast<float>(RoundMantissa(std::sqrt(static_cast<double>(length2))));
    if (!(length > 0.0000099999997f)) return {0.0f, 0.0f, 1.0f};
    const float reciprocal = static_cast<float>(Divide(1.0, length));
    return {static_cast<float>(Multiply(reciprocal, nx)), static_cast<float>(Multiply(reciprocal, ny)),
            static_cast<float>(Multiply(reciprocal, nz))};
}

inline std::uint32_t Biased(float component, bool wide) {
    const float biased = static_cast<float>(NativeFloat::Add(component, 1.0));
    const float value = static_cast<float>(NativeFloat::Multiply(biased, wide ? 32767.0 : 127.5));
    // Native FISTP32/chop produces integer-indefinite for non-finite inputs.
    if (!std::isfinite(value) || value < -2147483648.0 || value >= 2147483648.0) return 0u;
    return static_cast<std::uint32_t>(static_cast<std::int32_t>(value));
}

// 00968510 / 009b50b0 choose the producer from usage and keeper format.
inline bool Encoding(std::uint32_t usage, NativeBitmapSurface::Format surface,
                     std::uint32_t &outputUsage, std::uint32_t &outputFormat) {
    using F = NativeBitmapSurface::Format;
    outputFormat = 0u;
    if (usage == 19u || usage == 26u) {
        outputUsage = usage == 19u ? 20u : 27u;
        return surface == F::Argb8;
    }
    if (usage != 5u && usage != 6u && usage != 9u) return false;
    outputUsage = 10u;
    switch (surface) {
    case F::Argb8: case F::Xrgb8: case F::Qwvu8888: return true;
    case F::Abgr2101010: case F::Awvu2101010: outputFormat = 6u; return true;
    case F::Vu88: outputUsage = 11u; return true;
    case F::Gr1616: case F::Vu1616: outputUsage = 11u; outputFormat = 6u; return true;
    default: return false;
    }
}

// The caller supplies a regenerated image, including its native CPU mip chain.
// A nonzero start changes the source level, not the initial bump scale.
inline bool Build(const CPlugFileImg &source, std::uint32_t flags4c, std::uint32_t flags54,
                  float scale, float mipScale, std::uint32_t usage, std::uint32_t format,
                  std::uint32_t start, bool includeMips, Image &output,
                  std::vector<std::array<float, 3>> *vectors = nullptr) {
    const auto &input = source.NativeLayout();
    if (!std::isfinite(scale) || !std::isfinite(mipScale) || input.Type() != 1u ||
        input.Format() != 0u || input.Components() != 1u || !input.width || !input.height ||
        start >= 32u || start >= input.MipLevels()) return false;
    unsigned components = 0u;
    if ((usage == 10u || usage == 11u) && (format == 0u || format == 6u)) components = usage == 10u ? 3u : 2u;
    else if ((usage == 20u || usage == 27u) && format == 0u) components = 4u;
    else if (usage == 25u && format == 7u) components = 2u;
    else return false;
    Image result;
    result.layout = input;
    result.layout.width = std::max(input.width >> start, 1u);
    result.layout.height = std::max(input.height >> start, 1u);
    result.layout.flags = (input.flags & ~0xf81fcu) | (components << 2u) | (format << 5u) |
            (((flags4c & 0x100000u) && includeMips) ? 0u : 0x8000u);
    std::uint32_t total = 0u;
    if (!result.layout.ByteCount(true, &total)) return false;
    result.pixels.resize(total);
    std::vector<std::array<float, 3>> normals;
    const auto stride = components * result.layout.ComponentByteCount();
    const auto count = result.layout.MipLevels();
    if (start + count > input.MipLevels()) return false;
    auto width = result.layout.width, height = result.layout.height;
    std::size_t offset = 0u;
    for (unsigned level = 0u; level < count; ++level) {
        std::uint32_t size = 0u;
        const auto *heights = source.GetFaceLevel(0u, start + level, &size);
        if (!heights || std::uint64_t(width) * height > size) return false;
        for (unsigned y = 0u; y < height; ++y) for (unsigned x = 0u; x < width; ++x) {
            const auto normal = At(heights, width, height, x, y, scale, (flags54 & 15u) == 1u);
            if (vectors) normals.push_back(normal);
            auto *pixel = result.pixels.data() + offset;
            const auto nx = Biased(normal[0], format == 6u), ny = Biased(normal[1], format == 6u), nz = Biased(normal[2], format == 6u);
            if (usage == 10u && format == 0u) { pixel[0] = nz; pixel[1] = ny; pixel[2] = nx; }
            else if (usage == 10u || usage == 11u) {
                const unsigned bytes = format == 6u ? 2u : 1u;
                NativeBitmapSurface::Store(pixel, nx, bytes); NativeBitmapSurface::Store(pixel + bytes, ny, bytes);
                if (usage == 10u) NativeBitmapSurface::Store(pixel + 2u * bytes, nz, bytes);
            } else if (usage == 20u) { pixel[0] = nz; pixel[1] = 0u; pixel[2] = nx; pixel[3] = ny; }
            else if (usage == 27u) { pixel[0] = nz; pixel[1] = ny; pixel[2] = 0u; pixel[3] = nx; }
            // Usage 25 has no producer switch arm; SetPixels' zeros survive.
            offset += stride;
        }
        width = std::max(width / 2u, 1u); height = std::max(height / 2u, 1u);
        scale = static_cast<float>(NativeFloat::Multiply(scale, mipScale));
    }
    output = std::move(result);
    if (vectors) *vectors = std::move(normals);
    return true;
}

} // namespace NativeHeightNormal
