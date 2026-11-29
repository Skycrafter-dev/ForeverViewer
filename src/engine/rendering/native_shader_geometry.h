#pragma once

#include <cmath>
#include <cstdint>

namespace NativeShaderGeometry {

inline std::uint32_t MaterialDeclarations(std::uint32_t flags, float red, float green, float blue) {
    // CPlugShaderGeneric::CheckGeometryRequirement (008586e0). Unordered
    // x87 comparisons require normals too; this is not an epsilon fit.
    const bool nonzero = !(std::fabs(red - 0.0f) < 0.00001f) ||
                         !(std::fabs(green - 0.0f) < 0.00001f) ||
                         !(std::fabs(blue - 0.0f) < 0.00001f);
    std::uint32_t declarations = 0u;
    if ((flags & 0x10u) != 0u || ((flags & 4u) != 0u && ((flags & 8u) != 0u || nonzero)))
        declarations |= 0x40u;
    if ((flags & 3u) == 3u || (flags & 12u) == 12u ||
        (flags & 0x60u) == 0x60u || (flags & 0x25u) == 0u)
        declarations |= 0x200u;
    return declarations;
}

} // namespace NativeShaderGeometry
