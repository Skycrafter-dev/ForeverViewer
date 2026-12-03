#pragma once

// What the main pass leaves to the particle pass after it.

namespace foreverviewer {

struct ParticleDeferral {
    // The standard particles and the vehicle marks draw with the particle
    // pass (after the transparent lists) rather than among them.
    bool standardParticles = false;
    bool vehicleMarks = false;
};

}  // namespace foreverviewer
