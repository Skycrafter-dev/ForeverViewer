
#version 330 core
uniform sampler2D uPreLightTexture;
uniform bool uPackedPreLightAD;
uniform vec4 uLightGenScaleTrans;
in vec2 vPreLightUv;
in float vToWhite;
out vec4 fragColor;
void main() {
    // Captured FS_d07d5af samples only the visual's prelight and applies
    // LightFromMap_VisualToWhite. Scene cloud lighting is not part of this
    // object-record pass. Preserve both Day ambient/directional channels and
    // Night RGB lighting; the consuming material owns the Day AD remap.
    vec3 preLight = texture(uPreLightTexture, vPreLightUv).rgb;
    float toWhite = clamp(vToWhite, 0.0, 1.0);
    fragColor = vec4(
            mix(preLight, vec3(1.0), toWhite), 1.0);
}
