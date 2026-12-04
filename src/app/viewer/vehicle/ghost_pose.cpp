#include "app/viewer/renderer_internals.h"

#include <algorithm>
#include <cstddef>

namespace foreverviewer {

// The ghost car's pose at `raceTimeMs`: the held pose, else its trajectory
// sampled between the two nearest steps (unchanged without a trajectory).
void Renderer::SampleGhostPose(double raceTimeMs, glm::vec3 &samplePosition, glm::quat &sampleRotation) const {
    if (vehicle_.heldGhostPose) {
        samplePosition = vehicle_.heldGhostPose->position;
        sampleRotation = vehicle_.heldGhostPose->rotation;
        return;
    }
    if (ghost_.trajectoryPositions.empty()) return;
    std::size_t firstIndex = ghost_.trajectoryPositions.size() - 1u;
    std::size_t secondIndex = firstIndex;
    float blend = 0.0f;
    if (raceTimeMs >= 0 &&
        ghost_.trajectoryStepMs != 0u) {
        const float sample = static_cast<float>(
                raceTimeMs) /
                static_cast<float>(ghost_.trajectoryStepMs);
        firstIndex = std::min<std::size_t>(
                static_cast<std::size_t>(sample),
                ghost_.trajectoryPositions.size() - 1u);
        secondIndex = std::min(
                firstIndex + 1u,
                ghost_.trajectoryPositions.size() - 1u);
        blend = std::clamp(
                sample - static_cast<float>(firstIndex), 0.0f, 1.0f);
    }
    const auto vectorAt = [&](std::size_t index) {
        const auto &sample = ghost_.trajectoryPositions[index];
        return glm::vec3(sample[0], sample[1], sample[2]);
    };
    const auto rotationAt = [&](std::size_t index) {
        const auto &sample = ghost_.trajectoryRotations[index];
        return glm::quat(sample[0], sample[1], sample[2], sample[3]);
    };
    samplePosition = glm::mix(
            vectorAt(firstIndex), vectorAt(secondIndex), blend);
    if (ghost_.trajectoryRotations.size() ==
        ghost_.trajectoryPositions.size()) {
        sampleRotation = glm::normalize(glm::slerp(
                rotationAt(firstIndex), rotationAt(secondIndex), blend));
    }
}

}  // namespace foreverviewer
