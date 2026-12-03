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

