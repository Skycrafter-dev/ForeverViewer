#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace forevervalidator::config {

enum class LightFromMapMode : std::uint32_t {
    None = 0u,
    MyVehicle = 1u,
    AllVehicles = 2u,
};

struct SystemConfigDisplay {
    std::string activeProfileName;
    std::uint32_t screenWidth = 0u;
    std::uint32_t screenHeight = 0u;
    std::uint32_t antiAliasQuality = 0u;
    std::uint32_t textureQuality = 0u;
    std::uint32_t shaderQuality = 0u;
    std::uint32_t anisotropicFilterQuality = 0u;
    std::uint32_t shadowQuality = 0u;
    std::uint32_t lightMapQuality = 0u;
    std::uint32_t lightMapCompute = 0u;
    std::uint32_t lightFromMap = 0u;
    std::uint32_t vehicleQuality = 0u;
    std::uint32_t vehicleParticleQuality = 0u;
    // TmBackgroundQuality (CSystemConfig +0x170): 0 Low, 1 Medium, 2 High.
    std::uint32_t backgroundQuality = 2u;
    // TmCarProjector (CSystemConfig +0x160): 0 None, 1 My Car, 2 All Cars.
    std::uint32_t carProjector = 1u;
    std::uint32_t postProcessQuality = 0u;
    std::uint32_t zClipMode = 0u;
    std::uint32_t zClipAutoMode = 1u;
    std::uint32_t zClipBlockCount = 10u;
    float geometryDetailScale = 1.0f;
    float fullScreenGamma = 0.0f;
    bool waterGeometry = false;
    bool stadiumWaterGeometry = false;
    bool treeAlwaysHighQuality = false;
    bool fullScreenGammaEnabled = false;
    bool postProcessEffects = false;
    bool colorEffects = false;
    bool motionBlur = false;
    bool bloom = false;
    std::uint32_t advertisingMode = 1u;
    bool advertisingDisabled = false;

    bool AdvertisingEnabled() const {
        return advertisingMode == 2u || (advertisingMode == 1u && !advertisingDisabled);
    }

    std::uint32_t AnisotropicSampleCount() const;
    std::uint32_t AntiAliasSampleCount() const;
    std::uint32_t CloudLightOccTargetSize() const;
    std::uint32_t HemiSpecTargetSize() const;
    bool LightFromMapAppliesToLocalVehicle() const;
    bool WaterGeometryEnabled(bool stadium) const {
        return waterGeometry && (!stadium || stadiumWaterGeometry);
    }
};

bool DecodeSystemConfigDisplayGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        SystemConfigDisplay *display,
        std::string *error);

} // namespace forevervalidator::config
