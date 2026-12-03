#pragma once

// What the lens flares need of the frame Renderer::Draw draws: their
// occlusion queries and intensities (Renderer::UpdateFlares, after the
// transparent lists) and their sprites (Renderer::DrawFlares, into the
// scene's color or the fogged one).

#include "app/viewer/frame/frame_context.h"
#include "app/viewer/function_ref.h"
#include "app/viewer/renderer.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <vector>

namespace foreverviewer {

struct Renderer::FlareFrame {
    // The frame the flares draw in.
    const FrameContext &context;
    // The ghost car's pose and brake input where its flares are projected
    // (the flare presentation's own race time, when it has one).
    const glm::vec3 &flareGhostPosition;
    const glm::quat &flareGhostRotation;
    float flareGhostBrakeInput;
    // Whether the occlusion queries advance this frame, and the first waits
    // for its result; whether the clouds' light occlusion was captured.
    bool advanceFlareQueries;
    bool synchronizeInitialFlareQuery;
    bool cloudLightOccReady;
    // What UpdateFlares finds for DrawFlares.
    struct Values {
        bool flaresActive = false;
        VehicleFlareColorTarget flareColorTarget{};
        glm::mat4 flareViewProjection{1.0f};
        glm::vec3 flareCameraPosition{0.0f}, flareCameraRight{0.0f}, flareCameraUp{0.0f};
        float directionalDistance = 0.0f;
        glm::vec3 directionalSourcePosition{0.0f};
    } values;
};

}  // namespace foreverviewer
