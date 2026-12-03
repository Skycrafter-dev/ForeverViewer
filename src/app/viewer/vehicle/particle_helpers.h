#pragma once

// Vehicle particle helpers the simulation and the draws share: envelope and
// gradient values over a particle's life, and particle path comparison.

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <glm/glm.hpp>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string_view>

namespace foreverviewer {

inline float ParticleEnvelopeValue(
        const forevervalidator::experimental::PhysicsSandboxVehicleParticleEnvelope &envelope,
        float time) {
    const auto &v = envelope.values;
    const float t = std::clamp(time, 0.0f, 1.0f);
    float value = 0.0f;
    if (t < v[4]) {
        value = v[4] > 0.0f ? glm::mix(v[0], v[1], t / v[4]) : v[1];
    } else if (t < v[5]) {
        const float span = v[5] - v[4];
        value = span > 0.0f
                ? glm::mix(v[1], v[2], (t - v[4]) / span) : v[2];
    } else {
        const float span = 1.0f - v[5];
        value = span > 0.0f
                ? glm::mix(v[2], v[3], (t - v[5]) / span) : v[3];
    }
    if (std::fabs(v[7]) > 0.00001f) {
        const float phase = t * glm::two_pi<float>() * v[6];
        value += (envelope.mode != 0u ? std::cos(phase) : std::sin(phase)) *
                v[7];
    }
    return value;
}

inline glm::vec3 ParticleGradientValue(
        const forevervalidator::experimental::PhysicsSandboxVehicleParticleColorGradient &gradient,
        float time) {
    const auto &v = gradient.values;
    const float t = std::clamp(time, 0.0f, 1.0f);
    const glm::vec3 colors[4]{
            {v[0], v[1], v[2]}, {v[3], v[4], v[5]},
            {v[6], v[7], v[8]}, {v[9], v[10], v[11]}};
    if (t < v[12]) {
        return v[12] > 0.0f
                ? glm::mix(colors[0], colors[1], t / v[12]) : colors[1];
    }
    if (t < v[13]) {
        const float span = v[13] - v[12];
        return span > 0.0f
                ? glm::mix(colors[1], colors[2], (t - v[12]) / span)
                : colors[2];
    }
    const float span = 1.0f - v[13];
    return span > 0.0f
            ? glm::mix(colors[2], colors[3], (t - v[13]) / span)
            : colors[3];
}

inline bool EqualParticlePath(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) return false;
    for (std::size_t index = 0u; index < left.size(); ++index) {
        const unsigned char a = static_cast<unsigned char>(left[index]);
        const unsigned char b = static_cast<unsigned char>(right[index]);
        if (std::tolower(a) != std::tolower(b)) return false;
    }
    return true;
}

}  // namespace foreverviewer
