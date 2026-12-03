
#version 330 core
in vec4 vProjector;
in vec3 vWorld;
in float vSurfaceFade;
flat in uint vHasNormals;
uniform sampler2D uTexture;
uniform sampler2D uDistanceRampTexture;
uniform vec3 uBoundsMinimum;
uniform vec3 uBoundsMaximum;
uniform vec3 uLightDirection;
uniform vec4 uDistanceFadePlane;
uniform bool uClipVolume;
uniform bool uSurfaceAttenuation;
out vec4 fragColor;
float shadowDistanceFade(float coordinate) {
    return texture(uDistanceRampTexture,
                   vec2(clamp(coordinate, 0.0, 1.0), 0.5)).r;
}
void main() {
    if (uClipVolume &&
        (any(lessThan(vWorld, uBoundsMinimum)) ||
         any(greaterThan(vWorld, uBoundsMaximum)))) discard;
    if (vProjector.w <= 0.0) discard;
    vec3 coordinate = vProjector.xyz / vProjector.w;
    if (any(greaterThan(abs(coordinate.xy), vec2(1.0))) ||
        (uClipVolume && abs(coordinate.z) > 1.0)) discard;
    vec2 uv = coordinate.xy * 0.5 + 0.5;
    vec4 sampled = texture(uTexture, uv);
    vec3 receiver = sampled.rgb;
    if (uSurfaceAttenuation) {
        receiver = min(receiver + vec3(
                vHasNormals != 0u ? vSurfaceFade : 0.0), vec3(1.0));
    }
    if (uSurfaceAttenuation || uDistanceFadePlane != vec4(0.0)) {
        float fadeCoordinate = dot(uDistanceFadePlane, vec4(vWorld, 1.0));
        receiver = min(receiver + vec3(
                shadowDistanceFade(fadeCoordinate)), vec3(1.0));
    }
    fragColor = vec4(receiver, sampled.a);
}
