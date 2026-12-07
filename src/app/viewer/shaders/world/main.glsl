void main() {
    if (uWaterFogPass) {
        if ((uWaterFogHasAlpha &&
            texture(uTexture, vWaterFogAlphaUv).a < 0.5) && uNoDiscard == 0) discard;
        // StdShader 26-31 / Common.PHlsl: retain the projective quotient.
        // Dividing the length first changes rounding and the zero-depth case.
        vec3 eyeToPosition = vWorldPosition - uCameraPosition;
        vec4 position = vec4(vWorldPosition, 1.0);
        float depth = uWaterFogTiled
                ? max(0.0, fract(dot(position, uWaterFogFractionPlane)) *
                           uWaterFogDepth.z + uWaterFogDepth.w)
                : max(0.0, dot(position, uWaterFogPlane));
        float divisor = max(depth, dot(uWaterFogPlane.xyz, eyeToPosition));
        float numerator = length(eyeToPosition) * depth;
        fragColor = textureProj(uWaterFogTexture,
                vec4(uWaterFogDayTime * divisor,
                     divisor - numerator * uWaterFogDepth.y, divisor, divisor));
        return;
    }
    // (A pre-pass draw only needs the material for its discards.)
    if (uDeferredPrepass == 0 || uNoDiscard == 0) materialMain();
    // Instance ids are exact values: no fog.
    if (uDebugInstance && uDeferredPrepass == 0) return;
    if (uDeferredPrepass != 0) {
        // D3D camera space: x right, y up, z forward.
        vec3 relative = vWorldPosition - uCameraPosition;
        vec3 camera = vec3(dot(relative, uCameraRight), dot(relative, uCameraUp),
                           dot(relative, uCameraForward));
        // The race camera's range (near 0.2, far 50000).
        fragColor = vec4(fma(camera.z, 2.00001e-05, -4.00002e-06));
        // cross(dsx, dsy) with D3D's dsy stepping down the screen; rows run
        // upward here, and camera space is left-handed.
        vec3 normal = normalize(cross(dFdx(camera), dFdy(camera)));
        fragDeferredNormal = vec4(clamp(fma(normal, vec3(0.501961), vec3(0.509804)), 0.0, 1.0), 1.0);
        return;
    }
    // An alpha-tested opaque surface in an IsNight mood leaves no lamp
    // reflection mask (the game draws it after the reflections).
    if (uZeroOutputAlpha) fragColor.a = 0.0;
    if (uNativeFogEnabled &&
        (nativeWarpOverClearDepth() || uNativeWorldFogEnabled)) {
        // D3D9 consumes the interpolated oFog before UNORM conversion and
        // blending. A post-process loses overbright channels at that store.
        fragColor.rgb = mix(
                uNativeFogColor, fragColor.rgb, vNativeFogFactor);
    }
}
