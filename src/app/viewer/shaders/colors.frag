
#version 330 core
in vec2 vUv;
uniform sampler2D uSceneTexture;
uniform sampler2D uBloomTexture;
uniform sampler2D uDepthTexture;
uniform vec2 uNearFar;
uniform vec2 uDepthRange;
uniform vec3 uContrastPower;
uniform vec3 uContrastPowerZFar;
uniform vec4 uLinearRows[3];
uniform vec4 uLinearRowsZFar[3];
out vec4 fragColor;
float viewDistance(float depth) {
    float z = depth * 2.0 - 1.0;
    return (2.0 * uNearFar.x * uNearFar.y) /
            (uNearFar.y + uNearFar.x - z *
             (uNearFar.y - uNearFar.x));
}
vec3 contrast(vec3 inputColor, vec3 power) {
    bvec3 above = greaterThan(inputColor, vec3(0.5));
    vec3 toRaise = clamp(2.0 * mix(inputColor, 1.0 - inputColor, above),
                         0.0, 1.0);
    vec3 outputColor = 0.5 * pow(toRaise, power);
    return mix(outputColor, 1.0 - outputColor, above);
}
vec3 linearTransform(vec4 color, vec4 rows[3]) {
    return vec3(dot(color, rows[0]),
                dot(color, rows[1]),
                dot(color, rows[2]));
}
void main() {
    vec4 copy = texture(uSceneTexture, vUv);
    // The final pass samples the quarter target 1.5 full texels right and
    // down (its half-texel offset from the D3D pixel centre).
    vec3 bloom = texture(uBloomTexture,
            vUv + vec2(1.5, -1.5) / vec2(textureSize(uSceneTexture, 0))).rgb;
    // CSceneFxBloom::Final uses the average of the unmodified copy.
    float copyLuminance = dot(copy.rgb, vec3(1.0 / 3.0));
    float bloomIntensity = clamp(
            1.0 - pow(max(copyLuminance, 0.0), 0.5), 0.0, 1.0);
    vec4 colorIn = vec4(copy.rgb + bloom * bloomIntensity, 1.0);

    float distance = viewDistance(texture(uDepthTexture, vUv).r);
    float depthBlend = clamp((distance - uDepthRange.x) /
                             (uDepthRange.y - uDepthRange.x), 0.0, 1.0);
    // ColorsPC3 uses subtract/multiply/add, preserving identical endpoints.
    vec3 power = uContrastPower +
            depthBlend * (uContrastPowerZFar - uContrastPower);
    vec4 contrasted = vec4(contrast(colorIn.rgb, power), 1.0);
    vec3 nearColor = linearTransform(contrasted, uLinearRows);
    vec3 farColor = linearTransform(contrasted, uLinearRowsZFar);
    fragColor = vec4(nearColor + depthBlend * (farColor - nearColor), -0.0);
}
