#pragma once

#include "native_deferred_unit_half_export.h"

namespace foreverviewer {

enum class NativeShadowCasterExport { Float32, FusedBiasRtzHalf };

// Qualified native R16F casters fuse slope + depth into an RTZ binary16
// export. R32F casters retain their separate F32 addition. This is an explicit
// graphics contract, not a global change to half-float render targets.
inline std::string NativeShadowCasterHalfExportShader() {
    return NativeDeferredUnitHalfExportShader() + R"glsl(
float nativeShadowBiasRtz(float slope, float depth) {
    precise float sum = slope + depth;
    if (isnan(sum) || isinf(slope) || isinf(depth)) return sum;
    // FastTwoSum recovers the sign of the part lost by the F32 addition.
    // Without it, an upward-rounded exact half boundary is one ULP too high.
    precise float high = abs(slope) >= abs(depth) ? slope : depth;
    precise float low = abs(slope) >= abs(depth) ? depth : slope;
    precise float recovered = sum - high;
    precise float residual = low - recovered;
    uint sign = floatBitsToUint(sum) & 0x80000000u;
    if (abs(sum) > 65504.0) return uintBitsToFloat(0x477fe000u | sign);
    float magnitude = nativeHalfUnitRtz(abs(sum), sign != 0u ? -residual : residual);
    return uintBitsToFloat(floatBitsToUint(magnitude) | sign);
}
)glsl";
}

} // namespace foreverviewer
