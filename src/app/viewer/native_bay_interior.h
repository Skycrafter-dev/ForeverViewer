#pragma once

#include "forevervalidator/experimental/physics_sandbox.h"

#include <array>
#include <string_view>

namespace foreverviewer {

inline bool NativeBayProgramPairMatches(
        const std::vector<forevervalidator::experimental::PhysicsSandboxShaderPass> &passes,
        int materialMode) {
    if (materialMode != 31 && materialMode != 32) return false;
    const std::string_view vertex = materialMode == 31
            ? "Techno\\Media\\Text\\VHLSL\\Tex Pos Spec FCOut PC3.VHlsl.Txt"
            : "Techno\\Media\\Text\\VHLSL\\Tex Pos Spec FCOut Tex FCInSph PC3.VHlsl.Txt";
    const std::string_view pixel = materialMode == 31
            ? "Techno\\Media\\Text\\PHLSL\\DiffG_SelfI X2 Spec FCOut PC3.PHlsl.Txt"
            : "Techno\\Media\\Text\\PHLSL\\DiffG X2 Spec FCOut Trans FCInSph PC3.PHlsl.Txt";
    for (const auto &pass : passes)
        if (pass.vertexProgram.sourcePath == vertex && pass.pixelProgram.sourcePath == pixel)
            return true;
    return false;
}

inline bool NativeBayUsesVertexEye(
        const std::vector<forevervalidator::experimental::PhysicsSandboxShaderPass> &passes,
        int materialMode, int visualCoordinates) {
    return visualCoordinates >= 1 && visualCoordinates <= 2 &&
            NativeBayProgramPairMatches(passes, materialMode);
}

inline bool NativeBayInteriorHasOpaqueState(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material) {
    // Undirty (00970a60) records blending from requirement bit 8, not the
    // Translucent sampler or the interior shader's "Trans" name.
    return !material.water && material.shaderPassesComplete &&
            material.shaderPasses.size() == 1u &&
            NativeBayProgramPairMatches(material.shaderPasses, 32) &&
            material.effectiveShaderRequirementFlags &&
            (*material.effectiveShaderRequirementFlags & 0x180u) == 0u &&
            material.shaderApplyField == 0x06000001u;
}

struct NativeBayInteriorParameters {
    std::array<float, 3> gridOffset{};
    std::array<float, 3> inverseGridSize{0.0625f, 0.25f, 0.0625f};
    float sphereScale = 0.6f;
};

inline NativeBayInteriorParameters NativeBayInteriorParametersFor(
        const std::vector<forevervalidator::experimental::PhysicsSandboxShaderPass> &passes) {
    NativeBayInteriorParameters result;
    const auto read = [](const auto &program, std::string_view name,
                         unsigned components, float *destination) {
        for (const auto &load : program.loads) {
            const auto &shape = load.descriptorWords;
            if (load.name != name || (shape[0] & 7u) != components ||
                (shape[1] & 7u) != 1u || (shape[2] & 0x3ffu) != 1u) continue;
            const auto offset = shape[3] & 0x1fffu;
            if (offset < program.values.size()) {
                for (unsigned i = 0; i < components; ++i)
                    destination[i] = program.values[offset][i];
            }
            break;
        }
    };
    for (const auto &pass : passes) {
        if (pass.vertexProgram.sourcePath !=
                "Techno\\Media\\Text\\VHLSL\\Tex Pos Spec FCOut Tex FCInSph PC3.VHlsl.Txt" ||
            pass.pixelProgram.sourcePath !=
                "Techno\\Media\\Text\\PHLSL\\DiffG X2 Spec FCOut Trans FCInSph PC3.PHlsl.Txt") continue;
        read(pass.vertexProgram, "GridOffset", 3, result.gridOffset.data());
        // ParseHlslConstant strips "Inv" as an editor semantic. The stored
        // GridSize already contains the multiplier; GPU_LoadCstFloats copies it.
        read(pass.vertexProgram, "GridSize", 3, result.inverseGridSize.data());
        read(pass.pixelProgram, "SphereScale", 1, &result.sphereScale);
        break;
    }
    return result;
}

} // namespace foreverviewer
