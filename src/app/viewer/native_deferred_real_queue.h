#pragma once

#include "native_crt_sort.h"
#include "native_render_radix_sort.h"
#include "engine/rendering/native_visual_transform.h"
#include "native_world_object_culling.h"
#include "native_world_frame_collection.h"
#include "native_world_visual_location.h"

namespace foreverviewer {

struct NativeDeferredRealKey {
    float key = 0.0f;
    std::uint32_t recordIndex = 0u;
};

constexpr bool NativeDeferredUsesRealKey(std::uint32_t requirements) {
    return (requirements & 0x40100u) == 0x100u;
}

inline NativeDeferredRealKey MakeNativeDeferredRealKey(std::uint32_t recordIndex,
        const std::array<float, 3> &center, const std::array<float, 12> &modelView) {
    // RenderVisual (009a4870) enqueues one negative distance per provider,
    // not one distance per source of a packed visual.
    return {-NativeDeferredSortDistanceSquared(center, modelView), recordIndex};
}

inline void SortNativeDeferredRealQueue(std::vector<NativeDeferredRealKey> &keys) {
    if (keys.empty()) return;
    native_crt_sort_detail::Sort(keys, 0, static_cast<std::ptrdiff_t>(keys.size()) - 1,
            [](const auto &a, const auto &b) {
                // CompareSortKeyReal (0090a760) never returns zero, even for
                // equal keys, signed zero or unordered comparisons.
                return b.key > a.key ? -1 : 1;
            });
}

struct NativeDeferredRealProvider {
    std::array<float, 3> center{};
    NativeVisualTransform::Pose modelView{};
    std::vector<std::uint32_t> sources;
};

// Consume ranges at their collection position instead of reconstructing
// them later from a frame-global MIP vector.
inline std::optional<std::vector<NativeDeferredRealProvider>> BuildNativeDeferredCollectedProviders(
        const std::vector<NativeWorldProviderDraw> &draws,
        const std::vector<std::uint8_t> &eligible, const NativeVisualTransform::Pose &view) {
    std::vector<NativeDeferredRealProvider> result;
    std::vector<std::uint8_t> selected(eligible.size(), 0u);
    for (const auto &draw : draws) {
        if (!draw.object) return std::nullopt;
        const auto &object = *draw.object;
        auto begin = object.sourceInstanceIndices.begin(), end = object.sourceInstanceIndices.end();
        if (object.packedSubmission) {
            if (static_cast<std::size_t>(draw.splits.first) + draw.splits.count > object.sourceInstanceIndices.size())
                return std::nullopt;
            begin += draw.splits.first;
            end = begin + draw.splits.count;
        }
        bool any = false;
        for (auto i = begin; i != end; ++i) {
            if (*i >= eligible.size()) return std::nullopt;
            any = any || eligible[*i] != 0u;
        }
        if (!any) continue;
        if (!object.visual) return std::nullopt;
        const auto &visual = *object.visual;
        const auto location = BuildNativeWorldVisualLocation(visual, view);
        if (!location) return std::nullopt;
        for (auto i = begin; i != end; ++i) {
            if (!eligible[*i] || selected[*i]) return std::nullopt;
            selected[*i] = 1u;
        }
        result.push_back({visual.center, location->modelView, {begin, end}});
    }
    if (selected != eligible) return std::nullopt;
    return result;
}

// Reconstruct disconnected packed MIP runs only when their exact split-to-
// source bindings are available. Otherwise keep the entire legacy fallback.
inline std::optional<std::vector<NativeDeferredRealProvider>> BuildNativeDeferredWorldProviders(
        const std::vector<const NativeWorldPlaneCullObject *> &objects,
        const std::vector<std::uint8_t> &eligible, const NativeVisualTransform::Pose &view,
        const std::vector<std::uint32_t> *activeMipLevels = nullptr) {
    std::vector<NativeDeferredRealProvider> result;
    std::vector<std::uint8_t> selected(eligible.size(), 0u);
    for (const auto *object : objects) {
        bool any = false;
        for (const auto source : object->sourceInstanceIndices) {
            if (source >= eligible.size()) return std::nullopt;
            any = any || eligible[source] != 0u;
        }
        if (!any) continue;
        if (!object->visual) return std::nullopt;
        std::vector<std::vector<std::uint32_t>> runs;
        if (activeMipLevels && object->packedSubmission) {
            const auto &submission = *object->packedSubmission;
            if (submission.splitMips.size() != object->sourceInstanceIndices.size() ||
                    submission.splitMips.size() > UINT16_MAX ||
                    submission.nonMipSplitCount > submission.splitMips.size()) return std::nullopt;
            std::vector<NativeWorldObjectMip> mips;
            for (std::size_t i = 0; i < submission.splitMips.size(); ++i) {
                const auto &binding = submission.splitMips[i];
                if (i < submission.nonMipSplitCount) {
                    if (binding.selectorIndex != UINT32_MAX) return std::nullopt;
                    mips.push_back({0u, 0u});
                } else {
                    if (binding.selectorIndex >= activeMipLevels->size()) return std::nullopt;
                    mips.push_back({(*activeMipLevels)[binding.selectorIndex], binding.lastLevel});
                }
            }
            for (const auto &range : NativeWorldPackedSplitRanges(
                        submission.nonMipSplitCount, mips, false)) {
                const auto begin = object->sourceInstanceIndices.begin() + range.first;
                runs.emplace_back(begin, begin + range.count);
            }
        } else {
            runs.push_back(object->sourceInstanceIndices);
        }
        const auto &visual = *object->visual;
        const auto location = BuildNativeWorldVisualLocation(visual, view);
        if (!location) return std::nullopt;
        for (auto &sources : runs) {
            for (const auto source : sources) {
                if (!eligible[source] || selected[source]) return std::nullopt;
                selected[source] = 1u;
            }
            result.push_back({visual.center, location->modelView, std::move(sources)});
        }
    }
    if (selected != eligible) return std::nullopt;
    return result;
}

} // namespace foreverviewer
