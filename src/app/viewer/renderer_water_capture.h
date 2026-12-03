#pragma once

// What a water capture's passes (Renderer::DrawWaterCapture) need of the
// frame Renderer::Draw draws: its state and the helpers Draw defines.

#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/plane_range.h"
#include "app/viewer/function_ref.h"
#include "app/viewer/native_special_shader_queue.h"
#include "app/viewer/renderer.h"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace foreverviewer {

class DrawProfile;

struct Renderer::WaterCaptureFrame {
    using Instance = forevervalidator::experimental::PhysicsSandboxRenderInstance;
    using Instances = std::vector<const Instance *>;
    // Planes an instance's box is tested against.
    using Planes = PlaneRange;

    // The frame the captures draw in (they set its water pass state).
    const FrameContext &context;
    ResidentWindowFrame &residentFrame;
    const std::array<float, 4> &waterPlane;
    // Captures drawn this frame, by everything their image depends on: two
    // water materials at one level share a reflection camera, and the second
    // capture's textures are then copied from the first's.
    std::vector<std::pair<std::vector<std::uint32_t>, const WaterCapture *>> drawnWaterCaptures;
    // Captures kept from the previous frame (see DrawWaterCapture), by key,
    // and the capture groups (distinct keys) met so far.
    std::vector<std::vector<std::uint32_t>> keptWaterCaptures;
    std::uint64_t waterCaptureGroups;
    // FOREVERVIEWER_NO_CAPTURE_CULLING; captures kept up to keptCaptureFrames
    // frames above 333 frames a second; copies between captures that share
    // their image; the background drawn after the opaque world.
    bool disableCaptureCulling;
    bool amortizeWaterCaptures;
    std::uint32_t keptCaptureFrames;
    bool waterCaptureCopies;
    bool reorderBackground;
};

}  // namespace foreverviewer
