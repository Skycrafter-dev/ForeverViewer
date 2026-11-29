#pragma once

#include "engine/rendering/native_visual_transform.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

namespace NativeWaterGeometry {

using Plane = std::array<float, 4>;
using Pose = NativeVisualTransform::Pose;

// GmVec4::PlaneEqMult (00547880) stores each normal component and the
// translation dot product before subtracting it from the original distance.
inline Plane TransformPlane(const Plane &plane, const Pose &pose) {
    using namespace NativeFloat;
    Plane result{};
    for (std::size_t row = 0; row < 3; ++row) {
        result[row] = static_cast<float>(Add(Add(
                Multiply(pose[row * 3], plane[0]),
                Multiply(pose[row * 3 + 1], plane[1])),
                Multiply(pose[row * 3 + 2], plane[2])));
    }
    const float distance = static_cast<float>(Add(Add(
            Multiply(result[0], pose[9]), Multiply(result[1], pose[10])),
            Multiply(result[2], pose[11])));
    result[3] = static_cast<float>(Add(plane[3], -static_cast<double>(distance)));
    return result;
}

// WaterGetPlaneEqInZone (00547910) takes the first qualifying shader's
// local-box Y center, not the mean or the upper bound of the water mesh.
inline Plane CorpusPlane(const Pose &treeToRoot, const Pose &corpus, float centerY) {
    return TransformPlane({0.0f, 1.0f, 0.0f, -centerY},
            NativeVisualTransform::Compose(treeToRoot, corpus));
}

// GmIso4::GetPlaneEq (008e2360), axis 1, used for the water stencil ID.
inline Plane VisualPlane(const Pose &pose) {
    using namespace NativeFloat;
    const float distance = static_cast<float>(Add(Add(
            Multiply(-static_cast<double>(pose[1]), pose[9]),
            -Multiply(pose[4], pose[10])), -Multiply(pose[7], pose[11])));
    return {pose[1], pose[4], pose[7], distance};
}

// Both Zone_UpdateWaterHeights (0054e050) and PlaneEqIsNearlyEqual
// (004bb850) use these fixed thresholds and binary32 comparison operands.
inline bool SamePlane(const Plane &left, const Plane &right) {
    using namespace NativeFloat;
    const float dot = static_cast<float>(Add(Add(
            Multiply(right[1], left[1]), Multiply(right[0], left[0])),
            Multiply(right[2], left[2])));
    const float distance = static_cast<float>(Add(left[3], -static_cast<double>(right[3])));
    return dot >= 0.9900000095367432f && std::fabs(distance) <= 0.1000000014901161f;
}

inline std::uint32_t StencilReference(const Plane &plane, const std::vector<Plane> &planes) {
    for (std::size_t i = 0; i < planes.size(); ++i)
        if (SamePlane(plane, planes[i])) return static_cast<std::uint32_t>(i + 1u);
    return 0u;
}

inline void AppendPlane(std::vector<Plane> &planes, const Plane &plane) {
    if (StencilReference(plane, planes) == 0u) planes.push_back(plane);
}

class PlaneTable {
public:
    float TileHeight() const { return tileHeight_; }
    const std::vector<Plane> &Planes() const { return planes_; }

    // AddCorpus (0054eee0) and WaterRenderTileHeightSet (0054e100) have
    // deliberately different strict comparisons at the 0.001 boundary.
    void AddCorpus(const std::optional<Plane> &plane) {
        if (tileHeight_ > 0.001f && plane) AppendPlane(planes_, *plane);
    }

    template <class ParseCorpuses>
    void SetTileHeight(float height, ParseCorpuses parse) {
        if (height == tileHeight_) return;
        if (!(tileHeight_ > 0.001f || height < 0.001f)) {
            parse([&](const std::optional<Plane> &plane) {
                if (plane) AppendPlane(planes_, *plane);
            });
        }
        tileHeight_ = height;
    }

private:
    // Neither RemoveCorpus nor disabling tile height erases existing planes.
    float tileHeight_ = -1.0f;
    std::vector<Plane> planes_;
};

struct CaptureAdmission {
    bool skip = false;
    bool geometryPlanes = false;
    std::vector<std::uint8_t> belowPlanes;
};

struct CapturePass {
    // UINT32_MAX is the ordinary base-plane draw; zero writes geometry IDs.
    std::uint32_t stencil = UINT32_MAX;
    bool lastPlane = false;
};

// TexRender_RenderTexture (00996f10) copies base-render bit 24 to
// viewport bit 7. CullObjects (005537c0) turns that bit into MIP mode 2;
// CellAreAllMipLow then submits physical low members without cache writes.
inline constexpr bool CaptureForcesLowMip(std::uint32_t renderFlags) {
    return (renderFlags & 0x01000000u) != 0u;
}

// The second case-2 dispatch in TexRender_RenderTexture (00996f10) first
// writes the mask, then visits the above-plane indices in their table order.
inline std::vector<CapturePass> CapturePasses(const CaptureAdmission &admission,
        bool planeRenderingEnabled = true) {
    if (admission.skip) return {};
    if (!admission.geometryPlanes || !planeRenderingEnabled) return {{UINT32_MAX, false}};
    std::vector<CapturePass> result{{0u, false}};
    for (std::size_t index = 0; index < admission.belowPlanes.size(); ++index)
        if (admission.belowPlanes[index] == 0u)
            result.push_back({static_cast<std::uint32_t>(index + 1u), false});
    if (result.size() > 1u) result.back().lastPlane = true;
    return result;
}

// TexRender_Water_PlaneR clears neither color nor stencil between reflected
// plane draws. The zero-index mask and ordinary base pass retain all flags.
inline constexpr std::uint32_t CaptureClearMask(std::uint32_t mask, std::uint32_t stencil) {
    return stencil != 0u && stencil != UINT32_MAX ? mask & ~5u : mask;
}

// RasterizeQuadGetFullRect (0098bc70) expands each side by one pixel.
// PlaneR uses this rectangle for the final stencil-conditioned alpha fill.
inline std::array<float, 4> CaptureFullRect(unsigned width, unsigned height) {
    using namespace NativeFloat;
    const float x = static_cast<float>(Divide(2.0, width));
    const float y = static_cast<float>(Divide(2.0, height));
    return {static_cast<float>(Add(-1.0, -x)), static_cast<float>(Add(-1.0, -y)),
            static_cast<float>(Add(x, 1.0)), static_cast<float>(Add(y, 1.0))};
}

// TexRender_RenderTexture (00996f10). Viewport +0x2b8 is the stencil
// bit count, set from the active depth format by _RenderTargetSetDevice_.
inline CaptureAdmission AdmitCapture(std::uint32_t stencilBits, std::uint32_t waterFlags,
        bool cameraSpecial, bool hasZone, bool reflectionGroundEnabled, bool waterGeometry,
        const std::array<float, 3> &camera, float zoneHeight, const std::vector<Plane> &planes) {
    using namespace NativeFloat;
    CaptureAdmission result;
    if (!hasZone) return result;
    result.geometryPlanes = stencilBits >= 8u && (waterFlags & 0x40u) != 0u &&
            !planes.empty() && waterGeometry;
    if ((cameraSpecial && (waterFlags & 2u) == 0u) || (waterFlags & 0x200u) != 0u)
        return result;
    if (!result.geometryPlanes) {
        const float height = reflectionGroundEnabled
                ? static_cast<float>(Add(camera[1], -static_cast<double>(zoneHeight))) : camera[1];
        result.skip = height < 0.009999999776482582f;
        return result;
    }
    result.skip = true;
    result.belowPlanes.reserve(planes.size());
    for (const auto &plane : planes) {
        const float distance = static_cast<float>(Add(Add(Add(
                Multiply(plane[1], camera[1]), Multiply(camera[0], plane[0])),
                Multiply(plane[2], camera[2])), plane[3]));
        const bool below = distance < 0.009999999776482582f;
        result.belowPlanes.push_back(below ? 1u : 0u);
        result.skip = result.skip && below;
    }
    return result;
}

enum class ShaderSelection { Omit, Original, Replacement };

// CVisionViewportDx9::InRenderWrapShaderInternal (009a0590) compares
// bitmap identity in the shader keeper, not the material's water category.
inline ShaderSelection SelectShader(bool forcedShader, bool containsTarget,
        bool hasTarget, bool replacementOnly) {
    if (forcedShader) return ShaderSelection::Original;
    if (containsTarget) return ShaderSelection::Replacement;
    return hasTarget && replacementOnly ? ShaderSelection::Omit : ShaderSelection::Original;
}

} // namespace NativeWaterGeometry
