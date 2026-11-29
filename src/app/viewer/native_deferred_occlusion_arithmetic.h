#pragma once

#include "native_deferred_unit_half_export.h"

#include <string>

namespace foreverviewer {

enum class NativeDeferredOcclusionArithmetic { ShaderDefined, FusedProjectionRtzExport };

// Explicit arithmetic from the qualified native graphics pipeline, not a
// universal driver policy. The ordinary shader factory keeps its old contract.
inline std::string NativeDeferredOcclusionArithmeticShader() {
    return NativeDeferredUnitHalfExportShader() + R"glsl(
#define FV_NATIVE_OCCLUSION_ARITHMETIC
vec4 nativeOcclusionProjection(vec4 point, vec3 scale, vec3 offset) {
    // Native projection rounds offset * depth before the scale * point FMA.
    precise vec2 translation = mix(vec2(point.w), vec2(0.0), equal(offset.xy, vec2(0.0))) *
            mix(offset.xy, vec2(0.0), equal(vec2(point.w), vec2(0.0)));
    precise vec2 projected = fma(mix(point.xy, vec2(0.0), equal(scale.xy, vec2(0.0))),
            mix(scale.xy, vec2(0.0), equal(point.xy, vec2(0.0))), translation);
    // The audited graph duplicates depth in Z/W and factors their scale sum.
    precise float combined = scale.z + offset.z;
    precise float divisor = ((combined == 0.0) ? 0.0 : point.w) * ((point.w == 0.0) ? 0.0 : combined);
    return vec4(projected, divisor, divisor);
}

float nativeOcclusionAlphaRtz(float total) {
    if (total != total || total >= 16.0) return 0.0;
    if (total <= 0.0) return 1.0;
    // The native export computes 1 - total/16 directly to RTZ binary16.
    // Recover the subtraction residual before exact power-of-two scaling;
    // scaling a tiny total first could flush that residual to zero.
    precise float biased = 16.0 - total;
    precise float residual = -total - (biased - 16.0);
    return nativeHalfUnitRtz(biased * 0.0625, residual);
}
)glsl";
}

} // namespace foreverviewer
