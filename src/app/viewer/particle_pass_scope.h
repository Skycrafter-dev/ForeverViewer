#pragma once

#include "app/vk/gpu.h"

namespace foreverviewer {

// Particle passes change blending, depth, culling, bias, program and
// vertices; the state before them comes back afterwards.
class ParticlePassScope {
public:
    explicit ParticlePassScope(vk::DrawState &state) : state_(state), saved_(state.Save()) {}
    ~ParticlePassScope() { state_.Restore(saved_); }
    ParticlePassScope(const ParticlePassScope &) = delete;
    ParticlePassScope &operator=(const ParticlePassScope &) = delete;

private:
    vk::DrawState &state_;
    vk::DrawState::Saved saved_;
};

}  // namespace foreverviewer
