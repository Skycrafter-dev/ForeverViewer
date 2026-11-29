#pragma once

#include <algorithm>
#include <cstdint>

namespace foreverviewer {

inline std::uint32_t NativeImageMipSkip(
        std::uint32_t width, std::uint32_t height,
        std::uint32_t flags50, std::uint32_t requestedSkip) {
    if (!width || !height || (flags50 & 1u) == 0u) return 0u;
    // GetMipLevelSkipCountMax (00963230), uncompressed image branch.
    // Preserve its asymmetric POT-axis guard, including NPOT images.
    std::uint32_t axis = width > 1u && !(width & (width - 1u)) ? width : 1u;
    if (height > 1u && !(height & (height - 1u)) && height < axis) axis = height;
    std::uint32_t limit = (flags50 >> 25u) & 15u;
    if (axis > 1u) {
        std::uint32_t exponent = 0u;
        for (; axis > 1u; axis >>= 1u) ++exponent;
        limit = std::min(limit, exponent > 4u ? exponent - 4u : 0u);
    }
    return std::min(requestedSkip, limit);
}

} // namespace foreverviewer
