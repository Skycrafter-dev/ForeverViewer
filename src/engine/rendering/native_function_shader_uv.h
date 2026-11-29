#pragma once

#include "engine/core/binary32_math.h"
#include "engine/core/native_float.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <stdexcept>

namespace NativeFunctionShaderUv {
using Words = std::array<std::uint32_t, 6>;
using Transform2 = std::optional<std::array<float, 6>>;
using Transform4 = std::optional<std::array<float, 16>>;
inline float Real(std::uint32_t word) { float value; std::memcpy(&value, &word, 4); return value; }
inline std::uint32_t Word(float value) { std::uint32_t word; std::memcpy(&word, &value, 4); return word; }
inline float Stored(float value) {
    auto bits = Word(value);
    if ((bits & 0x7fffffffu) > 0x7f800000u) bits |= 0x00400000u;
    return Real(bits);
}

inline double Unsigned(std::uint32_t value) {
    // FILD signed32; conditional FADD 2^32, under the game's x87 PC=24.
    return value < 0x80000000u ? static_cast<double>(value) :
            NativeFloat::Add(static_cast<double>(static_cast<std::int64_t>(value) - 0x100000000ll), 4294967296.0);
}

inline float TimePhase(std::uint32_t timeMs, float period) {
    const float quotient = static_cast<float>(NativeFloat::Divide(
            NativeFloat::Divide(Unsigned(timeMs), 1000.0), period));
    double integral = 0.0;
    const float fraction = static_cast<float>(std::modf(static_cast<double>(quotient), &integral));
    return fraction + (std::signbit(fraction) ? 1.0f : 0.0f);
}

inline float Wave(float phase, std::uint32_t flags) {
    phase = Stored(phase);
    if ((flags & 0x100u) != 0u) {
        const float distance = std::fabs(phase - 0.5f);
        phase = distance + distance;
    }
    if ((flags & 0x200u) != 0u) {
        const float radians = static_cast<float>(NativeFloat::Multiply(phase, 3.1415927410125732421875));
        const float cosine = CIcos(radians);
        phase = 0.5f - cosine * 0.5f;
    }
    return phase;
}

inline void PreComputeGrid(Words &parameters) {
    const auto frames = parameters[0], columns = parameters[1], rows = parameters[2];
    if (columns == 0u) throw std::logic_error("Native UV grid has zero columns");
    parameters[3] = Word(static_cast<float>(NativeFloat::Divide(1.0, Unsigned(columns))));
    const auto height = rows != 0u ? rows : (columns + frames - 1u) / columns;
    parameters[4] = Word(static_cast<float>(NativeFloat::Divide(1.0, Unsigned(height))));
}

inline std::uint32_t FloorIndex(float value) {
    const double floored = std::floor(static_cast<double>(value));
    if (!(floored >= -2147483648.0 && floored < 2147483648.0)) return 0x80000000u;
    return static_cast<std::uint32_t>(static_cast<std::int32_t>(floored));
}

// 00598f40, after its cache/layer lookup. Only allocation/removal changes the
// shader's dirty bits; in-place matrix edits do not. Signal 5's bitmap-copy
// transport belongs to the bitmap update subsystem, not a UV matrix.
inline bool Transform(std::uint32_t flags, const Words &parameters, float phase,
                      Transform2 &xy, Transform4 &matrix) {
    const auto type = flags & 0xffu;
    if (type == 5u) return false;
    if (type == 7u) {
        if (!xy) return false;
        xy.reset(); matrix.reset(); return true;
    }
    if (type == 9u) {
        if (matrix) for (unsigned row = 0; row < 4; ++row) if ((parameters[0] & (1u << row)) != 0u) {
            (*matrix)[4u * row] = (*matrix)[4u * row + 1u] = (*matrix)[4u * row + 2u] = 0.0f;
            (*matrix)[4u * row + 3u] = phase;
        }
        return false;
    }
    const bool created = !xy;
    if (!xy) xy = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    auto &out = *xy;
    const auto p = [&](unsigned index) { return Real(parameters[index]); };
    if (type == 0u || type == 4u) {
        out = {type == 4u ? p(4) : 1.0f, 0.0f, 0.0f, type == 4u ? p(5) : 1.0f,
               p(0) + p(2) * phase, p(1) + phase * p(3)};
    } else if (type == 1u) {
        const auto angle = [&](float offset) {
            const auto half = NativeFloat::Multiply(NativeFloat::Add(offset, phase), 3.1415927410125732421875);
            return static_cast<float>(NativeFloat::Add(half, half));
        };
        const float x = CIcos(angle(p(4))) * p(2), y = CIsin(angle(p(5))) * p(3);
        out = {1.0f, 0.0f, 0.0f, 1.0f, x + p(0), p(1) + y};
    } else if (type == 2u) {
        const float degrees = static_cast<float>(NativeFloat::Add(NativeFloat::Multiply(
                NativeFloat::Add(p(3), -static_cast<double>(p(2))), phase), p(2)));
        const float radians = static_cast<float>(NativeFloat::Divide(
                NativeFloat::Multiply(degrees, 3.1415927410125732421875), 180.0));
        const float sine = CIsin(radians), cosine = CIcos(radians);
        // GmMat2::Rotate followed by GmVec2::Mult, not SetRotation's layout.
        out = {cosine - sine * 0.0f, 0.0f * cosine - sine,
               sine + cosine * 0.0f, cosine + sine * 0.0f, -p(0), -p(1)};
        const float y = out[2] * out[4] + out[3] * out[5];
        const float x = out[1] * out[5] + out[0] * out[4];
        out[4] = x + p(0); out[5] = p(1) + y;
    } else if (type == 3u) {
        if (parameters[1] == 0u) throw std::logic_error("Native UV grid has zero columns");
        const float scaled = static_cast<float>(NativeFloat::Multiply(
                NativeFloat::Multiply(Unsigned(parameters[0]), phase), 0.9999900000002526));
        const auto index = FloorIndex(scaled), row = index / parameters[1], column = index % parameters[1];
        const float y = static_cast<float>((parameters[5] & 1u) != 0u
                ? NativeFloat::Add(1.0, -NativeFloat::Multiply(Unsigned(row + 1u), p(4)))
                : NativeFloat::Multiply(Unsigned(row), p(4)));
        out = {p(3), 0.0f, 0.0f, p(4), static_cast<float>(NativeFloat::Multiply(Unsigned(column), p(3))), y};
    } else if (type == 6u) {
        const float x = p(2) * phase + p(0), y = p(1) + phase * p(3);
        out = {x, 0.0f, 0.0f, y, p(4) * -x, p(5) * -y};
    }
    return created;
}
} // namespace NativeFunctionShaderUv
