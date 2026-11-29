#pragma once

#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

namespace NativeFloat {

inline double RoundMantissa(double value) {
    static_assert(sizeof(double) == 8u && std::numeric_limits<double>::is_iec559);
    static_assert(sizeof(float) == 4u && std::numeric_limits<float>::is_iec559);
    std::uint64_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    if ((bits & 0x7ff0000000000000ull) == 0x7ff0000000000000ull) return value;
    // x87 PC=24 rounds the significand without restricting the exponent.
    constexpr unsigned Discarded = std::numeric_limits<double>::digits -
            std::numeric_limits<float>::digits;
    constexpr std::uint64_t Mask = (std::uint64_t{1} << Discarded) - 1u;
    bits += (Mask >> 1u) + ((bits >> Discarded) & 1u);
    bits &= ~Mask;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

inline double Multiply(double first, double second) {
    return RoundMantissa(first * second);
}

inline double Add(double first, double second) {
    return RoundMantissa(first + second);
}

inline double Divide(double first, double second) {
    return RoundMantissa(first / second);
}

// Binary32 arithmetic in the same operation order rounds exactly like
// Multiply and Add while every product stays a normal binary32 value:
// binary64 holds binary32 products exactly, its 53 bits make rounding a
// binary64 sum again to 24 bits innocuous, and sums that underflow are
// exact either way. Operands that are zero or within [2^-60, 2^60] keep
// products of two operands within [2^-120, 2^120] and sums of a few finite.
inline bool Binary32Exact(const float *values, std::size_t count) {
    if constexpr (FLT_EVAL_METHOD != 0) return false;
    // On magnitudes' bits, whose order is their values': 0 or between the
    // bits of 2^-60 and 2^60 (NaN and infinity above).
    constexpr std::uint32_t Low = 0x21800000u;
    constexpr std::uint32_t High = 0x5d800000u;
    bool exact = true;
    for (std::size_t index = 0; index < count; ++index) {
        std::uint32_t bits;
        std::memcpy(&bits, &values[index], sizeof bits);
        bits &= 0x7fffffffu;
        exact &= bits == 0u || bits - Low <= High - Low;
    }
    return exact;
}

} // namespace NativeFloat
