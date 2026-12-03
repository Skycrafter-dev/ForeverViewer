
#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec4 aColor;
layout(location = 2) in vec3 aTexCoord;
uniform mat4 uViewProjection;
out vec4 vColor;
out vec3 vTexCoord;
void main() {
    gl_Position = uViewProjection * vec4(aPosition, 1.0);
    vColor = aColor;
    vTexCoord = aTexCoord;
}
