#pragma once

// The scene's point and spot lights as draws select them: a light a draw
// may be lit by (LightCandidate), and the lights that may reach the player's
// car, found once a frame for all its parts.

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <glm/glm.hpp>

#include <vector>

namespace foreverviewer {

// A light a draw may be lit by: its score (center distance over radius,
// lower first; a spot whose cone misses scores last), weight, and whether
// its sphere or cone reaches the drawn object.
struct LightCandidate {
    float score = 0.0f;
    float weight = 1.0f;
    bool intersects = false;
    const forevervalidator::experimental::PhysicsSandboxRenderLight *light = nullptr;
};

// Whether a spot light's cap cone (its cone to its radius) reaches a sphere.
bool NativeSphereIntersectsSpotCapCone(const forevervalidator::experimental::PhysicsSandboxRenderLight &light,
                                       const glm::vec3 &sphereCenter, float sphereRadius);

// A light that may reach the car, with the offset of its center from the
// car's light box center (per axis, absolute).
struct VehicleLight {
    LightCandidate candidate;
    glm::vec3 centerDelta{0.0f};
};

// The car's parts share their light reference, box and radius: an unscaled
// part's box reaches no farther along an axis than its local half's length,
// so the lights within half as much again (with what a part's candidate
// takes) hold every light such a part's test can keep, in scene order.
struct VehicleLights {
    std::vector<VehicleLight> lights;
    // The radius of the car's light box, and how far the selection reaches.
    float radius = 0.0f;
    float reach = 0.0f;
};

// The lights of `scene` that may reach a car (hasVehicle) whose light box is
// centered at `lightPosition` with half extents `lightLocalHalf`: lit
// (flags bit 0), with a radius, not the car's own, night-only ones only at
// night. localLightSubset ("big", "small" or null) keeps only the stadium's
// big or checkpoint spots (a diagnostic).
VehicleLights SelectVehicleLights(const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
                                  bool hasVehicle, const glm::vec3 &lightPosition,
                                  const glm::vec3 &lightLocalHalf, const char *localLightSubset,
                                  bool moodIsNight);

}  // namespace foreverviewer
