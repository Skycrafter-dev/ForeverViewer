    // The vertex stage already converts authored UVs for the raw DDS rows.
    vec2 materialUv = uProjectedSpecular ? vGrassBlend1Uv : vUv;
    vec3 normal = normalize(uWorldSpecularSamplerSkips.w
            ? vNativeLowNormal : vWorldNormal);
    if (uHasNormalTexture && !uWorldSpecularSamplerSkips.w) {
        vec2 normalUv = (uMaterialMode == 53 || uMaterialMode == 62) ? vGrassBlend1Uv :
                ((uMaterialMode == 52 || uMaterialMode == 61)
                ? vUv1 : materialUv);
        vec4 encodedNormal = texture(uNormalTexture, normalUv);
        if (uMaterialMode == 5 || uMaterialMode == 36 ||
            uMaterialMode == 52 || uMaterialMode == 53 || uMaterialMode == 61 ||
            uMaterialMode == 62) {
            vec3 tangentNormal =
                    vec3(encodedNormal.a, encodedNormal.g, encodedNormal.b) *
                            2.0 - vec3(0.996078432);
            if (uMaterialMode == 53 || uMaterialMode == 62 || uProjectedSpecular) {
                // The PDiff vertex permutation authors a fixed world-space
                // tangent frame (+X, -Z, transformed low normal).
                normal = normalize(mat3(
                        vec3(1.0, 0.0, 0.0),
                        vec3(0.0, 0.0, -1.0),
                        vWorldNormal) * tangentNormal);
            } else {
                // The captured VS passes the archived T/B/N rows straight to
                // the PS; only the resulting mapped normal is normalized.
                normal = normalize(
                        mat3(vWorldTangent, vWorldBinormal, vWorldNormal) *
                        tangentNormal);
            }
        } else {
            vec3 tangent = normalize(vWorldTangent -
                                     normal * dot(normal, vWorldTangent));
            vec3 bitangent = length(vWorldBinormal) > 0.0001
                    ? normalize(vWorldBinormal)
                    : normalize(cross(normal, tangent)) * vTangentSign;
            normal = normalize(mat3(tangent, bitangent, normal) *
                               (encodedNormal.xyz * 2.0 - 1.0));
        }
    }
    if (uMaterialMode >= 6 && uMaterialMode <= 8) {
        // The installed vehicle programs deliberately pass the interpolated
        // world normal through without renormalizing it before reflect().
        // The reflected vector itself is normalized afterwards.
        vec3 vehicleNormal = vWorldNormal;
        vec3 eyeToPosition = vWorldPosition - uCameraPosition;
        vec3 viewRay = normalize(eyeToPosition);
        vec3 reflection = normalize(reflect(
                eyeToPosition, vehicleNormal));
        vec3 targetDirection = normalize(
                uVehicleHemiPosition - uCameraPosition);
        float reflectionInEyeZ = dot(reflection, targetDirection);
        vec4 hemiSpec = vehicleHemiSpec(reflection);
        vec3 clouds = uSkipCloudTexture ? vec3(0.5) :
                (uHasCloudTexture
                 ? texture(uCloudTexture, vCloudUv).rgb : vec3(1.0));
        vec3 lightFromMap = uHasLightFromMap
                ? texture(uLightFromMapTexture, vLightFromMapUv).rgb
                : vec3(1.0);
        vec2 dayLightFromMap = uHasLightFromMap
                ? lightFromMap.rg *
                          uVehicleLightFromMapScaleAdTransDa.xy +
                          uVehicleLightFromMapScaleAdTransDa.wz
                : vec2(1.0);
        // The day PC3 permutation consumes the directional shadow buffer;
        // the night RGB-light permutation omits that generator. Native day
        // DirIntens selects ShadowDiffus instead of LightFromMap.g, not the
        // product of those two visibility estimates.
        bool hasDirectionalShadow = !uVehicleRgbLightFromMap && uReceivesShadows;
        float shadowSpecular = hasDirectionalShadow
                ? shadowSpecularFor(vehicleNormal) : 1.0;
        float shadowDiffuse = clamp(0.15 + 0.85 * shadowSpecular, 0.0, 1.0);
        float dayDirectionalIntensity = hasDirectionalShadow
                ? shadowDiffuse : dayLightFromMap.y;
        vec3 diffuseLighting = mix(
                vVehicleLocalLighting, vVehicleDiffuseLighting,
                shadowDiffuse);
        vec3 ambientLighting;
        if (uVehicleRgbLightFromMap) {
            diffuseLighting *= lightFromMap;
            ambientLighting = uMaterialMode == 6
                    ? uAmbientColor
                    : uAmbientColor *
                            (0.5 + 0.5 * clamp(lightFromMap, 0.0, 1.0));
        } else {
            // Native day permutations remap the scalar ambient/directional
            // channels with GbxLightFromMap_ScaleAD_TransDA before using
            // them. The packed order is scaleA, scaleD, transD, transA.
            diffuseLighting = vVehicleDiffuseLighting * dayDirectionalIntensity;
            ambientLighting = uAmbientColor * dayLightFromMap.x;
        }
        if (uMaterialMode == 6) {
            vec4 diffuseGloss = vehicleApplyDirt(
                    sampleVehicleDiffuseGloss(materialUv));
            // CarDetailsMultiSpecPC3 attenuates SpecSparkles with the day
            // DirIntens value. CarDetailsNightMultiSpecPC3 leaves it
            // unshadowed, modulates the lit result by clouds, then adds the
            // separate details self-illumination map.
            float sparkleVisibility = uVehicleRgbLightFromMap
                    ? 1.0 : dayDirectionalIntensity;
            vec3 color =
                    (diffuseGloss.rgb *
                             (ambientLighting + diffuseLighting) +
                     diffuseGloss.a * hemiSpec.rgb * sparkleVisibility) *
                    (2.0 * clouds);
            if (uVehicleRgbLightFromMap && uHasSelfIllumTexture) {
                color += texture(uSelfIllumTexture, materialUv).rgb;
            }
            if (uMaterialDebugMode == 1) {
                fragColor = vec4(diffuseGloss.rgb, 1.0);
                return;
            }
            if (uMaterialDebugMode == 2) {
                fragColor = vec4(vec3(diffuseGloss.a), 1.0);
                return;
            }
            if (uMaterialDebugMode == 3) {
                fragColor = vec4(lightFromMap, 1.0);
                return;
            }
            if (uMaterialDebugMode == 4) {
                fragColor = vec4(vVehicleDiffuseLighting, 1.0);
                return;
            }
            if (uMaterialDebugMode == 5) {
                fragColor = vec4(ambientLighting, 1.0);
                return;
            }
            if (uMaterialDebugMode == 6) {
                fragColor = vec4(vWorldNormal * 0.5 + 0.5, 1.0);
                return;
            }
            if (uMaterialDebugMode == 7) {
                fragColor = hemiSpec;
                return;
            }
            if (uMaterialDebugMode == 8) {
                fragColor = vec4(clouds, 1.0);
                return;
            }
            if (uMaterialDebugMode == 10) {
                fragColor = vec4(vec3(shadowDiffuse), 1.0);
                return;
            }
            if (uMaterialDebugMode == 12) {
                fragColor = vec4(vec3(hemiSpec.a), 1.0);
                return;
            }
            if (uMaterialDebugMode == 13) {
                vec3 debugHemiDirection = normalize(
                        uWorldToHemi * normalize(reflection));
                fragColor = vec4(texture(
                        uCubeInvHemiTexture, debugHemiDirection).rg,
                        0.0, 1.0);
                return;
            }
            if (uMaterialDebugMode == 14) {
                fragColor = vec4(vWorldNormal * 0.5 + 0.5, 1.0);
                return;
            }
            if (uMaterialDebugMode == 15) {
                fragColor = vec4(materialUv, 0.0, 1.0);
                return;
            }
            fragColor = vec4(color, 0.0);
            return;
        }
        if (uMaterialMode == 7) {
            vec4 diffuseGloss = vehicleApplyDirt(
                    texture(uTexture, materialUv));
            vec3 cloudSample = uSkipCloudTexture ? vec3(0.5) :
                    (uHasCloudTexture
                     ? texture(uCloudTexture, vCloudUv).rgb : vec3(0.5));
            vec4 environment = texture(
                    uEnvironmentTexture, d3dCubeDirection(reflection));
            if (!uVehicleRgbLightFromMap) {
                environment *= dayLightFromMap.x;
            }
            // Native stage 5 is ClampEdge and HLSL replicates the signed
            // scalar. Leave address clamping to the sampler so implicit
            // derivatives retain the native lookup footprint.
            vec2 fresnelUv = vec2(
                    reflectionInEyeZ, 1.0 - reflectionInEyeZ);
            vec4 fresnelSample = textureLod(
                    uFresnelTexture, fresnelUv,
                    d3dIsotropicLod(uFresnelTexture, fresnelUv));
            float gloss = clamp(2.0 * diffuseGloss.a, 0.0, 1.0);
            float metal = clamp(2.0 * diffuseGloss.a - 1.0, 0.0, 1.0);
            // The night permutation applies its RGB map in the branch above.
            // The day permutation instead shares the remapped scalar ambient
            // and directional channels with CarDetailsMultiSpecPC3.
            vec3 skinDiffuse = diffuseLighting;
            vec3 skinAmbient = ambientLighting;
            float skinDaySpecular = uVehicleRgbLightFromMap
                    ? 1.0 : dayDirectionalIntensity;
            float fresnel = fresnelSample.r * gloss;
            float lightFresnel = fresnel *
                    (1.0 - skinDiffuse.r) * environment.a;
            vec3 lighting = skinAmbient +
                    skinDiffuse * (1.0 - metal);
            vec3 color = diffuseGloss.rgb *
                    (1.0 - lightFresnel) * lighting;
            color += diffuseGloss.rgb * metal * hemiSpec.rgb *
                    shadowDiffuse * skinDaySpecular;
            color += fresnel * environment.rgb;
            color += gloss * (2.0 * hemiSpec.rgb * hemiSpec.a) *
                    shadowSpecular * skinDaySpecular;
            color *= 2.0 * cloudSample;
            if (uMaterialDebugMode == 1) {
                fragColor = vec4(diffuseGloss.rgb, 1.0);
                return;
            }
            if (uMaterialDebugMode == 2) {
                fragColor = vec4(vec3(diffuseGloss.a), 1.0);
                return;
            }
            if (uMaterialDebugMode == 3) {
                fragColor = vec4(lightFromMap, 1.0);
                return;
            }
            if (uMaterialDebugMode == 4) {
                fragColor = vec4(vVehicleDiffuseLighting, 1.0);
                return;
            }
            if (uMaterialDebugMode == 5) {
                fragColor = vec4(ambientLighting, 1.0);
                return;
            }
            if (uMaterialDebugMode == 6) {
                fragColor = vec4(environment.rgb, 1.0);
                return;
            }
            if (uMaterialDebugMode == 7) {
                fragColor = hemiSpec;
                return;
            }
            if (uMaterialDebugMode == 8) {
                fragColor = vec4(clouds, 1.0);
                return;
            }
            if (uMaterialDebugMode == 9) {
                fragColor = vec4(color, 1.0);
                return;
            }
            if (uMaterialDebugMode == 10) {
                fragColor = vec4(vec3(shadowDiffuse), 1.0);
                return;
            }
            if (uMaterialDebugMode == 11) {
                fragColor = vec4(vec3(fresnel), 1.0);
                return;
            }
            if (uMaterialDebugMode == 12) {
                fragColor = vec4(vec3(hemiSpec.a), 1.0);
                return;
            }
            if (uMaterialDebugMode == 13) {
                vec3 debugHemiDirection = normalize(
                        uWorldToHemi * normalize(reflection));
                fragColor = vec4(texture(
                        uCubeInvHemiTexture, debugHemiDirection).rg,
                        0.0, 1.0);
                return;
            }
            if (uMaterialDebugMode == 14) {
                fragColor = vec4(vWorldNormal * 0.5 + 0.5, 1.0);
                return;
            }
            if (uMaterialDebugMode == 15) {
                fragColor = vec4(materialUv, 0.0, 1.0);
                return;
            }
            if (uMaterialDebugMode == 16) {
                vec3 debugHemiDirection = normalize(
                        uWorldToHemi * normalize(reflection));
                fragColor = vec4(debugHemiDirection * 0.5 + 0.5, 1.0);
                return;
            }
            if (uMaterialDebugMode == 17) {
                fragColor = vec4(reflection * 0.5 + 0.5, 1.0);
                return;
            }
            if (uMaterialDebugMode == 18) {
                fragColor = vec4(viewRay * 0.5 + 0.5, 1.0);
                return;
            }
            if (uMaterialDebugMode == 19) {
                fragColor = texture(
                        uEnvironmentTexture, d3dCubeDirection(reflection));
                return;
            }
            fragColor = vec4(color, 0.0);
            return;
        }
        if (uVehicleGlassPass == 1) {
            // GlassMultiSpecPC3 uses the interpolated, unnormalized vehicle
            // normal for this lookup and replicates the scalar into both
            // coordinates. Unlike the reflection pass' Fresnel resource,
            // this DDS is already oriented for OpenGL's V convention.
            float normalView = dot(vehicleNormal, -viewRay);
            float fresnel = texture(
                    uFresnelTexture,
                    vec2(normalView)).r;
            vec4 translucent = uHasTranslucentTexture
                    ? texture(uTranslucentTexture, materialUv)
                    : vec4(0.0);
            fragColor = translucent * fresnel;
            fragColor.rgb *= 2.0 * clouds;
            return;
        }
        vec4 environment = texture(
                uEnvironmentTexture, d3dCubeDirection(reflection));
        // GlassReflectionMultiSpecPC3 applies the captured
        // GbxHemiWorldToEye matrix to the normalized reflection, replicates
        // its z component, and samples the vertical 1x128 Fresnel resource.
        float nativeGlassEyeZ = normalize(
                uWorldToHemi * reflection).z;
        float fresnel = texture(
                uFresnelTexture,
                vec2(nativeGlassEyeZ)).r;
        vec3 reflectionSum = fresnel * environment.rgb;
        reflectionSum += hemiSpec.rgb * hemiSpec.a;
        if (!uVehicleRgbLightFromMap) {
            reflectionSum *= dayLightFromMap.x;
        }
        fragColor = vec4(reflectionSum, 0.0);
        return;
    }
