#include "engine/resources/plug_gpu_fx.h"

#include <algorithm>
#include <cstring>

bool PlugGpuLoadsEqual(const std::vector<PlugGpuLoadFx> &left,
                      const std::vector<PlugGpuLoadFx> &right) {
    return left.size() == right.size() && std::equal(left.begin(), left.end(), right.begin(),
        [](const auto &a, const auto &b) {
            return a.name == b.name && ((a.fields ^ b.fields) & ~0x1c0u) == 0u;
        });
}

void ReplacePlugGpuFx(PlugGpuFxState &pass, const PlugGpuFxState *replacement, bool ready) {
    if (replacement == nullptr) {
        pass.loads.clear();
        pass.values.clear();
        return;
    }
    const bool equal = PlugGpuLoadsEqual(pass.loads, replacement->loads);
    if (ready) pass.loads = replacement->loads;
    if (!equal) pass.values = replacement->values;
}

PlugGpuFxUpdate UpdatePlugGpuFx(PlugGpuFxState &pass, const PlugGpuFxState *gpu, bool ready) {
    if (gpu == nullptr || !ready) return PlugGpuFxUpdate::Unchanged;
    const bool equal = PlugGpuLoadsEqual(pass.loads, gpu->loads);
    if (equal && pass.values.size() == gpu->values.size()) return PlugGpuFxUpdate::Unchanged;
    // Equal layouts with unequal storage first replace the entire old value
    // array. The subsequent first-match search reads those new defaults.
    const auto &previousValues = equal ? gpu->values : pass.values;
    PlugGpuFxState updated;
    updated.loads = gpu->loads;
    updated.values.resize(gpu->values.size());
    std::vector<bool> written(updated.values.size(), false);
    for (const auto &load : gpu->loads) {
        const auto previous = std::find_if(pass.loads.begin(), pass.loads.end(), [&](const auto &candidate) {
            return candidate.name == load.name && ((candidate.fields ^ load.fields) & 0x7fe3fu) == 0u;
        });
        const auto &source = previous == pass.loads.end() ? gpu->values : previousValues;
        const u32 first = (previous == pass.loads.end() ? load.fields : previous->fields) >> 19u;
        const u32 destination = load.fields >> 19u;
        const u32 count = ((load.fields >> 3u) & 7u) * ((load.fields >> 9u) & 0x3ffu);
        if (count == 0u) continue;
        if (first > source.size() || count > source.size() - first ||
            destination > updated.values.size() || count > updated.values.size() - destination)
            return PlugGpuFxUpdate::Invalid;
        std::memcpy(updated.values.data() + destination, source.data() + first,
                    count * sizeof(updated.values.front()));
        std::fill_n(written.begin() + destination, count, true);
    }
    if (std::find(written.begin(), written.end(), false) != written.end()) return PlugGpuFxUpdate::Invalid;
    pass = std::move(updated);
    return PlugGpuFxUpdate::Updated;
}
