#pragma once

#include <cstdint>

namespace foreverviewer {

// RenderVisual (009a4870) tests the original tree shader before wrapping it.
// Normal RACE cameras select none of SetDefaultValues' categories (00870950),
// so the main scene draws no visual of any (0x20 included: the pools'
// underwater floor, seen through the water's refraction capture only).
// Shadow_RenderCaster (009ae16f) clears 0x20 from its own tested set.
inline constexpr bool NativeMainShaderCategoryRejected(std::uint32_t visibleId) {
    constexpr std::uint16_t defaultTestedCategories = 824u;
    return (static_cast<std::uint16_t>(visibleId) & defaultTestedCategories) != 0u;
}

} // namespace foreverviewer
