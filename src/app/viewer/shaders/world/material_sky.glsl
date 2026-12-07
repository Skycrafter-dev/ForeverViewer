    if (uMaterialMode == 65) {
        // Fixed-function material (no shader, no texture): the vertex
        // stage's Gouraud COLOR0 (no specular, no local lights).
        fragColor = vec4(vWorldDirectionalPrelight, 1.0);
        return;
    }
    if (uMaterialMode == 9) {
        // GradientV uses generated visual position. The native vertex
        // constants already contain the visual's model translation, so use
        // world position here rather than the mesh-local hemisphere vertex.
        // Its archived bitmap address applies V = visualY * 0.00006; the TGA
        // decoder's row normalization makes that coordinate directly usable.
        // SkyDayPC2 consumes authored TEXCOORD1 literally. The installed
        // Stadium sky hemispheres deliberately store this as a zero channel;
        // TEXCOORD0 is a separate spherical map and must not be substituted.
        vec2 skyUv = vUv1;
        vec3 generatedPosition = vec3(vWorldPosition.xy, 1.0);
        vec2 gradientUv = vec2(
                dot(generatedPosition, uSkyGradientU),
                dot(generatedPosition, uSkyGradientV));
        vec4 gradient = texture(uTexture, gradientUv);
        vec4 horizon = texture(uSkyHorizonTexture, skyUv);
        horizon.rgb = mix(uSkyCloudsMin, uSkyCloudsMax, horizon.a);
        if (uMaterialDebugMode == 1) {
            fragColor = vec4(gradient.rgb, 1.0);
            return;
        }
        if (uMaterialDebugMode == 2) {
            fragColor = vec4(vec3(horizon.a), 1.0);
            return;
        }
        if (uMaterialDebugMode == 3) {
            fragColor = vec4(skyUv, 0.0, 1.0);
            return;
        }
        if (uMaterialDebugMode == 4) {
            fragColor = vec4(fract(gradientUv), 0.0, 1.0);
            return;
        }
        fragColor = vec4(
                mix(gradient.rgb, horizon.rgb, horizon.a), gradient.a);
        return;
    }
    if (uMaterialMode == 60) {
        vec4 cloud = clamp(texture(uTexture, vUv) * vColor, 0.0, 1.0);
        // CloudsPC2.Psh projectively samples GbxVisualPz01LightOcc1 and
        // performs a component-wise RGB blend toward LightDirRgbFlare. The
        // native R10G10B10A2 target does not broadcast its red channel.
        vec3 lightOcc = vCloudLightOccProjection.z > 0.0
                ? clamp(textureProj(uOcclusionTexture,
                                    vCloudLightOccProjection).rgb,
                        vec3(0.0), vec3(1.0))
                : vec3(0.0);
        fragColor = vec4(mix(cloud.rgb, uCloudLightOccColor, lightOcc),
                         cloud.a);
        return;
    }
