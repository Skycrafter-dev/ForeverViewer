#pragma once

#include <cstdint>

namespace foreverviewer {

// CHmsPackLightMapAlloc::GetMipMapLevelCount, TMUF 0x0055b230.
constexpr std::uint32_t NativeLightMapMipLevelCount(std::uint32_t atlasSize) {
    std::uint32_t count = 2u;
    for (; atlasSize >= 4096u; atlasSize >>= 1u) ++count;
    return count;
}

} // namespace foreverviewer
