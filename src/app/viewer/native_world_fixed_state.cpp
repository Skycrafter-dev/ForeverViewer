#include "app/viewer/native_world_fixed_state.h"

#include "engine/core/native_float.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace foreverviewer {
namespace {
using namespace NativeFloat;
double Subtract(double first, double second) {
    return RoundMantissa(first - second);
}
bool PixelConstants(NativeWorldFixedState::Capabilities capabilities) {
    return capabilities.deviceType == 2u || capabilities.pixelShaderVersion >= 0x300u;
}
} // namespace

void NativeWorldFixedState::Float(std::size_t row, const std::array<float, 4> &value) {
    std::memcpy(values_[row].data(), value.data(), sizeof(value));
    written_.set(row);
}

void NativeWorldFixedState::Boolean(std::size_t row, std::uint32_t value) {
    values_[row] = {value, 0, 0, 0};
    written_.set(row);
}

void NativeWorldFixedState::SetFog(const NativeWorldShaderFog *fog,
        const std::array<float, 3> &color, Capabilities capabilities) {
    // BindedConstantSetFog (0099dbf0) writes only b14 on the disabled branch.
    Boolean(1, fog && fog->enabled ? 1u : 0u);
    if (!fog || !fog->enabled) return;
    float heightSpan = static_cast<float>(Subtract(fog->heightEnd, fog->heightStart));
    if (heightSpan <= 0.0001f) heightSpan = 0.0001f;
    const float heightScale = static_cast<float>(Divide(
            Subtract(fog->heightMultiplierEnd, fog->heightMultiplierStart), heightSpan));
    const float heightTranslation = static_cast<float>(Subtract(fog->heightMultiplierStart,
            Multiply(fog->heightStart, heightScale)));
    fogHeight_ = {heightScale, heightTranslation};
    Boolean(2, fog->mode == 1u);
    Boolean(3, std::fabs(static_cast<float>(Subtract(fog->exponent, 1.0))) > 0.01f);
    Boolean(4, std::fabs(static_cast<float>(Subtract(
            fog->heightMultiplierStart, fog->heightMultiplierEnd))) > 0.01f);
    const float inverseSpan = static_cast<float>(Divide(1.0, Subtract(fog->end, fog->start)));
    Float(5, {inverseSpan, static_cast<float>(Multiply(inverseSpan, -fog->start)), fog->exponent, 1});
    // The original fcom branches select the second operand when unordered,
    // but the first on equality (including opposite signed zeroes).
    const float first = fog->heightMultiplierStart, second = fog->heightMultiplierEnd;
    Float(6, {second >= first ? first : second, second <= first ? first : second,
            static_cast<float>(Subtract(fog->outputEnd, fog->outputStart)), fog->outputStart});
    if (PixelConstants(capabilities)) Float(10, {color[0], color[1], color[2], 1});
}

void NativeWorldFixedState::BeginCamera(std::optional<std::uint32_t> orthographic,
        const NativeVisualTransform::Pose &worldToCamera, Capabilities capabilities) {
    // RenderCameraBegin (0099d750), including GmMat43::Set (0098e2f0).
    Boolean(0, orthographic.value_or(0u));
    if (!PixelConstants(capabilities)) return;
    for (std::size_t row = 0; row < 3; ++row)
        Float(11 + row, {worldToCamera[row * 3], worldToCamera[row * 3 + 1],
                worldToCamera[row * 3 + 2], worldToCamera[9 + row]});
}

void NativeWorldFixedState::SetLighting(const AmbientLight *firstAmbient, bool useAmbient,
        const DirectionalLight *directional, std::size_t count) {
    // LightLoadAndEnable (009a92e0): raw ambient floats, not packed D3DRS_AMBIENT.
    std::array<float, 4> ambient{0, 0, 0, 1};
    if (firstAmbient && useAmbient && (firstAmbient->flags & 1u)) {
        for (std::size_t i = 0; i < 3; ++i)
            ambient[i] = static_cast<float>(Multiply(firstAmbient->rgb[i], firstAmbient->intensity));
        ambient[3] = static_cast<float>(Subtract(1.0, Divide(Add(Add(ambient[0], ambient[1]), ambient[2]), 3.0)));
    }
    Float(7, ambient);
    std::array<float, 4> direct{0, 0, 0, 1}, doubleSided = direct;
    for (std::size_t i = 0; i < count; ++i) {
        if (!(directional[i].flags & 1u)) continue;
        std::copy(directional[i].rgb.begin(), directional[i].rgb.end(), direct.begin());
        std::copy(directional[i].doubleSidedRgb.begin(), directional[i].doubleSidedRgb.end(), doubleSided.begin());
        break;
    }
    Float(8, direct);
    Float(9, doubleSided);
}

bool NativeWorldFixedState::operator()(const NativeAuthoredValueRequest &request,
        NativeAuthoredWords *destination, std::size_t count) const {
    if (!destination || request.parameter || !request.sampler.empty() || request.usage != 0u) return false;
    const auto &registry = NativeAuthoredBuiltinRegistry();
    const auto begin = registry.end() - 12;
    auto definition = request.definition;
    if (definition == UINT32_MAX) {
        const auto found = std::find_if(begin, registry.end(), [&](const auto &entry) { return entry.name == request.name; });
        definition = static_cast<std::uint32_t>(found - registry.begin());
    }
    if (definition < registry.size() - 12 || definition >= registry.size()) return false;
    const auto &entry = registry[definition];
    if (entry.name != request.name || entry.bank != request.bank || entry.registers != count) return false;
    const auto row = definition - (registry.size() - 12);
    for (std::size_t i = 0; i < count; ++i) if (!written_[row + i]) return false;
    std::copy_n(values_.begin() + row, count, destination);
    return true;
}

} // namespace foreverviewer
