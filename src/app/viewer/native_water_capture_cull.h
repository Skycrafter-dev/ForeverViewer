#pragma once

// Water captures test every instance of their lists in each pass (see the
// renderer's capture lists). What the test reads that stays the same for a
// scene is packed here, one small entry per scene instance, so the test
// reads that entry instead of the instance, its material, mesh and bounds.

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

namespace foreverviewer {

struct NativeWaterCaptureCullEntry {
    enum : std::uint8_t {
        // Drawable at some LOD: the scene parts of raceDrawEligible.
        Eligible = 1u,
        // Its LOD is the vehicle's (lod), not its mip bindings'.
        Vehicle = 2u,
        // Has bounds a plane may reject it on (outsideFrustumPlanes; a
        // vehicle part's are its box in the frame, set before the captures).
        Cullable = 4u,
        // Its shader ignores user clip planes.
        IgnoresClip = 8u,
        // The water fog pass leaves it out.
        FogSkips = 16u,
        // A part of the ghost vehicle (dynamicVehicleIndex 1).
        GhostVehicle = 32u,
    };
    std::array<float, 3> center{};
    std::array<float, 3> half{};
    std::uint32_t material = 0u;
    std::uint32_t visibleId = 0u;
    std::uint32_t lod = 0u;
    // Its mip bindings, in the scene's list of them.
    std::uint32_t mipFirst = 0u;
    std::uint32_t mipCount = 0u;
    std::uint8_t flags = 0u;
};

struct NativeWaterCaptureMipBinding {
    std::uint32_t selector = UINT32_MAX;
    std::uint32_t level = 0u;
};

// Whether the entry's box is wholly behind one of the planes, as the
// renderer's outsideFrustumPlanes decides it (same operations, same order).
inline bool NativeWaterCaptureOutside(const NativeWaterCaptureCullEntry &entry, const glm::vec4 *planes,
                                      std::size_t count) {
    const glm::vec3 center(entry.center[0], entry.center[1], entry.center[2]);
    const glm::vec3 half(entry.half[0], entry.half[1], entry.half[2]);
    for (std::size_t index = 0u; index < count; ++index) {
        const glm::vec4 &plane = planes[index];
        const glm::vec3 normal(plane);
        if (glm::dot(normal, center) + plane.w + glm::dot(glm::abs(normal), half) < -0.5f) return true;
    }
    return false;
}

}  // namespace foreverviewer
