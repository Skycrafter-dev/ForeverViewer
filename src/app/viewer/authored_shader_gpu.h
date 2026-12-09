#pragma once

#include "app/viewer/native_authored_bindings.h"
#include "app/viewer/native_shader_include.h"
#include "engine/resources/plug_file_gpu.h"

class CPlugShaderPass;

namespace foreverviewer {

// Backend resource with explicit native caps. A file-factory scope additionally
// supplies parameter context and resolves includes from the installed assets.
class AuthoredShaderGpu final : public CPlugFileGPU {
public:
    struct Program {
        CompiledAuthoredShaderStage stage;
        NativeAuthoredBindings bindings;
    };
    AuthoredShaderGpu(AuthoredShaderSource source, PlugGpuCompileCapabilities capabilities,
                      PlugGpuCompileState state = {0x101u, {}},
                      std::optional<PlugGpuParameterContext> parameters = std::nullopt);
    bool Compile(int force, std::string *error = nullptr) override;
    void SetSourceText(std::string text);
    // The stages a shader model 1.0-1.3 pixel program samples projected
    // (applied at the next Compile).
    void SetProjectedTextureMask(std::uint32_t mask) { projectedTextureMask_ = mask; }
    std::uint32_t ProjectedTextureMask() const { return projectedTextureMask_; }
    using IncludeResolver = std::function<std::optional<std::string>(
        NativeShaderIncludeState &, std::string_view, bool)>;
    void SetNativeIncludeResolver(IncludeResolver resolver, std::function<void()> beginAttempt = {});
    const NativeShaderIncludeState &Includes() const { return includes_; }
    const std::shared_ptr<const Program> &CompiledProgram() const { return program_; }
    std::optional<NativeAuthoredRegisters> ResolveRegisters(const CPlugShaderPass &pass, unsigned stage,
            const NativeAuthoredValueProvider &provider, std::string *error);
    // The bindings ResolveRegisters reads (late samplers resolved to their
    // layers once it ran).
    const NativeAuthoredBindings &BindingState() const { return bindingState_; }

private:
    AuthoredShaderSource source_;
    std::uint32_t projectedTextureMask_ = 0;
    PlugGpuCompileCapabilities capabilities_;
    std::shared_ptr<const Program> program_;
    NativeAuthoredBindings bindingState_;
    NativeShaderIncludeState includes_;
    std::optional<IncludeResolver> includeResolver_;
    std::function<void()> beginNativeAttempt_;
};

} // namespace foreverviewer
