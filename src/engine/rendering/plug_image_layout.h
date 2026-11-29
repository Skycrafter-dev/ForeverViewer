#pragma once

#include "engine/core/engine_types.h"

#include <algorithm>
#include <array>
#include <cstdint>

struct PlugImageLayout {
    u32 width = 0u;
    u32 height = 1u;
    u32 depth = 1u;
    u32 flags = 0x800du;

    u32 Type() const { return flags & 3u; }
    u32 Components() const { return (flags >> 2u) & 7u; }
    u32 Format() const { return (flags >> 5u) & 15u; }
    u32 StoredMipLevels() const { return (flags >> 15u) & 31u; }
    u32 VolumeDepth() const { return Type() == 3u ? depth : 1u; }
    u32 ComponentByteCount() const {
        return Format() < ComponentBytes.size() ? ComponentBytes[Format()] : 0u;
    }
    u32 MipLevels() const {
        if (StoredMipLevels() != 0u) return StoredMipLevels();
        u32 levels = 0u;
        for (u32 size = std::max(width, height); size != 0u; size >>= 1u) ++levels;
        return levels;
    }

    bool ByteCount(bool includeMips, u32 *out) const {
        if (out == nullptr || Format() >= ComponentBytes.size()) return false;
        const bool compressed = BlockBytes[Format()] != 0u;
        const u32 stride = (Type() == 2u ? 6u : 1u) *
                (compressed ? BlockBytes[Format()] : ComponentByteCount() * Components());
        if (stride == 0u) { *out = 0u; return true; }
        u32 levels = includeMips ? StoredMipLevels() : 1u;
        if (levels == 0u) levels = UINT32_MAX;
        std::uint64_t w = width, h = height, d = VolumeDepth(), total = 0u;
        for (;;) {
            // 0084f4e0 counts one terminal block, even for zero dimensions.
            std::uint64_t units = compressed ? ((w + 3u) >> 2u) * ((h + 3u) >> 2u) : w * h;
            const auto limit = (UINT32_MAX - total) / stride;
            if (compressed && w <= 1u && h <= 1u && d <= 1u) units = 1u;
            else {
                if (d != 0u && units > limit / d) return false;
                units *= d;
            }
            if (units > limit) return false;
            total += units * stride;
            if (--levels == 0u || (w <= 1u && h <= 1u && d <= 1u)) break;
            if (w > 1u) w >>= 1u;
            if (h > 1u) h >>= 1u;
            if (d > 1u) d >>= 1u;
        }
        *out = static_cast<u32>(total);
        return true;
    }

    // CPlugFileImg::ComputeByteSize (0084f740), D11A78 / D11AA0.
    static constexpr std::array<u32, 10> ComponentBytes{1, 0, 0, 0, 0, 0, 2, 2, 4, 0};
    static constexpr std::array<u32, 10> BlockBytes{0, 8, 16, 16, 16, 16, 0, 0, 0, 0};
};
