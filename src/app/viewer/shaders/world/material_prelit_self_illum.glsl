    if (uMaterialMode >= 1 && uMaterialMode <= 3) {
        vec3 blend1 = texture(uTexture, vGrassBlend1Uv).rgb;
        vec3 blend2 = texture(uBlend2Texture, vGrassBlend2Uv).rgb;
        float blendWeight = texture(
                uBlendMaskTexture, vGrassBlendMaskUv).r;
        vec3 grass = mix(blend1, blend2, blendWeight);
        vec3 grassNormal = normalize(vWorldNormal);
        float shadowDiffuse = shadowDiffuseFor(grassNormal);
        float directional = max(
                dot(grassNormal, normalize(uSunDirection)), 0.0) *
                shadowDiffuse;
        vec3 prelight;
        if (uMaterialMode == 1 && uGrassLightMap) {
            // Diff Diff A Light X2 Grass: Blend * Lighting * 2 on TEXCOORD0
            // (the occlusion slot holds the Lighting bitmap).
            prelight = 2.0 * texture(uOcclusionTexture, vUv).rgb;
        } else if (uMaterialMode == 1) {
            // Grass TOcc NoLightGenP: MapOcclusion (the material's Occlusion
            // bitmap) on TEXCOORD0, its red channel. The vertex program
            // passes the ambient (COLOR0) and the clamped ambient plus sun
            // term (COLOR1); the pixel program blends them by the remapped
            // shadow mask, lerp(COLOR0, COLOR1, sat(0.85 s + 0.15)).
            vec3 sunLit = clamp(uAmbientColor + uSunColor * max(
                    dot(grassNormal, normalize(uSunDirection)), 0.0),
                    0.0, 1.0);
            prelight = mix(uAmbientColor, sunLit, shadowDiffuse) *
                    texture(uOcclusionTexture, vUv).r;
        } else if (uMaterialMode == 3) {
            vec2 prelightUv = uGeneratedLighting && uHasPreLightMapping
                    ? vPreLightUv : vUv1;
            vec3 lightGen = texture(uPreLightTexture, prelightUv).rgb;
            lightGen = decodeTerrainPreLightRgb(lightGen,
                    vWorldDirectionalPrelight, shadowDiffuse, 0.2);
            prelight = lightGen * texture(uOcclusionTexture, vUv).r;
        } else {
            if (uGeneratedLighting) {
                vec2 prelightUv = uHasPreLightMapping
                        ? vPreLightUv : vec2(vUv.x, 1.0 - vUv.y);
                vec3 lightGen = texture(uPreLightTexture, prelightUv).rgb;
                lightGen = decodeTerrainPreLightRgb(lightGen,
                        vWorldDirectionalPrelight, shadowDiffuse, 0.2);
                prelight = lightGen;
            } else {
                prelight = clamp(
                        uAmbientColor + uSunColor * directional,
                        0.0, 1.0);
            }
        }
        // DTwkPSkipMap_Clouds removes the authored Clouds * 2 term.
        // The shared grass scale includes that factor of two.
        vec3 clouds = uSkipCloudTexture ? vec3(0.5)
                : texture(uCloudTexture, vCloudUv).rgb;
        vec3 stripe = texture(uStripeTexture, vGrassStripeUv).rgb;
        vec3 toEye = normalize(uCameraPosition - vWorldPosition);
        float fresnelCoordinate = toEye.y;
        vec3 fresnel = texture(
                uFresnelTexture, vec2(fresnelCoordinate)).rgb;
        fragColor = vec4(grass * prelight * clouds * stripe * fresnel *
                                 uGrassLightingScale,
                         1.0);
        return;
    }
    if (uMaterialMode == 4) {
        vec4 advert = texture(uTexture, vUv);
        // Native t1 selects the 4x D3D sampler independently of point-filtered
        // Advert. Use the retained D3D footprint rather than GL's kernel.
        vec4 mask = uWorldTextureAnisotropic.y
                ? sampleD3dAnisotropic(uMaskTexture, vUv1)
                : texture(uMaskTexture, vUv1);
        // Single-pass GenPlain moods bind a neutral Clouds resource after
        // DTwkPSkipMap_Clouds removes the authored bitmap sampler.
        vec3 clouds = uSkipCloudTexture ? vec3(127.0 / 255.0)
                : texture(uCloudTexture, vCloudUv).rgb;
        // StadiumWarpScreen8x1 composes TSelfI/TDiffA, Clouds, and PX2,
        // then applies the common ShadowDiffus term to the complete result.
        // The Sunset/Night RGB light-map context and other Advert/Mask
        // materials use the same base stages without directional shadow.
        float shadowDiffuse = uNativeWarpScreenShadow
                ? shadowDiffuseFor(vec3(0.0, 1.0, 0.0)) : 1.0;
        fragColor = vec4(
                mix(advert.rgb, mask.rgb, mask.a) * clouds *
                        shadowDiffuse * 2.0,
                1.0);
        return;
    }
    if (uMaterialMode == 10 || uMaterialMode == 11) {
        // PDiff Fresnel [TDiffA] PX2 PC3. Both permutations use generated
        // world XZ for the ice diffuse map; the TDiffA permutation blends an
        // authored border map over it by that map's alpha.
        vec4 surface = texture(uTexture, vGrassBlend1Uv);
        vec3 toEye = normalize(uCameraPosition - vWorldPosition);
        float fresnelCoordinate =
                1.0 - dot(toEye, normalize(vWorldNormal));
        surface += texture(
                uFresnelTexture, vec2(fresnelCoordinate));
        if (uMaterialMode == 11) {
            vec4 border = texture(uBlend2Texture, vUv);
            surface = mix(surface, border, border.a);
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
        vec3 light = mix(
                ambientPrelight, directionalPrelight, shadowDiffuse);
        vec3 clouds = texture(uCloudTexture, vCloudUv).rgb;
        if (uHeadlightPass) {
            fragColor = vec4(nativeHeadlightLight() * surface.rgb * 2.0 * clouds, 0.0);
            return;
        }
        fragColor = vec4(light * surface.rgb * 2.0 * clouds, 0.0);
        return;
    }
    if (uMaterialMode == 12) {
        // VSelfI PC0 is the untextured fixed-function vertex self-illumination
        // material used by Bay's fluorescent meshes.
        fragColor = vColor;
        return;
    }
    if (uMaterialMode == 21) {
        // TSelfI Add PC0 is a single fixed-function texture stage. The
        // material has additive framebuffer state; its visual supplies no
        // diffuse-color stream, so the stage result is the Glow texture.
        fragColor = texture(uTexture, vUv);
        return;
    }
    if (uMaterialMode == 59) {
        // StadiumStartSign.FuncShader is CFuncShaderLayerUV type 3 with
        // three frames in one column. The native D3D transform selects
        // offsets 2/3, 1/3, and 0; converting both the mesh UV and texture
        // orientation to OpenGL makes those offsets 0, 1/3, and 2/3.
        float frame = floor(3.0 * uMaterialAnimation.x * 0.99999);
        vec2 atlasUv = vec2(
                vUv.x, vUv.y / 3.0 + frame / 3.0);
        fragColor = texture(uTexture, atlasUv);
        return;
    }
    if (uMaterialMode == 39) {
        // PreLight PC3 passes the archived prelit COLOR0 through unchanged,
        // multiplies it by the authored diffuse map, and forces alpha off.
        vec4 diffuse = texture(uTexture, vUv);
        fragColor = vec4(vColor.rgb * diffuse.rgb, 0.0);
        return;
    }
    if (uMaterialMode == 54) {
        // CFuncShaderLayerUV type 3: the archived chunk declares four frames,
        // four columns, and zero explicit rows (one derived row). This is the
        // exact 4x1 transform used by BayShopsSigns' 256x16 atlas.
        float frame = floor(4.0 * uMaterialAnimation.x * 0.99999);
        vec2 atlasUv = vec2(
                vUv.x * 0.25 + frame * 0.25,
                vUv.y);
        vec4 diffuse = texture(uTexture, atlasUv);
        fragColor = vec4(vColor.rgb * diffuse.rgb, 0.0);
        return;
    }
    if (uMaterialMode == 46) {
        // Diff_SelfIA PC3: alpha in the diffuse texture selects between the
        // ordinary prelit result and that same texture as self illumination.
        vec4 diffuseTexel = texture(uTexture, vUv);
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
        if (uHeadlightPass) {
            // The self-illuminated share takes none of the light.
            fragColor = vec4(nativeHeadlightLight() * diffuseTexel.rgb * (1.0 - diffuseTexel.a) *
                                     texture(uCloudTexture, vCloudUv).rgb * 2.0, 0.0);
            return;
        }
        vec3 color = mix(
                light * diffuseTexel.rgb,
                diffuseTexel.rgb,
                diffuseTexel.a);
        color *= texture(uCloudTexture, vCloudUv).rgb * 2.0;
        fragColor = vec4(color, 0.0);
        return;
    }
    if (uMaterialMode == 47) {
        // TSelfI PX2 PC3 has no prelight term: MapDiffuse is modulated only
        // by the common moving cloud-light texture and forces output alpha 0.
        vec4 diffuseTexel = texture(uTexture, vUv);
        fragColor = vec4(
                diffuseTexel.rgb *
                        texture(uCloudTexture, vCloudUv).rgb * 2.0,
                0.0);
        return;
    }
    if (uMaterialMode == 48) {
        // Diff X2 PC3 with the PDiff vertex permutation. GenerateUv 0x0f9004
        // supplies the authored world-XZ address used by MapDiffuse.
        vec4 diffuseTexel = texture(uTexture, vGrassBlend1Uv);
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
        if (uHeadlightPass) {
            fragColor = vec4(nativeHeadlightLight() * diffuseTexel.rgb *
                                     texture(uCloudTexture, vCloudUv).rgb * 2.0, 0.0);
            return;
        }
        fragColor = vec4(
                light * diffuseTexel.rgb *
                        texture(uCloudTexture, vCloudUv).rgb * 2.0,
                0.0);
        return;
    }
    if (uMaterialMode >= 49 && uMaterialMode <= 51) {
        // Installed Stadium SoilGen21 family. Blend maps use the archived
        // generated world-XZ address. Soil/SoilFix use TEXCOORD0; Occlusion
        // uses TEXCOORD0 for SoilGen21 and TEXCOORD1 for the fixed families.
        // PreLightGen uses its independent generated light-map channel.
        vec4 soil;
        if (uMaterialMode == 50) {
            soil = texture(uTexture, vUv);
        } else {
            vec4 blend1 = texture(uTexture, vGrassBlend1Uv);
            vec4 blend2 = texture(uBlend2Texture, vGrassBlend2Uv);
            float blendWeight = texture(
                    uBlendMaskTexture, vGrassBlendMaskUv).r;
            soil = mix(blend1, blend2, blendWeight);
            if (uMaterialMode == 51) {
                vec4 fixedSoil = texture(uStripeTexture, vUv);
                soil = mix(soil, fixedSoil, fixedSoil.a);
            }
        }
        vec2 prelightUv = uGeneratedLighting && uHasPreLightMapping
                ? vPreLightUv : vUv1;
        vec3 light = decodeTerrainPreLightRgb(
                texture(uPreLightTexture, prelightUv).rgb,
                vWorldDirectionalPrelight,
                uPackedPreLightAD ? shadowDiffuseFor(normalize(vWorldNormal)) : 1.0, 0.0);
        float occlusion = uSoilWithoutOcclusion ? 1.0 : texture(uOcclusionTexture,
                uMaterialMode == 49 ? vUv : vUv1).r;
        vec3 clouds = uSkipCloudTexture ? vec3(0.5)
                : texture(uCloudTexture, vCloudUv).rgb;
        fragColor = vec4(light * soil.rgb * occlusion * clouds * 2.0, 1.0);
        return;
    }
    if (uMaterialMode == 40) {
        // IslandBeachFoamPC3 is the archived fixed-function chain:
        // Replace(Foam 1), Add(Foam 3), Modulate(Foam 2),
        // Modulate2X(Clouds), then Modulate(VertexColor).
        vec2 nativeUv = vec2(vUv.x, 1.0 - vUv.y);
        float foam3Phase = mod(uFoamTime, 50.0) / 50.0;
        float foam2Phase = mod(uFoamTime, 30.0) / 30.0;
        vec2 foam3NativeUv = nativeUv * vec2(0.5, 0.25) +
                vec2(0.2, -foam3Phase);
        vec2 foam2NativeUv = nativeUv * vec2(0.5, -0.25) +
                vec2(0.6333333333, -foam2Phase);
        vec4 foam1 = texture(uTexture, vUv);
        vec4 foam3 = texture(
                uBlend2Texture,
                vec2(foam3NativeUv.x, 1.0 - foam3NativeUv.y));
        vec4 foam2 = texture(
                uBlendMaskTexture,
                vec2(foam2NativeUv.x, 1.0 - foam2NativeUv.y));
        vec4 current = clamp(foam1 + foam3, 0.0, 1.0);
        current *= foam2;
        current = clamp(
                current * texture(uStripeTexture, vCloudUv) * 2.0,
                0.0, 1.0);
        fragColor = current * vColor;
        return;
    }
    if (uMaterialMode == 41 || uMaterialMode == 42) {
        // DiffG X2 Spec FCOut Trans (Coast yachts, Bay windows) and CSpecL
        // FCOut, transcribed from their installed PC3 programs.
        vec4 diffuse = texture(uTexture, vUv);
        float gloss = diffuse.a;
        // The native programs reflect about the interpolated normal without
        // normalizing it (its Fresnel dot too).
        vec3 rawNormal = vWorldNormal;
        vec3 normal = normalize(rawNormal);
        vec3 eyeToPosition = normalize(vWorldPosition - uCameraPosition);
        vec3 reflected = reflect(eyeToPosition, rawNormal);
        vec4 environment = texture(
                uEnvironmentTexture, d3dCubeDirection(reflected));
        float fresnelCoordinate =
                1.0 - dot(-eyeToPosition, rawNormal);
        vec4 fresnel = texture(
                uFresnelTexture, vec2(fresnelCoordinate));
        float shadowDiffuse = shadowDiffuseFor(normal);
        float shadowSpecular = shadowSpecularFor(normal);
        float directional = max(
                dot(normal, normalize(uSunDirection)), 0.0);
        vec3 ambientPrelight = vColor.rgb * uAmbientColor;
        vec3 directionalPrelight = vColor.rgb * clamp(
                uAmbientColor + uSunColor * directional, 0.0, 1.0);
        // A static block's vertex light is its generated prelight.
        if (uHasGeneratedPrelight) {
            ambientPrelight = vWorldAmbientPrelight;
            directionalPrelight = vWorldDirectionalPrelight;
        }
        // Both FCOut programs lerp COLOR0 to COLOR1 by the shadow alone:
        // they take no VDepAmbOcc.
        vec3 light = ambientPrelight +
                (directionalPrelight - ambientPrelight) * shadowDiffuse;
        for (int lightIndex = 0; lightIndex < 32; ++lightIndex) {
            if (uHasGeneratedPrelight || lightIndex >= uLocalLightCount) break;
            vec3 toLight;
            float attenuation = localLightAttenuation(
                    lightIndex, vWorldPosition, toLight);
            light += max(dot(normal, toLight), 0.0) * attenuation *
                    uLocalLightColorInvRadius2[lightIndex].rgb;
        }
        vec3 clouds = texture(uCloudTexture, vCloudUv).rgb;
        if (uMaterialMode == 41) {
            vec4 specular;
            if (uSunSpaceParaSphere) {
                // A generated lobe cube, sampled in the sun's frame (its z
                // axis toward the sun) at the vertex reflection vector.
                vec3 lightZ = normalize(uSunDirection);
                vec3 helper = abs(lightZ.y) < 0.999
                        ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
                vec3 lightX = normalize(cross(helper, lightZ));
                vec3 lightY = cross(lightZ, lightX);
                vec3 lobeReflected = reflect(eyeToPosition, normal);
                specular = texture(uParaSphereTexture, d3dCubeDirection(vec3(
                        dot(lobeReflected, lightX), dot(lobeReflected, lightY),
                        dot(lobeReflected, lightZ))));
            } else {
                specular = texture(
                        uParaSphereTexture,
                        -reflect(eyeToPosition, normal));
            }
            float reflectedGloss =
                    (1.0 - gloss) * fresnel.r * environment.a;
            vec4 result = mix(
                    vec4(light, 1.0) * diffuse,
                    environment, reflectedGloss);
            result *= vec4(2.0 * clouds, 2.0);
            result += vec4(uSunColor, 1.0) * specular *
                    (1.0 - gloss) * shadowSpecular;
            result.a = fresnel.r * environment.a + gloss;
            fragColor = result;
        } else {
            // The lobe coordinate is the reflection toward the sun.
            float reflectedDotLight = dot(
                    reflected, normalize(uSunDirection));
            vec4 specular = texture(
                    uSpecularTexture, vec2(reflectedDotLight));
            float reflectedGloss = gloss *
                    (fresnel.r * ((light.r + 1.0) * 0.5) +
                     0.25 * environment.b);
            vec4 result = mix(
                    vec4(light, 1.0) * diffuse,
                    environment, reflectedGloss);
            result *= vec4(2.0 * clouds, 2.0);
            // The generated lobe is one channel, replicated by the native
            // sample.
            result += vec4(uSunColor, 1.0) * specular.r * gloss *
                    shadowSpecular;
            result.a = 0.0;
            fragColor = result;
        }
        return;
    }
    if (uMaterialMode == 43) {
        // SkyPC0/IslandSkyPC1 use the authored dome UV sets. SkyCeiling's
        // bitmap address applies its archived affine transform; Panorama
        // then applies the archived BlendAlpha stage.
        vec2 nativeUv = vec2(vUv.x, 1.0 - vUv.y);
        vec3 generatedUv = vec3(nativeUv, 1.0);
        vec2 cloudNativeUv = vec2(
                dot(generatedUv, uSkyGradientU),
                dot(generatedUv, uSkyGradientV));
        vec4 clouds = texture(
                uTexture,
                vec2(cloudNativeUv.x, 1.0 - cloudNativeUv.y));
        vec4 panorama = texture(uBlend2Texture, vUv1);
        // RecordStageTexOp (0096b290): BlendAlpha selects CURRENT alpha;
        // the final 0x801 stage modulates RGBA by generated diffuse COLOR0.
        fragColor = vec4(mix(clouds.rgb, panorama.rgb, panorama.a), clouds.a) * vColor;
        return;
    }
    if (uMaterialMode == 44 || uMaterialMode == 45) {
        vec4 diffuse = texture(uTexture, vUv);
        vec2 nativeUv = vec2(vUv.x, 1.0 - vUv.y);
        // IslandTrafficLightPC1's vertex program (GbxVTexCoordToTexCoord2)
        // keeps U and puts V in the lit row's third of the glow texture;
        // SpeedAnimatedTrafficLight's glow holds the three states side by
        // side.
        vec2 glowNativeUv = uMaterialMode == 44
                ? vec2(nativeUv.x, nativeUv.y / 3.0 + uTrafficLightPhase)
                : nativeUv * vec2(1.0 / 3.0, 1.0) + vec2(uTrafficLightPhase, 0.0);
        vec4 glow = texture(
                uBlendMaskTexture,
                vec2(glowNativeUv.x, 1.0 - glowNativeUv.y));
        if (uMaterialMode == 44) {
            // IslandTrafficLightPC1: Modulate(Diffuse, VertexColor),
            // Modulate2X(DefaultClouds), Add(Glow).
            vec4 current = diffuse * vColor;
            current = clamp(
                    current * texture(uCloudTexture, vCloudUv) * 2.0,
                    0.0, 1.0);
            fragColor = clamp(current + glow, 0.0, 1.0);
        } else {
            // SpeedAnimatedTrafficLight: Modulate(Diffuse, VertexColor),
            // Modulate2X(Envmap), Add(Glow).
            vec4 environment = texture(uBlend2Texture, vCloudUv);
            fragColor = clamp(
                    clamp(diffuse * vColor * environment * 2.0,
                          0.0, 1.0) + glow,
                    0.0, 1.0);
        }
        return;
    }
