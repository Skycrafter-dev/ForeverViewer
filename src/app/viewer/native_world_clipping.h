#pragma once

#include "native_world_visibility.h"

#include <algorithm>
#include <cmath>

namespace foreverviewer {

struct NativeWorldFrustum {
    bool orthographic = false;
    // Perspective: left, bottom, near, right, top, far.
    // Orthographic: center XYZ followed by half extents XYZ.
    std::array<float, 6> values{};
};

// GmFrustum::GetPlaneEqs6, 008dff10, followed by SClippingFrustum::Set,
// 0052cac0. Plane order is near, left, right, bottom, top, far.
inline std::array<NativeWorldCullPlane, 6> NativeWorldFrustumPlanes(
        const NativeWorldFrustum &frustum,
        const std::array<float, 12> *cameraLocation = nullptr) {
    using namespace render_geometry_detail;
    const auto &v = frustum.values;
    std::array<std::array<float, 4>, 6> equations{};
    // The native origin-plane dot products preserve negative zero distances.
    const double negativeZero = Add(Multiply(-0.0, 0.0), -Multiply(0.0, 0.0));
    if (frustum.orthographic) {
        std::array<float, 3> minimum{}, maximum{};
        for (std::size_t axis = 0u; axis < 3u; ++axis) {
            minimum[axis] = static_cast<float>(Add(v[axis], -static_cast<double>(v[axis + 3u])));
            maximum[axis] = static_cast<float>(Add(v[axis], v[axis + 3u]));
        }
        equations = {{{{0, 0, -1, static_cast<float>(Add(negativeZero, minimum[2]))}},
                      {{-1, 0, 0, minimum[0]}}, {{1, 0, 0, -maximum[0]}},
                      {{0, -1, 0, static_cast<float>(Add(negativeZero, minimum[1]))}},
                      {{0, 1, 0, static_cast<float>(Add(negativeZero, -static_cast<double>(maximum[1])))}},
                      {{0, 0, 1, static_cast<float>(Add(negativeZero, -static_cast<double>(maximum[2])))}}}};
    } else {
        equations[0] = {{0, 0, -1, static_cast<float>(Add(negativeZero, v[2]))}};
        equations[5] = {{0, 0, 1, static_cast<float>(Add(negativeZero, -static_cast<double>(v[5])))}};
        const std::array<float, 4> slopes{{v[0], -v[3], v[1], -v[4]}};
        for (std::size_t side = 0u; side < 4u; ++side) {
            const float squaredLength = static_cast<float>(Add(Multiply(slopes[side], slopes[side]), 1.0));
            const float length = static_cast<float>(RoundMantissa(std::sqrt(static_cast<double>(squaredLength))));
            const float inverse = static_cast<float>(RoundMantissa(1.0 / length));
            auto &plane = equations[side + 1u];
            plane[side / 2u] = static_cast<float>(Multiply((side & 1u) ? 1.0 : -1.0, inverse));
            plane[2] = static_cast<float>(Multiply(inverse, slopes[side]));
            plane[3] = static_cast<float>(Add(Add(Multiply(-static_cast<double>(plane[0]), 0.0),
                                                   -Multiply(plane[1], 0.0)), -Multiply(plane[2], 0.0)));
        }
    }
    std::array<NativeWorldCullPlane, 6> result{};
    for (std::size_t index = 0u; index < equations.size(); ++index) {
        const auto plane = cameraLocation ? NativeRenderTransformPlane(equations[index], *cameraLocation)
                                          : equations[index];
        result[index] = {{plane[0], plane[1], plane[2], plane[3],
                          std::fabs(plane[0]), std::fabs(plane[1]), std::fabs(plane[2])}};
    }
    return result;
}

struct NativeWorldClipInputs {
    std::vector<NativeWorldCullPlane> planes;
    std::array<float, 4> nearPlane{};
    float projectionFactor = 0.0f;
    std::uint32_t basePlaneCount = 0u;
    std::uint32_t userPlaneMask = 0u;
};

// RenderStaticTrees, 00531d60. Disabling frustum culling does not remove
// user planes or change the default MIP near plane/projection factor.
inline NativeWorldClipInputs BuildNativeWorldClipInputs(
        const NativeWorldFrustum &frustum,
        const std::array<NativeWorldCullPlane, 6> &frustumPlanes,
        bool frustumCulling,
        const std::vector<std::array<float, 4>> &userPlanes,
        const std::array<float, 4> *nearOverride = nullptr,
        const float *projectionOverride = nullptr) {
    using namespace render_geometry_detail;
    assert(userPlanes.size() + (frustumCulling ? 6u : 0u) <= 16u);
    NativeWorldClipInputs result;
    if (frustumCulling) {
        result.planes.assign(frustumPlanes.begin(), frustumPlanes.end());
        result.basePlaneCount = 6u;
    }
    for (const auto &plane : userPlanes) {
        result.planes.push_back({{-plane[0], -plane[1], -plane[2], -plane[3],
                                 std::fabs(plane[0]), std::fabs(plane[1]), std::fabs(plane[2])}});
    }
    result.userPlaneMask = (1u << userPlanes.size()) - 1u;
    if (nearOverride && projectionOverride) {
        result.nearPlane = *nearOverride;
        result.projectionFactor = *projectionOverride;
    } else {
        std::copy_n(frustumPlanes[0].begin(), 4u, result.nearPlane.begin());
        if (!frustum.orthographic) {
            result.projectionFactor = static_cast<float>(Multiply(
                    Add(frustum.values[4], -static_cast<double>(frustum.values[1])), 0.5));
        }
    }
    return result;
}

} // namespace foreverviewer
