#pragma once

#include <cstdint>

namespace foreverviewer {

struct NativeVisualSplitRange {
    std::uint16_t first = 0u;
    std::uint16_t count = 0u;
};

struct NativeVisualDrawRange {
    std::uint32_t indexStart = 0u;
    std::uint32_t indexCount = 0u;
    std::uint32_t vertexMin = 0u;
    std::uint32_t vertexCount = 0u;
};

// CDx9VisualKeeper::PrepareVisualGeometry (009780d0), prepared-visual path.
// Split entries provide indexStart and vertexStart. Visibility selection and
// table validity are caller responsibilities; a nonempty table requires
// selected.first < splitCount. Complete contains the unsliced counts and
// index-buffer base, not the previous draw's already sliced range.
template <typename Split>
constexpr NativeVisualDrawRange NativePreparedVisualDrawRange(
        const Split *splits, std::uint16_t splitCount,
        NativeVisualSplitRange selected, NativeVisualDrawRange complete) {
    if (splitCount == 0u) return complete;
    const std::uint32_t indexStart = selected.first == 0u
            ? 0u : splits[selected.first].indexStart;
    const std::uint32_t vertexStart = selected.first == 0u
            ? 0u : splits[selected.first].vertexStart;
    const std::uint32_t end = std::uint32_t{selected.first} + selected.count;
    const std::uint32_t indexEnd = end < splitCount
            ? splits[end].indexStart : complete.indexCount;
    const std::uint32_t vertexEnd = end < splitCount
            ? splits[end].vertexStart : complete.vertexCount;
    return {complete.indexStart + indexStart, indexEnd - indexStart,
            vertexStart, vertexEnd - vertexStart};
}

} // namespace foreverviewer
