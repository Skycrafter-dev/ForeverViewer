#pragma once

#include <cstdint>
#include <vector>

namespace foreverviewer {

// Chain links name a slot within a model/type ring, not an index in the
// mixed particle vector. Index once before walking, retaining first-match
// semantics and inactive sections (the chain consumer decides liveness).
template <class Particle>
class NativeVehicleParticleSlotLookup {
public:
    NativeVehicleParticleSlotLookup(const std::vector<Particle> &particles,
            std::uint32_t model, std::uint32_t type, std::uint32_t capacity)
        : particles_(&particles), model_(model), type_(type), slots_(capacity, nullptr) {
        for (const auto &particle : particles) Index(particle);
    }

    NativeVehicleParticleSlotLookup(const std::vector<const Particle *> &particles,
            std::uint32_t model, std::uint32_t type, std::uint32_t capacity)
        : references_(&particles), model_(model), type_(type), slots_(capacity, nullptr) {
        for (const auto *particle : particles) if (particle) Index(*particle);
    }

    const Particle *Find(std::uint32_t slot) const {
        if (slot < slots_.size()) return slots_[slot];
        // Preserve the old lookup for an out-of-contract ring index too.
        if (particles_) {
            for (const auto &particle : *particles_)
                if (Matches(particle) && particle.ringSlot == slot) return &particle;
        } else {
            for (const auto *particle : *references_)
                if (particle && Matches(*particle) && particle->ringSlot == slot) return particle;
        }
        return nullptr;
    }

private:
    bool Matches(const Particle &particle) const {
        return particle.modelIndex == model_ && particle.typeIndex == type_;
    }
    void Index(const Particle &particle) {
        if (Matches(particle) && particle.ringSlot < slots_.size() && !slots_[particle.ringSlot])
            slots_[particle.ringSlot] = &particle;
    }
    const std::vector<Particle> *particles_ = nullptr;
    const std::vector<const Particle *> *references_ = nullptr;
    std::uint32_t model_, type_;
    std::vector<const Particle *> slots_;
};

} // namespace foreverviewer
