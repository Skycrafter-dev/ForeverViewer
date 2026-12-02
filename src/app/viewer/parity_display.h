#pragma once

#include "format/config/system_config_display_gbx_reader.h"

namespace foreverviewer {

// Qualified native maximum-quality config: docs/parity-target.md and the
// PC3 reference audit. Light maps stay at quality 1 (2048), the owner's
// choice for the CPU bake's cost; user identity and gamma are not rendering
// quality.
inline void ApplyParityDisplayTarget(
        forevervalidator::config::SystemConfigDisplay &display) {
    display.lightMapQuality = 1u;
    display.textureQuality = 3u;
    display.shaderQuality = 4u;
    display.shadowQuality = 5u;
    display.anisotropicFilterQuality = 5u;
    display.lightMapCompute = 2u;
    display.lightFromMap = 2u;
    display.vehicleQuality = 3u;
    display.vehicleParticleQuality = 3u;
    display.backgroundQuality = 1u;
    display.postProcessQuality = 1u;
    display.geometryDetailScale = 1.0f;
    display.zClipMode = 0u;
    display.waterGeometry = true;
    display.stadiumWaterGeometry = true;
    display.treeAlwaysHighQuality = true;
    display.postProcessEffects = true;
    display.bloom = true;
    display.colorEffects = false;
    display.antiAliasQuality = 0u;
    display.motionBlur = false;
}

} // namespace foreverviewer
