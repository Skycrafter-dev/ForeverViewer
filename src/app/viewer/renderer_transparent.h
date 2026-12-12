#pragma once

// What the transparent and additive lists (Renderer::DrawTransparent) need
// of the frame Renderer::Draw draws.

#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/main_view_culling.h"
#include "app/viewer/function_ref.h"
#include "app/viewer/native_world_render_state.h"
#include "app/viewer/renderer.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace foreverviewer {

struct Renderer::TransparentFrame {
    using Instance = forevervalidator::experimental::PhysicsSandboxRenderInstance;
    using Instances = std::vector<const Instance *>;
    using StateView = forevervalidator::experimental::PhysicsSandboxStateView;

    // The frame the lists draw in, its resident windows and main-view culling.
    const FrameContext &context;
    ResidentWindowFrame &residentFrame;
    MainViewCulling &culling;
    // The vehicle particles drawn after them.
    bool deferStandardParticles;
    bool fixedFunctionFog;
    const glm::vec3 &fixedFunctionFogColor;
    // The falling leaves, when the main queue did not draw them: among the
    // transparent list by the same distance (the eye's to the origin).
    bool leaves;
};

}  // namespace foreverviewer
