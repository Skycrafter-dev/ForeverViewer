#pragma once

#include "engine/core/native_float.h"

#include <array>
#include <cstdint>
#include <optional>

namespace foreverviewer {

// TexRender_Water_PlaneR (00991e30) uses the camera zone's authored plane,
// or Y=0 when disabled. PlaneEqSetNormPos (005475c0) does not normalize it.
inline std::array<float, 4> NativeWaterPlane(std::uint32_t enabled,
        const std::array<float, 3> &position, const std::array<float, 3> &normal) {
    if (enabled == 0u) return {0.0f, 1.0f, 0.0f, 0.0f};
    using namespace NativeFloat;
    const double distance = Add(Add(Multiply(-static_cast<double>(normal[0]), position[0]),
            -Multiply(position[1], normal[1])), -Multiply(position[2], normal[2]));
    return {normal[0], normal[1], normal[2], static_cast<float>(distance)};
}

// UserClipPlaneAdd (008ba830), including the reflection/refraction sign and
// the PC24 addition before the final binary32 store. A cleared bit 2 omits it.
inline std::optional<std::array<float, 4>> NativeWaterUserClipPlane(
        std::uint32_t flags, float minimumHeight, const std::array<float, 4> &plane) {
    if ((flags & 4u) == 0u) return std::nullopt;
    if ((flags & 2u) != 0u)
        return std::array<float, 4>{plane[0], plane[1], plane[2],
                static_cast<float>(NativeFloat::Add(plane[3], -static_cast<double>(minimumHeight)))};
    return std::array<float, 4>{-plane[0], -plane[1], -plane[2],
            static_cast<float>(NativeFloat::Add(-static_cast<double>(plane[3]), minimumHeight))};
}

inline std::optional<std::array<float, 4>> NativeWaterCaptureClipPlane(
        std::uint32_t flags, float minimumHeight, const std::array<float, 4> &plane) {
    // The environment-projection branch does not call UserClipPlaneAdd.
    return (flags & 1u) != 0u ? NativeWaterUserClipPlane(flags, minimumHeight, plane) : std::nullopt;
}

inline constexpr bool NativeWaterBackgroundClips(std::uint32_t flags) {
    // TexRender_Water_PlaneR (00991e30) sets viewport +5544 from !bit 4.
    // RenderZoneElems (009a2d30) then clears the plane count for category 4
    // and its fog pass, restoring it before subsequent world draws.
    return (flags & 0x10u) != 0u;
}

// GPU_LoadCstFloats (009b8ca0), WorldToWaterDepth (40). Unlike the capture
// plane, this uses the zone vectors even when reflection-ground is disabled.
inline std::array<float, 4> NativeWaterDepthPlane(bool hasZone,
        const std::array<float, 3> &position, const std::array<float, 3> &normal) {
    if (!hasZone) return {-0.0f, -1.0f, -0.0f, -0.0f};
    using namespace NativeFloat;
    const std::array<float, 3> depthNormal{-normal[0], -normal[1], -normal[2]};
    const float distance = static_cast<float>(Add(
            Add(Multiply(position[1], depthNormal[1]), Multiply(position[0], depthNormal[0])),
            Multiply(depthNormal[2], position[2])));
    return {depthNormal[0], depthNormal[1], depthNormal[2], -distance};
}

} // namespace foreverviewer
