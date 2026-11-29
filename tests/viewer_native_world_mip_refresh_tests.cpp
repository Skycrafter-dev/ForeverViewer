#include "app/viewer/native_world_mip_refresh.h"
#include "app/viewer/native_world_mip_collection.h"
#include "app/viewer/native_world_frame_collection.h"

#include <iostream>

namespace {
bool CompletePhysicalFrame() {
    using namespace foreverviewer;
    NativeWorldPlaneCullScene scene;
    scene.grid.bounds = {{0, 0, 0, 1, 1, 1}};
    scene.grid.levels.resize(1);
    scene.grid.cells.resize(1);
    scene.cells.resize(1);
    scene.highMipCells.resize(1);
    scene.grid.outsideCell.emplace();
    scene.grid.outsideCell->kind = NativeWorldCullCell::Kind::Objects;
    NativeWorldMipRuntime runtime;
    runtime.mips.cells.resize(1);
    runtime.mips.outside.lowMipThreshold = 100;
    runtime.mips.outside.records = {{0, 0, 0, {{0, 0, 5}}, 0}, {1, 0, 0, {{0, 0, 50}}, 0}};
    runtime.selectors.resize(2);
    runtime.registered = {true, true};
    for (auto &selector : runtime.selectors) {
        selector.children = {0, 1};
        selector.distribution = {0};
        selector.distributionStart = 10;
        selector.inverseDistributionSpan = 100000;
        selector.quality = 99;
    }
    NativeWorldPlaneCullObject ordinary, packed, high;
    ordinary.sourceInstanceIndices = {3};
    ordinary.nativeFaceCullDisabled = true;
    ordinary.ordinarySplits = NativeWorldSplitRange{2, 3};
    ordinary.ordinaryMipBinding = NativeWorldPackedMipBinding{0, 1};
    packed.sourceInstanceIndices = {0, 1, 2};
    packed.nativeFaceCullDisabled = true;
    packed.packedSubmission = NativeWorldPackedSubmission{1, {{UINT32_MAX, 0}, {0, 1}, {1, 1}}};
    high.sourceInstanceIndices = {4};
    high.ordinarySplits = NativeWorldSplitRange{0, 7};
    scene.outside = {ordinary, packed};
    scene.highMipOutside = {{0, 0, high}};
    std::vector<std::optional<std::uint32_t>> requirements(5, 0x40000000u);
    NativeWorldMipRefreshState state;
    state.nearPlane = {{0, 0, -1, 0}};
    const auto collect = [&]() {
        // This fixture mutates scene providers/requirements between calls.
        NativeWorldBaseFrameCache cache;
        return CollectNativeWorldBaseFrame(scene, runtime, {}, 0u, false, state, requirements, cache);
    };
    auto frame = collect();
    if (!frame.draws || frame.draws->size() != 3 ||
            (*frame.draws)[0].object != &scene.highMipOutside[0].object ||
            (*frame.draws)[0].splits.count != 7 ||
            (*frame.draws)[1].object != &scene.outside[1] ||
            (*frame.draws)[1].splits.first != 0 || (*frame.draws)[1].splits.count != 1 ||
            (*frame.draws)[2].splits.first != 2 || (*frame.draws)[2].splits.count != 1) return false;
    state.mode = 2;
    frame = collect();
    if (!frame.draws || frame.draws->size() != 2 ||
            (*frame.draws)[0].object != &scene.outside[1] || (*frame.draws)[0].splits.count != 3 ||
            (*frame.draws)[1].object != &scene.outside[0] || (*frame.draws)[1].splits.first != 2 ||
            (*frame.draws)[1].splits.count != 3 || frame.mips.refreshedDepths[0] ||
            runtime.selectors[0].quality != 0) return false;
    requirements[0].reset();
    frame = collect();
    if (frame.draws || frame.mips.levels != std::vector<std::uint32_t>{1, 1}) return false;
    requirements[0] = 0;
    if (collect().draws) return false;
    requirements[0] = requirements[1];
    scene.outside[0].ordinaryMipBinding.reset();
    if (collect().draws) return false;
    scene.outside[0].ordinaryMipBinding = NativeWorldPackedMipBinding{};
    if (!collect().draws) return false;
    scene.outside[1].nativeFaceCullDisabled = false;
    if (collect().draws) return false;
    scene.outside[1].nativeFaceCullDisabled = true;
    runtime.registered[0] = false;
    return !collect().draws;
}

bool SingleRecordFrame() {
    using namespace foreverviewer;
    NativeWorldCullScene grid;
    grid.bounds = {{0, 0, 0, 1, 1, 1}};
    grid.levels.resize(1);
    grid.cells.resize(1);
    grid.outsideCell.emplace();
    grid.outsideCell->kind = NativeWorldCullCell::Kind::Objects;
    NativeWorldMipRuntime runtime;
    runtime.mips.cells.resize(1);
    runtime.mips.outside.lowMipThreshold = 100;
    runtime.mips.outside.records = {{0, 0, 0, {{0, 0, 5}}, 0}, {1, 0, 0, {{0, 0, 50}}, 0}};
    runtime.selectors.resize(2);
    runtime.registered = {true, true};
    for (auto &selector : runtime.selectors) {
        selector.children = {0, 1};
        selector.distribution = {0};
        selector.distributionStart = 10;
        selector.inverseDistributionSpan = 100000;
        selector.quality = 99;
        selector.scaledDepth = -17;
    }
    NativeWorldMipRefreshState state;
    state.nearPlane = {{0, 0, -1, 0}};
    auto frame = CollectNativeWorldMipFrame(grid, runtime, {}, 0u, false, state);
    if (frame.levels != std::vector<std::uint32_t>{0u, 1u} ||
            frame.refreshedDepths != std::vector<std::optional<float>>{5, 50}) return false;
    state.mode = 2;
    frame = CollectNativeWorldMipFrame(grid, runtime, {}, 0u, false, state);
    if (frame.levels != std::vector<std::uint32_t>{1u, 1u} ||
            frame.refreshedDepths[0] || frame.refreshedDepths[1] ||
            runtime.selectors[0].quality != 0 || runtime.selectors[0].scaledDepth != 5) return false;
    frame = CollectNativeWorldMipFrame(grid, runtime, {}, 0u, true, state);
    if (frame.levels != std::vector<std::uint32_t>{UINT32_MAX, UINT32_MAX} ||
            frame.refreshedDepths[0] || runtime.selectors[1].scaledDepth != 50) return false;
    state.mode = 0;
    state.nearPlane[3] = -1000;
    frame = CollectNativeWorldMipFrame(grid, runtime, {}, 0u, false, state);
    if (frame.levels != std::vector<std::uint32_t>{1u, 1u} || frame.refreshedDepths[0] ||
            runtime.selectors[0].quality != 0 || runtime.selectors[0].scaledDepth != 5) return false;
    state.mode = 1;
    frame = CollectNativeWorldMipFrame(grid, runtime, {}, 0u, false, state);
    return frame.levels == std::vector<std::uint32_t>{0u, 0u} &&
            frame.refreshedDepths == std::vector<std::optional<float>>{0, 0};
}

bool VisibleCellCollection() {
    using namespace foreverviewer;
    NativeWorldCullScene grid;
    grid.bounds = {{0, 0, 0, 20, 1, 1}};
    grid.levels.resize(2);
    grid.levels[0].rowStride = grid.levels[0].layerStride = 2u;
    grid.levels[0].childShifts = {{1, 0, 0}};
    grid.levels[1].radius = 21;
    grid.levels[1].minimumExtent = 1;
    grid.cells.resize(3);
    for (unsigned i = 0; i < 2u; ++i) {
        auto &cell = grid.cells[i];
        cell.kind = NativeWorldCullCell::Kind::Objects;
        cell.bounds = {{i ? 5.0f : -5.0f, 0, 0, 1, 1, 1}};
        cell.radius = 2;
        cell.minimumExtent = 1;
        cell.visibilityFlags = 1u;
    }
    grid.cells[2].kind = NativeWorldCullCell::Kind::Branch;
    grid.outsideCell = grid.cells[0];
    NativeWorldMipCells mips;
    mips.cells.resize(3);
    mips.outside.lowMipThreshold = 100;
    mips.outside.records = {{0, 71, 9, {{0, 0, 5}}, 0}};
    mips.cells[0].lowMipThreshold = mips.cells[1].lowMipThreshold = 100;
    mips.cells[0].records = {{0, 72, 10, {{0, 0, 20}}, 0}};
    mips.cells[1].records = {{1, 73, 11, {{0, 0, 5}}, 0}};
    std::vector<NativeWorldMipSelectorState> selectors(2);
    for (auto &selector : selectors) {
        selector.children = {10, 11};
        selector.distribution = {0};
        selector.distributionStart = 10;
        selector.inverseDistributionSpan = 100000;
        selector.quality = 1u;
        selector.scaledDepth = -7;
    }
    NativeWorldMipRefreshState state;
    state.nearPlane = {{0, 0, -1, 0}};
    struct Visitor {
        std::vector<NativeWorldMipSelectorState> &selectors;
        std::vector<std::array<std::uint32_t, 6>> events;
        unsigned volumes = 0;
        void RenderHighMip(std::uint32_t cell, std::uint32_t record, std::uint32_t child,
                           std::uint32_t location, std::uint32_t corpus) {
            events.push_back({0u, cell, record, child, location, corpus});
        }
        void RenderCell(std::uint32_t cell, std::uint32_t mask, bool allLow) {
            events.push_back({1u, cell, mask, allLow, selectors[0].quality, 0u});
        }
        void UpdateVolumes(std::uint32_t, std::uint32_t, const NativeWorldCullBox &) { ++volumes; }
        void CopyVolumes(std::uint32_t, std::uint32_t) { ++volumes; }
    } visitor{selectors, {}};
    const std::vector<NativeWorldCullPlane> planes{{{1, 0, 0, 0, 1, 0, 0}}};
    WalkNativeWorldMipScene(grid, mips, planes, 0u, false, state, selectors, visitor);
    const std::vector<std::array<std::uint32_t, 6>> expected{
        {0u, UINT32_MAX, 0u, 10u, 9u, 71u},
        {1u, UINT32_MAX, 0u, 0u, 0u, 0u},
        {1u, 0u, 1u, 1u, 1u, 0u}};
    if (visitor.events != expected || !visitor.volumes || selectors[0].scaledDepth != 20 ||
            selectors[1].quality != 1u || selectors[1].scaledDepth != -7) return false;
    state.mode = 2u;
    visitor.events.clear();
    WalkNativeWorldMipScene(grid, mips, planes, 0u, true, state, selectors, visitor);
    if (visitor.events != std::vector<std::array<std::uint32_t, 6>>{{1u, 0u, 1u, 1u, 1u, 0u}} ||
            selectors[0].scaledDepth != 20) return false;
    visitor.events.clear();
    WalkNativeWorldMipScene(grid, mips, planes, 2u, true, state, selectors, visitor);
    return visitor.events.empty() && selectors[0].scaledDepth == 20 && selectors[1].scaledDepth == -7;
}
} // namespace

int main() {
    using namespace foreverviewer;
    NativeWorldMipSelectorState selector;
    selector.children = {10, 11};
    selector.distribution = {0};
    selector.distributionStart = 10;
    selector.inverseDistributionSpan = 100000;
    selector.quality = 1;
    selector.scaledDepth = -7;
    std::vector<NativeWorldMipSelectorState> selectors{selector};
    NativeWorldMipRefreshState state;
    state.nearPlane = {{0, 0, -1, 0}};
    NativeWorldMipCell cell;
    cell.radius = 1;
    cell.records = {{0, 71, 9, {{0, 0, 5}}, 0}};
    std::vector<std::array<std::uint32_t, 4>> draws;
    auto submit = [&](std::uint32_t index, std::uint32_t child,
                      std::uint32_t location, std::uint32_t corpus) {
        draws.push_back({{index, child, location, corpus}});
    };
    if (!RefreshNativeWorldCellMips(cell, state, selectors, submit) ||
            selectors[0].quality != 1 || selectors[0].scaledDepth != -7 || !draws.empty()) return 1;
    cell.lowMipThreshold = 100;
    cell.center[2] = 200;
    if (!RefreshNativeWorldCellMips(cell, state, selectors, submit) ||
            selectors[0].quality != 1 || selectors[0].scaledDepth != -7) return 2;
    cell.center[2] = 0;
    if (RefreshNativeWorldCellMips(cell, state, selectors, submit) ||
            selectors[0].quality != 0 || selectors[0].scaledDepth != 5 ||
            draws != std::vector<std::array<std::uint32_t, 4>>{{{0, 10, 9, 71}}}) return 3;

    // The second update wins, but the first high result keeps allLow false.
    cell.records.push_back({0, 72, 10, {{0, 0, 50}}, 0});
    draws.clear();
    if (RefreshNativeWorldCellMips(cell, state, selectors, submit) ||
            selectors[0].quality != 1 || selectors[0].scaledDepth != 50 || !draws.empty()) return 4;
    state.mode = 1;
    selectors[0].scaledDepth = -0.0f;
    if (RefreshNativeWorldCellMips(cell, state, selectors, submit) ||
            selectors[0].quality != 0 || selectors[0].scaledDepth != 0 ||
            std::signbit(selectors[0].scaledDepth) || draws.size() != 2 ||
            draws[1] != std::array<std::uint32_t, 4>{{1, 10, 10, 72}}) return 5;
    state.mode = 2;
    selectors[0].scaledDepth = 17;
    draws.clear();
    if (!RefreshNativeWorldCellMips(cell, state, selectors, submit) ||
            selectors[0].quality != 0 || selectors[0].scaledDepth != 17 || !draws.empty()) return 6;
    state.mode = 0;
    state.projectionFactor = 2;
    state.scaleZ = 3;
    cell.records.resize(1);
    if (!RefreshNativeWorldCellMips(cell, state, selectors, submit) ||
            selectors[0].quality != 1 || selectors[0].scaledDepth != 30 || !draws.empty()) return 7;
    cell.records.clear();
    if (!RefreshNativeWorldCellMips(cell, state, selectors, submit)) return 8;
    if (!VisibleCellCollection()) return 9;
    if (!SingleRecordFrame()) return 10;
    if (!CompletePhysicalFrame()) return 11;
    std::cout << "Native MIP cache preservation, shared-selector updates and callbacks passed.\n";
    return 0;
}
