#pragma once

#include "native_shadow_cascades.h"
#include "native_shadow_volume_lifetime.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace foreverviewer {

// CHmsShadowGroup (0055c8c0). Pointer identities and cascade ownership remain
// backend-owned; these are the authored/configured fields, not GPU resources.
struct NativeShadowGroupSettings {
    std::uint32_t width = 256, height = 256;
    float shadeSlope = 1.0f, soft2dSlope = 1.0f;
    float depthBiasConst = 1.0f, depthBiasSlope = 0.75f, depthBiasConstShaderExtra = 2.0f;
    std::uint32_t flags = 0x20005u;
    float viewDependentPlaneMinY = 0.0f, viewDependentPlaneProjectionY = 0.0f;
    float viewDependentPlaneMaxY = 0.0f, viewDependentFarZ = 1000.0f, clipPlaneY = 0.0f;
    std::array<float, 2> softSizeInWorld{};
    std::uint32_t bitmap = 0, fileGpuP = 0, baseVolume = 0;
    NativePssmSettings pssm;
    std::uint32_t activeCascadeCount = 0;
};

struct NativeShadowDeviceSettings {
    std::int32_t renderShadows = 0, maximumRenderShadows = 0, textureRender = 0;
    std::uint32_t depthFormatCount = 0, supportedDevice = 0;
    bool disableShadowBuffer = false, shadowCastBack = false;
    std::uint32_t maximumTextureWidth = 0, maximumTextureHeight = 0;
};

// InitShadows_Default (005e63b0) reads the native adapter record and selected
// display profile. Neither GL driver strings nor captured dimensions replace
// these inputs: even an NVIDIA adapter uses 2048 when its depth buffer is off.
constexpr std::uint32_t NativeDefaultWorldShadowSize(std::uint32_t adapterVendor,
        std::uint16_t graphicsMemoryMiB, bool disableShadowBuffer) {
    return adapterVendor == 0x10deu && !disableShadowBuffer && graphicsMemoryMiB > 150u
            ? 4096u : 2048u;
}

template <class Backend>
int InitializeNativeShadowGroups(Backend &backend, std::int32_t &renderProjectors,
        const NativeShadowDeviceSettings &device, std::uint32_t adapterVendor,
        std::uint16_t graphicsMemoryMiB, bool displayDisableShadowBuffer) {
    renderProjectors = 2;
    if (backend.GroupCount() < 3u) backend.SetGroupCount(3u);
    auto &projector = backend.ShadowGroup(0u);
    projector.shadeSlope = 0.5f;
    projector.depthBiasConst = 1.5f;
    projector.flags = (projector.flags & 0xbf72c000u) | 0x800005u;
    projector.softSizeInWorld = {{0.05f, 0.05f}};
    auto &world = backend.ShadowGroup(1u);
    world.shadeSlope = 0.0f;
    const auto quality = std::min(device.renderShadows, device.maximumRenderShadows);
    world.flags = (world.flags & 0xfff7c006u) | (quality >= 3 ? 1u : 0u) | 0x40050006u;
    world.softSizeInWorld = {{1.0f, 1.0f}};
    auto &mask = backend.ShadowGroup(2u);
    mask.shadeSlope = 0.0f;
    mask.flags = (mask.flags & 0x8072c000u) | 0x07800005u;
    mask.softSizeInWorld = {{1.0f, 1.0f}};
    projector.flags |= 1u;
    projector.width = projector.height = 512u;
    world.width = world.height = NativeDefaultWorldShadowSize(
            adapterVendor, graphicsMemoryMiB, displayDisableShadowBuffer);
    mask.width = mask.height = 64u;
    return backend.RefreshShadows(false);
}

// Shadow_CanRenderInTexDepth (0095c0a0). TextureRender is not shader quality.
constexpr bool CanRenderNativeShadowInDepth(const NativeShadowDeviceSettings &device) {
    return device.textureRender >= 2 && device.depthFormatCount != 0u &&
            device.renderShadows >= 3 && !device.disableShadowBuffer &&
            (device.shadowCastBack || (device.supportedDevice >> 16u) >= 3u);
}

// Shadow_InitFromGroup (009ac250). The backend supplies format queries,
// light position classification, bitmap validation and reference ownership.
template <class Backend>
void InitializeNativeShadowVolume(NativeShadowVolumeLifetime &volume, Backend &backend,
        const NativeShadowDeviceSettings &device, std::uint32_t groupIndex, std::uint32_t light) {
    const bool depth = CanRenderNativeShadowInDepth(device);
    const bool floating = device.textureRender >= 2 && backend.HasFloatingShadowFormat() &&
            device.renderShadows >= 3 &&
            (device.shadowCastBack || (device.supportedDevice >> 16u) >= 3u);
    const std::uint32_t preferredType = depth ? 1u : floating ? 2u : 0u;
    volume.flags &= ~0x2000u;
    if (light && (backend.LightFlags(light) & 8u)) {
        if (groupIndex == 0u) volume.flags |= 0x2000u;
        groupIndex = (backend.LightFlags(light) >> 4u) & 15u;
        if (backend.GroupCount() <= groupIndex) backend.SetGroupCount(groupIndex + 1u);
    }
    auto &group = backend.ShadowGroup(groupIndex);
    group.width = std::min(group.width, device.maximumTextureWidth);
    group.height = std::min(group.height, device.maximumTextureHeight);
    const bool viewDependent = (group.flags & 0x3c00u) != 0u;
    const bool cached = device.renderShadows >= 4 && (group.flags & 0x10000u) && !viewDependent;
    volume.groupIndex = groupIndex;
    volume.group = backend.GroupId(groupIndex);
    volume.shadeSlope = group.shadeSlope;
    volume.fileGpuP = group.fileGpuP;
    volume.flags = (volume.flags & ~0x10u) | (viewDependent || cached ? 0x10u : 0u);
    volume.cascadeIndex = -1;
    // 009ac40a ORs shifted cache and blur bits; the decompiler's logical OR
    // loses 0x4000 and incorrectly blurs static maps with MaskBlurTexelCount=0.
    volume.flags = (volume.flags & 0xfffe3f7fu) | (cached ? 0x4000u : 0u) |
            (group.flags & 0x3f000000u ? 0x80u : 0u);
    volume.light = light;
    const bool pointLight = light && backend.LightHasPosition(light);
    std::uint32_t type = 0;
    if (group.bitmap && !volume.bitmaps[1] &&
            (backend.BitmapHasKeeper(group.bitmap) || backend.ValidateBitmap(group.bitmap))) {
        if (group.bitmap != volume.bitmaps[0]) {
            backend.AddRefBitmap(group.bitmap);
            if (volume.bitmaps[0]) backend.ReleaseBitmap(volume.bitmaps[0]);
            volume.bitmaps[0] = group.bitmap;
        }
        if (backend.BitmapUsage(group.bitmap) == 15u) type = 2u;
    } else if (!pointLight && (!(group.flags & 0x800000u) || (group.flags & 2u))) {
        type = preferredType;
    }
    volume.flags = (volume.flags & ~3u) | type;
}

// Shadow_CreateTextures (009ab780): depth maps suppress mask blur before the
// allocation boundary, including failed allocations.
template <class Backend>
bool CreateNativeShadowTextures(NativeShadowVolumeLifetime &volume, Backend &backend) {
    if ((volume.flags & 3u) == 1u) volume.flags &= ~0x80u;
    return backend.AllocateShadow(volume) != 0;
}

} // namespace foreverviewer
