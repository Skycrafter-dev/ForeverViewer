#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

class CPlugShader;
class CPlugShaderPass;
class CPlugBitmapAddress;

namespace foreverviewer {

// These are the keeper's prepared fixed-function stage descriptors, not the
// shader's authored texture operations. Only bit 1 of each stage consumes a
// sampler. The high count bit is a flag; missing prepared state must fail.
struct NativeFixedFunctionSamplerStages {
    std::uint32_t count = 0;
    std::vector<std::uint32_t> flags;
};
using NativeFixedFunctionSamplerProvider = std::function<std::optional<NativeFixedFunctionSamplerStages>(
        const CPlugShaderPass &, std::uint32_t)>;

// GetShaderBitmapAdrAtPass (009b89d0): preceding pixel GPU declaration counts,
// or the prepared fixed-function stages, up to pointer identity with pass.
// An absent pass walks the entire list, just as the original keeper does.
std::optional<std::uint32_t> NativeShaderPassSamplerOffset(
        const CPlugShader &shader, const CPlugShaderPass *pass,
        const NativeFixedFunctionSamplerProvider &fixed = {}, std::string *error = nullptr);
CPlugBitmapAddress *NativeShaderBitmapAtPass(
        CPlugShader &shader, const CPlugShaderPass *pass, std::uint32_t usage,
        const NativeFixedFunctionSamplerProvider &fixed = {}, std::string *error = nullptr);

} // namespace foreverviewer
