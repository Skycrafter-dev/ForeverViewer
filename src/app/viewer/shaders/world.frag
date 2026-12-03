
#version 330 core
#extension GL_ARB_gpu_shader5 : enable
in float vNativeFogFactor;
in vec3 vWorldNormal;
in vec3 vNativeLowNormal;
in float vNativeIsLighted;
in vec3 vWorldPosition;
in vec3 vLocalPosition;
in vec3 vWaterEyeVector;
in vec4 vWaterBumpCoordinates;
uniform bool uNativeWaterEye;
uniform bool uNativeBayEye;
in vec4 vColor;
in vec3 vWorldAmbientPrelight;
in vec3 vSpecularCoordinate;
in vec3 vSpecularEyeVector;
in vec3 vSpecularNormal;
in vec3 vWorldDirectionalPrelight;
in vec2 vUv;
in vec2 vWaterFogAlphaUv;
in vec2 vUv1;
in vec2 vUv2;
in vec2 vPreLightUv;
in vec2 vCloudUv;
in vec2 vGrassBlend1Uv;
in vec2 vGrassBlend2Uv;
in vec2 vGrassBlendMaskUv;
in vec2 vGrassStripeUv;
in vec3 vWorldTangent;
in vec3 vWorldBinormal;
in float vTangentSign;
in vec2 vLightFromMapUv;
in vec3 vVehicleLocalLighting;
in vec3 vVehicleDiffuseLighting;
in vec4 vGhostOverlayColor;
in vec4 vVDepDiffuse;
in vec4 vVDepEyeXW;
in vec3 vCloudLightOccProjection;
uniform vec4 uTint;
uniform bool uHasGeneratedPrelight;
uniform bool uNativeBaseDiffusePrelight;
uniform bool uNativeTwoSidedDiffusePrelight;
uniform bool uNativeVertexSpecular;
uniform bool uSelfIllumCSpecL;
// SoilGen21 materials without an Occlusion bitmap (SoilGen21NoOcc).
uniform bool uSoilWithoutOcclusion;
uniform bool uNativePixelSpecular;
uniform vec3 uSpecularLightDirectionVisual;
uniform bool uNativeTunnelReflection;
uniform sampler2D uTexture;
uniform bool uSkipFakeSpecTexture;
uniform bvec4 uWorldSpecularSamplerSkips;
uniform bool uHasTexture;
uniform bool uUseAlpha;
uniform int uAlphaCompare;
uniform float uAlphaReference;
uniform bool uDebugInstance;
// Set where no discard below can fire (see Renderer::NoDiscard): specialised,
// so those pipelines have no discard and keep early depth tests.
uniform int uNoDiscard;
uniform vec3 uDebugInstanceColor;
uniform bool uGhostOverlay;
uniform sampler2D uNormalTexture;
uniform bool uHasNormalTexture;
uniform sampler2D uSpecularTexture;
uniform bool uHasSpecularTexture;
uniform sampler2D uSelfIllumTexture;
uniform bool uHasSelfIllumTexture;
uniform sampler2D uLightingTexture;
uniform bool uHasLightingTexture;
uniform bool uGeneratedLighting;
uniform sampler2D uCloudTexture;
uniform bool uSkipCloudTexture;
uniform bool uHasCloudTexture;
uniform int uMaterialMode;
uniform bool uVertexColorIsPrelight;
uniform bool uNativeWarpLighting;
uniform bool uNativeWarpScreenShadow;
uniform float uGrassLightingScale;
uniform bvec3 uWorldTextureAnisotropic;
uniform bool uNativeStartLogo;
uniform bool uNativeRoadGrid;
uniform bool uNativeWarpMaterial;
uniform bool uNativeFogEnabled;
uniform bool uNativeWorldFogEnabled;
uniform vec3 uNativeFogColor;
// A vehicle headlight projector (GxLightFrustum with a projector bitmap):
// the pass that adds its term to the surfaces in its frustum.
uniform bool uHeadlightPass;
// The deferred image-space pre-pass (DeferedShadow_RenderImageSpace): 1
// writes the linear camera depth (GbxCameraPrRangeW) and, to the second
// target, the camera-space face normal from the position's derivatives
// (FaceNormalInC). Forced on the draws by the pass's rule (specialized,
// never set per draw).
uniform int uDeferredPrepass;
// The deferred light mask (top row first): RGB the resolved shadow, alpha
// the blurred OccZCmp occlusion. uDeferredOcclusion: this draw's program
// reads it (GbxAmbientOccMidGray) and the mask holds this view.
uniform sampler2D uDeferredMask;
uniform bool uDeferredOcclusion;
// The draw is left out of the deferred pre-pass while that pass runs: its
// program projects the world base shadow map alone (GbxVisualPw01Shadow0),
// not the split blend the pre-pass receivers resolve.
uniform bool uShadowBaseOnly;
uniform vec3 uAmbientOccMidGray;
uniform mat4 uHeadlightProjection;
uniform vec4 uHeadlightPosition;
uniform vec3 uHeadlightColor;
uniform sampler2D uHeadlightTexture;
uniform sampler2D uBackgroundDepthTexture;
uniform bool uBackgroundDepthReady;
uniform int uMaterialDebugMode;
uniform sampler2D uBlend2Texture;
uniform sampler2D uBlendMaskTexture;
uniform sampler2D uStripeTexture;
uniform sampler2D uOcclusionTexture;
uniform sampler2D uPreLightTexture;
uniform bool uPackedPreLightAD;
uniform sampler2D uMaskTexture;
uniform sampler2D uDirtTexture;
uniform bool uHasDirtTexture;
uniform sampler2D uTranslucentTexture;
uniform bool uHasTranslucentTexture;
uniform int uVehicleGlassPass;
uniform vec3 uVehicleHemiPosition;
uniform vec2 uVehicleDirtIntensityGloss;
uniform sampler2D uFresnelTexture;
uniform bool uHasFresnelTexture;
uniform samplerCube uEnvironmentTexture;
uniform samplerCube uParaSphereTexture;
uniform float uBaySphereScale;
uniform samplerCube uAmbientCubeTexture;
uniform sampler2D uSkyHorizonTexture;
uniform vec3 uSkyCloudsMin;
uniform vec3 uSkyCloudsMax;
uniform vec3 uSkyGradientU;
uniform vec3 uSkyGradientV;
uniform bool uHasEnvironmentTexture;
uniform float uEnvironmentStrength;
uniform vec3 uCameraPosition;
uniform vec3 uCameraRight;
uniform vec3 uCameraUp;
uniform vec3 uSunDirection;
uniform vec3 uSunColor;
uniform vec3 uCloudLightOccColor;
uniform vec4 uLightGenScaleTrans;
uniform vec3 uAmbientColor;
uniform vec3 uSpriteSunDirection;
uniform vec3 uMaterialAmbientColor;
uniform vec3 uMaterialEmissiveColor;
uniform vec3 uTurboRouletteRgb;
// The start lights' lit row: 0 red, 1/3 amber, 2/3 green (glow V offset).
uniform float uTrafficLightPhase;
uniform float uAlpineSignsPhase;
uniform vec2 uMaterialAnimation;
uniform bool uVehicleRgbLightFromMap;
uniform vec4 uVehicleLightFromMapScaleAdTransDa;
uniform int uLocalLightCount;
uniform vec4 uLocalLightColorInvRadius2[32];
uniform vec4 uLocalLightPositionInvCosRange[32];
uniform vec4 uLocalLightDirectionCosOuter[32];
uniform int uLocalLightIsSpot[32];
uniform float uLocalLightFalloff[32];
uniform int uHemiLightCount;
uniform vec4 uHemiLightColorAttenuation[32];
uniform vec3 uHemiLightDirection[32];
uniform sampler2D uHemiSpecTexture;
uniform samplerCube uCubeInvHemiTexture;
uniform bool uHasNormalizationCube;
uniform bool uHasHemiSpec;
uniform mat3 uWorldToHemi;
uniform mat4 uLightViewProjections[6];
uniform sampler2DShadow uShadowTextures[6];
uniform vec2 uShadowSplitWeights[5];
uniform int uShadowFirstSplit;
uniform vec3 uCameraForward;
uniform bool uReceivesShadows;
uniform bool uSprite;
uniform bool uHasPreLightMapping;
// Both roles bind texture unit 6. Sharing the uniform avoids a redundant
// 33rd fragment sampler on drivers that enforce the 32-sampler link limit.
#define uLightFromMapTexture uLightingTexture
uniform bool uHasLightFromMap;
uniform sampler2D uWaterReflectionTexture;
uniform sampler2D uWaterRefractionTexture;
uniform vec4 uWaterReflectionProjection[3];
uniform vec4 uWaterRefractionProjection[3];
uniform float uWaterTime;
uniform float uFoamTime;

vec3 nativeWaterProjection(vec3 direction, vec4 rows[3]) {
    return vec3(dot(direction, rows[0].xyz), dot(direction, rows[1].xyz),
                dot(direction, rows[2].xyz));
}
uniform vec4 uWaterParameters;
uniform bool uWaterFogPass;
uniform sampler2D uWaterFogTexture;
uniform vec4 uWaterFogPlane;
uniform vec4 uWaterFogFractionPlane;
uniform vec4 uWaterFogDepth;
uniform bool uWaterFogTiled;
uniform bool uWaterFogHasAlpha;
uniform float uWaterFogDayTime;
uniform sampler2D uVDepTexture;
layout(location = 0) out vec4 fragColor;
// The deferred pre-pass's second target (face normals).
layout(location = 1) out vec4 fragDeferredNormal;

// The projector term of the native PX2 projector permutations: projective
// sample, front test, colour, squared-distance falloff, then the square root
// of the raw normal's saturated N.L, saturated. Native adds it to the vertex
// light before the diffuse and clouds modulation.
vec3 nativeHeadlightLight() {
    vec4 projected = uHeadlightProjection * vec4(vWorldPosition, 1.0);
    vec3 texel = texture(uHeadlightTexture, projected.xy / projected.w).rgb;
    float front = projected.w > 0.0 ? 1.0 : 0.0;
    vec3 toLight = uHeadlightPosition.xyz - vWorldPosition;
    float distanceSquared = dot(toLight, toLight);
    vec3 direction = toLight * inversesqrt(distanceSquared);
    float facing = clamp(dot(vWorldNormal, direction), 0.0, 1.0);
    float attenuation = clamp(1.0 - uHeadlightPosition.w * distanceSquared, 0.0, 1.0);
    vec3 light = texel * front * uHeadlightColor * attenuation;
    return clamp(sqrt(facing) * light, 0.0, 1.0);
}

vec3 decodeTerrainPreLightRgb(vec3 stored, vec3 vertexDirectional,
                             float shadowDiffuse, float directionalMinimum) {
    if (!uPackedPreLightAD) return stored;
    // Installed Grass/Soil PC3 programs share this reconstruction. Grass
    // remaps unshadowed D from [0,1] to [0.2,1]; soil has no such floor.
    // A compiled shadow replaces D, rather than multiplying the two.
    vec2 ad = stored.rg * uLightGenScaleTrans.xy +
            uLightGenScaleTrans.wz;
    float directional = uReceivesShadows ? shadowDiffuse :
            directionalMinimum + (1.0 - directionalMinimum) * ad.y;
    return clamp(ad.x * vec3(0.52, 0.60, 0.70) +
            directional * vertexDirectional, 0.0, 1.0);
}

float shadowCascadeVisibility(int cascade, vec3 normal) {
    vec3 sun = normalize(uSunDirection);
    vec3 coordinate =
        (uLightViewProjections[cascade] *
         vec4(vWorldPosition, 1.0)).xyz;
    float comparedDepth = coordinate.z;
    // Native binds D16 maps through a linear comparison sampler. Hardware
    // depth comparison performs the same four taps and bilinear blend as
    // Common.PHlsl's BilinearDepthCmp path. The cascade sampler is selected
    // with constant indices: dynamic sampler-array indexing is forbidden in
    // core GLSL and rejected by strict compilers such as Mesa/llvmpipe.
    vec3 shadowLookup = vec3(coordinate.xy, comparedDepth);
    if (cascade == 0) return texture(uShadowTextures[0], shadowLookup);
    if (cascade == 1) return texture(uShadowTextures[1], shadowLookup);
    if (cascade == 2) return texture(uShadowTextures[2], shadowLookup);
    if (cascade == 3) return texture(uShadowTextures[3], shadowLookup);
    if (cascade == 4) return texture(uShadowTextures[4], shadowLookup);
    return texture(uShadowTextures[5], shadowLookup);
}

// The ambient light's occlusion: lrp(MidGray, sat(2a), sat(2a - 1)).
vec3 deferredAmbientOcclusion() {
    // DGbxPGenCodePC3_Shadow defines VDepAmbOcc with the shadow term: a
    // visual that receives no shadow takes neither.
    if (!uDeferredOcclusion || !uReceivesShadows) return vec3(1.0);
    ivec2 size = textureSize(uDeferredMask, 0);
    float occlusion = texelFetch(uDeferredMask,
            ivec2(gl_FragCoord.x, size.y - 1 - int(gl_FragCoord.y)), 0).a;
    float upper = clamp(occlusion + occlusion, 0.0, 1.0);
    float lower = clamp(2.0 * occlusion - 1.0, 0.0, 1.0);
    return uAmbientOccMidGray * upper + (1.0 - uAmbientOccMidGray) * lower;
}

float shadowSpecularFor(vec3 normal) {
    if (!uReceivesShadows) return 1.0;
    float cameraZ = dot(vWorldPosition - uCameraPosition,
                        uCameraForward);
    float visibility = shadowCascadeVisibility(0, normal);
    if (uShadowBaseOnly) return visibility;
    for (int cascade = 1 + uShadowFirstSplit; cascade < 6; ++cascade) {
        vec2 weights = uShadowSplitWeights[cascade - 1];
        // Native guards the operands, retaining multiply-add contraction.
        float scaledZ = (weights.x == 0.0 ? 0.0 : cameraZ) *
                        (cameraZ == 0.0 ? 0.0 : weights.x);
        float weight = clamp(scaledZ + weights.y, 0.0, 1.0);
        // A cascade weighing nothing adds exactly 0: not sampled.
        if (weight == 0.0) continue;
        float delta = shadowCascadeVisibility(cascade, normal) - visibility;
        float weighted = (weight == 0.0 ? 0.0 : delta) *
                         (delta == 0.0 ? 0.0 : weight);
        visibility = weighted + visibility;
    }
    return visibility;
}

float shadowDiffuseFor(vec3 normal) {
    float shadowSpecular = shadowSpecularFor(normal);
    return clamp(fma(shadowSpecular, 0.85, 0.15), 0.0, 1.0);
}

float localLightAttenuation(int lightIndex, vec3 samplePosition,
                            out vec3 toLightDirection) {
    vec3 toLight = uLocalLightPositionInvCosRange[lightIndex].xyz -
                   samplePosition;
    float distanceSquared = dot(toLight, toLight);
    float inverseDistance = inversesqrt(max(distanceSquared, 1e-8));
    toLightDirection = toLight * inverseDistance;
    float attenuation = max(
            0.0, 1.0 - distanceSquared *
                    uLocalLightColorInvRadius2[lightIndex].w);
    if (uLocalLightIsSpot[lightIndex] != 0) {
        float eyeDotDirection = dot(
                toLightDirection,
                -uLocalLightDirectionCosOuter[lightIndex].xyz);
        float cone = clamp(
                (eyeDotDirection -
                 uLocalLightDirectionCosOuter[lightIndex].w) *
                        uLocalLightPositionInvCosRange[lightIndex].w,
                0.0, 1.0);
        // Common.PHlsl's DoLightSpot applies the linear cone factor directly.
        attenuation *= cone;
    }
    return attenuation;
}

vec3 vehicleDiffuseLighting(vec3 normal) {
    vec3 result = vec3(0.0);
    for (int lightIndex = 0; lightIndex < 32; ++lightIndex) {
        if (lightIndex >= uLocalLightCount) {
            break;
        }
        vec3 toLight;
        float attenuation = localLightAttenuation(
                lightIndex, vWorldPosition, toLight);
        result += max(dot(normal, toLight), 0.0) * attenuation *
                uLocalLightColorInvRadius2[lightIndex].rgb;
    }
    result += uSunColor * max(dot(normal, normalize(uSunDirection)), 0.0);
    return result;
}

vec4 vehicleHemiSpec(vec3 reflectionDirection) {
    if (uHasHemiSpec) {
        vec3 hemiDirection = normalize(
                uWorldToHemi * normalize(reflectionDirection));
        vec2 inverseHemi = texture(
                uCubeInvHemiTexture, hemiDirection).rg;
        // Layout 1 assigns the first corpus the lower-left half-sized D3D
        // atlas rect. Load ID 169 uploads (.5,.5,.5,0), and native HLSL
        // evaluates TcHemiSpec = uv * xy + wz.
        vec2 nativeUv = inverseHemi * 0.5 + vec2(0.0, 0.5);
        return texture(uHemiSpecTexture,
                       vec2(nativeUv.x, 1.0 - nativeUv.y));
    }
    // Native vehicle materials always provide CubeInvHemi. Do not invent a
    // plausible highlight if installed archive data is incomplete.
    return vec4(0.0);
}

vec4 vehicleApplyDirt(vec4 diffuseGloss) {
    if (!uHasDirtTexture || uVehicleDirtIntensityGloss.x <= 0.0) {
        return diffuseGloss;
    }
    vec4 dirt = texture(uDirtTexture, vUv);
    float intensity = dirt.a * uVehicleDirtIntensityGloss.x;
    diffuseGloss.rgb = mix(diffuseGloss.rgb, dirt.rgb, intensity);
    diffuseGloss.a = mix(
            diffuseGloss.a, uVehicleDirtIntensityGloss.y, intensity);
    return diffuseGloss;
}

vec4 sampleD3dAnisotropic(sampler2D textureSampler, vec2 uv) {
    vec2 textureExtent = vec2(textureSize(textureSampler, 0));
    vec2 dx = dFdx(uv) * textureExtent;
    vec2 dy = dFdy(uv) * textureExtent;
    float xx = dot(dx, dx);
    float xy = dot(dx, dy);
    float yy = dot(dy, dy);
    float discriminant = sqrt(max(
            (xx - yy) * (xx - yy) + 4.0 * xy * xy, 0.0));
    float majorSquared = 0.5 * (xx + yy + discriminant);
    float minorSquared = 0.5 * (xx + yy - discriminant);
    float majorLength = sqrt(max(majorSquared, 0.0));
    float minorLength = sqrt(max(minorSquared, 0.0));
    vec2 majorScreen = abs(xy) > 1e-6
            ? normalize(vec2(xy, majorSquared - xx))
            : (xx >= yy ? vec2(1.0, 0.0) : vec2(0.0, 1.0));
    vec2 major = dx * majorScreen.x + dy * majorScreen.y;
    float ratio = majorLength / max(minorLength, 1e-6);
    if (ratio < 2.0) {
        return textureLod(textureSampler, uv,
                          log2(max(majorLength, 1.0)));
    }
    int taps = int(clamp(ceil(ratio), 2.0, 4.0));
    float lod = log2(max(max(minorLength,
                             majorLength / float(taps)), 1.0));
    vec4 result = vec4(0.0);
    for (int tap = 0; tap < 4; ++tap) {
        if (tap >= taps) break;
        float offset = (float(tap) + 0.5) / float(taps) - 0.5;
        result += textureLod(
                textureSampler,
                uv + offset * major / textureExtent, lod);
    }
    return result / float(taps);
}

vec4 sampleVehicleDiffuseGloss(vec2 uv) {
    return sampleD3dAnisotropic(uTexture, uv);
}

vec3 d3dCubeDirection(vec3 direction) {
    // Compressed DDS faces are uploaded without row reordering, so OpenGL's
    // numeric cube coordinates address the same archived rows as Direct3D.
    // Flipping the selected face's T axis here mirrors the native lookup.
    return direction;
}

bool alphaComparePasses(float alpha) {
    // DXVK tests the unbounded shader alpha, before target storage clamps it.
    // The main scene target selects eight-bit precision; ALPHAREF is a byte.
    float quantizedAlpha = roundEven(alpha * 255.0);
    float quantizedReference = roundEven(uAlphaReference * 255.0);
    if (isnan(quantizedAlpha)) return uAlphaCompare == 4 || uAlphaCompare == 6;
    if (uAlphaCompare == 0) return quantizedAlpha < quantizedReference;
    if (uAlphaCompare == 1) return quantizedAlpha == quantizedReference;
    if (uAlphaCompare == 2) return quantizedAlpha <= quantizedReference;
    if (uAlphaCompare == 3) return quantizedAlpha > quantizedReference;
    if (uAlphaCompare == 4) return quantizedAlpha != quantizedReference;
    if (uAlphaCompare == 5) return quantizedAlpha >= quantizedReference;
    return true;
}

float d3dIsotropicLod(sampler2D textureSampler, vec2 uv) {
    // D3D9's implicit non-anisotropic footprint uses the L1 texel extent.
    // GL's anisotropic lookup selects a much sharper mip on this grazing
    // surface, reducing the authored glass alpha from native 0.750 to 0.627.
    vec2 size = vec2(textureSize(textureSampler, 0));
    vec2 dx = abs(dFdx(uv) * size);
    vec2 dy = abs(dFdy(uv) * size);
    return log2(max(max(dx.x + dx.y, dy.x + dy.y), 1.0));
}

bool nativeWarpOverClearDepth() {
    return uBackgroundDepthReady && uNativeWarpMaterial && texelFetch(
            uBackgroundDepthTexture,
            ivec2(gl_FragCoord.xy), 0).r >= 0.9999999;
}

void materialMain() {
    if (uDebugInstance) {
        if (uUseAlpha && uHasTexture &&
            texture(uTexture, vUv).a < (1.0 / 255.0)) {
            if (uNoDiscard == 0) discard;
        }
        fragColor = vec4(uDebugInstanceColor, 1.0);
        return;
    }
    if (uGhostOverlay) {
        fragColor = vGhostOverlayColor;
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
        if (uMaterialMode == 1) {
            // Grass TOcc NoLightGenP: the material's Lighting bitmap is
            // MapOcclusion on TEXCOORD0. Common.VHlsl supplies ambient and
            // directional colors per vertex when PreLightGen is skipped.
            // NoLightV uses the complete authored RGB light term, not a
            // scalar occlusion value multiplied by vertex lighting again.
            prelight = uNativeWarpLighting
                    ? texture(uLightingTexture, vUv).rgb
                    : clamp(
                    uAmbientColor + uSunColor * directional,
                    0.0, 1.0) * texture(uLightingTexture, vUv).r;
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
        // Coast yacht shaders, transcribed from their installed PC3 programs.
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
        if (uMaterialMode == 41) {
            vec4 specular = texture(
                    uParaSphereTexture,
                    -reflect(eyeToPosition, normal));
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
            float reflectedDotLight = dot(
                    reflected, -normalize(uSunDirection));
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
        // ShadowSkirtPC1 is a fixed-function, white-emissive texture stage.
        // Its archived apply field uses the 127 alpha reference together with
        // SRCALPHA/INVSRCALPHA framebuffer blending.
        vec4 skirt = texture(uTexture, vUv);
        if ((skirt.a < (127.0 / 255.0)) && uNoDiscard == 0) discard;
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
        vec3 light = ambientPrelight * deferredAmbientOcclusion() +
                (directionalPrelight - ambientPrelight) * shadowDiffuse;
        for (int lightIndex = 0; lightIndex < 32; ++lightIndex) {
            if (lightIndex >= uLocalLightCount) break;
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
        fragColor = selfIllum * animation;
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
        // AlpineTunnelGlowVolumePC2 fixed-function stages: ModulateRGB the
        // radiosity map with the vertex shader's material emissive color,
        // then Modulate2X with the generated camera-space reflection map.
        vec4 radiosity = texture(uTexture, vUv);
        vec3 reflected = normalize(reflect(
                vWorldPosition - uCameraPosition,
                normalize(vWorldNormal)));
        vec2 environmentUv = vec2(
                0.5 + 0.5 * dot(reflected, uCameraRight),
                0.5 + 0.5 * dot(reflected, uCameraUp));
        vec4 environment = texture(uBlend2Texture, environmentUv);
        fragColor = clamp(radiosity * environment * 2.0, 0.0, 1.0);
        return;
    }
    if (uMaterialMode == 58) {
        // RallyTunnelGlowVolumePC2 is the companion additive input shader;
        // its sole radiosity layer is authored on TEXCOORD1.
        fragColor = texture(uTexture, vUv1);
        return;
    }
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
    // The vertex stage already converts authored UVs for the raw DDS rows.
    vec2 materialUv = vUv;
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
            if (uMaterialMode == 53 || uMaterialMode == 62) {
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
    if (uMaterialMode == 5 || uMaterialMode == 36) {
        // Native PC3/VHigh TDiff_Spec_Nrm TOcc CSpecSoft NoLightV
        // permutation, transcribed from the live ps_2_1 bytecode.
        // Native t0 supplies RGBA together. The selected sampler also owns
        // alpha's mip footprint, irrespective of the depth behind the glass.
        // The native world shader uses implicit lookups with the keeper's
        // anisotropic state, not the vehicle's explicit multi-tap footprint.
        vec4 diffuseTexel = texture(uTexture, materialUv);
        bool worldAlphaPasses = alphaComparePasses(diffuseTexel.a);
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
        // The captured VHigh vertex shader packs authored UV1 into
        // COLOR0.zw. The pixel shader restores it with the .wz swizzle for
        // this sampler; OpenGL's DDS origin adjustment is already in vUv1.
        vec4 occlusion = uWorldSpecularSamplerSkips.y ? vec4(1.0)
                : texture(uOcclusionTexture, vUv1);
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
    if (uNativeFogEnabled &&
        (nativeWarpOverClearDepth() || uNativeWorldFogEnabled)) {
        // D3D9 consumes the interpolated oFog before UNORM conversion and
        // blending. A post-process loses overbright channels at that store.
        fragColor.rgb = mix(
                uNativeFogColor, fragColor.rgb, vNativeFogFactor);
    }
}
