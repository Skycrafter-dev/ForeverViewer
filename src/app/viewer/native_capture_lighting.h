#pragma once

#include <cstdint>

namespace foreverviewer {

struct NativeCaptureLighting {
    std::uint32_t shadows = 0u;
    std::uint32_t projectors = 0u;
};

// TexRender_RenderTexture (00996f10) derives viewport +1060/+1064 from
// the target's render flags and the corresponding global feature states.
inline constexpr NativeCaptureLighting NativeTextureCaptureLighting(
        std::uint32_t renderFlags, std::uint32_t shadows, std::uint32_t projectors) {
    return {static_cast<std::uint32_t>((renderFlags & 0x02000000u) != 0u && shadows != 0u),
            static_cast<std::uint32_t>((renderFlags & 0x04000000u) != 0u && projectors != 0u)};
}

// TexRender_Water_PlaneR (00991e30) suppresses shadow variants when its
// fog bit is set. Use flags after PreparePlanarClear's automatic-fog update.
inline constexpr NativeCaptureLighting NativePlanarCaptureLighting(
        std::uint32_t renderFlags, NativeCaptureLighting state) {
    if ((renderFlags & 0x08000000u) != 0u) state.shadows = 0u;
    return state;
}

} // namespace foreverviewer
