#pragma once

#include "native_deferred_unit_half_export.h"

#include <string>

namespace foreverviewer {

enum class NativeDeferredPrepassNormalExport { ShaderDefined, FusedRgBiasRtzHalf };

// The qualified native graphics pipeline combines the R/G bias addition and
// binary16 RTZ conversion. Its B export has a separate F32 addition. Preserve
// this explicit device contract rather than changing every shader/target.
inline std::string NativeDeferredNormalExportShader() {
    return NativeDeferredUnitHalfExportShader() + R"glsl(
#define FV_NATIVE_NORMAL_RTZ_EXPORT
float nativeNormalBlueBias(float scaledNormal) {
    // Keep the native F32 add separate from the preceding multiply and
    // the target's half-RTZ export; R/G intentionally use a different path.
    precise float biased = scaledNormal + 0.5;
    return clamp(biased, 0.0, 1.0);
}
float nativeNormalBiasRtz(float scaledNormal) {
    // Native R/G exports perform clamp(1 * scaledNormal + 0.5) directly to
    // binary16 with RTZ, without an intermediate rounded F32 addition.
    if (!(scaledNormal > -0.5)) return 0.0;
    if (scaledNormal >= 0.5) return 1.0;
    precise float sum = scaledNormal + 0.5;
    precise float residual = scaledNormal - (sum - 0.5);
    return nativeHalfUnitRtz(sum, residual);
}
)glsl";
}

} // namespace foreverviewer
