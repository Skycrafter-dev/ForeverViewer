#pragma once

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "engine/resources/plug_gpu_parameters.h"

using PlugGpuCompileMacros = std::vector<std::pair<std::string, std::string>>;

// Explicit native inputs, not a guessed hardware preset. Format categories
// retain their original order and duplicate entries (first match wins).
struct PlugGpuCompileCapabilities {
    u32 supportedDevice = 0;
    u32 deviceClass = 0; // CDx9DeviceCaps + 0x460
    u32 deviceType = 0;
    u32 vertexShaderVersion = 0;
    u32 pixelShaderVersion = 0;
    u32 declarationTypes = 0;
    u32 deviceCaps2 = 0;
    u32 textureCaps = 0;
    u32 disableDepthShadow = 0;
    u32 forceShadowModel = 0;
    u32 shaderQuality = 0;
    u32 shadowQuality = 0;
    struct Format { u32 format, flags; };
    std::array<std::vector<Format>, 8> formats;
};

bool PlugGpuCanRenderShadowFloat(const PlugGpuCompileCapabilities &caps);
bool PlugGpuCanRenderShadowDepth(const PlugGpuCompileCapabilities &caps);
bool BeginPlugGpuCompile(bool vertex, const PlugGpuCompileCapabilities &caps,
                         PlugGpuCompileMacros &macros);
bool CanTargetPlugGpuCompile(const PlugGpuCompileCapabilities &caps, u32 version);

struct PlugGpuCompileState {
    u32 version = 0;
    std::vector<PlugGpuDefinition> definitions;
};

struct PlugGpuCompileAttempt {
    std::string_view profile;
    std::string_view entryPoint;
    u32 version = 0;
    u32 flags = 0;
    PlugGpuCompileMacros macros;
};

// Compiler/COM ownership belongs to the adapter. Distinguish an absent
// diagnostic buffer from an empty one; native version publication uses this.
struct PlugGpuCompileResponse {
    std::int32_t status = -1;
    bool hasCode = false;
    bool hasConstants = false;
    std::optional<std::string> diagnostic;
};

struct PlugGpuCompileCallbacks {
    std::function<bool(PlugGpuCompileMacros &, u32 &)> begin;
    std::function<bool(u32)> target;
    std::function<PlugGpuCompileResponse(const PlugGpuCompileAttempt &)> compile;
};

// Native profile/macro/retry phase only. The compiler adapter must discard its
// previous attempt before each call and retain the successful artifact. This
// does not replace bytecode reflection, CompileEnd or resource publication.
bool CompilePlugGpu(bool vertex, std::string_view source, PlugGpuCompileState &state,
                    const PlugGpuCompileCallbacks &callbacks);
