#pragma once

// A texture Draw binds (renderer.cpp, renderer_water_capture.cpp).

#include "app/viewer/renderer.h"
#include "app/viewer/video_playback.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>

namespace foreverviewer {

struct Renderer::Texture {
    vk::TextureId name = 0u;
    std::int32_t particleWidth = 0, particleHeight = 0;
    std::optional<bool> nativeBlendFromOpacityEligible;
    bool nativeDxtRows = false;
    bool cube = false;
    bool anisotropic = false;
    bool dx9FilterModeAnisotropic = false;
    bool moodRemapped = false;
    float maximumMipBias = 0.0f;
    std::size_t videoFrame = std::numeric_limits<std::size_t>::max();
    bool nativeVideoRgb565 = false;
    bool videoMipmapped = false;
    std::shared_ptr<VideoPlayback> video;
};

}  // namespace foreverviewer
