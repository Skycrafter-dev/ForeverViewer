// Fixed function: Modulate(texture, diffuse) on projective coordinates.
#version 330 core
uniform sampler2D uTexture;
in vec4 vColor;
in vec3 vTexCoord;
out vec4 fragColor;
void main() {
    float spot = texture(uTexture, vTexCoord.xy / vTexCoord.z).r;
    fragColor = vec4(vColor.rgb * spot, 0.0);
}
