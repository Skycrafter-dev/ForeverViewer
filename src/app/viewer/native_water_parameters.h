#pragma once

#include "forevervalidator/experimental/physics_sandbox.h"

#include <array>

namespace foreverviewer {

inline float NativeWaterScalarParameter(
        const forevervalidator::experimental::PhysicsSandboxShaderProgram &program,
        const char *name, float fallback) {
    for (const auto &load : program.loads) {
        if (load.name != name) continue;
        const auto offset = load.descriptorWords[3] & 0x1fffu;
        return offset < program.values.size() ? program.values[offset][0] : fallback;
    }
    return fallback;
}

inline std::array<float, 4> NativeWaterParameters(
        const std::vector<forevervalidator::experimental::PhysicsSandboxShaderPass> &passes) {
    // Defaults declared by SeaTransPC3.VHlsl and both SeaTrans PC3 pixels.
    std::array<float, 4> result{0.05f, 0.01f, 1.0f, 0.1f};
    for (const auto &pass : passes) {
        if (pass.vertexProgram.sourcePath !=
                "Techno\\Media\\Text\\VHLSL\\SeaTransPC3.VHlsl.Txt") continue;
        result[0] = NativeWaterScalarParameter(pass.vertexProgram, "BumpScaleUV", result[0]);
        result[1] = NativeWaterScalarParameter(pass.vertexProgram, "BumpSpeedUV", result[1]);
        result[2] = NativeWaterScalarParameter(pass.pixelProgram, "BumpScalePC3", result[2]);
        result[3] = NativeWaterScalarParameter(pass.pixelProgram, "RefracPertubPC3", result[3]);
        break;
    }
    return result;
}

} // namespace foreverviewer
