#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/instance_poses.h"
#include "app/viewer/post/scene_fx.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"

namespace foreverviewer {


// The frame's last steps: the SceneFx result onto the presentation target,
// then the race holograms, the race path, the HUD and the debug overlay.
void Renderer::DrawFinalComposite(vk::DrawState &ds, const FrameContext &frame, const SceneFxOutput &sceneFx) {
    // The final composite targets the window back buffer, the headless
    // presentation framebuffer, or the embedding caller's framebuffer
    // (member is 0 windowed).
    gpu_->SetTarget(PresentationTarget());
    // DXVK's final compatibility blit decodes the gamma-space race target in
    // its shader and writes it through an sRGB swapchain view. The two
    // conversions cancel: a traced 0.541 race pixel is 0.254 in shader output
    // and 0.541 again in the attachment. Our final shader copies the
    // gamma-space target into a UNORM image directly.
    ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(frame.width), static_cast<float>(frame.height));
    ds.DepthTest(false);
    ds.CullEnable(false);
    ds.BlendEnable(false);
    ds.UseProgram(postProgram_.program.get());
    ds.SetTexture(postProgram_.sceneTextureSlot, sceneFx.colorsComposite ? targets_.colorsTexture : sceneFx.texture);
    ds.SetTexture(postProgram_.depthTextureSlot, targets_.sceneDepthTexture);
    ds.Set(postProgram_.texelSizeSlot, 1.0f / frame.width, 1.0f / frame.height);
    ds.Set(postProgram_.nearFarSlot, frame.camera.nearDistance, frame.camera.farDistance);
    ds.Set(postProgram_.effectsEnabledSlot, false);
    ds.Vertices() = geometry_.skyVertexInput;
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    ds.Draw(3u);

    lastFrame_.viewProjection = frame.camera.projection * frame.camera.view;
    lastFrame_.size = {static_cast<float>(frame.width), static_cast<float>(frame.height)};
    lastFrame_.eye = glm::vec3(glm::inverse(frame.camera.view)[3]);
    {
        // The cars shown hide the overlays behind them.
        std::vector<RaceHologramOverlay::CarPose> cars;
        if (vehicle_.localVehicleVisible) {
            cars.push_back({glm::vec3(frame.state.car.position.x,
                                      frame.state.car.position.y,
                                      frame.state.car.position.z),
                            glm::quat(frame.state.car.rotationW,
                                      frame.state.car.rotationX,
                                      frame.state.car.rotationY,
                                      frame.state.car.rotationZ)});
        }
        if (frame.poses.Ghost().present) cars.push_back({frame.poses.Ghost().position, frame.poses.Ghost().rotation});
        raceHolograms_.DrawCarMask(frame.camera.projection * frame.camera.view, cars, frame.width, frame.height);
    }
    racePath_.Draw(frame.camera.view, frame.camera.projection, targets_.sceneDepthTexture,
                   raceHolograms_.CarMaskTexture(), frame.camera.nearDistance, frame.camera.farDistance,
                   frame.width, frame.height);
    raceHolograms_.Draw(frame.camera.view, frame.camera.projection, targets_.sceneDepthTexture, frame.camera.nearDistance,
                        frame.camera.farDistance, frame.width, frame.height);
    mediaTriangles_.Draw(false, frame.camera.projection * frame.camera.view, targets_.sceneDepthTexture,
                         frame.camera.nearDistance, frame.camera.farDistance, frame.width, frame.height);
    if (hud_.enabled &&
        !frame.diagnostics.instanceIds &&
        CACHED_GETENV("FOREVERVIEWER_NO_HUD") == nullptr) {
        DrawHud(frame.state, frame.width, frame.height);
    }
    mediaTriangles_.Draw(true, glm::mat4(1.0f), targets_.sceneDepthTexture, frame.camera.nearDistance,
                         frame.camera.farDistance, frame.width, frame.height);
    overlayCar_.reset();
    if (vehicle_.localVehicleVisible)
        overlayCar_ = glm::vec3(frame.state.car.position.x, frame.state.car.position.y, frame.state.car.position.z);
    DrawOverlays(frame.width, frame.height);
    host_.debugOverlay.Draw(ds, frame.width, frame.height);
}

}  // namespace foreverviewer
