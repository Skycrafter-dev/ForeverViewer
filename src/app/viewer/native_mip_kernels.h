#pragma once

// NativeBitmapMips::Generate on the GPU: the native CPlugBitmap mip chain
// (Gaussian 4x4 for power-of-two images, the NP2 box/tent weights, volume
// boxes), its per-texel processing (borders, alpha fade, normal
// renormalisation) and the post-chain alpha threshold. The arithmetic is
// the reference's: binary32 products and sums rounded once each (precise,
// no contraction), and divisions and square roots correctly rounded in
// integer arithmetic (the reference rounds binary64 results to 24 bits,
// which for these operations equals the correctly rounded binary32).

#include "app/vk/gpu.h"
#include "engine/core/native_float.h"
#include "engine/rendering/native_bitmap_mips.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace foreverviewer {
namespace NativeMipKernels {

// Correctly rounded binary32 division and square root of positive normal
// values, for kernels that must match a CPU reference bit for bit.
inline constexpr const char *ExactFloat = R"(
// a / b, both positive and normal, rounded to nearest even.
float DivRN(float a, float b) {
    uint ia = floatBitsToUint(a), ib = floatBitsToUint(b);
    int ea = int(ia >> 23u) - 127, eb = int(ib >> 23u) - 127;
    uint ma = (ia & 0x7fffffu) | 0x800000u, mb = (ib & 0x7fffffu) | 0x800000u;
    int exponent = ea - eb;
    if (ma < mb) { ma <<= 1u; exponent -= 1; }
    // ma / mb in [1, 2): 24 quotient bits, then guard and sticky.
    uint q = 0u, r = ma;
    for (int bit = 0; bit < 25; ++bit) {
        q <<= 1u;
        if (r >= mb) { r -= mb; q |= 1u; }
        r <<= 1u;
    }
    uint guard = q & 1u;
    uint mantissa = q >> 1u;
    if (guard != 0u && (r != 0u || (mantissa & 1u) != 0u)) mantissa += 1u;
    if (mantissa == 0x1000000u) { mantissa >>= 1u; exponent += 1; }
    return uintBitsToFloat((uint(exponent + 127) << 23u) | (mantissa & 0x7fffffu));
}

// 64-bit helpers over (high, low) pairs.
bool Less64(uint ah, uint al, uint bh, uint bl) { return ah < bh || (ah == bh && al < bl); }

// sqrt(x), x positive and normal, rounded to nearest (ties cannot occur).
float SqrtRN(float x) {
    uint ix = floatBitsToUint(x);
    int k = int(ix >> 23u) - 150;  // x = m * 2^k
    uint m = (ix & 0x7fffffu) | 0x800000u;
    // N = m * 2^s in [2^46, 2^48) with k - s even: sqrt(N) has 24 bits and
    // sqrt(x) = sqrt(N) * 2^((k - s) / 2).
    uint s = ((k - 23) & 1) == 0 ? 23u : 24u;
    uint nh = m >> (32u - s), nl = m << s;
    uint r = uint(sqrt(float(m) * exp2(float(s))));
    // Floor of sqrt(N) by correcting the estimate.
    for (int i = 0; i < 8; ++i) {
        uint hi, lo;
        umulExtended(r, r, hi, lo);
        if (Less64(nh, nl, hi, lo)) { --r; continue; }
        umulExtended(r + 1u, r + 1u, hi, lo);
        if (!Less64(nh, nl, hi, lo)) { ++r; continue; }
        break;
    }
    // Round: (r + 1/2)^2 = r^2 + r + 1/4, so N - r^2 > r rounds up.
    uint hi, lo, borrow;
    umulExtended(r, r, hi, lo);
    uint dl = usubBorrow(nl, lo, borrow);
    uint dh = nh - hi - borrow;
    if (dh != 0u || dl > r) r += 1u;
    int exponent = 23 + (k - int(s)) / 2;
    if (r == 0x1000000u) { r >>= 1u; exponent += 1; }
    return uintBitsToFloat((uint(exponent + 127) << 23u) | (r & 0x7fffffu));
}
)";

inline constexpr const char *GenerateBody = R"(
layout(local_size_x = 64) in;
layout(push_constant) uniform Push {
    uint srcOffset, dstOffset, width, height, depth, nw, nh, nd;
    uint components, stride, volume, pot, level, count, flags4c, flags50;
    uint borderColor, alphaFactor, alphaBias, ratio, reciprocalX, reciprocalY;
} p;

const uint GaussianBits[16] = uint[16](
    0x3a12d802u, 0x3c38b579u, 0x3c38b579u, 0x3a12d802u, 0x3c38b579u, 0x3e685679u, 0x3e685679u, 0x3c38b579u,
    0x3c38b579u, 0x3e685679u, 0x3e685679u, 0x3c38b579u, 0x3a12d802u, 0x3c38b579u, 0x3c38b579u, 0x3a12d802u);

// TexelAddress (00840c70) for power-of-two axes, and the NP2 producer's
// edge handling (no mask) otherwise.
int Address(uint mode, int index, uint size, bool pot) {
    if (index >= 0 && uint(index) < size) return index;
    int n = int(size);
    if (mode == 0u) return pot ? index & (n - 1) : (index % n + n) % n;
    if (mode == 1u) {
        int mirrored = index < 0 ? -index : (pot ? 8 : 2) * n - index - 1;
        return pot ? mirrored & (n - 1) : mirrored;
    }
    if (mode == 2u) return index < 0 ? 0 : n - 1;
    return index;
}

uint ReadComponent(uint component) {
    uint at = p.srcOffset + component * p.stride;
    return p.stride == 1u ? Src(at) : Src(at) | (Src(at + 1u) << 8u);
}

uint NearestEven(float value) {
    uint integer = uint(value);
    precise float fraction = value - float(integer);
    return integer + ((fraction > 0.5 || (fraction == 0.5 && (integer & 1u) != 0u)) ? 1u : 0u);
}

uint TruncatedAlpha(float value) {
    if (isnan(value) || isinf(value) || value <= -2147483649.0 || value >= 2147483648.0) return 0u;
    return uint(int(value)) & 255u;
}

const uint NormalEpsilonBits = 0x2edbe6feu;

void Normalize(inout float x, inout float y, inout float z, bool first) {
    precise float zz = z * z, xx = x * x, yy = y * y;
    precise float length2 = first ? (zz + yy) + xx : (zz + xx) + yy;
    if (length2 > uintBitsToFloat(NormalEpsilonBits)) {
        float length = SqrtRN(length2);
        float reciprocal = DivRN(1.0, length);
        precise float nx = x * reciprocal, ny = y * reciprocal, nz = z * reciprocal;
        x = nx; y = ny; z = nz;
    }
}

uint Encode(float component) {
    precise float value = component * 127.0 + 127.0;
    int integer = int(value);
    return integer < 0 ? 254u : min(uint(integer), 254u);
}

void Normal(inout uint pixel[4], uint usage) {
    uint ix = usage == 27u ? 3u : 2u;
    uint iy = usage == 20u ? 0u : 1u;
    uint iz = usage == 20u ? 3u : 0u;
    // Divide(byte, 127) rounds like DivRN; 0 stays 0.
    precise float x = (pixel[ix] == 0u ? 0.0 : DivRN(float(pixel[ix]), 127.0)) + -1.0;
    precise float y = (pixel[iy] == 0u ? 0.0 : DivRN(float(pixel[iy]), 127.0)) + -1.0;
    precise float z = (pixel[iz] == 0u ? 0.0 : DivRN(float(pixel[iz]), 127.0)) + -1.0;
    Normalize(x, y, z, true);
    float ratio = uintBitsToFloat(p.ratio);
    precise float dx = 0.0 + -x, dy = 0.0 + -y, dz = 1.0 + -z;
    precise float rx = x + dx * ratio, ry = y + dy * ratio, rz = z + dz * ratio;
    x = rx; y = ry; z = rz;
    Normalize(x, y, z, false);
    pixel[ix] = Encode(x); pixel[iy] = Encode(y); pixel[iz] = Encode(z);
}

void main() {
    uint texel = LinearId();
    if (texel >= p.nw * p.nh * p.nd) return;
    uint x = texel % p.nw, y = (texel / p.nw) % p.nh, z = texel / (p.nw * p.nh);
    bool volume = p.volume != 0u, pot = p.pot != 0u;
    precise float sum[4] = float[4](0.0, 0.0, 0.0, 0.0);
    float wx[3] = float[3](0.5, 0.5, 0.0), wy[3] = float[3](0.5, 0.5, 0.0);
    if (!volume && !pot) {
        if ((p.width & 1u) != 0u) {
            float reciprocal = uintBitsToFloat(p.reciprocalX);
            precise float a = float(p.nw - x) * reciprocal, b = float(p.nw) * reciprocal, c = float(x + 1u) * reciprocal;
            wx = float[3](a, b, c);
        }
        if ((p.height & 1u) != 0u) {
            float reciprocal = uintBitsToFloat(p.reciprocalY);
            precise float a = float(p.nh - y) * reciprocal, b = float(p.nh) * reciprocal, c = float(y + 1u) * reciprocal;
            wy = float[3](a, b, c);
        }
    }
    uint txCount = volume ? 2u : pot ? 4u : 2u + (p.width & 1u);
    uint tyCount = volume ? 2u : pot ? 4u : 2u + (p.height & 1u);
    uint addressU = (p.flags4c >> 25u) & 3u, addressV = (p.flags4c >> 27u) & 3u;
    for (uint tz = 0u; tz < (volume ? 2u : 1u); ++tz) {
        uint sz = min(2u * z + tz, p.depth - 1u);
        for (uint ty = 0u; ty < tyCount; ++ty) {
            uint sy = volume ? min(2u * y + ty, p.height - 1u)
                             : uint(Address(addressV, int(2u * y + ty) - (pot ? 1 : 0), p.height, pot));
            for (uint tx = 0u; tx < txCount; ++tx) {
                uint sx = volume ? min(2u * x + tx, p.width - 1u)
                                 : uint(Address(addressU, int(2u * x + tx) - (pot ? 1 : 0), p.width, pot));
                precise float weight = volume ? 1.0 : pot ? uintBitsToFloat(GaussianBits[4u * ty + tx]) : wx[tx] * wy[ty];
                uint source = ((sz * p.height + sy) * p.width + sx) * p.components;
                for (uint c = 0u; c < p.components; ++c) {
                    precise float product = float(ReadComponent(source + c)) * weight;
                    sum[c] = sum[c] + product;
                }
            }
        }
    }
    uint pixel[4] = uint[4](0u, 0u, 0u, 0u);
    for (uint c = 0u; c < p.components; ++c) {
        precise float value = volume ? sum[c] * 0.125 : sum[c];
        pixel[c] = NearestEven(value);
    }
    if (!volume && pot && p.stride == 1u) {
        // ProcessPixel.
        uint border = ((p.flags50 >> 6u) & 3u) + 1u;
        if ((p.flags50 & 0x180000u) != 0u &&
            (y < border || y >= p.nh - border || x < border || x >= p.nw - border)) {
            uint first = (p.flags50 & 0x80000u) != 0u ? 0u : 3u;
            uint end = min(p.components, (p.flags50 & 0x100000u) != 0u ? 4u : 3u);
            for (uint c = first; c < end; ++c) pixel[c] = (p.borderColor >> (8u * c)) & 255u;
        }
        if (p.components == 4u && (p.flags4c & 0x20000000u) != 0u) {
            precise float faded = float(pixel[3] & 255u) * uintBitsToFloat(p.alphaFactor) + uintBitsToFloat(p.alphaBias);
            pixel[3] = TruncatedAlpha(faded);
        }
        uint usage = p.flags4c & 255u;
        if (usage == 10u || usage == 20u || usage == 27u || usage == 28u) {
            for (uint c = 0u; c < 4u; ++c) pixel[c] &= 255u;
            Normal(pixel, usage);
        }
    }
    uint destination = p.dstOffset + texel * p.components * p.stride;
    for (uint c = 0u; c < p.components; ++c) {
        Dst(destination + c * p.stride, pixel[c]);
        if (p.stride == 2u) Dst(destination + c * p.stride + 1u, pixel[c] >> 8u);
    }
}
)";

// The post-chain alpha threshold (alpha byte at texel * components + 3,
// in bytes even for 16-bit components).
inline constexpr const char *AlphaThresholdBody = R"(
layout(local_size_x = 64) in;
layout(push_constant) uniform Push { uint offset, pixels, components, mode; } p;
void main() {
    uint texel = LinearId();
    if (texel >= p.pixels) return;
    uint at = p.offset + texel * p.components + 3u;
    uint alpha = uint(dst[at]);
    if (alpha > 127u) dst[at] = uint8_t(255u);
    else if (p.mode == 1u) dst[at] = uint8_t(0u);
}
)";

}  // namespace NativeMipKernels

inline std::uint32_t FloatBits(float value) {
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}

// A mip chain made on the GPU: every level after the base, back to back
// in `levels` (offsets in `offsets`, sizes in `sizes`).
struct GpuMipChain {
    vk::Gpu::Bytes levels;
    std::vector<VkDeviceSize> offsets;
    std::vector<VkDeviceSize> sizes;
};

// NativeBitmapMips::Generate's contract: false where it returns false,
// else the levels after the base. `base` holds the base level on the GPU.
inline bool GenerateNativeMipsGpu(vk::Gpu &gpu, const vk::Gpu::Bytes &base, std::size_t baseSize, std::uint32_t width,
                                  std::uint32_t height, std::uint32_t depth, unsigned components, unsigned format,
                                  bool volume, const NativeBitmapMips::Policy &policy, GpuMipChain *chain) {
    using namespace NativeBitmapMips;
    // The reference's checks, in order.
    if (!width || !height || !depth || components < 1u || components > 4u || (format != 0u && format != 6u)) {
        return false;
    }
    const unsigned stride = format == 6u ? 2u : 1u;
    const std::uint64_t planePixels = static_cast<std::uint64_t>(width) * height;
    if (planePixels > UINT32_MAX / (components * stride)) return false;
    const auto planeBytes = planePixels * components * stride;
    if (depth > UINT32_MAX / planeBytes || planeBytes * depth != baseSize) return false;
    const bool pot = PowerOfTwo(width) && PowerOfTwo(height);
    if ((volume && (!pot || !PowerOfTwo(depth))) || (!volume && depth != 1u)) return false;
    if (!volume && !pot && format == 6u) return false;
    const unsigned usage = policy.flags4c & 255u;
    if (!volume && pot && format == 0u &&
        (((usage == 10u || usage == 28u) && components < 3u) || ((usage == 20u || usage == 27u) && components < 4u))) {
        return false;
    }
    unsigned count = 0u;
    for (auto size = std::max({width, height, depth}); size; size >>= 1u) ++count;
    // Taps the reference leaves outside the image make it reject the chain:
    // border addressing on power-of-two axes (the first and last taps), and
    // on NP2 axes of one texel (three taps) mirror or border addressing.
    const unsigned addressU = (policy.flags4c >> 25u) & 3u, addressV = (policy.flags4c >> 27u) & 3u;
    if (count > 1u && !volume && pot && (addressU == 3u || addressV == 3u)) return false;
    if (!volume && !pot) {
        std::uint32_t w = width, h = height;
        for (unsigned level = 1u; level < count; ++level) {
            if ((w == 1u && (addressU == 1u || addressU == 3u)) || (h == 1u && (addressV == 1u || addressV == 3u))) {
                return false;
            }
            w = std::max(w / 2u, 1u);
            h = std::max(h / 2u, 1u);
        }
    }
    std::uint64_t total = baseSize, chainBytes = 0u;
    chain->offsets.clear();
    chain->sizes.clear();
    {
        std::uint32_t w = width, h = height, d = depth;
        for (unsigned level = 1u; level < count; ++level) {
            const auto nw = std::max(w / 2u, 1u), nh = std::max(h / 2u, 1u), nd = std::max(d / 2u, 1u);
            const auto size = static_cast<std::uint64_t>(nw) * nh * nd * components * stride;
            total += size;
            if (total > UINT32_MAX) return false;
            chain->offsets.push_back(chainBytes);
            chain->sizes.push_back(size);
            chainBytes += (size + 15u) / 16u * 16u;
            w = nw; h = nh; d = nd;
        }
    }
    if (count <= 1u) return true;
    chain->levels = gpu.Scratch(chainBytes);
    for (auto &offset : chain->offsets) offset += chain->levels.offset;
    vk::Kernels &kernels = gpu.GetKernels();
    const std::string body = std::string(NativeMipKernels::ExactFloat) + NativeMipKernels::GenerateBody;
    const VkPipeline generate = kernels.Get("mips", body.c_str());
    const VkPipeline threshold = kernels.Get("mips-alpha", NativeMipKernels::AlphaThresholdBody);
    const bool alphaPass = !volume && pot && components >= 4u && (policy.flags54 & 0x1000000u) &&
            (policy.flags4c & 0x200000u) && ((policy.flags50 >> 8u) & 3u) < 2u;
    gpu.Record([&](VkCommandBuffer commands) {
        std::uint32_t w = width, h = height, d = depth;
        VkBuffer sourceBuffer = base.Handle();
        VkDeviceSize sourceOffset = base.offset;
        for (unsigned level = 1u; level < count; ++level) {
            const auto nw = std::max(w / 2u, 1u), nh = std::max(h / 2u, 1u), nd = std::max(d / 2u, 1u);
            struct Push {
                std::uint32_t srcOffset, dstOffset, width, height, depth, nw, nh, nd;
                std::uint32_t components, stride, volume, pot, level, count, flags4c, flags50;
                std::uint32_t borderColor, alphaFactor, alphaBias, ratio, reciprocalX, reciprocalY;
            } push{};
            push.srcOffset = static_cast<std::uint32_t>(sourceOffset);
            push.dstOffset = static_cast<std::uint32_t>(chain->offsets[level - 1u]);
            push.width = w; push.height = h; push.depth = d; push.nw = nw; push.nh = nh; push.nd = nd;
            push.components = components; push.stride = stride; push.volume = volume; push.pot = pot;
            push.level = level; push.count = count; push.flags4c = policy.flags4c; push.flags50 = policy.flags50;
            push.borderColor = policy.borderColor;
            // ProcessPixel's per-level scalars, as the reference computes them.
            using namespace NativeFloat;
            const float factor = policy.alphaFactors.empty()
                    ? static_cast<float>(Divide(count - level - 1u, count - 1u))
                    : policy.alphaFactors[std::min<std::size_t>(level, policy.alphaFactors.size() - 1u)];
            const float difference = static_cast<float>(Add(1.0, -factor));
            const float bias = static_cast<float>(Multiply(Multiply(difference, policy.lowerAlpha), 255.0));
            push.alphaFactor = FloatBits(factor);
            push.alphaBias = FloatBits(bias);
            push.ratio = FloatBits(static_cast<float>(Divide(level, count - 1u)));
            push.reciprocalX = FloatBits(static_cast<float>(Divide(1.0, 2u * nw + 1u)));
            push.reciprocalY = FloatBits(static_cast<float>(Divide(1.0, 2u * nh + 1u)));
            const std::uint32_t texels = nw * nh * nd;
            kernels.Run(commands, generate, {sourceBuffer, chain->levels.Handle()}, &push, sizeof push,
                        (texels + 63u) / 64u);
            sourceBuffer = chain->levels.Handle();
            sourceOffset = chain->offsets[level - 1u];
            w = nw; h = nh; d = nd;
        }
        if (alphaPass) {
            for (std::size_t level = 0u; level < chain->offsets.size(); ++level) {
                struct Push { std::uint32_t offset, pixels, components, mode; } push{
                        static_cast<std::uint32_t>(chain->offsets[level]),
                        static_cast<std::uint32_t>(chain->sizes[level] / (components * stride)), components,
                        (policy.flags50 >> 8u) & 3u};
                kernels.Run(commands, threshold, {VK_NULL_HANDLE, chain->levels.Handle()}, &push, sizeof push,
                            (push.pixels + 63u) / 64u);
            }
        }
    }, {base.buffer, chain->levels.buffer});
    return true;
}

}  // namespace foreverviewer
