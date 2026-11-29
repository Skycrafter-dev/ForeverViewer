#pragma once

#include <functional>
#include <string>
#include <vector>
#include "engine/resources/plug_gpu_source.h"
#include "engine/resources/system_fid_parameters.h"

struct PlugGpuDefinition {
    CMwId id;
    std::string value;
};

struct PlugGpuParameterContext {
    u32 supportedDevice = 0u;
    u32 shadowQuality = 0u;
    u32 shadowDichotomyCount = 0u;
    float shadowPower = 1.0f;
    u32 prelightMode = 0u;
    struct VertexUser {
        CMwId id;
        std::function<bool(std::string &, u32)> generate;
    };
    std::vector<VertexUser> vertexUsers;
};

bool CanParameterizePlugGpu(u32 classId, const PlugGpuSourceState &source, const CMwId &parameter,
                            const PlugGpuParameterContext &context);

// Apply mutates the native retained definition/skip state and publishes queried
// parameters, including defaults. This is only the definition phase, not GPU
// compilation/reflection or the Psh Update call that follows native Apply.
// False reports an unsafe/unsupported input; never render its partial state.
bool ApplyPlugGpuParameters(u32 classId, PlugGpuSourceState &source,
                            std::vector<PlugGpuDefinition> &definitions,
                            const CSystemFidParameters &incoming, CSystemFidParameters &collected,
                            const PlugGpuParameterContext &context);
