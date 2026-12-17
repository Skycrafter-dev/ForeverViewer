#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>

namespace foreverviewer::crowd {
// Registers are vec4 (16 bytes). Multiplication is only done after fitting
// within the byte budget, and no unsigned subtraction can underflow.
constexpr bool ValueRangeFits(std::uint64_t first, std::uint64_t count, std::uint64_t stride, std::uint64_t bytes) {
    return stride != 0u && first <= bytes / 16u && count <= (bytes / 16u - first) / stride;
}

struct ValueStrides {
    struct Strides {
        std::uint32_t opaque = 8u, glass = 8u;
        constexpr bool Fits(std::uint64_t blocks, std::uint64_t entries, std::uint64_t bytes) const {
            return ValueRangeFits(0u, blocks, opaque, bytes) &&
                   ValueRangeFits(blocks * opaque, entries, glass, bytes);
        }
        // Call only after Fits.
        constexpr std::uint64_t Bytes(std::uint64_t blocks, std::uint64_t entries) const {
            return (blocks * opaque + entries * glass) * 16u;
        }
    };
    Strides active{}, pending{};
    constexpr bool Request(bool transparent, std::uint32_t units) {
        const std::uint32_t current = transparent ? active.glass : active.opaque;
        if (units <= current) return true;
        if (units > std::numeric_limits<std::uint32_t>::max() - 3u) return false;
        std::uint32_t &wanted = transparent ? pending.glass : pending.opaque;
        wanted = std::max(wanted, (units + 3u) & ~3u);
        return false;
    }
    constexpr bool NeedsAllocation() const {
        return pending.opaque != active.opaque || pending.glass != active.glass;
    }
    // The old layout and its buffer are valid until the replacement exists.
    constexpr void CommitAllocation() { active = pending; }
};
}  // namespace foreverviewer::crowd
