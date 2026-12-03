#include "app/viewer/lighting/local_lights.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

bool NativeSphereIntersectsSpotCapCone(
        const forevervalidator::experimental::PhysicsSandboxRenderLight &light,
        const glm::vec3 &sphereCenter,
        float sphereRadius) {
    const float cosine = light.outerCosine;
    const float cosineSquared = cosine * cosine;
    const float sine = std::sqrt(std::max(1.0f - cosineSquared, 0.0f));
    if (!(sine > 0.0f)) {
        return false;
    }

    const glm::vec3 position{
            light.position.x, light.position.y, light.position.z};
    const glm::vec3 direction{
            light.direction.x, light.direction.y, light.direction.z};
    const glm::vec3 relative = sphereCenter - position;
    const glm::vec3 expanded = relative +
            direction * (sphereRadius / sine);

    if (cosine > 0.0f) {
        const float axial = glm::dot(direction, expanded);
        if (!(axial > 0.0f) ||
            glm::dot(expanded, expanded) * cosineSquared > axial * axial) {
            return false;
        }

        const float distanceSquared = glm::dot(relative, relative);
        const float behind = -glm::dot(relative, direction);
        if (behind > 0.0f &&
            sine * sine * distanceSquared <= behind * behind) {
            return sphereRadius * sphereRadius >= distanceSquared;
        }
        const float capRadius = light.radius + sphereRadius;
        return capRadius * capRadius >= distanceSquared;
    }

    const float behindExpanded = -glm::dot(direction, expanded);
    if (behindExpanded > 0.0f &&
        glm::dot(expanded, expanded) * cosineSquared <=
                behindExpanded * behindExpanded) {
        return false;
    }
    const float capRadius = light.radius + sphereRadius;
    return capRadius * capRadius >= glm::dot(relative, relative);
}

VehicleLights SelectVehicleLights(const sandbox::PhysicsSandboxRenderScene &scene, bool hasVehicle,
                                  const glm::vec3 &lightPosition, const glm::vec3 &lightLocalHalf,
                                  const char *localLightSubset, bool moodIsNight) {
    VehicleLights result;
    result.radius = glm::length(lightLocalHalf);
    result.reach = 1.5f * result.radius;
    if (!hasVehicle) return result;
    for (const auto &light : scene.lights) {
        if (localLightSubset != nullptr &&
            ((std::strcmp(localLightSubset, "big") == 0 &&
              light.sourcePath.find("StadiumspotBig") == std::string::npos) ||
             (std::strcmp(localLightSubset, "small") == 0 &&
              light.sourcePath.find("StadiumspotCP") == std::string::npos))) {
            continue;
        }
        const float lightRadius = light.radius;
        if (light.dynamicVehicle || (light.nightOnly && !moodIsNight) ||
            (light.flags & 1u) == 0u || !(lightRadius > 0.0f) ||
            !(light.interactionBoundsRadius > 0.0f)) {
            continue;
        }
        const glm::vec3 center{light.position.x, light.position.y, light.position.z};
        const glm::vec3 centerDelta = glm::abs(center - lightPosition);
        if (glm::any(glm::greaterThan(centerDelta, glm::vec3(result.reach + lightRadius)))) continue;
        const float centerDistance = glm::length(center - lightPosition);
        bool intersects = centerDistance < lightRadius + result.radius;
        if (intersects && light.type == sandbox::PhysicsSandboxRenderLightType::Spot) {
            intersects = NativeSphereIntersectsSpotCapCone(light, lightPosition, result.radius);
        }
        const bool spotMiss = light.type == sandbox::PhysicsSandboxRenderLightType::Spot && !intersects;
        result.lights.push_back({{spotMiss ? std::numeric_limits<float>::max() : centerDistance / lightRadius,
                                  1.0f, intersects, &light},
                                 centerDelta});
    }
    return result;
}

}  // namespace foreverviewer
