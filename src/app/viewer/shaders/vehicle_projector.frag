
#version 330 core
in vec3 vProjectorLocal;
uniform vec4 uFrustumCenterHalf;
uniform vec2 uFrustumDepthCenterHalf;
uniform vec2 uProjectorDepthScaleOffset;
uniform vec4 uProjectorUvScaleOffset;
uniform sampler2D uTexture;
out vec4 fragColor;
float projectorDistanceFade(float coordinate) {
    // The native second stage samples a generated 512x1 A8R8G8B8 ramp with
    // linear filtering. Its texels truncate 255*(1-cos(pi/2*i/511)).
    float texel = clamp(coordinate, 0.0, 1.0) * 512.0 - 0.5;
    float texelFloor = floor(texel);
    float lower = clamp(texelFloor, 0.0, 511.0);
    float upper = clamp(texelFloor + 1.0, 0.0, 511.0);
    // Texel zero is the native strip's white guard. Texels 1..510 follow
    // the cosine ramp and texel 511 is its mathematically white endpoint.
    float lowerValue = lower == 0.0 || lower == 511.0 ? 1.0 :
            floor(255.0 * (1.0 - cos(
                    1.5707963267948966 * lower / 511.0))) / 255.0;
    float upperValue = upper == 0.0 || upper == 511.0 ? 1.0 :
            floor(255.0 * (1.0 - cos(
                    1.5707963267948966 * upper / 511.0))) / 255.0;
    return mix(lowerValue, upperValue, fract(texel));
}
void main() {
    vec3 delta = vProjectorLocal - vec3(
            uFrustumCenterHalf.xy, uFrustumDepthCenterHalf.x);
    if (abs(delta.x) > uFrustumCenterHalf.z ||
        abs(delta.y) > uFrustumCenterHalf.w ||
        abs(delta.z) > uFrustumDepthCenterHalf.y) {
        discard;
    }
    // The archived frustum projection and captured one-pixel inset are
    // composed on the CPU into the native cF4/cF5 texture rows.
    vec2 uv = vProjectorLocal.xy * uProjectorUvScaleOffset.xy +
            uProjectorUvScaleOffset.zw;
    float depthUv = vProjectorLocal.z * uProjectorDepthScaleOffset.x +
            uProjectorDepthScaleOffset.y;
    float distanceFade = projectorDistanceFade(depthUv);
    // DDS block rows are uploaded in their Direct3D order, so the OpenGL
    // lookup mirrors the projector's V coordinate at sampling time.
    fragColor = vec4(min(
            texture(uTexture, vec2(uv.x, 1.0 - uv.y)).rgb +
                    vec3(distanceFade),
            vec3(1.0)),
            1.0);
}
