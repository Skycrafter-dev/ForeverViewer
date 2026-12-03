
#version 330 core
#extension GL_ARB_gpu_shader5 : enable
invariant gl_Position;
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 3) in vec2 aUv;
layout(location = 12) in vec3 aPreparedSpritePosition;
uniform mat4 uModel;
uniform bool uSpritePrepared;
uniform bool uSpriteExpand;
uniform vec4 uSpriteAxes[2];
uniform mat4 uVisualProjection;
uniform vec2 uInverseViewport;
uniform vec3 uCameraPosition;
uniform vec3 uCameraRight;
uniform vec3 uCameraUp;
uniform vec3 uLightRight;
uniform vec3 uLightUp;
uniform vec3 uLightForward;
uniform float uCotHalfFov;
uniform vec3 uFadeBoundsMinimum;
uniform vec3 uFadeBoundsInverseExtent;
out vec2 vUv;
out float vDistanceFade;
float nativeCloudProjectionDot4(vec4 row, vec4 position) {
    // Native LightOcc graphics uses guarded, unfused scalar DP4 stages.
    vec4 a = mix(position, vec4(0.0), equal(row, vec4(0.0)));
    vec4 b = mix(row, vec4(0.0), equal(position, vec4(0.0)));
    precise float x = a.x * b.x;
    precise float y = a.y * b.y;
    precise float xy = x + y;
    precise float z = a.z * b.z;
    precise float xyz = xy + z;
    precise float w = a.w * b.w;
    precise float result = xyz + w;
    return result;
}
void main() {
    vec3 localPosition = uSpritePrepared ? aPreparedSpritePosition : aPosition;
    if (uSpriteExpand) {
        // As the race program expands prepared sprites (see uSpriteExpand).
        int spriteCorner = gl_VertexID & 3;
        precise float widthSize = aNormal.x * aNormal.z;
        precise vec3 h = uSpriteAxes[0].xyz * aNormal.x;
        precise vec3 w = uSpriteAxes[1].xyz * widthSize;
        precise vec3 first = aPosition + (spriteCorner < 2 ? -h : h);
        precise vec3 expanded = first + (spriteCorner == 0 || spriteCorner == 3 ? w : -w);
        localPosition = expanded;
    }
    vec3 world = vec3(uModel * vec4(localPosition, 1.0));
    vec2 corner = aUv * 2.0 - 1.0;
    if (!uSpritePrepared) {
        world += (uCameraRight * corner.x * aNormal.z +
                  uCameraUp * corner.y) * (aNormal.x * 0.5);
    }
    vec3 relative = world - uCameraPosition;
    float depth = dot(relative, uLightForward);
    const float nearPlane = 0.2;
    const float farPlane = 51200.0;
    float d3dClipDepth = (depth * farPlane - nearPlane * farPlane) /
                         (farPlane - nearPlane);
    float clipDepth = d3dClipDepth * 2.0 - depth;
    vec2 clipXY = vec2(dot(relative, uLightRight) * uCotHalfFov,
                       -dot(relative, uLightUp) * uCotHalfFov);
    clipXY += vec2(1.0, -1.0) * (depth / 256.0);
    gl_Position = vec4(clipXY, clipDepth, depth);
    if (uSpritePrepared) {
        vec4 p = vec4(localPosition, 1.0);
        vec4 clip = vec4(
                nativeCloudProjectionDot4(vec4(uVisualProjection[0][0], uVisualProjection[1][0],
                         uVisualProjection[2][0], uVisualProjection[3][0]), p),
                nativeCloudProjectionDot4(vec4(uVisualProjection[0][1], uVisualProjection[1][1],
                         uVisualProjection[2][1], uVisualProjection[3][1]), p),
                nativeCloudProjectionDot4(vec4(uVisualProjection[0][2], uVisualProjection[1][2],
                         uVisualProjection[2][2], uVisualProjection[3][2]), p),
                nativeCloudProjectionDot4(vec4(uVisualProjection[0][3], uVisualProjection[1][3],
                         uVisualProjection[2][3], uVisualProjection[3][3]), p));
        depth = clip.w;
        // D3D's top-left viewport starts at half a pixel. Keep its native
        // clip product intact until this OpenGL coordinate conversion.
        gl_Position = vec4(clip.x, -clip.y, clip.z * 2.0 - clip.w, clip.w);
        gl_Position.xy += vec2(1.0, -1.0) * uInverseViewport * clip.w;
    }
    uint atlasCell = floatBitsToUint(aNormal.y);
    vec2 atlasOffset = vec2(float(atlasCell & 3u),
                            float(atlasCell >> 2u));
    vec2 atlasUv = (atlasOffset + aUv) * 0.25;
    vUv = uSpritePrepared ? atlasUv : vec2(atlasUv.x, 1.0 - atlasUv.y);
    // The archived BBox01 transform is remapped to the shader's -1..1
    // solid before its radius expands the far-distance transition.
    vec3 normalizedPosition =
            (world - uFadeBoundsMinimum) * uFadeBoundsInverseExtent * 2.0 -
            1.0;
    float farFade = clamp((50000.0 - depth) / 5000.0, 0.0, 1.0);
    vDistanceFade = clamp(
            1.0 + (farFade - 1.0) *
                    (length(normalizedPosition) + 1.0),
            0.0, 1.0);
}
