#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace forevervalidator::effects {

struct ColorsParameter {
    std::array<float, 12> values{{
            0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
            1.0f, 1.0f, 1.0f,
            1.0f, 1.0f, 1.0f, 0.0f}};
};

struct ColorsMaterialReference {
    std::uint32_t archiveNodeIndex = 0xffffffffu;
    std::string declaredPath;
    std::string resolvedPlainPath;
};

struct ColorsConfig {
    bool enabled = true;
    // Legacy names retained: chunk 0x0a034002 stores spatial UV scales
    // followed by time divisors, not camera inputs or a weight range.
    std::array<float, 2> cameraVerticalInput{{0.0f, 0.0f}};
    std::array<float, 2> tileWeightRange{{19.0f, 34.0f}};
    std::array<std::array<float, 2>, 4> tileChannelRanges{{
            {{-0.3f, 0.3f}},
            {{-0.08f, 0.08f}},
            {{-0.1f, 0.4f}},
            {{0.0f, 0.0f}},
    }};
    std::array<float, 11> dynamics{{
            0.5f, 4.0f, 4.0f, 4.0f, 1.0f, 1.0f,
            2.0f, 1.0f, 4.0f, 4.0f, 0.1f}};
    ColorsParameter directionParameterA;
    ColorsParameter directionParameterB;
    std::array<ColorsParameter, 3> archivedParameters;
    float tileWeight = 1.0f;
    float timelineWeight = 0.0f;
    // Chunk 0x0a034005 stores two NodRefs. Native Colors capability checks use
    // the first material; the second reference's role is retained but unnamed.
    std::array<ColorsMaterialReference, 2> materialReferences;

    const ColorsMaterialReference &CapabilityMaterialReference() const {
        return materialReferences[0];
    }
};

bool DecodeColorsGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        std::string_view sourceLogicalPath,
        ColorsConfig *config,
        std::string *error);

bool DecodeColorsGbx(
        const std::uint8_t *bytes,
        std::size_t byteCount,
        ColorsConfig *config,
        std::string *error);

} // namespace forevervalidator::effects
