#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "app/viewer/native_render_radix_sort.h"
#include "app/viewer/native_crt_sort.h"

namespace foreverviewer {

enum class NativeDeferredPrepassShader : std::uint8_t { Basic, Opaque, OutputAlpha };

// Inputs after RenderVisual has collected the visual and after context shader
// replacement. Collection requirements/pass count must retain their old values.
struct NativeDeferredPrepassRecord {
    std::uint32_t collectionMode = 1u;
    std::uint32_t preparedRequirementFlags = 0u;
    std::uint32_t collectedKeeperFlags = 0u;
    std::uint32_t finalRequirementFlags = 0u;
    std::uint32_t finalShaderFlags = 0u;
    std::array<float, 3> visualCenter{};
    std::array<float, 12> visualToCamera{};
};

// Viewport slots 403, 406, 409, 412, 415, in prepass traversal order.
using NativeDeferredPrepassQueues = std::array<std::vector<std::uint32_t>, 5>;

constexpr std::optional<unsigned> NativeDeferredPrepassQueue(
        std::uint32_t mode, std::uint32_t requirements) {
    if (mode == 1u) {
        if ((requirements & 0x40000u) != 0u) {
            const auto phase = (requirements >> 26u) & 3u;
            if (phase < 2u) return phase * 3u;
            return std::nullopt;
        }
        if ((requirements & 0x100u) != 0u) return std::nullopt;
        return (requirements & 0x80u) != 0u ? 4u : 1u;
    }
    return mode >= 4u ? std::optional<unsigned>(2u) : std::nullopt;
}

inline void AppendNativeDeferredPrepassRecord(NativeDeferredPrepassQueues &queues,
        std::uint32_t index, const NativeDeferredPrepassRecord &record) {
    const auto queue = NativeDeferredPrepassQueue(
            record.collectionMode, record.preparedRequirementFlags);
    if (!queue) return;
    // RenderVisual narrows the index before packing it above bit 14.
    const auto packedIndex = static_cast<std::uint32_t>(static_cast<std::uint16_t>(index)) << 15u;
    if (*queue == 0u || *queue == 3u) {
        const auto field = (record.preparedRequirementFlags >> 19u) & 0x7fu;
        const int priority = static_cast<int>(field) - ((field & 0x40u) != 0u ? 128 : 0);
        queues[*queue].push_back(packedIndex | (static_cast<std::uint32_t>(priority + 63) & 0x7fffu));
    } else {
        const auto keeper = record.collectedKeeperFlags;
        for (unsigned pass = 0; pass < (keeper >> 29u) + 1u; ++pass)
            queues[*queue].push_back(packedIndex | ((keeper >> 15u) & 0xfffu) | (pass << 12u));
    }
}

inline NativeDeferredPrepassQueues BuildNativeDeferredPrepassQueues(
        const std::vector<NativeDeferredPrepassRecord> &records) {
    NativeDeferredPrepassQueues queues;
    for (std::size_t i = 0; i < records.size(); ++i)
        AppendNativeDeferredPrepassRecord(queues, static_cast<std::uint32_t>(i), records[i]);
    return queues;
}

namespace deferred_prepass_detail {

// CRT qsort (009c1270), specialized to 4-byte keys and CompareDelayedSort
// (00955b10). Equal-priority permutations are observable between prepasses;
// neither std::sort nor stable_sort implements this native contract.
inline void SortPriority(std::vector<std::uint32_t> &keys,
                         std::ptrdiff_t first, std::ptrdiff_t last) {
    native_crt_sort_detail::Sort(keys, first, last,
            [](std::uint32_t a, std::uint32_t b) {
                return static_cast<int>(a & 0x7fffu) - static_cast<int>(b & 0x7fffu);
            });
}

} // namespace deferred_prepass_detail

struct NativeDeferredPrepassDepthState {
    bool lessEqual = true;
    bool write = true;
};

struct NativeDeferredPrepassDraw {
    std::uint32_t recordIndex = 0u;
    NativeDeferredPrepassShader shader = NativeDeferredPrepassShader::Opaque;
    // Basic queues override depth state; general queues override culling.
    std::optional<bool> disableFaceCulling;
    std::optional<NativeDeferredPrepassDepthState> depthState;
};

// 009a1010 calls 0099f170 for 403/412 and 0099f360 for 406/409/415.
// The caller must retain BOTH mutated queues and shared viewport radix state
// between depth and normal stages. Context replacement only rewrites keeper
// bits 0..11 in general queues; those bits do not affect either consumer.
// Visibility, split ranges, shader geometry and sampler binding are upstream
// inputs, not inferred from an opaque/transparent material classification.
inline std::vector<NativeDeferredPrepassDraw> BuildNativeDeferredPrepassDraws(
        const std::vector<NativeDeferredPrepassRecord> &records,
        NativeDeferredPrepassQueues &queues, NativeRenderRadixSort &sort) {
    std::vector<NativeDeferredPrepassDraw> draws;
    std::vector<float> distances;
    for (unsigned q = 0; q < queues.size(); ++q) {
        auto &queue = queues[q];
        const bool basic = q == 0u || q == 3u;
        if (basic) {
            if (!queue.empty()) deferred_prepass_detail::SortPriority(
                    queue, 0, static_cast<std::ptrdiff_t>(queue.size()) - 1);
        } else {
            distances.clear();
            for (const auto key : queue) {
                const auto &record = records.at(key >> 15u);
                distances.push_back(NativeDeferredSortDistanceSquared(
                        record.visualCenter, record.visualToCamera));
            }
            sort.SortFloat(distances.data(), static_cast<std::uint32_t>(distances.size()));
        }
        for (std::size_t i = 0; i < queue.size(); ++i) {
            const auto index = queue[basic ? i : sort.Indices()[i]] >> 15u;
            const auto &record = records.at(index);
            if (basic) {
                draws.push_back({index, NativeDeferredPrepassShader::Basic, std::nullopt,
                        NativeDeferredPrepassDepthState{
                                (record.finalRequirementFlags & 0x10000000u) != 0u,
                                (record.finalRequirementFlags & 0x20000000u) != 0u}});
            } else if ((record.finalShaderFlags & 0x200000u) == 0u) {
                // Exclusion happens after sorting, preserving permutation
                // history even for records that emit no draw.
                draws.push_back({index, q == 4u ? NativeDeferredPrepassShader::OutputAlpha
                                              : NativeDeferredPrepassShader::Opaque,
                                 (record.finalRequirementFlags & 0x400u) != 0u, std::nullopt});
            }
        }
    }
    return draws;
}

} // namespace foreverviewer
