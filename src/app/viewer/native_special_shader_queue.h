#pragma once

#include "app/viewer/native_crt_sort.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace foreverviewer {

enum class NativeSpecialShaderPhase : std::uint8_t {
    BeforeOpaque403,
    BeforeOutputAlpha412,
    BeforeDistance421,
    AfterDistance427,
};

constexpr std::optional<NativeSpecialShaderPhase>
NativeSpecialShaderDelayedPhase(std::uint32_t requirements) {
    if ((requirements & 0x40000u) == 0u) return std::nullopt;
    return static_cast<NativeSpecialShaderPhase>((requirements >> 26u) & 3u);
}

// RenderVisual (009a4c48): truncate the record index to 16 bits; sign-extend
// the seven-bit priority at bits 19..25 before adding 63. Priority -64 wraps.
constexpr std::uint32_t NativeSpecialShaderSortKey(
        std::uint32_t requirements, std::uint32_t recordIndex) {
    const auto field = static_cast<std::int32_t>((requirements >> 19u) & 127u);
    const auto priority = field < 64 ? field : field - 128;
    return ((recordIndex & 65535u) << 15u) |
            (static_cast<std::uint32_t>(priority + 63) & 32767u);
}

struct NativeSpecialShaderQueueEntry {
    std::uint32_t key = 0u;
    std::size_t instanceIndex = 0u;
};

inline void SortNativeSpecialShaderQueue(
        std::vector<NativeSpecialShaderQueueEntry> &entries) {
    // CompareDelayedSort (00955b10) ignores the record index. Preserve the
    // native CRT's permutations of equal priorities, not a stable sort.
    native_crt_sort_detail::Sort(entries, 0,
            static_cast<std::ptrdiff_t>(entries.size()) - 1,
            [](const auto &left, const auto &right) {
                return static_cast<int>(left.key & 32767u) -
                        static_cast<int>(right.key & 32767u);
            });
}

template <typename Admitted>
std::vector<NativeSpecialShaderQueueEntry> NativeSpecialShaderQueueForView(
        const std::vector<NativeSpecialShaderQueueEntry> &candidates,
        Admitted admitted) {
    auto result = candidates;
    result.erase(std::remove_if(result.begin(), result.end(),
            [&](const auto &entry) { return !admitted(entry.instanceIndex); }), result.end());
    SortNativeSpecialShaderQueue(result);
    return result;
}

} // namespace foreverviewer
