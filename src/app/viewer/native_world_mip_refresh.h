#pragma once

#include "native_render_geometry.h"

#include <cassert>
#include <cmath>
#include <vector>

namespace foreverviewer {

struct NativeWorldMipSelectorState {
    std::vector<std::uint32_t> children;
    std::vector<std::uint32_t> distribution;
    float distributionStart = 0.0f;
    float inverseDistributionSpan = 0.0f;
    std::uint32_t quality = 0;
    float scaledDepth = 0.0f;
};

struct NativeWorldMipRecord {
    std::uint32_t selectorIndex = 0;
    std::uint32_t corpus = 0;
    std::uint32_t locationIndex = 0;
    std::array<float, 3> center{};
    float radius = 0.0f;
};

struct NativeWorldMipCell {
    std::array<float, 3> center{};
    float radius = 0.0f;
    float lowMipThreshold = 0.0f;
    std::vector<NativeWorldMipRecord> records;
};

struct NativeWorldMipRefreshState {
    std::uint32_t mode = 0;
    std::array<float, 4> nearPlane{};
    float projectionFactor = 1.0f;
    float scaleZ = 1.0f;
};

namespace world_mip_refresh_detail {

inline float MinimumDepth(const std::array<float, 3> &center, float radius,
                          const std::array<float, 4> &plane) {
    using namespace render_geometry_detail;
    const float distance = static_cast<float>(Add(Add(Add(
            Multiply(plane[1], center[1]), Multiply(plane[0], center[0])),
            Multiply(plane[2], center[2])), plane[3]));
    return static_cast<float>(Add(-distance, -radius));
}

inline std::uint32_t SetQualityFromMinZ(NativeWorldMipSelectorState &selector,
                                      float depth, float scaleZ) {
    using namespace render_geometry_detail;
    assert(!selector.children.empty() && !selector.distribution.empty());
    selector.scaledDepth = static_cast<float>(Multiply(scaleZ, depth));
    const float fraction = static_cast<float>(Multiply(
            Add(selector.scaledDepth, -selector.distributionStart), selector.inverseDistributionSpan));
    if (fraction < 0.00001f) return selector.quality = 0u;
    const auto last = static_cast<std::uint32_t>(selector.children.size() - 1u);
    if (fraction > 0.9999899864196777f) return selector.quality = last;
    const float position = static_cast<float>(Multiply(selector.distribution.size(), fraction));
    const float centered = static_cast<float>(Add(position, -0.5));
    const auto index = static_cast<std::size_t>(std::lrint(centered));
    assert(index < selector.distribution.size());
    const auto selected = selector.distribution[index];
    return selector.quality = selected < selector.children.size() ? selected : last;
}

} // namespace world_mip_refresh_detail

inline bool NativeWorldCellRefreshesMips(const NativeWorldMipCell &cell,
        const NativeWorldMipRefreshState &state) {
    using namespace render_geometry_detail;
    using namespace world_mip_refresh_detail;
    if (cell.lowMipThreshold == 0.0f || state.mode == 2u) return false;
    if (state.mode == 1u) return true;
    const float minimum = MinimumDepth(cell.center, cell.radius, state.nearPlane);
    const float scaled = static_cast<float>(Multiply(minimum,
            Multiply(state.projectionFactor, state.scaleZ)));
    return !(cell.lowMipThreshold <= scaled);
}

// CellAreAllMipLow (00551eb0). Bounds, distribution tables and finite camera
// parameters are native inputs. The callback receives record index, selected
// child, location index and corpus. Selectors may be shared by multiple records.
template <typename SubmitTree>
bool RefreshNativeWorldCellMips(const NativeWorldMipCell &cell,
        const NativeWorldMipRefreshState &state,
        std::vector<NativeWorldMipSelectorState> &selectors, SubmitTree &&submitTree) {
    using namespace render_geometry_detail;
    using namespace world_mip_refresh_detail;
    if (!NativeWorldCellRefreshesMips(cell, state)) return true;
    bool allLow = true;
    for (const auto &record : cell.records) {
        assert(record.selectorIndex < selectors.size());
        auto &selector = selectors[record.selectorIndex];
        assert(!selector.children.empty());
        if (state.mode == 1u) {
            selector.quality = 0u;
            selector.scaledDepth = 0.0f;
        } else {
            const float minimum = MinimumDepth(record.center, record.radius, state.nearPlane);
            const float projected = static_cast<float>(Multiply(minimum, state.projectionFactor));
            SetQualityFromMinZ(selector, projected, state.scaleZ);
        }
        if (selector.quality < selector.children.size() - 1u) allLow = false;
    }
    if (allLow) return true;
    // Native submits only after all updates; shared selectors use their final quality.
    for (std::uint32_t i = 0; i < cell.records.size(); ++i) {
        const auto &record = cell.records[i];
        const auto &selector = selectors[record.selectorIndex];
        if (selector.quality != selector.children.size() - 1u)
            submitTree(i, selector.children[selector.quality], record.locationIndex, record.corpus);
    }
    return false;
}

} // namespace foreverviewer
