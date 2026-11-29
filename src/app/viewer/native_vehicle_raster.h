#pragma once

#include <glm/glm.hpp>

namespace foreverviewer {

// The common scene/projector path retains the established DXVK-quantized
// origin, one native subpixel below the half-pixel viewport boundary.
inline constexpr float NativeVehicleCommonViewportOriginScale =
        63.0f / 64.0f;

struct NativeVehicleViewportOriginScale {
    float x;
    float y;
};

// Captured opaque vehicle draws keep the exact half-pixel viewport for the
// body, fenders, connectors, and all four wheels. Wheel identity is not a
// raster-state input.
inline constexpr NativeVehicleViewportOriginScale
NativeOpaqueVehicleViewportOriginScale() {
    return {1.0f, 1.0f};
}

inline constexpr NativeVehicleViewportOriginScale
NativeMaterialViewportOriginScale(bool dynamicVehicle,
                                  bool exactHalfPixelMaterial = false) {
    // Opaque vehicle and TSelfI/TDiffA screen draws retain the exact captured
    // half-pixel origin; the remaining scene path keeps its recovered offset.
    if (dynamicVehicle || exactHalfPixelMaterial) {
        return NativeOpaqueVehicleViewportOriginScale();
    }
    return {NativeVehicleCommonViewportOriginScale,
            NativeVehicleCommonViewportOriginScale};
}

template <typename Sample>
inline const Sample &NativeVehicleMaterialCameraSample(
        const Sample &sceneSample, const Sample * /*synchronousSample*/) {
    // Native car cF40..43 recover the scene camera, not the later effect paint.
    return sceneSample;
}

inline glm::vec3 NativeVehicleHemiCorpusCenter(
        const glm::vec3 &collisionMinimum,
        const glm::vec3 &collisionMaximum,
        const glm::vec3 &visualMinimum,
        const glm::vec3 &visualMaximum,
        bool hasCollisionBounds, bool hasVisualBounds,
        bool hasSolidBounds = false,
        const glm::vec3 &solidCenter = glm::vec3(0.0f)) {
    // TexRender_Hemisphere transforms the owning CPlugSolid's box (+52).
    // Animated render/collision children are only fallbacks without that box.
    if (hasSolidBounds) {
        return solidCenter;
    }
    if (hasCollisionBounds && hasVisualBounds) {
        return (glm::min(collisionMinimum, visualMinimum) +
                glm::max(collisionMaximum, visualMaximum)) * 0.5f;
    }
    if (hasCollisionBounds) {
        return (collisionMinimum + collisionMaximum) * 0.5f;
    }
    if (hasVisualBounds) {
        return (visualMinimum + visualMaximum) * 0.5f;
    }
    return glm::vec3(0.0f);
}

inline glm::mat3 NativeVehicleHemiWorldToEye(
        const glm::vec3 &cameraPosition, const glm::vec3 &cameraUp,
        const glm::vec3 &hemiPosition) {
    const glm::vec3 forward = glm::normalize(
            hemiPosition - cameraPosition);
    glm::vec3 right = glm::cross(cameraUp, forward);
    if (glm::dot(right, right) < 1.0e-8f) {
        right = glm::vec3(1.0f, 0.0f, 0.0f);
    } else {
        right = glm::normalize(right);
    }
    const glm::vec3 up = glm::normalize(glm::cross(forward, right));
    return glm::transpose(glm::mat3(right, up, forward));
}

}  // namespace foreverviewer
