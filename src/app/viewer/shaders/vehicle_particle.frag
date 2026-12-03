
#version 330 core
in vec2 vUv;
in vec4 vColor;
in vec3 vNormal;
in vec3 vPosToEye;
in vec3 vTangent;
flat in float vLightTrail;
in float vFogFactor;
in vec3 vParticlePosition;
uniform sampler2D uTexture;
uniform bool uHasTexture;
uniform bool uD3dIsotropicLod;
uniform bool uFixedFog;
uniform vec3 uFogColor;
uniform int uStageCount;
uniform sampler2D uStageTextures[8];
uniform ivec4 uStageOps[8];
uniform int uStageResult[8];
uniform int uStageHasTexture[8];
uniform int uStageGenerated[8];
uniform int uStageD3dIsotropicLod[8];
uniform float uStageLodBias[8];
uniform vec4 uStageUvRows[16];
uniform vec4 uTextureFactor;
uniform int uAlphaCompare;
uniform float uAlphaReference;
out vec4 fragColor;
vec4 sampleStageTexture(sampler2D image, vec2 uv, bool isotropic, float bias) {
    if (!isotropic) return texture(image, uv);
    vec2 extent = vec2(textureSize(image, 0));
    vec2 dx = abs(dFdx(uv) * extent), dy = abs(dFdy(uv) * extent);
    float lod = log2(max(max(dx.x + dx.y, dy.x + dy.y), 1.0));
    return textureLod(image, uv, lod + bias);
}
vec4 stageSample(int i, vec2 uv) {
    bool isotropic = uStageD3dIsotropicLod[i] != 0;
    float bias = uStageLodBias[i];
    if (i == 0) return sampleStageTexture(uStageTextures[0], uv, isotropic, bias);
    if (i == 1) return sampleStageTexture(uStageTextures[1], uv, isotropic, bias);
    if (i == 2) return sampleStageTexture(uStageTextures[2], uv, isotropic, bias);
    if (i == 3) return sampleStageTexture(uStageTextures[3], uv, isotropic, bias);
    if (i == 4) return sampleStageTexture(uStageTextures[4], uv, isotropic, bias);
    if (i == 5) return sampleStageTexture(uStageTextures[5], uv, isotropic, bias);
    if (i == 6) return sampleStageTexture(uStageTextures[6], uv, isotropic, bias);
    return sampleStageTexture(uStageTextures[7], uv, isotropic, bias);
}
vec4 stageArg(int arg, vec4 tex, vec4 current, vec4 temporary) {
    if (arg == 0) return vColor;
    if (arg == 1) return current;
    if (arg == 2) return tex;
    if (arg == 3) return uTextureFactor;
    if (arg == 4) return vec4(0.0);
    return temporary;
}
vec4 stageOp(int op, vec4 a, vec4 b, vec4 current, vec4 tex) {
    if (op == 2) return a;
    if (op == 3) return b;
    if (op == 4) return a * b;
    if (op == 5) return a * b * 2.0;
    if (op == 6) return a * b * 4.0;
    if (op == 7) return a + b;
    if (op == 8) return a + b - 0.5;
    if (op == 9) return (a + b - 0.5) * 2.0;
    if (op == 10) return a - b;
    if (op == 11) return a + b - a * b;
    if (op == 12) return mix(b, a, vColor.a);
    if (op == 13) return mix(b, a, tex.a);
    if (op == 18) return a + b * a.a;
    if (op == 24) return vec4(dot(a.rgb * 2.0 - 1.0, b.rgb * 2.0 - 1.0));
    return current;
}
void main() {
    vec2 sampleUv = vec2(vUv.x, 1.0 - vUv.y);
    vec2 texelSize = vec2(textureSize(uTexture, 0));
    vec2 dx = abs(dFdx(sampleUv) * texelSize);
    vec2 dy = abs(dFdy(sampleUv) * texelSize);
    float d3dLod = log2(max(max(dx.x + dx.y, dy.x + dy.y), 1.0));
    vec4 sampled = uHasTexture
            ? (uD3dIsotropicLod
                    ? textureLod(uTexture, sampleUv, d3dLod)
                    : texture(uTexture, sampleUv))
            : vec4(1.0);
    fragColor = sampled * vColor;
    if (uStageCount > 0) {
        vec4 current = vColor;
        vec4 temporary = vec4(0.0);
        for (int i = 0; i < uStageCount; ++i) {
            vec4 source = uStageGenerated[i] != 0
                    ? vec4(vParticlePosition, 1.0) : vec4(vUv, 0.0, 1.0);
            vec2 uv = vec2(dot(uStageUvRows[i * 2], source),
                           dot(uStageUvRows[i * 2 + 1], source));
            vec4 tex = uStageHasTexture[i] != 0 ? stageSample(i, uv) : vec4(1.0);
            ivec4 op = uStageOps[i];
            vec4 a = stageArg(op.z, tex, current, temporary);
            vec4 b = stageArg(op.w, tex, current, temporary);
            vec4 value = clamp(vec4(stageOp(op.x, a, b, current, tex).rgb,
                                    stageOp(op.y, a, b, current, tex).a), 0.0, 1.0);
            if (uStageResult[i] == 5) temporary = value;
            else current = value;
        }
        fragColor = current;
    }
    if (vLightTrail > 0.5) {
        vec3 normal = normalize(vNormal);
        vec3 tangent = vTangent;
        vec3 eye = normalize(vPosToEye);
        eye = normalize(eye - dot(tangent, eye) * tangent);
        float facing = dot(normal, eye);
        facing *= facing;
        fragColor *= facing * facing;
    }
    if (uFixedFog) {
        fragColor.rgb = mix(uFogColor, fragColor.rgb, vFogFactor);
    }
    float alpha = roundEven(fragColor.a * 255.0);
    float reference = roundEven(uAlphaReference * 255.0);
    bool pass = uAlphaCompare == 6 ||
            (uAlphaCompare == 0 && alpha < reference) ||
            (uAlphaCompare == 1 && alpha == reference) ||
            (uAlphaCompare == 2 && alpha <= reference) ||
            (uAlphaCompare == 3 && alpha > reference) ||
            (uAlphaCompare == 4 && alpha != reference) ||
            (uAlphaCompare == 5 && alpha >= reference);
    if (!pass) discard;
}
