// ps_1_1: r0 = sat(4 (v0 + c0.w)); r0 = t0 + (1 - r0) + t1; r0.rgb += c0.rgb,
// multiplied into the target (DESTCOLOR, ZERO). t0 is the volume's map
// compared at the visual's depth; t1 the distance ramp, black at the volume's
// constant fade coordinate (its alpha one).
#version 330 core
in vec4 vShadow;
in float vIncidence;
uniform sampler2DShadow uShadowTexture;
uniform vec4 uVolumeColor;
out vec4 fragColor;
void main() {
    float lit = clamp(4.0 * (vIncidence + uVolumeColor.w), 0.0, 1.0);
    vec3 coordinate = vShadow.xyz / vShadow.w;
    float shadow = texture(uShadowTexture, coordinate);
    fragColor = vec4(clamp(vec3(shadow + (1.0 - lit)) + uVolumeColor.rgb, 0.0, 1.0), 1.0);
}
