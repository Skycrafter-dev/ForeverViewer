#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace foreverviewer {


// The sun or moon body (light flag 0x20), drawn by RenderZoneElems before
// +415.
void Renderer::DrawDirectionalBody(vk::DrawState &ds, const FrameContext &frame) {
    // RenderZoneElems draws light flag 0x20 here, before +415. This is
    // an alpha-over body at white RGBA, not a query-faded additive flare.
    const float distance = frame.camera.farDistance * 0.95f;
    const glm::vec3 direction = glm::normalize(glm::vec3(
            mood_.sunDirection[0], mood_.sunDirection[1], mood_.sunDirection[2]));
    const glm::vec4 clip = frame.camera.viewProjection * glm::vec4(frame.camera.position + direction * distance, 1);
    if (clip.w >= 0.00001f) {
        const float radius = std::tan(glm::radians(mood_.directionalBodyHalfAngle)) * distance;
        if (CACHED_GETENV("FOREVERVIEWER_TRACE_DIRECTIONAL_BODY") != nullptr)
            std::fprintf(stderr, "directional-body clip=%.9g,%.9g,%.9g,%.9g half=%.9g,%.9g angle=%.9g\n",
                    clip.x, clip.y, clip.z, clip.w,
                    std::abs(frame.camera.projection[0][0]) * radius / clip.w,
                    std::abs(frame.camera.projection[1][1]) * radius / clip.w, mood_.directionalBodyHalfAngle);
        const bool cull = ds.CullEnabled();
        const VkCompareOp depthFunction = ds.DepthCompareOp();
        ds.UseProgram(vehicleFlareProgram_.program.get());
        ds.Set(vehicleFlareProgram_.directionalBodySlot, true);
        ds.Set(vehicleFlareProgram_.directionalBodyCenterHalfSlot, clip.x / clip.w, clip.y / clip.w, std::abs(frame.camera.projection[0][0]) * radius / clip.w, std::abs(frame.camera.projection[1][1]) * radius / clip.w);
        ds.Set(vehicleFlareProgram_.directionalBodyDepthSlot, clip.z / clip.w);
        ds.Set(vehicleFlareProgram_.inverseViewportSlot, 1.0f / frame.width, 1.0f / frame.height);
        ds.Set(vehicleFlareProgram_.useLightOccSlot, false);
        ds.SetTexture(vehicleFlareProgram_.textureSlot, sceneTextures_.moonFlareTexture);
        ds.Set(vehicleFlareProgram_.colorSlot, 1.0f, 1.0f, 1.0f);
        ds.DepthTest(true);
        ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
        ds.DepthWrite(false);
        ds.CullEnable(false);
        ds.BlendEnable(true);
        ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
        ds.Vertices() = vehicleFlare_.vertexInput;
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        ds.Draw(6u);
        ds.Set(vehicleFlareProgram_.directionalBodySlot, false);
        ds.BlendEnable(false);
        ds.DepthWrite(true);
        ds.DepthCompare(depthFunction);
        if (cull) ds.CullEnable(true);
        ds.UseProgram(worldProgram_.program.get());
    }
}

}  // namespace foreverviewer
