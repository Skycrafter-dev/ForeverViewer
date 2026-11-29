#ifdef NDEBUG
#undef NDEBUG
#endif
#include "app/viewer/vehicle_particle_chain.h"
#include "app/viewer/vehicle_particle_slots.h"
#include "app/viewer/vehicle_particle_line.h"
#include "app/viewer/native_texture_stage.h"
#include <array>
#include <cassert>

int main() {
    using namespace foreverviewer;
    struct Particle { std::uint32_t modelIndex, typeIndex, ringSlot; bool active; };
    const std::vector<Particle> mixed{{1,0,0,true}, {0,1,0,true},
            {0,0,2,false}, {0,0,0,true}, {0,0,2,true}, {0,0,7,true}};
    const NativeVehicleParticleSlotLookup<Particle> lookup(mixed, 0, 0, 4);
    assert(lookup.Find(0) == &mixed[3]);
    assert(lookup.Find(1) == nullptr);
    assert(lookup.Find(2) == &mixed[2]);
    assert(!lookup.Find(2)->active);
    assert(lookup.Find(7) == &mixed[5]);
    assert(lookup.Find(UINT32_MAX) == nullptr);
    std::vector<const Particle *> references{nullptr};
    for (const auto &particle : mixed) references.push_back(&particle);
    const NativeVehicleParticleSlotLookup<Particle> referenceLookup(references, 0, 0, 4);
    for (std::uint32_t slot = 0; slot < 10; ++slot) assert(referenceLookup.Find(slot) == lookup.Find(slot));
    assert(referenceLookup.Find(UINT32_MAX) == nullptr);
    const std::vector<const Particle *> onlyType{&mixed[2],&mixed[3],&mixed[4],&mixed[5]};
    const NativeVehicleParticleSlotLookup<Particle> typeLookup(onlyType, 0, 0, 4);
    for (std::uint32_t slot = 0; slot < 10; ++slot) assert(typeLookup.Find(slot) == lookup.Find(slot));
    assert((NativeVehicleParticleChainTriangles(true) == std::array<std::uint32_t,6>{3,0,1,3,1,2}));
    assert((NativeVehicleParticleChainTriangles(false) == std::array<std::uint32_t,6>{3,1,0,3,2,1}));
    std::array<NativeVehicleParticleChainLink,4> slots;
    auto find = [&](std::uint32_t slot) -> NativeVehicleParticleChainLink * {
        return slot < slots.size() ? &slots[slot] : nullptr;
    };
    auto alive = [](auto) { return true; };
    NativeVehicleParticleChainAppend(0,slots[0],UINT32_MAX,nullptr,true);
    NativeVehicleParticleChainAppend(2,slots[2],0,&slots[0],false);
    NativeVehicleParticleChainAppend(1,slots[1],2,&slots[2],true);
    NativeVehicleParticleChainAppend(3,slots[3],1,&slots[1],false);
    assert((NativeVehicleParticleChainOrder(3,find,alive,4) == std::vector<std::uint32_t>{3,1,2,0}));
    assert(slots[1].broken && slots[3].head && !slots[1].head);
    assert((NativeVehicleParticleChainOrder(3,find,[](auto slot) { return slot != 2; },4) ==
            std::vector<std::uint32_t>{3,1}));
    NativeVehicleParticleChainReplace(2,slots[2],find);
    assert(slots[1].older == UINT32_MAX);
    // Native leaves the detached older section's forward index untouched.
    assert(slots[0].newer == 2);
    assert((NativeVehicleParticleChainOrder(3,find,alive,4) == std::vector<std::uint32_t>{3,1}));
    // Ring reuse by another emitter must not join the detached old tail.
    NativeVehicleParticleChainAppend(2,slots[2],UINT32_MAX,nullptr,true);
    assert((NativeVehicleParticleChainOrder(2,find,alive,4) == std::vector<std::uint32_t>{2}));
    slots = {};
    NativeVehicleParticleChainAppend(0,slots[0],UINT32_MAX,nullptr,true);
    // Expiration stops drawing, but does not clear the emitter's last slot.
    NativeVehicleParticleChainAppend(2,slots[2],0,&slots[0],false);
    assert(slots[2].older == 0 && !slots[0].head);
    assert((NativeVehicleParticleChainOrder(2,find,[](auto slot) { return slot != 0; },4) ==
            std::vector<std::uint32_t>{2}));
    assert(NativeVehicleParticleMarkIsAlive(30000,0,30000));
    assert(!NativeVehicleParticleMarkIsAlive(30001,0,30000));
    for (unsigned op = 0; op < 23; ++op) assert(NativeTextureStageDecode(op));
    assert(!NativeTextureStageDecode(23));
    const auto foam = *NativeTextureStageDecode(0x12);
    assert(foam.color == 3 && foam.alpha == 4 && foam.argument1 == 2 && foam.argument2 == 1);
    const auto stem = *NativeTextureStageDecode(0x815);
    assert(stem.color == 2 && stem.alpha == 4 && stem.argument1 == 0 && stem.argument2 == 1);
    const auto temporary = *NativeTextureStageDecode(0x4012);
    assert(temporary.result == 5);
}
