#include "app/viewer/game_programs.h"
#include "app/viewer/game_batch.h"
#include "app/viewer/authored_stream_pull.h"
#include "app/viewer/draw/instance_recording.h"
#include "app/viewer/draw/world_vertex_layout.h"
#include "app/viewer/draw_profile.h"
#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_clock.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/frame_scheduler.h"
#include "app/viewer/frame/instance_poses.h"
#include "app/viewer/frame/instance_visibility.h"
#include "app/viewer/frame/mip_selection.h"
#include "app/viewer/frame/sub_visual_animation.h"
#include "app/viewer/hud_timer.h"
#include "app/viewer/instance_derived_values.h"
#include "app/viewer/native_camera_projection.h"
#include "app/viewer/native_cloud_light_occ.h"
#include "app/viewer/native_screen_texture.h"
#include "app/viewer/native_shader_uv.h"
#include "app/viewer/native_visual_projection.h"
#include "app/viewer/native_water_eye.h"
#include "app/viewer/native_world_specular.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/renderer_vehicle_shadows.h"
#include "app/viewer/renderer_water_capture.h"
#include "app/viewer/standalone_lightmap_baker.h"
#include "app/viewer/vdep_fence.h"
#include "app/viewer/world_fog.h"
#include "app/viewer/world_light_binding.h"
#include "app/viewer/world_packets.h"

#include <mutex>
#include <map>
#include <chrono>
#include <dlfcn.h>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <optional>
#include <type_traits>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <unordered_map>
#include <unordered_set>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

namespace {

// Ends a world-packet capture however the draw returns.
struct PacketCaptureScope {
    vk::DrawState &state;
    ~PacketCaptureScope() {
        state.Capture(nullptr);
        dynamicsCapture = nullptr;
    }
};

}  // namespace

InstanceRecording::~InstanceRecording() {
    // FOREVERVIEWER_PACKET_STATS: the replayed and captured instances of
    // every 120th frame.
    static std::atomic<std::uint64_t> frames{0u}, replayed{0u}, captured{0u};
    if (PacketStats()) {
        replayed += packetsReplayed.load();
        captured += packetsCaptured.load();
        if (frames++ % 400u == 0u)
            std::fprintf(stderr, "packets: replayed %llu captured %llu\n",
                         static_cast<unsigned long long>(replayed.exchange(0)),
                         static_cast<unsigned long long>(captured.exchange(0)));
    }
}

// This frame's values of a captured instance's dynamic inputs, as
// drawInstanceWith makes them; false when the packet no longer fits
// the frame (its instance must be captured again).
bool Renderer::EvaluateInstanceDynamics(const FrameContext &frame, const WorldPacket &packet, WorldDynamicValues &out) {
    using V = WorldDynamicValues;
    // The packet's own inputs first; the others only where a value needs them.
    const InstanceReplayInputs &hot = packet.hot;
    const InstanceDynamics &in = *packet.inputs;
    const auto &instance = scene_->instances[hot.instanceIndex];
    const std::size_t instanceIndex = hot.instanceIndex;
    const glm::mat4 &model = hot.model;
    const std::uint32_t set = hot.set;
    const int visualCoordinates = hot.visualCoordinates;
    const std::uint32_t requirements = hot.requirements;
    out.set = set;
    if ((set & V::GameRegisters) != 0u) {
        // (A packed object's member: drawn as captured only when its list
        // chose the same; else captured again.)
        if (in.game && in.game->packedGroup >= 0) {
            const auto group = static_cast<std::size_t>(in.game->packedGroup);
            if (group >= packedDraws_.whole.size()) return false;
            const bool whole = packedDraws_.whole[group] == packedDraws_.list && packedDraws_.leader[group] == instanceIndex;
            if (whole != in.game->packedWhole) return false;
            if (whole) packedDraws_.drawn[group].store(packedDraws_.list, std::memory_order_relaxed);
        }
        const bool capture = frame.pass.water.capture != nullptr && frame.pass.water.viewProjection != nullptr;
        if (!in.game || !GameDynamicWords(*in.game, instance, frame, instanceIndex, hot.model, capture, out.gameWords))
            return false;
    }
    const auto copyMatrix = [](const glm::mat4 &matrix, std::array<float, 16> &to) {
        std::memcpy(to.data(), glm::value_ptr(matrix), sizeof(float) * 16u);
    };
    const auto storeVector = [](const glm::vec3 &vector, std::array<float, 3> &to) {
        to = {vector.x, vector.y, vector.z};
    };
    const glm::mat4 &instanceView = frame.pass.water.viewProjection != nullptr ? *frame.pass.water.view : frame.camera.view;
    glm::mat4 instanceViewProjection = frame.pass.water.viewProjection != nullptr ? *frame.pass.water.viewProjection
            : frame.pass.vdepCapture ? frame.vdepViewProjection : frame.camera.viewProjection;
    if (NativeShaderProjection::OverridesDepth(requirements)) {
        const glm::mat4 &instanceProjection = frame.pass.water.viewProjection != nullptr
                ? frame.pass.water.capture->projection : frame.pass.vdepCapture ? frame.vdepProjection : frame.camera.projection;
        instanceViewProjection = NativeShaderOpenGlProjection(instanceProjection, requirements) * instanceView;
    }
    if ((set & V::ViewProjection) != 0u) copyMatrix(instanceViewProjection, out.viewProjection);
    if ((set & (V::VisualProjection | V::FogPlane | V::WaterScreenProjection)) != 0u) {
        const auto &instanceNativeProjection = frame.pass.water.viewProjection != nullptr
                ? frame.pass.water.capture->nativeProjection : frame.pass.vdepCapture ? frame.nativeVdepProjection : frame.camera.nativeProjection;
        const bool preparedSprite = hot.preparedSprite;
        const bool packedLowQualitySprite = hot.packedLowQualitySprite;
        auto visualModelView = preparedSprite || visualCoordinates != 0
                ? (visualCoordinates == 2 || packedLowQualitySprite ? NativeVisualViewPose(instanceView)
                   : visualCoordinates == 3 ? NativeVisualTransform::Compose(
                             *worldPacked_.positionFrames[instanceIndex], NativeVisualViewPose(instanceView))
                   : frame.poses.ModelView(instance, model, NativeVisualViewPose(instanceView)))
                : NativeVisualTransform::Pose{};
        const bool nativeScenePass = frame.pass.mainSceneColor || frame.pass.water.viewProjection != nullptr;
        if (nativeScenePass && instance.staticVisionCorpus && instance.highMipVisualPose &&
                instance.renderLayer == sandbox::PhysicsSandboxRenderLayer::World &&
                !packedLowQualitySprite && (preparedSprite || visualCoordinates == 1)) {
            const auto &pose = *instance.highMipVisualPose;
            visualModelView = NativeVisualTransform::Compose(
                    NativeVisualWorldPose(ToMatrix(pose.parentTransform)), NativeVisualViewPose(instanceView));
            for (const auto &local : pose.localTransforms) {
                visualModelView = NativeVisualTransform::Compose(
                        NativeVisualWorldPose(ToMatrix(local)), visualModelView);
            }
        }
        const glm::mat4 modelViewProjection = visualCoordinates != 0
                ? NativeVisualClipMatrix(instanceNativeProjection, visualModelView, requirements)
                : instanceViewProjection * model;
        if ((set & V::VisualProjection) != 0u) copyMatrix(modelViewProjection, out.visualProjection);
        if ((set & V::WaterScreenProjection) != 0u) {
            NativeScreenTextureRows rows{};
            if (const auto *bitmap = in.screenBitmap) {
                const auto visualProjection = NativeVisualTransform::Project(visualModelView,
                        NativeShaderProjection::ApplyDepth(instanceNativeProjection, requirements));
                rows = NativeScreenTextureProjection(visualProjection,
                        bitmap->fileGenIntegerParameters[0], bitmap->fileGenIntegerParameters[1],
                        1u, NativeBitmapOrigin(bitmap->archivedFlags54.value_or(0u), true),
                        bitmap->textureCoordinateTransform);
            }
            std::memcpy(out.waterScreenProjection.data(), rows[0].data(), sizeof(float) * 12u);
        }
        if ((set & V::FogPlane) != 0u) {
            out.fogPlane = NativeWorldFogPlane(
                    {modelViewProjection[0][3], modelViewProjection[1][3],
                     modelViewProjection[2][3], modelViewProjection[3][3]},
                    frame.fog.start, frame.fog.end);
        }
    }
    const glm::vec3 instanceCameraPosition = frame.pass.water.cameraPosition != nullptr
            ? *frame.pass.water.cameraPosition : frame.camera.position;
    if ((set & V::CameraPosition) != 0u) storeVector(instanceCameraPosition, out.cameraPosition);
    if ((set & V::TerrainUvRows) != 0u) {
        const auto eye = MakeNativeWaterEyeContext(in.terrainWorld, instanceCameraPosition).eyeInVisual;
        std::array<std::array<float, 4>, 8> rows{};
        for (std::size_t layer = 0; layer < in.terrainLayerCount; ++layer) {
            const auto &bitmap = *in.terrainBitmaps[layer];
            const auto address = NativeWorldSamplerAddress(
                    bitmap.archivedSamplerFlags, bitmap.archivedFlags4c);
            const auto flags = (bitmap.archivedSamplerFlags & ~0x78u) |
                    (address[0] << 3u) | (address[1] << 5u);
            const auto pair = NativeTerrainUvRows(in.terrainWorld, bitmap.textureCoordinateTransform,
                    {eye.x, eye.y, eye.z}, flags);
            rows[layer * 2] = pair[0];
            rows[layer * 2 + 1] = pair[1];
        }
        std::memcpy(out.terrainUvRows.data(), rows[0].data(), sizeof(float) * 32u);
    }
    if ((set & V::BayEye) != 0u) {
        storeVector(MakeNativeWaterEyeContext(in.bayWorld, instanceCameraPosition).eyeInVisual, out.bayEye);
    }
    if ((set & V::TunnelEye) != 0u) {
        const auto world = NativeVisualWorldPose(glm::mat4(1.0f));
        storeVector(MakeNativeWaterEyeContext(world, instanceCameraPosition).eyeInVisual, out.tunnelEye);
    }
    if ((set & V::WaterEye) != 0u) {
        storeVector(MakeNativeWaterEyeContext(in.waterWorld, instanceCameraPosition).eyeInVisual, out.waterEye);
    }
    if ((set & V::Specular) != 0u) {
        const NativeWorldSpecularFrame &specularFrame = instanceDerived_->SpecularFrame(
                instanceIndex, in.worldSpaceSpecular ? glm::mat4(1.0f) : model, frame.specularLightRotation);
        storeVector(NativeWorldSpecularEye(specularFrame, instanceCameraPosition), out.specularEye);
        storeVector(specularFrame.lightDirectionInVisual, out.specularLightDirection);
        std::memcpy(out.specularVisualToLight.data(), glm::value_ptr(specularFrame.visualToLight), sizeof(float) * 9u);
    }
    if ((set & V::VDepViewProjection) != 0u) copyMatrix(frame.vdepViewProjection, out.vdepViewProjection);
    if ((set & V::CloudUvRows) != 0u) {
        const auto &cloudUv = materials_.cloudUvCaches[instance.materialIndex].Value();
        if (!cloudUv) return false;
        const auto rows = NativeProjectedCloudUvRows(in.cloudWorld, *cloudUv);
        std::memcpy(out.cloudUvRows.data(), rows[0].data(), sizeof(float) * 8u);
    }
    if ((set & V::CloudLightOccProjection) != 0u) {
        if (!frame.cloudLightOccWorldProjection) return false;
        if (!in.nativeCloudLightOcc) {
            copyMatrix(frame.legacyCloudLightOccProjection, out.cloudLightOccProjection);
            out.cloudLightOccTransposed = false;
        } else {
            const auto rows = NativeCloudLightOcc::ProjectionRows(in.cloudLightOccWorld, *frame.cloudLightOccWorldProjection);
            std::array<float, 16> projection{};
            std::copy(rows[0].begin(), rows[0].end(), projection.begin());
            std::copy(rows[1].begin(), rows[1].end(), projection.begin() + 4);
            std::copy(rows[2].begin(), rows[2].end(), projection.begin() + 12);
            out.cloudLightOccProjection = projection;
            out.cloudLightOccTransposed = true;
        }
    }
    if ((set & V::CloudPhase) != 0u) {
        constexpr float CoastRoadCloudInitialPhase = 0.406f;
        out.cloudPhase = in.coastRoadCloudPhase
                ? std::fmod(CoastRoadCloudInitialPhase +
                                    0.001f * static_cast<float>(std::max(frame.state.racePresentationTimeMs, 0)),
                            1.0f)
                : frame.cloudPhase;
    }
    if ((set & (V::WaterReflectionProjection | V::WaterRefractionProjection)) != 0u) {
        const auto &captures = frame.materialWaterCaptures[instance.materialIndex];
        if (((set & V::WaterReflectionProjection) != 0u) != (captures[0] != nullptr) ||
            ((set & V::WaterRefractionProjection) != 0u) != (captures[1] != nullptr)) {
            return false;
        }
        if (captures[0] != nullptr) std::memcpy(out.waterReflectionProjection.data(), captures[0]->coordinates.data(), sizeof(float) * 12u);
        if (captures[1] != nullptr) std::memcpy(out.waterRefractionProjection.data(), captures[1]->coordinates.data(), sizeof(float) * 12u);
    }
    if ((set & V::MaterialAnimation) != 0u) {
        auto materialAnimation = BaySignAnimationWithPeriod(hot.signPeriod, shaderFunctionAdapterTimeMs_);
        if (hot.materialMode == 59) materialAnimation[0] = NativeStadiumStartLightPhase(frame.state.racePresentationTimeMs);
        out.materialAnimation = {materialAnimation[0], materialAnimation[1]};
    }
    if ((set & V::SubVisual) != 0u) {
        const auto &sub = in.subVisual;
        std::uint32_t subVisualFrame = 0u;
        SubVisualAt(frame.times.subVisualTimeSeconds, sub.initialPhase, sub.period, sub.frames, subVisualFrame, out.subVisualWeight);
        out.subVisualOffset = static_cast<std::int32_t>(subVisualFrame * sub.vertices) -
                static_cast<std::int32_t>(sub.capturedFrame * sub.vertices);
    }
    if ((set & V::SlotEye) != 0u) storeVector(glm::vec3(in.inverseModel * glm::vec4(frame.camera.position, 1.0f)), out.slotEye);
    if ((set & V::VDepTreeMipMaxZ) != 0u) {
        out.vdepTreeMipMaxZ = foreverviewer::NativeVDepMipMaximum(instance.lodFarDistance, frame.mips.projectionFactor);
    }
    if ((set & V::TreeMipAlpha) != 0u) {
        // (The captured source and freshness only.)
        if (frame.visibility.TreeMipFromMain(in.treeMipSelector) != in.treeMipMain) return false;
        const std::optional<float> alpha = frame.visibility.TreeMipAlpha(in.treeMipSelector, in.treeMipMain);
        if (alpha.has_value() != in.treeMipFresh) return false;
        out.treeMipAlpha = alpha ? *alpha : 1.0f;
    }
    return true;
}

// Sets a replayed draw's dynamic values, as drawInstanceWith does.
// ds: a vk::DrawState, or a vk::RecordWriter writing a record.
template <typename Target>
void Renderer::ApplyInstanceDynamics(Target &ds, const WorldDynamicValues &values) const {
    using V = WorldDynamicValues;
    const std::uint32_t set = values.set;
    if ((set & V::ViewProjection) != 0u) ds.SetMatrix4(worldProgram_.viewProjectionSlot, values.viewProjection.data(), 1, false);
    if ((set & V::VisualProjection) != 0u) ds.SetMatrix4(worldProgram_.visualProjectionSlot, values.visualProjection.data(), 1, false);
    if ((set & V::WaterScreenProjection) != 0u) ds.SetFloats(worldProgram_.waterScreenProjectionSlot, values.waterScreenProjection.data(), 4u, 3);
    if ((set & V::FogPlane) != 0u) ds.SetFloats(worldProgram_.nativeFogPlaneSlot, values.fogPlane.data(), 4u, 1);
    if ((set & V::CameraPosition) != 0u) ds.SetFloats(worldProgram_.cameraPositionSlot, values.cameraPosition.data(), 3u, 1);
    if ((set & V::TerrainUvRows) != 0u) ds.SetFloats(worldProgram_.terrainUvRowsSlot, values.terrainUvRows.data(), 4u, 8);
    if ((set & V::BayEye) != 0u) ds.SetFloats(worldProgram_.bayEyeInVisualSlot, values.bayEye.data(), 3u, 1);
    if ((set & V::TunnelEye) != 0u) ds.SetFloats(worldProgram_.tunnelEyeVisualSlot, values.tunnelEye.data(), 3u, 1);
    if ((set & V::WaterEye) != 0u) ds.SetFloats(worldProgram_.waterEyeInVisualSlot, values.waterEye.data(), 3u, 1);
    if ((set & V::Specular) != 0u) {
        ds.SetFloats(worldProgram_.specularEyeVisualSlot, values.specularEye.data(), 3u, 1);
        ds.SetFloats(worldProgram_.specularLightDirectionVisualSlot, values.specularLightDirection.data(), 3u, 1);
        ds.SetMatrix3(worldProgram_.specularVisualToLightSlot, values.specularVisualToLight.data(), 1, false);
    }
    if ((set & V::VDepViewProjection) != 0u) ds.SetMatrix4(worldProgram_.vdepViewProjectionSlot, values.vdepViewProjection.data(), 1, false);
    if ((set & V::CloudUvRows) != 0u) ds.SetFloats(worldProgram_.cloudUvRowsSlot, values.cloudUvRows.data(), 4u, 2);
    if ((set & V::CloudLightOccProjection) != 0u) {
        ds.SetMatrix4(worldProgram_.cloudLightOccProjectionSlot, values.cloudLightOccProjection.data(), 1,
                      values.cloudLightOccTransposed);
    }
    if ((set & V::CloudPhase) != 0u) ds.Set(worldProgram_.cloudPhaseSlot, values.cloudPhase);
    if ((set & V::WaterReflectionProjection) != 0u) {
        ds.SetFloats(worldProgram_.waterReflectionProjectionSlot, values.waterReflectionProjection.data(), 4u, 3);
    }
    if ((set & V::WaterRefractionProjection) != 0u) {
        ds.SetFloats(worldProgram_.waterRefractionProjectionSlot, values.waterRefractionProjection.data(), 4u, 3);
    }
    if ((set & V::MaterialAnimation) != 0u) ds.SetFloats(worldProgram_.materialAnimationSlot, values.materialAnimation.data(), 2u, 1);
    if ((set & V::SubVisual) != 0u) ds.Set(worldProgram_.subVisualWeightSlot, values.subVisualWeight);
    if ((set & V::SlotEye) != 0u) ds.SetFloats(worldProgram_.vdepEyeVisualSlot, values.slotEye.data(), 3u, 1);
    if ((set & V::VDepTreeMipMaxZ) != 0u) ds.Set(worldProgram_.vdepTreeMipMaxZSlot, values.vdepTreeMipMaxZ);
    if ((set & V::TreeMipAlpha) != 0u) ds.Set(worldProgram_.transTreeMipAlphaSlot, values.treeMipAlpha);
}
template void Renderer::ApplyInstanceDynamics(vk::DrawState &, const WorldDynamicValues &) const;
template void Renderer::ApplyInstanceDynamics(vk::RecordWriter &, const WorldDynamicValues &) const;

// A game program draw's per-frame built-ins (GameRegisters), the `draw`th
// of the instance's.
template <typename Target>
void Renderer::ApplyGameDynamics(Target &ds, const WorldDynamicValues &values, const GameSlotEntry &game,
                                 std::size_t draw) const {
    if (draw >= game.adds.size()) return;
    // (A replayed draw keeps the pass's storage buffers: its program's
    // buffer table is bound here, see VertexFetchFunction.)
    if constexpr (std::is_same_v<Target, vk::DrawState>) {
        if (const vk::Program *program = ds.CurrentProgram()) {
            const int binding = program->BlockBinding(VertexFetchTableBlock);
            if (binding >= 0)
                ds.StorageBuffer(static_cast<std::uint32_t>(binding), gpu_->BufferTable(), 0u, gpu_->BufferTableBytes());
        }
    }
    std::size_t first = 0u;
    for (std::size_t index = 0; index < draw; ++index)
        for (const auto &dynamic : game.adds[index].dynamics) first += 4u * dynamic.count;
    for (const auto &dynamic : game.adds[draw].dynamics) {
        const auto *words = reinterpret_cast<const float *>(values.gameWords.data() + first + dynamic.unit);
        ds.SetFloats(dynamic.uniform, words, 4u, dynamic.count, dynamic.element);
    }
}
template void Renderer::ApplyGameDynamics(vk::DrawState &, const WorldDynamicValues &, const GameSlotEntry &,
                                          std::size_t) const;
template void Renderer::ApplyGameDynamics(vk::RecordWriter &, const WorldDynamicValues &, const GameSlotEntry &,
                                          std::size_t) const;

bool Renderer::DrawNeedsFrameThread(const FrameContext &frame, const sandbox::PhysicsSandboxRenderInstance &instance) const {
static const bool vehicleDrawsOnFrameThread =
        std::getenv("FOREVERVIEWER_VEHICLE_DRAWS_ON_FRAME_THREAD") != nullptr;
    if (instance.dynamicVehicle && vehicleDrawsOnFrameThread) return true;
    // Authored shaders draw in the scene's color pass (not in captures,
    // fog, headlight or deferred pre-passes): elsewhere their materials
    // take the world program, drawn anywhere.
    // The pre-pass and the water fog pass through the game's programs draw
    // every instance on it.
    static const bool authoredWorld = GamePrograms();
    // (The fog passes are made by the first fog draw.)
    if (frame.pass.water.fogPass && authoredWorld && !water_.fogPassesTried) return true;
    if (!(frame.pass.mainSceneColor || frame.pass.water.capture != nullptr) || headlightPassActive_ ||
            deferred_.prepassActive)
        return false;
    const std::uint8_t needs = instance.materialIndex < materials_.drawsOnFrameThread.size()
            ? materials_.drawsOnFrameThread[instance.materialIndex] : 0u;
    // Vehicles take the authored passes only with the game's programs.
    return (instance.dynamicVehicle && !authoredWorld ? needs & 1u : needs) != 0u;
}

// Per window key met this frame, how many windows had it (few keys: a list,
// kept from frame to frame).
std::uint32_t Renderer::NextWindowOrdinal(std::uint64_t key) {
    for (auto &[seen, count] : packetCache_.packetWindowOrdinals) {
        if (seen == key) return count++;
    }
    packetCache_.packetWindowOrdinals.emplace_back(key, 1u);
    return 0u;
}

// (`identity`: a window drawn once a frame, told apart by it rather
// than by its order: other windows of its key may come before it in
// some frames, not in others.)
std::vector<WorldPacket> *Renderer::WindowPackets(const FrameContext &frame,
                                                const vk::DrawState &main, const void *identity) {
    if (!frame.recording.packetsUsable || frame.pass.water.stencilMask) return nullptr;
    std::uint64_t key = 0xcbf29ce484222325ull;
    const auto mix = [&](std::uint64_t word) { key = (key ^ word) * 0x100000001b3ull; };
    const auto bits = [](float value) {
        std::uint32_t word;
        std::memcpy(&word, &value, sizeof word);
        return word;
    };
    for (const std::uint64_t word : {reinterpret_cast<std::uint64_t>(frame.pass.water.bitmap),
             static_cast<std::uint64_t>(frame.pass.water.reflection), static_cast<std::uint64_t>(frame.pass.mainSceneColor),
             static_cast<std::uint64_t>(frame.pass.vdepCapture), static_cast<std::uint64_t>(frame.pass.water.fogPass),
             static_cast<std::uint64_t>(frame.pass.nativeWorld), static_cast<std::uint64_t>(frame.pass.water.mirrored),
             static_cast<std::uint64_t>(frame.pass.water.topOrigin), static_cast<std::uint64_t>(frame.pass.localVehicleCamera),
             static_cast<std::uint64_t>(frame.fog.enabled), static_cast<std::uint64_t>(frame.fog.worldEnabled),
             static_cast<std::uint64_t>(frame.diagnostics.noLocalLights), reinterpret_cast<std::uint64_t>(frame.pass.water.visibleFilters),
             static_cast<std::uint64_t>(frame.pass.water.viewProjection != nullptr),
             static_cast<std::uint64_t>(frame.diagnostics.instanceIds),
             // Depth-only windows (occluders) apart: windows of a key are
             // told apart by their order, which must not change.
             reinterpret_cast<std::uint64_t>(main.DepthOnlyMode())}) {
        mix(word);
    }
    const vk::DrawState::Saved saved = main.Save();
    // The specialization follows the constants each draw resolves its
    // pipeline with (those the packets carry): not the window's start
    // (the last draw's).
    vk::PipelineDesc keyDesc = saved.desc;
    keyDesc.specialized = {};
    mix(vk::PipelineDescHash{}(keyDesc));
    mix(reinterpret_cast<std::uint64_t>(saved.program));
    mix(static_cast<std::uint64_t>(saved.cullEnabled) | static_cast<std::uint64_t>(saved.cullFace) << 1u |
        static_cast<std::uint64_t>(saved.topOrigin) << 8u | static_cast<std::uint64_t>(saved.scissorEnabled) << 9u);
    for (const std::uint32_t word : saved.stencil) mix(word);
    // (The depth bias values only while it is on: the draws that turn
    // it on set them, see drawInstanceWith; the additive pass leaves its
    // own to later frames.)
    if (saved.desc.depthBias) {
        for (const float value : saved.depthBias) mix(bits(value));
    }
    for (const float value : saved.viewport) mix(bits(value));
    for (const float value : saved.depthRange) mix(bits(value));
    if (identity != nullptr) {
        mix(reinterpret_cast<std::uint64_t>(identity));
    } else {
        key ^= static_cast<std::uint64_t>(NextWindowOrdinal(key)) << 56u;
    }
    std::vector<WorldPacket> &window = packetCache_.packets[key];
    if (window.size() != scene_->instances.size()) window.assign(scene_->instances.size(), WorldPacket{});
    return &window;
}

// The per-instance streams' storage blocks, which draws of the shared
// geometry read (uStreamPull) while the window draws.
void Renderer::BindStreams(vk::DrawState &state, bool bind) {
    if (worldProgram_.drawDataBindings[1] < 0 || worldProgram_.drawDataBindings[2] < 0) return;
    streamBlocksBound = bind;
    state.StorageBuffer(static_cast<std::uint32_t>(worldProgram_.drawDataBindings[1]),
                        bind ? gpu_->Handle(geometry_.worldVertexPrelightBuffer) : VkBuffer{VK_NULL_HANDLE});
    state.StorageBuffer(static_cast<std::uint32_t>(worldProgram_.drawDataBindings[2]),
                        bind ? gpu_->Handle(worldPacked_.positionBuffer) : VkBuffer{VK_NULL_HANDLE});
}

// Counts the changes of the resident main window's packets (its ranges'
// coverage holds while there are none).
void Renderer::CountResidentPacketChange(const WorldPacket &packet) {
    const auto *packets = static_cast<const std::vector<WorldPacket> *>(resident_.main.packets);
    if (packets != nullptr && &packet >= packets->data() && &packet < packets->data() + packets->size()) {
        capture_.packetCaptures.fetch_add(1u, std::memory_order_relaxed);
    }
}

// Captures an instance's draws into its packet (drawing them).
void Renderer::CapturePacket(const FrameContext &frame, WorldPacket &packet,
                             const sandbox::PhysicsSandboxRenderInstance &instance, vk::DrawState &ds) {
    packet.draws.clear();
    ++packet.captures;
    packet.stale = false;
    CountResidentPacketChange(packet);
    thread_local InstanceDynamics inputs;
    inputs = InstanceDynamics{};
    // The game's programs' draws note their per-frame built-ins (record
    // form; see GameSlotRecorder).
    GameSlotRecorder game;
    game.records = true;
    GameSlotRecorder *const previousRecorder = GameSlotRecording();
    {
        PacketCaptureScope captureScope{ds};
        dynamicsCapture = &inputs;
        GameSlotRecording() = GameRecordForm() ? &game : nullptr;
        ds.Capture(&packet.draws);
        DrawInstance(instance, ds, frame);
        ds.CaptureEnd();
        GameSlotRecording() = previousRecorder;
    }
    if (!game.adds.empty() || game.uncacheable) {
        // (Every draw of the instance must be one of them.)
        std::size_t draws = 0u;
        for (const auto &draw : packet.draws) draws += draw.end ? 0u : 1u;
        if (game.uncacheable || !game.posed || draws != game.adds.size()) {
            inputs.uncacheable = true;
        } else {
            auto entry = std::make_shared<GameSlotEntry>(std::move(game.pose));
            entry->adds = std::move(game.adds);
            entry->timed = std::move(game.timed);
            inputs.game = std::move(entry);
            // (Only its own values: the world program's, written where that
            // program keeps them, would land in the game's programs' values.)
            inputs.set = WorldDynamicValues::GameRegisters;
        }
    }
    if ((inputs.set & WorldDynamicValues::SubVisual) != 0u) {
        // (Every draw of the instance must be of the animation.)
        std::uint32_t draws = 0u;
        for (const auto &draw : packet.draws) draws += draw.end ? 0u : 1u;
        if (draws != inputs.subVisual.draws) inputs.uncacheable = true;
    }
    packet.valid = !inputs.uncacheable && !packet.draws.empty() && !packet.draws.front().end;
    packet.drewNothing = !inputs.uncacheable && !packet.valid;
    packet.drewNothingEligible = packet.drewNothing && (captureAnyLevel || frame.visibility.DrawEligible(instance));
    if (packet.valid) {
        packet.hot.From(inputs);
        packet.inputs = std::make_shared<const InstanceDynamics>(inputs);
    } else {
        packet.draws.clear();
        packet.inputs.reset();
        packet.retry = InstanceRecording::PacketRetryFrames;
    }
}

// A packed object draws once per list (see PackedDrawGroups): the list's
// choice, from its instances.
void Renderer::ChoosePackedDraws(const FrameContext &frame,
                                 const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &instances) {
    const std::uint64_t packedList = ++packedDraws_.list;
    // Only in the passes whose draws merge them: the scene's colour pass
    // (a material with its game programs' pass) and the depth pre-pass.
    const bool prepassMerges = deferred_.prepassActive && deferred_.stdGpuMode != 0u;
    // (And the captures' colour passes: a member the capture omits keeps
    // its group from drawing whole.)
    const bool captureMerges = frame.pass.water.capture != nullptr && !frame.pass.water.stencilMask &&
            !frame.pass.water.fogPass && !deferred_.prepassActive && !headlightPassActive_;
    const bool colourMerges = (frame.pass.mainSceneColor && !deferred_.prepassActive && !frame.pass.water.fogPass &&
            !headlightPassActive_ && frame.pass.water.capture == nullptr) || captureMerges;
    if (!packedDraws_.groups.empty() && (prepassMerges || colourMerges)) {
        // Each group's leader (its first member in the list), then whether
        // it draws whole, on the workers (each group's test reads its
        // members alone and writes its own entry).
        std::vector<std::uint32_t> &candidates = packedDraws_.candidates;
        candidates.clear();
        for (const auto *instance : instances) {
            const auto index = static_cast<std::size_t>(instance - scene_->instances.data());
            if (index >= packedDraws_.instanceGroup.size() || packedDraws_.instanceGroup[index] < 0) continue;
            const auto group = static_cast<std::size_t>(packedDraws_.instanceGroup[index]);
            if (packedDraws_.counted[group] == packedList) continue;
            packedDraws_.counted[group] = packedList;
            packedDraws_.leader[group] = static_cast<std::uint32_t>(index);
            if (colourMerges) {
                const auto material = instance->materialIndex;
                const bool pass = material < materials_.authoredWorld.size() && materials_.authoredWorld[material];
                const bool prelit = material < materials_.authoredWorldPrelit.size() && materials_.authoredWorldPrelit[material];
                if (!pass || (prelit && (packedDraws_.groups[group].prelightOffset == std::numeric_limits<std::size_t>::max() ||
                                         packedDraws_.prelightBuffer == 0u)))
                    continue;
            }
            candidates.push_back(static_cast<std::uint32_t>(group));
        }
        const auto test = [&](std::size_t first, std::size_t last) {
            for (std::size_t at = first; at < last; ++at) {
                const std::uint32_t group = candidates[at];
                bool whole = true;
                for (const auto member : packedDraws_.groups[group].members)
                    if (!frame.visibility.DrawEligible(scene_->instances[member]) ||
                            (captureMerges && CaptureOmits(scene_->instances[member], frame.pass.water, nullptr))) {
                        whole = false;
                        break;
                    }
                if (whole) packedDraws_.whole[group] = packedList;
            }
        };
        if (candidates.size() >= 256u)
            frame.scheduler.Chunks(candidates.size(), 64u, [&](std::size_t, std::size_t first, std::size_t last) { test(first, last); });
        else
            test(0u, candidates.size());
    }
}

// (`minimumChunk`: the fewest draws a worker's chunk takes; lower for
// windows whose draws cost much each.)
namespace {
// FOREVERVIEWER_TRACE_DRAW_LISTS: DrawInstances' time per call site.
thread_local const void *drawListSite = nullptr;
struct DrawListSiteTimes {
    std::mutex mutex;
    std::map<const void *, std::array<double, 3>> sites;  // calls, instances, ms
    std::uint64_t frames = 0u;
};
DrawListSiteTimes &DrawListSites() {
    static DrawListSiteTimes times;
    return times;
}
}  // namespace

void Renderer::DrawInstancesAfter(const FrameContext &frame,
                                  const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &instances,
                                  FunctionRef<void(vk::DrawState &, const sandbox::PhysicsSandboxRenderInstance &)> beforeEach,
                                  std::size_t minimumChunkDraws) {
    static const bool traceSites = std::getenv("FOREVERVIEWER_TRACE_DRAW_LISTS") != nullptr;
    struct SiteTimer {
        bool on;
        const void *site;
        std::size_t count;
        std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        ~SiteTimer() {
            if (!on) return;
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            DrawListSiteTimes &times = DrawListSites();
            std::lock_guard<std::mutex> lock(times.mutex);
            auto &t = times.sites[site];
            t[0] += 1.0;
            t[1] += static_cast<double>(count);
            t[2] += ms;
        }
    } siteTimer{traceSites, drawListSite != nullptr ? drawListSite : __builtin_return_address(0), instances.size()};
    drawListSite = nullptr;
    const std::size_t minimumChunk = minimumChunkDraws != 0u ? minimumChunkDraws : InstanceRecording::MinimumChunkDraws;
    vk::DrawState &main = MainState();
    // (A game window chose its list's packed draws already.)
    if (!packedChosen_) ChoosePackedDraws(frame, instances);
    // (The depth pre-pass's draws: in any order.)
    const bool prepassMerges = deferred_.prepassActive && deferred_.stdGpuMode != 0u;
    if (frame.profile != nullptr && InstanceRecording::InstanceStats()) {
        // Diagnostic: the window's distinct mesh+material pairs.
        thread_local std::unordered_set<std::uint64_t> pairs;
        pairs.clear();
        for (const auto *instance : instances) {
            pairs.insert((static_cast<std::uint64_t>(instance->meshIndex) << 32u) | instance->materialIndex);
        }
        frame.profile->Count("imeshmat", static_cast<long>(pairs.size()));
    }
    // Water stencil masks draw through the frame thread's state.
    if (!drawWorkers_ || frame.pass.water.stencilMask || instances.size() < std::min(InstanceRecording::MinimumRecordedDraws, minimumChunk)) {
        BindStreams(main, true);
        main.Batch(InstanceRecording::WorldBatching());
        std::optional<NativeWorldResources::Scope> engine;
        if (nativeWorldResources_) engine.emplace(nativeWorldResources_->Enter());
        {
            const GameBatchScope batchScope(main, prepassMerges);
            for (const auto *instance : instances) {
                beforeEach(main, *instance);
                DrawInstance(*instance, main, frame);
            }
        }
        main.Batch(false);
        BindStreams(main, false);
        if (frame.profile != nullptr) frame.profile->Count("draws", static_cast<long>(instances.size()));
        return;
    }
    const std::size_t chunkDraws = std::max<std::size_t>(
            (instances.size() + InstanceRecording::ChunksPerThread * drawWorkers_->Threads() - 1u) /
                    (InstanceRecording::ChunksPerThread * drawWorkers_->Threads()),
            minimumChunk);
    frame.recording.chunks.clear();
    for (std::size_t index = 0u; index < instances.size();) {
        InstanceRecording::DrawChunk chunk{index, index, DrawNeedsFrameThread(frame, *instances[index])};
        while (chunk.last < instances.size() && chunk.last - chunk.first < chunkDraws &&
               DrawNeedsFrameThread(frame, *instances[chunk.last]) == chunk.frameThread) {
            ++chunk.last;
        }
        frame.recording.chunks.push_back(chunk);
        index = chunk.last;
    }
    // The window's packets, by scene instance; an instance drawn twice
    // in the window draws as before the second time.
    std::vector<WorldPacket> *const packets = WindowPackets(frame, main);
    if (packets != nullptr) {
        const std::uint32_t serial = ++packetCache_.serial;
        packetCache_.packetDraws.assign(instances.size(), 0u);
        for (std::size_t index = 0u; index < instances.size(); ++index) {
            const auto sceneIndex = static_cast<std::size_t>(instances[index] - scene_->instances.data());
            if (packetCache_.stamps[sceneIndex] == serial) continue;
            packetCache_.stamps[sceneIndex] = serial;
            packetCache_.packetDraws[index] = 1u;
        }
    }
    const std::uint64_t generation = gpu_->ResourceGeneration();
    vk::Pass &pass = gpu_->EnsurePass();
    // The pass's GPU cull (Gpu::CullNextPass before it began), against
    // each draw's own clip matrix: the view gives the target's size and
    // a pixel of margin for the subpixel origin the shader adds.
    vk::CullPass *const cullPass = frame.worldGpuCulling ? gpu_->CurrentCullPass() : nullptr;
    std::uint32_t cullView = 0u;
    if (cullPass != nullptr) {
        vk::CullView view;
        // The pass's size: a target's own size fields may be unset.
        const vk::PassTarget &target = pass.Target();
        view.viewport = {0.0f, 0.0f, static_cast<float>(target.width), static_cast<float>(target.height)};
        view.marginPixels = 1.0f;
        view.depthPlanes = false;
        cullView = gpu_->Culling().View(cullPass, view);
    }
    const std::vector<vk::Recorder *> segments = pass.Segments(static_cast<std::uint32_t>(frame.recording.chunks.size()));
    if (frame.profile != nullptr) {
        frame.profile->Count("chunks", static_cast<long>(frame.recording.chunks.size()));
        long frameThreadChunks = 0;
        for (const InstanceRecording::DrawChunk &chunk : frame.recording.chunks) frameThreadChunks += chunk.frameThread ? 1 : 0;
        frame.profile->Count("frame-thread chunks", frameThreadChunks);
    }
    // The frame thread records its chunks through main while the workers
    // run; they start from a snapshot of main as the window begins.
    const bool frameThreadChunks = std::any_of(frame.recording.chunks.begin(), frame.recording.chunks.end(),
                                               [](const InstanceRecording::DrawChunk &chunk) { return chunk.frameThread; });
    vk::DrawState *start = &main;
    if (frameThreadChunks) {
        start = &gpu_->Snapshot();
        start->SnapshotOf(main);
    }
    // The state the window's last chunk left, when a worker drew it.
    vk::DrawState *lastChunkState = nullptr;
    drawWorkers_->Run(frame.recording.chunks.size(), [&](std::size_t index) {
        const InstanceRecording::DrawChunk &chunk = frame.recording.chunks[index];
        if (chunk.frameThread) return;
        vk::DrawState &ds = gpu_->Worker(vk::Context::ThreadSlot());
        if (index + 1u == frame.recording.chunks.size()) lastChunkState = &ds;
        ds.CopyStateFrom(*start);
        ds.RecordInto(segments[index]);
        BindStreams(ds, true);
        ds.Batch(InstanceRecording::WorldBatching());
        ds.CullInto(cullPass != nullptr ? &gpu_->Culling() : nullptr, cullPass, cullView);
        // (The game's programs' draws enter the engine's resources once for
        // the chunk, not each.)
        std::optional<NativeWorldResources::Scope> engine;
        if (nativeWorldResources_) engine.emplace(nativeWorldResources_->Enter());
        std::size_t replayed = 0u, captured = 0u;
        // (The depth pre-pass's draws give the same depths in any order.)
        std::optional<GameBatchScope> batchScope(std::in_place, ds, prepassMerges);
        for (std::size_t draw = chunk.first; draw < chunk.last; ++draw) {
            const auto &instance = *instances[draw];
            beforeEach(ds, instance);
            WorldPacket *packet = packets != nullptr && packetCache_.packetDraws[draw] != 0u
                    ? &(*packets)[static_cast<std::size_t>(&instance - scene_->instances.data())] : nullptr;
            if (packet == nullptr) {
                DrawInstance(instance, ds, frame);
                continue;
            }
            if (packet->valid) {
                // Instances of other LODs (or hidden) draw nothing.
                if (!frame.visibility.DrawEligible(instance)) continue;
                thread_local WorldDynamicValues values;
                if (packet->draws.front().generation == generation &&
                    EvaluateInstanceDynamics(frame, *packet, values)) {
                    WorldCullBounds replayCull{};
                    if (packet->hot.cullFlags != 0u) {
                        const InstanceDynamics &inputs = *packet->inputs;
                        replayCull = ReplayWorldCullBounds(
                                inputs.cull, inputs.cullVisual, inputs.cullViewProjection, inputs.cullModel,
                                (values.set & WorldDynamicValues::VisualProjection) != 0u
                                        ? values.visualProjection.data() : nullptr,
                                (values.set & WorldDynamicValues::ViewProjection) != 0u
                                        ? values.viewProjection.data() : nullptr);
                    }
                    FlushGameBatch(ds);
                    std::size_t gameDraw = 0u;
                    for (const auto &captureDraw : packet->draws) {
                        if (captureDraw.end) {
                            ds.ReplayEnd(captureDraw);
                            continue;
                        }
                        ds.Replay(captureDraw, [&](vk::DrawState &state) {
                            if ((values.set & WorldDynamicValues::GameRegisters) != 0u)
                                ApplyGameDynamics(state, values, *packet->inputs->game, gameDraw++);
                            else
                                ApplyInstanceDynamics(state, values);
                            ApplyWorldCullBounds(state, replayCull, worldProgram_.program.get());
                        }, (values.set & WorldDynamicValues::SubVisual) != 0u ? values.subVisualOffset : 0);
                    }
                    ++replayed;
                    continue;
                }
                packet->valid = false;
                CountResidentPacketChange(*packet);
            }
            if (packet->retry != 0u) {
                --packet->retry;
                DrawInstance(instance, ds, frame);
                continue;
            }
            CapturePacket(frame, *packet, instance, ds);
            ++captured;
        }
        batchScope.reset();
        if (InstanceRecording::PacketStats()) {
            frame.recording.packetsReplayed.fetch_add(replayed, std::memory_order_relaxed);
            frame.recording.packetsCaptured.fetch_add(captured, std::memory_order_relaxed);
        }
        ds.Batch(false);
        ds.CullInto(nullptr, nullptr);
        ds.Bounds({}, {}, 0u);
        BindStreams(ds, false);
        ds.RecordInto(nullptr);
    });
    {
        // The workers finish before anything leaves this scope.
        RenderWorkers::Joined joined(*drawWorkers_);
        for (std::size_t index = 0u; index < frame.recording.chunks.size(); ++index) {
            const InstanceRecording::DrawChunk &chunk = frame.recording.chunks[index];
            if (!chunk.frameThread) continue;
            main.RecordInto(segments[index]);
            BindStreams(main, true);
            main.Batch(InstanceRecording::WorldBatching());
            main.CullInto(cullPass != nullptr ? &gpu_->Culling() : nullptr, cullPass, cullView);
            std::optional<NativeWorldResources::Scope> engine;
            if (nativeWorldResources_) engine.emplace(nativeWorldResources_->Enter());
            {
                const GameBatchScope batchScope(main, prepassMerges);
                for (std::size_t draw = chunk.first; draw < chunk.last; ++draw) {
                    beforeEach(main, *instances[draw]);
                    DrawInstance(*instances[draw], main, frame);
                }
            }
            main.Batch(false);
            main.CullInto(nullptr, nullptr);
            main.Bounds({}, {}, 0u);
            BindStreams(main, false);
        }
        drawWorkers_->WaitAllWhile([&] { return frame.recording.scheduler.RunSideWork(); });
    }
    // Later draws see the state the window's draws left, as when the
    // frame thread draws them all (GL's state carries over).
    if (lastChunkState != nullptr) main.AdoptStateFrom(*lastChunkState);
    // Later draws take a segment after these.
    main.RecordInto(nullptr);
    if (frame.profile != nullptr) frame.profile->Count("draws", static_cast<long>(instances.size()));
}

// Draws instances in order (DrawInstancesAfter with nothing before each).

void Renderer::DrawInstances(const FrameContext &frame,
                             const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &instances) {
    drawListSite = __builtin_return_address(0);
    DrawInstancesAfter(frame, instances, [](vk::DrawState &, const sandbox::PhysicsSandboxRenderInstance &) {});
    drawListSite = nullptr;
}

void Renderer::ReportDrawListSites() {
    static const bool trace = std::getenv("FOREVERVIEWER_TRACE_DRAW_LISTS") != nullptr;
    if (!trace) return;
    DrawListSiteTimes &times = DrawListSites();
    std::lock_guard<std::mutex> lock(times.mutex);
    if (++times.frames % 100u != 0u) return;
    Dl_info info{};
    std::vector<std::pair<double, const void *>> order;
    for (const auto &[site, t] : times.sites) order.push_back({t[2], site});
    std::sort(order.rbegin(), order.rend());
    for (const auto &[ms, site] : order) {
        const auto &t = times.sites[site];
        std::uintptr_t offset = reinterpret_cast<std::uintptr_t>(site);
        if (dladdr(site, &info) != 0 && info.dli_fbase != nullptr) offset -= reinterpret_cast<std::uintptr_t>(info.dli_fbase);
        std::fprintf(stderr, "draw-list site 0x%zx: %.1f calls %.0f instances %.3f ms per frame\n", static_cast<std::size_t>(offset),
                     t[0] / 100.0, t[1] / 100.0, t[2] / 100.0);
    }
    times.sites.clear();
}

// Draws the instances of `master` that `visible` keeps, in order, as
// DrawInstancesAfter does. Big lists (the main opaque one) are tested by the
// workers in slices: `visible` must be safe to call from several threads.
void Renderer::DrawVisibleAfter(const FrameContext &frame, const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &master,
                                FunctionRef<bool(const sandbox::PhysicsSandboxRenderInstance &)> visible,
                                FunctionRef<void(vk::DrawState &, const sandbox::PhysicsSandboxRenderInstance &)> beforeEach) {
    lists_.drawFrameLists.visibleInstances.clear();
    if (master.size() < 2u * VisibleChunk) {
        for (const auto *instance : master) {
            if (visible(*instance)) lists_.drawFrameLists.visibleInstances.push_back(instance);
        }
    } else {
        // Big lists (the main opaque one) are tested by the workers in
        // slices; those kept draw in list order. visible must be safe to
        // call from several threads.
        std::vector<std::uint8_t> &kept = lists_.drawFrameLists.visibleKept;
        kept.assign(master.size(), 0u);
        frame.scheduler.Chunks(master.size(), VisibleChunk, [&](std::size_t, std::size_t first, std::size_t last) {
            for (std::size_t index = first; index < last; ++index) kept[index] = visible(*master[index]) ? 1u : 0u;
        });
        for (std::size_t index = 0u; index < master.size(); ++index) {
            if (kept[index] != 0u) lists_.drawFrameLists.visibleInstances.push_back(master[index]);
        }
    }
    DrawInstancesAfter(frame, lists_.drawFrameLists.visibleInstances, beforeEach);
}

}  // namespace foreverviewer
