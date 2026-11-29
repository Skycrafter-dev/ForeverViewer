#pragma once

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <array>
#include <cmath>
#include <optional>

namespace foreverviewer {

inline std::optional<std::array<float, 4>> NativeFixedSkyColor(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material) {
    // GetFixedVHlsl (0087f960): constant emissive RGB and diffuse alpha,
    // with ambient disabled and zero diffuse RGB (no normal/light term).
    // Only qualify exact zero here; other generated lighting stays untouched.
    if (!material.hasGenericMaterial || (material.genericMaterialFlags & 0x6fu) != 0x24u)
        return std::nullopt;
    const auto &values = material.genericMaterialValues;
    if (values[3] != 0.0f || values[4] != 0.0f || values[5] != 0.0f)
        return std::nullopt;
    const std::array<float, 4> color{values[11], values[12], values[13], values[6]};
    for (float value : color) if (!std::isfinite(value)) return std::nullopt;
    return color;
}

} // namespace foreverviewer
