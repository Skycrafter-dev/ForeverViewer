
#version 330 core
in vec2 vUv;
in float vDistanceFade;
uniform sampler2D uAtlasTexture;
uniform float uUnderBlend;
out vec4 fragColor;
void main() {
    fragColor = vec4(0.0, 0.0, 0.0,
                     texture(uAtlasTexture, vUv).a * uUnderBlend *
                     vDistanceFade);
}
