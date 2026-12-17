#pragma once

// A crowd stage cut into ranges of cars, each submitted apart, so that no
// submission of a crowd's work, however large the crowd, holds much more
// than CrowdSliceMs of GPU time: other work on the GPU (the desktop, other
// programs) takes its turns between them, and no long run of work can
// starve it. Each range's GPU time is measured (timestamps around it, read
// once its frame retires) with the cars the stage took (read back), and the
// cars a range takes follow: CrowdSliceMs over the measured time per car.

#include "app/vk/frame.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <vector>

namespace foreverviewer {

constexpr double CrowdSliceMs = 8.0;
// Ranges in a stage at most (each ends and starts its pass again), the
// fewest cars a range takes, the counts' words a stage keeps (a ring).
constexpr std::uint32_t CrowdSliceCap = 128u, CrowdSliceFewest = 256u, CrowdSliceCounts = 16u;
// The stages whose counts are read back (CrowdSliceCounts words each): the
// shadow cascades' casters (0-7), the passes' blocks, the glass's entries
// (for its blocks, for its draws).
constexpr std::uint32_t CrowdSliceStages = 11u, CrowdSliceBlocks = 8u, CrowdSliceGlass = 9u, CrowdSliceGlassDraws = 10u;

struct CrowdSlicing {
    // Cars a range takes; cars the stage took lately (0: not known yet).
    std::uint32_t cars = 4096u;
    std::uint32_t taken = 0u;
    // A frame's ranges not measured yet: its frame, the cars a range took,
    // the word its count was read back into (or the count itself, where
    // the CPU knows it: total), each range's timestamps.
    struct Pending {
        std::uint64_t frame = 0u;
        std::uint32_t cars = 0u, countWord = 0u, total = 0u;
        std::vector<std::array<std::uint32_t, 2>> queries;
    };
    std::deque<Pending> pending;
    std::uint32_t nextCount = 0u;

    // This frame's ranges for at most `carCount` cars: as many as the cars
    // taken lately need (a quarter more), the last taking the rest; and
    // the cars a range takes (more where the ranges would be too many).
    std::uint32_t Ranges(std::uint32_t carCount, std::uint32_t *rangeCars) const {
        const std::uint64_t expected = taken != 0u ? static_cast<std::uint64_t>(taken) * 5u / 4u + 1u : carCount;
        const std::uint32_t each = static_cast<std::uint32_t>(
                std::max<std::uint64_t>(cars, (expected + CrowdSliceCap - 1u) / CrowdSliceCap));
        *rangeCars = std::max(each, 1u);
        return static_cast<std::uint32_t>(std::clamp<std::uint64_t>((expected + *rangeCars - 1u) / *rangeCars, 1u,
                                                                    CrowdSliceCap));
    }

    // Ranges of a known `total` (rows of pixels...), each a multiple of
    // `align` but the last.
    std::uint32_t Exact(std::uint32_t total, std::uint32_t align, std::uint32_t *each) const {
        std::uint32_t per = std::max(cars, (total + CrowdSliceCap - 1u) / CrowdSliceCap);
        per = std::max((per + align - 1u) / align * align, align);
        *each = per;
        return std::max((total + per - 1u) / per, 1u);
    }

    // The last retired frame's time over all its ranges (ms).
    double lastMs = 0.0;
    // The frames retired since: their ranges' times and counts folded into
    // the cars a range takes (halved at once when too slow, at most doubled
    // when fast). `counts`: the stage's read back counts (CrowdSliceCounts).
    void Measure(const vk::Context &vulkan, std::uint64_t now, double periodNs, const std::uint32_t *counts,
                 std::uint32_t carCount, std::uint32_t fewest = CrowdSliceFewest) {
        while (!pending.empty()) {
            const Pending &oldest = pending.front();
            double ms = 0.0;
            bool complete = !oldest.queries.empty();
            for (const auto &pair : oldest.queries) {
                const auto begin = vulkan.TimestampResult(oldest.frame, pair[0]);
                const auto end = vulkan.TimestampResult(oldest.frame, pair[1]);
                if (!begin || !end) {
                    complete = false;
                    break;
                }
                if (*end > *begin) ms += static_cast<double>(*end - *begin) * periodNs * 1.0e-6;
            }
            if (!complete) {
                // (Not retired yet: later. Too old, or never timed: dropped.)
                if (oldest.frame + 16u > now && !oldest.queries.empty()) break;
                pending.pop_front();
                continue;
            }
            const std::uint32_t took = counts != nullptr ? counts[oldest.countWord] : oldest.total;
            taken = took;
            lastMs = ms;
            if (took != 0u && ms > 0.0) {
                const double wanted = CrowdSliceMs / (ms / static_cast<double>(took));
                const double grown = std::min(wanted, 2.0 * static_cast<double>(cars));
                cars = static_cast<std::uint32_t>(
                        std::clamp(grown, static_cast<double>(fewest), static_cast<double>(std::max(carCount, fewest))));
            }
            pending.pop_front();
        }
    }
};

}  // namespace foreverviewer
