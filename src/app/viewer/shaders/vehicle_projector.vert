
#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 8) in vec3 aPosition1;
uniform mat4 uViewProjection;
uniform mat4 uModel;
uniform mat4 uProjectorWorldToLocal;
uniform vec2 uViewportOffset;
uniform float uSubVisualWeight;
out vec3 vProjectorLocal;
void main() {
    vec3 position = mix(aPosition, aPosition1, uSubVisualWeight);
    vec4 world = uModel * vec4(position, 1.0);
    vProjectorLocal = vec3(uProjectorWorldToLocal * world);
    gl_Position = uViewProjection * world;
    gl_Position.xy += gl_Position.w * uViewportOffset;
}
