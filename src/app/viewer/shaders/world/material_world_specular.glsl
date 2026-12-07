    if (uMaterialMode == 5 || uMaterialMode == 36) {
        // Native PC3/VHigh TDiff_Spec_Nrm TOcc CSpecSoft NoLightV
        // permutation, transcribed from the live ps_2_1 bytecode.
        // Native t0 supplies RGBA together. The selected sampler also owns
        // alpha's mip footprint, irrespective of the depth behind the glass.
        // The native world shader uses implicit lookups with the keeper's
        // anisotropic state, not the vehicle's explicit multi-tap footprint.
        vec4 diffuseTexel = texture(uTexture, materialUv);
        // The TurboRoulette program outputs alpha one, so the alpha test
        // (the night TLight draw: NOTEQUAL 0) never rejects its pixels.
        bool worldAlphaPasses = alphaComparePasses(
                uMaterialMode == 36 ? 1.0 : diffuseTexel.a);
        if ((uMaterialMode == 36 && !worldAlphaPasses) && uNoDiscard == 0) discard;
        if (uMaterialMode == 36) {
            // The installed TurboRoulette sibling replaces the diffuse
            // sample with lerp(rouletteRgb, diffuse, diffuse.a), then forces
            // alpha to one before running the otherwise identical program.
            diffuseTexel.rgb = mix(
                    uTurboRouletteRgb, diffuseTexel.rgb, diffuseTexel.a);
            diffuseTexel.a = 1.0;
        }
        vec4 specularTexel = texture(uSpecularTexture, materialUv);
        vec3 normalLow = vNativeLowNormal;
        vec4 ambientCube = texture(
                uAmbientCubeTexture, d3dCubeDirection(normal));
        vec3 lightGen = uGeneratedLighting && !uWorldSpecularSamplerSkips.x
                ? texture(uPreLightTexture,
                          uHasPreLightMapping ? vPreLightUv : vUv1).rgb
                : vec3(0.0);
        vec3 rawLightGen = lightGen;
        // The captured VHigh vertex shader packs authored UV1 into
        // COLOR0.zw. The pixel shader restores it with the .wz swizzle for
        // this sampler; OpenGL's DDS origin adjustment is already in vUv1.
        vec4 occlusion = uWorldSpecularSamplerSkips.y ? vec4(1.0)
                : texture(uOcclusionTexture, uProjectedSpecular ? vUv : vUv1);
        // DTwkPSkipMap_Clouds compiles the Clouds * 2 modulation out of the
        // single-pass GenPlain permutation. A half sample is its algebraic
        // identity in the shared source-level expressions below.
        vec3 clouds = uSkipCloudTexture || uWorldSpecularSamplerSkips.z ? vec3(0.5)
                : texture(uCloudTexture, vCloudUv).rgb;
        vec3 eyeToPosition = normalize(vWorldPosition - uCameraPosition);
        vec3 reflected = reflect(eyeToPosition, normal);
        vec4 reflectSoftSample = texture(
                uEnvironmentTexture,
                d3dCubeDirection(reflected));
        vec3 color = vec3(0.0);
        vec3 diffuseLighting = vec3(0.0);
        float directionalIntensity = 0.0;
        vec3 reflectSoft = reflectSoftSample.rgb;
        vec3 fresnel = vec3(0.0);
        vec3 softSpecular = vec3(0.0);
        vec3 directionalSpecular = vec3(0.0);
        if (uNativeWarpLighting) {
            // Native TDiff_Spec_Nrm TOcc CSpecSoft NoLightV bytecode:
            // Lighting.rgb is the complete diffuse-light term for this
            // corpus; its alpha and the generated PreLight are not consumed.
            fresnel = texture(
                    uFresnelTexture,
                    vec2(dot(-eyeToPosition, normal),
                         1.0 - specularTexel.a)).rgb;
            fresnel *= clamp((dot(reflected, normalLow) + 0.3) * 4.0,
                             0.0, 1.0);
            softSpecular = fresnel * reflectSoftSample.rgb * specularTexel.rgb;
            directionalIntensity = reflectSoftSample.a * vNativeIsLighted *
                    specularTexel.a;
            directionalSpecular = directionalIntensity * uSunColor *
                    specularTexel.rgb;
            color = 4.0 * occlusion.rgb * diffuseTexel.rgb * clouds +
                    softSpecular + directionalSpecular;
        } else if (uPackedPreLightAD) {
            // Exact installed TDiff_Spec_Nrm TOcc CSpecSoft PC3 packed-Day
            // contract: R modulates ambient/soft reflection and G modulates
            // directional light. Neither channel is an RGB color component.
            if (uGeneratedLighting && !uWorldSpecularSamplerSkips.x) {
                lightGen.rg = lightGen.rg * uLightGenScaleTrans.xy +
                        uLightGenScaleTrans.wz;
            } else {
                lightGen.rg = vec2(1.0);
            }
            float authoredOcclusion = occlusion.r;
            float sunNdotL = max(
                    dot(normal, normalize(uSunDirection)), 0.0);
            vec3 directionalDiffuse = sunNdotL * shadowDiffuseFor(normal) *
                    uSunColor * vNativeIsLighted;
            // The native day program uses generated directional visibility
            // only when DGbxPDefinedPC3_Shadow is absent, not in addition to it.
            if (!uReceivesShadows)
                directionalDiffuse *= lightGen.g;
            diffuseLighting = clamp(
                    ambientCube.rgb * lightGen.r * authoredOcclusion +
                            directionalDiffuse,
                    0.0, 1.0);

            reflectSoft = reflectSoftSample.rgb * lightGen.r;
            // The native Fresnel resource reverses the archived DDS rows.
            // Match its Specular.a lookup in our unflipped DDS upload.
            fresnel = texture(
                    uFresnelTexture,
                    vec2(dot(-eyeToPosition, normal), 1.0 - specularTexel.a)).rgb;
            fresnel *= clamp((dot(reflected, normalLow) + 0.3) * 4.0,
                             0.0, 1.0);
            softSpecular = fresnel * reflectSoft * specularTexel.rgb;
            float softIntensity = dot(
                    softSpecular, vec3(0.57735026919));

            directionalIntensity = reflectSoftSample.a *
                    vNativeIsLighted * shadowSpecularFor(normal) *
                    specularTexel.a * lightGen.g;
            directionalSpecular = directionalIntensity * uSunColor *
                    specularTexel.rgb;

            color = diffuseLighting * diffuseTexel.rgb * clouds * 2.0;
            color *= 1.0 - 0.5 * softIntensity;
            color += softSpecular;
            color *= 1.0 - 0.3 * directionalIntensity;
            color += directionalSpecular;
        } else {
            // Full-RGB generated-light permutation, used by the native RGB
            // light-map caches (for example Stadium Sunset).
            diffuseLighting =
                    (ambientCube.rgb + lightGen) * occlusion.a + occlusion.rgb;
            color = diffuseLighting * diffuseTexel.rgb * clouds * 2.0;
            fresnel = texture(
                    uFresnelTexture,
                    vec2(dot(-eyeToPosition, normal),
                         1.0 - specularTexel.a)).rgb;
            fresnel *= clamp((dot(reflected, normalLow) + 0.3) * 4.0,
                             0.0, 1.0);
            softSpecular =
                    fresnel * reflectSoftSample.rgb * specularTexel.rgb;
            directionalIntensity = reflectSoftSample.a * vNativeIsLighted *
                    specularTexel.a;
            directionalSpecular = directionalIntensity * uSunColor *
                    specularTexel.rgb;
            color += softSpecular *
                    clamp(lightGen * 2.5 + 0.1, 0.0, 1.0);
            color += directionalSpecular *
                    clamp(lightGen * 2.5 + 0.2, 0.0, 1.0);
        }

        // Native PS7306 finishes its implicit samples and color computation
        // before fixed-function alpha rejection. Keep those helper lanes alive.
        if ((uMaterialMode == 5 && !worldAlphaPasses) && uNoDiscard == 0) discard;

        if (uMaterialDebugMode == 1) {
            fragColor = vec4(diffuseTexel.rgb, 1.0);
            return;
        }
        if (uMaterialDebugMode == 2) {
            fragColor = vec4(lightGen, 1.0);
            return;
        }
        if (uMaterialDebugMode == 3) {
            fragColor = occlusion;
            return;
        }
        if (uMaterialDebugMode == 4) {
            fragColor = vec4(ambientCube.rgb, 1.0);
            return;
        }
        if (uMaterialDebugMode == 5) {
            fragColor = vec4(diffuseLighting, 1.0);
            return;
        }
        if (uMaterialDebugMode == 6) {
            fragColor = vec4(vPreLightUv, 0.0, 1.0);
            return;
        }
        if (uMaterialDebugMode == 7) {
            fragColor = vec4(clouds, 1.0);
            return;
        }
        if (uMaterialDebugMode == 8) {
            fragColor = vec4(ambientCube.rgb + lightGen, 1.0);
            return;
        }
        if (uMaterialDebugMode == 9) {
            fragColor = vec4(occlusion.rgb, 1.0);
            return;
        }
        if (uMaterialDebugMode == 10) {
            fragColor = vec4(diffuseLighting * diffuseTexel.rgb, 1.0);
            return;
        }
        if (uMaterialDebugMode == 11) {
            fragColor = vec4(vec3(directionalIntensity), 1.0);
            return;
        }
        if (uMaterialDebugMode == 12) {
            fragColor = vec4(reflectSoft.rgb, 1.0);
            return;
        }
        if (uMaterialDebugMode == 13) {
            fragColor = vec4(fresnel, 1.0);
            return;
        }
        if (uMaterialDebugMode == 14) {
            fragColor = vec4(softSpecular, 1.0);
            return;
        }
        if (uMaterialDebugMode == 15) {
            fragColor = vec4(directionalSpecular, 1.0);
            return;
        }
        if (uMaterialDebugMode == 16) {
            fragColor = vec4(specularTexel.rgb, 1.0);
            return;
        }
        if (uMaterialDebugMode == 17) {
            fragColor = vec4(vec3(occlusion.a), 1.0);
            return;
        }
        if (uMaterialDebugMode == 18) {
            fragColor = vec4(vec3(vNativeIsLighted), 1.0);
            return;
        }
        if (uMaterialDebugMode == 19) {
            fragColor = vec4(dot(-eyeToPosition, normal),
                             specularTexel.a, 0.0, 1.0);
            return;
        }
        if (uMaterialDebugMode == 20) {
            fragColor = vec4(vec3(clamp(
                    (dot(reflected, normalLow) + 0.3) * 4.0,
                    0.0, 1.0)), 1.0);
            return;
        }
        if (uMaterialDebugMode == 21) {
            fragColor = texture(uNormalTexture, materialUv);
            return;
        }
        if (uMaterialDebugMode == 22) {
            fragColor = vec4(materialUv, 0.0, 1.0);
            return;
        }
        if (uMaterialDebugMode == 23) {
            fragColor = vec4(normal * 0.5 + 0.5, 1.0);
            return;
        }
        if (uMaterialDebugMode == 24) {
            fragColor = vec4(normalize(normalLow) * 0.5 + 0.5, 1.0);
            return;
        }
        if (uMaterialDebugMode == 25) {
            fragColor = vec4(rawLightGen, 1.0);
            return;
        }
        fragColor = vec4(color, diffuseTexel.a);
        return;
    }
    if (uMaterialMode == 62) {
        // PT Diff Spec Nrm Occ + TDiff_Spec_Nrm TLight, SkipMap_Occlusion:
        // all three surface maps use generated world-XZ; authored UV0 is
        // exclusively RGB prelight. No authored Lighting bitmap is sampled.
        vec4 diffuse = texture(uTexture, vGrassBlend1Uv);
        if ((!alphaComparePasses(diffuse.a)) && uNoDiscard == 0) discard;
        vec4 specular = texture(uSpecularTexture, vGrassBlend1Uv);
        vec3 lightGen = texture(uPreLightTexture,
                uHasPreLightMapping ? vPreLightUv : vUv).rgb;
        vec3 ambient = texture(uAmbientCubeTexture, d3dCubeDirection(normal)).rgb;
        vec3 eyeToPosition = normalize(vWorldPosition - uCameraPosition);
        vec3 reflected = reflect(eyeToPosition, normal);
        vec4 reflection = texture(uEnvironmentTexture, d3dCubeDirection(reflected));
        vec3 fresnel = texture(uFresnelTexture,
                vec2(dot(-eyeToPosition, normal), 1.0 - specular.a)).rgb;
        fresnel *= clamp((dot(reflected, vNativeLowNormal) + 0.3) * 4.0, 0.0, 1.0);
        vec3 softSpecular = fresnel * reflection.rgb * specular.rgb;
        vec3 directSpecular = reflection.a * vNativeIsLighted * specular.a *
                uSunColor * specular.rgb;
        vec3 color = diffuse.rgb * (ambient + lightGen);
        if (!uSkipCloudTexture) color *= texture(uCloudTexture, vCloudUv).rgb * 2.0;
        color += softSpecular * clamp(0.1 + 2.5 * lightGen, 0.0, 1.0);
        color += directSpecular * clamp(0.2 + 2.5 * lightGen, 0.0, 1.0);
        fragColor = vec4(color, diffuse.a);
        return;
    }
    if (uMaterialMode == 61) {
        // Installed TDiff_Light TSpec_Nrm CSpecSoft PC3: RGB lighting on
        // UV0, separate specular/AGB normal maps on UV1, RGB prelight on UV2.
        // Unlike TDiff_Spec_Nrm TLight, neither specular term is attenuated
        // by the generated light or by the packed-AD energy scaling.
        vec4 diffuseTexel = texture(uTexture, vUv);
        vec4 specularTexel = texture(uSpecularTexture, vUv1);
        vec4 lighting = texture(uLightingTexture, vUv);
        vec3 lightGen = texture(uPreLightTexture,
                uHasPreLightMapping ? vPreLightUv : vUv1).rgb;
        vec3 ambient = texture(
                uAmbientCubeTexture, d3dCubeDirection(normal)).rgb;
        vec3 diffuseLighting = (ambient + lightGen) * lighting.a + lighting.rgb;
        vec3 eyeToPosition = normalize(vWorldPosition - uCameraPosition);
        vec3 reflected = reflect(eyeToPosition, normal);
        vec4 reflection = texture(
                uEnvironmentTexture, d3dCubeDirection(reflected));
        vec3 fresnel = texture(uFresnelTexture,
                vec2(dot(-eyeToPosition, normal), 1.0 - specularTexel.a)).rgb;
        fresnel *= clamp((dot(reflected, vNativeLowNormal) + 0.3) * 4.0,
                         0.0, 1.0);
        vec3 softSpecular = fresnel * reflection.rgb * specularTexel.rgb;
        float directIntensity = reflection.a * vNativeIsLighted * specularTexel.a;
        vec3 directSpecular = directIntensity * uSunColor * specularTexel.rgb;
        vec3 color = diffuseTexel.rgb * diffuseLighting;
        if (!uSkipCloudTexture) {
            color *= texture(uCloudTexture, vCloudUv).rgb * 2.0;
        }
        fragColor = vec4(color + softSpecular + directSpecular, diffuseTexel.a);
        return;
    }
    if (uMaterialMode == 52 || uMaterialMode == 53) {
        // Techno2 TDiff_Occ / PDiff_Spec_Nrm CSpecSoft PC3, transcribed from
        // the installed shared TDiff_Spec_Nrm TOcc pixel program. TDiff uses
        // UV0 for diffuse/occlusion and UV1 for specular/normal; PDiff shares
        // the generated diffuse address with its specular and normal maps.
        vec2 diffuseUv = uMaterialMode == 53 ? vGrassBlend1Uv : vUv;
        vec2 detailUv = uMaterialMode == 52 ? vUv1 : vGrassBlend1Uv;
        vec4 diffuseTexel = texture(uTexture, diffuseUv);
        vec4 specularTexel = texture(uSpecularTexture, detailUv);
        float occlusion = uMaterialMode == 52
                ? texture(uOcclusionTexture, vUv).r : 1.0;
        vec3 lightGen = texture(
                uPreLightTexture,
                uHasPreLightMapping ? vPreLightUv : vUv1).rgb;
        lightGen.rg = lightGen.rg * uLightGenScaleTrans.xy +
                uLightGenScaleTrans.wz;

        vec4 ambient = texture(
                uAmbientCubeTexture, d3dCubeDirection(normal));
        ambient.a = max(
                dot(normal, normalize(uSunDirection)), 0.0);
        vec3 directional = ambient.a * shadowDiffuseFor(normal) *
                uSunColor * vNativeIsLighted;
        if (!uReceivesShadows) directional *= lightGen.g;
        vec3 diffuseLighting = clamp(
                ambient.rgb * lightGen.r * occlusion + directional,
                0.0, 1.0);

        vec3 eyeToPosition = normalize(vWorldPosition - uCameraPosition);
        vec3 reflected = reflect(eyeToPosition, normal);
        vec4 reflectSoftSample = texture(
                uEnvironmentTexture, d3dCubeDirection(reflected));
        vec3 reflectSoft = reflectSoftSample.rgb * lightGen.r;
        vec3 fresnel = texture(
                uFresnelTexture,
                vec2(dot(-eyeToPosition, normal), 1.0 - specularTexel.a)).rgb;
        fresnel *= clamp(
                (dot(reflected, vNativeLowNormal) + 0.3) * 4.0,
                0.0, 1.0);
        vec3 softSpecular = fresnel * reflectSoft * specularTexel.rgb;
        float softIntensity = dot(
                softSpecular, vec3(0.57735026919));

        float specularIntensity = reflectSoftSample.a *
                vNativeIsLighted * shadowSpecularFor(normal) *
                specularTexel.a * lightGen.g;
        vec3 directionalSpecular = specularIntensity * uSunColor *
                specularTexel.rgb;

        vec3 clouds = uSkipCloudTexture ? vec3(0.5)
                : texture(uCloudTexture, vCloudUv).rgb;
        vec3 color = diffuseLighting * diffuseTexel.rgb * clouds * 2.0;
        color *= 1.0 - 0.5 * softIntensity;
        color += softSpecular;
        color *= 1.0 - 0.3 * specularIntensity;
        color += directionalSpecular;
        fragColor = vec4(color, diffuseTexel.a);
        return;
    }
    if (uMaterialMode == 37) {
        // Installed Tween TDiff_Spec CSpecSoft PC3 program. Unlike the
        // common Techno2 road shader, this path has no normal, occlusion, or
        // prelight textures; POSITION1/NORMAL1 supply the authored morph.
        vec4 diffuseTexel = texture(uTexture, vUv);
        vec4 specularTexel = texture(uSpecularTexture, vUv);
        vec3 normal = normalize(vWorldNormal);
        vec3 normalLow = normalize(vNativeLowNormal);
        float isLighted = vNativeIsLighted;
        vec4 ambient = texture(
                uAmbientCubeTexture, d3dCubeDirection(normal));
        float shadowDiffuse = shadowDiffuseFor(normal);
        float directionalDiffuse = max(
                dot(normal, normalize(uSunDirection)), 0.0);
        vec3 diffuseLighting = clamp(
                ambient.rgb + directionalDiffuse * shadowDiffuse * uSunColor *
                        isLighted,
                0.0, 1.0);

        vec3 eyeToPosition = normalize(vWorldPosition - uCameraPosition);
        vec3 reflected = reflect(eyeToPosition, normal);
        vec3 reflectSoft = texture(
                uEnvironmentTexture, d3dCubeDirection(reflected)).rgb;
        // Native samples the vertically reversed FresnelSpec resource. The
        // viewer keeps its DDS rows, so convert the generated V coordinate
        // just as the vertex path converts authored texture coordinates.
        vec3 fresnel = texture(
                uFresnelTexture,
                vec2(dot(-eyeToPosition, normal), 1.0 - specularTexel.a)).rgb;
        fresnel *= clamp((dot(reflected, normalLow) + 0.3) * 4.0,
                         0.0, 1.0);
        vec3 softSpecular = fresnel * reflectSoft * specularTexel.rgb;

        float shadowSpecular = shadowSpecularFor(normal);
        float specularIntensity = pow(max(
                dot(reflected, normalize(uSunDirection)), 0.0), 20.0) *
                isLighted * shadowSpecular * specularTexel.a;
        vec3 directionalSpecular = specularIntensity * uSunColor *
                specularTexel.rgb;

        vec3 color = diffuseLighting * diffuseTexel.rgb *
                texture(uCloudTexture, vCloudUv).rgb * 2.0;
        float softIntensity = dot(
                softSpecular, vec3(0.57735026919));
        color *= 1.0 - 0.5 * softIntensity;
        color += softSpecular;
        color *= 1.0 - 0.3 * specularIntensity;
        color += directionalSpecular;
        fragColor = vec4(color, diffuseTexel.a);
        return;
    }
    vec3 sun = normalize(uSunDirection);
    float diffuse = max(dot(normal, sun), 0.0);
    float visibility = shadowDiffuseFor(normal);
    vec3 localLighting = vec3(0.0);
    for (int lightIndex = 0; lightIndex < 32; ++lightIndex) {
        if (lightIndex >= uLocalLightCount) {
            break;
        }
        vec3 toLight = uLocalLightPositionInvCosRange[lightIndex].xyz -
                       vWorldPosition;
        float distanceSquared = dot(toLight, toLight);
        float inverseDistance = inversesqrt(max(distanceSquared, 1e-8));
        vec3 eye = toLight * inverseDistance;
        float attenuation = max(
                0.0, 1.0 - distanceSquared *
                        uLocalLightColorInvRadius2[lightIndex].w);
        float cone = 1.0;
        if (uLocalLightIsSpot[lightIndex] != 0) {
            float eyeDotDirection = dot(
                    eye, -uLocalLightDirectionCosOuter[lightIndex].xyz);
            cone = pow(clamp(
                    (eyeDotDirection -
                     uLocalLightDirectionCosOuter[lightIndex].w) *
                            uLocalLightPositionInvCosRange[lightIndex].w,
                    0.0, 1.0),
                    uLocalLightFalloff[lightIndex]);
        }
        localLighting += max(dot(normal, eye), 0.0) * attenuation * cone *
                uLocalLightColorInvRadius2[lightIndex].rgb;
    }
