
#version 330 core
uniform mat4 uViewProjection;
uniform vec3 uPosition;
uniform vec2 uInverseViewport;
void main() {
    gl_Position = uViewProjection * vec4(uPosition, 1.0);
    // Shift the GL point query by DXVK's captured D3D9 viewport origin so it
    // tests the same depth texel.
    gl_Position.xy += vec2(uInverseViewport.x, -uInverseViewport.y) *
            gl_Position.w * (63.0 / 64.0);
    gl_PointSize = 1.0;
}
