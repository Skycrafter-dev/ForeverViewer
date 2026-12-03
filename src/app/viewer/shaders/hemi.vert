
#version 330 core
out vec2 vUv;
uniform float uInverseTargetSize;
void main() {
    vec2 position = vec2(
        (gl_VertexID == 1) ? 3.0 : -1.0,
        (gl_VertexID == 2) ? 3.0 : -1.0);
    // Retain the captured viewport-origin convention, expressed in the
    // quality-selected half-sized atlas cell rather than a fixed 16x16 cell.
    vUv = position * 0.5 + 0.5 +
            vec2(-63.0, 63.0) * (uInverseTargetSize / 64.0);
    gl_Position = vec4(position, 0.0, 1.0);
}
