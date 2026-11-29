#pragma once

#include "native_deferred_normal_export.h"

#include <string>

namespace foreverviewer {

// Generated from the audited native depth/normal SPIR-V instruction graphs.
// Preserve position invariance, arithmetic temporaries and helper participation;
// do not replace invariance with blanket precise arithmetic on the varyings.
// Callers supply GL_ZERO_TO_ONE clip depth, native constants/samplers and
// complete collected geometry. This does not enable the deferred renderer.

enum class NativeDeferredPrepassCameraArithmetic { ShaderDefined, FusedYXZ };

// FusedYXZ is the recovered camera-coordinate schedule of the qualified
// native graphics pipeline. It is explicit, not selected by image error or
// silently imposed on other compiler contracts. Clip-position math is separate.
inline std::string NativeDeferredPrepassVertexShaderForDevice(
        bool faceNormals, bool outputAlpha, NativeDeferredPrepassCameraArithmetic arithmetic) {
    std::string prefix = R"glsl(#version 330 core
#extension GL_ARB_gpu_shader5 : require
)glsl";
    if (arithmetic == NativeDeferredPrepassCameraArithmetic::FusedYXZ) prefix += R"glsl(
#define FV_NATIVE_CAMERA_FMA
float nativeCameraCoordinate(vec4 position, vec4 row) {
    vec4 a = mix(position, vec4(0.0), equal(row, vec4(0.0)));
    vec4 b = mix(row, vec4(0.0), equal(position, vec4(0.0)));
    precise float offset = a.w * b.w;
    precise float y = fma(a.y, b.y, offset);
    precise float x = fma(a.x, b.x, y);
    precise float z = fma(a.z, b.z, x);
    return z;
}
)glsl";
    if (faceNormals && outputAlpha) return prefix + R"glsl(
invariant gl_Position;
layout(location=0) in vec4 position;
layout(location=1) in vec4 texcoord;
uniform vec4 nativeVertex[8];
uniform bool upperLeftOrigin;
out vec4 nativeClip;
out float cameraDepth;
out vec3 positionInCamera;
out vec2 alphaCoord;
void main() {
    float ssa_59 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_62 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_63 = (ssa_59 + ssa_62);
    float ssa_66 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_67 = (ssa_63 + ssa_66);
    float ssa_70 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_71 = (ssa_67 + ssa_70);
    vec4 o0_1 = vec4(ssa_71, (vec4(0.0, 0.0, 0.0, 0.0)).y, (vec4(0.0, 0.0, 0.0, 0.0)).z, (vec4(0.0, 0.0, 0.0, 0.0)).w);
    float ssa_86 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_89 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_90 = (ssa_86 + ssa_89);
    float ssa_93 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_94 = (ssa_90 + ssa_93);
    float ssa_97 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_98 = (ssa_94 + ssa_97);
    vec4 o0_2 = vec4((o0_1).x, ssa_98, (o0_1).z, (o0_1).w);
    float ssa_113 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_116 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_117 = (ssa_113 + ssa_116);
    float ssa_120 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_121 = (ssa_117 + ssa_120);
    float ssa_124 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_125 = (ssa_121 + ssa_124);
    vec4 o0_3 = vec4((o0_2).x, (o0_2).y, ssa_125, (o0_2).w);
    float ssa_140 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_143 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_144 = (ssa_140 + ssa_143);
    float ssa_147 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_148 = (ssa_144 + ssa_147);
    float ssa_151 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_152 = (ssa_148 + ssa_151);
    vec4 o0_4 = vec4((o0_3).x, (o0_3).y, (o0_3).z, ssa_152);
    float ssa_167 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_170 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_171 = (ssa_167 + ssa_170);
    float ssa_174 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_175 = (ssa_171 + ssa_174);
    float ssa_178 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_179 = (ssa_175 + ssa_178);
    vec4 o1_1 = vec4(ssa_179, (vec4(0.0, 0.0, 0.0, 0.0)).y, (vec4(0.0, 0.0, 0.0, 0.0)).z, (vec4(0.0, 0.0, 0.0, 0.0)).w);
    float ssa_194 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[5], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[5], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_197 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[5], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[5], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_198 = (ssa_194 + ssa_197);
    float ssa_201 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[5], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[5], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_202 = (ssa_198 + ssa_201);
    float ssa_205 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[5], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[5], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_206 = (ssa_202 + ssa_205);
    vec4 o1_2 = vec4((o1_1).x, ssa_206, (o1_1).z, (o1_1).w);
    float ssa_221 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[6], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[6], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_224 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[6], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[6], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_225 = (ssa_221 + ssa_224);
    float ssa_228 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[6], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[6], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_229 = (ssa_225 + ssa_228);
    float ssa_232 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[6], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[6], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_233 = (ssa_229 + ssa_232);
    vec4 o1_3 = vec4((o1_2).x, (o1_2).y, ssa_233, (o1_2).w);
    vec4 o2_1 = vec4(((texcoord).xy).x, ((texcoord).xy).y, (vec4(0.0, 0.0, 0.0, 0.0)).z, (vec4(0.0, 0.0, 0.0, 0.0)).w);
    gl_Position = o0_4;
#ifdef FV_NATIVE_CAMERA_FMA
    positionInCamera = vec3(nativeCameraCoordinate(position, nativeVertex[4]),
            nativeCameraCoordinate(position, nativeVertex[5]), nativeCameraCoordinate(position, nativeVertex[6]));
#else
    positionInCamera = o1_3.xyz;
#endif
    alphaCoord = o2_1.xy;
    nativeClip = gl_Position;
    if (!upperLeftOrigin) gl_Position.y = -gl_Position.y;
    cameraDepth = positionInCamera.x;
}
)glsl";
    if (faceNormals && !outputAlpha) return prefix + R"glsl(
invariant gl_Position;
layout(location=0) in vec4 position;
layout(location=1) in vec4 texcoord;
uniform vec4 nativeVertex[8];
uniform bool upperLeftOrigin;
out vec4 nativeClip;
out float cameraDepth;
out vec3 positionInCamera;
out vec2 alphaCoord;
void main() {
    float ssa_59 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_62 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_63 = (ssa_59 + ssa_62);
    float ssa_66 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_67 = (ssa_63 + ssa_66);
    float ssa_70 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_71 = (ssa_67 + ssa_70);
    vec4 o0_1 = vec4(ssa_71, (vec4(0.0, 0.0, 0.0, 0.0)).y, (vec4(0.0, 0.0, 0.0, 0.0)).z, (vec4(0.0, 0.0, 0.0, 0.0)).w);
    float ssa_86 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_89 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_90 = (ssa_86 + ssa_89);
    float ssa_93 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_94 = (ssa_90 + ssa_93);
    float ssa_97 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_98 = (ssa_94 + ssa_97);
    vec4 o0_2 = vec4((o0_1).x, ssa_98, (o0_1).z, (o0_1).w);
    float ssa_113 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_116 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_117 = (ssa_113 + ssa_116);
    float ssa_120 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_121 = (ssa_117 + ssa_120);
    float ssa_124 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_125 = (ssa_121 + ssa_124);
    vec4 o0_3 = vec4((o0_2).x, (o0_2).y, ssa_125, (o0_2).w);
    float ssa_140 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_143 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_144 = (ssa_140 + ssa_143);
    float ssa_147 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_148 = (ssa_144 + ssa_147);
    float ssa_151 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_152 = (ssa_148 + ssa_151);
    vec4 o0_4 = vec4((o0_3).x, (o0_3).y, (o0_3).z, ssa_152);
    float ssa_167 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_170 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_171 = (ssa_167 + ssa_170);
    float ssa_174 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_175 = (ssa_171 + ssa_174);
    float ssa_178 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_179 = (ssa_175 + ssa_178);
    vec4 o1_1 = vec4(ssa_179, (vec4(0.0, 0.0, 0.0, 0.0)).y, (vec4(0.0, 0.0, 0.0, 0.0)).z, (vec4(0.0, 0.0, 0.0, 0.0)).w);
    float ssa_194 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[5], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[5], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_197 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[5], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[5], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_198 = (ssa_194 + ssa_197);
    float ssa_201 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[5], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[5], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_202 = (ssa_198 + ssa_201);
    float ssa_205 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[5], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[5], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_206 = (ssa_202 + ssa_205);
    vec4 o1_2 = vec4((o1_1).x, ssa_206, (o1_1).z, (o1_1).w);
    float ssa_221 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[6], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[6], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_224 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[6], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[6], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_225 = (ssa_221 + ssa_224);
    float ssa_228 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[6], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[6], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_229 = (ssa_225 + ssa_228);
    float ssa_232 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[6], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[6], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_233 = (ssa_229 + ssa_232);
    vec4 o1_3 = vec4((o1_2).x, (o1_2).y, ssa_233, (o1_2).w);
    gl_Position = o0_4;
#ifdef FV_NATIVE_CAMERA_FMA
    positionInCamera = vec3(nativeCameraCoordinate(position, nativeVertex[4]),
            nativeCameraCoordinate(position, nativeVertex[5]), nativeCameraCoordinate(position, nativeVertex[6]));
#else
    positionInCamera = o1_3.xyz;
#endif
    nativeClip = gl_Position;
    if (!upperLeftOrigin) gl_Position.y = -gl_Position.y;
    cameraDepth = positionInCamera.x;
    alphaCoord = vec2(0.0);
}
)glsl";
    if (!faceNormals && outputAlpha) return prefix + R"glsl(
invariant gl_Position;
layout(location=0) in vec4 position;
layout(location=1) in vec4 texcoord;
uniform vec4 nativeVertex[8];
uniform bool upperLeftOrigin;
out vec4 nativeClip;
out float cameraDepth;
out vec3 positionInCamera;
out vec2 alphaCoord;
void main() {
    float ssa_60 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_63 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_64 = (ssa_60 + ssa_63);
    float ssa_67 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_68 = (ssa_64 + ssa_67);
    float ssa_71 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_72 = (ssa_68 + ssa_71);
    vec4 oPos_1 = vec4(ssa_72, (vec4(0.0, 0.0, 0.0, 0.0)).y, (vec4(0.0, 0.0, 0.0, 0.0)).z, (vec4(0.0, 0.0, 0.0, 0.0)).w);
    float ssa_86 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_89 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_90 = (ssa_86 + ssa_89);
    float ssa_93 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_94 = (ssa_90 + ssa_93);
    float ssa_97 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_98 = (ssa_94 + ssa_97);
    vec4 oPos_2 = vec4((oPos_1).x, ssa_98, (oPos_1).z, (oPos_1).w);
    float ssa_112 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_115 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_116 = (ssa_112 + ssa_115);
    float ssa_119 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_120 = (ssa_116 + ssa_119);
    float ssa_123 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_124 = (ssa_120 + ssa_123);
    vec4 oPos_3 = vec4((oPos_2).x, (oPos_2).y, ssa_124, (oPos_2).w);
    float ssa_138 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_141 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_142 = (ssa_138 + ssa_141);
    float ssa_145 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_146 = (ssa_142 + ssa_145);
    float ssa_149 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_150 = (ssa_146 + ssa_149);
    vec4 oPos_4 = vec4((oPos_3).x, (oPos_3).y, (oPos_3).z, ssa_150);
    vec4 o2_1 = vec4(0.0, 0.0, 0.0, 0.0);
    float ssa_165 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_168 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_169 = (ssa_165 + ssa_168);
    float ssa_172 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_173 = (ssa_169 + ssa_172);
    float ssa_176 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_177 = (ssa_173 + ssa_176);
    vec4 o2_2 = vec4(ssa_177, (o2_1).y, (o2_1).z, (o2_1).w);
    vec4 o3_1 = vec4(0.0, 0.0, 0.0, 0.0);
    vec4 o3_2 = vec4(((texcoord).xy).x, ((texcoord).xy).y, (o3_1).z, (o3_1).w);
    gl_Position = oPos_4;
#ifdef FV_NATIVE_CAMERA_FMA
    cameraDepth = nativeCameraCoordinate(position, nativeVertex[4]);
#else
    cameraDepth = o2_2.x;
#endif
    alphaCoord = o3_2.xy;
    nativeClip = gl_Position;
    if (!upperLeftOrigin) gl_Position.y = -gl_Position.y;
    positionInCamera = vec3(cameraDepth, 0.0, 0.0);
}
)glsl";
    return prefix + R"glsl(
invariant gl_Position;
layout(location=0) in vec4 position;
layout(location=1) in vec4 texcoord;
uniform vec4 nativeVertex[8];
uniform bool upperLeftOrigin;
out vec4 nativeClip;
out float cameraDepth;
out vec3 positionInCamera;
out vec2 alphaCoord;
void main() {
    float ssa_60 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_63 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_64 = (ssa_60 + ssa_63);
    float ssa_67 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_68 = (ssa_64 + ssa_67);
    float ssa_71 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[0], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_72 = (ssa_68 + ssa_71);
    vec4 oPos_1 = vec4(ssa_72, (vec4(0.0, 0.0, 0.0, 0.0)).y, (vec4(0.0, 0.0, 0.0, 0.0)).z, (vec4(0.0, 0.0, 0.0, 0.0)).w);
    float ssa_86 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_89 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_90 = (ssa_86 + ssa_89);
    float ssa_93 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_94 = (ssa_90 + ssa_93);
    float ssa_97 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[1], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_98 = (ssa_94 + ssa_97);
    vec4 oPos_2 = vec4((oPos_1).x, ssa_98, (oPos_1).z, (oPos_1).w);
    float ssa_112 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_115 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_116 = (ssa_112 + ssa_115);
    float ssa_119 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_120 = (ssa_116 + ssa_119);
    float ssa_123 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[2], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_124 = (ssa_120 + ssa_123);
    vec4 oPos_3 = vec4((oPos_2).x, (oPos_2).y, ssa_124, (oPos_2).w);
    float ssa_138 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_141 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_142 = (ssa_138 + ssa_141);
    float ssa_145 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_146 = (ssa_142 + ssa_145);
    float ssa_149 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[3], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_150 = (ssa_146 + ssa_149);
    vec4 oPos_4 = vec4((oPos_3).x, (oPos_3).y, (oPos_3).z, ssa_150);
    vec4 o2_1 = vec4(0.0, 0.0, 0.0, 0.0);
    float ssa_165 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0)))).x * (mix(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).x);
    float ssa_168 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0)))).y * (mix(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).y);
    float ssa_169 = (ssa_165 + ssa_168);
    float ssa_172 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0)))).z * (mix(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).z);
    float ssa_173 = (ssa_169 + ssa_172);
    float ssa_176 = ((mix(position, vec4(0.0, 0.0, 0.0, 0.0), equal(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0)))).w * (mix(nativeVertex[4], vec4(0.0, 0.0, 0.0, 0.0), equal(position, vec4(0.0, 0.0, 0.0, 0.0)))).w);
    float ssa_177 = (ssa_173 + ssa_176);
    vec4 o2_2 = vec4(ssa_177, (o2_1).y, (o2_1).z, (o2_1).w);
    gl_Position = oPos_4;
#ifdef FV_NATIVE_CAMERA_FMA
    cameraDepth = nativeCameraCoordinate(position, nativeVertex[4]);
#else
    cameraDepth = o2_2.x;
#endif
    nativeClip = gl_Position;
    if (!upperLeftOrigin) gl_Position.y = -gl_Position.y;
    positionInCamera = vec3(cameraDepth, 0.0, 0.0);
    alphaCoord = vec2(0.0);
}
)glsl";
}

inline std::string NativeDeferredPrepassVertexShader(bool faceNormals, bool outputAlpha) {
    return NativeDeferredPrepassVertexShaderForDevice(faceNormals, outputAlpha,
            NativeDeferredPrepassCameraArithmetic::ShaderDefined);
}

inline std::string NativeDeferredPrepassFragmentShaderForDevice(
        bool faceNormals, bool outputAlpha, NativeDeferredPrepassNormalExport normalExport) {
    std::string prefix = "#version 330 core\n";
    prefix += "#extension GL_ARB_gpu_shader5 : require\n";
    if (faceNormals && normalExport == NativeDeferredPrepassNormalExport::FusedRgBiasRtzHalf)
        prefix += NativeDeferredNormalExportShader();
    if (faceNormals && outputAlpha) return prefix + R"glsl(
uniform vec4 nativePixel[4];
uniform sampler2D alphaMap;
in float cameraDepth;
in vec3 positionInCamera;
in vec2 alphaCoord;
out vec4 fragColor;
void main() {
    vec4 ssa_101 = texture(alphaMap, (vec4(alphaCoord, 0.0, 0.0)).xy);
    vec4 r0_1 = ssa_101;
    vec3 ssa_165 = dFdx((vec4(positionInCamera, 0.0)).zxy);
    vec4 r1_1 = vec4((ssa_165).x, (ssa_165).y, (ssa_165).z, (vec4(0.0, 0.0, 0.0, 0.0)).w);
    vec3 ssa_172 = dFdy((vec4(positionInCamera, 0.0)).yzx);
    vec4 r2_1 = vec4((ssa_172).x, (ssa_172).y, (ssa_172).z, (vec4(0.0, 0.0, 0.0, 0.0)).w);
    vec3 ssa_186 = (mix((r1_1).xyz, vec3(0.0, 0.0, 0.0), equal((r2_1).xyz, vec3(0.0, 0.0, 0.0))) * mix((r2_1).xyz, vec3(0.0, 0.0, 0.0), equal((r1_1).xyz, vec3(0.0, 0.0, 0.0))));
    vec4 r3_1 = vec4((ssa_186).x, (ssa_186).y, (ssa_186).z, (vec4(0.0, 0.0, 0.0, 0.0)).w);
    vec4 ssa_193 = (-(nativePixel[0]).xxxx);
    vec4 ssa_196 = ((r0_1).wwww + ssa_193);
    vec4 r0_2 = ssa_196;
    vec3 ssa_199 = (-(r3_1).xyz);
    vec3 ssa_208 = (mix((r1_1).zxy, vec3(0.0, 0.0, 0.0), equal((r2_1).yzx, vec3(0.0, 0.0, 0.0))) * mix((r2_1).yzx, vec3(0.0, 0.0, 0.0), equal((r1_1).zxy, vec3(0.0, 0.0, 0.0))));
    vec3 ssa_209 = (ssa_208 + ssa_199);
    vec4 r1_2 = vec4((ssa_209).x, (ssa_209).y, (ssa_209).z, (r1_1).w);
    bool rejectAlpha = any(lessThan(r0_2, vec4(0.0)));
    float ssa_221 = (((r1_2).xyz).x * ((r1_2).xyz).x);
    float ssa_224 = (((r1_2).xyz).y * ((r1_2).xyz).y);
    float ssa_225 = (ssa_221 + ssa_224);
    float ssa_228 = (((r1_2).xyz).z * ((r1_2).xyz).z);
    float ssa_229 = (ssa_225 + ssa_228);
    float ssa_230 = inversesqrt(ssa_229);
    vec3 ssa_238 = (mix((r1_2).xyz, vec3(0.0, 0.0, 0.0), equal(vec3(ssa_230, ssa_230, ssa_230), vec3(0.0, 0.0, 0.0))) * mix(vec3(ssa_230, ssa_230, ssa_230), vec3(0.0, 0.0, 0.0), equal((r1_2).xyz, vec3(0.0, 0.0, 0.0))));
    vec4 r0_3 = vec4((ssa_238).x, (ssa_238).y, (ssa_238).z, (r0_2).w);
    vec3 ssa_251 = (mix((r0_3).xyz, vec3(0.0, 0.0, 0.0), equal(vec3(-0.5, -0.5, -0.5), vec3(0.0, 0.0, 0.0))) * mix(vec3(-0.5, -0.5, -0.5), vec3(0.0, 0.0, 0.0), equal((r0_3).xyz, vec3(0.0, 0.0, 0.0))));
    vec3 ssa_252 = (ssa_251 + vec3(0.5, 0.5, 0.5));
    vec3 ssa_254 = clamp(ssa_252, vec3(0.0, 0.0, 0.0), vec3(1.0, 1.0, 1.0));
    vec4 oC0_1 = vec4((ssa_254).x, (ssa_254).y, (ssa_254).z, (vec4(0.0, 0.0, 0.0, 0.0)).w);
    vec4 oC0_2 = vec4((oC0_1).x, (oC0_1).y, (oC0_1).z, 1.0);
    // Native demotion only suppresses output after the quad operations above.
    if (rejectAlpha) discard;
#ifdef FV_NATIVE_NORMAL_RTZ_EXPORT
    fragColor = vec4(nativeNormalBiasRtz(ssa_251.x), nativeNormalBiasRtz(ssa_251.y), nativeNormalBlueBias(ssa_251.z), oC0_2.w);
#else
    fragColor = oC0_2;
#endif
}
)glsl";
    if (faceNormals && !outputAlpha) return prefix + R"glsl(
uniform vec4 nativePixel[4];
uniform sampler2D alphaMap;
in float cameraDepth;
in vec3 positionInCamera;
in vec2 alphaCoord;
out vec4 fragColor;
void main() {
    vec3 ssa_46 = dFdx((vec4(positionInCamera, 0.0)).zxy);
    vec4 r0_1 = vec4((ssa_46).x, (ssa_46).y, (ssa_46).z, (vec4(0.0, 0.0, 0.0, 0.0)).w);
    vec3 ssa_53 = dFdy((vec4(positionInCamera, 0.0)).yzx);
    vec4 r1_1 = vec4((ssa_53).x, (ssa_53).y, (ssa_53).z, (vec4(0.0, 0.0, 0.0, 0.0)).w);
    vec3 ssa_68 = (mix((r0_1).xyz, vec3(0.0, 0.0, 0.0), equal((r1_1).xyz, vec3(0.0, 0.0, 0.0))) * mix((r1_1).xyz, vec3(0.0, 0.0, 0.0), equal((r0_1).xyz, vec3(0.0, 0.0, 0.0))));
    vec4 r2_1 = vec4((ssa_68).x, (ssa_68).y, (ssa_68).z, (vec4(0.0, 0.0, 0.0, 0.0)).w);
    vec3 ssa_73 = (-(r2_1).xyz);
    vec3 ssa_82 = (mix((r0_1).zxy, vec3(0.0, 0.0, 0.0), equal((r1_1).yzx, vec3(0.0, 0.0, 0.0))) * mix((r1_1).yzx, vec3(0.0, 0.0, 0.0), equal((r0_1).zxy, vec3(0.0, 0.0, 0.0))));
    vec3 ssa_83 = (ssa_82 + ssa_73);
    vec4 r1_2 = vec4((ssa_83).x, (ssa_83).y, (ssa_83).z, (r1_1).w);
    float ssa_90 = (((r1_2).xyz).x * ((r1_2).xyz).x);
    float ssa_93 = (((r1_2).xyz).y * ((r1_2).xyz).y);
    float ssa_94 = (ssa_90 + ssa_93);
    float ssa_97 = (((r1_2).xyz).z * ((r1_2).xyz).z);
    float ssa_98 = (ssa_94 + ssa_97);
    float ssa_99 = inversesqrt(ssa_98);
    vec3 ssa_107 = (mix((r1_2).xyz, vec3(0.0, 0.0, 0.0), equal(vec3(ssa_99, ssa_99, ssa_99), vec3(0.0, 0.0, 0.0))) * mix(vec3(ssa_99, ssa_99, ssa_99), vec3(0.0, 0.0, 0.0), equal((r1_2).xyz, vec3(0.0, 0.0, 0.0))));
    vec4 r0_2 = vec4((ssa_107).x, (ssa_107).y, (ssa_107).z, (r0_1).w);
    vec3 ssa_120 = (mix((r0_2).xyz, vec3(0.0, 0.0, 0.0), equal(vec3(-0.5, -0.5, -0.5), vec3(0.0, 0.0, 0.0))) * mix(vec3(-0.5, -0.5, -0.5), vec3(0.0, 0.0, 0.0), equal((r0_2).xyz, vec3(0.0, 0.0, 0.0))));
    vec3 ssa_121 = (ssa_120 + vec3(0.5, 0.5, 0.5));
    vec3 ssa_123 = clamp(ssa_121, vec3(0.0, 0.0, 0.0), vec3(1.0, 1.0, 1.0));
    vec4 oC0_1 = vec4((ssa_123).x, (ssa_123).y, (ssa_123).z, (vec4(0.0, 0.0, 0.0, 0.0)).w);
    vec4 oC0_2 = vec4((oC0_1).x, (oC0_1).y, (oC0_1).z, 1.0);
#ifdef FV_NATIVE_NORMAL_RTZ_EXPORT
    fragColor = vec4(nativeNormalBiasRtz(ssa_120.x), nativeNormalBiasRtz(ssa_120.y), nativeNormalBlueBias(ssa_120.z), oC0_2.w);
#else
    fragColor = oC0_2;
#endif
}
)glsl";
    if (!faceNormals && outputAlpha) return prefix + R"glsl(
uniform vec4 nativePixel[4];
uniform sampler2D alphaMap;
in float cameraDepth;
in vec3 positionInCamera;
in vec2 alphaCoord;
out vec4 fragColor;
void main() {
    vec4 ssa_98 = texture(alphaMap, (vec4(alphaCoord, 0.0, 0.0)).xy);
    vec4 r0_1 = ssa_98;
    vec4 ssa_163 = (-(nativePixel[1]).xxxx);
    vec4 ssa_166 = ((r0_1).wwww + ssa_163);
    vec4 r0_2 = ssa_166;
    bool rejectAlpha = any(lessThan(r0_2, vec4(0.0)));
    vec4 ssa_185 = (mix((vec4(cameraDepth, 0.0, 0.0, 0.0)).xxxx, vec4(0.0, 0.0, 0.0, 0.0), equal((nativePixel[0]).xxxx, vec4(0.0, 0.0, 0.0, 0.0))) * mix((nativePixel[0]).xxxx, vec4(0.0, 0.0, 0.0, 0.0), equal((vec4(cameraDepth, 0.0, 0.0, 0.0)).xxxx, vec4(0.0, 0.0, 0.0, 0.0))));
    vec4 ssa_186 = (ssa_185 + (nativePixel[0]).yyyy);
    vec4 r0_3 = ssa_186;
    vec4 oC0_1 = r0_3;
    if (rejectAlpha) discard;
    fragColor = oC0_1;
}
)glsl";
    return prefix + R"glsl(
uniform vec4 nativePixel[4];
uniform sampler2D alphaMap;
in float cameraDepth;
in vec3 positionInCamera;
in vec2 alphaCoord;
out vec4 fragColor;
void main() {
    vec4 ssa_57 = (mix((vec4(cameraDepth, 0.0, 0.0, 0.0)).xxxx, vec4(0.0, 0.0, 0.0, 0.0), equal((nativePixel[0]).xxxx, vec4(0.0, 0.0, 0.0, 0.0))) * mix((nativePixel[0]).xxxx, vec4(0.0, 0.0, 0.0, 0.0), equal((vec4(cameraDepth, 0.0, 0.0, 0.0)).xxxx, vec4(0.0, 0.0, 0.0, 0.0))));
    vec4 ssa_58 = (ssa_57 + (nativePixel[0]).yyyy);
    vec4 r0_1 = ssa_58;
    vec4 oC0_1 = r0_1;
    fragColor = oC0_1;
}
)glsl";
}

inline std::string NativeDeferredPrepassFragmentShader(bool faceNormals, bool outputAlpha) {
    return NativeDeferredPrepassFragmentShaderForDevice(faceNormals, outputAlpha,
            NativeDeferredPrepassNormalExport::ShaderDefined);
}

} // namespace foreverviewer
