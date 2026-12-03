
#version 330 core
in vec2 vUv;
uniform sampler2D uSceneTexture;
uniform sampler2D uDepthTexture;
uniform vec2 uNearFar;
uniform vec3 uRangeDensity;
uniform vec3 uFogColor;
uniform int uFogMode;
out vec4 fragColor;
float viewDistance(float depth) {
    float z = depth * 2.0 - 1.0;
    return (2.0 * uNearFar.x * uNearFar.y) /
            (uNearFar.y + uNearFar.x - z *
             (uNearFar.y - uNearFar.x));
}
void main() {
    vec4 source = texture(uSceneTexture, vUv);
    float depth = texture(uDepthTexture, vUv).r;
    if (depth >= 0.9999999 || uFogMode == 0) {
        fragColor = source;
        return;
    }
    float distance = viewDistance(depth);
    float factor = 1.0;
    if (uFogMode == 1) {
        factor = exp(-uRangeDensity.z * distance);
    } else if (uFogMode == 2) {
        float exponent = uRangeDensity.z * distance;
        factor = exp(-(exponent * exponent));
    } else {
        factor = (uRangeDensity.y - distance) /
                max(uRangeDensity.y - uRangeDensity.x, 0.0001);
    }
    fragColor = vec4(mix(uFogColor, source.rgb,
                         clamp(factor, 0.0, 1.0)), source.a);
}
