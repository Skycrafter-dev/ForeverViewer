#include "app/viewer/renderer_internals.h"

#include <algorithm>
#include <cstddef>

namespace foreverviewer {

// The ghost car's pose at `raceTimeMs`: the held pose, else its trajectory
// sampled between the two nearest steps (unchanged without a trajectory).
void Renderer::SampleGhostPose(double raceTimeMs, glm::vec3 &samplePosition, glm::quat &sampleRotation) const {
    if (heldGhostPose_) {
        samplePosition = heldGhostPose_->position;
        sampleRotation = heldGhostPose_->rotation;
        return;
    }
    if (ghostTrajectoryPositions_.empty()) return;
    std::size_t firstIndex = ghostTrajectoryPositions_.size() - 1u;
    std::size_t secondIndex = firstIndex;
    float blend = 0.0f;
    if (raceTimeMs >= 0 &&
        ghostTrajectoryStepMs_ != 0u) {
        const float sample = static_cast<float>(
                raceTimeMs) /
                static_cast<float>(ghostTrajectoryStepMs_);
        firstIndex = std::min<std::size_t>(
                static_cast<std::size_t>(sample),
                ghostTrajectoryPositions_.size() - 1u);
        secondIndex = std::min(
                firstIndex + 1u,
                ghostTrajectoryPositions_.size() - 1u);
        blend = std::clamp(
                sample - static_cast<float>(firstIndex), 0.0f, 1.0f);
    }
    const auto vectorAt = [&](std::size_t index) {
        const auto &sample = ghostTrajectoryPositions_[index];
        return glm::vec3(sample[0], sample[1], sample[2]);
    };
    const auto rotationAt = [&](std::size_t index) {
        const auto &sample = ghostTrajectoryRotations_[index];
        return glm::quat(sample[0], sample[1], sample[2], sample[3]);
    };
    samplePosition = glm::mix(
            vectorAt(firstIndex), vectorAt(secondIndex), blend);
    if (ghostTrajectoryRotations_.size() ==
        ghostTrajectoryPositions_.size()) {
        sampleRotation = glm::normalize(glm::slerp(
                rotationAt(firstIndex), rotationAt(secondIndex), blend));
    }
}

}  // namespace foreverviewer
