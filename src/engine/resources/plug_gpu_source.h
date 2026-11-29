#pragma once

#include <string_view>
#include <vector>
#include "engine/core/mw_id.h"

// Source-discovery state, before GPU compilation and ApplyFidParameters.
// The separate arrays deliberately have different native reset lifetimes.
struct PlugGpuSourceState {
    struct SkipSampler {
        CMwId name;
        bool enabled = false;
    };
    struct ShaderQuality {
        CMwId name;
        u32 level = 0u;
    };

    std::vector<CMwId> defineIds;
    std::vector<SkipSampler> skipSamplers;
    std::vector<ShaderQuality> qualities;
    std::vector<CMwId> inputTexCoordUsages;
    u32 extraTexCoordStart = 0xffffffffu;

    bool Update(u32 classId, std::string_view importedText,
            const std::vector<CMwId> &vertexUserDefines = {});
};
