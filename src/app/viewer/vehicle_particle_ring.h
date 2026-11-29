#pragma once

#include <cstdint>

namespace foreverviewer {

inline std::uint32_t NativeVehicleParticleRingSlot(
        std::uint32_t &nextSlot, std::uint32_t slotCount) {
    if (slotCount == 0u) return 0u;
    const std::uint32_t slot = nextSlot < slotCount ? nextSlot : 0u;
    nextSlot = slot + 1u;
    if (nextSlot >= slotCount) nextSlot = 0u;
    return slot;
}

}  // namespace foreverviewer
