// A receiver instance's index names its slot in FvDrawData (five vec4):
// its model matrix, then its sub-visual weight and whether it has normals.
#version 330 core
#extension GL_ARB_shader_draw_parameters : require
#extension GL_ARB_shader_storage_buffer_object : require
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 8) in vec3 aPosition1;
layout(std430) readonly buffer FvDrawData { vec4 fvDrawData[]; };
uniform mat4 uViewProjection;
uniform vec2 uInverseViewport;
uniform mat4 uProjector;
uniform vec3 uLightDirection;
out vec4 vProjector;
out vec3 vWorld;
out float vSurfaceFade;
flat out uint vHasNormals;
void main() {
    int base = (gl_BaseInstanceARB + gl_InstanceID) * 5;
    mat4 uModel = mat4(fvDrawData[base], fvDrawData[base + 1],
            fvDrawData[base + 2], fvDrawData[base + 3]);
    uvec4 words = floatBitsToUint(fvDrawData[base + 4]);
    float uSubVisualWeight = uintBitsToFloat(words.x);
    vHasNormals = words.y;
    vec3 position = mix(aPosition, aPosition1, uSubVisualWeight);
    vec4 world = uModel * vec4(position, 1.0);
    gl_Position = uViewProjection * world;
    gl_Position.xy += gl_Position.w *
            vec2(uInverseViewport.x, -uInverseViewport.y) * (63.0 / 64.0);
    vProjector = uProjector * world;
    vWorld = world.xyz;
    vec3 worldNormal = normalize(mat3(uModel) * aNormal);
    vSurfaceFade = 1.0 - clamp(
            3.0 * max(dot(uLightDirection, worldNormal), 0.0),
            0.0, 1.0);
}
