#pragma once

#include <array>
#include <vector>
#include "engine/core/mw_id.h"

struct PlugGpuLoadFx {
    CMwId name;
    u32 fields = 0u;
};

struct PlugGpuFxState {
    std::vector<PlugGpuLoadFx> loads;
    std::vector<std::array<float, 4u>> values;
};

bool PlugGpuLoadsEqual(const std::vector<PlugGpuLoadFx> &left,
                      const std::vector<PlugGpuLoadFx> &right);

// The array portion of SetFileGpu (008c9460). Call only after resource identity
// changed and its compilation succeeded; a failed replacement keeps the old
// resource and these arrays. A null replacement clears both arrays.
void ReplacePlugGpuFx(PlugGpuFxState &pass, const PlugGpuFxState *replacement, bool ready);

enum class PlugGpuFxUpdate { Unchanged, Updated, Invalid };

// FxValueUpdateFromGpu (008c91b0): retain the first old name/shape match while
// relocating values to the new layout. Invalid native overreads or unwritten
// allocation gaps are rejected without changing pass, never filled by guess.
PlugGpuFxUpdate UpdatePlugGpuFx(PlugGpuFxState &pass, const PlugGpuFxState *gpu, bool ready);
