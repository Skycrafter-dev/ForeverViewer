#version 440
// A full-screen triangle; v runs up the screen, since frames keep their
// rows bottom-up (row 0 at v = 0) and Vulkan's clip y points down.
layout(location = 0) out vec2 uv;
void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    uv = vec2(p.x, 1.0 - p.y);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
