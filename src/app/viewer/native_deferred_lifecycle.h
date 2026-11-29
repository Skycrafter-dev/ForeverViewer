#pragma once

#include <cstdint>
#include <vector>

namespace foreverviewer {

struct NativeDeferredImageSpaceGroup {
    std::uint32_t flags = 0u;
    std::uint32_t baseShadowFlags = 0u;
    bool hasBaseShadow = false;
    bool hasBaseShadowInput = false;
    std::uint32_t splitCount = 0u;
    std::uint32_t activeShadowCount = 0u;
    std::uint32_t firstSplit = 0u;
};

struct NativeDeferredImageSpaceState {
    std::int32_t shadowQuality = 0;
    bool enabled = false;
    bool resourcesAvailable = false;
    bool shadowRenderingEnabled = false;
    bool hasOcclusionSettings = false;
    std::uint32_t width = 0u, height = 0u;
    std::uint32_t occlusionBlur = 0u;
    float occlusionPower = 1.0f;
    std::vector<NativeDeferredImageSpaceGroup> groups;
};

// CVisionViewportDx9::DeferedShadow_RenderImageSpace (009a1010).
// Backend owns actual resources, target-stack feedback, prepared camera
// rectangles/frusta, collected queues and shader/blur execution. This orders
// those operations; it must not infer any missing producer from color draws.
template <class Backend>
bool RenderNativeDeferredImageSpace(NativeDeferredImageSpaceState &state, Backend &backend) {
    if (state.shadowQuality < 4 || !state.enabled || !state.resourcesAvailable)
        return false;
    for (std::uint32_t index = 0u; index < state.groups.size(); ++index) {
        auto &group = state.groups[index];
        if ((group.flags & 1u) == 0u || !group.hasBaseShadow ||
                (group.baseShadowFlags & 0x4000u) == 0u || !group.hasBaseShadowInput ||
                group.splitCount == 0u || !state.shadowRenderingEnabled) continue;
        if (!backend.PushTarget()) return false;
        const auto savedColorMask = backend.ColorMask();
        const auto resolve = backend.ResolveShader(group.activeShadowCount);
        const auto occlusion = backend.OcclusionShader();
        const bool useOcclusion = backend.ShaderPassCount(occlusion) == 3u &&
                state.hasOcclusionSettings && state.shadowQuality >= 5;
        const auto depth = (resolve || useOcclusion) ? backend.DepthTarget() : 0u;
        const auto normals = useOcclusion ? backend.NormalTarget() : 0u;
        for (unsigned stage = 0u; stage < 2u; ++stage) {
            const auto target = stage == 0u ? depth : normals;
            if (!target) continue;
            backend.SetNativeOrigin(target);
            const auto size = backend.TargetSize(target);
            if (size[0] != state.width || size[1] != state.height) {
                backend.ResizeTarget(target, state.width, state.height, stage == 0u);
                backend.MarkDirty(target);
            }
        }
        // RenderTargetSet rewrites this word. The normal stage receives the
        // depth stage's feedback, not a fresh color-only clear request.
        std::uint32_t prepassClear = 1u;
        for (unsigned stage = 0u; stage < 2u; ++stage) {
            const auto target = stage == 0u ? depth : normals;
            if (!target) continue;
            if (!backend.SetTarget(target, prepassClear)) {
                backend.PopTarget();
                break;
            }
            backend.Clear(prepassClear, stage == 0u ? 0xffffffffu : 0x007f7f00u);
            backend.RestoreCameraViewport();
            const auto opaque = backend.StandardPrepassShader(stage != 0u, false);
            const auto alpha = backend.StandardPrepassShader(stage != 0u, true);
            backend.DrawBasicQueue(403u, opaque);
            backend.DrawGeneralQueue(406u, opaque, false);
            backend.DrawGeneralQueue(409u, opaque, false);
            backend.DrawBasicQueue(412u, opaque);
            backend.DrawGeneralQueue(415u, alpha, true);
        }
        // Shared resource zero is based on the base target, not this active
        // view's extent. Its cache is refreshed on device regain (0098d710),
        // unlike the independently resized depth/normal resources above.
        const auto mask = backend.LightMaskTarget();
        std::uint32_t maskClear = 1u;
        if (!backend.SetTarget(mask, maskClear)) {
            backend.PopTarget();
            return false;
        }
        backend.Clear(maskClear, 0xffffffffu);
        backend.PrepareImageSpaceView();
        backend.SetColorMask(useOcclusion ? 15u : 7u);
        if (resolve) {
            backend.SetImageSpaceScissor(true);
            backend.LoadResolveConstants(index, group);
            backend.DrawFullQuad(resolve);
            std::uint32_t blur = (group.flags >> 24u) & 63u;
            if (blur != 0u) {
                backend.Blur(mask, depth, blur, 15u, 1.0f);
                group.flags = (group.flags & ~0x3f000000u) | ((blur << 24u) & 0x3f000000u);
            }
        } else {
            backend.RestoreCameraViewport();
            const auto variant = group.activeShadowCount >= 2u && group.activeShadowCount <= 4u
                    ? 42u + (group.activeShadowCount - 1u) * 2u : 42u;
            const auto opaque = backend.StandardShadowShader(variant);
            const auto alpha = backend.StandardShadowShader(variant + 1u);
            backend.BeginShadowShader(opaque, index);
            backend.BeginShadowShader(alpha, index);
            backend.DrawGeneralQueue(406u, opaque, false);
            backend.DrawGeneralQueue(415u, alpha, true);
            backend.EndShadowShader(opaque, index);
            backend.EndShadowShader(alpha, index);
        }
        if (useOcclusion && state.enabled) {
            backend.ResetViewport();
            backend.RestoreCameraViewport();
            backend.SetImageSpaceScissor(true);
            backend.SetColorMask(8u);
            backend.LoadOcclusionConstants();
            backend.DrawFullQuad(occlusion);
            backend.SetColorMask(15u);
            backend.Blur(mask, depth, state.occlusionBlur, 8u, state.occlusionPower);
        }
        backend.SetColorMask(savedColorMask);
        backend.SetImageSpaceScissor(false);
        backend.PopTarget();
        backend.Clear(maskClear & ~1u, 0u);
        group.baseShadowFlags |= 0x8000u;
        return true;
    }
    return false;
}

} // namespace foreverviewer
