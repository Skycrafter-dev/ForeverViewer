#pragma once

#include "native_shadow_frame.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace foreverviewer::NativeShadowLocation {

using NativeShadowFrame::Vector;
using NativeShadowFrame::Pose;

struct Light {
    Vector color{{1.0f, 1.0f, 1.0f}};
    float intensity = 1.0f, shadowIntensity = 1.0f;
    float radius = 0.0f, innerCosine = 1.0f, outerCosine = -1.0f;
    float shadowHue = 0.0f, shadowSaturation = 0.0f;
};

struct State {
    Pose world{}, view{};
    float lightness = 1.0f;
    Vector color{{1.0f, 1.0f, 1.0f}};
};

namespace Detail {

// SetDOV (008e17c0): bit 18 selects the stable-axis policy. The other
// policy uses world Y except when its stored cross-product length is tiny.
inline NativeShadowFrame::Rotation Orientation(const Vector &direction, bool stable) {
    if (stable) return NativeShadowFrame::StableOrientation(direction);
    Vector forward = direction, up{{0.0f, 1.0f, 0.0f}};
    auto side = NativeShadowFrame::Detail::Cross(up, forward);
    if (NativeShadowFrame::Detail::Dot(side, side) < 9.99999944e-11f) up = {{1.0f, 0.0f, 0.0f}};
    side = NativeShadowFrame::Detail::Cross(up, forward);
    NativeShadowFrame::Detail::Normalize(side);
    NativeShadowFrame::Detail::Normalize(forward);
    up = NativeShadowFrame::Detail::Cross(forward, side);
    return {{side[0], up[0], forward[0], side[1], up[1], forward[1], side[2], up[2], forward[2]}};
}

// IsNearlyEqual (008e7ce0) uses a relative interval around the second
// operand, with no absolute epsilon and no intermediate boundary store.
inline bool NearlyEqual(const Vector &position, const Vector &center) {
    using namespace NativeFloat;
    for (unsigned i = 0; i < 3; ++i) {
        const double tolerance = Multiply(std::abs(center[i]), 0.000009999999747378752);
        if (Add(center[i], -tolerance) > position[i] || position[i] > Add(center[i], tolerance)) return false;
    }
    return true;
}

// ValueHLS (00836af0) wraps once, compares stored 1/6 and 2/3, and
// divides by stored 1/6. Multiplication by six is not equivalent.
inline float HueValue(float minimum, float maximum, float hue) {
    using namespace NativeFloat;
    if (hue > 1.0f) hue = static_cast<float>(Add(hue, -1.0));
    else if (hue < 0.0f) hue = static_cast<float>(Add(hue, 1.0));
    const double span = Add(maximum, -static_cast<double>(minimum));
    if (hue < 0.1666666716337204f)
        return static_cast<float>(Add(minimum, Divide(Multiply(hue, span), 0.1666666716337204)));
    if (hue < 0.5f) return maximum;
    if (hue < 0.6666666865348816f)
        return static_cast<float>(Add(minimum, Divide(Multiply(Add(0.6666666865348816, -static_cast<double>(hue)), span),
                0.1666666716337204)));
    return minimum;
}

inline Vector ShadowColor(float hue, float lightness, float saturation) {
    using namespace NativeFloat;
    // GxColor::SetHLS (008371d0), without the unused alpha output.
    const float maximum = static_cast<float>(lightness > 0.5f
            ? Add(Add(saturation, lightness), -Multiply(saturation, lightness))
            : Multiply(Add(saturation, 1.0), lightness));
    const float minimum = static_cast<float>(Add(Add(lightness, lightness), -static_cast<double>(maximum)));
    if (std::abs(saturation) < 0.000009999999747378752f) return {{lightness, lightness, lightness}};
    return {{HueValue(minimum, maximum, static_cast<float>(Add(hue, 0.3333333432674408))),
             HueValue(minimum, maximum, hue),
             HueValue(minimum, maximum, static_cast<float>(Add(hue, -0.3333333432674408)))}};
}

} // namespace Detail

// Shadow_ComputeFrustumLocation (009adaf0), world volumes with no corpus.
// The scheduler clears corpus before this call. Geometry/light queries are
// supplied, but orientation, attenuation, color and inverse arithmetic are not.
// Failed near-equality leaves all state intact. Low-light rejection happens
// after publishing the world pose, but before publishing view/color/lightness.
template <class Queries>
bool ComputeWorld(const Vector &center, std::uint32_t groupFlags, std::uint32_t volumeFlags,
        const Light &light, State &state, Queries &queries) {
    using namespace NativeFloat;
    Vector position{}, direction{};
    float attenuation;
    const auto setWorld = [&](const Vector &forward, const Vector &eye) {
        const auto rotation = Detail::Orientation(forward, (groupFlags & 0x40000u) != 0u);
        std::copy(rotation.begin(), rotation.end(), state.world.begin());
        std::copy(eye.begin(), eye.end(), state.world.begin()+9);
    };
    if (!queries.LightPosition(position)) {
        if (!queries.LightDirection(direction)) throw std::invalid_argument("Shadow light has no qualified position or direction");
        setWorld(direction, center);
        attenuation = light.shadowIntensity;
    } else {
        const bool spot = queries.LightType() == 5u;
        if ((volumeFlags & 0x800u) && spot) {
            state.world = queries.LightWorldPose();
            attenuation = 1.0f;
        } else {
            if (Detail::NearlyEqual(position, center)) return false;
            Vector delta;
            for (unsigned i = 0; i < 3; ++i) delta[i] = static_cast<float>(Add(center[i], -static_cast<double>(position[i])));
            setWorld(delta, position);
            const float squared = NativeShadowFrame::Detail::Dot(delta, delta);
            double relative = Divide(squared, Multiply(light.radius, light.radius));
            if (relative >= 1.0) relative = 1.0;
            const float storedRelative = static_cast<float>(relative);
            attenuation = static_cast<float>(Multiply(Add(1.0, -static_cast<double>(storedRelative)), light.shadowIntensity));
            if (spot) {
                queries.LightDirection(direction);
                const float root = static_cast<float>(std::sqrt(static_cast<double>(squared)));
                const float reciprocal = static_cast<float>(Divide(1.0, root));
                for (auto &value : delta) value = static_cast<float>(Multiply(value, reciprocal));
                const float cosine = NativeShadowFrame::Detail::Dot(direction, delta);
                float cone = static_cast<float>(Divide(Add(cosine, -static_cast<double>(light.outerCosine)),
                        Add(light.innerCosine, -static_cast<double>(light.outerCosine))));
                if (cone <= 0.0f) cone = 0.0f;
                else if (cone >= 1.0f) cone = 1.0f;
                attenuation = static_cast<float>(Multiply(cone, attenuation));
            }
        }
    }
    Vector color;
    for (unsigned i = 0; i < 3; ++i) color[i] = static_cast<float>(Multiply(light.color[i], light.intensity));
    const float greenBlue = color[2] >= color[1] ? color[2] : color[1];
    const float maximum = greenBlue >= color[0] ? (color[1] > color[2] ? color[1] : color[2]) : color[0];
    const float strength = static_cast<float>(Multiply(maximum, attenuation));
    if (strength < 0.009999999776482582f && (volumeFlags & 0x100u)) return false;
    state.lightness = static_cast<float>(Add(1.0, -static_cast<double>(strength)));
    state.color = Detail::ShadowColor(light.shadowHue, state.lightness, light.shadowSaturation);
    state.view = NativeCameraView::Inverse(state.world);
    return true;
}

} // namespace foreverviewer::NativeShadowLocation
