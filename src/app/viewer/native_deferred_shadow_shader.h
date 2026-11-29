#pragma once

#include <string>

namespace foreverviewer {

// Installed DeferredShadowPssmPC3, hardware comparison specialization.
// Activation, prepass geometry, sampler state and target lifetime are caller
// contracts. These shaders do not reconstruct missing depth from color draws.
// Preserve the captured D3D multiply-zero guards and contraction policy: its
// SPIR-V has no NoContraction decorations. Adding `precise` changes the mask.
inline std::string NativeDeferredShadowVertexShader(unsigned shadowCount) {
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
out vec2 vDepthTexCoord;
out vec4 vShadowScale[SHADOW_COUNT];

vec4 nativeMultiply(vec4 a, vec4 b) {
    return mix(a, vec4(0.0), equal(b, vec4(0.0))) *
           mix(b, vec4(0.0), equal(a, vec4(0.0)));
}
float nativeDot(vec4 a, vec4 b) {
    vec4 product = nativeMultiply(a, b);
    float xy = product.x + product.y;
    float xyz = xy + product.z;
    float result = xyz + product.w;
    return result;
}
void main() {
    vec4 p = vec4(aPosition, 1.0);
    vec4 tc = vec4(aTexCoord, 0.0, 1.0);
    gl_Position = vec4(nativeDot(p,uProjection[0]), nativeDot(p,uProjection[1]),
                       nativeDot(p,uProjection[2]), nativeDot(p,uProjection[3]));
    // Retain native top-row texture coordinates in the GL render target.
    gl_Position.y = -gl_Position.y;
    // Preserve D3D arithmetic through the vertex product before converting Z.
    gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;
    vDepthTexCoord = vec2(nativeDot(tc,uDepthTexCoord[0]), nativeDot(tc,uDepthTexCoord[1]));
    for (int i = 0; i < SHADOW_COUNT; ++i) {
        vec4 u = nativeMultiply(uShadowU[i], vec4(aTexCoord.x));
        vec4 originU = u + uShadowOrigin[i];
        vec4 v = nativeMultiply(uShadowV[i], vec4(aTexCoord.y));
        vec4 result = v + originU;
        vShadowScale[i] = result;
    }
}
)glsl";
}

inline std::string NativeDeferredShadowFragmentShader(unsigned shadowCount) {
    if (shadowCount < 1u || shadowCount > 6u) return {};
    return "#version 330 core\n#extension GL_ARB_gpu_shader5 : require\n#define SHADOW_COUNT " +
            std::to_string(shadowCount) + R"glsl(
uniform sampler2D uDepth;
uniform sampler2DShadow uShadows[SHADOW_COUNT];
uniform vec4 uDepthRange;
uniform vec4 uShadowTranslation[SHADOW_COUNT];
uniform vec4 uShadowWeights[3];
in vec2 vDepthTexCoord;
in vec4 vShadowScale[SHADOW_COUNT];
out vec4 fragColor;

float nativeMultiply(float a, float b) {
    return (b == 0.0 ? 0.0 : a) * (a == 0.0 ? 0.0 : b);
}
vec4 nativeMultiply(vec4 a, vec4 b) {
    return mix(a, vec4(0.0), equal(b, vec4(0.0))) *
           mix(b, vec4(0.0), equal(a, vec4(0.0)));
}
void main() {
    float depth = texture(uDepth, vDepthTexCoord).x;
    float scaledDepth = nativeMultiply(depth, uDepthRange.w);
    float cameraZ = scaledDepth + uDepthRange.x;
    float light = 0.0;
    for (int i = 0; i < SHADOW_COUNT; ++i) {
        vec4 scaled = nativeMultiply(vShadowScale[i], vec4(cameraZ));
        vec4 tc = scaled + uShadowTranslation[i];
        float inverseW = 1.0 / tc.w;
        vec3 projected = tc.xyz * inverseW;
        float sampleLight = texture(uShadows[i], projected);
        if (i == 0) {
            light = sampleLight;
        } else {
            int pair = i - 1;
            vec2 scaleOffset = (pair % 2 == 0) ? uShadowWeights[pair / 2].xy
                                             : uShadowWeights[pair / 2].zw;
            float scaledWeight = nativeMultiply(cameraZ, scaleOffset.x);
            float weight = clamp(scaledWeight + scaleOffset.y, 0.0, 1.0);
            float delta = sampleLight - light;
            float weighted = nativeMultiply(delta, weight);
            light = weighted + light;
        }
    }
    fragColor = vec4(light);
}
)glsl";
}

} // namespace foreverviewer
