#include "app/viewer/vehicle/car_hologram.h"

#include "app/viewer/renderer_shared.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

void BuildCarHologram(const sandbox::PhysicsSandboxRenderScene &scene,
                      std::vector<RaceHologramOverlay::Vertex> &vertices,
                      std::vector<std::uint32_t> &indices) {
    const auto driven = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
        return instance.dynamicVehicle && instance.dynamicVehicleIndex == 0u &&
               instance.visible && instance.meshIndex < scene.meshes.size() &&
               !scene.meshes[instance.meshIndex].sprite;
    };
    std::uint32_t detail = UINT32_MAX;
    for (const auto &instance : scene.instances) {
        if (driven(instance)) detail = std::min(detail, instance.lodLevel);
    }
    for (const auto &instance : scene.instances) {
        if (!driven(instance) || instance.lodLevel != detail) continue;
        const auto &mesh = scene.meshes[instance.meshIndex];
        const glm::mat4 model = ToMatrix(instance.worldTransform);
        const glm::mat3 normals = glm::transpose(glm::inverse(glm::mat3(model)));
        const auto base = static_cast<std::uint32_t>(vertices.size());
        for (const auto &vertex : mesh.vertices) {
            const glm::vec3 position = glm::vec3(
                    model * glm::vec4(vertex.position.x, vertex.position.y,
                                      vertex.position.z, 1.0f));
            glm::vec3 normal = normals * glm::vec3(vertex.normal.x,
                                                   vertex.normal.y,
                                                   vertex.normal.z);
            const float length = glm::length(normal);
            normal = length > 1e-6f ? normal / length : glm::vec3(0.0f, 1.0f, 0.0f);
            vertices.push_back({{position.x, position.y, position.z},
                                {normal.x, normal.y, normal.z},
                                {0.0f, 0.0f}});
        }
        for (const std::uint32_t index : mesh.indices) {
            if (index < mesh.vertices.size()) indices.push_back(base + index);
        }
        // A partial last triangle would shift every later one.
        indices.resize(indices.size() - indices.size() % 3u);
    }
}

}  // namespace foreverviewer
