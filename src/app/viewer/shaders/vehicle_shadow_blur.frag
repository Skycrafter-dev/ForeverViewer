
#version 330 core
in vec2 vUv;
uniform sampler2D uTexture;
uniform vec2 uDirection;
out vec4 fragColor;
void main() {
    // ShadowApply's captured vertex constants place its three samples at
    // -1.37288487, +0.45678639, and zero texels from the pixel center. These
    // are the pre-folded bilinear coordinates consumed in bytecode order.
    vec4 color = texture(
            uTexture, vUv - uDirection * 1.37288487) * 0.364196599;
    color += texture(
            uTexture, vUv + uDirection * 0.45678639) * 0.5;
    color += texture(uTexture, vUv) * 0.135803401;
    fragColor = color;
}
