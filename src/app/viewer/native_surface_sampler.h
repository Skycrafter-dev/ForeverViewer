#pragma once

#include "app/viewer/world_light_binding.h"

namespace foreverviewer {

constexpr std::array<WorldMaterialSamplerBinding, 4> NativeWorldSurfaceSamplerBindings(int mode) {
    if (mode >= 1 && mode <= 3)
        return {{{0u, "Blend1"}, {9u, "Blend2"}, {10u, "BlendI"}, {11u, "Stripe"}}};
    if (mode == 18 || mode == 19 || mode == 49 || mode == 51)
        return {{{0u, "Blend1"}, {9u, "Blend2"}, {10u, "BlendI"},
                 {11u, mode == 19 ? "Blend3" : mode == 51 ? "SoilFix" : ""}}};
    if (mode == 50) return {{{0u, "Soil"}, {}, {}, {}}};
    if (mode == 52 || mode == 53)
        return {{{0u, "Diffuse"}, {2u, "Normal"}, {3u, "Specular"}, {}}};
    const auto bindings = NativeWorldMaterialSamplerBindings(mode);
    // FenceA/FadeXZ include generated render resources whose tree-dependent
    // samplers remain on their existing producer. Other roles are ordinary maps.
    if (mode == 22) return {};
    return {{bindings[0], bindings[1], bindings[2], {}}};
}

} // namespace foreverviewer
