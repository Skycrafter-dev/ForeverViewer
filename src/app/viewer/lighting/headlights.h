#pragma once

// The vehicle headlight projector (a perspective GxLightFrustum with a
// projector bitmap). Native draws the surfaces in its frustum with their
// projector permutation (the shader reloaded with Projector), which adds
// its term to the light before the diffuse and clouds modulation. The
// bitmap's border is black and sampled clamped, so a receiver whose box
// only meets the frustum gains nothing outside it.

#include <glm/glm.hpp>

namespace foreverviewer {

struct HeadlightPass {
    glm::mat4 projection{1.0f}, worldToLight{1.0f};
    glm::vec4 position{0.0f};
    glm::vec3 color{0.0f}, half{0.0f};
    // The light's base colour (the NoDot permutations' GbxProjectorBaseRgb).
    glm::vec3 baseColor{0.0f};
};

}  // namespace foreverviewer
