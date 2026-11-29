#pragma once

#include <forevervalidator/experimental/physics_sandbox_types.h>

namespace foreverviewer {

inline bool NativeUntexturedVertexColorMaterial(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material) {
    // GetFixedVHlsl (0087f960) emits Output.Color0 = v.Color0 when all
    // three lighting terms are disabled. No texture stages then leaves
    // that colour as the fixed-function pixel result. In particular, the
    // generated media shader has no filename; the default lit SMaterial
    // on collision helpers is not this program.
    return (material.shaderClassId == 0x09004000u ||
            material.shaderClassId == 0x09026000u) &&
            material.hasGenericMaterial && (material.genericMaterialFlags & 0x25u) == 0u &&
            material.shaderTextureApplyCount == 0u &&
            material.shaderTextureApplySlotsComplete && material.shaderTextureApplies.empty() &&
            material.bitmaps.empty() && material.shaderPassesComplete && material.shaderPasses.empty();
}

} // namespace foreverviewer
