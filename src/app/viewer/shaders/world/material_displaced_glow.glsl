    if (uMaterialMode == 22) {
        vec2 projected = vVDepDiffuse.xy /
                max(abs(vVDepDiffuse.w), 1e-20);
        // Native projective rows include half a texel on both target axes.
        vec2 diffuseUv = projected * 0.5 + 0.5 +
                vec2(0.5) / vec2(textureSize(uVDepTexture, 0));
        vec4 diffuse = texture(uVDepTexture, diffuseUv);
        vec4 fence = texture(uTexture, vUv);
        vec4 result = clamp(diffuse * fence * 2.0, 0.0, 1.0);
        result.a = fence.a;
        float fadeCoordinate = vVDepEyeXW.x /
                (abs(vVDepEyeXW.w) > 1e-20 ? vVDepEyeXW.w : 1e-20);
        result.a = clamp(
                result.a - texture(uBlend2Texture,
                                   vec2(fadeCoordinate, 0.5)).r,
                0.0, 1.0);
        result.a *= clamp(diffuse.a * 2.0 - 1.0, 0.0, 1.0);
        if ((result.a <= 0.0) && uNoDiscard == 0) discard;
        fragColor = result;
        return;
    }
    if (uMaterialMode == 23) {
        // ShadowSkirtPC1 is a fixed-function, white-emissive texture stage
        // blended SRCALPHA/INVSRCALPHA. The game draws it with the alpha test
        // NOTEQUAL 0, so every texel with some coverage darkens what is under it.
        vec4 skirt = texture(uTexture, vUv);
        if ((skirt.a <= 0.0) && uNoDiscard == 0) discard;
        fragColor = skirt;
        return;
    }
    if (uMaterialMode == 24 || uMaterialMode == 25) {
        // PDisp samples its quantized normalization cube using the eye vector
        // subtracted in the vertex stage. Unit 16 is shared with CubeInvHemi.
        vec3 normal = normalize(vWorldNormal);
        vec3 tangentV = vWorldBinormal;
        vec3 tangentU = vWorldTangent;
        vec3 eyeVector = uHasNormalizationCube
                ? texture(uCubeInvHemiTexture, vWaterEyeVector).rgb
                : normalize(vWaterEyeVector);
        vec2 mapUv = vGrassBlend1Uv;
        float height = texture(uBlend2Texture, mapUv).r;
        vec2 nativeOffset = 0.07 * height * vec2(
                dot(eyeVector, tangentU), dot(eyeVector, tangentV));
        vec2 diffuseUv = mapUv + vec2(nativeOffset.x, -nativeOffset.y);
        vec3 surface = texture(uTexture, diffuseUv).rgb;
        if (uMaterialMode == 25) {
            vec4 borders = texture(uBlendMaskTexture, vUv);
            surface = mix(surface, borders.rgb, borders.a);
        }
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
        // Disp Diff X2: v0 * VDepAmbOcc + (v1 - v0) * ShadowDiffus; the
        // DiffA (borders) program lerps Color0 to Color1 without occlusion.
        vec3 light = ambientPrelight *
                        (uMaterialMode == 24 ? deferredAmbientOcclusion() : vec3(1.0)) +
                (directionalPrelight - ambientPrelight) * shadowDiffuse;
        vec3 clouds = texture(uCloudTexture, vCloudUv).rgb;
        if (uHeadlightPass) {
            fragColor = vec4(nativeHeadlightLight() * surface * 2.0 * clouds, 0.0);
            return;
        }
        fragColor = vec4(surface * light * 2.0 * clouds, 1.0);
        return;
    }
    if (uMaterialMode == 26) {
        // SportCarRearLightsPC2.Psh.Txt, transcribed from the installed
        // ps.1.1 program. Its fixed-function vertex shader writes v0 as the
        // archived SMaterial emissive plus SMaterial ambient times the mood
        // ambient. Direct lighting is used only to build the specular cube
        // coordinate and does not contribute to v0.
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
        vec3 fixedVertexLighting = clamp(
                uMaterialEmissiveColor +
                        uMaterialAmbientColor * uAmbientColor,
                0.0, 1.0);
        if (uMaterialDebugMode == 1) {
            fragColor = vec4(fixedVertexLighting, 1.0);
            return;
        }
        if (uMaterialDebugMode == 2) {
            fragColor = diffuse;
            return;
        }
        if (uMaterialDebugMode == 3) {
            fragColor = texture(uCloudTexture, vCloudUv);
            return;
        }
        vec4 result = vec4(fixedVertexLighting, 1.0) * diffuse;
        result.rgb *= texture(uCloudTexture, vCloudUv).rgb * 2.0;
        result.rgb += texture(
                uEnvironmentTexture,
                d3dCubeDirection(specularCoordinate)).rrr * diffuse.a;
        fragColor = result;
        return;
    }
    if (uMaterialMode == 27 || uMaterialMode == 28) {
        // OriginalTunnelPC3 consumes authored radiosity. Its optional native
        // projector is a separate shader permutation, not the static local
        // lights already baked into this texture.
        vec4 diffuse = texture(uTexture, vUv);
        vec4 prelight = min(texture(uLightingTexture, vUv1), vec4(1.25));
        fragColor = diffuse * prelight;
        if (uMaterialMode == 27 && !uSkipFakeSpecTexture) {
            vec3 normal = normalize(vWorldNormal);
            vec3 viewRay = normalize(vWorldPosition - uCameraPosition);
            vec3 reflected = normalize(reflect(viewRay, normal));
            vec2 nativeFakeSpecUv = vec2(
                    dot(reflected, uCameraRight),
                    dot(reflected, uCameraUp)) * 0.5 + 0.5;
            if (uNativeTunnelReflection) nativeFakeSpecUv = vSpecularCoordinate.xy;
            vec4 fakeSpec = texture(
                    uBlend2Texture,
                    vec2(nativeFakeSpecUv.x, 1.0 - nativeFakeSpecUv.y));
            fragColor += fakeSpec * diffuse.a;
        }
        return;
    }
    if (uMaterialMode == 29) {
        // Diff DiffA X2 PC3: generated world-XZ base, authored alpha border,
        // common prelight/shadow/projector term, then the clouds stage.
        vec4 blend1 = texture(uTexture, vGrassBlend1Uv);
        vec4 blend2 = texture(uBlend2Texture, vUv);
        vec4 surface = mix(blend1, blend2, blend2.a);
        vec3 normal = normalize(vWorldNormal);
        float shadowDiffuse = shadowDiffuseFor(normal);
        float directional = max(
                dot(normal, normalize(uSunDirection)), 0.0);
        vec3 ambientPrelight = vColor.rgb * uAmbientColor;
        vec3 directionalPrelight = vColor.rgb * clamp(
                uAmbientColor + uSunColor * directional, 0.0, 1.0);
        // PosTexPos PC3: generated COLOR0 times the remapped authored COLOR1.
        if (uHasGeneratedPrelight) {
            ambientPrelight = vWorldAmbientPrelight;
            directionalPrelight = vWorldDirectionalPrelight;
        }
        vec3 light = ambientPrelight * deferredAmbientOcclusion() +
                (directionalPrelight - ambientPrelight) * shadowDiffuse;
        for (int lightIndex = 0; lightIndex < 32; ++lightIndex) {
            if (uHasGeneratedPrelight) break;
            if (lightIndex >= uLocalLightCount) break;
            vec3 toLight;
            float attenuation = localLightAttenuation(
                    lightIndex, vWorldPosition, toLight);
            light += max(dot(normal, toLight), 0.0) * attenuation *
                    uLocalLightColorInvRadius2[lightIndex].rgb;
        }
        vec3 clouds = texture(uCloudTexture, vCloudUv).rgb;
        if (uHeadlightPass) {
            fragColor = vec4(nativeHeadlightLight() * surface.rgb * 2.0 * clouds, 0.0);
            return;
        }
        fragColor = vec4(light * surface.rgb * 2.0 * clouds, 0.0);
        return;
    }
    if (uMaterialMode == 31) {
        // DiffG_SelfI X2 Spec FCOut PC3, transcribed from the installed Bay
        // building shader. Diffuse alpha is gloss and the generated 1D
        // Specular texture is the native pow(dot(R,L), 20) lookup.
        vec4 diffuse = texture(uTexture, vUv);
        vec4 selfIllum = texture(uSelfIllumTexture, vUv);
        vec3 normal = vWorldNormal;
        vec3 eyeToPosition = normalize(uNativeBayEye
                ? vWaterEyeVector : vWorldPosition - uCameraPosition);
        vec3 reflected = reflect(eyeToPosition, normal);
        vec4 environment = texture(
                uEnvironmentTexture, d3dCubeDirection(reflected));
        float reflectDotLight = dot(
                reflected, normalize(uSunDirection));
        float specular = texture(
                uSpecularTexture, vec2(reflectDotLight)).r;
        float fresnelCoordinate =
                1.0 - dot(-eyeToPosition, normal);
        float fresnel = texture(
                uFresnelTexture, vec2(fresnelCoordinate)).r;
        float directional = max(
                dot(normal, normalize(uSunDirection)), 0.0);
        vec3 light = vColor.rgb * clamp(
                uAmbientColor + uSunColor * directional, 0.0, 1.0);
        if (uHasGeneratedPrelight) light = vWorldDirectionalPrelight;
        float gloss = diffuse.a;
        float fresnelGloss = gloss *
                (fresnel * ((light.r + 1.0) * 0.5) +
                 0.25 * environment.b);
        vec3 color = light * diffuse.rgb + selfIllum.rgb;
        color = mix(color, environment.rgb, fresnelGloss);
        color *= 2.0 * texture(uCloudTexture, vCloudUv).rgb;
        color += uSunColor * specular * gloss;
        fragColor = vec4(color, 0.0);
        return;
    }
    if (uMaterialMode == 32) {
        // DiffG X2 Spec FCOut Trans FCInSph PC3. Rotate3D is the installed
        // 4x4x4 GenVolumeRotate field; point sampling selects one of its four
        // authored rotations by wrapped cell parity.
        vec4 diffuse = texture(uTexture, vUv);
        vec4 translucent = texture(uTranslucentTexture, vUv);
        vec3 normal = vWorldNormal;
        vec3 eyeToPosition = normalize(uNativeBayEye
                ? vWaterEyeVector : vWorldPosition - uCameraPosition);
        vec3 reflected = reflect(eyeToPosition, normal);
        vec4 environment = texture(
                uEnvironmentTexture, d3dCubeDirection(reflected));
        float reflectDotLight = dot(
                reflected, normalize(uSunDirection));
        float specular = texture(
                uSpecularTexture, vec2(reflectDotLight)).r;
        float fresnelCoordinate =
                1.0 - dot(-eyeToPosition, normal);
        float fresnel = texture(
                uFresnelTexture, vec2(fresnelCoordinate)).r;
        float shadowDiffuse = shadowDiffuseFor(normal);
        float shadowSpecular = shadowSpecularFor(normal);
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
        for (int lightIndex = 0; lightIndex < 32; ++lightIndex) {
            if (uHasGeneratedPrelight || lightIndex >= uLocalLightCount) break;
            vec3 toLight;
            float attenuation = localLightAttenuation(
                    lightIndex, vWorldPosition, toLight);
            light += max(dot(normal, toLight), 0.0) * attenuation *
                    uLocalLightColorInvRadius2[lightIndex].rgb;
        }
        // The projector permutation adds the headlight to the vertex light,
        // which also feeds the reflection weight: its pass redraws the
        // surface whole.
        if (uHeadlightPass) light += nativeHeadlightLight();
        float gloss = diffuse.a;
        float fresnelGloss = gloss *
                (fresnel * ((light.r + 1.0) * 0.5) +
                 0.25 * environment.b);

        vec3 positionInGrid = vWaterBumpCoordinates.xyz;
        ivec3 rotateCell = ivec3(floor(fract(positionInGrid * 0.25) * 4.0));
        int rotateIndex = (rotateCell.x + rotateCell.y + rotateCell.z) & 3;
        vec4 rotate = rotateIndex == 0 ? vec4(1.0, 0.0, 1.0, 0.0) :
                (rotateIndex == 1 ? vec4(-1.0, 0.0, -1.0, 0.0) :
                 (rotateIndex == 2 ? vec4(0.0, 1.0, 0.0, -1.0) :
                                     vec4(0.0, -1.0, 0.0, 1.0)));
        vec3 positionInSphere = fract(positionInGrid) * 2.0 - 1.0;
        positionInSphere *= uBaySphereScale;
        float positionDotDirection = dot(positionInSphere, eyeToPosition);
        float intersectionFactor = sqrt(max(
                positionDotDirection * positionDotDirection + 1.0 -
                dot(positionInSphere, positionInSphere), 0.0)) -
                positionDotDirection;
        vec3 intersection = positionInSphere +
                intersectionFactor * eyeToPosition;
        vec3 paraCoordinate = vec3(
                dot(intersection.zx, rotate.xy), intersection.y,
                dot(intersection.zx, rotate.wz));
        vec4 paraSphere = texture(
                uParaSphereTexture, d3dCubeDirection(paraCoordinate));
        translucent *= 1.0 - fresnelGloss;

        vec3 color = light * diffuse.rgb +
                translucent.rgb * paraSphere.rgb;
        color = mix(color, environment.rgb, fresnelGloss);
        color *= 2.0 * texture(uCloudTexture, vCloudUv).rgb;
        color += uSunColor * specular * gloss * shadowSpecular;
        fragColor = vec4(color, 0.0);
        return;
    }
    if (uMaterialMode == 33) {
        // RallyLakeWarpPC3.PHlsl.Txt: flat planar reflection with the
        // installed constant base color and squared inverse-facing Fresnel.
        vec3 positionToEye = vWaterEyeVector;
        float eyeDotNormal = clamp(
                positionToEye.y * inversesqrt(dot(positionToEye, positionToEye)), 0.0, 1.0);
        float fresnel = (1.0 - eyeDotNormal) * (1.0 - eyeDotNormal);
        vec4 reflection = textureProj(
                uWaterReflectionTexture, vWaterBumpCoordinates);
        vec4 baseColor = vec4(0.22, 0.196, 0.1455, 0.6);
        fragColor = mix(baseColor, reflection, baseColor.a * fresnel) *
                vColor;
        return;
    }
    if (uMaterialMode == 34) {
        // DiffG X2 CSpecL_Pixel TurboRoulette PC3. The race updates the
        // process-wide roulette RGB from Interface/Media/Texture/Image/
        // TurboRoulette.tga, while this shader adds it through TurboMask.
        vec4 diffuse = texture(uTexture, vUv);
        diffuse.rgb += texture(uBlend2Texture, vUv).rgb *
                uTurboRouletteRgb;
        vec3 normal = normalize(vWorldNormal);
        vec3 viewRay = normalize(vWorldPosition - uCameraPosition);
        vec3 reflected = normalize(reflect(viewRay, normal));
        vec3 lightZ = normalize(uSunDirection);
        float specular = texture(
                uSpecularTexture,
                vec2(dot(reflected, lightZ), 0.5)).r;
        float shadowSpecular = shadowSpecularFor(normal);
        float shadowDiffuse = shadowDiffuseFor(normal);
        float directional = max(dot(normal, lightZ), 0.0);
        vec3 ambientPrelight = vColor.rgb * uAmbientColor;
        vec3 directionalPrelight = vColor.rgb * clamp(
                uAmbientColor + uSunColor * directional, 0.0, 1.0);
        // The DiffG X2 CSpecL_Pixel vertex program lights it like the road:
        // the generated prelight stream holds the ambient and local lights.
        if (uHasGeneratedPrelight) {
            ambientPrelight = vWorldAmbientPrelight;
            directionalPrelight = vWorldDirectionalPrelight;
        }
        vec3 light = ambientPrelight * deferredAmbientOcclusion() +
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
        vec3 color = light * diffuse.rgb * 2.0 * clouds;
        color += uSunColor * specular * diffuse.a * shadowSpecular;
        fragColor = vec4(color, diffuse.a);
        return;
    }
    if (uMaterialMode == 35) {
        // AlpineSignsSelfIllumPC0 is a two-stage CPlugShaderApply. Its
        // CFuncShaderLayerUV translates the Anim layer once per archived
        // 20-second CFuncPlug period; the second stage modulates SelfIllum.
        vec4 selfIllum = texture(uSelfIllumTexture, vUv);
        vec4 animation = texture(
                uBlend2Texture,
                vec2(vUv1.x + uAlpineSignsPhase, vUv1.y));
        // Stage 0 modulates SelfIllum by the diffuse colour, which the
        // vertex program copies from the mesh's COLOR stream.
        fragColor = selfIllum * vColor * animation;
        return;
    }
    if (uMaterialMode == 56) {
        // IslandLightSignsAnim is CFuncShaderLayerUV type 0 with a 20-second
        // CFuncPlug period, base (0,0), and velocity (-1,0) on layer Anim.
        vec4 selfIllum = texture(uSelfIllumTexture, vUv);
        vec4 animation = texture(
                uBlend2Texture,
                vec2(vUv1.x - uAlpineSignsPhase, vUv1.y));
        fragColor = selfIllum * animation;
        return;
    }
    if (uMaterialMode == 57) {
        // AlpineTunnelGlowVolumePC2 fixed-function stages: Modulate the
        // radiosity map by COLOR0 (the material emissive), then Modulate2X
        // by the reflection map; both alpha stages select COLOR0.a.
        vec3 radiosity = texture(uTexture, vUv).rgb * clamp(uMaterialEmissiveColor, 0.0, 1.0);
        vec3 environment = texture(uBlend2Texture, vUv1).rgb;
        fragColor = vec4(clamp(radiosity * environment * 2.0, 0.0, 1.0),
                clamp(vColor.a * uMaterialDiffuseAlpha, 0.0, 1.0));
        return;
    }
    if (uMaterialMode == 58) {
        // RallyTunnelGlowVolumePC2 is the companion additive input shader;
        // its sole radiosity layer is authored on TEXCOORD1.
        fragColor = texture(uTexture, vUv1);
        return;
    }
