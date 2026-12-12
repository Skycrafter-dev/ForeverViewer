#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/renderer_flares.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/vehicle_flare_composition.h"
#include "app/viewer/vehicle_particle_sprite.h"

#include <glm/gtc/type_ptr.hpp>

#include <array>
#include <cstdio>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

// The particles, the vehicle marks and the flares that draw into the scene
// color, then the fog over it: returns the fogged scene.
vk::TextureId Renderer::DrawParticlesAndFog(vk::DrawState &ds, const FrameContext &frame, const FlareFrame &flareFrame,
                                            bool deferStandardParticles, bool deferVehicleMarks) {
    if (flareFrame.values.flareColorTarget == VehicleFlareColorTarget::SceneColor) {
        DrawFlares(flareFrame);
    }
    ds.DepthWrite(true);

    ds.DepthTest(false);
    ds.CullEnable(false);
    ds.BlendEnable(false);
    ds.Vertices() = geometry_.skyVertexInput;
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    vk::TextureId foggedSceneTexture = targets_.sceneColorTexture;
    const vk::PassTarget fogTarget = TextureTarget(*gpu_, targets_.fogTexture, targets_.backgroundDepthTexture);
    if (scene_->fog.has_value()) {
        const sandbox::PhysicsSandboxRenderFog &fog = *scene_->fog;
        const int fogMode = static_cast<int>((fog.flags >> 1u) & 3u);
        if (fogMode != 0) {
            float fogStart = fog.start;
            float fogEnd = fog.end;
            float fogDensity = fog.density;
            if ((fog.flags & 8u) == 0u) {
                fogStart *= frame.camera.farDistance;
                fogEnd *= frame.camera.farDistance;
                fogDensity /= frame.camera.farDistance;
            }
            gpu_->SetTarget(fogTarget);
            ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(frame.width), static_cast<float>(frame.height));
            ds.UseProgram(fogProgram_.program.get());
            ds.SetTexture(fogProgram_.sceneTextureSlot, targets_.sceneColorTexture);
            ds.SetTexture(fogProgram_.depthTextureSlot, targets_.sceneDepthTexture);
            ds.Set(fogProgram_.nearFarSlot, frame.camera.nearDistance, frame.camera.farDistance);
            ds.Set(fogProgram_.rangeDensitySlot, fogStart, fogEnd, fogDensity);
            ds.SetFloats(fogProgram_.colorSlot, frame.fog.packedColor.data(), 3u, 1);
            // Linear world fog already ran before each RGBA8 material store.
            // Keep this copy boundary for the fog-disabled particle groups.
            ds.Set(fogProgram_.modeSlot, frame.fog.worldEnabled ? 0 : fogMode);
            ds.Draw(3u);
            foggedSceneTexture = targets_.fogTexture;
            if (CACHED_GETENV("FOREVERVIEWER_FOG_DIAGNOSTICS") != nullptr) {
                static bool reportedFog = false;
                if (!reportedFog) {
                    reportedFog = true;
                    std::fprintf(stderr,
                                 "[fog] render color=%g,%g,%g "
                                 "start=%g end=%g density=%g mode=%d "
                                 "flags=0x%08x far=%g\n",
                                 fog.color.x, fog.color.y, fog.color.z,
                                 fogStart, fogEnd, fogDensity, fogMode,
                                 fog.flags, frame.camera.farDistance);
                }
            }
        }
    }
    if (deferVehicleMarks || deferStandardParticles) {
        // Resolve weather fog before native particle groups whose captured
        // fixed-function state disables it. Their simulation still advances
        // at the original pre-receiver presentation boundary above.
        gpu_->SetTarget(fogTarget);
        ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(frame.width), static_cast<float>(frame.height));
        ds.DepthTest(true);
        ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
        ds.DepthWrite(false);
        const glm::vec3 particleFogColor{
                frame.fog.packedColor[0], frame.fog.packedColor[1], frame.fog.packedColor[2]};
        if (deferVehicleMarks) {
            // The game draws them before the alpha-tested opaque geometry,
            // which covers them: not on its pixels.
            ds.Stencil(true);
            ds.StencilWriteMask(0u);
            ds.StencilFunction(VK_COMPARE_OP_NOT_EQUAL, AlphaTestedOpaqueStencilBit, AlphaTestedOpaqueStencilBit);
            ds.StencilOperation(VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP);
            DrawVehicleParticles(
                    frame.effectsState,
                    glm::value_ptr(frame.camera.viewProjection),
                    glm::value_ptr(frame.camera.right),
                    glm::value_ptr(frame.camera.up),
                    glm::value_ptr(frame.camera.position),
                    frame.particleEmitterState,
                    VehicleParticleRenderPass::BeforeDirectionalReceiver,
                    true, false, glm::value_ptr(particleFogColor));
            ds.StencilWriteMask(0xffu);
            ds.Stencil(false);
        }
        if (deferStandardParticles) {
            DrawVehicleParticles(
                    frame.effectsState,
                    glm::value_ptr(frame.raceVehicleCamera != nullptr
                                           ? frame.vehicleCamera.viewProjection
                                           : frame.camera.viewProjection),
                    glm::value_ptr(frame.vehicleCamera.right),
                    glm::value_ptr(frame.vehicleCamera.up),
                    glm::value_ptr(frame.vehicleCamera.position),
                    frame.particleEmitterState,
                    VehicleParticleRenderPass::StandardOnly, true,
                    NativeD3D9FixedFunctionFogEnabled(
                            NativeVehicleSmokeFixedFunctionStateDword2),
                    glm::value_ptr(particleFogColor));
        }
        ds.DepthWrite(true);
        foggedSceneTexture = targets_.fogTexture;
    }
    if (flareFrame.values.flareColorTarget == VehicleFlareColorTarget::FogResolvedColor) {
        // D3D9 applies fixed-function fog to scene fragments as they are
        // written, then CDx9Flare adds its sprites to that resolved color.
        gpu_->SetTarget(fogTarget);
        DrawFlares(flareFrame);
        ds.DepthTest(false);
        ds.CullEnable(false);
        ds.BlendEnable(false);
    }
    return foggedSceneTexture;
}

}  // namespace foreverviewer
