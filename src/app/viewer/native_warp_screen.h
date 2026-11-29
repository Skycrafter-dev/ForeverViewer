#pragma once

#include <string_view>

namespace foreverviewer {

inline bool NativeWarpScreenUsesDirectionalShadow(
        std::string_view sourcePath, bool rgbLightFromMap) {
    // Day/Sunrise use the directional-shadow permutation. Sunset/Night use
    // the RGB light-map context, whose screen permutation has no shadow stage.
    return !rgbLightFromMap &&
            sourcePath.find("StadiumWarpScreen8x1") != std::string_view::npos;
}

}  // namespace foreverviewer
