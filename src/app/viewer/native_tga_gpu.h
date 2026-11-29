#pragma once

// Native TGA textures made on the GPU. The CPU decides what CPlugBitmap's
// processing does from the header and the bitmap policy alone (usage
// resolution, borders, alpha, mip chain, keeper format: PlanNativeTga),
// and kernels do the pixel work: import (row order, 16-bit expansion,
// added alpha, borders), the native mip chain (native_mip_kernels.h), the
// first texel's alpha, and the keeper format conversion. The CPU path
// (PrepareNativeTga + UploadPreparedNativeTga) is the reference.

#include "app/viewer/native_bitmap_upload.h"
#include "app/viewer/native_image_mip_skip.h"
#include "app/viewer/native_mip_kernels.h"
#include "engine/rendering/native_bitmap_mips.h"
#include "engine/rendering/native_bitmap_surface.h"
#include "engine/rendering/native_height_effects.h"
#include "engine/rendering/native_height_normal.h"
#include "engine/rendering/plug_image_layout.h"
#include "format/materials/encoded_texture.h"

#include <cstdint>
#include <vector>

namespace foreverviewer {

struct NativeTgaPlan {
    std::uint32_t width = 0u, height = 0u;
    std::uint32_t sourceComponents = 0u;  // bytes per source texel
    std::uint32_t importComponents = 0u;  // after import (2-byte texels become 3)
    std::uint32_t components = 0u;       // after added alpha
    std::size_t pixelOffset = 0u;
    bool topOrigin = false;
    bool borders = false, borderSourceColor = false, borderAlpha = false;
    std::uint32_t borderWidth = 1u, borderColor = 0u;
    bool firstAlphaZero = false;
    std::array<std::uint32_t, 3> flags{};  // the bitmap's flags after processing
    NativeBitmapMips::Policy mipPolicy;    // what ComputeMipMapLevels passes
    bool mips = false;                     // a chain is generated
    PlugImageLayout layout;                // the image's final description
    NativeBitmapSurface::Format format = NativeBitmapSurface::Format::Unknown;
};

namespace NativeTgaPlanDetail {

// CPlugBitmap::SupportsUsage for a file image of `components` channels.
inline bool Supports(std::uint32_t usage, std::uint32_t components) {
    switch (usage) {
    case 0u: return components >= 3u;
    case 1u: return components == 1u || components == 3u;
    case 2u: case 5u: case 6u: case 7u: case 8u: case 9u: case 16u: case 17u: case 19u: case 24u: case 26u:
        return components == 1u;
    case 3u: case 22u: return false;
    case 4u: case 18u: case 21u: return components == 2u;
    case 10u: return components == 3u || components == 4u;
    case 11u: return components == 2u || components == 3u;
    case 14u: case 15u: return components == 1u || components == 2u || components == 4u;
    case 20u: case 27u: return components == 4u;
    case 23u: return true;
    case 28u: return components == 3u;
    default: return false;
    }
}

// CPlugBitmap::SetUsage on the flags.
inline bool SetUsage(std::array<std::uint32_t, 3> &flags, std::uint32_t usage, std::uint32_t components) {
    if ((flags[0] & 255u) == usage) return true;
    if (!Supports(usage, components)) return false;
    switch (usage) {
    case 2u: case 5u: case 6u: case 8u: case 9u: case 16u: case 19u: case 24u: case 26u:
        flags[1] = (flags[1] & ~0x3000u) | (usage == 9u ? 0x1000u : 0u);
        break;
    default: break;
    }
    if (usage == 3u || usage == 15u || usage == 22u) flags[0] &= ~0x100000u;
    flags[0] = (flags[0] & ~0xffu) | (usage & 0xffu);
    return true;
}

// CPlugBitmap::ResolveUnsupportedUsageFromImage for a TGA image.
inline void ResolveUsage(std::array<std::uint32_t, 3> &flags, std::uint32_t components) {
    const std::uint32_t usage = flags[0] & 255u;
    if (Supports(usage, components)) return;
    std::uint32_t fallback = usage;
    switch (usage) {
    case 5u: fallback = 10u; break;
    case 6u: fallback = 11u; break;
    case 10u: fallback = 5u; break;
    case 11u: fallback = 6u; break;
    case 19u: fallback = 20u; break;
    case 20u: fallback = 19u; break;
    case 26u: case 28u: fallback = 27u; break;
    case 27u: fallback = components != 1u ? 28u : 26u; break;
    default: break;
    }
    if (fallback != usage) {
        if (!SetUsage(flags, fallback, components)) SetUsage(flags, 0u, components);
        return;
    }
    if (components == 1u && SetUsage(flags, 1u, components)) return;
    if (components == 2u && SetUsage(flags, 18u, components)) return;
    SetUsage(flags, 0u, components);
}

}  // namespace NativeTgaPlanDetail

// What PrepareNativeTga + UploadPreparedNativeTga do with these bytes,
// without touching texels. False where they fail.
inline bool PlanNativeTga(const std::vector<unsigned char> &bytes, const NativeBitmapMips::Policy &policy,
                          bool mipmapped, NativeTgaPlan *plan, bool heightDerived = false) {
    using namespace NativeTgaPlanDetail;
    const std::uint32_t usage = policy.flags4c & 255u;
    if (!(heightDerived ? (NativeHeightNormal::Usage(usage) || NativeHeightEffects::Usage(usage))
                        : NativeBitmapSurface::StaticUsage(usage)) ||
        (policy.flags4c & 0xff00u) != 0u) return false;
    // CPlugFileTga's header rules.
    const unsigned char *data = bytes.data();
    if (bytes.size() < 18u || data[1] > 1u || data[16] == 0u || data[16] > 32u || (data[17] & 0xd0u) != 0u ||
        ((data[17] & 15u) != 0u && (data[17] & 15u) != 8u)) return false;
    NativeTgaPlan made;
    made.width = data[12] | (static_cast<unsigned>(data[13]) << 8u);
    made.height = data[14] | (static_cast<unsigned>(data[15]) << 8u);
    made.sourceComponents = data[2] == 3u ? 1u : data[16] / 8u;
    if (!made.width || !made.height || (data[2] != 2u && data[2] != 3u) ||
        (data[2] == 2u && data[16] != 16u && data[16] != 24u && data[16] != 32u)) return false;
    made.pixelOffset = 18u + data[0];
    const std::size_t count = static_cast<std::size_t>(made.width) * made.height;
    if (made.pixelOffset > bytes.size() || count > (bytes.size() - made.pixelOffset) / made.sourceComponents) {
        return false;
    }
    made.importComponents = made.sourceComponents == 2u ? 3u : made.sourceComponents;
    if (count > UINT32_MAX / made.importComponents) return false;
    made.topOrigin = (data[17] & 0x20u) != 0u;
    // The import's alpha classification (its automatic-mip flag).
    bool binaryAlpha = made.importComponents == 4u;
    if (binaryAlpha) {
        const unsigned char *alpha = data + made.pixelOffset + 3u;
        for (std::size_t texel = 0u; texel < count && binaryAlpha; ++texel) {
            binaryAlpha = alpha[texel * 4u] == 0u || alpha[texel * 4u] == 255u;
        }
    }
    std::uint32_t components = made.importComponents;
    // PrepareNativeTga's own guards.
    if (policy.flags50 & 0x180000u) {
        const unsigned border = ((policy.flags50 >> 6u) & 3u) + 1u;
        if (border > made.width || border > made.height ||
            (components < 3u && !(policy.flags50 & 0x100000u))) return false;
    }
    if (mipmapped && (made.width > 1u || made.height > 1u) && components < 4u && (policy.flags50 & 8u) &&
        !(policy.flags50 & 0x100000u)) return false;
    std::array<std::uint32_t, 3> flags{policy.flags4c, policy.flags50, policy.flags54};
    // SetImage: borders first (they may add alpha, which drops the
    // automatic-mip classification), then UpdateFromImage.
    if (flags[1] & 0x180000u) {
        made.borders = true;
        made.borderSourceColor = (flags[1] >> 19u) & 1u;
        made.borderAlpha = (flags[1] >> 20u) & 1u;
        made.borderWidth = ((flags[1] >> 6u) & 3u) + 1u;
        made.borderColor = policy.borderColor;
        if (made.borderAlpha && components <= 3u) {
            components = 4u;
            binaryAlpha = false;
        }
        const std::uint32_t first = made.borderSourceColor ? 0u : 3u;
        const std::uint32_t end = std::min(components, made.borderAlpha ? 4u : 3u);
        if (end < first) return false;
    }
    if (binaryAlpha && !(flags[0] & 0x20000000u) && !(flags[1] & 2u)) flags[0] |= 0x200000u;
    flags[0] &= ~0x80000u;
    ResolveUsage(flags, components);
    // SetIsNonPow2Conditional(0) and SetMipMapping(mipmapped) leave these.
    flags[0] &= 0x7fffffffu;
    flags[0] = (flags[0] & ~0x100000u) | (mipmapped ? 0x100000u : 0u);
    // ReGenerate: the chain, then the first texel's alpha.
    std::uint32_t levels = 1u;
    if (mipmapped && !(made.width == 1u && made.height == 1u)) {
        made.mips = true;
        made.mipPolicy = policy;
        made.mipPolicy.flags4c = flags[0];
        made.mipPolicy.flags50 = flags[1];
        made.mipPolicy.flags54 = flags[2];
        for (auto size = std::max(made.width, made.height); size; size >>= 1u) ++levels;
    }
    if (flags[1] & 8u) {
        if (components <= 3u) {
            if (levels != 1u) return false;
            components = 4u;
        }
        made.firstAlphaZero = true;
    }
    made.components = components;
    made.flags = flags;
    made.layout.width = made.width;
    made.layout.height = made.height;
    made.layout.depth = 1u;
    made.layout.flags = 1u | (components << 2u) | (levels << 15u);
    made.format = NativeStaticFormat(made.layout, flags[0], flags[1]);
    *plan = made;
    return true;
}

namespace NativeTgaKernels {

// The import: rows in top-down order, 16-bit texels expanded, alpha
// added, borders written. One invocation per texel of the base level.
inline constexpr const char *ImportBody = R"(
layout(local_size_x = 64) in;
layout(push_constant) uniform Push {
    uint srcOffset, dstOffset, width, height, sourceComponents, importComponents, components, topOrigin;
    uint borders, borderSourceColor, borderAlpha, borderWidth, borderColor;
} p;
void main() {
    uint texel = LinearId();
    if (texel >= p.width * p.height) return;
    uint x = texel % p.width, y = texel / p.width;
    // Destination row y holds source row y, or height - 1 - y for top-origin files.
    uint sourceRow = p.topOrigin != 0u ? p.height - 1u - y : y;
    uint at = p.srcOffset + (sourceRow * p.width + x) * p.sourceComponents;
    uint value[4] = uint[4](0u, 0u, 0u, 0u);
    if (p.sourceComponents == 2u) {
        uint word = Src(at) | (Src(at + 1u) << 8u);
        value[0] = (word & 0x1fu) << 3u;
        value[1] = (word & 0xfc0u) >> 4u;
        value[2] = (word & 0xf800u) >> 8u;
    } else {
        for (uint c = 0u; c < p.importComponents; ++c) value[c] = Src(at + c);
    }
    if (p.components == 4u && p.importComponents < 4u) {
        // AddAlpha_BGRA: the first channels kept (at most three), the rest 0, alpha 255.
        for (uint c = p.importComponents; c < 3u; ++c) value[c] = 0u;
        value[3] = 255u;
    }
    if (p.borders != 0u) {
        uint b = p.borderWidth;
        if (x < b || x >= p.width - b || y < b || y >= p.height - b) {
            uint first = p.borderSourceColor != 0u ? 0u : 3u;
            uint end = min(p.components, p.borderAlpha != 0u ? 4u : 3u);
            for (uint c = first; c < end; ++c) value[c] = (p.borderColor >> (c * 8u)) & 255u;
        }
    }
    uint out0 = p.dstOffset + texel * p.components;
    for (uint c = 0u; c < p.components; ++c) Dst(out0 + c, value[c]);
}
)";

// Force1stPixelAlpha0: byte 3 of each level's first texel.
inline constexpr const char *FirstAlphaBody = R"(
layout(local_size_x = 64) in;
layout(push_constant) uniform Push { uint count; uint offsets[30]; } p;
void main() {
    uint level = LinearId();
    if (level >= p.count) return;
    Dst(p.offsets[level] + 3u, 0u);
}
)";

// TgaFormat::DecodeRgba's texel stage: RGBA rows from uncompressed or
// run-length texels, origin flips applied. One invocation per output
// texel; run-length images find their packet in a table the CPU made
// while checking the stream (first texel and source offset per packet).
inline constexpr const char *RgbaBody = R"(
layout(local_size_x = 64) in;
layout(push_constant) uniform Push {
    uint srcOffset, dstOffset, width, height, bytesPerPixel, grayscale, topOrigin, rightOrigin;
    uint packets, tableOffset;
} p;
void main() {
    uint texel = LinearId();
    if (texel >= p.width * p.height) return;
    // texel is the stored (file order) texel.
    uint storedY = texel / p.width, storedX = texel % p.width;
    uint at;
    if (p.packets == 0u) {
        at = p.srcOffset + texel * p.bytesPerPixel;
    } else {
        // Last packet whose first texel <= texel.
        uint low = 0u, high = p.packets - 1u;
        while (low < high) {
            uint middle = (low + high + 1u) / 2u;
            if (auxWords[p.tableOffset / 4u + 2u * middle] <= texel) low = middle; else high = middle - 1u;
        }
        uint first = auxWords[p.tableOffset / 4u + 2u * low];
        uint source = auxWords[p.tableOffset / 4u + 2u * low + 1u];
        bool run = (Src(p.srcOffset + source) & 0x80u) != 0u;
        at = p.srcOffset + source + 1u + (run ? 0u : (texel - first) * p.bytesPerPixel);
    }
    uint y = p.topOrigin != 0u ? p.height - 1u - storedY : storedY;
    uint x = p.rightOrigin != 0u ? p.width - 1u - storedX : storedX;
    uint out0 = p.dstOffset + (y * p.width + x) * 4u;
    if (p.grayscale != 0u) {
        uint g = Src(at);
        Dst(out0, g); Dst(out0 + 1u, g); Dst(out0 + 2u, g); Dst(out0 + 3u, 255u);
    } else {
        Dst(out0, Src(at + 2u)); Dst(out0 + 1u, Src(at + 1u)); Dst(out0 + 2u, Src(at));
        Dst(out0 + 3u, p.bytesPerPixel == 4u ? Src(at + 3u) : 255u);
    }
}
)";

}  // namespace NativeTgaKernels

// TgaFormat::DecodeRgba on the GPU into RGBA8 texels in scratch memory.
// False where DecodeRgba returns nothing.
inline bool DecodeTgaRgbaBytesGpu(vk::Gpu &gpu, const std::vector<unsigned char> &bytes, vk::Gpu::Bytes *output,
                                  std::uint32_t *widthOut, std::uint32_t *heightOut) {
    std::vector<std::uint32_t> table;
    const auto layout = EncodedTexture::Detail::Tga(bytes.data(), bytes.size(), &table);
    if (!layout) return false;
    const unsigned char *data = bytes.data();
    const std::uint32_t width = layout->width, height = layout->height;
    const std::size_t pixelCount = std::size_t(width) * height;
    std::size_t sourceEnd = layout->pixelOffset + pixelCount * layout->bytesPerPixel;
    if (layout->runLength) {
        // Past the last packet.
        const std::size_t last = layout->pixelOffset + table.back();
        const std::size_t count = (data[last] & 0x7fu) + 1u;
        sourceEnd = last + 1u + ((data[last] & 0x80u) ? layout->bytesPerPixel : count * layout->bytesPerPixel);
    }
    const vk::Gpu::Bytes source = gpu.StageBytes(data + layout->pixelOffset, sourceEnd - layout->pixelOffset);
    const vk::Gpu::Bytes packets = table.empty() ? gpu.Scratch(4u)
                                                 : gpu.StageBytes(table.data(), table.size() * sizeof(std::uint32_t));
    *output = gpu.Scratch(pixelCount * 4u);
    struct Push {
        std::uint32_t srcOffset, dstOffset, width, height, bytesPerPixel, grayscale, topOrigin, rightOrigin;
        std::uint32_t packets, tableOffset;
    } push{static_cast<std::uint32_t>(source.offset), static_cast<std::uint32_t>(output->offset), width, height,
           layout->bytesPerPixel, layout->grayscale, (data[17] & 0x20u) != 0u, (data[17] & 0x10u) != 0u,
           static_cast<std::uint32_t>(table.size() / 2u), static_cast<std::uint32_t>(packets.offset)};
    vk::Kernels &kernels = gpu.GetKernels();
    const VkPipeline pipeline = kernels.Get("tga-rgba", NativeTgaKernels::RgbaBody);
    const vk::Gpu::Bytes made = *output;
    gpu.Record([&](VkCommandBuffer commands) {
        kernels.Run(commands, pipeline, {source.Handle(), made.Handle(), packets.Handle()}, &push, sizeof push,
                    static_cast<std::uint32_t>((pixelCount + 63u) / 64u));
    }, {source.buffer, packets.buffer, made.buffer});
    if (widthOut) *widthOut = width;
    if (heightOut) *heightOut = height;
    return true;
}

// TgaFormat::DecodeRgba on the GPU into an RGBA8 texture (`levels` mips,
// level 0 written; the caller generates the rest as UploadRgbaTexture
// does). False where DecodeRgba returns nothing.
inline bool DecodeTgaRgbaGpu(vk::Gpu &gpu, const std::vector<unsigned char> &bytes, bool mipmapped,
                             const char *name, vk::TextureId *textureOut, std::uint32_t *widthOut,
                             std::uint32_t *heightOut) {
    vk::Gpu::Bytes output;
    std::uint32_t width = 0u, height = 0u;
    if (!DecodeTgaRgbaBytesGpu(gpu, bytes, &output, &width, &height)) return false;
    std::uint32_t levels = 1u;
    if (mipmapped) {
        for (std::uint32_t axis = std::max(width, height); axis > 1u; axis /= 2u) ++levels;
    }
    vk::ImageDesc desc;
    desc.format = VK_FORMAT_R8G8B8A8_UNORM;
    desc.width = width;
    desc.height = height;
    desc.mipLevels = levels;
    const vk::TextureId texture = gpu.CreateTexture(desc, name);
    gpu.Record([&](VkCommandBuffer commands) {
        gpu.CopyToTexture(commands, texture, 0u, 0u, output.Handle(), output.offset, width, height);
    }, {output.buffer});
    *textureOut = texture;
    if (widthOut) *widthOut = width;
    if (heightOut) *heightOut = height;
    return true;
}

// The processed image of a native TGA on the GPU: every level's bytes
// (format 0, plan.components channels).
struct NativeTgaLevels {
    NativeTgaPlan plan;
    std::vector<vk::Gpu::Bytes> levels;  // offset = the level's first byte
};

// PrepareNativeTga on the GPU: false where it fails.
inline bool PrepareNativeTgaGpu(vk::Gpu &gpu, const std::vector<unsigned char> &bytes,
                                const NativeBitmapMips::Policy &policy, bool mipmapped, bool heightDerived,
                                NativeTgaLevels *out) {
    NativeTgaPlan &plan = out->plan;
    if (!PlanNativeTga(bytes, policy, mipmapped, &plan, heightDerived)) return false;
    const std::size_t texels = std::size_t(plan.width) * plan.height;
    const std::size_t baseSize = texels * plan.components;
    const vk::Gpu::Bytes source = gpu.StageBytes(bytes.data() + plan.pixelOffset, texels * plan.sourceComponents);
    const vk::Gpu::Bytes base = gpu.Scratch(baseSize);
    vk::Kernels &kernels = gpu.GetKernels();
    {
        struct Push {
            std::uint32_t srcOffset, dstOffset, width, height, sourceComponents, importComponents, components,
                    topOrigin, borders, borderSourceColor, borderAlpha, borderWidth, borderColor;
        } push{static_cast<std::uint32_t>(source.offset), static_cast<std::uint32_t>(base.offset), plan.width,
               plan.height, plan.sourceComponents, plan.importComponents, plan.components, plan.topOrigin,
               plan.borders, plan.borderSourceColor, plan.borderAlpha, plan.borderWidth, plan.borderColor};
        const VkPipeline pipeline = kernels.Get("tga-import", NativeTgaKernels::ImportBody);
        gpu.Record([&](VkCommandBuffer commands) {
            kernels.Run(commands, pipeline, {source.Handle(), base.Handle()}, &push, sizeof push,
                        static_cast<std::uint32_t>((texels + 63u) / 64u));
        }, {source.buffer, base.buffer});
    }
    GpuMipChain chain;
    if (plan.mips && !GenerateNativeMipsGpu(gpu, base, baseSize, plan.width, plan.height, 1u, plan.components, 0u,
                                            false, plan.mipPolicy, &chain)) {
        return false;
    }
    out->levels.clear();
    out->levels.push_back(base);
    for (const VkDeviceSize offset : chain.offsets) out->levels.push_back({chain.levels.buffer, offset});
    if (plan.firstAlphaZero) {
        const VkPipeline pipeline = kernels.Get("tga-first-alpha", NativeTgaKernels::FirstAlphaBody);
        gpu.Record([&](VkCommandBuffer commands) {
            for (const vk::Gpu::Bytes &level : out->levels) {
                struct Push { std::uint32_t count; std::uint32_t offsets[30]; } push{};
                push.count = 1u;
                push.offsets[0] = static_cast<std::uint32_t>(level.offset);
                kernels.Run(commands, pipeline, {VK_NULL_HANDLE, level.Handle()}, &push, sizeof push, 1u);
            }
        }, {base.buffer, chain.levels.buffer});
    }
    return true;
}

// Uploads processed levels (from `skip`) converted to the keeper format,
// as UploadPreparedNativeTga does.
inline bool UploadNativeTgaLevelsGpu(vk::Gpu &gpu, const NativeTgaLevels &prepared, bool mipmapped,
                                     std::uint32_t requestedSkip, vk::TextureId *textureOut) {
    const NativeTgaPlan &plan = prepared.plan;
    if (plan.format == NativeBitmapSurface::Format::Unknown) return false;
    const bool repackNormal = (plan.flags[0] & 255u) == 28u;
    if (repackNormal && plan.components != 3u) return false;
    const std::uint32_t levels = static_cast<std::uint32_t>(prepared.levels.size());
    const std::uint32_t skip = mipmapped
            ? std::min(NativeImageMipSkip(plan.width, plan.height, plan.flags[1], requestedSkip), levels - 1u) : 0u;
    const vk::TextureId texture = CreateNativeBitmapTexture(
            gpu, plan.format, std::max(plan.width >> skip, 1u), std::max(plan.height >> skip, 1u), levels - skip,
            mipmapped);
    if (texture == 0u) return false;
    std::uint32_t width = plan.width, height = plan.height;
    for (std::uint32_t index = 0u; index < levels; ++index) {
        if (index >= skip) {
            PlugImageLayout description = plan.layout;
            description.width = width;
            description.height = height;
            std::uint32_t sourceMode = 0u;
            if (repackNormal) {
                // The original loop halves without clamping. Once either axis
                // becomes zero, SetPixels' zero-initialized tail is left intact.
                sourceMode = (plan.width >> index) && (plan.height >> index) ? 1u : 2u;
                description.flags = (description.flags & ~0x1cu) | (4u << 2u);
            }
            if (!ConvertNativeBitmapLevel(gpu, texture, plan.format, plan.flags[0], description,
                                          prepared.levels[index], index - skip, sourceMode)) {
                gpu.DestroyTexture(texture);
                return false;
            }
        }
        width = std::max(width / 2u, 1u);
        height = std::max(height / 2u, 1u);
    }
    *textureOut = texture;
    return true;
}

// A native TGA texture made on the GPU (PrepareNativeTga +
// UploadPreparedNativeTga).
inline bool UploadNativeTgaGpu(vk::Gpu &gpu, const std::vector<unsigned char> &bytes,
                               const NativeBitmapMips::Policy &policy, bool mipmapped, std::uint32_t requestedSkip,
                               vk::TextureId *textureOut) {
    NativeTgaLevels prepared;
    return textureOut != nullptr && PrepareNativeTgaGpu(gpu, bytes, policy, mipmapped, false, &prepared) &&
            UploadNativeTgaLevelsGpu(gpu, prepared, mipmapped, requestedSkip, textureOut);
}

}  // namespace foreverviewer
