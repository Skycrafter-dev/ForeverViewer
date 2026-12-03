#pragma once

// What a resident window (Renderer::DrawResidentWindow) needs of the frame
// Renderer::Draw draws: its values and the helpers Draw defines.

#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/instance_visibility.h"
#include "app/viewer/draw_profile.h"
#include "app/viewer/function_ref.h"
#include "app/viewer/renderer.h"
#include "app/viewer/world_packets.h"
#include "app/vk/resident.h"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace foreverviewer {

struct Renderer::ResidentWindowFrame {
    // The frame the windows draw in (its pass state changes while Draw draws).
    const FrameContext &context;
    // Poses and high-MIP tests on the GPU (with binary64).
    bool residentGpuPoses;
    bool residentGpuItems;
};

}  // namespace foreverviewer
