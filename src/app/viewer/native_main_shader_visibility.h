#pragma once

#include <cstdint>

namespace foreverviewer {

// RenderVisual (009a4870) tests the original tree shader before wrapping it.
// Normal RACE cameras select none of SetDefaultValues' categories (00870950).
// Shadow_RenderCaster (009ae16f) can clear 0x20; camera setup can add 0x4000.
// Reject only their common categories here, not either pass-dependent bit.
inline constexpr bool NativeMainShaderCategoryRejected(std::uint32_t visibleId) {
    constexpr std::uint16_t defaultTestedCategories = 824u;
    constexpr std::uint16_t shadowOptionalCategory = 0x20u;
    return (static_cast<std::uint16_t>(visibleId) &
            (defaultTestedCategories & ~shadowOptionalCategory)) != 0u;
}

} // namespace foreverviewer
