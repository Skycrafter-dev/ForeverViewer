#pragma once

#include "engine/rendering/native_bitmap_mips.h"

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace foreverviewer {

namespace generated_l8_detail {

// TexelAddress (00840c70). The negative mirror edge is -index, not -index-1.
inline std::uint32_t Address(unsigned mode, int index, std::uint32_t size) {
    const auto mask = size - 1u;
    if (index < 0) {
        if (mode == 0u) return static_cast<std::uint32_t>(index + 8 * size) & mask;
        if (mode == 1u) return static_cast<std::uint32_t>(-index) & mask;
        return 0u;
    }
    if (static_cast<std::uint32_t>(index) >= size) {
        if (mode == 0u) return static_cast<std::uint32_t>(index) & mask;
        if (mode == 1u) return (8u * size - static_cast<std::uint32_t>(index) - 1u) & mask;
        return mask;
    }
    return static_cast<std::uint32_t>(index);
}

} // namespace generated_l8_detail

inline bool NativeGeneratedL8MipmapsSupported(
        std::size_t size, std::uint32_t bitmapFlags4c,
        std::uint32_t bitmapFlags50) {
    const unsigned addressU = (bitmapFlags4c >> 25u) & 3u;
    const unsigned addressV = (bitmapFlags4c >> 27u) & 3u;
    return size >= 2u && size <= (1u << 20u) && (size & (size - 1u)) == 0u &&
            (bitmapFlags4c & 0x100000u) != 0u &&
            (bitmapFlags50 & 0x180000u) == 0u && addressU != 3u && addressV != 3u;
}

} // namespace foreverviewer
