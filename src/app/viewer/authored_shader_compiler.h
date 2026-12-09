#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/resources/plug_gpu_compile_policy.h"

namespace foreverviewer {

enum class AuthoredShaderStage { Vertex, Pixel };
enum class AuthoredShaderLanguage { Hlsl, Assembly };
enum class AuthoredConstantBank { Boolean = 0, Integer = 1, Float = 2, Sampler = 3 };

struct AuthoredShaderSource {
    AuthoredShaderStage stage = AuthoredShaderStage::Vertex;
    std::string name;
    std::string text;
    std::string entryPoint;
    std::string profile;
    std::vector<std::pair<std::string, std::string>> definitions;
    // Resolution is owned by the installed-asset loader, never the host cwd.
    // Arguments are include name, local/system flag, and parent source bytes.
    std::function<std::optional<std::string>(
            std::string_view, bool, std::string_view)> include;
    // Assembly carries its own version and has no entry point or CTAB.
    // Its include handler is disabled, as in the game's D3DX assembler call.
    AuthoredShaderLanguage language = AuthoredShaderLanguage::Hlsl;
    // Pixel shader model 1.0-1.3: the stages whose coordinates D3D divides
    // by their W (D3DTTFF_PROJECTED on the stage), bit N for sampler N.
    std::uint32_t projectedTextureMask = 0;
    // Native clears include tracking for each actual HLSL attempt, not when a
    // target is skipped or compilation is rejected before invoking the compiler.
    std::function<void()> beginAttempt;
};

struct AuthoredShaderConstant {
    std::string name;
    AuthoredConstantBank bank = AuthoredConstantBank::Float;
    std::uint32_t firstRegister = 0;
    std::uint32_t registerCount = 0;
    std::uint32_t parameterClass = 0;
    std::uint32_t parameterType = 0;
    std::uint32_t rows = 0;
    std::uint32_t columns = 0;
    std::uint32_t elements = 0;
    std::uint32_t structureMembers = 0;
    std::vector<std::uint32_t> defaultWords;
};

struct AuthoredShaderSemantic {
    std::string name;
    std::uint32_t index = 0;
    std::uint32_t location = 0;
    std::uint32_t mask = 0;
    std::uint32_t usedMask = 0;
    std::uint32_t systemValue = 0;
};

struct AuthoredShaderUniformBlock {
    std::string name;
    AuthoredConstantBank bank = AuthoredConstantBank::Float;
    std::uint32_t binding = 0;
    std::uint32_t bytes = 0;
};

struct AuthoredShaderSampler {
    std::string name;
    std::uint32_t slot = 0;
    std::uint32_t textureUnit = 0;
    std::uint32_t dimensions = 0;
    bool cube = false;
};

struct CompiledAuthoredShader {
    AuthoredShaderStage stage = AuthoredShaderStage::Vertex;
    std::string glsl;
    std::vector<AuthoredShaderConstant> constants;
    std::vector<AuthoredShaderSemantic> inputs;
    std::vector<AuthoredShaderSemantic> outputs;
    std::vector<AuthoredShaderUniformBlock> uniformBlocks;
    std::vector<AuthoredShaderSampler> samplers;
    // The linked pixel stage has a float4 COLOR0 and the D3D9 alpha epilogue.
    bool alphaTest = false;
};

struct CompiledAuthoredShaderPair {
    CompiledAuthoredShader vertex;
    CompiledAuthoredShader pixel;
};

// A GPU file owns a stage independently of the shader passes that use it.
// Copies share immutable bytecode/reflection; linking never consumes or edits
// them. GLSL and GL bindings are pair-specific and absent from Reflection().
class CompiledAuthoredShaderStage {
public:
    const CompiledAuthoredShader &Reflection() const;
    std::string_view Profile() const;
    const PlugGpuCompileMacros &Macros() const;
    // Full D3D token. HLSL resources publish its low word; Psh retains its parsed source version.
    std::uint32_t BytecodeVersion() const;
    // The instruction tally the game's disassembler (FUN_009bf5a0) makes of
    // a program, which orders the shader keepers (from this compiler's
    // bytecode: a native compiler's may differ).
    std::uint32_t InstructionSlots() const;
private:
    struct State;
    explicit CompiledAuthoredShaderStage(std::shared_ptr<const State> state);
    std::shared_ptr<const State> state_;
    friend std::optional<CompiledAuthoredShaderStage> CompileAuthoredShaderStage(
            const AuthoredShaderSource &, std::string *);
    friend std::optional<CompiledAuthoredShaderStage> CompileNativeAuthoredShaderStage(
            const AuthoredShaderSource &, PlugGpuCompileState &,
            const PlugGpuCompileCapabilities &, std::string *);
    friend std::optional<CompiledAuthoredShaderPair> LinkAuthoredShaderStages(
            const CompiledAuthoredShaderStage &, const CompiledAuthoredShaderStage &, std::string *);
};

std::optional<CompiledAuthoredShaderStage> CompileAuthoredShaderStage(
        const AuthoredShaderSource &source, std::string *error);
std::optional<CompiledAuthoredShaderStage> CompileNativeAuthoredShaderStage(
        const AuthoredShaderSource &source, PlugGpuCompileState &state,
        const PlugGpuCompileCapabilities &capabilities, std::string *error);
std::optional<CompiledAuthoredShaderPair> LinkAuthoredShaderStages(
        const CompiledAuthoredShaderStage &vertex, const CompiledAuthoredShaderStage &pixel,
        std::string *error);

// Preserves source offsets and line endings. Unsupported qualified syntax is
// rejected instead of silently selecting another entry point or shader model.
std::optional<std::string> SelectAuthoredShaderProfile(
        const AuthoredShaderSource &source, std::string *error);

// Pure native compilation, with no GL context, subprocess or Wine dependency.
// The result requires GL3.3 plus ARB_gpu_shader5 and separate shader objects.
// Failure leaves the caller's current rendering pipeline untouched.
std::optional<CompiledAuthoredShaderPair> CompileAuthoredShaderPair(
        const AuthoredShaderSource &vertex,
        const AuthoredShaderSource &pixel,
        std::string *error);

// Use the reversed TMUF capability/profile/macro policy with the native Linux
// compiler. Sources must leave profile/definitions empty; retained definitions
// and versions live in the two states, including mutations on failed retries.
// Compiler diagnostics are not rewritten to impersonate D3DX. Unsupported
// backend syntax/translation fails closed, rather than selecting a guessed
// substitute. Reflection/publication into the resource graph is separate.
std::optional<CompiledAuthoredShaderPair> CompileNativeAuthoredShaderPair(
        const AuthoredShaderSource &vertex, const AuthoredShaderSource &pixel,
        PlugGpuCompileState &vertexState, PlugGpuCompileState &pixelState,
        const PlugGpuCompileCapabilities &capabilities, std::string *error);

} // namespace foreverviewer
