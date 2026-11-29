#pragma once

#include <array>

#include "format/materials/material_custom_shader_flags_archive_codec.h"
#include "format/materials/shader_requirement_archive_codec.h"

namespace TmnfFormat {

struct MaterialCustomShaderParameterArchiveCodec {
    static CPlugMaterialCustom::SParamShaderFlags Decode(
            const std::array<u32, 5u> &words) {
        CPlugMaterialCustom::SParamShaderFlags parameter;
        parameter.shaderFlags = MaterialCustomShaderFlagsArchiveCodec::Decode(
                {words[0u], words[1u]});
        parameter.visibleFilter = SPlugVisibleFilter(
                words[2u] & 0xffffu, words[2u] >> 16u);
        parameter.requirement = ShaderRequirementArchiveCodec::Decode(
                {words[3u], words[4u]});
        parameter.defaultParameter = (words[0u] & 0x80000000u) != 0u;
        return parameter;
    }

    static std::array<u32, 5u> Encode(
            const CPlugMaterialCustom::SParamShaderFlags &parameter) {
        const auto flags = MaterialCustomShaderFlagsArchiveCodec::Encode(
                parameter.shaderFlags);
        const auto requirement = ShaderRequirementArchiveCodec::Encode(
                parameter.requirement);
        return {
            flags.shaderConfigurationWord |
                    (parameter.defaultParameter ? 0x80000000u : 0u),
            flags.shaderApplyConfigurationWord,
            (parameter.visibleFilter.testedCategories_ & 0xffffu) |
                    ((parameter.visibleFilter.selectedCategories_ & 0xffffu) << 16u),
            requirement[0u], requirement[1u],
        };
    }
};

}  // namespace TmnfFormat
