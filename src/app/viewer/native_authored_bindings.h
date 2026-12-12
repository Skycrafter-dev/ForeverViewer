#pragma once

#include "app/viewer/authored_shader_compiler.h"
#include "engine/resources/plug_gpu_fx.h"

#include <array>

class CPlugShader;

namespace foreverviewer {

struct NativeAuthoredBuiltin {
    std::string_view name;
    AuthoredConstantBank bank;
    std::uint32_t registers, fixedRegister, usages;
};

// Registry order is significant: ParseHlslConstant stops at the first matching
// name boundary, including when that entry falls back to a custom parameter.
const std::array<NativeAuthoredBuiltin, 218> &NativeAuthoredBuiltinRegistry();

struct NativeAuthoredSampler {
    std::string name;
    std::uint32_t dimension = 0, slot = 0;
};

struct NativeAuthoredLoad {
    bool builtin = false;
    std::uint32_t definition = 0, slot = 0, usage = 0;
    bool lateSampler = false;
};

struct NativeAuthoredParameter {
    std::string name;
    std::uint32_t components = 0, vectors = 0, valueKind = 0, elements = 0, valueStart = 0;
};

using NativeAuthoredWords = std::array<std::uint32_t, 4>;

struct NativeAuthoredBindings {
    std::vector<NativeAuthoredSampler> samplers;
    // Boolean, integer and float banks, in AuthoredConstantBank order.
    std::array<std::vector<NativeAuthoredLoad>, 3> loads;
    std::vector<NativeAuthoredParameter> parameters;
    std::vector<NativeAuthoredWords> defaults;
    std::vector<std::string> lateSamplers;
    std::vector<NativeAuthoredLoad> fixed;
    std::uint32_t floatRegisterEnd = 0;
};

// UpdatePlugFromByteCode (008dc930), ParseHlslConstant (008dbd30),
// ParseHlslSampler (008dc6d0), LoadDescsOnUpdate (00892c00). Unsupported
// structure/default overreads are rejected, never approximated or performed.
std::optional<NativeAuthoredBindings> BuildNativeAuthoredBindings(
        const std::vector<AuthoredShaderConstant> &constants, AuthoredShaderStage stage, std::string *error);

// The same packed descriptors/value words used by ShaderPass archives and
// native SetFileGpu/FxValueUpdateFromGpu, not a second parameter-name scheme.
std::optional<PlugGpuFxState> BuildNativeAuthoredFxState(
        const NativeAuthoredBindings &bindings, std::string *error);

struct NativeAuthoredValueRequest {
    std::string_view name;
    AuthoredConstantBank bank = AuthoredConstantBank::Float;
    std::uint32_t usage = 0;
    // Nonempty for a late sampler; usage then indexes lateSamplers, not a slot.
    std::string_view sampler;
    const NativeAuthoredParameter *parameter = nullptr;
    // Registry identity from the GPU load; absent for custom/manual requests.
    std::uint32_t definition = UINT32_MAX;
    // A custom parameter's default in the program source (its LoadFx
    // literal), when the destination holds the pass's value.
    const NativeAuthoredWords *programDefault = nullptr;
};

// Values are already evaluated native register vectors. The provider does not
// apply editor semantics (Inv, In01, Rgb) or transpose matrices a second time.
// An unresolved built-in fails; an unresolved custom value keeps its defaults.
using NativeAuthoredValueProvider = std::function<bool(
        const NativeAuthoredValueRequest &, NativeAuthoredWords *, std::size_t)>;

struct NativeAuthoredRegisters {
    std::array<NativeAuthoredWords, 256> floating{};
    std::array<NativeAuthoredWords, 16> integer{}, boolean{};
};

std::optional<NativeAuthoredRegisters> ResolveNativeAuthoredRegisters(
        const NativeAuthoredBindings &bindings, const NativeAuthoredValueProvider &provider,
        std::string *error);

// A supplied pass owns custom values; only built-ins use provider. The caller
// must synchronize its layout at GPU replacement/update time, not every draw.
std::optional<NativeAuthoredRegisters> ResolveNativeAuthoredRegisters(
        const NativeAuthoredBindings &bindings, const PlugGpuFxState &pass,
        const NativeAuthoredValueProvider &provider, std::string *error);

// GPU_LoadCstFloats resolves late names in the GPU resource's load array, not
// in a pass or material cache. Keep this mutable copy until a new publication.
// A miss becomes usage zero; neither a later rename nor a failed value lookup
// retries it. The immutable reflection overloads above retain their behavior.
std::optional<NativeAuthoredRegisters> ResolveNativeAuthoredPassRegisters(
        NativeAuthoredBindings &state, CPlugShader *shader, const PlugGpuFxState &pass,
        const NativeAuthoredValueProvider &provider, std::string *error);

} // namespace foreverviewer
