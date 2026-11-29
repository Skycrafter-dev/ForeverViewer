#pragma once

#include "engine/core/native_float.h"

#include <array>

namespace NativeShaderProjection {

using Matrix = std::array<float, 16>;

constexpr bool OverridesDepth(std::uint32_t requirementFlags) {
    return (requirementFlags & 0x7cu) >= 0x78u;
}

constexpr bool IgnoresUserClipPlanes(std::uint32_t requirementFlags) {
    // CellCullAndRenderObjects (00552110) emits no additional-plane mask
    // for ignore-user-plane shaders or the two projection-depth overrides.
    return (requirementFlags & 0x40000000u) != 0u || OverridesDepth(requirementFlags);
}

// PrepareShaderNewBegin (00969c60) replaces the native projection's Z row
// for bias 30/31. Begin saves the old row; End (00969ea0) restores it.
inline Matrix ApplyDepth(Matrix projection, std::uint32_t requirementFlags) {
    const auto bias = requirementFlags & 0x7cu;
    if (bias == 0x78u) {
        for (std::size_t column = 0u; column < 4u; ++column) {
            projection[8u + column] = static_cast<float>(NativeFloat::Multiply(
                    projection[12u + column], 0x1.ffffdep-1f));
        }
    } else if (bias == 0x7cu) {
        for (std::size_t column = 0u; column < 4u; ++column)
            projection[8u + column] = 0.0f;
    }
    return projection;
}

} // namespace NativeShaderProjection
