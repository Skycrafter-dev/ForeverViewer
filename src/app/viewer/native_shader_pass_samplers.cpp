#include "app/viewer/native_shader_pass_samplers.h"
#include "engine/rendering/plug_shader.h"
#include "engine/resources/plug_file_gpu.h"

namespace foreverviewer {

std::optional<std::uint32_t> NativeShaderPassSamplerOffset(
        const CPlugShader &shader, const CPlugShaderPass *pass,
        const NativeFixedFunctionSamplerProvider &fixed, std::string *error) {
    if (error) error->clear();
    std::uint32_t result = 0;
    for (std::uint32_t i = 0; i < shader.GetPassToRenderCount(); ++i) {
        const auto *previous = shader.GetPassToRender(i);
        if (previous == pass) break;
        if (!previous) {
            if (error) *error = "Null preceding shader pass";
            return {};
        }
        if (const auto *gpu = previous->FileGpu(1u)) {
            result += static_cast<std::uint32_t>(gpu->SamplerNames().size());
        } else {
            const auto stages = fixed ? fixed(*previous, i) : std::nullopt;
            if (!stages || (stages->count & 0x7fffffffu) > stages->flags.size()) {
                if (error) *error = "Missing prepared fixed-function sampler stages";
                return {};
            }
            for (std::uint32_t j = 0; j < (stages->count & 0x7fffffffu); ++j)
                result += (stages->flags[j] >> 1u) & 1u;
        }
    }
    return result;
}

CPlugBitmapAddress *NativeShaderBitmapAtPass(
        CPlugShader &shader, const CPlugShaderPass *pass, std::uint32_t usage,
        const NativeFixedFunctionSamplerProvider &fixed, std::string *error) {
    const auto offset = NativeShaderPassSamplerOffset(shader, pass, fixed, error);
    if (!offset) return nullptr;
    const std::uint32_t index = usage + *offset;
    if (index >= shader.GetBitmapAdrToRenderCount()) {
        if (error) *error = "Native pass sampler exceeds the shader's bitmap array";
        return nullptr;
    }
    return shader.GetBitmapAdrToRenderFromId(index);
}

} // namespace foreverviewer
