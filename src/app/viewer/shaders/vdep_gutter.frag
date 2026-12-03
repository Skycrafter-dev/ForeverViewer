
#version 330 core
uniform sampler2D uSource;
out vec4 fragColor;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    ivec2 maximum = textureSize(uSource, 0) - ivec2(1);
    vec4 center = texelFetch(uSource, p, 0);
    vec4 left = texelFetch(uSource, clamp(p + ivec2(-1, 0), ivec2(0), maximum), 0);
    vec4 right = texelFetch(uSource, clamp(p + ivec2(1, 0), ivec2(0), maximum), 0);
    vec4 up = texelFetch(uSource, clamp(p + ivec2(0, -1), ivec2(0), maximum), 0);
    vec4 down = texelFetch(uSource, clamp(p + ivec2(0, 1), ivec2(0), maximum), 0);
    float weight = left.a + right.a + up.a + down.a;
    // Native StdShader36 extends opaque color into transparent neighbours;
    // it is not a blur, and existing covered texels remain unchanged.
    fragColor = center;
    if (center.a < 0.9 && weight > 0.9) {
        vec3 color = left.rgb * left.a + right.rgb * right.a +
                up.rgb * up.a + down.rgb * down.a;
        fragColor = vec4(color / weight, 1.0);
    }
}
