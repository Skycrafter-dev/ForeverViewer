#pragma once

#include <cstdint>
#include <optional>

namespace NativeShaderAlpha {
using Word = std::uint32_t;

constexpr Word Base(Word flags, Word shaderFlags, Word source, Word destination) {
    // CPlugShader::ComputeRequireAlphaBlending, 0086bd20.
    if ((flags & 0x100u) != 0u && (source != 4u || destination != 5u) && (shaderFlags & 0x80000u) == 0u)
        flags &= ~0x6000u;
    return flags;
}

constexpr bool BumpNormal(Word usage) {
    // 00868700 compares the usage argument supplied by its caller.
    return usage == 5u || usage == 6u || usage == 19u || usage == 26u || usage == 24u ||
           usage == 10u || usage == 11u || usage == 20u || usage == 27u || usage == 28u || usage == 25u;
}

constexpr bool NeedsBitmapFlags(Word apply) {
    return (apply & 0x1c00u) == 0u && ((apply >> 5u) & 31u) == 5u && (apply & 0x10000000u) == 0u;
}

inline Word Apply(Word flags, Word shaderFlags, Word apply, std::optional<Word> bitmapFlags) {
    // CPlugShaderApply::ComputeRequireAlphaBlending, 008695d0.
    const Word source = apply & 31u, destination = (apply >> 5u) & 31u;
    if ((apply & 0x1c00u) != 0u) flags |= 0x180u;
    else if (destination != 5u) {
        if (source == 1u && destination == 0u) {
            flags &= ~0x100u;
            flags = (apply & 0x07000000u) == 0x06000000u ? flags & ~0x80u : flags | 0x80u;
        } else flags |= 0x180u;
    } else {
        flags |= 0x180u;
        if (NeedsBitmapFlags(apply) && bitmapFlags) {
            const Word usage = *bitmapFlags & 0xffu;
            if (usage != 7u && !BumpNormal(usage))
                flags = (flags & ~0x100u) | ((*bitmapFlags & 0x200000u) != 0u ? 0u : 0x100u);
        }
    }
    return Base(flags, shaderFlags, source, destination);
}
} // namespace NativeShaderAlpha
