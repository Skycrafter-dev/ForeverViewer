
#version 330 core
in vec2 vUv;
uniform sampler2D uTexture;
uniform int uAlphaCompare;
uniform float uAlphaReference;
void main() {
    if (uAlphaCompare == 6) return;
    // The native depth pass uses DX9's fixed-function, eight-bit alpha test.
    float alpha = roundEven(texture(uTexture, vUv).a * 255.0);
    float reference = roundEven(uAlphaReference * 255.0);
    bool passes =
            (uAlphaCompare == 0 && alpha < reference) ||
            (uAlphaCompare == 1 && alpha == reference) ||
            (uAlphaCompare == 2 && alpha <= reference) ||
            (uAlphaCompare == 3 && alpha > reference) ||
            (uAlphaCompare == 4 && alpha != reference) ||
            (uAlphaCompare == 5 && alpha >= reference);
    if (!passes) discard;
}
