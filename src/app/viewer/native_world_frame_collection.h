#pragma once

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "native_world_mip_collection.h"
#include "native_world_object_culling.h"

namespace foreverviewer {

struct NativeWorldProviderDraw {
    const NativeWorldPlaneCullObject *object = nullptr;
    NativeWorldSplitRange splits;
    std::uint32_t clipPlanes = 0u;
};

// Resolve only archive/packed visuals whose absent cones and parent binding
// are known. Missing prepared requirements are not a native null shader.
inline std::optional<NativeWorldCullObject> ResolveNativeWorldCullObject(
        const NativeWorldPlaneCullObject &provider, const NativeWorldMipRuntime &runtime,
        const std::vector<std::optional<std::uint32_t>> &sourceRequirements) {
    if (!provider.nativeFaceCullDisabled || provider.sourceInstanceIndices.empty()) return std::nullopt;
    NativeWorldCullObject object;
    object.bounds = provider.bounds;
    object.radius = provider.radius;
    for (const auto source : provider.sourceInstanceIndices) {
        if (source >= sourceRequirements.size() || !sourceRequirements[source] ||
                (object.shaderRequirements && object.shaderRequirements != sourceRequirements[source]))
            return std::nullopt;
        object.shaderRequirements = sourceRequirements[source];
    }
    const auto resolveMip = [&](const NativeWorldPackedMipBinding &binding)
            -> std::optional<NativeWorldObjectMip> {
        if (binding.selectorIndex >= runtime.selectors.size() ||
                binding.selectorIndex >= runtime.registered.size() || !runtime.registered[binding.selectorIndex])
            return std::nullopt;
        const auto &selector = runtime.selectors[binding.selectorIndex];
        if (selector.children.empty() || binding.lastLevel != selector.children.size() - 1u)
            return std::nullopt;
        return NativeWorldObjectMip{selector.quality, binding.lastLevel};
    };
    if (provider.packedSubmission) {
        object.packed = true;
        const auto &submission = *provider.packedSubmission;
        if (submission.splitMips.size() != provider.sourceInstanceIndices.size() ||
                submission.splitMips.size() > UINT16_MAX ||
                submission.nonMipSplitCount > submission.splitMips.size()) return std::nullopt;
        object.nonMipSplitCount = submission.nonMipSplitCount;
        for (std::size_t i = 0u; i < submission.splitMips.size(); ++i) {
            const auto &binding = submission.splitMips[i];
            if (i < submission.nonMipSplitCount) {
                if (binding.selectorIndex != UINT32_MAX) return std::nullopt;
                object.splitMips.push_back({});
            } else {
                const auto mip = resolveMip(binding);
                if (!mip) return std::nullopt;
                object.splitMips.push_back(*mip);
            }
        }
    } else {
        if (!provider.ordinarySplits || !provider.ordinaryMipBinding) return std::nullopt;
        object.firstSplit = provider.ordinarySplits->first;
        object.splitCount = provider.ordinarySplits->count;
        if (provider.ordinaryMipBinding->selectorIndex != UINT32_MAX) {
            object.ordinaryMip = resolveMip(*provider.ordinaryMipBinding);
            if (!object.ordinaryMip) return std::nullopt;
        }
    }
    return object;
}

// What CollectNativeWorldBaseFrame derives from a scene and its runtime
// alone, made as cells are first visited: each cell's resolved providers
// (their mips' qualities set again each visit) and its high-detail trees
// by selector. The outside lists come after the cells.
struct NativeWorldBaseFrameCache {
    struct Cell {
        bool made = false;
        bool valid = false;
        std::vector<NativeWorldCullObject> objects;
        // Each resolved mip: object, split (UINT32_MAX for the ordinary
        // mip) and selector; by object, from mipFirst[object] on.
        std::vector<std::array<std::uint32_t, 3>> mips;
        std::vector<std::uint32_t> mipFirst;
    };
    std::vector<Cell> cells;
    // Per cell, (selector, tree) in tree order within each selector.
    std::vector<std::vector<std::pair<std::uint32_t, std::uint32_t>>> trees;
    // Whether every selector a cell refreshes is refreshed by no other
    // cell and read by no other cell (through its providers' mips or its
    // trees): the cells are then independent of their visiting order.
    bool cellsIndependent = false;
    // A frame's visited cells (index, plane mask), their draws and
    // whether each was valid; seen stamps cells already visited.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> visited;
    std::vector<std::vector<NativeWorldProviderDraw>> visitedDraws;
    std::vector<std::uint8_t> visitedValid;
    std::vector<std::uint32_t> seen;
    std::uint32_t seenStamp = 0u;
    // The serial walk's own cache, under FOREVERVIEWER_WORLD_WALK_CHECK.
    std::unique_ptr<NativeWorldBaseFrameCache> serialCheck;
};

struct NativeWorldBaseFrame {
    NativeWorldMipFrame mips;
    // One unsupported visited provider invalidates the complete ordered list.
    std::optional<std::vector<NativeWorldProviderDraw>> draws = std::vector<NativeWorldProviderDraw>{};
};

namespace world_base_frame_detail {

inline bool CellsIndependent(const NativeWorldPlaneCullScene &scene, const NativeWorldMipRuntime &runtime) {
    const std::size_t selectorCount = runtime.selectors.size();
    const std::size_t outside = scene.cells.size();
    std::vector<std::uint32_t> owner(selectorCount, UINT32_MAX);
    for (std::size_t slot = 0u; slot <= outside; ++slot) {
        const auto &cell = slot == outside ? runtime.mips.outside : runtime.mips.cells[slot];
        for (const auto &record : cell.records) {
            if (record.selectorIndex >= selectorCount) return false;
            auto &cellOwner = owner[record.selectorIndex];
            if (cellOwner != UINT32_MAX && cellOwner != slot) return false;
            cellOwner = static_cast<std::uint32_t>(slot);
        }
    }
    for (std::size_t slot = 0u; slot <= outside; ++slot) {
        const auto readsOwn = [&](std::uint32_t selector) {
            return selector >= selectorCount || owner[selector] == UINT32_MAX || owner[selector] == slot;
        };
        for (const auto &provider : slot == outside ? scene.outside : scene.cells[slot]) {
            if (provider.packedSubmission) {
                for (const auto &binding : provider.packedSubmission->splitMips)
                    if (!readsOwn(binding.selectorIndex)) return false;
            }
            if (provider.ordinaryMipBinding && !readsOwn(provider.ordinaryMipBinding->selectorIndex)) return false;
        }
        for (const auto &tree : slot == outside ? scene.highMipOutside : scene.highMipCells[slot])
            if (!readsOwn(tree.selectorIndex)) return false;
    }
    return true;
}

// One visited cell's draws and mips (RenderHighMip and RenderCell of the
// mip walk's visitor contract), into draws.
struct CellVisitor {
    const NativeWorldPlaneCullScene &scene;
    const NativeWorldMipRuntime &runtime;
    const NativeWorldMipRefreshState &mipState;
    const std::vector<std::optional<std::uint32_t>> &requirements;
    NativeWorldBaseFrameCache &cache;
    NativeWorldObjectCullState objectState;
    NativeWorldMipFrame &mips;
    std::optional<std::vector<NativeWorldProviderDraw>> &draws;
    void RenderHighMip(std::uint32_t index, std::uint32_t record, std::uint32_t,
                       std::uint32_t, std::uint32_t) {
        if (!draws) return;
        const auto &cell = index == UINT32_MAX ? runtime.mips.outside : runtime.mips.cells[index];
        const auto selectorIndex = cell.records[record].selectorIndex;
        const auto &trees = index == UINT32_MAX ? scene.highMipOutside : scene.highMipCells[index];
        const auto &pairs = cache.trees[index == UINT32_MAX ? scene.highMipCells.size() : index];
        const auto first = std::lower_bound(pairs.begin(), pairs.end(),
                                            std::pair<std::uint32_t, std::uint32_t>{selectorIndex, 0u});
        for (auto at = first; at != pairs.end() && at->first == selectorIndex; ++at) {
            const auto &tree = trees[at->second];
            if (tree.level != runtime.selectors[selectorIndex].quality) continue;
            if (!tree.object.ordinarySplits) { draws.reset(); return; }
            draws->push_back({&tree.object, *tree.object.ordinarySplits, 0u});
        }
    }
    void RenderCell(std::uint32_t index, std::uint32_t mask, bool allLow) {
        RecordNativeWorldMipCellFrame(runtime, mipState, index, allLow, mips);
        if (!draws) return;
        const auto &providers = index == UINT32_MAX ? scene.outside : scene.cells[index];
        auto &resolved = cache.cells[index == UINT32_MAX ? scene.cells.size() : index];
        if (!resolved.made) {
            resolved.made = true;
            resolved.valid = true;
            resolved.objects.reserve(providers.size());
            for (const auto &provider : providers) {
                const auto object = ResolveNativeWorldCullObject(provider, runtime, requirements);
                if (!object) {
                    resolved.valid = false;
                    resolved.objects.clear();
                    resolved.mips.clear();
                    resolved.mipFirst.clear();
                    break;
                }
                const auto objectIndex = static_cast<std::uint32_t>(resolved.objects.size());
                resolved.mipFirst.push_back(static_cast<std::uint32_t>(resolved.mips.size()));
                if (object->packed) {
                    const auto &splits = provider.packedSubmission->splitMips;
                    for (std::size_t split = object->nonMipSplitCount; split < splits.size(); ++split) {
                        resolved.mips.push_back({objectIndex, static_cast<std::uint32_t>(split),
                                                 splits[split].selectorIndex});
                    }
                } else if (object->ordinaryMip) {
                    resolved.mips.push_back({objectIndex, UINT32_MAX,
                                             provider.ordinaryMipBinding->selectorIndex});
                }
                resolved.objects.push_back(*object);
            }
            if (resolved.valid) resolved.mipFirst.push_back(static_cast<std::uint32_t>(resolved.mips.size()));
        }
        if (!resolved.valid) { draws.reset(); return; }
        objectState.insidePlanes = mask;
        objectState.allMipLow = allLow;
        // ResolveNativeWorldCullObject's mips take their selectors' current
        // quality once their object is found visible (only the draws read
        // them).
        ForEachNativeWorldCellDraw(resolved.objects, objectState, [](auto) { return true; },
                [&](std::uint32_t objectIndex) {
            auto &object = resolved.objects[objectIndex];
            for (std::uint32_t at = resolved.mipFirst[objectIndex]; at < resolved.mipFirst[objectIndex + 1u]; ++at) {
                const auto &mip = resolved.mips[at];
                (mip[1] == UINT32_MAX ? *object.ordinaryMip : object.splitMips[mip[1]]).quality =
                        runtime.selectors[mip[2]].quality;
            }
        }, [&](const NativeWorldCellDraw &draw) {
            draws->push_back({&providers[draw.objectIndex], {draw.firstSplit, draw.splitCount}, draw.clipPlanes});
        });
    }
    void UpdateVolumes(std::uint32_t, std::uint32_t, const NativeWorldCullBox &) {}
    void CopyVolumes(std::uint32_t, std::uint32_t) {}
};

// FOREVERVIEWER_WORLD_WALK_CHECK: each parallel collection is followed by
// the serial walk, and any difference aborts.
inline bool WalkCheck() {
    static const bool on = [] {
        const char *value = std::getenv("FOREVERVIEWER_WORLD_WALK_CHECK");
        return value != nullptr && *value != '\0' && std::strcmp(value, "0") != 0;
    }();
    return on;
}

inline bool SameFrame(const NativeWorldBaseFrame &a, const NativeWorldBaseFrame &b) {
    if (a.mips.levels != b.mips.levels || a.mips.refreshedDepths.size() != b.mips.refreshedDepths.size() ||
        a.draws.has_value() != b.draws.has_value()) return false;
    for (std::size_t i = 0u; i < a.mips.refreshedDepths.size(); ++i) {
        const auto &x = a.mips.refreshedDepths[i], &y = b.mips.refreshedDepths[i];
        if (x.has_value() != y.has_value() || (x && std::memcmp(&*x, &*y, sizeof(float)) != 0)) return false;
    }
    if (!a.draws) return true;
    if (a.draws->size() != b.draws->size()) return false;
    for (std::size_t i = 0u; i < a.draws->size(); ++i) {
        const auto &x = (*a.draws)[i], &y = (*b.draws)[i];
        if (x.object != y.object || x.splits.first != y.splits.first || x.splits.count != y.splits.count ||
            x.clipPlanes != y.clipPlanes) return false;
    }
    return true;
}

} // namespace world_base_frame_detail

// Main-view base-frustum collection, with no wrapper, water or occlusion
// volumes. It does not stand in for those pass-specific native producers.
// High-detail callbacks retain their separate RenderTree box/visibility gate
// in the caller; they never pass through physical-object culling here.
// parallelFor(count, job) runs job(0..count-1) in any order or at once; it
// is used when the cache proves the cells independent.
template <typename ParallelFor>
inline NativeWorldBaseFrame CollectNativeWorldBaseFrame(const NativeWorldPlaneCullScene &scene,
        NativeWorldMipRuntime &runtime, const std::vector<NativeWorldCullPlane> &planes,
        std::uint16_t visibilityFilter, bool skipOutside, const NativeWorldMipRefreshState &state,
        const std::vector<std::optional<std::uint32_t>> &sourceRequirements,
        NativeWorldBaseFrameCache &cache, ParallelFor &&parallelFor) {
    using world_base_frame_detail::CellVisitor;
    NativeWorldBaseFrame frame;
    frame.mips.levels.resize(runtime.selectors.size(), UINT32_MAX);
    frame.mips.refreshedDepths.resize(runtime.selectors.size());
    assert(scene.cells.size() == scene.grid.cells.size() && scene.highMipCells.size() == scene.cells.size());
    if (cache.cells.size() != scene.cells.size() + 1u || cache.trees.size() != scene.highMipCells.size() + 1u) {
        cache.cells.assign(scene.cells.size() + 1u, {});
        cache.trees.assign(scene.highMipCells.size() + 1u, {});
        for (std::size_t index = 0u; index < cache.trees.size(); ++index) {
            const auto &trees = index == scene.highMipCells.size() ? scene.highMipOutside : scene.highMipCells[index];
            auto &pairs = cache.trees[index];
            for (std::size_t tree = 0u; tree < trees.size(); ++tree) {
                pairs.emplace_back(trees[tree].selectorIndex, static_cast<std::uint32_t>(tree));
            }
            std::sort(pairs.begin(), pairs.end());
        }
        cache.cellsIndependent = world_base_frame_detail::CellsIndependent(scene, runtime);
        cache.seen.assign(scene.cells.size() + 1u, 0u);
        cache.seenStamp = 0u;
    }
    NativeWorldObjectCullState objectState;
    objectState.planes = planes;
    objectState.basePlaneCount = static_cast<std::uint32_t>(planes.size());
    const auto serial = [&](NativeWorldBaseFrameCache &serialCache, NativeWorldBaseFrame &serialFrame) {
        CellVisitor visitor{scene, runtime, state, sourceRequirements, serialCache, objectState, serialFrame.mips,
                            serialFrame.draws};
        WalkNativeWorldMipScene(scene.grid, runtime.mips, planes, visibilityFilter, skipOutside,
                state, runtime.selectors, visitor);
    };
    // The walk itself reads no mip state: the visited cells, in order, then
    // each cell as WalkNativeWorldMipScene's adapter visits it, its draws
    // joined in visiting order.
    const auto collectParallel = [&]() {
        struct Recorder {
            NativeWorldBaseFrameCache &cache;
            std::size_t outside;
            bool once = true;
            void RenderCell(std::uint32_t index, std::uint32_t mask) {
                auto &seen = cache.seen[index == UINT32_MAX ? outside : index];
                if (seen == cache.seenStamp) once = false;
                seen = cache.seenStamp;
                cache.visited.emplace_back(index, mask);
            }
            void UpdateVolumes(std::uint32_t, std::uint32_t, const NativeWorldCullBox &) {}
            void CopyVolumes(std::uint32_t, std::uint32_t) {}
        } recorder{cache, scene.cells.size()};
        if (++cache.seenStamp == 0u) {
            std::fill(cache.seen.begin(), cache.seen.end(), 0u);
            cache.seenStamp = 1u;
        }
        cache.visited.clear();
        WalkNativeWorldCullScene(scene.grid, planes, visibilityFilter, skipOutside, recorder);
        const std::size_t count = cache.visited.size();
        if (cache.visitedDraws.size() < count) cache.visitedDraws.resize(count);
        cache.visitedValid.assign(count, 1u);
        const auto visit = [&](std::size_t at) {
            const auto [index, mask] = cache.visited[at];
            std::optional<std::vector<NativeWorldProviderDraw>> draws{std::move(cache.visitedDraws[at])};
            draws->clear();
            CellVisitor visitor{scene, runtime, state, sourceRequirements, cache, objectState, frame.mips, draws};
            const auto &cell = index == UINT32_MAX ? runtime.mips.outside : runtime.mips.cells[index];
            const bool allLow = RefreshNativeWorldCellMips(cell, state, runtime.selectors,
                    [&](std::uint32_t record, std::uint32_t child, std::uint32_t location, std::uint32_t corpus) {
                        visitor.RenderHighMip(index, record, child, location, corpus);
                    });
            visitor.RenderCell(index, mask, allLow);
            if (draws) cache.visitedDraws[at] = std::move(*draws);
            else cache.visitedValid[at] = 0u;
        };
        if (recorder.once) {
            parallelFor(count, visit);
        } else {
            for (std::size_t at = 0u; at < count; ++at) visit(at);
        }
        std::size_t total = 0u;
        for (std::size_t at = 0u; at < count; ++at) {
            if (!cache.visitedValid[at]) {
                frame.draws.reset();
                return;
            }
            total += cache.visitedDraws[at].size();
        }
        frame.draws->reserve(total);
        for (std::size_t at = 0u; at < count; ++at)
            frame.draws->insert(frame.draws->end(), cache.visitedDraws[at].begin(), cache.visitedDraws[at].end());
    };
    if (!cache.cellsIndependent) {
        serial(cache, frame);
        return frame;
    }
    collectParallel();
    if (world_base_frame_detail::WalkCheck()) {
        // The refreshes write the selectors as the parallel cells did.
        if (!cache.serialCheck) cache.serialCheck = std::make_unique<NativeWorldBaseFrameCache>();
        auto &check = *cache.serialCheck;
        if (check.cells.size() != cache.cells.size()) {
            check.cells.assign(cache.cells.size(), {});
            check.trees = cache.trees;
        }
        NativeWorldBaseFrame expected;
        expected.mips.levels.resize(runtime.selectors.size(), UINT32_MAX);
        expected.mips.refreshedDepths.resize(runtime.selectors.size());
        serial(check, expected);
        if (!world_base_frame_detail::SameFrame(frame, expected)) {
            std::fprintf(stderr, "world walk check: the parallel base frame differs from the serial walk\n");
            std::fflush(stderr);
            std::abort();
        }
    }
    return frame;
}

inline NativeWorldBaseFrame CollectNativeWorldBaseFrame(const NativeWorldPlaneCullScene &scene,
        NativeWorldMipRuntime &runtime, const std::vector<NativeWorldCullPlane> &planes,
        std::uint16_t visibilityFilter, bool skipOutside, const NativeWorldMipRefreshState &state,
        const std::vector<std::optional<std::uint32_t>> &sourceRequirements,
        NativeWorldBaseFrameCache &cache) {
    return CollectNativeWorldBaseFrame(scene, runtime, planes, visibilityFilter, skipOutside, state,
            sourceRequirements, cache, [](std::size_t count, const auto &job) {
                for (std::size_t at = 0u; at < count; ++at) job(at);
            });
}

} // namespace foreverviewer
