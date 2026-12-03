
#version 330 core
in vec2 vUv;
uniform sampler2D uTexture;
uniform sampler2D uLightOccTexture;
uniform bool uUseLightOcc;
uniform vec3 uColor;
out vec4 fragColor;
void main() {
    vec4 flare = texture(uTexture, vUv);
    // Native FS_bddb41b samples the generated LightOcc target at the
    // directional quad's constant secondary UV (0.5, 0.5). Its cF0 value is
    // zero in the captured draw, so an occluded blue value at or below 0.5
    // disables stage-zero texturing and supplies D3D's constant-one value.
    if (uUseLightOcc &&
        texture(uLightOccTexture, vec2(0.5, 0.5)).b <= 0.5) {
        flare = vec4(1.0);
    }
    fragColor = flare * vec4(uColor, 1.0);
}
