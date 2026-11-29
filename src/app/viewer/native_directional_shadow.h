#pragma once

#include "native_shadow_frame.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

namespace foreverviewer {

constexpr bool NativeShadowShaderUnconditionallyRejected(std::uint32_t visibleId) {
    // Shadow_RenderCaster (009ae16f) installs 0x0338/0, clearing only bit
    // 0x20 when zone +0x108 exceeds 0.001. RenderVisual (009a4877) tests
    // the original tree shader before wrapping it. Keep the conditional
    // bit unchanged until that zone state is transported.
    return (visibleId & 0x0318u) != 0u;
}

constexpr bool NativeDirectionalShadowDisablesFaceCulling(
        std::uint32_t requirementFlags) {
    // RenderVisual_PrepareVisualShader selects the two-sided forced depth
    // shader from bit 10. The original color pass's cull mode is not copied.
    return (requirementFlags & 0x400u) != 0u;
}

struct NativeDirectionalShadowBiasSettings {
    float receiver;
    float slope;
    // CHmsShadowGroup constructor, field +44 (ShadowDepthBiasExtra).
    float extra = 2.0f;
};

inline glm::mat4 NativeDirectionalShadowCasterModel(
        const glm::mat4 &model, const glm::vec3 &directionToLight,
        std::uint32_t shaderFlags, float extraBias) {
    glm::mat4 result = model;
    // Shadow_RenderCaster translates flagged delayed casters in world space
    // along GetDirection (the opposite of the viewer's direction to light).
    if ((shaderFlags & 0x10000u) != 0u) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const float offset = static_cast<float>(NativeFloat::Multiply(
                    extraBias, -static_cast<double>(directionToLight[axis])));
            result[3][axis] = static_cast<float>(NativeFloat::Add(offset, model[3][axis]));
        }
    }
    return result;
}

struct NativeDirectionalShadowBounds {
    glm::vec3 minimum;
    glm::vec3 maximum;
};

inline glm::mat4 NativeDirectionalShadowViewMatrix(const NativeShadowFrame::Pose &view) {
    const auto matrix = NativeCameraView::DriverMatrix(view);
    glm::mat4 result(0.0f);
    // Retain the existing shadow texture-axis convention at the GL adapter.
    for (std::size_t column = 0; column < 4u; ++column) {
        for (std::size_t row = 0; row < 4u; ++row) {
            const float value = matrix[column * 4u + row];
            result[column][row] = row < 2u ? -value : value;
        }
    }
    return result;
}

inline glm::mat4 NativeBaseShadowLightView(
        const glm::vec3 &sunDirection, const glm::vec3 &casterCenter) {
    return NativeDirectionalShadowViewMatrix(NativeShadowFrame::BaseView(
            {{sunDirection.x, sunDirection.y, sunDirection.z}},
            {{casterCenter.x, casterCenter.y, casterCenter.z}}));
}

inline NativeDirectionalShadowBounds NativeDirectionalShadowTransformBounds(
        const NativeDirectionalShadowBounds &bounds, const glm::mat4 &view) {
    const auto box = NativeShadowFrame::BoxFromBounds(
            {{bounds.minimum.x, bounds.minimum.y, bounds.minimum.z}},
            {{bounds.maximum.x, bounds.maximum.y, bounds.maximum.z}});
    const auto transformed = NativeRenderTransformBox(box,
            {{view[0][0], view[1][0], view[2][0], view[0][1], view[1][1], view[2][1],
              view[0][2], view[1][2], view[2][2], view[3][0], view[3][1], view[3][2]}});
    NativeDirectionalShadowBounds result{};
    for (std::size_t axis = 0; axis < 3u; ++axis) {
        result.minimum[axis] = static_cast<float>(NativeFloat::Add(
                transformed[axis], -static_cast<double>(transformed[axis + 3u])));
        result.maximum[axis] = static_cast<float>(NativeFloat::Add(
                transformed[axis], transformed[axis + 3u]));
    }
    return result;
}

inline bool NativeShadowVpackerObjectIsPacked(
        const NativeDirectionalShadowBounds &object,
        const NativeDirectionalShadowBounds &grid, const glm::uvec3 &levels) {
    const glm::vec3 half = (grid.maximum - grid.minimum) * 0.5f;
    if (!(half.x > 0.0f && half.y > 0.0f && half.z > 0.0f) ||
        levels.x >= 31u || levels.y >= 31u || levels.z >= 31u) return false;
    const glm::vec3 objectHalf = (object.maximum - object.minimum) * 0.5f;
    const glm::vec3 baseCells(1u << levels.x, 1u << levels.y, 1u << levels.z);
    const glm::vec3 ratios = objectHalf * (glm::vec3(1.0f) / (half / baseCells));
    const float ratio = std::max({ratios.x, ratios.y, ratios.z});
    // GetContainingCell uses x87 nearest-even conversions for both the
    // logarithmic level and cell coordinates, including boundary ties.
    const long level = ratio >= 1.0f
            ? std::lrintf(std::log(ratio) * (1.0f / std::log(2.0f)) + 0.5f)
            : 0;
    if (level < 0 || level > std::max({levels.x, levels.y, levels.z})) return false;
    const glm::vec3 center = (object.minimum + object.maximum) * 0.5f;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const unsigned cells = 1u << (levels[axis] > static_cast<unsigned>(level)
                ? levels[axis] - static_cast<unsigned>(level) : 0u);
        const float inverseCellSize = static_cast<float>(cells) / (2.0f * half[axis]);
        const long cell = std::lrintf(
                (center[axis] - grid.minimum[axis]) * inverseCellSize - 0.5f);
        if (cell < 0 || cell >= cells) return false;
    }
    return true;
}

struct NativeShadowVpackerObject {
    NativeDirectionalShadowBounds bounds;
    std::optional<NativeDirectionalShadowBounds> packingBounds;
    bool incrementsPackedCount;

    NativeShadowVpackerObject(NativeDirectionalShadowBounds value,
            std::optional<NativeDirectionalShadowBounds> location = std::nullopt,
            bool incrementsCount = true)
        : bounds(value), packingBounds(location), incrementsPackedCount(incrementsCount) {}
};

// ChallengeCreateSceneGraph 005feeb8 uses signed SETGE for collection +0x90.
inline bool NativeShadowReceiversIncludeOutside(std::uint32_t mode) {
    return mode >= 1u && mode < 0x80000000u;
}

inline bool NativeDirectionalShadowPssmSkipsOutside(std::uint32_t mode) {
    // 005feed7 uses signed >= 2 for group bit 20. 009b1c43 inverts that
    // bit into volume bit 10; CullObjects (005539c3) skips the outside cell.
    return !(mode >= 2u && mode < 0x80000000u);
}

inline std::uint32_t NativeDirectionalShadowWorldMipLevel(
        bool staticTreePass, std::uint32_t cameraLevel) {
    // RenderBefore (0086b110) forces quality zero for RenderCorpus shadows.
    // PSSM's packed path instead uses the saved main-camera plane/factor.
    return staticTreePass ? cameraLevel : 0u;
}

inline std::optional<NativeDirectionalShadowBounds> NativeShadowVpackerAllBounds(
        const std::vector<NativeShadowVpackerObject> &objects,
        const NativeDirectionalShadowBounds *grid, const glm::uvec3 &levels) {
    std::optional<NativeDirectionalShadowBounds> result;
    bool packed = false;
    for (const auto &object : objects) {
        const auto bounds = object.packingBounds.value_or(object.bounds);
        if (grid != nullptr && NativeShadowVpackerObjectIsPacked(bounds, *grid, levels)) {
            // AddTreeMip alone creates a cell without incrementing the
            // physical-object count tested by ComputeBBoxPacked.
            packed = packed || object.incrementsPackedCount;
            continue;
        }
        if (!result) result = bounds;
        else {
            result->minimum = glm::min(result->minimum, bounds.minimum);
            result->maximum = glm::max(result->maximum, bounds.maximum);
        }
    }
    if (packed) {
        // ComputeBBoxAll unions root-cell boxes with ComputeBBoxPacked's
        // doubled half extents. Every non-root object is already inside it.
        const glm::vec3 center = (grid->minimum + grid->maximum) * 0.5f;
        const glm::vec3 looseHalf = grid->maximum - grid->minimum;
        if (!result) result = NativeDirectionalShadowBounds{center - looseHalf, center + looseHalf};
        else {
            result->minimum = glm::min(result->minimum, center - looseHalf);
            result->maximum = glm::max(result->maximum, center + looseHalf);
        }
    }
    return result;
}

inline NativeDirectionalShadowBounds NativeBaseShadowVolume(
        const NativeDirectionalShadowBounds &worldCasters,
        const std::optional<NativeDirectionalShadowBounds> &worldReceivers,
        const glm::mat4 &lightView) {
    auto result = NativeDirectionalShadowTransformBounds(worldCasters, lightView);
    if (worldReceivers) {
        result.maximum.z = std::max(result.maximum.z,
                NativeDirectionalShadowTransformBounds(*worldReceivers, lightView).maximum.z);
    }
    result.maximum.z += 5.0f;
    result.minimum -= glm::abs(result.minimum) * 0.0001f;
    result.maximum += glm::abs(result.maximum) * 0.0001f;
    return result;
}

inline glm::mat4 NativePssmShadowLightView(
        const glm::vec3 &sunDirection, const glm::vec3 &cameraRight,
        const glm::vec3 &cameraUp) {
    const auto base = NativeShadowFrame::BaseView(
            {{sunDirection.x, sunDirection.y, sunDirection.z}}, {{0.0f, 0.0f, 0.0f}});
    return NativeDirectionalShadowViewMatrix(NativeShadowFrame::CascadeView(base,
            {{cameraRight.x, cameraRight.y, cameraRight.z}},
            {{cameraUp.x, cameraUp.y, cameraUp.z}}));
}

inline NativeDirectionalShadowBounds NativePssmShadowVolume(
        const NativeDirectionalShadowBounds &worldCasters,
        const NativeDirectionalShadowBounds &lightReceivers,
        const glm::mat4 &lightView) {
    // Native transforms the global caster AABB, rather than unioning
    // separately transformed mesh boxes in light space.
    const auto casters = NativeDirectionalShadowTransformBounds(worldCasters, lightView);
    const glm::vec3 &casterMin = casters.minimum;
    const glm::vec3 &casterMax = casters.maximum;
    NativeDirectionalShadowBounds result{
            glm::max(lightReceivers.minimum, casterMin),
            glm::min(lightReceivers.maximum, casterMax)};
    result.minimum.z = casterMin.z;
    // Shadow_ComputeWorldPrVolume extends D16 directional volumes by five
    // metres at the far end, then expands each absolute boundary by 1e-4.
    result.maximum.z += 5.0f;
    result.minimum -= glm::abs(result.minimum) * 0.0001f;
    result.maximum += glm::abs(result.maximum) * 0.0001f;
    return result;
}

constexpr NativeDirectionalShadowBiasSettings NativeDefaultDirectionalShadowBias(
        std::string_view collection) {
    // CGameCtnApp::ChallengeCreateSceneGraph overrides directional group 1
    // after InitShadows_Default. This is collection policy, not mood policy.
    return collection == "Stadium"
            ? NativeDirectionalShadowBiasSettings{0.2f, 0.5f}
            : NativeDirectionalShadowBiasSettings{1.0f, 0.75f};
}

inline constexpr std::optional<float> NativeDirectionalShadowD16BiasUnits(
        std::string_view vendor, std::string_view renderer) {
    // Shadow_RenderCaster locks D3DRS_DEPTHBIAS to 1e-5. Captured legacy
    // DXVK scales D16 by 2^15 on NVIDIA. GL and Vulkan command writers both
    // double units; Zink adds another x2 before calling Vulkan.
    if (vendor == "NVIDIA Corporation" && renderer.substr(0u, 7u) == "NVIDIA ")
        return 1.0e-5f * 32768.0f;
    if (vendor == "Mesa" && renderer.substr(0u, 5u) == "zink " &&
        renderer.find("NVIDIA_PROPRIETARY") != std::string_view::npos)
        return 1.0e-5f * 16384.0f;
    return std::nullopt;
}

// The same for a Vulkan device by PCI vendor: the units DXVK writes there.
inline constexpr std::optional<float> NativeDirectionalShadowD16BiasUnits(std::uint32_t vendorId) {
    if (vendorId == 0x10deu) return 1.0e-5f * 32768.0f;
    return std::nullopt;
}

constexpr float NativeDirectionalShadowReceiverBias(
        float groupBias, float maximumPlanarExtent, float depthExtent,
        float textureSize) {
    // Shadow_ComputeDepthRangeAndBias scales the group's Bias by seven
    // texels expressed in the directional volume's normalized depth.
    return groupBias * 14.0f * maximumPlanarExtent /
            (2.0f * textureSize * depthExtent);
}

inline glm::mat4 NativeDirectionalShadowCasterProjection(
        const glm::mat4 &nativeProjection) {
    glm::mat4 result = nativeProjection;
    for (std::size_t column = 0; column < 4; ++column) {
        // The receiver uses native top-left UVs and [0,1] clip depth. GL's
        // caster viewport must write that same depth, not 0.5 + depth / 2.
        result[column][1] = -nativeProjection[column][1];
        result[column][2] = 2.0f * nativeProjection[column][2] -
                nativeProjection[column][3];
    }
    return result;
}

inline glm::mat4 NativeDirectionalShadowRasterProjection(
        const glm::mat4 &nativeProjection, float textureSize) {
    glm::mat4 result = NativeDirectionalShadowCasterProjection(nativeProjection);
    // ViewportShrink1PixelBorder gives N-2 pixels. D3D9's half-pixel
    // viewport translation is +0.5 in both stored texture coordinates.
    const float clipOffset = 1.0f / (textureSize - 2.0f);
    for (std::size_t column = 0; column < 4; ++column) {
        result[column][0] += clipOffset * nativeProjection[column][3];
        result[column][1] += clipOffset * nativeProjection[column][3];
    }
    return result;
}

inline glm::mat4 NativeDirectionalShadowTextureProjection(
        const glm::mat4 &nativeProjection, float textureSize) {
    glm::mat4 result = nativeProjection;
    // Shadow_ComputeDepthRangeAndBias maps the shrunken viewport to UVs
    // with (N-2)/(2*N) scale and 0.5 + 0.5/N translation.
    const float scale = (textureSize - 2.0f) / (2.0f * textureSize);
    const float offset = 0.5f + 0.5f / textureSize;
    for (std::size_t column = 0; column < 4; ++column) {
        result[column][0] = scale * nativeProjection[column][0] +
                offset * nativeProjection[column][3];
        result[column][1] = -scale * nativeProjection[column][1] +
                offset * nativeProjection[column][3];
    }
    return result;
}

} // namespace foreverviewer
