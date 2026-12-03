
#version 330 core
uniform sampler2D uTexture;
uniform int uSourceLevel;
out vec4 fragColor;
// Captured stored-mip blits round exact half bytes down until the final
// 8x8-to-4x4 reduction, where the forced mip-5 object record uses round-even.
// Keep those RGBA8 conversions explicit rather than inheriting the GL rule.
float quantizeMipByte(float value) {
    return uSourceLevel == 4
            ? roundEven(value)
            : floor(value + 0.4999);
}
void main() {
    ivec2 source = ivec2(gl_FragCoord.xy) * 2;
    vec4 sum = texelFetch(uTexture, source, uSourceLevel) +
            texelFetch(uTexture, source + ivec2(1, 0), uSourceLevel) +
            texelFetch(uTexture, source + ivec2(0, 1), uSourceLevel) +
            texelFetch(uTexture, source + ivec2(1, 1), uSourceLevel);
    vec4 scaled = sum * (255.0 / 4.0);
    fragColor = vec4(
            quantizeMipByte(scaled.r), quantizeMipByte(scaled.g),
            quantizeMipByte(scaled.b), quantizeMipByte(scaled.a)) / 255.0;
}
