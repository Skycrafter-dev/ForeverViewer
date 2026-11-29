#ifndef FOREVERVIEWER_VEHICLE_LIGHT_FROM_MAP_H
#define FOREVERVIEWER_VEHICLE_LIGHT_FROM_MAP_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace foreverviewer {

inline constexpr std::uint32_t VehicleLightFromMapAtlasSize = 128u;
inline constexpr std::uint32_t VehicleLightFromMapMipCount = 8u;

template <typename Scene>
bool NativeVehicleHasLightFromMapSource(const Scene &scene,
        std::uint32_t visualIndex) {
    // VehicleInitFromSolid searches the selected local vehicle's shader tree
    // for CPlugBitmapRenderLightFromMap. A display toggle cannot create it.
    for (const auto &instance : scene.instances) {
        if (!instance.dynamicVehicle || instance.dynamicVehicleIndex != 0u ||
            instance.lodLevel != visualIndex ||
            instance.materialIndex >= scene.materials.size()) continue;
        for (const auto &bitmap : scene.materials[instance.materialIndex].bitmaps)
            if (bitmap.renderClassId == 0x09021000u) return true;
    }
    return false;
}

inline constexpr float NativeLightFromMapSamplerMinLod(
        std::uint32_t samplerFlags, bool shadowContext,
        std::uint32_t tilePixels, std::uint32_t minimumObjectPixels = 2u) {
    // ShadowInShaderCreate reloads the shader from its FID. The tree's
    // ObjectUpdateMaxMipLevel mutation does not reach that context clone.
    if (shadowContext) {
        return static_cast<float>((samplerFlags >> 13u) & 15u);
    }
    if (tilePixels == 0u || minimumObjectPixels == 0u) {
        return 0.0f;
    }
    const auto objectPixels = minimumObjectPixels < tilePixels
            ? minimumObjectPixels : tilePixels;
    std::uint32_t level = 0u;
    for (auto ratio = tilePixels / objectPixels; ratio > 1u; ratio >>= 1u) {
        ++level;
    }
    return static_cast<float>(level);
}

struct VehicleLightFromMapScaleAdTransDa {
    float ambientScale = 1.0f;
    float directionalScale = 1.0f;
    float directionalTranslation = 0.0f;
    float ambientTranslation = 0.0f;
};

struct VehicleDayLightFromMap {
    float ambient = 1.0f;
    float directional = 1.0f;
};

struct VehicleLightFromMapBox {
    std::array<float, 3> center{};
    std::array<float, 3> half{};
};

inline std::array<float, 3> NativeVehicleShaderSunDirection(
        const std::array<float, 3> &worldDirection) {
    // Native Day and Sunset PC3 constants recover this same world-space
    // direction after applying VisualToWorld to -GbxLightDirDir0. The vertex
    // shader performs the world-to-visual transform; do not swap its Y/Z axes.
    return worldDirection;
}

inline std::array<float, 3> ApplyVehicleLightFromMapVisualToWhite(
        const std::array<float, 3> &preLight, float toWhite) {
    const float fragmentToWhite = toWhite < 0.0f ? 0.0f :
            (toWhite > 1.0f ? 1.0f : toWhite);
    return {preLight[0] + (1.0f - preLight[0]) * fragmentToWhite,
            preLight[1] + (1.0f - preLight[1]) * fragmentToWhite,
            preLight[2] + (1.0f - preLight[2]) * fragmentToWhite};
}

inline VehicleLightFromMapBox BuildVehicleLightFromMapBox(
        bool hasTargetSolid,
        const std::array<float, 3> &targetMinimum,
        const std::array<float, 3> &targetMaximum,
        const std::array<float, 3> &fallbackMinimum,
        const std::array<float, 3> &fallbackMaximum) {
    const auto &minimum = hasTargetSolid ? targetMinimum : fallbackMinimum;
    const auto &maximum = hasTargetSolid ? targetMaximum : fallbackMaximum;
    VehicleLightFromMapBox result;
    for (std::size_t axis = 0; axis < result.center.size(); ++axis) {
        result.center[axis] = (minimum[axis] + maximum[axis]) * 0.5f;
        result.half[axis] = (maximum[axis] - minimum[axis]) * 0.5f;
    }
    return result;
}

inline std::array<float, 2> NativeLightFromMapRasterOffset(
        std::uint32_t tileSize) {
    const float inverseTileSize = 1.0f / static_cast<float>(tileSize);
    return {inverseTileSize, -inverseTileSize};
}

inline std::uint8_t NativeLightFromMapMipByte(
        std::uint16_t fourTexelSum, std::uint32_t sourceLevel) {
    const std::uint16_t quotient = fourTexelSum / 4u;
    const std::uint16_t remainder = fourTexelSum % 4u;
    if (sourceLevel == 4u &&
        (remainder > 2u || (remainder == 2u && (quotient & 1u) != 0u))) {
        return static_cast<std::uint8_t>(quotient + 1u);
    }
    if (sourceLevel != 4u && remainder > 2u) {
        return static_cast<std::uint8_t>(quotient + 1u);
    }
    return static_cast<std::uint8_t>(quotient);
}

inline bool VehicleRearRunningLightEnabled(std::string_view moodName) {
    return moodName == "Sunset" || moodName == "Night";
}

inline std::array<float, 2> ScaleTransFromMinMax(
        const std::array<float, 2> &range) {
    const float scale = 1.0f / (range[1] - range[0]);
    return {scale, -scale * range[0]};
}

inline VehicleLightFromMapScaleAdTransDa BuildVehicleLightFromMapAdMapping(
        const std::array<float, 2> &ambientRange,
        const std::array<float, 2> &directionalRange) {
    const std::array<float, 2> ambient =
            ScaleTransFromMinMax(ambientRange);
    const std::array<float, 2> directional =
            ScaleTransFromMinMax(directionalRange);
    return {ambient[0], directional[0], directional[1], ambient[1]};
}

inline VehicleDayLightFromMap ApplyVehicleLightFromMapAdMapping(
        const VehicleLightFromMapScaleAdTransDa &mapping,
        float ambientSample, float directionalSample) {
    return {
            ambientSample * mapping.ambientScale +
                    mapping.ambientTranslation,
            directionalSample * mapping.directionalScale +
                    mapping.directionalTranslation};
}

} // namespace foreverviewer

#endif
