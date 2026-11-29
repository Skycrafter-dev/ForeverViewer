#pragma once

#include <string>

namespace foreverviewer {

inline std::string NativeDeferredUnitHalfExportShader() {
    return R"glsl(
float nativeHalfUnitValue(uint halfBits) {
    // Every finite nonnegative binary16 value is exact in F32.
    if (halfBits < 1024u) return float(halfBits) * (1.0 / 16777216.0);
    uint exponent = (halfBits >> 10u) + 112u;
    return uintBitsToFloat((exponent << 23u) | ((halfBits & 1023u) << 13u));
}

// rounded is finite in [0,65504]; residual has the sign of its discarded
// exact part. Unit-range deferred exports are a subset of this domain.
float nativeHalfUnitRtz(float rounded, float residual) {
    uint bits = floatBitsToUint(rounded);
    // Rebias 127 -> 15 and truncate 23 -> 10 fraction bits. Half subnormals
    // instead have a fixed 2^-24 quantum.
    uint exponent = bits >> 23u;
    uint fraction = bits & 0x7fffffu;
    if (exponent < 103u) return 0.0;
    uint halfBits;
    if (exponent < 113u) halfBits = (fraction | 0x800000u) >> (126u - exponent);
    else halfBits = ((exponent - 112u) << 10u) | (fraction >> 13u);
    // Only an exact half boundary rounded upward by F32 needs its predecessor.
    if (nativeHalfUnitValue(halfBits) == rounded && residual < 0.0) --halfBits;
    return nativeHalfUnitValue(halfBits);
}
)glsl";
}

} // namespace foreverviewer
