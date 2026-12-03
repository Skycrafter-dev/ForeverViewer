
#version 330 core
in vec2 vUv;
uniform sampler2D uTexture;
out vec4 fragColor;
void main() {
    // DDS block rows retain Direct3D's top-left origin when uploaded. The
    // native D3D9 fullscreen quad samples V=0 at the render target's top.
    // Captured post-VS output has exact 0..1 UVs at exact -1..1 clip corners,
    // so rasterization supplies the half-texel center in both APIs. Applying
    // another offset here shifts the copied mask by half a texel.
    fragColor = vec4(texture(uTexture, vec2(vUv.x, 1.0 - vUv.y)).rgb,
                     1.0);
}
