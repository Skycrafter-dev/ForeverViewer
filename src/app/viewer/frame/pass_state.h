#pragma once

// The pass of the frame being drawn, and the fog its draws read.

#include "app/viewer/water/water_pass.h"

#include <array>

namespace foreverviewer {

// The fog Draw's draws read: its range, whether on (and for the
// world's vertex fog), its packed colour.
struct FogState {
    float start = 0.0f, end = 0.0f;
    bool enabled = false, worldEnabled = false;
    std::array<float, 3> packedColor{};
};

// The pass of the frame being drawn: what its draws read to choose
// their programs, views and states.
struct PassState {
    // The scene's color pass, from the main camera.
    bool mainSceneColor = false;
    // The car's own draws in the scene pass (LEQUAL, its camera).
    bool localVehicleCamera = false;
    // World draws through their native bindings (the delayed queues).
    bool nativeWorld = false;
    // The VDep depth capture.
    bool vdepCapture = false;
    // The background lists of the scene's colour pass (drawn by the game's
    // programs from the scene camera, without the scene pass's own rules).
    bool sceneBackground = false;
    // Whether draws gate their mips on the main camera's levels.
    bool useMainMipLevels = false;
    // The water capture being drawn, if any.
    WaterPassState water;
};

// Whether the frame's headlight receivers draw their projector programs in
// the pass: the scene's colour pass and the water refraction captures (the
// mirrored reflection captures and the water fog pass draw the plain ones).
inline bool HeadlightReceiversDraw(const PassState &pass) {
    return pass.mainSceneColor ||
            (pass.water.capture != nullptr && !pass.water.reflection && !pass.water.fogPass);
}

// The scene pass's values for the frame (Renderer::SetSceneFrameUniforms).
struct SceneFrameValues {
    // The clouds' shadow texture phase.
    float cloudPhase = 0.0f;
    FogState fog;
};

}  // namespace foreverviewer
