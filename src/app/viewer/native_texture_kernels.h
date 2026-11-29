#pragma once

// Texture producers on the GPU: the byte transforms texture loading needs
// (format conversion of native bitmap surfaces, uncompressed DDS rows,
// D3D row order of DXT blocks), as kernels over storage buffers (see
// vk/kernels.h). Each reproduces its CPU reference byte for byte; the CPU
// versions stay only as references for the parity tests.

#include "app/vk/gpu.h"
#include "engine/rendering/native_bitmap_surface.h"

#include <cstdint>
#include <cstring>

namespace foreverviewer {
namespace NativeTextureKernels {

// NativeBitmapSurface::Convert, then what the upload does to its result:
// RGB8 rows widened to BGRA (alpha 255), A2W10V10U10 expanded to RGBA16F
// (glm::packHalf1x16 of max(v / 511, -1) and a / 3). One invocation per
// texel. Source mode 1 repacks 3-component normals first (NormalRgbToBgra);
// mode 2 converts zero texels of 4 components (levels the native loop
// leaves unwritten).
inline constexpr const char *SurfaceBody = R"(
layout(local_size_x = 64) in;
layout(push_constant) uniform Push {
    uint srcOffset, dstOffset, width, height;
    uint components, componentBytes, format, usage;
    uint outStride, sourceMode;
} p;

uint RoundedByte(uint at) { return min(SrcWord16(at) + 127u, 65535u) >> 8u; }
uint SignedByte(uint value) { return uint(min(int(value) - 127, 127)) & 255u; }

// glm::detail::toFloat16 (round half up on the dropped mantissa bits).
uint Half(float f) {
    int i = floatBitsToInt(f);
    int s = (i >> 16) & 0x8000;
    int e = ((i >> 23) & 0xff) - (127 - 15);
    int m = i & 0x7fffff;
    if (e <= 0) {
        if (e < -10) return uint(s);
        m = (m | 0x800000) >> (1 - e);
        if ((m & 0x1000) != 0) m += 0x2000;
        return uint(s | (m >> 13));
    }
    if (e == 0xff - (127 - 15)) {
        if (m == 0) return uint(s | 0x7c00);
        m >>= 13;
        return uint(s | 0x7c00 | m | (m == 0 ? 1 : 0));
    }
    if ((m & 0x1000) != 0) {
        m += 0x2000;
        if ((m & 0x800000) != 0) { m = 0; e += 1; }
    }
    if (e > 30) return uint(s | 0x7c00);
    return uint(s | (e << 10) | (m >> 13));
}

// x / 511 rounded to nearest binary32, ties to even, for |x| <= 512.
float Div511(int x) {
    if (x == 0) return 0.0;
    uint n = uint(abs(x));
    // Normalise the quotient into [1, 2): n * 2^k / 511.
    int k = 0;
    while ((n << k) < 511u) ++k;
    uint num = n << k;
    // 24 quotient bits plus a guard bit, then the sticky remainder.
    uint q = 0u, r = num;
    for (int bit = 0; bit < 25; ++bit) {
        q <<= 1u;
        if (r >= 511u) { r -= 511u; q |= 1u; }
        r <<= 1u;
    }
    uint guard = q & 1u;
    uint mantissa = q >> 1u;
    bool sticky = r != 0u;
    if (guard != 0u && (sticky || (mantissa & 1u) != 0u)) mantissa += 1u;
    int exponent = -k;
    if (mantissa == (1u << 24u)) { mantissa >>= 1u; exponent += 1; }
    uint bits = (uint(exponent + 127) << 23u) | (mantissa & 0x7fffffu);
    float value = uintBitsToFloat(bits);
    return x < 0 ? -value : value;
}

void main() {
    uint texel = LinearId();
    if (texel >= p.width * p.height) return;
    uint stride = p.sourceMode == 3u ? 3u : p.sourceMode != 0u ? 4u : p.components * p.componentBytes;
    uint at = p.srcOffset + texel * (p.sourceMode == 1u ? 3u : p.sourceMode == 3u ? 4u : stride);
    uint s[8];
    for (uint i = 0u; i < 8u; ++i) s[i] = 0u;
    if (p.sourceMode == 1u) {
        s[0] = Src(at); s[1] = Src(at + 1u); s[2] = 0u; s[3] = Src(at + 2u);
    } else if (p.sourceMode == 3u) {
        s[0] = Src(at + 2u); s[1] = Src(at + 1u); s[2] = Src(at);
    } else if (p.sourceMode == 0u) {
        for (uint i = 0u; i < min(stride, 8u); ++i) s[i] = Src(at + i);
    }
    uint comps = p.sourceMode == 3u ? 3u : p.sourceMode != 0u ? 4u : p.components;
    uint cb = p.componentBytes;
    uint out0 = p.dstOffset + texel * p.outStride;
    uint w0 = s[0] | (s[1] << 8u), w1 = s[2] | (s[3] << 8u), w2 = s[4] | (s[5] << 8u), w3 = s[6] | (s[7] << 8u);
    uint r0 = min(w0 + 127u, 65535u) >> 8u, r1 = min(w1 + 127u, 65535u) >> 8u;
    uint r2 = min(w2 + 127u, 65535u) >> 8u, r3 = min(w3 + 127u, 65535u) >> 8u;
    switch (p.format) {
    case 20u:  // Rgb8, widened to BGRA
        Dst(out0, s[0]); Dst(out0 + 1u, s[1]); Dst(out0 + 2u, s[2]); Dst(out0 + 3u, 255u);
        break;
    case 21u:  // Argb8
        if (cb == 2u) { Dst(out0, r2); Dst(out0 + 1u, r1); Dst(out0 + 2u, r0); Dst(out0 + 3u, r3); }
        else if (comps == 4u) { for (uint i = 0u; i < 4u; ++i) Dst(out0 + i, s[i]); }
        else { Dst(out0, 255u); Dst(out0 + 1u, 255u); Dst(out0 + 2u, 255u); Dst(out0 + 3u, s[0]); }
        break;
    case 22u:  // Xrgb8 (the X byte is left zero)
        if (comps == 3u) {
            if (cb == 1u) { Dst(out0, s[0]); Dst(out0 + 1u, s[1]); Dst(out0 + 2u, s[2]); }
            else { Dst(out0, r2); Dst(out0 + 1u, r1); Dst(out0 + 2u, r0); }
        } else { Dst(out0, s[0]); Dst(out0 + 1u, s[0]); Dst(out0 + 2u, s[0]); }
        Dst(out0 + 3u, 0u);
        break;
    case 23u: case 24u: {  // Rgb565, Xrgb1555
        uint b = s[0], g = s[comps == 3u ? 1u : 0u], r = s[comps == 3u ? 2u : 0u];
        DstStore(out0, p.format == 23u ? (b >> 3u) | ((g & 0xfcu) << 3u) | ((r & 0xf8u) << 8u)
                                      : (b >> 3u) | ((g & 0xf8u) << 2u) | ((r & 0xf8u) << 7u), 2u);
        break;
    }
    case 25u:  // Argb1555
        DstStore(out0, (s[0] >> 3u) | ((s[1] & 0xf8u) << 2u) | ((s[2] & 0xf8u) << 7u) | ((s[3] & 0x80u) << 8u), 2u);
        break;
    case 26u:  // Argb4444
        DstStore(out0, (s[0] >> 4u) | (s[1] & 0xf0u) | ((s[2] & 0xf0u) << 4u) | ((s[3] & 0xf0u) << 8u), 2u);
        break;
    case 28u: case 50u:  // A8, L8
        Dst(out0, cb == 1u ? s[0] : r0);
        break;
    case 31u: {  // Abgr2101010
        uint packed = (min(w0 + 31u, 65535u) >> 6u) | ((min(w1 + 31u, 65535u) >> 6u) << 10u) |
                ((min(w2 + 31u, 65535u) >> 6u) << 20u);
        DstStore(out0, packed, 4u);
        break;
    }
    case 67u: {  // Awvu2101010, expanded to RGBA16F
        uint words[3] = uint[3](w0, w1, w2);
        uint packed = 0u;
        for (uint c = 0u; c < 3u; ++c) {
            int value = clamp((int(words[c]) - 32767) / 64, -512, 511);
            packed |= (uint(value) & 1023u) << (10u * c);
        }
        for (uint c = 0u; c < 3u; ++c) {
            int value = int((packed >> (10u * c)) & 1023u);
            DstStore(out0 + 2u * c, Half(max(Div511(value >= 512 ? value - 1024 : value), -1.0)), 2u);
        }
        // float(packed >> 30) / 3: the top bits are never set here (0 / 3).
        DstStore(out0 + 6u, Half(float(packed >> 30u) / 3.0), 2u);
        break;
    }
    case 34u:  // Gr1616
        for (uint i = 0u; i < 4u; ++i) Dst(out0 + i, s[i]);
        break;
    case 51u:  // Al88
        if (comps == 2u && cb == 1u) { Dst(out0, s[0]); Dst(out0 + 1u, s[1]); }
        else { Dst(out0, (p.usage & 255u) == 1u ? s[0] : 0u); Dst(out0 + 1u, (p.usage & 255u) == 1u ? 255u : s[0]); }
        break;
    case 60u:  // Vu88
        Dst(out0, SignedByte(s[0])); Dst(out0 + 1u, SignedByte(s[1]));
        break;
    case 63u:  // Qwvu8888
        if (comps == 3u && cb == 2u) {
            uint words[3] = uint[3](w0, w1, w2);
            for (uint c = 0u; c < 3u; ++c) Dst(out0 + c, uint(clamp((int(words[c]) - 32767) / 256, -127, 127)) & 255u);
            Dst(out0 + 3u, 0u);
        } else {
            Dst(out0, SignedByte(s[2])); Dst(out0 + 1u, SignedByte(s[1])); Dst(out0 + 2u, SignedByte(s[0]));
            Dst(out0 + 3u, comps == 3u ? 0u : SignedByte(s[3]));
        }
        break;
    case 64u:  // Vu1616
        DstStore(out0, w0 - 32767u, 2u); DstStore(out0 + 2u, w1 - 32767u, 2u);
        break;
    case 81u:  // L16
        if (comps == 1u && cb == 2u) { Dst(out0, s[0]); Dst(out0 + 1u, s[1]); }
        else { Dst(out0, 0u); Dst(out0 + 1u, s[0]); }
        break;
    }
}
)";

// DecodeDdsRgbLevel: 24/32-bit uncompressed DDS texels by channel masks to
// RGBA8. One invocation per texel.
inline constexpr const char *DdsRgbBody = R"(
layout(local_size_x = 64) in;
layout(push_constant) uniform Push {
    uint srcOffset, dstOffset, width, height, pixelBytes;
    uint masks[4];
} p;

uint Channel(uint value, uint mask, uint fallback) {
    if (mask == 0u) return fallback;
    uint shift = findLSB(mask);
    uint maximum = mask >> shift;
    uint component = (value & mask) >> shift;
    return (component * 255u + maximum / 2u) / maximum;
}

void main() {
    uint texel = LinearId();
    if (texel >= p.width * p.height) return;
    uint at = p.srcOffset + texel * p.pixelBytes;
    uint value = Src(at) | (Src(at + 1u) << 8u) | (Src(at + 2u) << 16u);
    if (p.pixelBytes == 4u) value |= Src(at + 3u) << 24u;
    uint out0 = p.dstOffset + texel * 4u;
    Dst(out0, Channel(value, p.masks[0], 0u));
    Dst(out0 + 1u, Channel(value, p.masks[1], 0u));
    Dst(out0 + 2u, Channel(value, p.masks[2], 0u));
    Dst(out0 + 3u, Channel(value, p.masks[3], 255u));
}
)";

// PlugImageDxtFlipVertical: DXT blocks in D3D row order (block rows
// swapped in pairs, rows inside each block reversed). One invocation per
// destination block.
inline constexpr const char *DxtFlipBody = R"(
layout(local_size_x = 64) in;
layout(push_constant) uniform Push {
    uint srcOffset, dstOffset, columns, rows, blockBytes, pixelRows, fourCc;
} p;

uint Bit(uint at, uint bit) { return (Src(at + bit / 8u) >> (bit % 8u)) & 1u; }

void main() {
    uint block = LinearId();
    if (block >= p.columns * p.rows) return;
    uint row = block / p.columns, column = block % p.columns;
    // DDS_InvertY swaps row pairs, leaving an odd middle block row intact.
    bool invert = p.rows == 1u || row != p.rows / 2u || p.rows % 2u == 0u;
    uint source = p.srcOffset + ((invert ? p.rows - 1u - row : row) * p.columns + column) * p.blockBytes;
    uint destination = p.dstOffset + block * p.blockBytes;
    for (uint i = 0u; i < p.blockBytes; ++i) Dst(destination + i, Src(source + i));
    if (!invert || p.pixelRows == 1u) return;
    if (p.fourCc == 0x35545844u) {
        // 12-bit alpha index rows in bytes 2..7.
        for (uint byteIndex = 0u; byteIndex < 6u; ++byteIndex) {
            uint value = 0u;
            for (uint b = 0u; b < 8u; ++b) {
                uint bit = byteIndex * 8u + b;
                uint group = bit / 12u;
                uint from = group < p.pixelRows ? (p.pixelRows - 1u - group) * 12u + bit % 12u : bit;
                value |= Bit(source + 2u, from) << b;
            }
            Dst(destination + 2u + byteIndex, value);
        }
    } else if (p.fourCc == 0x33545844u) {
        for (uint pixelRow = 0u; pixelRow < p.pixelRows; ++pixelRow) {
            Dst(destination + 2u * pixelRow, Src(source + 2u * (p.pixelRows - 1u - pixelRow)));
            Dst(destination + 2u * pixelRow + 1u, Src(source + 2u * (p.pixelRows - 1u - pixelRow) + 1u));
        }
    }
    uint colorOffset = p.blockBytes - 4u;
    for (uint pixelRow = 0u; pixelRow < p.pixelRows; ++pixelRow) {
        Dst(destination + colorOffset + pixelRow, Src(source + colorOffset + p.pixelRows - 1u - pixelRow));
    }
}
)";

// DdsFormat's DXT1/3/5 decode to RGBA8 (its integer colour and alpha
// tables, four colours always for DXT3/5). One invocation per texel.
inline constexpr const char *DxtRgbaBody = R"(
layout(local_size_x = 64) in;
layout(push_constant) uniform Push { uint srcOffset, dstOffset, width, height, fourCc; } p;

uvec4 Rgb565(uint value) {
    uint r = (value >> 11u) & 31u, g = (value >> 5u) & 63u, b = value & 31u;
    return uvec4((r * 255u + 15u) / 31u, (g * 255u + 31u) / 63u, (b * 255u + 15u) / 31u, 255u);
}

void main() {
    uint texel = LinearId();
    if (texel >= p.width * p.height) return;
    uint x = texel % p.width, y = texel / p.width;
    bool dxt1 = p.fourCc == 0x31545844u;
    uint blockBytes = dxt1 ? 8u : 16u;
    uint blocksX = (p.width + 3u) / 4u;
    uint block = p.srcOffset + ((y / 4u) * blocksX + x / 4u) * blockBytes;
    uint pixel = (y % 4u) * 4u + (x % 4u);
    uint colorBlock = block + (dxt1 ? 0u : 8u);
    uint first = SrcWord16(colorBlock), second = SrcWord16(colorBlock + 2u);
    uint indices = Src(colorBlock + 4u) | (Src(colorBlock + 5u) << 8u) | (Src(colorBlock + 6u) << 16u) |
            (Src(colorBlock + 7u) << 24u);
    uint index = (indices >> (2u * pixel)) & 3u;
    uvec4 c0 = Rgb565(first), c1 = Rgb565(second);
    uvec4 rgba;
    if (first > second || !dxt1) {
        if (index == 0u) rgba = c0;
        else if (index == 1u) rgba = c1;
        else if (index == 2u) rgba = uvec4((2u * c0.rgb + c1.rgb) / 3u, 255u);
        else rgba = uvec4((c0.rgb + 2u * c1.rgb) / 3u, 255u);
    } else {
        if (index == 0u) rgba = c0;
        else if (index == 1u) rgba = c1;
        else if (index == 2u) rgba = uvec4((c0.rgb + c1.rgb) / 2u, 255u);
        else rgba = uvec4(0u);
    }
    if (p.fourCc == 0x33545844u) {
        rgba.a = ((Src(block + pixel / 2u) >> (4u * (pixel & 1u))) & 15u) * 17u;
    } else if (p.fourCc == 0x35545844u) {
        uint a0 = Src(block), a1 = Src(block + 1u);
        uint bit = 3u * pixel;
        uint lo = Src(block + 2u + bit / 8u) | (Src(block + 3u + min(bit / 8u, 4u)) << 8u);
        uint code = (lo >> (bit % 8u)) & 7u;
        uint alpha;
        if (code == 0u) alpha = a0;
        else if (code == 1u) alpha = a1;
        else if (a0 > a1) alpha = ((7u - (code - 1u)) * a0 + (code - 1u) * a1) / 7u;
        else if (code <= 5u) alpha = ((5u - (code - 1u)) * a0 + (code - 1u) * a1) / 5u;
        else alpha = code == 6u ? 0u : 255u;
        rgba.a = alpha;
    }
    uint out0 = p.dstOffset + texel * 4u;
    Dst(out0, rgba.r); Dst(out0 + 1u, rgba.g); Dst(out0 + 2u, rgba.b); Dst(out0 + 3u, rgba.a);
}
)";

}  // namespace NativeTextureKernels

// The bytes a converted level occupies in its Vulkan format.
inline std::uint32_t NativeSurfaceOutputStride(NativeBitmapSurface::Format format) {
    using F = NativeBitmapSurface::Format;
    if (format == F::Rgb8) return 4u;
    if (format == F::Awvu2101010) return 8u;
    return NativeBitmapSurface::PixelBytes(format);
}

// Converts one level of native bitmap texels already on the GPU (`source`)
// into `level` of `texture`, as UploadNativeBitmapLevel does on the CPU.
// `sourceMode` 1 reads 3-component texels as NormalRgbToBgra's 4, 2 reads
// zeros (4 components; `source` is not read), 3 reads RGBA texels as BGR.
inline bool ConvertNativeBitmapLevel(vk::Gpu &gpu, vk::TextureId texture, NativeBitmapSurface::Format format,
                                     std::uint32_t usage, const PlugImageLayout &image, const vk::Gpu::Bytes &source,
                                     std::uint32_t level, std::uint32_t sourceMode = 0u) {
    const bool repackNormal = sourceMode == 1u || sourceMode == 2u;
    const std::uint32_t outStride = NativeSurfaceOutputStride(format);
    const std::uint32_t components = repackNormal ? 4u : image.Components();
    const std::uint32_t componentBytes = repackNormal ? 1u : image.ComponentByteCount();
    if (outStride == 0u || components < 1u || components > 4u || componentBytes == 0u ||
        (image.Format() != 0u && image.Format() != 6u) || image.Type() != 1u || !image.width || !image.height) {
        return false;
    }
    // The same source-size rules as NativeBitmapSurface::Convert.
    {
        using F = NativeBitmapSurface::Format;
        const std::uint32_t stride = components * componentBytes;
        unsigned required = 1u;
        switch (format) {
        case F::Rgb8: if (components != 3u || componentBytes != 1u) return false; required = 3u; break;
        case F::Argb8: required = componentBytes == 2u ? 8u : components == 4u ? 4u : 1u; break;
        case F::Xrgb8: required = components == 3u ? 3u * componentBytes : 1u; break;
        case F::Rgb565: case F::Xrgb1555: required = components == 3u ? 3u : 1u; break;
        case F::Argb1555: case F::Argb4444: case F::Gr1616: case F::Vu1616: required = 4u; break;
        case F::Abgr2101010: case F::Awvu2101010: required = 6u; break;
        case F::A8: case F::L8: required = componentBytes; break;
        case F::Al88: required = components == 2u && componentBytes == 1u ? 2u : 1u; break;
        case F::Vu88: required = 2u; break;
        case F::Qwvu8888: required = components == 3u ? 3u * componentBytes : 4u; break;
        case F::L16: required = components == 1u && componentBytes == 2u ? 2u : 1u; break;
        default: return false;
        }
        if (stride < required) return false;
    }
    const std::uint32_t texels = image.width * image.height;
    const vk::Gpu::Bytes output = gpu.Scratch(VkDeviceSize(texels) * outStride);
    struct Push {
        std::uint32_t srcOffset, dstOffset, width, height, components, componentBytes, format, usage, outStride,
                sourceMode;
    } push{static_cast<std::uint32_t>(source.offset), static_cast<std::uint32_t>(output.offset), image.width,
           image.height, image.Components(), componentBytes, static_cast<std::uint32_t>(format), usage, outStride,
           sourceMode};
    vk::Kernels &kernels = gpu.GetKernels();
    const VkPipeline pipeline = kernels.Get("surface", NativeTextureKernels::SurfaceBody);
    gpu.Record([&](VkCommandBuffer commands) {
        kernels.Run(commands, pipeline, {source.Handle(), output.Handle()}, &push, sizeof push, (texels + 63u) / 64u);
        gpu.CopyToTexture(commands, texture, level, 0u, output.Handle(), output.offset, image.width, image.height);
    }, {source.buffer, output.buffer});
    return true;
}

// Uncompressed 24/32-bit DDS level on the GPU (DecodeDdsRgbLevel).
inline bool DecodeDdsRgbLevelGpu(vk::Gpu &gpu, vk::TextureId texture, std::uint32_t level,
                                 const vk::Gpu::Bytes &source, std::uint32_t width, std::uint32_t height,
                                 std::uint32_t pixelBytes, const std::uint32_t masks[4], std::uint32_t layer = 0u,
                                 bool requireColorMasks = true) {
    // DecodeDdsRgbLevel refuses images without colour masks; DdsFormat's
    // decode reads such channels as 0.
    if ((pixelBytes != 3u && pixelBytes != 4u) ||
        (requireColorMasks && (masks[0] == 0u || masks[1] == 0u || masks[2] == 0u))) return false;
    const std::uint32_t texels = width * height;
    const vk::Gpu::Bytes output = gpu.Scratch(VkDeviceSize(texels) * 4u);
    struct Push { std::uint32_t srcOffset, dstOffset, width, height, pixelBytes, masks[4]; } push{
            static_cast<std::uint32_t>(source.offset), static_cast<std::uint32_t>(output.offset), width, height,
            pixelBytes, {masks[0], masks[1], masks[2], masks[3]}};
    vk::Kernels &kernels = gpu.GetKernels();
    const VkPipeline pipeline = kernels.Get("dds-rgb", NativeTextureKernels::DdsRgbBody);
    gpu.Record([&](VkCommandBuffer commands) {
        kernels.Run(commands, pipeline, {source.Handle(), output.Handle()}, &push, sizeof push, (texels + 63u) / 64u);
        gpu.CopyToTexture(commands, texture, level, layer, output.Handle(), output.offset, width, height);
    }, {source.buffer, output.buffer});
    return true;
}

// A DXT1/3/5 level decoded to RGBA8 on the GPU (DdsFormat's decode),
// written to `level`/`layer` of an RGBA8 texture.
inline bool DecodeDxtRgbaLevelGpu(vk::Gpu &gpu, vk::TextureId texture, std::uint32_t level,
                                  const vk::Gpu::Bytes &source, std::uint32_t width, std::uint32_t height,
                                  std::uint32_t fourCc, std::uint32_t layer = 0u) {
    if (fourCc != 0x31545844u && fourCc != 0x33545844u && fourCc != 0x35545844u) return false;
    const std::uint32_t texels = width * height;
    const vk::Gpu::Bytes output = gpu.Scratch(VkDeviceSize(texels) * 4u);
    struct Push { std::uint32_t srcOffset, dstOffset, width, height, fourCc; } push{
            static_cast<std::uint32_t>(source.offset), static_cast<std::uint32_t>(output.offset), width, height, fourCc};
    vk::Kernels &kernels = gpu.GetKernels();
    const VkPipeline pipeline = kernels.Get("dxt-rgba", NativeTextureKernels::DxtRgbaBody);
    gpu.Record([&](VkCommandBuffer commands) {
        kernels.Run(commands, pipeline, {source.Handle(), output.Handle()}, &push, sizeof push, (texels + 63u) / 64u);
        gpu.CopyToTexture(commands, texture, level, layer, output.Handle(), output.offset, width, height);
    }, {source.buffer, output.buffer});
    return true;
}

// A DXT level in D3D row order (PlugImageDxtFlipVertical) on the GPU.
inline bool FlipDxtLevelGpu(vk::Gpu &gpu, vk::TextureId texture, std::uint32_t level, const vk::Gpu::Bytes &source,
                            std::uint32_t width, std::uint32_t height, std::uint32_t fourCc) {
    const std::uint32_t blockBytes = fourCc == 0x31545844u ? 8u
            : (fourCc == 0x33545844u || fourCc == 0x35545844u) ? 16u : 0u;
    if (blockBytes == 0u) return false;
    const std::uint32_t columns = (width + 3u) / 4u, rows = (height + 3u) / 4u;
    const std::uint32_t pixelRows = height >= 4u ? 4u : height == 2u ? 2u : 1u;
    const vk::Gpu::Bytes output = gpu.Scratch(VkDeviceSize(columns) * rows * blockBytes);
    struct Push { std::uint32_t srcOffset, dstOffset, columns, rows, blockBytes, pixelRows, fourCc; } push{
            static_cast<std::uint32_t>(source.offset), static_cast<std::uint32_t>(output.offset), columns, rows,
            blockBytes, pixelRows, fourCc};
    vk::Kernels &kernels = gpu.GetKernels();
    const VkPipeline pipeline = kernels.Get("dxt-flip", NativeTextureKernels::DxtFlipBody);
    gpu.Record([&](VkCommandBuffer commands) {
        kernels.Run(commands, pipeline, {source.Handle(), output.Handle()}, &push, sizeof push,
                    (columns * rows + 63u) / 64u);
        gpu.CopyToTexture(commands, texture, level, 0u, output.Handle(), output.offset, width, height);
    }, {source.buffer, output.buffer});
    return true;
}

}  // namespace foreverviewer
