// The extra pass of a shadow receiver whose shader takes no shadow (the game's
// 0x009b6890 after the object's own passes): the visual's position into the
// sun volume's map, and the light's incidence (oD0 = max(N . -LightDir, 0)).
#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 8) in vec3 aPosition1;
uniform mat4 uModel;
uniform mat4 uViewProjection;
uniform vec2 uInverseViewport;
uniform mat4 uShadowProjection;
uniform vec3 uSunDirection;
uniform float uSubVisualWeight;
out vec4 vShadow;
out float vIncidence;
void main() {
    vec3 position = mix(aPosition, aPosition1, uSubVisualWeight);
    vec4 world = uModel * vec4(position, 1.0);
    gl_Position = uViewProjection * world;
    gl_Position.xy += gl_Position.w *
            vec2(uInverseViewport.x, -uInverseViewport.y) * (63.0 / 64.0);
    vShadow = uShadowProjection * world;
    vIncidence = clamp(dot(mat3(uModel) * aNormal, uSunDirection), 0.0, 1.0);
}
