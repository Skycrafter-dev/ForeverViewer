
#version 330 core
in vec2 vUv;
uniform sampler2D uSceneTexture;
uniform sampler2D uDepthBlurTexture;
uniform vec2 uTexelSize;
uniform float uMaximumCoc;
uniform bool uPostEffectsEnabled;
out vec4 fragColor;
// The frame a host receives is opaque: the scene's alpha holds the game's
// own render-target values, which hosts would read as coverage.
void main() {
    if (!uPostEffectsEnabled) {
        fragColor = vec4(texture(uSceneTexture, vUv).rgb, 1.0);
        return;
    }
    vec2 centerDepthBlur = texture(uDepthBlurTexture, vUv).rg;
    float sizeCoC = centerDepthBlur.y * uMaximumCoc;
    const vec2 taps[12] = vec2[12](
        vec2(-0.326212, -0.405805), vec2(-0.840144, -0.073580),
        vec2(-0.695914,  0.457137), vec2(-0.203345,  0.620716),
        vec2( 0.962340, -0.194983), vec2( 0.473434, -0.480026),
        vec2( 0.519456,  0.767022), vec2( 0.185461, -0.893124),
        vec2( 0.507431,  0.064425), vec2( 0.896420,  0.412458),
        vec2(-0.321940, -0.932615), vec2(-0.791559, -0.597705));
    vec4 copy = texture(uSceneTexture, vUv);
    float totalWeight = 1.0;
    for (int index = 0; index < 12; ++index) {
        vec2 tapUv = vUv + taps[index] * uTexelSize * sizeCoC;
        vec2 tapDepthBlur = texture(uDepthBlurTexture, tapUv).rg;
        float tapWeight = tapDepthBlur.x > centerDepthBlur.x
                ? 1.0 : tapDepthBlur.y;
        copy += texture(uSceneTexture, tapUv) * tapWeight;
        totalWeight += tapWeight;
    }
    copy /= totalWeight;
    fragColor = vec4(copy.rgb, 1.0);
}
