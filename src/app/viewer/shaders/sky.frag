
#version 330 core
in vec2 vNdc;
uniform mat4 uInverseViewProjection;
uniform sampler2D uSkyTexture;
uniform sampler2D uSkyColorTexture;
uniform samplerCube uEnvironmentTexture;
uniform bool uWaterEnvironment;
uniform bool uHasSkyColorTexture;
uniform vec3 uSkyCloudsMin;
uniform vec3 uSkyCloudsMax;
out vec4 fragColor;
void main() {
    vec4 nearPoint = uInverseViewProjection * vec4(vNdc, -1.0, 1.0);
    if (uWaterEnvironment) {
        vec3 ray = (uInverseViewProjection * vec4(vNdc, 1.0, 1.0)).xyz;
        fragColor = texture(uEnvironmentTexture, ray);
        return;
    }
    vec4 farPoint = uInverseViewProjection * vec4(vNdc, 1.0, 1.0);
    vec3 direction = normalize(
        farPoint.xyz / farPoint.w - nearPoint.xyz / nearPoint.w);
    const float pi = 3.14159265358979323846;
    float u = fract(atan(direction.z, direction.x) / (2.0 * pi) + 0.5);
    // The Forever sky dome reaches its zenith texture coordinate at 45
    // degrees; directions above that continue with the ceiling color.
    float elevation = clamp(
            asin(clamp(direction.y, 0.0, 1.0)) / (0.25 * pi), 0.0, 1.0);
    // SkyColor.tga is bottom-origin, while SkyPanoramic.dds begins with its
    // zenith row. OpenGL receives both files without a row rewrite.
    float panoramicV = 1.0 - elevation;
    // Forever rotates panoramic mood textures a quarter turn relative to
    // world azimuth. CFuncClouds supplies the separate low cloud volume; this
    // subtle ceiling layer is still present behind it.
    vec4 panoramic = texture(uSkyTexture,
                             vec2(fract(0.25 - u), panoramicV));
    vec3 color = panoramic.rgb;
    if (uHasSkyColorTexture) {
        vec3 atmosphere = texture(
                uSkyColorTexture, vec2(u, elevation)).rgb;
        // SkyDayPC2 replaces the white panorama face with the weather's
        // CloudsRgbMin/Max interpolation, then uses that same panorama alpha
        // for the authored BlendAlpha stage over GradientV. This is the
        // exact two-lerp sequence in the native pixel shader; scaling the
        // alpha and blending toward the bitmap's placeholder white shifts
        // every unobstructed race-sky pixel.
        vec3 horizon = mix(uSkyCloudsMin, uSkyCloudsMax, panoramic.a);
        color = mix(atmosphere, horizon, panoramic.a);
    }
    fragColor = vec4(color, 1.0);
}
