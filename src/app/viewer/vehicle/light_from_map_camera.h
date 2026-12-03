#pragma once

// The camera of the car's LightFromMap render (CPlugBitmapRenderLightFromMap,
// ComputeCamera_DovObjectY): an orthographic view down onto the car's box
// that rasters the scene around it, from which the car's shaders read the
// light at their position.

#include "app/viewer/vehicle/vehicle_frame.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>

namespace foreverviewer {

struct LightFromMapCamera {
    // The box's center (x, z) and expanded half extents (x, z) in car space.
    glm::vec4 centerHalf{0.0f};
    // The depth range along the car's Y and its center and half.
    float nearDistance = 0.0f;
    float farDistance = 0.0f;
    glm::vec2 depthCenterHalf{0.0f};
    // Depth to the white fade's weight: scale and offset.
    glm::vec2 cameraToWhite{0.0f};
};

// The camera for the car of `vehicle`, with the scene's LightFromMap bitmap
// parameters: its minimum atlas grid and object Y range.
LightFromMapCamera MakeLightFromMapCamera(const VehicleFrame &vehicle, std::uint32_t atlasGrid,
                                          const std::array<float, 2u> &objectYRange);

}  // namespace foreverviewer
