
#version 330 core
#extension GL_ARB_gpu_shader5 : enable
invariant gl_Position;
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec2 aUv;
layout(location = 2) in vec4 aColor;
layout(location = 3) in vec3 aNormal;
layout(location = 4) in vec3 aTangent;
layout(location = 5) in float aLightTrail;
uniform mat4 uViewProjection;
uniform vec3 uEyePosition;
uniform vec2 uInverseViewport;
uniform bool uNativeRaster;
uniform vec3 uCameraBack;
uniform bool uFixedFog;
uniform float uFixedFogEnd;
// A water capture's clip plane (world space).
uniform bool uClipEnabled;
uniform vec4 uClipPlane;
out vec2 vUv;
out vec4 vColor;
out vec3 vNormal;
out vec3 vPosToEye;
out vec3 vTangent;
flat out float vLightTrail;
out float vFogFactor;
out vec3 vParticlePosition;
void main() {
    vec4 position = vec4(aPosition, 1.0);
    if (uNativeRaster) {
        // A local first: NVIDIA drops dynamically indexed gl_Position writes.
        mat4 rows = transpose(uViewProjection);
        vec4 nativePosition;
        for (int component = 0; component < 4; ++component) {
            vec4 a = mix(position, vec4(0.0), equal(rows[component], vec4(0.0)));
            vec4 b = mix(rows[component], vec4(0.0), equal(position, vec4(0.0)));
#ifdef GL_ARB_gpu_shader5
            precise float coordinate = ((a.x * b.x + a.y * b.y) + a.z * b.z) + a.w * b.w;
#else
            float coordinate = ((a.x * b.x + a.y * b.y) + a.z * b.z) + a.w * b.w;
#endif
            nativePosition[component] = coordinate;
        }
        gl_Position = nativePosition;
    } else gl_Position = uViewProjection * position;
    if (!uNativeRaster) gl_Position.xy += gl_Position.w *
            vec2(uInverseViewport.x, -uInverseViewport.y) *
            (63.0 / 64.0);
    vUv = aUv;
    vParticlePosition = aPosition;
    vColor = aColor;
    vNormal = aNormal;
    vPosToEye = uEyePosition - aPosition;
    vFogFactor = uFixedFog ? clamp(
            (uFixedFogEnd - dot(vPosToEye, uCameraBack)) /
                    uFixedFogEnd,
            0.0, 1.0) : 1.0;
    vTangent = aTangent;
    vLightTrail = aLightTrail;
    gl_ClipDistance[0] = uClipEnabled ? dot(position, uClipPlane) : 1.0;
}
