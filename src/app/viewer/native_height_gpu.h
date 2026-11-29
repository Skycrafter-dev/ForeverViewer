#pragma once

// Textures derived from height maps, made on the GPU: the bump normal
// producer (NativeHeightNormal::Build) and the slope/displacement producer
// (NativeHeightEffects::Build) as kernels over the processed TGA levels
// (native_tga_gpu.h), then the keeper format conversion. The CPU builders
// are the references.

#include "app/viewer/native_tga_gpu.h"
#include "engine/rendering/native_height_effects.h"
#include "engine/rendering/native_height_normal.h"

#include <cmath>
#include <string>

namespace foreverviewer {
namespace NativeHeightKernels {

inline constexpr const char *NormalBody = R"(
layout(local_size_x = 64) in;
layout(push_constant) uniform Push {
    uint srcOffset, dstOffset, width, height, scale, yUp, usage, wide;
} p;

float Sample(uint x, uint y) {
    precise float value = float(Src(p.srcOffset + y * p.width + x)) * uintBitsToFloat(0x3b808081u);
    return value;
}

uint Biased(float component) {
    precise float biased = component + 1.0;
    precise float value = biased * (p.wide != 0u ? 32767.0 : 127.5);
    if (isnan(value) || isinf(value) || value < -2147483648.0 || value >= 2147483648.0) return 0u;
    return uint(int(value));
}

void main() {
    uint texel = LinearId();
    if (texel >= p.width * p.height) return;
    uint x = texel % p.width, y = texel / p.width;
    // The native DIVs wrap an unsigned x - 1 / y - 1.
    precise float dx = Sample((x + 1u) % p.width, y) + -Sample((x - 1u) % p.width, y);
    precise float dy = Sample(x, (y + 1u) % p.height) + -Sample(x, (y - 1u) % p.height);
    precise float nx = dy * 0.0 + -(dx * 2.0);
    precise float ny = 0.0 * dx + -(dy * 2.0);
    precise float nz = 4.0;
    float scale = uintBitsToFloat(p.scale);
    precise float sx = nx * scale;
    precise float sy = scale * ny;
    nx = sx; ny = sy;
    if (p.yUp != 0u) { nz = -ny; ny = 4.0; }
    precise float length2 = (ny * ny + nx * nx) + nz * nz;
    vec3 normal;
    float length = isinf(length2) ? length2 : SqrtRN(length2);
    if (!(length > uintBitsToFloat(0x3727c5acu))) {
        normal = vec3(0.0, 0.0, 1.0);
    } else {
        float reciprocal = isinf(length) ? 0.0 : DivRN(1.0, length);
        precise float a = reciprocal * nx, b = reciprocal * ny, c = reciprocal * nz;
        normal = vec3(a, b, c);
    }
    uint bx = Biased(normal.x), by = Biased(normal.y), bz = Biased(normal.z);
    uint bytes = p.wide != 0u ? 2u : 1u;
    uint stride = p.usage == 10u ? 3u * bytes : p.usage == 11u ? 2u * bytes : 4u;
    uint at = p.dstOffset + texel * stride;
    if (p.usage == 10u && p.wide == 0u) { Dst(at, bz); Dst(at + 1u, by); Dst(at + 2u, bx); }
    else if (p.usage == 10u || p.usage == 11u) {
        DstStore(at, bx, bytes); DstStore(at + bytes, by, bytes);
        if (p.usage == 10u) DstStore(at + 2u * bytes, bz, bytes);
    } else if (p.usage == 20u) { Dst(at, bz); Dst(at + 1u, 0u); Dst(at + 2u, bx); Dst(at + 3u, by); }
    else if (p.usage == 27u) { Dst(at, bz); Dst(at + 1u, by); Dst(at + 2u, 0u); Dst(at + 3u, bx); }
}
)";

inline constexpr const char *EffectsBody = R"(
layout(local_size_x = 64) in;
layout(push_constant) uniform Push {
    uint srcOffset, dstOffset, width, height, factor, displacement, wide, clampU, clampV;
} p;

uint Height(uint x, uint y) { return Src(p.srcOffset + y * p.width + x); }

uint Encode(float slope) {
    precise float value = slope * (p.wide != 0u ? 32768.0 : 128.0) + (p.wide != 0u ? 32767.0 : 127.0);
    return uint(clamp(int(value), 0, p.wide != 0u ? 65535 : 255));
}

void main() {
    uint texel = LinearId();
    if (texel >= p.width * p.height) return;
    uint x = texel % p.width, y = texel / p.width;
    if (p.displacement != 0u) {
        uint at = p.dstOffset + texel * 3u;
        Dst(at, 255u); Dst(at + 1u, 0u); Dst(at + 2u, Height(x, y));
        return;
    }
    uint left = p.clampU != 0u ? (x != 0u ? x - 1u : 0u) : (x + p.width - 1u) % p.width;
    uint right = p.clampU != 0u ? min(x + 1u, p.width - 1u) : (x + 1u) % p.width;
    uint up = p.clampV != 0u ? (y != 0u ? y - 1u : 0u) : (y + p.height - 1u) % p.height;
    uint down = p.clampV != 0u ? min(y + 1u, p.height - 1u) : (y + 1u) % p.height;
    int ul = int(Height(left, up)), ur = int(Height(right, up)), ll = int(Height(left, down)), lr = int(Height(right, down));
    int dx = ur - ul - 2 * int(Height(left, y)) + 2 * int(Height(right, y)) - ll + lr;
    int dy = ll - (ur + ul + 2 * int(Height(x, up))) + 2 * int(Height(x, down)) + lr;
    float factor = uintBitsToFloat(p.factor);
    precise float u = float(dx) * factor;
    precise float v = float(dy) * factor;
    uint bytes = p.wide != 0u ? 2u : 1u;
    uint at = p.dstOffset + texel * 2u * bytes;
    DstStore(at, Encode(u), bytes);
    DstStore(at + bytes, Encode(v), bytes);
}
)";

}  // namespace NativeHeightKernels

// Uploads a derived image's levels (UploadNativeDerivedBitmap) from bytes
// on the GPU laid out as `layout`'s full chain.
inline bool UploadNativeDerivedLevelsGpu(vk::Gpu &gpu, const PlugImageLayout &layout, const vk::Gpu::Bytes &pixels,
                                         NativeBitmapSurface::Format format, std::uint32_t flags4c,
                                         std::uint32_t flags50, bool mipmapped, std::uint32_t requestedSkip,
                                         vk::TextureId *nameOut) {
    std::uint32_t total = 0u;
    if (!nameOut || !layout.ByteCount(true, &total)) return false;
    const auto levels = layout.MipLevels();
    const auto skip = mipmapped ? std::min(NativeImageMipSkip(layout.width, layout.height, flags50, requestedSkip),
                                           levels - 1u) : 0u;
    const vk::TextureId texture = CreateNativeBitmapTexture(
            gpu, format, std::max(layout.width >> skip, 1u), std::max(layout.height >> skip, 1u), levels - skip,
            mipmapped);
    if (texture == 0u) return false;
    auto description = layout;
    VkDeviceSize offset = 0u;
    for (unsigned level = 0u; level < levels; ++level) {
        const auto size = VkDeviceSize(description.width) * description.height * description.Components() *
                description.ComponentByteCount();
        vk::Gpu::Bytes at = pixels;
        at.offset += offset;
        if (level >= skip && !ConvertNativeBitmapLevel(gpu, texture, format, flags4c, description, at, level - skip)) {
            gpu.DestroyTexture(texture);
            return false;
        }
        offset += size;
        description.width = std::max(description.width / 2u, 1u);
        description.height = std::max(description.height / 2u, 1u);
    }
    *nameOut = texture;
    return true;
}

// UploadNativeHeightNormal on the GPU.
inline bool UploadNativeHeightNormalGpu(vk::Gpu &gpu, const std::vector<unsigned char> &bytes,
                                        const NativeBitmapMips::Policy &policy, float scale, float mipScale,
                                        bool mipmapped, std::uint32_t requestedSkip, vk::TextureId *nameOut) {
    if (!nameOut || !NativeHeightNormal::Usage(policy.flags4c & 255u) || !std::isfinite(scale) ||
        !std::isfinite(mipScale)) return false;
    NativeTgaLevels prepared;
    if (!PrepareNativeTgaGpu(gpu, bytes, policy, mipmapped, true, &prepared)) return false;
    const NativeTgaPlan &plan = prepared.plan;
    const auto &flags = plan.flags;
    // SetImage resolves a non-height source to the compatible precomputed
    // normal/color usage. Do not run the height producer on its RGB bytes.
    if (!NativeHeightNormal::Usage(flags[0] & 255u)) {
        return UploadNativeTgaLevelsGpu(gpu, prepared, mipmapped, requestedSkip, nameOut);
    }
    std::uint32_t usage = 0u, componentFormat = 0u;
    if (!NativeHeightNormal::Encoding(flags[0] & 255u, plan.format, usage, componentFormat)) return false;
    // Build's checks (start 0, every level).
    const PlugImageLayout &input = plan.layout;
    if (input.Components() != 1u) return false;
    unsigned components = 0u;
    if ((usage == 10u || usage == 11u) && (componentFormat == 0u || componentFormat == 6u)) {
        components = usage == 10u ? 3u : 2u;
    } else if ((usage == 20u || usage == 27u) && componentFormat == 0u) {
        components = 4u;
    } else {
        return false;
    }
    PlugImageLayout layout = input;
    layout.flags = (input.flags & ~0xf81fcu) | (components << 2u) | (componentFormat << 5u) |
            ((flags[0] & 0x100000u) ? 0u : 0x8000u);
    std::uint32_t total = 0u;
    if (!layout.ByteCount(true, &total)) return false;
    const auto count = layout.MipLevels();
    if (count > prepared.levels.size()) return false;
    const vk::Gpu::Bytes output = gpu.Scratch(total);
    vk::Kernels &kernels = gpu.GetKernels();
    const std::string body = std::string(NativeMipKernels::ExactFloat) + NativeHeightKernels::NormalBody;
    const VkPipeline pipeline = kernels.Get("height-normal", body.c_str());
    const auto stride = components * layout.ComponentByteCount();
    std::uint32_t width = layout.width, height = layout.height;
    VkDeviceSize offset = 0u;
    for (unsigned level = 0u; level < count; ++level) {
        struct Push { std::uint32_t srcOffset, dstOffset, width, height, scale, yUp, usage, wide; } push{
                static_cast<std::uint32_t>(prepared.levels[level].offset),
                static_cast<std::uint32_t>(output.offset + offset), width, height, FloatBits(scale),
                (flags[2] & 15u) == 1u ? 1u : 0u, usage, componentFormat == 6u ? 1u : 0u};
        const vk::Gpu::Bytes &source = prepared.levels[level];
        gpu.Record([&](VkCommandBuffer commands) {
            kernels.Run(commands, pipeline, {source.Handle(), output.Handle()}, &push, sizeof push,
                        (width * height + 63u) / 64u);
        }, {source.buffer, output.buffer});
        offset += VkDeviceSize(width) * height * stride;
        width = std::max(width / 2u, 1u);
        height = std::max(height / 2u, 1u);
        scale = static_cast<float>(NativeFloat::Multiply(scale, mipScale));
    }
    return UploadNativeDerivedLevelsGpu(gpu, layout, output, plan.format, flags[0], flags[1], mipmapped, requestedSkip,
                                        nameOut);
}

// UploadNativeHeightEffects on the GPU.
inline bool UploadNativeHeightEffectsGpu(vk::Gpu &gpu, const std::vector<unsigned char> &bytes,
                                         const NativeBitmapMips::Policy &policy, float scale, float mipScale,
                                         bool mipmapped, std::uint32_t requestedSkip, vk::TextureId *nameOut) {
    if (!nameOut || !NativeHeightEffects::Usage(policy.flags4c & 255u) || !std::isfinite(scale) ||
        !std::isfinite(mipScale)) return false;
    NativeTgaLevels prepared;
    if (!PrepareNativeTgaGpu(gpu, bytes, policy, mipmapped, true, &prepared)) return false;
    const NativeTgaPlan &plan = prepared.plan;
    const auto &flags = plan.flags;
    if (!NativeHeightEffects::Usage(flags[0] & 255u)) {
        return UploadNativeTgaLevelsGpu(gpu, prepared, mipmapped, requestedSkip, nameOut);
    }
    bool displacement = false, extraComponent = false, wide = false;
    if (!NativeHeightEffects::Encoding(flags[0] & 255u, plan.format, displacement, extraComponent, wide)) {
        return false;
    }
    const PlugImageLayout &input = plan.layout;
    const auto components = displacement || extraComponent ? 3u : 2u;
    PlugImageLayout layout = input;
    layout.flags = (input.flags & 0xfff07e03u) | (components << 2u) | ((!displacement && wide) ? (6u << 5u) : 0u) |
            ((flags[0] & 0x100000u) ? 0u : 0x8000u);
    std::uint32_t total = 0u;
    if (!layout.ByteCount(true, &total) || layout.MipLevels() > input.MipLevels()) return false;
    const auto levels = layout.MipLevels();
    if (levels > prepared.levels.size()) return false;
    const vk::Gpu::Bytes output = gpu.Scratch(total);
    vk::Kernels &kernels = gpu.GetKernels();
    const VkPipeline pipeline = kernels.Get("height-effects", NativeHeightKernels::EffectsBody);
    // Bytes the producer never writes stay zero.
    gpu.Record([&](VkCommandBuffer commands) {
        vkCmdFillBuffer(commands, output.Handle(), output.offset, (VkDeviceSize(total) + 3u) / 4u * 4u, 0u);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 1u,
                             &barrier, 0u, nullptr, 0u, nullptr);
    }, {output.buffer});
    const bool clampU = ((flags[0] >> 25u) & 3u) != 0u, clampV = ((flags[0] >> 27u) & 3u) != 0u;
    std::uint32_t width = input.width, height = input.height;
    VkDeviceSize offset = 0u;
    for (unsigned level = 0u; level < levels; ++level) {
        if (level + 1u == levels) scale = 0.0f;
        const float factor = static_cast<float>(NativeFloat::Divide(NativeFloat::Multiply(scale, 0.25), 255.0));
        if (!displacement) {
            // Encode fails outside int32; the slopes are at most 1020 * |factor|.
            const double bound = 1021.0 * std::fabs(static_cast<double>(factor)) * (wide ? 32768.0 : 128.0) + 32768.0;
            if (!(bound < 2147483647.0)) return false;
        }
        if (width != 0u && height != 0u) {
            struct Push {
                std::uint32_t srcOffset, dstOffset, width, height, factor, displacement, wide, clampU, clampV;
            } push{static_cast<std::uint32_t>(prepared.levels[level].offset),
                   static_cast<std::uint32_t>(output.offset + offset), width, height, FloatBits(factor),
                   displacement, wide, clampU, clampV};
            const vk::Gpu::Bytes &source = prepared.levels[level];
            gpu.Record([&](VkCommandBuffer commands) {
                kernels.Run(commands, pipeline, {source.Handle(), output.Handle()}, &push, sizeof push,
                            (width * height + 63u) / 64u);
            }, {source.buffer, output.buffer});
        }
        // Three-component layouts still advance by two components per texel.
        offset += VkDeviceSize(width) * height * (displacement ? 3u : 2u * (wide ? 2u : 1u));
        width = displacement ? width / 2u : std::max(width / 2u, 1u);
        height = displacement ? height / 2u : std::max(height / 2u, 1u);
        scale = static_cast<float>(NativeFloat::Multiply(scale, mipScale));
    }
    return UploadNativeDerivedLevelsGpu(gpu, layout, output, plan.format, flags[0], flags[1], mipmapped, requestedSkip,
                                        nameOut);
}

}  // namespace foreverviewer
