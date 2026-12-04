#include "app/viewer/renderer.h"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

// CVisionViewportDx9 (009a99d0): every frame, each flare lamp within its
// flare distance of the camera (and facing it, for spots) adds a reflection:
// six points of a camera-facing quad around its mirror image under the
// ground (half width FlareSize, up
// FlareSize, down FlareSize * k, k = 4 |camera up.y| + 1), each moved along
// its view ray onto the lamp's ground plane (0.25 above the ground under it)
// when that ray meets it ahead, drawn as two quads with projective
// coordinates (u, v, 1) * depth on the viewport's default flare bitmap
// (WhiteFlare1, built-in bitmap 0), colour base *
// intensity * (1 - d^2 / D^2); additive by destination alpha, which only
// the projector receivers' CSpecL programs write (LightReflect * gloss).
void Renderer::ClearLampReflectionMask() {
    if (!lampReflectionProgram_.program) return;
    struct Vertex {
        glm::vec3 position;
        glm::vec4 color;
        glm::vec3 texCoord;
    };
    const Vertex triangle[3] = {{{-1.0f, -1.0f, 0.5f}, {}, {0.5f, 0.5f, 1.0f}},
                                {{3.0f, -1.0f, 0.5f}, {}, {0.5f, 0.5f, 1.0f}},
                                {{-1.0f, 3.0f, 0.5f}, {}, {0.5f, 0.5f, 1.0f}}};
    vk::DrawState &ds = MainState();
    const auto saved = ds.Save();
    const glm::mat4 identity(1.0f);
    ds.UseProgram(lampReflectionProgram_.program.get());
    ds.SetMatrix4(lampReflectionProgram_.viewProjectionSlot, glm::value_ptr(identity), 1, false);
    ds.SetTexture(lampReflectionProgram_.textureSlot, sceneTextures_.defaultFlareTexture);
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    ds.ColorMask(false, false, false, true);
    ds.BlendEnable(true);
    ds.BlendFuncSeparate(VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ZERO);
    ds.DepthTest(false);
    ds.DepthWrite(false);
    ds.CullEnable(false);
    const vk::RingSpan span = ds.Stream(triangle, sizeof triangle);
    ds.Vertices() = geometry_.lampReflectionVertexInput;
    ds.Vertices().Binding(0u, span.buffer, span.offset, sizeof(Vertex));
    ds.Draw(3u);
    ds.Restore(saved);
}

void Renderer::DrawLampReflections(const glm::mat4 &viewProjection, const glm::vec3 &eye, const glm::vec3 &right,
                                   const glm::vec3 &up, const glm::vec3 &forward) {
    if (!lampReflectionProgram_.program || scene_ == nullptr) return;
    struct Vertex {
        glm::vec3 position;
        glm::vec4 color;
        glm::vec3 texCoord;
    };
    std::vector<Vertex> vertices;
    const float k = 4.0f * std::fabs(up.y) + 1.0f;
    for (std::size_t lightIndex = 0u; lightIndex < scene_->lights.size(); ++lightIndex) {
        const auto &light = scene_->lights[lightIndex];
        const float ground = light.reflectionPlaneY;
        // The facing test reads GxLightSpot's flare cone; other light
        // types end before those fields (undefined data, rejected).
        if (light.type != sandbox::PhysicsSandboxRenderLightType::Spot) continue;
        if (light.dynamicVehicle || !light.reflectsOnGround || !light.visible || !(light.flareSize > 0.0f) ||
            !(light.flareMaximumDistance > 0.0f) || (light.nightOnly && !mood_.isNight)) continue;
        // The lamp's mirror image under its ground plane: distance, facing
        // and the quad all use it.
        const glm::vec3 image(light.position.x, 2.0f * ground - light.position.y, light.position.z);
        const glm::vec3 toCamera = eye - image;
        const float distanceSquared = glm::dot(toCamera, toCamera);
        const float limit = light.flareMaximumDistance * light.flareMaximumDistance;
        if (distanceSquared < 1.0e-10f || distanceSquared > limit) continue;
        float falloff = 1.0f - distanceSquared / limit;
        {
            // Facing (mirrored axis): full inside the flare cone, fading to
            // zero at a cone 30 degrees wider.
            const float facing = glm::dot(
                    glm::normalize(glm::vec3(light.direction.x, -light.direction.y, light.direction.z)),
                    toCamera / std::sqrt(distanceSquared));
            const float outer = std::cos(std::min(light.flareAngleDegrees + 30.0f, 360.0f) *
                                         3.14159265f / 360.0f);
            if (facing < outer) continue;
            falloff *= std::min((outer - facing) / (outer - light.flareFacingCosine), 1.0f);
        }
        const glm::vec4 color(light.baseColor.x * light.intensity * falloff,
                              light.baseColor.y * light.intensity * falloff,
                              light.baseColor.z * light.intensity * falloff, 0.0f);
        const float size = light.flareSize;
        const float plane = ground + 0.25f;
        std::array<glm::vec3, 6> points{};
        const float ys[3] = {-size * k, 0.0f, size};
        for (int row = 0; row < 3; ++row) {
            for (int side = 0; side < 2; ++side) {
                glm::vec3 point = image + right * (side == 0 ? -size : size) + up * ys[row];
                glm::vec3 direction = point - eye;
                const float length2 = glm::dot(direction, direction);
                if (length2 > 1.0e-10f) direction /= std::sqrt(length2);
                if (std::fabs(direction.y) > 1.0e-6f) {
                    const float t = -(eye.y - plane) / direction.y;
                    if (t >= 1.0e-5f) point = eye + direction * t;
                }
                points[static_cast<std::size_t>(row * 2 + side)] = point;
            }
        }
        for (int quad = 0; quad < 2; ++quad) {
            const float v0 = 0.5f * static_cast<float>(quad), v1 = v0 + 0.5f;
            Vertex corner[4];
            for (int c = 0; c < 4; ++c) {
                const glm::vec3 &point = points[static_cast<std::size_t>(quad * 2 + c)];
                const float depth = glm::dot(point - eye, forward);
                corner[c].position = point;
                corner[c].color = color;
                corner[c].texCoord = glm::vec3((c & 1) ? 1.0f : 0.0f, c < 2 ? v0 : v1, 1.0f) * depth;
            }
            for (const int c : {0, 1, 2, 2, 1, 3}) vertices.push_back(corner[c]);
        }
    }
    if (vertices.empty()) return;
    vk::DrawState &ds = MainState();
    const auto saved = ds.Save();
    ds.UseProgram(lampReflectionProgram_.program.get());
    ds.SetMatrix4(lampReflectionProgram_.viewProjectionSlot, glm::value_ptr(viewProjection), 1, false);
    ds.SetTexture(lampReflectionProgram_.textureSlot, sceneTextures_.defaultFlareTexture);
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    ds.BlendEnable(true);
    ds.BlendFuncSeparate(VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE);
    ds.DepthTest(true);
    ds.DepthWrite(false);
    ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    ds.CullEnable(false);
    const vk::RingSpan span = ds.Stream(vertices.data(), vertices.size() * sizeof(Vertex));
    ds.Vertices() = geometry_.lampReflectionVertexInput;
    ds.Vertices().Binding(0u, span.buffer, span.offset, sizeof(Vertex));
    ds.Draw(static_cast<std::uint32_t>(vertices.size()));
    ds.Restore(saved);
}

}  // namespace foreverviewer
