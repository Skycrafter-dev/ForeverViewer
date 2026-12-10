#pragma once

#include "engine/rendering/native_function_shader_uv.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>

namespace foreverviewer {

inline constexpr std::uint32_t NativeShaderUvGenerateMode(std::uint32_t state) {
    // GPU_LoadCstFloats (009bc292..009bc298) masks the packed address word.
    return state & 0xffu;
}

inline float NativeShaderUvTimePhase(std::uint32_t timeMs, float period) {
    return NativeFunctionShaderUv::TimePhase(timeMs, period);
}

inline constexpr bool NativeShaderUvType4SupportedFlags(
        std::uint32_t signalFlags) {
    // CFuncShaderLayerUV::ComputeInternal (00598f40): low byte selects the
    // signal; the shared evaluator also implements both native envelopes.
    return (signalFlags & 0xffu) == 4u;
}

enum class NativeShaderUvSelectionAction { Ignore, Invalidate, Select };

inline constexpr NativeShaderUvSelectionAction NativeShaderUvSelectType4(
        bool hasLayerBinding, std::string_view layer, std::string_view targetLayer,
        bool decoded, std::uint32_t signalFlags, std::uint32_t inputId) {
    // CFuncShaders::ComputeFromTime (00599ce0) traverses in archive order;
    // LayerUV (00598f40) overwrites its layer, rather than composing it.
    // An unresolved source cannot establish which layer it overwrites.
    if (!hasLayerBinding) return NativeShaderUvSelectionAction::Invalidate;
    // Layer ids compare without case: SpeedCloudsUV's "EnvMap" drives the
    // traffic light shader's "Envmap" sampler.
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    if (layer.size() != targetLayer.size()) return NativeShaderUvSelectionAction::Ignore;
    for (std::size_t i = 0; i < layer.size(); ++i)
        if (lower(layer[i]) != lower(targetLayer[i])) return NativeShaderUvSelectionAction::Ignore;
    if (!decoded || !NativeShaderUvType4SupportedFlags(signalFlags) ||
        inputId != UINT32_MAX) return NativeShaderUvSelectionAction::Invalidate;
    return NativeShaderUvSelectionAction::Select;
}

inline std::optional<std::array<float, 6u>> NativeShaderUvType4Transform(
        const std::array<float, 2u> &base,
        const std::array<float, 2u> &velocity,
        const std::array<float, 2u> &scale, float phase,
        std::uint32_t signalFlags = 4u) {
    if (!NativeShaderUvType4SupportedFlags(signalFlags)) return std::nullopt;
    using namespace NativeFunctionShaderUv;
    Transform2 xy;
    Transform4 matrix;
    Transform(signalFlags, {Word(base[0]), Word(base[1]), Word(velocity[0]),
              Word(velocity[1]), Word(scale[0]), Word(scale[1])}, Wave(phase, signalFlags), xy, matrix);
    return xy;
}

struct NativeShaderUvType4Parameters {
    std::array<float, 2u> base{};
    std::array<float, 2u> velocity{};
    std::array<float, 2u> scale{};
    float period = 0.0f;
    std::uint32_t signalFlags = 0u;
};

class NativeShaderUvType4Cache {
public:
    void Install(const NativeShaderUvType4Parameters &parameters,
                 std::uint32_t selectedAdapterTimeMs) {
        parameters_ = parameters;
        Update(selectedAdapterTimeMs);
    }

    void Update(std::uint32_t selectedAdapterTimeMs) {
        selectedAdapterTimeMs_ = selectedAdapterTimeMs;
        if (!parameters_ ||
            !NativeShaderUvType4SupportedFlags(parameters_->signalFlags)) {
            value_.reset();
            return;
        }
        value_ = NativeShaderUvType4Transform(
                parameters_->base, parameters_->velocity, parameters_->scale,
                NativeShaderUvTimePhase(selectedAdapterTimeMs,
                                        parameters_->period),
                parameters_->signalFlags);
    }

    const std::optional<std::array<float, 6u>> &Value() const noexcept {
        return value_;
    }

    std::optional<std::uint32_t> SelectedAdapterTimeMs() const noexcept {
        return selectedAdapterTimeMs_;
    }

private:
    std::optional<NativeShaderUvType4Parameters> parameters_;
    std::optional<std::array<float, 6u>> value_;
    std::optional<std::uint32_t> selectedAdapterTimeMs_;
};

// GmIso4::SetMult (008e2750): native row storage and binary32 operation
// order, including the distinct Y-before-X translation sums.
inline std::array<float, 12u> NativeShaderUvCompose(
        const std::array<float, 12u> &a,
        const std::array<float, 12u> &b) {
    return {
            (b[0] * a[0] + a[3] * b[1]) + a[6] * b[2],
            (b[0] * a[1] + a[4] * b[1]) + a[7] * b[2],
            (b[0] * a[2] + a[5] * b[1]) + a[8] * b[2],
            (b[4] * a[3] + b[3] * a[0]) + b[5] * a[6],
            (b[4] * a[4] + a[1] * b[3]) + b[5] * a[7],
            (b[4] * a[5] + b[3] * a[2]) + b[5] * a[8],
            (a[6] * b[8] + a[0] * b[6]) + a[3] * b[7],
            (a[1] * b[6] + a[4] * b[7]) + b[8] * a[7],
            (b[7] * a[5] + b[6] * a[2]) + b[8] * a[8],
            ((a[10] * b[1] + a[9] * b[0]) + a[11] * b[2]) + b[9],
            ((b[4] * a[10] + b[3] * a[9]) + b[5] * a[11]) + b[10],
            ((b[7] * a[10] + a[9] * b[6]) + b[8] * a[11]) + b[11],
    };
}

inline std::array<std::array<float, 4u>, 2u> NativeReflectionUvRows(
        std::array<float, 12u> localToWorldRows,
        const std::optional<std::array<float, 6u>> &xy = std::nullopt) {
    // GPU_LoadCstFloats (009b8ca0), load 156 / generator 9: keep the
    // visual's world rotation, then apply StaticCreate's ToTextureIso4.
    localToWorldRows[9] = localToWorldRows[10] = localToWorldRows[11] = 0.0f;
    auto result = NativeShaderUvCompose(localToWorldRows,
            {0.5f, 0.0f, 0.0f, 0.0f, 0.5f, 0.0f,
             0.0f, 0.0f, 1.0f, 0.5f, 0.5f, 0.0f});
    if (xy) {
        result = NativeShaderUvCompose(result,
                {(*xy)[0], (*xy)[1], 0.0f, (*xy)[2], (*xy)[3], 0.0f,
                 0.0f, 0.0f, 1.0f, (*xy)[4], (*xy)[5], 0.0f});
    }
    return {{{result[0], result[1], result[2], result[9]},
             {result[3], result[4], result[5], result[10]}}};
}

inline std::array<std::array<float, 4u>, 2u> NativeTerrainUvRows(
        const std::array<float, 12u> &localToWorldRows,
        const std::optional<std::array<float, 6u>> &xy,
        const std::array<float, 3u> &eyeInVisual,
        std::uint32_t samplerFlags, bool rebase = true) {
    // GPU_LoadCstFloats (009b8ca0), load 156 / generator 4.
    auto result = NativeShaderUvCompose(localToWorldRows,
            {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f,
             0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f});
    if (xy) {
        result = NativeShaderUvCompose(result,
                {(*xy)[0], (*xy)[1], 0.0f, (*xy)[2], (*xy)[3], 0.0f,
                 0.0f, 0.0f, 1.0f, (*xy)[4], (*xy)[5], 0.0f});
    }
    if (rebase && (samplerFlags & 0x78u) == 0u) {
        const float u = ((result[0] * eyeInVisual[0] +
                result[1] * eyeInVisual[1]) + result[2] * eyeInVisual[2]) + result[9];
        const float v = ((result[3] * eyeInVisual[0] +
                result[4] * eyeInVisual[1]) + result[5] * eyeInVisual[2]) + result[10];
        result[9] -= std::floor(u);
        result[10] -= std::floor(v);
    }
    return {{{result[0], result[1], result[2], result[9]},
             {result[3], result[4], result[5], result[10]}}};
}

// The clouds' generated rows of a visual (before the cloud UV transform).
inline std::array<float, 12u> NativeCloudUvGenerated(const std::array<float, 12u> &localToWorldRows) {
    // CDx9ShaderKeeper::StaticCreate (0096aa20) normalizes (0,-1,1)
    // and (2,1,-1), storing each square root and reciprocal as a float.
    const float inverseSqrt2 = 1.0f / std::sqrt(2.0f);
    const float inverseSqrt6 = 1.0f / std::sqrt(6.0f);
    const std::array<float, 12u> basis{
            0.0f, -inverseSqrt2, inverseSqrt2,
            inverseSqrt6 + inverseSqrt6, inverseSqrt6, -inverseSqrt6,
            0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    return NativeShaderUvCompose(localToWorldRows, basis);
}

inline std::array<std::array<float, 4u>, 2u> NativeProjectedCloudUvRows(
        const std::array<float, 12u> &localToWorldRows,
        const std::array<float, 6u> &xy) {
    const std::array<float, 12u> transform{
            xy[0], xy[1], 0.0f, xy[2], xy[3], 0.0f,
            0.0f, 0.0f, 1.0f, xy[4], xy[5], 0.0f};
    const auto generated = NativeCloudUvGenerated(localToWorldRows);
    // The second operation is in-place Mult (008e2970). Its translation
    // tail (0045bc76..0045bca4) also groups Y+X before Z, as Compose does.
    const auto result = NativeShaderUvCompose(generated, transform);
    return {{{result[0], result[1], result[2], result[9]},
             {result[3], result[4], result[5], result[10]}}};
}

} // namespace foreverviewer
