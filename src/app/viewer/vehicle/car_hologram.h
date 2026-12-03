#pragma once

// The player's car as one mesh for the race holograms and the car mask.

#include "app/viewer/race_hologram_overlay.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <cstdint>
#include <vector>

namespace foreverviewer {

// The driven car in its own frame at rest, at its most detailed level, as
// one mesh for holograms and the car mask.
void BuildCarHologram(const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
                      std::vector<RaceHologramOverlay::Vertex> &vertices,
                      std::vector<std::uint32_t> &indices);

}  // namespace foreverviewer
