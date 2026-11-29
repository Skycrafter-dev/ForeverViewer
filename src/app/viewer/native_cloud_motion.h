#pragma once

#include "engine/core/binary32_math.h"
#include "engine/core/native_float.h"
#include "engine/rendering/native_visual_transform.h"
#include "format/config/cloud_function_gbx_reader.h"

#include <array>
#include <cmath>
#include <cstdint>

namespace foreverviewer::NativeCloudMotion {

using Pose = NativeVisualTransform::Pose;
using Vector = std::array<float, 3>;

inline Pose ModelView(const Pose &root, const Pose &local, const Pose &camera) {
    // RenderTree (005304cb) retains camera * root before applying the child.
    // Delayed draws copy that SVisualLocation; flattening world first changes rounding.
    return NativeVisualTransform::Compose(local, NativeVisualTransform::Compose(root, camera));
}

inline Pose World(const Pose &root, const Pose &local) {
    // RenderTree (005304b7) composes both UseLocation nodes. Even the
    // identity parent matters: it changes the signs of root-basis zeros.
    constexpr Pose Identity{{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}};
    return ModelView(root, local, Identity);
}

inline Pose GridRoot(std::uint32_t index) {
    using namespace NativeFloat;
    const auto x = index % 8u;
    const auto z = index / 8u;
    // BuildInstances (007d35f0) rotates an identity GmMat3, including its
    // signed zero products, then replaces the duplicated solid root's pose.
    const float angle = static_cast<float>(Multiply(Multiply(
            (z & 1u) + 2u * (x & 1u), 3.141592741012573f), 0.5));
    const float sine = CIsin(angle);
    const float cosine = CIcos(angle);
    return {{
            static_cast<float>(Add(cosine, Multiply(0.0, sine))),
            static_cast<float>(Add(Multiply(0.0, sine), Multiply(0.0, cosine))),
            static_cast<float>(Add(sine, Multiply(0.0, cosine))),
            0.0f, 1.0f, 0.0f,
            static_cast<float>(Add(-sine, Multiply(0.0, cosine))),
            static_cast<float>(Add(Multiply(0.0, -sine), Multiply(0.0, cosine))),
            static_cast<float>(Add(Multiply(0.0, -sine), cosine)),
            static_cast<float>(Multiply(x, 16000.0)), 0.0f,
            static_cast<float>(Multiply(z, 16000.0))}};
}

inline float Travel(std::uint32_t milliseconds, float speed, float multiplier = 1.0f) {
    using namespace NativeFloat;
    // FILD retains the exact signed integer. Only the unsigned correction
    // rounds before multiplication (007d3fe0..007d3fff).
    const double ticks = (milliseconds & 0x80000000u) != 0u
            ? RoundMantissa(static_cast<double>(milliseconds))
            : static_cast<double>(milliseconds);
    return static_cast<float>(Multiply(Multiply(Multiply(multiplier, speed), ticks),
            0.001000000047497451));
}

inline float Wrap(float coordinate, float span) {
    using namespace NativeFloat;
    const float quotient = static_cast<float>(Divide(coordinate, span));
    const float shifted = static_cast<float>(Add(quotient, 0.5));
    double integral;
    const float fraction = static_cast<float>(std::modf(static_cast<double>(shifted), &integral));
    // The native sign-bit lookup deliberately includes negative zero.
    const float positive = static_cast<float>(Add(std::signbit(fraction) ? 1.0 : 0.0, fraction));
    const float offset = static_cast<float>(Add(positive, -0.5));
    return static_cast<float>(Multiply(offset, span));
}

inline Vector Translation(
        Pose root, const Vector &localBoxCenter, const Vector &camera,
        float travel, const forevervalidator::config::CloudFunction &function,
        float farDistance, bool cameraRelative = true,
        const std::array<float, 2> &span = {{128000.0f, 128000.0f}}) {
    using namespace NativeFloat;
    // OnRenderBefore (007d3eb0), for the existing WindDir=0 specialization.
    // Subtract the camera from the root before transforming the stored box
    // center; neither flattened world coordinates nor reconstructed bounds
    // preserve these inputs. The returned value replaces child translation.
    if (cameraRelative) {
        root[9] = static_cast<float>(Add(root[9], -camera[0]));
        root[11] = static_cast<float>(Add(root[11], -camera[2]));
    }
    const Vector wind{{static_cast<float>(Multiply(-0.0, travel)),
                       static_cast<float>(Multiply(0.0, travel)), -travel}};
    Vector center{}, moved{}, delta{};
    for (std::size_t row = 0; row < 3; ++row) {
        center[row] = static_cast<float>(Add(Add(Add(
                Multiply(root[row * 3 + 1], localBoxCenter[1]),
                Multiply(localBoxCenter[0], root[row * 3])),
                Multiply(root[row * 3 + 2], localBoxCenter[2])), root[9 + row]));
        moved[row] = static_cast<float>(Add(center[row], wind[row]));
    }
    moved[0] = Wrap(moved[0], span[0]);
    moved[2] = Wrap(moved[2], span[1]);
    for (std::size_t row = 0; row < 3; ++row) {
        delta[row] = static_cast<float>(Add(moved[row], -center[row]));
    }
    const float x = static_cast<float>(Add(Add(Multiply(root[0], delta[0]),
            Multiply(root[3], delta[1])), Multiply(root[6], delta[2])));
    const float z = static_cast<float>(Add(Add(Multiply(delta[1], root[5]),
            Multiply(delta[0], root[2])), Multiply(delta[2], root[8])));
    if (function.centered && cameraRelative) {
        moved[0] = static_cast<float>(Add(moved[0], camera[0]));
        moved[2] = static_cast<float>(Add(moved[2], camera[2]));
    }
    return {{x, forevervalidator::config::CloudFunctionHeight(
            function, moved[0], moved[2], farDistance), z}};
}

} // namespace foreverviewer::NativeCloudMotion
