#ifdef NDEBUG
#undef NDEBUG
#endif
#include "app/viewer/vehicle_particle_birth.h"
#include "app/viewer/vehicle_particle_sort.h"
#include <cassert>
#include <cmath>

int main() {
    using namespace foreverviewer;
    const std::array<float, 6> values{2, 3, 4, 5, 6, 7};
    const std::array<float, 3> zone{2, 3, 4};
    unsigned calls = 0;
    auto random = [&] { ++calls; return 0.75f; };
    assert((NativeVehicleParticleBirthPosition(0, values, zone, random) ==
            std::array<float, 3>{2, 3, 4}));
    assert(calls == 0);
    assert((NativeVehicleParticleBirthPosition(1, values, zone, random) ==
            std::array<float, 3>{5, 9, 14}));
    assert(calls == 3);
    assert((NativeVehicleParticleBirthPosition(2, values, zone, random) ==
            std::array<float, 3>{20, 54, 112}));
    const float samples[]{1, 1, 1, 0.5f, 0.75f, 0.625f};
    unsigned i = 0;
    auto sphere = NativeVehicleParticleBirthPosition(3, values, zone, [&] { return samples[i++]; });
    assert(i == 6 && sphere[0] == 2.5f && sphere[1] == 9 && sphere[2] == 0);
    auto circle = NativeVehicleParticleBirthPosition(4, values, zone, [] { return 0.25f; });
    assert(std::abs(circle[0]) < 0.00001f && circle[1] == 18 && circle[2] == 0);
    assert((NativeVehicleParticleZoneSize(values, zone, 0.5f) == std::array<float, 2>{5, 9}));
    const std::vector<float> keys{-2, -100, 5, -2, 0, -0.25f};
    assert((NativeVehicleParticleSpriteOrder(keys, false) == std::vector<std::size_t>{0,1,2,3,4,5}));
    assert((NativeVehicleParticleSpriteOrder(keys, true) == std::vector<std::size_t>{1,3,0,5,4,2}));
    std::vector<std::size_t> retained;
    assert((NativeVehicleParticleSpriteOrder(keys, true, &retained) ==
            std::vector<std::size_t>{1,3,0,5,4,2}));
    // Native's temporal-coherence early out keeps a preceding equal-key order.
    const auto preceding = retained;
    assert(NativeVehicleParticleSpriteOrder(std::vector<float>(6,-1),true,&retained) == preceding);
    assert((NativeVehicleParticleSpriteOrder({-2,-1},true,&retained) ==
            std::vector<std::size_t>{0,1}));
}
