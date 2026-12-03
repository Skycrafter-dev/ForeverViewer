
#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 8) in vec3 aPosition1;
uniform mat4 uModel;
uniform mat4 uProjector;
uniform float uSubVisualWeight;
void main() {
    vec3 position = mix(aPosition, aPosition1, uSubVisualWeight);
    gl_Position = uProjector * uModel * vec4(position, 1.0);
}
