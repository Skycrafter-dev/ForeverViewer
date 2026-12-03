    // The PC3 prelighter accumulates every interacting source and saturates
    // the resulting vertex color before it reaches the material shader.
    vec3 cloudLighting = uHasCloudTexture
            ? texture(uCloudTexture, vCloudUv).rgb : vec3(1.0);
    vec2 lightingUv = uGeneratedLighting
            ? vec2(vUv1.x, 1.0 - vUv1.y) : vUv1;
    vec3 lighting = uHasLightingTexture
            ? texture(uLightingTexture, lightingUv).rgb * cloudLighting * 4.0
            : clamp(uAmbientColor + uSunColor * diffuse * visibility +
                    localLighting, 0.0, 1.0);
    vec4 specularTexel = uHasSpecularTexture
            ? texture(uSpecularTexture, vUv) : vec4(0.12);
    float specularMask = specularTexel.r;
    vec3 viewDirection = normalize(uCameraPosition - vWorldPosition);
    vec3 halfDirection = normalize(sun + viewDirection);
    float specular = pow(max(dot(normal, halfDirection), 0.0), 38.0) *
                     specularMask * visibility;
    vec4 texel = uHasTexture ? texture(uTexture, vUv) : vec4(1.0);
    float alpha = uUseAlpha ? vColor.a * uTint.a * texel.a : 1.0;
    if (!alphaComparePasses(alpha) ||
        (uSprite && alpha < (1.0 / 255.0))) {
        if (uNoDiscard == 0) discard;
    }
    vec3 emissive = uHasSelfIllumTexture
            ? texture(uSelfIllumTexture, vUv).rgb : vec3(0.0);
    vec3 baseColor = (uHasLightingTexture ? vec3(1.0) : vColor.rgb) *
                     uTint.rgb * texel.rgb * lighting +
                     (uHasLightingTexture ? vec3(0.0)
                                          : uSunColor * specular) +
                     emissive * 1.35;
    if (uHasEnvironmentTexture) {
        vec3 reflected = reflect(-viewDirection, normal);
        vec3 environment = texture(
                uEnvironmentTexture, d3dCubeDirection(reflected)).rgb;
        float normalView = max(dot(viewDirection, normal), 0.0);
        float fresnel = pow(1.0 - normalView, 5.0);
        if (uHasLightingTexture) {
            vec3 fresnelColor = uHasFresnelTexture
                    ? texture(uFresnelTexture,
                              vec2(normalView, specularTexel.a)).rgb
                    : vec3(0.08 + 0.92 * fresnel);
            float reflectionFacing = clamp(
                    (normalView + 0.3) * 4.0, 0.0, 1.0);
            vec4 environmentTexel = texture(
                    uEnvironmentTexture,
                    d3dCubeDirection(reflected));
            baseColor += specularTexel.rgb * environmentTexel.rgb *
                    fresnelColor * reflectionFacing;
            float sunFacing = dot(normal, -sun) > 0.0 ? 1.0 : 0.0;
            baseColor += specularTexel.rgb * uSunColor * specularTexel.a *
                    environmentTexel.a * sunFacing;
        } else {
            float gloss = uHasTexture ? texel.a : specularMask;
            float reflectance = clamp(gloss * (0.16 + 0.64 * fresnel) *
                                      uEnvironmentStrength, 0.0, 0.82);
            baseColor = mix(baseColor, environment, reflectance);
        }
    }
    fragColor = vec4(baseColor, alpha);
}

