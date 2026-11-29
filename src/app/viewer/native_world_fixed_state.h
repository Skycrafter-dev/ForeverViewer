#pragma once

#include "app/viewer/native_authored_bindings.h"
#include "engine/rendering/native_visual_transform.h"

#include <bitset>

namespace foreverviewer {

// GxFog (00835e10), distinct from the legacy GxFogGlobal render states.
// CHmsZone constructs this node, then disables it until weather updates it.
struct NativeWorldShaderFog {
    std::uint32_t enabled = 1, mode = 0;
    float start = 0, end = 50000, exponent = 1;
    float heightStart = 0, heightEnd = 1000;
    float heightMultiplierStart = 1, heightMultiplierEnd = 1;
    float outputStart = 0, outputEnd = 1;
};

// These constants belong to the viewport/device, not to a material or draw.
// Disabling fog or selecting an older shader device leaves prior values intact.
// An unwritten value is unavailable, rather than an invented initial value.
class NativeWorldFixedState {
public:
    struct Capabilities {
        std::uint32_t deviceType = 0;
        std::uint16_t pixelShaderVersion = 0;
    };
    struct AmbientLight {
        std::uint32_t flags = 0;
        std::array<float, 3> rgb{};
        float intensity = 0;
    };
    struct DirectionalLight {
        std::uint32_t flags = 0;
        std::array<float, 3> rgb{}, doubleSidedRgb{};
    };

    void SetFog(const NativeWorldShaderFog *fog, const std::array<float, 3> &color,
                Capabilities capabilities);
    // The camera stack is already updated by the base RenderCameraBegin.
    // Ortho is the native camera word, not a normalized Boolean.
    void BeginCamera(std::optional<std::uint32_t> orthographic,
                     const NativeVisualTransform::Pose &worldToCamera, Capabilities capabilities);
    // Only the first ambient corpus is considered. Directional entries retain
    // native category order; the first enabled one supplies the fixed colors.
    void SetLighting(const AmbientLight *firstAmbient, bool useAmbient,
                     const DirectionalLight *directional, std::size_t count);

    const std::optional<std::array<float, 2>> &FogHeight() const { return fogHeight_; }
    bool operator()(const NativeAuthoredValueRequest &request,
                    NativeAuthoredWords *destination, std::size_t count) const;
private:
    void Float(std::size_t row, const std::array<float, 4> &value);
    void Boolean(std::size_t row, std::uint32_t value);
    std::array<NativeAuthoredWords, 14> values_{};
    std::bitset<14> written_;
    std::optional<std::array<float, 2>> fogHeight_;
};

} // namespace foreverviewer
