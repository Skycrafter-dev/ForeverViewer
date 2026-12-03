
#version 330 core
in vec2 vUv;
uniform sampler2D uTexture;
uniform bool uHasTexture;
uniform bool uFontSupersample;
uniform vec4 uColor;
uniform vec2 uSize;
uniform float uRadius;
out vec4 fragColor;
void main() {
    float coverage = 1.0;
    if (!uHasTexture && uRadius > 0.0) {
        vec2 point = vUv * uSize;
        vec2 halfSize = 0.5 * uSize;
        vec2 distanceToEdge = abs(point - halfSize) -
                (halfSize - vec2(uRadius));
        float signedDistance = length(max(distanceToEdge, vec2(0.0))) +
                min(max(distanceToEdge.x, distanceToEdge.y), 0.0) - uRadius;
        coverage = 1.0 - smoothstep(-1.0, 1.0, signedDistance);
    }
    vec4 texel = vec4(1.0);
    if (uHasTexture) {
        if (uFontSupersample) {
            vec2 uvDx = dFdx(vUv);
            vec2 uvDy = dFdy(vUv);
            vec2 gradientDx = 0.5 * uvDx;
            vec2 gradientDy = 0.5 * uvDy;
            texel = 0.25 * (
                    textureGrad(uTexture, vUv - 0.25 * uvDx - 0.25 * uvDy,
                                gradientDx, gradientDy) +
                    textureGrad(uTexture, vUv - 0.25 * uvDx + 0.25 * uvDy,
                                gradientDx, gradientDy) +
                    textureGrad(uTexture, vUv + 0.25 * uvDx - 0.25 * uvDy,
                                gradientDx, gradientDy) +
                    textureGrad(uTexture, vUv + 0.25 * uvDx + 0.25 * uvDy,
                                gradientDx, gradientDy));
        } else {
            texel = texture(uTexture, vUv);
        }
    }
    fragColor = vec4(texel.rgb * uColor.rgb,
                     texel.a * uColor.a * coverage);
}
