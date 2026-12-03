
#version 330 core
layout(location = 0) in vec2 aPosition;
layout(location = 1) in vec2 aUv;
uniform mat4 uViewProjection;
uniform vec4 uCenterSize;
uniform vec3 uCameraRight;
uniform vec3 uCameraUp;
uniform vec2 uInverseViewport;
uniform bool uDirectionalBody;
uniform vec4 uBodyCenterHalf;
uniform float uBodyDepth;
out vec2 vUv;
void main() {
    vUv = aUv;
    if (uDirectionalBody) {
        gl_Position = vec4(uBodyCenterHalf.xy + aPosition * uBodyCenterHalf.zw,
                uBodyDepth, 1.0);
        // Native pretransformed quads use the fixed-function viewport's
        // exact half-pixel origin, not the programmable VS correction below.
        gl_Position.xy += vec2(uInverseViewport.x, -uInverseViewport.y);
        return;
    }
    vec3 world = uCenterSize.xyz +
            (uCameraRight * aPosition.x + uCameraUp * aPosition.y) *
                    uCenterSize.w;
    gl_Position = uViewProjection * vec4(world, 1.0);
    // OpenGL has an integral origin; reproduce DXVK's captured
    // 0.4921875-pixel D3D9 viewport origin.
    gl_Position.xy += gl_Position.w *
            vec2(uInverseViewport.x, -uInverseViewport.y) * (63.0 / 64.0);
}
