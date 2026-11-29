#pragma once

#include "engine/core/binary32_math.h"
#include "engine/core/native_float.h"

#include <array>
#include <cstdint>
#include <optional>

namespace NativeBitmapUv {

inline unsigned Source(std::uint32_t generated) {
    // s_GxUvGenerateSrcs (00d52788), indexed by the low address byte.
    constexpr std::array<unsigned, 24> sources{
            0, 1, 1, 1, 1, 1, 2, 2, 3, 3, 2, 3,
            1, 0, 1, 1, 1, 3, 2, 1, 0, 1, 1, 1};
    const auto mode = generated & 0xffu;
    return mode < sources.size() ? sources[mode] : 0u;
}

inline bool IsGeneratedSource(std::uint32_t generated) {
    return Source(generated) != 0u;
}

inline std::int32_t TexCoordIndex(std::uint32_t generated) {
    // SHL 12; SAR 27 in 0086dd80: a signed five-bit index, not an unsigned UV slot.
    const auto index = static_cast<std::int32_t>((generated >> 15u) & 31u);
    return index < 16 ? index : index - 32;
}

inline void SetTexCoordIndex(std::uint32_t &generated, std::uint32_t index) {
    generated = (generated & ~0xf8000u) | ((index << 15u) & 0xf8000u);
}

inline bool SetGenerateUV(std::uint32_t &generated, std::uint32_t mode, bool local) {
    const auto value = mode | (local ? 0x100u : 0u);
    if ((generated & 0x1ffu) == value) return false;
    generated = (generated & ~0x1ffu) | value;
    if (IsGeneratedSource(generated)) generated |= 0xf8000u;
    else if ((generated & 0xf8000u) == 0xf8000u) generated &= ~0xf8000u;
    return true;
}

inline void Apply(std::uint32_t flags54, const std::array<float, 5> &bitmap,
                  std::uint32_t &generated,
                  std::optional<std::array<float, 6>> &xy) {
    // OnBitmapDirty (00897370) and ApplyBitmapTcScale (00897060).
    if ((flags54 & 0x4000u) != 0u) generated |= 0x1000u;
    if ((generated & 0x1000u) == 0u) return;
    if (xy) {
        const float radians = static_cast<float>(NativeFloat::Divide(
                NativeFloat::Multiply(bitmap[4], 3.1415927410125732421875), 180.0));
        const float sine = CIsin(radians), cosine = CIcos(radians);
        *xy = {cosine * bitmap[0], sine * bitmap[0],
               -sine * bitmap[1], cosine * bitmap[1], bitmap[2], bitmap[3]};
    }
    if ((flags54 & 0x8000u) != 0u && IsGeneratedSource(generated)) {
        // SetGenerateUV (00896fd0) replaces the mode byte, clears bit 8,
        // and reserves TEXCOORD31 for generated sources.
        const auto mode = (flags54 >> 16u) & 0xffu;
        SetGenerateUV(generated, mode, false);
    }
}

} // namespace NativeBitmapUv
