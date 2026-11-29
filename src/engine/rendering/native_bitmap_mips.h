#pragma once

#include "engine/core/native_float.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <system_error>
#include <thread>
#include <vector>

namespace NativeBitmapMips {

using Bytes = std::vector<std::uint8_t>;
struct Policy {
    std::uint32_t flags4c = 0u, flags50 = 0u, flags54 = 0u, borderColor = 0u;
    float lowerAlpha = 0.0f;
    std::vector<float> alphaFactors;
};

// 00842a60's Gaussian initialization under InitFPU (00922990). All sixteen
// taps are retained even for a one-dimensional image; a separable filter is
// not equivalent after the native PC24 multiply/add and integer rounding.
inline constexpr std::array<float, 16> Gaussian{{
    0.0005601645680144429f, 0.011273735202848911f, 0.011273735202848911f, 0.0005601645680144429f,
    0.011273735202848911f, 0.2268923670053482f, 0.2268923670053482f, 0.011273735202848911f,
    0.011273735202848911f, 0.2268923670053482f, 0.2268923670053482f, 0.011273735202848911f,
    0.0005601645680144429f, 0.011273735202848911f, 0.011273735202848911f, 0.0005601645680144429f
}};
inline constexpr float NormalEpsilon = 9.999999439624929e-11f; // D10DD4

inline bool PowerOfTwo(std::uint32_t size) { return size != 0u && (size & (size - 1u)) == 0u; }

// TexelAddress (00840c70), and the separate NP2 producer's edge handling.
// Border addressing deliberately leaves an out-of-range index unresolved.
inline std::int64_t Address(unsigned mode, std::int64_t index, std::uint32_t size, bool powerOfTwo) {
    if (index >= 0 && index < size) return index;
    if (mode == 0u) {
        if (powerOfTwo) return index & (size - 1u);
        return (index % size + size) % size;
    }
    if (mode == 1u) {
        const auto mirrored = index < 0 ? -index : (powerOfTwo ? 8ll : 2ll) * size - index - 1;
        return powerOfTwo ? mirrored & (size - 1u) : mirrored;
    }
    if (mode == 2u) return index < 0 ? 0 : size - 1u;
    return index;
}

inline std::uint32_t NearestEven(float value) {
    const auto integer = static_cast<std::uint32_t>(value);
    const float fraction = value - static_cast<float>(integer);
    return integer + (fraction > 0.5f || (fraction == 0.5f && (integer & 1u)));
}

inline std::uint8_t TruncatedAlpha(double value) {
    // FISTP32 with RC=chop returns integer-indefinite for NaN/overflow.
    if (!std::isfinite(value) || value <= -2147483649.0 || value >= 2147483648.0) return 0u;
    return static_cast<std::uint8_t>(static_cast<std::int32_t>(value));
}

inline void Normalize(float &x, float &y, float &z, bool first) {
    using namespace NativeFloat;
    const auto zz = Multiply(z, z), xx = Multiply(x, x), yy = Multiply(y, y);
    const float length2 = static_cast<float>(first ? Add(Add(zz, yy), xx) : Add(Add(zz, xx), yy));
    if (length2 > NormalEpsilon) {
        const float length = static_cast<float>(RoundMantissa(std::sqrt(static_cast<double>(length2))));
        const float reciprocal = static_cast<float>(Divide(1.0, length));
        x = static_cast<float>(Multiply(x, reciprocal));
        y = static_cast<float>(Multiply(y, reciprocal));
        z = static_cast<float>(Multiply(z, reciprocal));
    }
}

inline void Normal(std::uint8_t *pixel, unsigned usage, unsigned level, unsigned count) {
    using namespace NativeFloat;
    const unsigned ix = usage == 27u ? 3u : 2u;
    const unsigned iy = usage == 20u ? 0u : 1u;
    const unsigned iz = usage == 20u ? 3u : 0u;
    float x = static_cast<float>(Add(Divide(pixel[ix], 127.0), -1.0));
    float y = static_cast<float>(Add(Divide(pixel[iy], 127.0), -1.0));
    float z = static_cast<float>(Add(Divide(pixel[iz], 127.0), -1.0));
    Normalize(x, y, z, true);
    const float ratio = static_cast<float>(Divide(level, count - 1u));
    const float dx = static_cast<float>(Add(0.0, -x)), dy = static_cast<float>(Add(0.0, -y));
    const float dz = static_cast<float>(Add(1.0, -z));
    x = static_cast<float>(Add(x, static_cast<float>(Multiply(dx, ratio))));
    y = static_cast<float>(Add(y, static_cast<float>(Multiply(dy, ratio))));
    z = static_cast<float>(Add(z, static_cast<float>(Multiply(dz, ratio))));
    Normalize(x, y, z, false);
    const auto encode = [](float component) {
        const auto value = static_cast<std::uint32_t>(static_cast<std::int64_t>(Add(Multiply(component, 127.0), 127.0)));
        return static_cast<std::uint8_t>(std::min(value, 254u));
    };
    pixel[ix] = encode(x); pixel[iy] = encode(y); pixel[iz] = encode(z);
}

inline void ProcessPixel(std::uint8_t *pixel, unsigned components, unsigned x, unsigned y,
                         unsigned width, unsigned height, unsigned level, unsigned count,
                         const Policy &policy) {
    using namespace NativeFloat;
    const unsigned border = ((policy.flags50 >> 6u) & 3u) + 1u;
    if ((policy.flags50 & 0x180000u) != 0u &&
        (y < border || y >= height - border || x < border || x >= width - border)) {
        const unsigned first = (policy.flags50 & 0x80000u) ? 0u : 3u;
        const unsigned end = std::min(components, (policy.flags50 & 0x100000u) ? 4u : 3u);
        for (unsigned c = first; c < end; ++c) pixel[c] = static_cast<std::uint8_t>(policy.borderColor >> (8u * c));
    }
    if (components == 4u && (policy.flags4c & 0x20000000u) != 0u) {
        const float factor = policy.alphaFactors.empty()
                ? static_cast<float>(Divide(count - level - 1u, count - 1u))
                : policy.alphaFactors[std::min<std::size_t>(level, policy.alphaFactors.size() - 1u)];
        const float difference = static_cast<float>(Add(1.0, -factor));
        const float bias = static_cast<float>(Multiply(Multiply(difference, policy.lowerAlpha), 255.0));
        pixel[3] = TruncatedAlpha(Add(Multiply(pixel[3], factor), bias));
    }
    const unsigned usage = policy.flags4c & 255u;
    if (usage == 10u || usage == 20u || usage == 27u || usage == 28u) Normal(pixel, usage, level, count);
}

inline unsigned Read(const Bytes &bytes, std::size_t component, unsigned stride) {
    const auto offset = component * stride;
    return stride == 1u ? bytes[offset] : bytes[offset] | (static_cast<unsigned>(bytes[offset + 1u]) << 8u);
}
inline void Write(Bytes &bytes, std::size_t component, unsigned stride, float value) {
    const auto rounded = NearestEven(value);
    const auto offset = component * stride;
    bytes[offset] = static_cast<std::uint8_t>(rounded);
    if (stride == 2u) bytes[offset + 1u] = static_cast<std::uint8_t>(rounded >> 8u);
}

// Returns mip levels after the base. Invalid/unbounded native memory accesses
// are rejected instead of inventing padding, clamping, or undefined texels.
inline bool Generate(const Bytes &base, std::uint32_t width, std::uint32_t height,
                     std::uint32_t depth, unsigned components, unsigned format, bool volume,
                     const Policy &policy, std::vector<Bytes> &result) {
    result.clear();
    if (!width || !height || !depth || components < 1u || components > 4u ||
        (format != 0u && format != 6u)) return false;
    const unsigned stride = format == 6u ? 2u : 1u;
    const std::uint64_t planePixels = static_cast<std::uint64_t>(width) * height;
    if (planePixels > UINT32_MAX / (components * stride)) return false;
    const auto planeBytes = planePixels * components * stride;
    if (depth > UINT32_MAX / planeBytes || planeBytes * depth != base.size()) return false;
    const bool pot = PowerOfTwo(width) && PowerOfTwo(height);
    if ((volume && (!pot || !PowerOfTwo(depth))) || (!volume && depth != 1u)) return false;
    // The NP2 routine uses byte offsets even for 16-bit components and leaves
    // part of its allocation uninitialized. It has no defined full-chain image.
    if (!volume && !pot && format == 6u) return false;
    const unsigned usage = policy.flags4c & 255u;
    if (!volume && pot && format == 0u &&
        (((usage == 10u || usage == 28u) && components < 3u) ||
         ((usage == 20u || usage == 27u) && components < 4u))) return false;
    unsigned count = 0u;
    for (auto size = std::max({width, height, depth}); size; size >>= 1u) ++count;
    const Bytes *previous = &base;
    std::vector<Bytes> levels;
    std::uint64_t total = base.size();
    for (unsigned level = 1u; level < count; ++level) {
        const auto nw = std::max(width / 2u, 1u), nh = std::max(height / 2u, 1u), nd = std::max(depth / 2u, 1u);
        const auto size = static_cast<std::uint64_t>(nw) * nh * nd * components * stride;
        total += size;
        if (total > UINT32_MAX) return false;
        Bytes next(static_cast<std::size_t>(size));
        // Every texel reads only the previous level, so rows of a large level
        // spread over the cores; the arithmetic per texel is unchanged.
        std::atomic<bool> invalid{false};
        const auto rows = [&](unsigned firstRow, unsigned rowEnd) {
        for (unsigned z = 0u; z < nd; ++z) for (unsigned y = firstRow; y < rowEnd; ++y) for (unsigned x = 0u; x < nw; ++x) {
            std::array<float, 4> sum{};
            std::array<float, 3> wx{{0.5f, 0.5f, 0.0f}}, wy = wx;
            if (!volume && !pot) {
                const auto weights = [](unsigned size, unsigned nextSize, unsigned coordinate, std::array<float, 3> &values) {
                    if (size & 1u) {
                        const float reciprocal = static_cast<float>(NativeFloat::Divide(1.0, 2u * nextSize + 1u));
                        values = {{static_cast<float>(NativeFloat::Multiply(nextSize - coordinate, reciprocal)),
                                   static_cast<float>(NativeFloat::Multiply(nextSize, reciprocal)),
                                   static_cast<float>(NativeFloat::Multiply(coordinate + 1u, reciprocal))}};
                    }
                };
                weights(width, nw, x, wx); weights(height, nh, y, wy);
            }
            const unsigned txCount = volume ? 2u : pot ? 4u : 2u + (width & 1u);
            const unsigned tyCount = volume ? 2u : pot ? 4u : 2u + (height & 1u);
            for (unsigned tz = 0u; tz < (volume ? 2u : 1u); ++tz) {
                const auto sz = std::min(2u * z + tz, depth - 1u);
                for (unsigned ty = 0u; ty < tyCount; ++ty) {
                    const auto sy = volume ? std::min(2u * y + ty, height - 1u) :
                            Address((policy.flags4c >> 27u) & 3u, 2ll * y + ty - (pot ? 1 : 0), height, pot);
                    if (sy < 0 || sy >= height) { invalid = true; return; }
                    for (unsigned tx = 0u; tx < txCount; ++tx) {
                        const auto sx = volume ? std::min(2u * x + tx, width - 1u) :
                                Address((policy.flags4c >> 25u) & 3u, 2ll * x + tx - (pot ? 1 : 0), width, pot);
                        if (sx < 0 || sx >= width) { invalid = true; return; }
                        const float weight = volume ? 1.0f : pot ? Gaussian[4u * ty + tx] :
                                static_cast<float>(NativeFloat::Multiply(wx[tx], wy[ty]));
                        const auto source = ((static_cast<std::size_t>(sz) * height + sy) * width + sx) * components;
                        for (unsigned c = 0u; c < components; ++c) {
                            const auto product = NativeFloat::Multiply(Read(*previous, source + c, stride), weight);
                            sum[c] = static_cast<float>(NativeFloat::Add(sum[c], product));
                        }
                    }
                }
            }
            const auto destination = ((static_cast<std::size_t>(z) * nh + y) * nw + x) * components;
            for (unsigned c = 0u; c < components; ++c)
                Write(next, destination + c, stride, volume ? static_cast<float>(NativeFloat::Multiply(sum[c], 0.125)) : sum[c]);
            if (!volume && pot && format == 0u)
                ProcessPixel(next.data() + destination, components, x, y, nw, nh, level, count, policy);
        }
        };
        constexpr std::uint64_t ParallelTexels = 128u * 128u;
        const unsigned threadCount = volume || static_cast<std::uint64_t>(nw) * nh < ParallelTexels
                ? 1u : std::min({std::max(1u, std::thread::hardware_concurrency()), 8u, nh});
        std::vector<std::thread> helpers;
        for (unsigned part = 1u; part < threadCount; ++part) {
            const unsigned first = static_cast<unsigned>(static_cast<std::uint64_t>(nh) * part / threadCount);
            const unsigned end = static_cast<unsigned>(static_cast<std::uint64_t>(nh) * (part + 1u) / threadCount);
            try {
                helpers.emplace_back(rows, first, end);
            } catch (const std::system_error &) {
                rows(first, end);
            }
        }
        rows(0u, threadCount > 1u ? static_cast<unsigned>(static_cast<std::uint64_t>(nh) / threadCount) : nh);
        for (std::thread &helper : helpers) helper.join();
        if (invalid) return false;
        levels.push_back(std::move(next)); previous = &levels.back();
        width = nw; height = nh; depth = nd;
    }
    // 00844dd0 runs this only after the whole POT chain has been generated.
    // Its alpha offset is in bytes even for format 6 (unsigned 16-bit channels).
    if (!volume && pot && components >= 4u && (policy.flags54 & 0x1000000u) && (policy.flags4c & 0x200000u)) {
        const unsigned mode = (policy.flags50 >> 8u) & 3u;
        if (mode < 2u) for (auto &level : levels) {
            const auto pixels = level.size() / (components * stride);
            for (std::size_t i = 0u; i < pixels; ++i) {
                auto &alpha = level[i * components + 3u];
                if (alpha > 127u) alpha = 255u;
                else if (mode == 1u) alpha = 0u;
            }
        }
    }
    result = std::move(levels);
    return true;
}

} // namespace NativeBitmapMips
