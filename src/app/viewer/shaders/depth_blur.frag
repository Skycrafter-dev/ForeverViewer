
#version 330 core
in vec2 vUv;
uniform sampler2D uDepthTexture;
uniform vec2 uNearFar;
uniform vec2 uFocusScale;
layout(location = 0) out vec2 depthBlur;
float viewDistance(float depth) {
    float z = depth * 2.0 - 1.0;
    return (2.0 * uNearFar.x * uNearFar.y) /
            (uNearFar.y + uNearFar.x - z *
             (uNearFar.y - uNearFar.x));
}
void main() {
    float distance = viewDistance(texture(uDepthTexture, vUv).r);
    depthBlur = vec2(
            clamp((distance - uNearFar.x) /
                  (uNearFar.y - uNearFar.x), 0.0, 1.0),
            clamp(abs(uFocusScale.y / max(distance, 0.001) -
                      uFocusScale.y / uFocusScale.x), 0.0, 1.0));
}
