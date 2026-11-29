#pragma once

#include "engine/rendering/plug_material.h"

namespace foreverviewer {

// CHmsViewport::ApplySystemConfig (NF 0052ddc0) publishes DeviceKind and
// PC3_Quality separately. PC2 retains its pixel-version subdevice; PC3 does not.
constexpr UPlugRenderDevice NativeConfiguredRenderDevice(std::uint32_t quality) {
    switch (quality) {
    case 1u: return {PlugRenderDevice_PC1, 0u, PlugRenderQuality_VHigh};
    case 2u: return {PlugRenderDevice_PC2, 0xffu, PlugRenderQuality_VHigh};
    case 3u: return {PlugRenderDevice_PC3, 0u, PlugRenderQuality_Low};
    case 4u: return {PlugRenderDevice_PC3, 0u, PlugRenderQuality_High};
    default: return {PlugRenderDevice_PC0, 0u, PlugRenderQuality_VHigh};
    }
}

} // namespace foreverviewer
