#include "app/viewer/renderer_internals.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace foreverviewer {


// FOREVERVIEWER_SHADOW_CAPTURE: the shadow cascades' depth maps, scaled to
// 256x256 each, side by side into one PGM at `path`.
void Renderer::DumpShadowMaps(const char *path) {
    constexpr std::size_t ShadowSize = 256u;
    std::vector<unsigned char> atlas(
            ShadowSize * ShadowSize * ShadowCascadeCount, 255u);
    for (std::size_t cascade = 0u;
         cascade < ShadowCascadeCount; ++cascade) {
        const std::size_t sourceSize = cascade == 0u ? baseWorldShadowMapSize_ : 1280u;
        std::vector<float> depth(sourceSize * sourceSize, 1.0f);
        const auto texels = gpu_->Read(gpu_->ImageOf(shadow_.depthTextures[cascade]), 0u, 0u, 0, 0,
                                       static_cast<std::uint32_t>(sourceSize),
                                       static_cast<std::uint32_t>(sourceSize), VK_IMAGE_ASPECT_DEPTH_BIT);
        for (std::size_t texel = 0u; texel < depth.size(); ++texel) {
            std::uint16_t value = 0u;
            std::memcpy(&value, texels.data() + texel * 2u, 2u);
            depth[texel] = static_cast<float>(value) / 65535.0f;
        }
        for (std::size_t y = 0u; y < ShadowSize; ++y) {
            for (std::size_t x = 0u; x < ShadowSize; ++x) {
                const std::size_t sourceX =
                        (x * sourceSize + sourceSize / 2u) / ShadowSize;
                const std::size_t sourceY =
                        (y * sourceSize + sourceSize / 2u) / ShadowSize;
                const float sample = std::clamp(
                        depth[(sourceSize - 1u - sourceY) * sourceSize +
                              sourceX],
                        0.0f, 1.0f);
                atlas[y * ShadowSize * ShadowCascadeCount +
                      cascade * ShadowSize + x] =
                        static_cast<unsigned char>(
                                std::lround(sample * 255.0f));
            }
        }
    }
    std::ofstream output(path, std::ios::binary);
    if (output) {
        output << "P5\n" << ShadowSize * ShadowCascadeCount << ' '
               << ShadowSize << "\n255\n";
        output.write(reinterpret_cast<const char *>(atlas.data()),
                     static_cast<std::streamsize>(atlas.size()));
    }
}

}  // namespace foreverviewer
