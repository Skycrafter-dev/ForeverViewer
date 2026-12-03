#pragma once

// What the vehicle shadow stages need of the frame Renderer::Draw draws:
// the live shadow maps (Renderer::DrawVehicleShadowMaps), drawn among the
// off-scene passes, and the shadows they cast (Renderer::DrawVehicleShadows).

#include "app/viewer/frame/frame_context.h"
#include "app/viewer/function_ref.h"
#include "app/viewer/renderer.h"
#include "app/viewer/renderer_mesh.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace foreverviewer {

class DrawProfile;

// A live vehicle shadow map: where it projects and how it fades.
struct LiveVehicleShadow {
    glm::mat4 projector{1.0f};
    glm::vec3 factor{1.0f};
    glm::vec3 boundsMinimum{0.0f};
    glm::vec3 boundsMaximum{0.0f};
    glm::vec3 lightDirection{0.0f, -1.0f, 0.0f};
    glm::vec4 distanceFadePlane{0.0f};
    float distanceSquared = 0.0f;
    bool clipVolume = true;
    bool surfaceAttenuation = false;
};

struct Renderer::VehicleShadowsFrame {
    // The frame the shadows draw in.
    const FrameContext &context;
    // The live vehicle shadow maps (DrawVehicleShadowMaps).
    const std::vector<LiveVehicleShadow> &liveVehicleShadows;
};

}  // namespace foreverviewer
