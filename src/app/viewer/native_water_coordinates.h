#pragma once

#include "app/viewer/native_water_camera.h"
#include "engine/rendering/native_frustum.h"
#include "engine/rendering/native_visual_transform.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace foreverviewer {

// The updated-camera branch of TexRender_Water_PlaneR (00992081).
// The two frusta are distinct native inputs: rendered and retained camera.
inline NativeFrustumMath::Values NativeWaterCaptureFrustum(
        const NativeFrustumMath::Values &rendered,
        const NativeFrustumMath::Values &retained,
        const NativeCameraView::Pose &camera, std::uint32_t flags,
        float waveStep, float heightOffset) {
    using namespace NativeFloat;
    if ((flags & 8u) == 0u) {
        // GmFrustum::GetRatioXY (0053f030), including its intermediate stores.
        const float sumX = static_cast<float>(Add(retained[3], retained[0]));
        const float differenceX = static_cast<float>(Add(retained[0], -retained[3]));
        const float sumY = static_cast<float>(Add(retained[4], retained[1]));
        const float differenceY = static_cast<float>(Add(retained[1], -retained[4]));
        const float aspect = static_cast<float>(Divide(Add(sumX, -differenceX), Add(sumY, -differenceY)));
        return NativeFrustumMath::Perspective(90.0f, aspect, retained[2], retained[5]);
    }
    auto result = NativeFrustumMath::ExpandPerspective(rendered, waveStep);
    if ((flags & 0x1002u) == 0x1002u) {
        const float keep = std::clamp(static_cast<float>(Add(1.0, -heightOffset)), 0.0f, 1.0f);
        const double horizon = Multiply(keep, result[1]);
        const float horizontalSquared = static_cast<float>(Add(
                Multiply(camera[2], camera[2]), Multiply(camera[8], camera[8])));
        const float horizontal = static_cast<float>(std::sqrt(static_cast<double>(horizontalSquared)));
        const float slope = static_cast<float>(Divide(camera[5], horizontal));
        const float shift = static_cast<float>(Add(horizon, -slope));
        if (shift < 0.0f) {
            result[1] = static_cast<float>(Add(result[1], shift));
            result[4] = static_cast<float>(Add(shift, result[4]));
        }
    }
    return result;
}

using NativeWaterProjectionRows = std::array<float, 12>;

// GetWorldPz01PlaneReflec/Refrac (0096bf50/0096c2e0). Rows are native
// DP3 constants; they already include the texture-coordinate scale and bias.
inline NativeWaterProjectionRows NativeWaterDirectionProjection(
        const NativeWaterCamera &camera, const NativeFrustumMath::Values &frustum,
        std::uint32_t flags) {
    using namespace NativeFloat;
    NativeWaterProjectionRows rows{};
    if ((flags & 8u) != 0u) {
        const auto projection = NativeFrustumMath::Projection(false, frustum, true);
        const auto combined = NativeVisualTransform::Project(camera.view, projection);
        for (std::size_t column = 0; column < 3; ++column) {
            for (std::size_t row = 0; row < 2; ++row) {
                const float difference = static_cast<float>(Add(
                        combined[12 + column], -combined[row * 4 + column]));
                rows[row * 4 + column] = static_cast<float>(Multiply(difference, 0.5));
            }
            rows[8 + column] = combined[12 + column];
        }
    } else {
        // Cube1_TweakMat3 (00969c00) scales only the transposed first row.
        const float width = static_cast<float>(Add(frustum[3], -frustum[0]));
        const float scale = static_cast<float>(Divide(2.0, width));
        for (std::size_t column = 0; column < 3; ++column) {
            const float x = -static_cast<float>(Multiply(camera.world[column * 3], scale));
            const float y = -camera.world[column * 3 + 1];
            const float z = camera.world[column * 3 + 2];
            const float sumX = static_cast<float>(Add(z, x));
            const float sumY = static_cast<float>(Add(z, y));
            rows[column] = static_cast<float>(Multiply(sumX, 0.5));
            rows[4 + column] = static_cast<float>(Multiply(sumY, 0.5));
            rows[8 + column] = z;
        }
    }
    return rows;
}

} // namespace foreverviewer
