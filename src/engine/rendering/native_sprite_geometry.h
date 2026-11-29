#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace NativeSpriteGeometry {

using Vector = std::array<float, 3>;
using Pose = std::array<float, 12>;
using Quad = std::array<Vector, 4>;
struct Axes { Vector height, width; };

namespace Detail {
// PrepareSprite (0097d6e4..0097d76b) selects x87 PC24/RTZ for Init and
// LoadSprites. These finite binary32 operations retain the extended exponent
// until an explicit store, without changing the caller's floating-point mode.
inline double Truncate(double value) {
    static_assert(sizeof(double) == 8u && std::numeric_limits<double>::is_iec559 &&
                  std::numeric_limits<double>::digits == 53);
    static_assert(sizeof(float) == 4u && std::numeric_limits<float>::is_iec559 &&
                  std::numeric_limits<float>::digits == 24);
    std::uint64_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    bits &= ~((std::uint64_t{1} << 29) - 1);
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

inline double Multiply(double a, double b) {
    return Truncate(a * b);
}

inline double Add(double a, double b) {
    const double sum = a + b;
    const double recovered = sum - a;
    const double residual = (a - (sum - recovered)) + (b - recovered);
    double result = Truncate(sum);
    // TwoSum retains a tiny opposite-sign addend even when binary64 rounds
    // the sum onto a PC24 boundary. RTZ must select the preceding magnitude.
    if (result == sum && ((sum > 0.0 && residual < 0.0) ||
                          (sum < 0.0 && residual > 0.0))) {
        std::uint64_t bits;
        std::memcpy(&bits, &result, sizeof(bits));
        bits -= std::uint64_t{1} << 29;
        std::memcpy(&result, &bits, sizeof(result));
    }
    return result;
}

inline float Store(double value) {
    constexpr float Maximum = std::numeric_limits<float>::max();
    if (std::abs(value) > static_cast<double>(Maximum)) {
        return std::signbit(value) ? -Maximum : Maximum;
    }
    float result = static_cast<float>(value);
    if (std::abs(static_cast<double>(result)) > std::abs(value)) {
        std::uint32_t bits;
        std::memcpy(&bits, &result, sizeof(bits));
        --bits;
        std::memcpy(&result, &bits, sizeof(result));
    }
    return result;
}
} // namespace Detail

// CLoadGeomDynaSprite::Init (00974450) takes rows of the retained model-view,
// including its scale. It does not normalize camera axes or invert the model.
inline Axes Initialize(const Pose &modelView, std::uint32_t viewportFlags,
                       std::uint32_t cameraFlags) {
    const float sign = ((viewportFlags ^ cameraFlags) & 1u) ? -0.5f : 0.5f;
    Axes result{};
    for (unsigned axis = 0; axis < 3; ++axis) {
        result.height[axis] = Detail::Store(Detail::Multiply(0.5, modelView[3 + axis]));
        result.width[axis] = Detail::Store(Detail::Multiply(sign, modelView[axis]));
    }
    return result;
}

// Init's ESpriteColor0=1 branch (00974748) prepares one packed diagonal per
// corner, not the source point's COLOR0. Native includes world translation in
// both axis transforms; removing it changes the two same-sign corners.
inline std::array<std::uint32_t, 4> LowQualityColors(const Axes &axes, const Pose &world) {
    const auto transform = [&](const Vector &axis) {
        Vector result;
        for (unsigned row = 0; row < 3; ++row) {
            result[row] = Detail::Store(Detail::Add(Detail::Add(Detail::Add(
                    Detail::Multiply(axis[0], world[row * 3]),
                    Detail::Multiply(axis[1], world[row * 3 + 1])),
                    Detail::Multiply(axis[2], world[row * 3 + 2])), world[9 + row]));
        }
        return result;
    };
    const auto width = transform(axes.width), height = transform(axes.height);
    std::array<std::uint32_t, 4> result{};
    for (unsigned corner = 0; corner < 4; ++corner) {
        Vector diagonal;
        for (unsigned axis = 0; axis < 3; ++axis)
            diagonal[axis] = Detail::Store(Detail::Add(
                    corner < 2 ? -height[axis] : height[axis],
                    (corner & 1u) ? -width[axis] : width[axis]));
        const float squared = Detail::Store(Detail::Add(Detail::Add(
                Detail::Multiply(diagonal[0], diagonal[0]),
                Detail::Multiply(diagonal[1], diagonal[1])),
                Detail::Multiply(diagonal[2], diagonal[2])));
        if (squared > 9.99999944e-11f) {
            const float length = Detail::Store(Detail::Truncate(std::sqrt(static_cast<double>(squared))));
            const float inverse = Detail::Store(Detail::Truncate(1.0 / static_cast<double>(length)));
            for (auto &value : diagonal) value = Detail::Store(Detail::Multiply(value, inverse));
        }
        result[corner] = 0xff000000u;
        for (unsigned axis = 0; axis < 3; ++axis) {
            const float scaled = Detail::Store(Detail::Multiply(diagonal[axis], 0.5));
            const float normalized = Detail::Store(Detail::Add(scaled, 0.5));
            const auto byte = static_cast<std::uint32_t>(Detail::Multiply(normalized, 255.0));
            result[corner] |= (byte & 0xffu) << (16u - 8u * axis);
        }
    }
    return result;
}

// Ordinary LoadSprite (00978d80), also used by FastLoadSprite (009778f0).
// Screen-radius, global-direction, rotation, pivot and depth bias are separate
// native branches. The caller must exclude them. Corners are 00,10,01,11.
inline Quad Expand(const Axes &axes, const Vector &center, float size, float aspect) {
    const float widthSize = Detail::Store(Detail::Multiply(size, aspect));
    Quad result{};
    for (unsigned axis = 0; axis < 3; ++axis) {
        const float h = Detail::Store(Detail::Multiply(axes.height[axis], size));
        const float w = Detail::Store(Detail::Multiply(axes.width[axis], widthSize));
        for (unsigned corner = 0; corner < 4; ++corner) {
            const float vertical = corner < 2 ? -h : h;
            const float horizontal = (corner & 1u) ? -w : w;
            const float first = Detail::Store(Detail::Add(center[axis], vertical));
            result[corner][axis] = Detail::Store(Detail::Add(first, horizontal));
        }
    }
    return result;
}
} // namespace NativeSpriteGeometry
