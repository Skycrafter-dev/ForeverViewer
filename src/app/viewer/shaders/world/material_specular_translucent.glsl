    if (uMaterialMode >= 13 && uMaterialMode <= 15) {
        // TDiffG PX2 CSpecL PC3 permutations: gloss lives in diffuse alpha.
        // The vertex permutation samples a generated cube lobe; _Pixel uses
        // the native generated one-dimensional power lookup.
        vec4 diffuse = texture(uTexture, vUv);
        vec3 normal = normalize(vWorldNormal);
        vec3 viewRay = normalize(vWorldPosition - uCameraPosition);
        vec3 reflected = normalize(reflect(viewRay, normal));
        vec3 lightZ = normalize(uSunDirection);
        vec3 helper = abs(lightZ.y) < 0.999
                ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
        vec3 lightX = normalize(cross(helper, lightZ));
        vec3 lightY = cross(lightZ, lightX);
        vec3 specularCoordinate = vec3(
                dot(reflected, lightX), dot(reflected, lightY),
                dot(reflected, lightZ));
        if (uNativeVertexSpecular)
            specularCoordinate = vSpecularCoordinate;
        float specular = uMaterialMode != 14
                ? texture(uEnvironmentTexture,
                          d3dCubeDirection(specularCoordinate)).r
                : texture(uSpecularTexture,
                          vec2(dot(reflected, lightZ), 0.5)).r;
        if (uMaterialMode == 14 && uNativePixelSpecular) {
            // CSpecL_Pixel interpolates its visual-space eye vector and raw
            // normal. Only the eye vector is normalized in the native PS.
            vec3 eyeVector = normalize(vSpecularEyeVector);
            vec3 pixelReflection = reflect(eyeVector, vSpecularNormal);
            float coordinate = dot(pixelReflection, uSpecularLightDirectionVisual);
            specular = texture(uSpecularTexture, vec2(coordinate)).r;
        }
        float shadowSpecular = shadowSpecularFor(normal);
        float shadowDiffuse = shadowDiffuseFor(normal);
        float directional = max(dot(normal, lightZ), 0.0);
        // The Trans permutation outputs Diffuse.a, which the pass's alpha
        // test reads (BayPlatformFloor's punch-through grating).
        if (uMaterialMode == 15 && !alphaComparePasses(diffuse.a) && uNoDiscard == 0) discard;
        vec3 ambientPrelight = uVertexColorIsPrelight
                ? vColor.rgb : vColor.rgb * uAmbientColor;
        vec3 directionalPrelight = uVertexColorIsPrelight
                ? clamp(vColor.rgb + uSunColor * directional, 0.0, 1.0)
                : vColor.rgb * clamp(
                        uAmbientColor + uSunColor * directional, 0.0, 1.0);
        if (uHasGeneratedPrelight) {
            ambientPrelight = vWorldAmbientPrelight;
            directionalPrelight = vWorldDirectionalPrelight;
        }
        vec3 light = ambientPrelight * deferredAmbientOcclusion() +
                (directionalPrelight - ambientPrelight) * shadowDiffuse;
        for (int lightIndex = 0; lightIndex < 32 &&
             !uVertexColorIsPrelight; ++lightIndex) {
            if (uHasGeneratedPrelight) break;
            if (lightIndex >= uLocalLightCount) break;
            vec3 toLight;
            float attenuation = localLightAttenuation(
                    lightIndex, vWorldPosition, toLight);
            // The PX2 projector contribution is packed at half range before
            // the shader's final Modulate2X stage.
            light += 0.5 * max(dot(normal, toLight), 0.0) * attenuation *
                    uLocalLightColorInvRadius2[lightIndex].rgb;
        }
        if (uSelfIllumCSpecL) {
            // DiffG_SelfI CSpecL: SelfIllum + Diffuse * (vertex light +
            // projector) + cube * gloss; no clouds; alpha 0. The vertex
            // light is lerp(Color0, Color1, ShadowDiffus).
            if (uHeadlightPass) {
                fragColor = vec4(diffuse.rgb * nativeHeadlightLight(), 0.0);
                return;
            }
            vec3 selfLit = mix(ambientPrelight, directionalPrelight, shadowDiffuse);
            for (int lightIndex = 0; lightIndex < 32 && !uVertexColorIsPrelight; ++lightIndex) {
                if (uHasGeneratedPrelight || lightIndex >= uLocalLightCount) break;
                vec3 toLight;
                float attenuation = localLightAttenuation(lightIndex, vWorldPosition, toLight);
                selfLit += max(dot(normal, toLight), 0.0) * attenuation *
                        uLocalLightColorInvRadius2[lightIndex].rgb;
            }
            precise vec3 glossy = vec3(specular * diffuse.a);
            precise vec3 lit = fma(diffuse.rgb, selfLit, glossy);
            fragColor = vec4(texture(uSelfIllumTexture, vUv).rgb + lit, 0.0);
            return;
        }
        vec3 clouds = texture(uCloudTexture, vCloudUv).rgb;
        if (uHeadlightPass) {
            // What the projector adds to this program's output.
            vec3 projector = nativeHeadlightLight();
            if (uMaterialMode == 13 || uMaterialMode == 14) {
                precise vec3 diffuseLight = diffuse.rgb * projector;
                precise vec3 cloudLight = clouds * diffuseLight;
                // LightReflect (1) * gloss: the lamp reflections' mask.
                fragColor = vec4(cloudLight + cloudLight, diffuse.a);
            } else {
                fragColor = vec4(projector * diffuse.rgb * 2.0 * clouds, diffuse.a);
            }
            return;
        }
        vec3 color;
        if (uMaterialMode == 13 || uMaterialMode == 14) {
            // Both original CSpecL programs multiply Diffuse, then Clouds,
            // double that result, and add the shadowed specular with MAD.
            precise vec3 diffuseLight = diffuse.rgb * light;
            precise vec3 cloudLight = clouds * diffuseLight;
            precise vec3 doubledLight = cloudLight + cloudLight;
            precise vec3 coloredSpecular = specular * uSunColor;
            precise vec3 glossySpecular = diffuse.a * coloredSpecular;
            color = fma(glossySpecular, vec3(shadowSpecular), doubledLight);
        } else {
            color = light * diffuse.rgb * 2.0 * clouds;
            color += uSunColor * specular * diffuse.a * shadowSpecular;
        }
        fragColor = vec4(
                color, uMaterialMode == 13 ? 0.0 : diffuse.a);
        return;
    }
    if (uMaterialMode == 64) {
        // Diff X2 Sprite LowQ PC3: ambient to sun by the vertex N.L term,
        // which the shadowed permutation scales by 0.55 + 0.45 * shadow.
        vec4 diffuse = texture(uTexture, vUv);
        if ((!alphaComparePasses(diffuse.a)) && uNoDiscard == 0) discard;
        precise vec3 lit = min(uAmbientColor + uSunColor, vec3(1.25));
        precise vec3 difference = lit - uAmbientColor;
        precise float intensity = uReceivesShadows
                ? vColor.a * (0.55 + 0.45 * shadowCascadeVisibility(0, vWorldNormal)) : vColor.a;
        precise vec3 light = fma(vec3(intensity), difference, uAmbientColor);
        precise vec3 color = diffuse.rgb * light;
        precise vec3 doubled = color * 2.0;
        fragColor = vec4(texture(uCloudTexture, vCloudUv).rgb * doubled, diffuse.a);
        return;
    }
    if (uMaterialMode == 63) {
        // Diff X2 Sprite HighQ PC3: local-space bbox lighting and the base
        // directional shadow only. This permutation has no projector input.
        vec4 diffuse = texture(uTexture, vUv);
        // Fragments the alpha test rejects skip the lighting; the cloud
        // texture is sampled first, while the whole quad takes part.
        vec3 clouds = texture(uCloudTexture, vCloudUv).rgb;
        if ((!alphaComparePasses(diffuse.a)) && uNoDiscard == 0) discard;
        vec3 positionM11 = vColor.rgb * 2.0 - 1.0;
        float occlusion = mix(1.0,
                clamp(length(positionM11) * 1.5, 0.0, 1.0), vColor.a);
        float intensity = 0.5 + 0.5 * dot(positionM11, -uSpriteSunDirection);
        float shadowSpecular = uReceivesShadows
                ? shadowCascadeVisibility(0, vWorldNormal) : 1.0;
        float shadowSprite = 0.55 + 0.45 * shadowSpecular;
        vec3 light = occlusion * mix(uAmbientColor,
                min(uAmbientColor + uSunColor, vec3(1.25)),
                intensity * shadowSprite);
        fragColor = vec4(light * diffuse.rgb * 2.0 * clouds, diffuse.a);
        return;
    }
    if (uMaterialMode == 16 || uMaterialMode == 17 ||
        uMaterialMode == 38) {
        // TDiff PX2 PC3 and its translucent render-state permutations.
        vec4 diffuse = texture(uTexture, vUv);
        // The alpha test reads only the texture and vertex alphas: fragments
        // it rejects skip the lighting. The cloud texture is sampled first,
        // while every fragment of the quad still takes part.
        vec3 clouds = texture(uCloudTexture, vCloudUv).rgb;
        float outputAlpha = (uMaterialMode == 17 || uMaterialMode == 38)
                ? diffuse.a * vColor.a : 0.0;
        if ((!alphaComparePasses(outputAlpha)) && uNoDiscard == 0) discard;
        vec3 normal = normalize(vWorldNormal);
        float shadowDiffuse = shadowDiffuseFor(normal);
        float directional = max(
                dot(normal, normalize(uSunDirection)), 0.0);
        vec3 ambientPrelight = vColor.rgb * uAmbientColor;
        vec3 directionalPrelight = vColor.rgb * clamp(
                uAmbientColor + uSunColor * directional, 0.0, 1.0);
        if (uHasGeneratedPrelight || uNativeBaseDiffusePrelight || uNativeTwoSidedDiffusePrelight) {
            ambientPrelight = vWorldAmbientPrelight;
            directionalPrelight = vWorldDirectionalPrelight;
        }
        vec3 light = ambientPrelight * deferredAmbientOcclusion() +
                (directionalPrelight - ambientPrelight) * shadowDiffuse;
        if (uNativeBaseDiffusePrelight || uNativeTwoSidedDiffusePrelight) {
            // Shadowed Diff X2 uses ADD then MAD, not a rounded MUL+ADD.
            // With the deferred occlusion (VDepAmbOcc): the directional
            // difference times the shadow, then COLOR0 * occlusion added
            // with MAD.
            if (uReceivesShadows && uDeferredOcclusion) {
                precise vec3 directionalShare = (directionalPrelight - ambientPrelight) * shadowDiffuse;
                light = fma(ambientPrelight, deferredAmbientOcclusion(), directionalShare);
            } else {
                light = uReceivesShadows ? fma(directionalPrelight - ambientPrelight,
                        vec3(shadowDiffuse), ambientPrelight) : directionalPrelight;
            }
        }
        for (int lightIndex = 0; lightIndex < 32; ++lightIndex) {
            if (uHasGeneratedPrelight) break;
            if (lightIndex >= uLocalLightCount) break;
            vec3 toLight;
            float attenuation = localLightAttenuation(
                    lightIndex, vWorldPosition, toLight);
            // The PX2 projector contribution is packed at half range before
            // the shader's final Modulate2X stage.
            light += 0.5 * max(dot(normal, toLight), 0.0) * attenuation *
                    uLocalLightColorInvRadius2[lightIndex].rgb;
        }
        if (uHeadlightPass) {
            vec3 projector = nativeHeadlightLight();
            if (uNativeBaseDiffusePrelight || uNativeTwoSidedDiffusePrelight) {
                precise vec3 litDiffuse = diffuse.rgb * projector;
                precise vec3 cloudProduct = clouds * litDiffuse;
                fragColor = vec4(cloudProduct + cloudProduct, outputAlpha);
            } else {
                fragColor = vec4(projector * diffuse.rgb * 2.0 * clouds, outputAlpha);
            }
            return;
        }
        if (uNativeBaseDiffusePrelight || uNativeTwoSidedDiffusePrelight) {
            // Diff X2 families: diffuse * resolved light, clouds, then ADD.
            precise vec3 litDiffuse = diffuse.rgb * light;
            precise vec3 cloudProduct = clouds * litDiffuse;
            fragColor = vec4(cloudProduct + cloudProduct, outputAlpha);
            return;
        }
        fragColor = vec4(
                light * diffuse.rgb * 2.0 * clouds,
                outputAlpha);
        return;
    }
    if (uMaterialMode == 18 || uMaterialMode == 19) {
        // PosPosPos[Tex]PosPC3 emits a separate generated address per sampler;
        // the optional Blend3 edge map uses the authored TEXCOORD0.
        vec4 blend1 = texture(uTexture, vGrassBlend1Uv);
        vec4 blend2 = texture(uBlend2Texture, vGrassBlend2Uv);
        float blendWeight = texture(
                uBlendMaskTexture, vGrassBlendMaskUv).r;
        vec4 surface = mix(blend1, blend2, blendWeight);
        if (uMaterialMode == 19) {
            vec4 edge = texture(uStripeTexture, vUv);
            surface = mix(surface, edge, edge.a);
        }
        vec3 normal = normalize(vWorldNormal);
        float shadowDiffuse = shadowDiffuseFor(normal);
        float directional = max(
                dot(normal, normalize(uSunDirection)), 0.0);
        vec3 ambientPrelight = vColor.rgb * uAmbientColor;
        vec3 directionalPrelight = vColor.rgb * clamp(
                uAmbientColor + uSunColor * directional, 0.0, 1.0);
        if (uHasGeneratedPrelight) {
            ambientPrelight = vWorldAmbientPrelight;
            directionalPrelight = vWorldDirectionalPrelight;
        }
        vec3 light = ambientPrelight * deferredAmbientOcclusion() +
                (directionalPrelight - ambientPrelight) * shadowDiffuse;
        vec3 clouds = texture(uCloudTexture, vCloudUv).rgb;
        if (uHeadlightPass) {
            fragColor = vec4(nativeHeadlightLight() * surface.rgb * 2.0 * clouds, 0.0);
            return;
        }
        fragColor = vec4(light * surface.rgb * 2.0 * clouds, 0.0);
        return;
    }
    if (uMaterialMode == 20 || uMaterialMode == 30) {
        // SeaTransPC3: the installed height map is converted to signed XYZ
        // normals before upload, exactly as CVisionTexConverter does for
        // CPlugBitmap usage 5.
        vec2 bump0 = vWaterBumpCoordinates.xy;
        vec2 bump1 = vWaterBumpCoordinates.zw;
        if (!uNativeWaterEye) {
            vec2 bump = vWorldPosition.xz * uWaterParameters.x;
            bump0 = bump - (uWaterParameters.y * 0.5) * uWaterTime * vec2(1.27389, -0.8975);
            bump1 = bump + uWaterParameters.y * uWaterTime;
        }
        vec3 normalSum =
                texture(uNormalTexture, bump0).xyz +
                texture(uNormalTexture, bump1).xyz;
        normalSum.xz *= uWaterParameters.z;
        vec3 eyeVector = uNativeWaterEye ? vWaterEyeVector : uCameraPosition - vWorldPosition;
        vec3 positionToEye = normalize(eyeVector);
        if (uMaterialMode == 30) {
            vec3 flatReflection = reflect(
                    positionToEye, vec3(0.0, 1.0, 0.0));
            vec3 flatCoordinate = nativeWaterProjection(flatReflection, uWaterReflectionProjection);
            vec2 flatUv = flatCoordinate.xy / flatCoordinate.z;
            float bumpIntensity = pow(
                    texture(uWaterReflectionTexture, flatUv).a, 6.0);
            normalSum.xz *= bumpIntensity;
        }
        vec3 normal = normalize(normalSum);
        vec3 reflectionDirection = reflect(positionToEye, normal);
        vec3 reflectionCoordinate = nativeWaterProjection(reflectionDirection, uWaterReflectionProjection);
        vec3 refractionDirection = -positionToEye;
        refractionDirection.xz += normal.xz * uWaterParameters.w;
        vec3 refractionCoordinate = nativeWaterProjection(refractionDirection, uWaterRefractionProjection);
        vec2 reflectionUv = reflectionCoordinate.xy /
                reflectionCoordinate.z;
        vec2 refractionUv = refractionCoordinate.xy /
                refractionCoordinate.z;
        float reflectionBias = min(
                0.000003 * dot(eyeVector, eyeVector),
                2.7);
        vec4 reflection = texture(
                uWaterReflectionTexture, reflectionUv, reflectionBias);
        vec4 refraction = texture(uWaterRefractionTexture, refractionUv);
        float fresnel = texture(
                uFresnelTexture,
                vec2(dot(positionToEye, normal))).r;
        // SeaTransPC3 has no directional-shadow sampler. Its four texture
        // stages are normal, reflection, Fresnel, and refraction.
        if (uMaterialMode == 30) {
            // SeaTransMultiYPC3 receives the shadow: lerp(Refrac *
            // ShadowDiffus, Reflect, Fresnel) * Color0 * VDepAmbOcc.
            float shadowDiffuse = shadowDiffuseFor(normalize(vWorldNormal));
            fragColor = mix(refraction * shadowDiffuse, reflection, fresnel) * vColor *
                    vec4(deferredAmbientOcclusion(), 1.0);
            fragColor.a = 0.0;
            return;
        }
        fragColor = mix(refraction, reflection, fresnel) * vColor;
        fragColor.a = 0.0;
        return;
    }
    if (uMaterialMode == 55) {
        // IslandWindowsPC3 samples this cube unconditionally, independently
        // of the optional DNormalize_UseCubeMap capability definition.
        vec3 normal = texture(uCubeInvHemiTexture, vWorldNormal).rgb;
        vec3 eyeVector = texture(uCubeInvHemiTexture,
                uNativeWaterEye ? vWaterEyeVector : uCameraPosition - vWorldPosition).rgb;
        // The original ps_2_0 bytecode doubles the incident dot before MAD.
        float incidentDot = dot(-eyeVector, normal);
        precise float twiceIncidentDot = incidentDot + incidentDot;
        vec3 reflected = fma(normal, vec3(-twiceIncidentDot), -eyeVector);
        vec4 fresnel = texture(
                uFresnelTexture, vec2(dot(eyeVector, normal)));
        vec3 environment = texture(
                uEnvironmentTexture,
                d3dCubeDirection(reflected)).rgb;
        float specular = texture(
                uSpecularTexture,
                vec2(dot(reflected, uSunDirection))).r;
        float shadow = shadowSpecularFor(normal);
        precise float litSpecular = specular * shadow;
        precise vec3 color = fresnel.a * environment;
        color *= texture(uCloudTexture, vCloudUv).rgb;
        color += color;
        fragColor = vec4(fma(vec3(litSpecular), uSunColor, color),
                fma(specular, shadow, fresnel.a));
        return;
    }
