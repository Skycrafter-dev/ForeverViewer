#pragma once

#include <array>

#include "engine/core/engine_types.h"

// ApplyFidParameters (00870170), SetFillValueEnable (0086bdf0), and
// SetSortCustom (0086cfc0). These are loaded-state words, not archive overrides.
inline std::array<u32, 2u> ApplyNativeShaderFillValueParameter(
        u32 requirements, u32 flags, u32 value) {
    const bool enabled = value != 0u;
    if (enabled != ((flags & 0x20000u) != 0u)) requirements |= 0x30000u;
    flags = (flags & ~0x20000u) | (enabled ? 0x20000u : 0u);
    if (enabled) {
        requirements = (requirements & 0xf3fbffffu) | (2u << 26u) | (1u << 18u);
        requirements = (requirements & 0xec07ffffu) | (1u << 28u);
        requirements = (requirements & ~0x20000000u) |
                ((requirements & 0x100u) == 0u ? 0x20000000u : 0u);
    }
    return {requirements, flags};
}
