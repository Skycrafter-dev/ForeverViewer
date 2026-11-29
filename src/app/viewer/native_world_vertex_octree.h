#ifndef FOREVERVIEWER_NATIVE_WORLD_VERTEX_OCTREE_H
#define FOREVERVIEWER_NATIVE_WORLD_VERTEX_OCTREE_H

#include "native_world_light_gather.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <numeric>
#include <vector>

namespace foreverviewer {

struct NativeWorldVertexOctreeQuery {
    bool allIncluded = false;
    std::vector<std::uint32_t> indices;
};

class NativeWorldVertexOctree {
public:
    void Build(const std::vector<std::array<float, 3u>> &positions) {
        bytes_.clear();
        wideIndices_ = positions.size() >= 0x8000u;
        if (positions.empty()) return;
        std::vector<std::uint32_t> indices(positions.size());
        std::iota(indices.begin(), indices.end(), 0u);
        AppendBranch(positions, indices, 0u);
    }

    NativeWorldVertexOctreeQuery Query(const std::array<float, 6u> &bounds) const {
        NativeWorldVertexOctreeQuery result;
        std::size_t offset = 0u, includedEnd = 0u;
        while (offset < bytes_.size()) {
            if ((bytes_[offset] & 1u) == 0u) {
                result.indices.push_back(ReadWord(offset, wideIndices_ ? 4u : 2u) >> 1u);
                offset += wideIndices_ ? 4u : 2u;
                continue;
            }
            const std::uint32_t span = ReadWord(offset, 4u) >> 1u;
            if (offset >= includedEnd) {
                const auto cell = ReadBounds(offset);
                if (!NativeWorldLightBoundsIntersect(cell, bounds)) {
                    offset += span;
                    continue;
                }
                if (IsIncluded(cell, bounds)) {
                    if (offset == 0u) {
                        result.allIncluded = true;
                        return result;
                    }
                    includedEnd = offset + span;
                }
            }
            offset += 28u;
        }
        return result;
    }

    bool UsesWideIndices() const { return wideIndices_; }
    const std::vector<std::uint8_t> &EncodedBytes() const { return bytes_; }

private:
    using Bounds = std::array<float, 6u>;

    static bool IsIncluded(const Bounds &inner, const Bounds &outer) {
        // GmBoxAligned::IsIncluded (0x8e5940) compares reconstructed endpoints.
        for (const std::size_t axis : {2u, 0u, 1u}) {
            const float maximum = inner[axis + 3u] + inner[axis];
            const float minimum = inner[axis] - inner[axis + 3u];
            const float outerMaximum = outer[axis + 3u] + outer[axis];
            const float outerMinimum = outer[axis] - outer[axis + 3u];
            if (!(outerMaximum >= maximum) || !(outerMinimum <= minimum)) return false;
        }
        return true;
    }

    std::uint32_t ReadWord(std::size_t offset, std::size_t size) const {
        std::uint32_t value = 0u;
        for (std::size_t byte = 0u; byte < size; ++byte)
            value |= static_cast<std::uint32_t>(bytes_[offset + byte]) << (byte * 8u);
        return value;
    }

    void WriteWord(std::size_t offset, std::uint32_t value, std::size_t size) {
        for (std::size_t byte = 0u; byte < size; ++byte)
            bytes_[offset + byte] = static_cast<std::uint8_t>(value >> (byte * 8u));
    }

    Bounds ReadBounds(std::size_t offset) const {
        Bounds result;
        for (std::size_t component = 0u; component < result.size(); ++component) {
            const auto word = ReadWord(offset + 4u + component * 4u, 4u);
            std::memcpy(&result[component], &word, 4u);
        }
        return result;
    }

    void AppendLeaf(std::uint32_t index) {
        const std::size_t offset = bytes_.size(), size = wideIndices_ ? 4u : 2u;
        bytes_.resize(offset + size);
        WriteWord(offset, index << 1u, size);
    }

    void AppendBranch(const std::vector<std::array<float, 3u>> &positions,
                      const std::vector<std::uint32_t> &indices,
                      std::uint32_t depth) {
        const auto &first = positions[indices.front()];
        Bounds bounds{{first[0], first[1], first[2], 0.0f, 0.0f, 0.0f}};
        for (std::size_t index = 1u; index < indices.size(); ++index) {
            const auto &position = positions[indices[index]];
            NativeUnionWorldLightBounds(&bounds,
                    {{position[0], position[1], position[2], 0.0f, 0.0f, 0.0f}});
        }
        const std::size_t offset = bytes_.size();
        bytes_.resize(offset + 28u);
        for (std::size_t component = 0u; component < bounds.size(); ++component) {
            std::uint32_t word;
            std::memcpy(&word, &bounds[component], 4u);
            WriteWord(offset + 4u + component * 4u, word, 4u);
        }
        const float xSquared = bounds[3] * bounds[3];
        const float zSquared = bounds[5] * bounds[5];
        const float xzSquared = xSquared + zSquared;
        const float ySquared = bounds[4] * bounds[4];
        const float squaredExtent = xzSquared + ySquared;
        if (depth >= 6u || indices.size() <= 16u || squaredExtent == 0.0f) {
            for (const auto index : indices) AppendLeaf(index);
        } else {
            std::size_t axis = bounds[3] < bounds[4] ? 1u : 0u;
            if (bounds[axis + 3u] < bounds[5]) axis = 2u;
            std::vector<std::uint32_t> remaining = indices;
            std::vector<std::uint32_t> categories;
            std::size_t below = 0u, above = 0u;
            for (const auto index : indices) {
                const auto category = bounds[axis] < positions[index][axis] ? 2u : 1u;
                categories.push_back(category);
                below += category == 1u;
                above += category == 2u;
            }
            if (below != 0u && above != 0u) {
                // BuildSplit_CreateSub removes by swapping in the last record.
                // A stable partition changes native leaf order and node bounds.
                for (const auto category : {1u, 2u}) {
                    std::vector<std::uint32_t> selected;
                    for (std::size_t index = 0u; index < remaining.size();) {
                        if (categories[index] != category) { ++index; continue; }
                        selected.push_back(remaining[index]);
                        remaining[index] = remaining.back();
                        categories[index] = categories.back();
                        remaining.pop_back();
                        categories.pop_back();
                    }
                    if (selected.size() == 1u) AppendLeaf(selected.front());
                    else if (!selected.empty()) AppendBranch(positions, selected, depth + 1u);
                }
            } else {
                for (const auto index : indices) AppendLeaf(index);
            }
        }
        WriteWord(offset, (static_cast<std::uint32_t>(bytes_.size() - offset) << 1u) | 1u, 4u);
    }

    bool wideIndices_ = false;
    std::vector<std::uint8_t> bytes_;
};

} // namespace foreverviewer

#endif
