#pragma once

#include "engine/core/native_float.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

namespace foreverviewer {

// Device-supported D3D filter tables, not the material's requested quality.
struct NativePlugSamplerCapabilities {
    std::array<std::uint32_t, 4> magnification{}, minification{}, mip{};
    bool lodBias = false;
    float minimumLodBias = 0.0f;
};

struct NativePlugSamplerTreeMip {
    float currentDistance = 0.0f, firstFarDistance = 0.0f;
};

struct NativePlugSamplerOverrides {
    std::uint32_t magnification = 0, minification = 0, mip = 0;
    std::array<std::uint32_t, 2> address{};
    std::optional<float> lodBias;
};

struct NativePlugSamplerState {
    std::array<std::uint32_t, 3> address{1u, 1u, 1u};
    std::uint32_t borderColor = 0;
    std::uint32_t magnification = 1, minification = 1, mip = 0;
    float lodBias = 0.0f;
    std::uint32_t minimumMipLevel = 0, maximumAnisotropy = 1;
    std::uint32_t srgbTexture = 0, elementIndex = 0, displacementMapOffset = 0;
};

struct NativePlugSamplerBinding {
    std::uint32_t flags = 0;
    float bias = 0.0f;
    bool hasMips = false;
    std::uint32_t width = 1, height = 1;
    NativePlugSamplerCapabilities capabilities;
    std::optional<NativePlugSamplerTreeMip> parentMip;
    NativePlugSamplerState inherited;
};

// 0096d8c0 uses the nearest parent CPlugTreeMip, never the drawn node itself.
inline float NativePlugSamplerTreeLodBias(float start, bool hasMips,
        std::uint32_t width, std::uint32_t height,
        const std::optional<NativePlugSamplerTreeMip> &parent) {
    if (!parent || !hasMips) return 0.0f;
    using namespace NativeFloat;
    const float ratio = static_cast<float>(Divide(parent->currentDistance, parent->firstFarDistance));
    const float fraction = static_cast<float>(Divide(Add(ratio, -static_cast<double>(start)),
                                                     Add(1.0, -static_cast<double>(start))));
    const float clamped = fraction <= 0.0f ? 0.0f : fraction >= 1.0f ? 1.0f : fraction;
    unsigned level = 0;
    for (auto extent = std::max(width, height); extent > 1u; extent >>= 1u) ++level;
    return static_cast<float>(Multiply(level, clamped));
}

// FilterPlugSampler (0097fc40) reads the already-resolved sampler flags.
// It replaces only U/V addressing, three filters and (when supported) bias.
// Border, MAXMIPLEVEL, MAXANISOTROPY, sRGB and the other stage state survive.
inline NativePlugSamplerOverrides BuildNativePlugSamplerOverrides(
        std::uint32_t flags, float bias, bool hasMips, std::uint32_t width, std::uint32_t height,
        const NativePlugSamplerCapabilities &caps,
        const std::optional<NativePlugSamplerTreeMip> &parent = std::nullopt) {
    constexpr unsigned filters[]{0u, 1u, 1u, 2u}, mips[]{1u, 1u, 2u, 2u};
    const unsigned requested = (flags >> 1u) & 3u;
    NativePlugSamplerOverrides result{caps.magnification[filters[requested]],
        caps.minification[filters[requested]], hasMips ? caps.mip[mips[requested]] : 0u,
        {((flags >> 3u) & 3u) + 1u, ((flags >> 5u) & 3u) + 1u}, std::nullopt};
    if (caps.lodBias) result.lodBias = (flags & 0x80u) != 0u
        ? NativePlugSamplerTreeLodBias(bias, hasMips, width, height, parent)
        : bias <= caps.minimumLodBias ? caps.minimumLodBias : bias;
    return result;
}

inline NativePlugSamplerState BuildNativePlugSamplerState(const NativePlugSamplerBinding &binding) {
    auto state = binding.inherited;
    const auto overrides = BuildNativePlugSamplerOverrides(binding.flags, binding.bias, binding.hasMips,
            binding.width, binding.height, binding.capabilities, binding.parentMip);
    state.address[0] = overrides.address[0]; state.address[1] = overrides.address[1];
    state.magnification = overrides.magnification; state.minification = overrides.minification;
    state.mip = overrides.mip;
    if (overrides.lodBias) state.lodBias = *overrides.lodBias;
    return state;
}

} // namespace foreverviewer
