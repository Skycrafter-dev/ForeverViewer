#pragma once

// The levels of detail a frame draws.
//
// Each of the scene's mip selectors (a tree with levels by distance) picks a
// level from its nearest depth to the camera (PlugTreeVisualMip). The main
// pass reads the world MIP runtime's levels where it registers the
// selector; a water capture may draw with levels of its own. A draw shows
// an instance when every mip binding of it names its selector's level.

#include "app/viewer/native_world_frame_collection.h"
#include "app/viewer/native_world_mip_collection.h"
#include "app/viewer/renderer_shared.h"
#include "engine/core/gm_types.h"
#include "engine/rendering/plug_tree_visual_mip_selection.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <vector>

namespace foreverviewer {

struct MipSelection {
    // Per selector, the level the camera's depth test selects.
    std::vector<std::uint32_t> active;
    // The main pass's levels: `active`, but the world MIP runtime's where
    // it registers the selector.
    std::vector<std::uint32_t> main;
    // A water capture's own levels while its pass draws.
    std::optional<std::vector<std::uint32_t>> waterCapture;
    // Per selector of a packed tree refreshed this frame, its blend alpha.
    std::vector<float> freshPackedAlphas;
    std::vector<std::uint8_t> hasFreshPackedAlpha;
    // The world MIP runtime's frame for the main camera, and the provider
    // draws it collected.
    std::optional<NativeWorldMipFrame> mainFrame;
    std::optional<std::vector<NativeWorldProviderDraw>> mainWorldDraws;
    // The camera's near plane in world space and its projection factor,
    // which the depth tests use.
    GmVec4 nearPlane{};
    float projectionFactor = 0.0f;

    // The levels a pass gates on: the main pass's, a water capture's (but
    // while recording off-screen), else the camera's.
    const std::vector<std::uint32_t> &LevelsFor(bool mainPass) const;
    // Whether every binding names its selector's level.
    template <class Bindings>
    bool BindingsActive(const Bindings &bindings, bool mainPass = false) const {
        const auto &levels = LevelsFor(mainPass);
        for (const auto &binding : bindings) {
            if (binding.selectorIndex >= levels.size() || levels[binding.selectorIndex] != binding.level) {
                return false;
            }
        }
        return true;
    }
};

inline const std::vector<std::uint32_t> &MipSelection::LevelsFor(bool mainPass) const {
    if (mainPass) return main;
    return waterCapture && !RecordingOffScene() ? *waterCapture : active;
}

}  // namespace foreverviewer
