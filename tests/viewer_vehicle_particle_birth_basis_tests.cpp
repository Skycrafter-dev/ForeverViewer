#include "app/viewer/vehicle_particle_birth_basis.h"
#include "app/viewer/vehicle_particle_random.h"

#include <array>
#include <cmath>
#include <cstring>
#include <iostream>

int main() {
    const float quarterTurn = 1.57079637050628662109375f;
    const auto allAxes = foreverviewer::NativeVehicleParticleBirthRotation(
            quarterTurn, quarterTurn, quarterTurn);
    // Ry(90) * Rx(90) * Rz(90) equals Rx(90), unlike the old order.
    const std::array<float, 9> ordered{{1, 0, 0, 0, 0, -1, 0, 1, 0}};
    for (unsigned row = 0; row < 3; ++row) {
        for (unsigned column = 0; column < 3; ++column) {
            if (std::fabs(allAxes.Element(static_cast<GmAxis>(row), static_cast<GmAxis>(column)) -
                          ordered[row * 3 + column]) > 0.000001f) return 1;
        }
    }
    // PC3 water birth 120, immediately before PartInit. The installed
    // WaterSplash3 archive has angle pairs (0,360), (0,180), (0,0).
    std::uint32_t state = 0xfb0445ecu;
    (void)foreverviewer::NativeVehicleParticleRandomUnit(state); // Lifetime.
    (void)foreverviewer::NativeVehicleParticleRandomUnit(state); // Weight.
    const float x = foreverviewer::NativeVehicleParticleBirthAngle(
            0.0f, 360.0f, foreverviewer::NativeVehicleParticleRandomUnit(state));
    const float y = foreverviewer::NativeVehicleParticleBirthAngle(
            0.0f, 180.0f, foreverviewer::NativeVehicleParticleRandomUnit(state));
    const float z = foreverviewer::NativeVehicleParticleBirthAngle(
            0.0f, 0.0f, foreverviewer::NativeVehicleParticleRandomUnit(state));
    const auto rotation = foreverviewer::NativeVehicleParticleBirthRotation(x, y, z);
    const std::array<std::uint32_t, 9> expected{{
            0x3f2079b3, 0xbf43fb18, 0x3e145539,
            0x00000000, 0xbe3e61b6, 0xbf7b8961,
            0x3f477559, 0x3f1dad70, 0xbdeeaf26}};
    for (unsigned row = 0; row < 3; ++row) {
        for (unsigned column = 0; column < 3; ++column) {
            float native;
            const auto word = expected[row * 3 + column];
            std::memcpy(&native, &word, sizeof native);
            const auto axis = [](unsigned value) { return static_cast<GmAxis>(value); };
            const float actual = rotation.Element(axis(row), axis(column));
            if (std::fabs(actual - native) > 0.000001f) {
                std::cerr << "native birth rotation differs at " << row << ',' << column
                          << ": " << actual << " vs " << native << '\n';
                return 1;
            }
        }
    }
    return 0;
}
