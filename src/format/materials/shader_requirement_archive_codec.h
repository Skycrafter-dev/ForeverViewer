#pragma once

#include <array>

#include "engine/rendering/plug_shader.h"

namespace TmnfFormat {

struct ShaderRequirementArchiveCodec {
    static CPlugShader::SRequirement Decode(std::array<u32, 2u> words) {
        CPlugShader::SRequirement requirement;
        requirement.renderStateWords_ = words;
        return requirement;
    }

    static std::array<u32, 2u> Encode(
            const CPlugShader::SRequirement &requirement) {
        return requirement.renderStateWords_;
    }
};

}  // namespace TmnfFormat
