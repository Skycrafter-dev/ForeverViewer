#pragma once

#include "native_deferred_unit_half_export.h"

#include <string>

namespace foreverviewer {

// DeferredShadowPssmPC3 with DShadow_NeedCmp, not a comparison sampler.
// The audited graphics contract uses DX9-zero FMAs and an F32 -> half RTZ
// color export. Shadow coordinates are affine: BilinearDepthCmp does not
// divide by W. Sampler selection, map formats and constants belong to the
// keeper; floating-point maps must not be replaced with D16 comparison maps.
inline std::string NativeDeferredManualShadowArithmeticShader() {
    return R"glsl(
float shadowFma(float a, float b, float c) {
    precise float result = fma(b == 0.0 ? 0.0 : a, a == 0.0 ? 0.0 : b, c);
    return result;
}
vec3 shadowFma(vec3 a, vec3 b, vec3 c) {
    precise vec3 result = fma(mix(a, vec3(0.0), equal(b, vec3(0.0))),
                             mix(b, vec3(0.0), equal(a, vec3(0.0))), c);
    return result;
}
)glsl";
}

inline std::string NativeDeferredManualShadowVertexShader(unsigned shadowCount) {
    if (shadowCount < 1u || shadowCount > 6u) return {};
    return "#version 330 core\n#extension GL_ARB_gpu_shader5 : require\n#define SHADOW_COUNT " +
        std::to_string(shadowCount) + R"glsl(
layout(location=0) in vec3 aPosition;
layout(location=1) in vec2 aTexCoord;
uniform vec4 uProjection[4];
uniform vec4 uDepthTexCoord[2];
uniform vec4 uShadowOrigin[SHADOW_COUNT];
uniform vec4 uShadowU[SHADOW_COUNT];
uniform vec4 uShadowV[SHADOW_COUNT];
invariant gl_Position;
out vec2 vDepthTexCoord;
out vec3 vShadowScale[SHADOW_COUNT];
)glsl" + NativeDeferredManualShadowArithmeticShader() + R"glsl(
float shadowPositionDot(vec4 a, vec4 b) {
    precise vec4 product = mix(a, vec4(0.0), equal(b, vec4(0.0))) *
                          mix(b, vec4(0.0), equal(a, vec4(0.0)));
    precise float xy = product.x + product.y;
    precise float xyz = xy + product.z;
    precise float result = xyz + product.w;
    return result;
}
float shadowDepthCoord(vec4 row) {
    // The zero Z term is eliminated by the original vertex compiler.
    float originU = shadowFma(aTexCoord.x, row.x, row.w);
    return shadowFma(aTexCoord.y, row.y, originU);
}
void main() {
    vec4 position = vec4(aPosition, 1.0);
    gl_Position = vec4(shadowPositionDot(position, uProjection[0]),
                       shadowPositionDot(position, uProjection[1]),
                       shadowPositionDot(position, uProjection[2]),
                       shadowPositionDot(position, uProjection[3]));
    gl_Position.y = -gl_Position.y;
    gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;
    vDepthTexCoord = vec2(shadowDepthCoord(uDepthTexCoord[0]), shadowDepthCoord(uDepthTexCoord[1]));
    for (int i = 0; i < SHADOW_COUNT; ++i) {
        vec3 originU = shadowFma(uShadowU[i].xyz, vec3(aTexCoord.x), uShadowOrigin[i].xyz);
        vShadowScale[i] = shadowFma(uShadowV[i].xyz, vec3(aTexCoord.y), originU);
    }
}
)glsl";
}

inline std::string NativeDeferredManualShadowFragmentShader(unsigned shadowCount) {
    if (shadowCount < 1u || shadowCount > 6u) return {};
    return "#version 330 core\n#extension GL_ARB_gpu_shader5 : require\n#define SHADOW_COUNT " +
        std::to_string(shadowCount) + R"glsl(
uniform sampler2D uDepth;
uniform sampler2D uShadows[SHADOW_COUNT];
uniform vec4 uDepthRange;
uniform vec4 uShadowTranslation[SHADOW_COUNT];
uniform vec4 uShadowWeights[3];
uniform vec4 uShadowCorners[SHADOW_COUNT * 2];
uniform vec4 uShadowDimensions[SHADOW_COUNT];
in vec2 vDepthTexCoord;
in vec3 vShadowScale[SHADOW_COUNT];
out vec4 fragColor;
)glsl" + NativeDeferredManualShadowArithmeticShader() + NativeDeferredUnitHalfExportShader() + R"glsl(
float shadowCompare(float stored, float receiver) {
    precise float delta = stored - receiver;
    // The compiled D3D comparison is ordered >= on -delta, then 0/1 select.
    // Equality is shadowed; unordered input takes the same branch as light.
    return -delta >= 0.0 ? 0.0 : 1.0;
}
float shadowBilinear(sampler2D image, vec3 coordinate, vec4 top, vec4 bottom, vec4 dimensions) {
    float tl = shadowCompare(texture(image, coordinate.xy + top.xy).r, coordinate.z);
    float tr = shadowCompare(texture(image, coordinate.xy + top.wz).r, coordinate.z);
    float bl = shadowCompare(texture(image, coordinate.xy + bottom.xy).r, coordinate.z);
    float br = shadowCompare(texture(image, coordinate.xy + bottom.wz).r, coordinate.z);
    float x = fract(shadowFma(coordinate.x, dimensions.x, dimensions.z));
    float y = fract(shadowFma(coordinate.y, dimensions.y, dimensions.z));
    precise float topDelta = tr - tl;
    precise float bottomDelta = br - bl;
    float topLight = shadowFma(x, topDelta, tl);
    float bottomLight = shadowFma(x, bottomDelta, bl);
    precise float verticalDelta = bottomLight - topLight;
    return shadowFma(y, verticalDelta, topLight);
}
void main() {
    float depth = texture(uDepth, vDepthTexCoord).r;
    float cameraZ = shadowFma(depth, uDepthRange.w, uDepthRange.x);
    float light = 0.0;
    for (int i = 0; i < SHADOW_COUNT; ++i) {
        vec3 coordinate = shadowFma(vShadowScale[i], vec3(cameraZ), uShadowTranslation[i].xyz);
        float sampleLight = shadowBilinear(uShadows[i], coordinate,
            uShadowCorners[2 * i], uShadowCorners[2 * i + 1], uShadowDimensions[i]);
        if (i == 0) light = sampleLight;
        else {
            int pair = i - 1;
            vec2 scaleOffset = pair % 2 == 0 ? uShadowWeights[pair / 2].xy : uShadowWeights[pair / 2].zw;
            float weight = clamp(shadowFma(cameraZ, scaleOffset.x, scaleOffset.y), 0.0, 1.0);
            precise float delta = sampleLight - light;
            light = shadowFma(weight, delta, light);
        }
    }
    fragColor = vec4(nativeHalfUnitRtz(light, 0.0));
}
)glsl";
}

} // namespace foreverviewer
