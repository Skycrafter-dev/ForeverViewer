
#version 330 core
in vec2 vUv;
uniform sampler2D uNormalTexture;
uniform vec4 uColorAttenuation;
uniform vec3 uDirection;
uniform mat3 uWorldToHemi;
uniform float uDiffuseExponent;
uniform float uAlphaExponent;
out vec4 fragColor;
void main() {
    vec3 decoded = texture(uNormalTexture, vUv).rgb * 2.0 - 1.0;
    float encodedLengthSquared = dot(decoded, decoded);
    if (encodedLengthSquared < 0.01) {
        discard;
    }
    decoded *= inversesqrt(encodedLengthSquared);
    vec3 direction = uWorldToHemi * uDirection;
    // TexRender_HemiAddQuad negates only the first component after its
    // world-to-hemisphere transform. Its captured pixel program consumes
    // the resulting interpolated vector without renormalizing it.
    direction.x = -direction.x;
    float cosine = max(dot(decoded, direction), 0.0);
    fragColor = vec4(
            uColorAttenuation.rgb * pow(cosine, uDiffuseExponent),
            uColorAttenuation.a * pow(cosine, uAlphaExponent));
}
