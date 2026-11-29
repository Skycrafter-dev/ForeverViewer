#include "app/viewer/vehicle_particle_ring.h"

#include <array>
#include <cstdint>
#include <iostream>

int main() {
    std::uint32_t nextSlot = 0u;
    std::array<std::uint32_t, 8u> slots{};
    for (std::uint32_t &slot : slots) {
        slot = foreverviewer::NativeVehicleParticleRingSlot(nextSlot, 3u);
    }
    if (slots != std::array<std::uint32_t, 8u>{0u, 1u, 2u, 0u,
                                                1u, 2u, 0u, 1u} ||
        nextSlot != 2u) {
        std::cerr << "native particle ring did not wrap at group capacity\n";
        return 1;
    }

    nextSlot = 19u;
    if (foreverviewer::NativeVehicleParticleRingSlot(nextSlot, 3u) != 0u ||
        nextSlot != 1u) {
        std::cerr << "native particle ring did not normalize reset state\n";
        return 1;
    }
    if (foreverviewer::NativeVehicleParticleRingSlot(nextSlot, 0u) != 0u ||
        nextSlot != 1u) {
        std::cerr << "zero-capacity particle group changed its cursor\n";
        return 1;
    }
    return 0;
}
