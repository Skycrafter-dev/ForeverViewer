#pragma once

// A water capture: the reflection or refraction a water material samples,
// drawn from its own camera into its own target before the scene.

#include <optional>
#include "app/viewer/native_water_camera.h"
#include "app/viewer/native_water_targets.h"
#include "app/vk/gpu.h"
#include "engine/rendering/native_visual_transform.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <glm/glm.hpp>

#include <array>
#include <cstdint>

class CPlugBitmap;

namespace foreverviewer {

// A water capture Draw makes this frame: the water material's bitmap,
// its target, the capture's camera and projection.
struct WaterCapture {
    const forevervalidator::experimental::PhysicsSandboxMaterialBitmap *metadata = nullptr;
    CPlugBitmap *bitmap = nullptr;
    NativeWaterTarget *target = nullptr;
    // A reflection left out (Renderer::FullQuality): no target and no
    // capture pass; water samples this 1x1 texture of its clear colour.
    vk::TextureId standIn = 0u;
    bool reflection = false;
    std::int32_t fogTextureIndex = -1;
    std::array<float, 6> frustum{};
    NativeVisualTransform::Matrix nativeProjection{};
    NativeWaterCamera camera;
    glm::mat4 projection{1.0f}, view{1.0f}, viewProjection{1.0f};
    std::array<float, 12> coordinates{};
};
// The water capture pass Draw draws (null and false outside one):
// its view projection, view, capture, size, bitmap, eye, visible
// filters, kind and the state its draws read.
struct WaterPassState {
    const glm::mat4 *viewProjection = nullptr;
    const glm::mat4 *view = nullptr;
    const WaterCapture *capture = nullptr;
    int width = 0, height = 0;
    CPlugBitmap *bitmap = nullptr;
    const glm::vec3 *cameraPosition = nullptr;
    const std::array<std::uint16_t, 4u> *visibleFilters = nullptr;
    bool reflection = false;
    bool mirrored = false;
    bool stencilMask = false;
    // The water plane a stencil pass draws (its stencil value; 0: none).
    // Passes of one capture differ only by it and their cameras.
    std::uint32_t plane = 0u;
    bool topOrigin = false;
    bool fogPass = false;
    // The capture's world-space clip plane while its draws are clipped.
    std::optional<std::array<float, 4>> clipPlane;
    // The fog pass's inputs: GbxWorldToWaterDepth, GbxWorldToWaterFrac,
    // GbxWaterDepthMax_yInv_FracST (definitions 40-42), its day-timed fog
    // image and the day time it is sampled at.
    std::array<std::array<float, 4>, 3> fogConstants{};
    vk::TextureId fogTexture = 0u;
    vk::SamplerDesc fogSampler{};
    float fogDayTime = 0.0f;
};

}  // namespace foreverviewer
