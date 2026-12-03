
#version 330 core
in vec2 vUv;
uniform sampler2D uSourceTexture;
uniform vec2 uTexelSize;
uniform bool uExtract;
uniform bool uHorizontal;
out vec4 fragColor;
vec3 highPass(vec3 color) {
    // Bloom.SceneFx.Gbx archives HighThreshold=0.33. FxRender uploads
    // 1 / (abs(HighThreshold) + 0.001) as HighExponent.
    float luminance = dot(color, vec3(1.0 / 3.0));
    return color * pow(clamp(luminance + 0.001, 0.0, 1.0),
                       1.0 / 0.331);
}
// The native chain (Bloom.SceneFx PC3), recovered from its live passes:
// HighPass writes every full-resolution pixel; HighDownGlow averages four
// bilinear taps one texel around each quarter pixel's D3D centre, i.e. the
// 4x4 block starting two texels before 4k; the two BlurHV passes take four
// bilinear taps whose offsets (in quarter texels -1.905, 0.019, 1.942 and
// 0.5) give the kernel below horizontally, and vertically its mirror
// shifted back one row. Offsets below are in our bottom-up rows, which
// reverse the native top-down ones.
const float BlurKernel[6] = float[6](0.0939592, 0.1380938, 0.1739883,
                                     0.2818764, 0.1739881, 0.1380940);
void main() {
    ivec2 sourceSize = textureSize(uSourceTexture, 0);
    if (uExtract) {
        ivec2 target = ivec2(floor(vUv * vec2(sourceSize / 4)));
        vec3 color = vec3(0.0);
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                ivec2 texel = clamp(target * 4 + ivec2(x - 2, y + 2),
                                    ivec2(0), sourceSize - 1);
                color += highPass(texelFetch(uSourceTexture, texel, 0).rgb);
            }
        }
        fragColor = vec4(color * (1.0 / 16.0), 1.0);
        return;
    }
    ivec2 target = ivec2(floor(vUv * vec2(sourceSize)));
    vec3 color = vec3(0.0);
    for (int tap = 0; tap < 6; ++tap) {
        // Horizontal offsets -3..2; vertical -2..3 (bottom-up rows).
        int offset = uHorizontal ? tap - 3 : tap - 2;
        ivec2 texel = target + (uHorizontal ? ivec2(offset, 0) : ivec2(0, offset));
        color += BlurKernel[tap] *
                texelFetch(uSourceTexture, clamp(texel, ivec2(0), sourceSize - 1), 0).rgb;
    }
    fragColor = vec4(color, 1.0);
}
