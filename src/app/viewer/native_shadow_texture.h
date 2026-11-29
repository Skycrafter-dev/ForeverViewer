#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace foreverviewer {

struct NativeShadowTextureGroup {
    std::uint32_t width = 0, height = 0, cascadeSize = 0, flags = 0;
};

enum class NativeShadowTexturePrecision : std::uint32_t { Half = 1, Float = 2 };

struct NativeFloatingShadowTextureRequest {
    std::uint32_t width = 0, height = 0;
    NativeShadowTexturePrecision precision = NativeShadowTexturePrecision::Half;
    bool cachedCascade = false;
    std::int32_t cascadeIndex = -1;
};

// AllocateShadow (009627c0), unblurred RedAsZ path. Mask, hardware-depth
// and blurred targets have different allocation contracts and are rejected.
// This describes the color bitmap, not its borrowed physical depth surface.
constexpr std::optional<NativeFloatingShadowTextureRequest> BuildNativeFloatingShadowTextureRequest(
        const NativeShadowTextureGroup &group, std::int32_t cascadeIndex,
        std::uint32_t volumeFlags) {
    if ((volumeFlags & 0x83u) != 2u) return std::nullopt;
    const bool cascade = cascadeIndex != -1;
    return NativeFloatingShadowTextureRequest{
        cascade ? group.cascadeSize : group.width,
        cascade ? group.cascadeSize : group.height,
        cascade || (group.flags & 0x80000u) != 0u
            ? NativeShadowTexturePrecision::Float : NativeShadowTexturePrecision::Half,
        cascade && (group.flags & 0x10000u) != 0u, cascadeIndex};
}

// Logical D3D formats. Backend storage and capabilities remain explicit.
enum class NativeFloatingShadowTextureFormat : std::uint32_t {
    R16Float = 111, Rg16Float = 112, R32Float = 114
};

// FindBestTextureFormat (00963e80 / 00962cf0), one-component floating
// render bitmap. The executable's preference tables are at 00d38530/00d38524.
// A requested precision is not a guarantee of the selected physical format.
template <class Supported>
std::optional<NativeFloatingShadowTextureFormat> FindNativeFloatingShadowTextureFormat(
        NativeShadowTexturePrecision precision, Supported supported) {
    using Format = NativeFloatingShadowTextureFormat;
    constexpr std::array<Format, 3> half{Format::R16Float, Format::R32Float, Format::Rg16Float};
    constexpr std::array<Format, 3> full{Format::R32Float, Format::R16Float, Format::Rg16Float};
    if (precision != NativeShadowTexturePrecision::Half && precision != NativeShadowTexturePrecision::Float)
        return std::nullopt;
    for (const auto format : precision == NativeShadowTexturePrecision::Half ? half : full)
        if (supported(format)) return format;
    return std::nullopt;
}

} // namespace foreverviewer
