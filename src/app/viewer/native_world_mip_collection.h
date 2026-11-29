#pragma once

#include "native_world_mip_refresh.h"
#include "native_world_visibility.h"

#include <optional>

namespace foreverviewer {

struct NativeWorldMipCells {
    std::vector<NativeWorldMipCell> cells;
    NativeWorldMipCell outside;
};

// CullObjects (005537c0) -> CellCullAndRenderObjects (00552110) ->
// CellAreAllMipLow (00551eb0). The caller retains selector state across
// traversals. A broad all-low exit does not overwrite that stored state.
// Visitor adds RenderHighMip(cell, record, child, location, corpus) and
// RenderCell(cell, mask, allLow) to the world-cull volume callback contract.
template <typename Visitor>
void WalkNativeWorldMipScene(const NativeWorldCullScene &grid,
        const NativeWorldMipCells &mips, const std::vector<NativeWorldCullPlane> &planes,
        std::uint16_t visibilityFilter, bool skipOutside,
        const NativeWorldMipRefreshState &state,
        std::vector<NativeWorldMipSelectorState> &selectors, Visitor &visitor) {
    assert(mips.cells.size() == grid.cells.size());
    struct Adapter {
        const NativeWorldMipCells &mips;
        const NativeWorldMipRefreshState &state;
        std::vector<NativeWorldMipSelectorState> &selectors;
        Visitor &visitor;

        void RenderCell(std::uint32_t index, std::uint32_t mask) {
            const auto &cell = index == UINT32_MAX ? mips.outside : mips.cells[index];
            const bool allLow = RefreshNativeWorldCellMips(cell, state, selectors,
                    [&](std::uint32_t record, std::uint32_t child,
                        std::uint32_t location, std::uint32_t corpus) {
                        visitor.RenderHighMip(index, record, child, location, corpus);
                    });
            // Physical split selection consumes this cell's result now, not
            // a frame-global effective quality after other cells run.
            visitor.RenderCell(index, mask, allLow);
        }
        void UpdateVolumes(std::uint32_t level, std::uint32_t parent,
                           const NativeWorldCullBox &box) {
            visitor.UpdateVolumes(level, parent, box);
        }
        void CopyVolumes(std::uint32_t to, std::uint32_t from) {
            visitor.CopyVolumes(to, from);
        }
    } adapter{mips, state, selectors, visitor};
    WalkNativeWorldCullScene(grid, planes, visibilityFilter, skipOutside, adapter);
}

struct NativeWorldMipRuntime {
    NativeWorldMipCells mips;
    std::vector<NativeWorldMipSelectorState> selectors;
    // Only single-record selectors can be represented by one frame level.
    std::vector<bool> registered;
};

struct NativeWorldMipFrame {
    // UINT32_MAX rejects a registered selector whose cell was not visited.
    std::vector<std::uint32_t> levels;
    // No value on a broad exit: never expose an unknown or cross-pass cache.
    std::vector<std::optional<float>> refreshedDepths;
};

inline void RecordNativeWorldMipCellFrame(const NativeWorldMipRuntime &runtime,
        const NativeWorldMipRefreshState &state, std::uint32_t index,
        bool allLow, NativeWorldMipFrame &frame) {
    const auto &cell = index == UINT32_MAX ? runtime.mips.outside : runtime.mips.cells[index];
    const bool refreshed = NativeWorldCellRefreshesMips(cell, state);
    for (const auto &record : cell.records) {
        const auto &selector = runtime.selectors[record.selectorIndex];
        frame.levels[record.selectorIndex] = allLow
                ? static_cast<std::uint32_t>(selector.children.size() - 1u) : selector.quality;
        if (refreshed) frame.refreshedDepths[record.selectorIndex] = selector.scaledDepth;
    }
}

// This projection is valid only for unique selector registrations. In that
// case every submitted level is either freshly written or the all-low
// physical bypass, independent of the selector's previous stored quality.
inline NativeWorldMipFrame CollectNativeWorldMipFrame(const NativeWorldCullScene &grid,
        NativeWorldMipRuntime &runtime, const std::vector<NativeWorldCullPlane> &planes,
        std::uint16_t visibilityFilter, bool skipOutside,
        const NativeWorldMipRefreshState &state) {
    NativeWorldMipFrame frame;
    frame.levels.resize(runtime.selectors.size(), UINT32_MAX);
    frame.refreshedDepths.resize(runtime.selectors.size());
    struct Visitor {
        const NativeWorldMipRuntime &runtime;
        const NativeWorldMipRefreshState &state;
        NativeWorldMipFrame &frame;
        void RenderHighMip(std::uint32_t, std::uint32_t, std::uint32_t,
                           std::uint32_t, std::uint32_t) {}
        void RenderCell(std::uint32_t index, std::uint32_t, bool allLow) {
            RecordNativeWorldMipCellFrame(runtime, state, index, allLow, frame);
        }
        void UpdateVolumes(std::uint32_t, std::uint32_t, const NativeWorldCullBox &) {}
        void CopyVolumes(std::uint32_t, std::uint32_t) {}
    } visitor{runtime, state, frame};
    WalkNativeWorldMipScene(grid, runtime.mips, planes, visibilityFilter, skipOutside,
            state, runtime.selectors, visitor);
    return frame;
}

} // namespace foreverviewer
