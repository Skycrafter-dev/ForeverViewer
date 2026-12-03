#pragma once

// A live vehicle particle as the renderer simulates and draws it.

#include <glm/glm.hpp>
#include "app/viewer/renderer.h"
#include "app/viewer/vehicle_particle_chain.h"
#include "app/viewer/vehicle_particle_line.h"

namespace foreverviewer {

struct Renderer::VehicleParticle {
    struct Source {
        glm::vec3 position{}, velocity{}, color{1.0f};
        glm::mat3 basis{1.0f};
        std::array<float,3> zone{1,1,1};
        float intensity = 1;
    };
    bool active = false;
    std::uint32_t emitterIndex = 0u;
    std::uint32_t modelIndex = 0u;
    std::uint32_t typeIndex = 0u;
    std::uint32_t ringSlot = 0u;
    std::uint64_t birthSequence = 0u;
    std::uint64_t birthTimeMs = 0u;
    float lifetimeSeconds = 1.0f;
    glm::vec3 position{};
    glm::vec3 velocity{};
    glm::vec3 lineVector{};
    glm::vec3 surfaceRight{1.0f, 0.0f, 0.0f};
    glm::vec3 surfaceUp{0.0f, 1.0f, 0.0f};
    glm::vec3 surfaceForward{0.0f, 0.0f, 1.0f};
    glm::vec3 color{1.0f};
    glm::vec3 colorScale{1.0f};
    glm::vec3 lineStartColor{1.0f};
    glm::vec3 lineEndColor{1.0f};
    float lineEndSize = 0.0f;
    glm::vec3 lineStartPosition{0.0f};
    float lineStartTextureV = 0.0f;
    bool lineLinkVisible = true;
    NativeVehicleParticleLineEndpointRights lineEndpointRights{
            {{1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}}};
    float sizeX = 1.0f;
    float sizeY = 1.0f;
    float alpha = 1.0f;
    float rotation = 0.0f;
    float rotationRate = 0.0f;
    float weight = 0.0f;
    float friction = 0.0f;
    float birthSpeed = 0.0f;
    float trailTextureV = 0.0f;
    float emitterIntensity = 1.0f;
    std::uint32_t atlasFrame = UINT32_MAX;
    NativeVehicleParticleChainLink chain;
    std::shared_ptr<VehicleParticle> virtualSection;
    bool virtualPoint = false;
};

// A vertex of a vehicle particle batch.
struct VehicleParticleVertex {
    glm::vec3 position;
    glm::vec2 uv;
    glm::vec4 color;
    glm::vec3 normal{};
    glm::vec3 tangent{};
    float lightTrail = 0.0f;
};

}  // namespace foreverviewer
