#pragma once

// The vehicle headlight projector (a perspective GxLightFrustum with a
// projector bitmap). Native draws the surfaces in its frustum with their
// PX2 projector permutation, which adds its term to the vertex light
// before the diffuse and clouds modulation: the receivers draw again,
// adding that term's contribution (fog black: the fog's visible share;
// translucent receivers weigh it by their output alpha, after the
// transparent lists). The bitmap's border is black and sampled clamped,
// so a receiver whose box only meets the frustum adds nothing outside it.

#include <glm/glm.hpp>

namespace foreverviewer {

struct HeadlightPass {
    glm::mat4 projection{1.0f}, worldToLight{1.0f};
    glm::vec4 position{0.0f};
    glm::vec3 color{0.0f}, half{0.0f};
};

}  // namespace foreverviewer
