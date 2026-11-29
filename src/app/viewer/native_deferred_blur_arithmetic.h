#pragma once

#include <string>

namespace foreverviewer {

enum class NativeDeferredBlurArithmetic { ShaderDefined, FusedCenterPrediction };

inline std::string NativeDeferredBlurArithmeticShader() {
    return R"glsl(
#define FV_NATIVE_BLUR_ARITHMETIC
float nativeDepthPrediction(float x0, float x1, float y0, float y1, float center) {
    // This device contract starts with center, unlike the legacy dot/add path.
    precise float x = fma(x0, x1, center);
    precise float result = fma(y0, y1, x);
    return result;
}

vec4 nativeBlurFirstPair(vec4 center, vec4 positive, float centerWeight, float positiveWeight) {
    // The positive tap is rounded first; the center contribution is fused.
    precise vec4 term = mix(positive, vec4(0.0), equal(vec4(positiveWeight), vec4(0.0))) *
            mix(vec4(positiveWeight), vec4(0.0), equal(positive, vec4(0.0)));
    precise vec4 result = fma(mix(center, vec4(0.0), equal(vec4(centerWeight), vec4(0.0))),
            mix(vec4(centerWeight), vec4(0.0), equal(center, vec4(0.0))), term);
    return result;
}
)glsl";
}

} // namespace foreverviewer
