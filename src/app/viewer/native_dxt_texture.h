#pragma once

#include <string_view>
#include "engine/rendering/plug_image_dxt.h"

namespace foreverviewer {

inline bool NativeDxtUsesDirect3dRows(std::string_view imageSourcePath) {
    return imageSourcePath ==
            "Clouds\\Media\\Texture\\Image\\Cumulus02.dds";
}

inline bool NativeDxtFlipVertical(std::vector<unsigned char> *bytes,
                                  std::uint32_t width,
                                  std::uint32_t height,
                                  std::uint32_t fourCc) {
    return PlugImageDxtFlipVertical(bytes, width, height, fourCc);
}

}  // namespace foreverviewer
