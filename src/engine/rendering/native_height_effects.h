#pragma once

#include "engine/core/native_float.h"
#include "engine/rendering/native_bitmap_surface.h"
#include "engine/resources/plug_file_img.h"

#include <cmath>
#include <vector>

namespace NativeHeightEffects {

struct Image {
    PlugImageLayout layout;
    std::vector<unsigned char> pixels;
};

inline bool Usage(std::uint32_t usage) {
    return usage == 2u || usage == 4u || usage == 8u || usage == 16u;
}

// 00968510 dispatches by resolved bitmap usage and keeper format.
inline bool Encoding(std::uint32_t usage, NativeBitmapSurface::Format format,
                     bool &displacement, bool &extraComponent, bool &wide) {
    using F = NativeBitmapSurface::Format;
    displacement = usage == 8u;
    extraComponent = usage == 4u || usage == 16u;
    wide = usage == 2u && format == F::Vu1616;
    if (usage == 2u) return format == F::Vu88 || format == F::Vu1616;
    // The native L6V5U5/X8L8V8U8 upload switch has no writer. Do not
    // manufacture a defined image for that uninitialized-surface route.
    return (usage == 8u || usage == 16u) && (format == F::Xrgb8 || format == F::Argb8);
}

inline bool Encode(float slope, bool wide, std::uint32_t &output) {
    const double value = NativeFloat::Add(NativeFloat::Multiply(slope, wide ? 32768.0 : 128.0),
                                         wide ? 32767.0 : 127.0);
    // The original CRT's SSE2 and x87 conversions agree in the int32 range.
    // Out-of-range conversion depends on CRT CPU dispatch; leave it unsupported.
    if (!std::isfinite(value) || value < -2147483648.0 || value >= 2147483648.0) return false;
    output = static_cast<std::uint32_t>(std::clamp(static_cast<std::int32_t>(value), 0, wide ? 65535 : 255));
    return true;
}

// 008450f0 / 009b5360. The caller supplies the regenerated native mip chain.
inline bool Build(const CPlugFileImg &source, std::uint32_t flags4c, float scale, float mipScale,
                  bool displacement, bool extraComponent, bool wide, Image &output) {
    const auto &input = source.NativeLayout();
    if (!std::isfinite(scale) || !std::isfinite(mipScale) || input.Type() != 1u || input.Format() != 0u ||
        input.Components() < 1u || input.Components() > 4u || !input.width || !input.height) return false;
    Image result;
    result.layout = input;
    const auto components = displacement || extraComponent ? 3u : 2u;
    result.layout.flags = (input.flags & 0xfff07e03u) | (components << 2u) |
            ((!displacement && wide) ? (6u << 5u) : 0u) | ((flags4c & 0x100000u) ? 0u : 0x8000u);
    std::uint32_t total = 0u;
    if (!result.layout.ByteCount(true, &total) || result.layout.MipLevels() > input.MipLevels()) return false;
    result.pixels.resize(total);
    const auto levels = result.layout.MipLevels();
    const bool clampU = ((flags4c >> 25u) & 3u) != 0u, clampV = ((flags4c >> 27u) & 3u) != 0u;
    auto width = input.width, height = input.height;
    std::size_t offset = 0u;
    for (unsigned level = 0u; level < levels; ++level) {
        std::uint32_t size = 0u;
        const auto *heights = source.GetFaceLevel(0u, level, &size);
        if (!heights || std::uint64_t(width) * height > size) return false;
        if (level + 1u == levels) scale = 0.0f;
        const double factor = NativeFloat::Divide(NativeFloat::Multiply(scale, 0.25), 255.0);
        for (unsigned y = 0u; y < height; ++y) for (unsigned x = 0u; x < width; ++x) {
            if (displacement) {
                result.pixels[offset++] = 255u;
                result.pixels[offset++] = 0u;
                result.pixels[offset++] = heights[std::size_t(y) * width + x];
                continue;
            }
            const auto left = clampU ? (x ? x - 1u : 0u) : (x + width - 1u) % width;
            const auto right = clampU ? std::min(x + 1u, width - 1u) : (x + 1u) % width;
            const auto up = clampV ? (y ? y - 1u : 0u) : (y + height - 1u) % height;
            const auto down = clampV ? std::min(y + 1u, height - 1u) : (y + 1u) % height;
            const auto sample = [&](unsigned sx, unsigned sy) { return int(heights[std::size_t(sy) * width + sx]); };
            const auto ul = sample(left, up), ur = sample(right, up), ll = sample(left, down), lr = sample(right, down);
            const int dx = ur - ul - 2 * sample(left, y) + 2 * sample(right, y) - ll + lr;
            const int dy = ll - (ur + ul + 2 * sample(x, up)) + 2 * sample(x, down) + lr;
            const float u = static_cast<float>(NativeFloat::Multiply(dx, factor));
            const float v = static_cast<float>(NativeFloat::Multiply(dy, factor));
            std::uint32_t first = 0u, second = 0u;
            if (!Encode(u, wide, first) || !Encode(v, wide, second)) return false;
            const unsigned bytes = wide ? 2u : 1u;
            NativeBitmapSurface::Store(result.pixels.data() + offset, first, bytes);
            NativeBitmapSurface::Store(result.pixels.data() + offset + bytes, second, bytes);
            // Even the three-component descriptor advances by only two
            // components, across mip boundaries. SetPixels' zero tail survives.
            offset += 2u * bytes;
        }
        // Displacement halves without clamping; once either axis is zero,
        // the rest of the allocated mip chain remains zero-initialized.
        width = displacement ? width / 2u : std::max(width / 2u, 1u);
        height = displacement ? height / 2u : std::max(height / 2u, 1u);
        scale = static_cast<float>(NativeFloat::Multiply(scale, mipScale));
    }
    output = std::move(result);
    return true;
}

} // namespace NativeHeightEffects
