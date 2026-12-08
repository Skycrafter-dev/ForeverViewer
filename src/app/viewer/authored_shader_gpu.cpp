#include "app/viewer/authored_shader_gpu.h"
#include "app/viewer/native_assembly_pixel.h"
#include "engine/rendering/plug_shader.h"

#include <stdexcept>

namespace foreverviewer {
namespace {
u32 FileClassId(const AuthoredShaderSource &source) {
    if (source.language == AuthoredShaderLanguage::Assembly) {
        if (source.stage != AuthoredShaderStage::Pixel)
            throw std::invalid_argument("CPlugFileVsh source generation is not implemented");
        return 0x09045000u;
    }
    return source.stage == AuthoredShaderStage::Vertex ? 0x09074000u : 0x09077000u;
}
}

AuthoredShaderGpu::AuthoredShaderGpu(AuthoredShaderSource source,
        PlugGpuCompileCapabilities capabilities, PlugGpuCompileState state,
        std::optional<PlugGpuParameterContext> parameters)
    : CPlugFileGPU(FileClassId(source), std::move(parameters)),
      source_(std::move(source)), capabilities_(std::move(capabilities)) {
    compileState_ = std::move(state);
    SetText(source_.text);
    source_.text.clear();
}

void AuthoredShaderGpu::SetSourceText(std::string text) {
    SetText(text);
}

void AuthoredShaderGpu::SetNativeIncludeResolver(IncludeResolver resolver, std::function<void()> beginAttempt) {
    includeResolver_ = std::move(resolver);
    beginNativeAttempt_ = std::move(beginAttempt);
}

std::optional<NativeAuthoredRegisters> AuthoredShaderGpu::ResolveRegisters(
        const CPlugShaderPass &pass, unsigned stage,
        const NativeAuthoredValueProvider &provider, std::string *error) {
    if (stage > 1u || pass.FileGpu(stage) != this || !IsReady() || !program_) {
        if (error) *error = "Native register resolution requires the pass's published GPU";
        return {};
    }
    return ResolveNativeAuthoredPassRegisters(bindingState_, pass.Shader(), pass.FxState(stage), provider, error);
}

bool AuthoredShaderGpu::Compile(int, std::string *error) {
    auto source = source_;
    source.text = Text().String();
    source.projectedTextureMask = projectedTextureMask_;
    // Bind the current instance only for this call, not in copyable source state.
    if (includeResolver_) {
        source.beginAttempt = [this] {
            includes_.BeginAttempt();
            if (beginNativeAttempt_) beginNativeAttempt_();
        };
        source.include = [this](std::string_view name, bool local, std::string_view) {
            return *includeResolver_ ? (*includeResolver_)(includes_, name, local) : std::optional<std::string>{};
        };
    }
    std::optional<CompiledAuthoredShaderStage> stage;
    std::optional<NativeAuthoredBindings> bindings;
    NativeAssemblyPixelState assembly;
    if (source.language == AuthoredShaderLanguage::Assembly) {
        if (error) error->clear();
        if (!source.definitions.empty() || !source.profile.empty() || !source.entryPoint.empty()) {
            if (error) *error = "Native Psh compilation owns definitions and the source version";
            return false;
        }
        std::string diagnostic;
        const bool success = CompileNativeAssemblyPixel(source.text, compileState_, assembly,
                [&](const NativeAssemblyPixelState &) {
                    for (const auto &definition : compileState_.definitions)
                        source.definitions.emplace_back(definition.id.GetName().String(), definition.value);
                    // CVisionViewportDx9::PixelShaderCompileAndCheck (00987c40).
                    source.definitions.emplace_back("DGbxVersion", "1");
                    stage = CompileAuthoredShaderStage(source, &diagnostic);
                    return stage.has_value();
                }, error);
        if (!success) {
            if (error && !diagnostic.empty()) *error += "\n" + diagnostic;
            return false;
        }
        bindings = std::move(assembly.bindings);
    } else {
        stage = CompileNativeAuthoredShaderStage(source, compileState_, capabilities_, error);
        if (!stage) return false;
        bindings = BuildNativeAuthoredBindings(stage->Reflection().constants, source_.stage, error);
    }
    if (!bindings) return false;
    auto fx = BuildNativeAuthoredFxState(*bindings, error);
    if (!fx) return false;
    auto program = std::make_shared<Program>(Program{std::move(*stage), std::move(*bindings)});
    const auto version = program->stage.BytecodeVersion();
    const auto semantics = [](const std::vector<AuthoredShaderSemantic> &signature) {
        std::vector<PlugGpuSemantic> result;
        result.reserve(signature.size());
        for (const auto &semantic : signature)
            result.push_back({PlugGpuSemanticUsage(semantic.name), semantic.index});
        return result;
    };
    const auto &reflection = program->stage.Reflection();
    const auto geometry = ReflectPlugGpuGeometry(source_.stage == AuthoredShaderStage::Vertex,
            semantics(reflection.inputs), semantics(reflection.outputs));
    std::vector<CMwId> samplerNames;
    for (const auto &sampler : program->bindings.samplers)
        samplerNames.push_back(CMwId::CreateFromLocalName(sampler.name.c_str()));
    // UpdatePlugFromByteCode replaces load arrays before notifying receivers.
    // Source edits and failed compilation must retain the old resolved state.
    bindingState_ = program->bindings;
    program_ = std::move(program);
    if (source.language == AuthoredShaderLanguage::Assembly)
        PublishAssemblyPixel(std::move(*fx), std::move(samplerNames), assembly.outputAlphaTextureApplyIndex);
    else Publish(version, std::move(*fx), geometry, std::move(samplerNames));
    return true;
}

} // namespace foreverviewer
