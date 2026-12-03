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
            sunDirection_[0], sunDirection_[1], sunDirection_[2]));
    const glm::vec4 clip = frame.camera.viewProjection * glm::vec4(frame.camera.position + direction * distance, 1);
    if (clip.w >= 0.00001f) {
        const float radius = std::tan(glm::radians(directionalBodyHalfAngle_)) * distance;
        if (CACHED_GETENV("FOREVERVIEWER_TRACE_DIRECTIONAL_BODY") != nullptr)
            std::fprintf(stderr, "directional-body clip=%.9g,%.9g,%.9g,%.9g half=%.9g,%.9g angle=%.9g\n",
                    clip.x, clip.y, clip.z, clip.w,
                    std::abs(frame.camera.projection[0][0]) * radius / clip.w,
                    std::abs(frame.camera.projection[1][1]) * radius / clip.w, directionalBodyHalfAngle_);
        const bool cull = ds.CullEnabled();
        const VkCompareOp depthFunction = ds.DepthCompareOp();
        ds.UseProgram(vehicleFlareProgram_.get());
        ds.Set(directionalBodySlot_, true);
        ds.Set(directionalBodyCenterHalfSlot_, clip.x / clip.w, clip.y / clip.w, std::abs(frame.camera.projection[0][0]) * radius / clip.w, std::abs(frame.camera.projection[1][1]) * radius / clip.w);
        ds.Set(directionalBodyDepthSlot_, clip.z / clip.w);
        ds.Set(vehicleFlareInverseViewportSlot_, 1.0f / frame.width, 1.0f / frame.height);
        ds.Set(vehicleFlareUseLightOccSlot_, false);
        ds.SetTexture(vehicleFlareTextureSlot_, moonFlareTexture_);
        ds.Set(vehicleFlareColorSlot_, 1.0f, 1.0f, 1.0f);
        ds.DepthTest(true);
        ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
        ds.DepthWrite(false);
        ds.CullEnable(false);
        ds.BlendEnable(true);
        ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
        ds.Vertices() = vehicleFlareVertexInput_;
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        ds.Draw(6u);
        ds.Set(directionalBodySlot_, false);
        ds.BlendEnable(false);
        ds.DepthWrite(true);
        ds.DepthCompare(depthFunction);
        if (cull) ds.CullEnable(true);
        ds.UseProgram(program_.get());
    }
}

}  // namespace foreverviewer
