
#version 330 core
#extension GL_ARB_gpu_shader5 : enable
invariant gl_Position;
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec4 aColor;
layout(location = 3) in vec2 aUv;
layout(location = 4) in vec4 aTangent;
layout(location = 5) in vec2 aUv1;
layout(location = 6) in vec3 aBinormal;
layout(location = 7) in vec2 aUv2;
layout(location = 8) in vec3 aPosition1;
layout(location = 9) in vec3 aNormal1;
layout(location = 10) in vec4 aGeneratedPrelight;
layout(location = 11) in vec3 aPackedWorldPosition;
layout(location = 12) in vec3 aPreparedSpritePosition;
layout(location = 13) in vec3 aTunnelPackedNormal;
layout(location = 14) in float aNativeTangentSign;
layout(location = 15) in vec4 aPreparedSpriteColor;
uniform bool uHasPackedWorldPosition;
uniform mat4 uViewProjection;
uniform mat4 uVisualProjection;
uniform int uVisualProjectionCoordinates;
uniform bool uNativeRaster;
uniform bool uNativeDiffuseRows;
uniform vec2 uInverseViewport;
uniform float uViewportOriginXScale;
uniform float uViewportOriginYScale;
uniform mat4 uModel;
uniform vec4 uNativeFogPlane;
out float vNativeFogFactor;
uniform bool uSprite;
uniform bool uNativeUnitVectorCompression;
uniform bool uSpritePrepared;
uniform bool uSpriteExpand;
uniform vec4 uSpriteAxes[2];
uniform mat4 uSpriteCornerColors;
uniform uvec2 uSpriteAtlasGrid;
uniform bool uSpriteUseAtlas;
uniform vec3 uCameraRight;
uniform vec3 uCameraUp;
uniform vec3 uCameraPosition;
uniform vec3 uCameraForward;
uniform vec4 uPreLightScaleOffset;
uniform bool uHasPreLightMapping;
uniform int uPreLightUvIndex;
uniform vec4 uGrassUvRows[8];
uniform int uNativeTerrainUv;
uniform vec4 uTerrainUvRows[8];
uniform float uCloudPhase;
uniform vec4 uCloudUvRows[2];
uniform bool uUseNativeCloudUv;
uniform vec4 uClipPlane;
uniform bool uClipEnabled;
uniform bool uIgnoreUserClipPlanes;
uniform mat4 uVehicleWorldToLocal;
uniform vec4 uLightFromMapCenterHalf;
uniform bool uVehicleMaterial;
uniform vec3 uSunDirection;
uniform vec3 uSunColor;
uniform vec3 uAmbientColor;
uniform bool uNativeBaseDiffusePrelight;
uniform bool uNativeTwoSidedDiffusePrelight;
uniform bool uNativeFixedSkyColor;
uniform vec4 uFixedSkyColor;
uniform vec3 uDoubleSidedLightColor;
uniform vec3 uSpecularLightDirectionVisual;
uniform vec2 uVertexPrelightScaleTrans;
uniform bool uHasGeneratedPrelight;
uniform bool uWorldSpacePrelight;
uniform bool uNativeVertexSpecular;
uniform bool uNativeTunnelReflection;
uniform vec3 uTunnelEyeVisual;
uniform vec4 uTunnelReflectionRows[2];
uniform bool uNativePixelSpecular;
uniform bool uWorldSpaceSpecular;
uniform vec3 uSpecularEyeVisual;
uniform mat3 uSpecularVisualToLight;
uniform bool uNativeWaterEye;
uniform vec3 uWaterEyeInVisual;
uniform mat3 uWaterVisualToWorld;
uniform vec4 uWaterWorldX;
uniform vec4 uWaterWorldZ;
uniform vec4 uWaterScreenProjection[3];
uniform vec4 uWaterParameters;
uniform vec3 uBayGridOffset;
uniform vec3 uBayInvGridSize;
uniform bool uNativeBayEye;
uniform vec3 uBayEyeInVisual;
uniform mat3 uBayVisualToWorld;
uniform float uWaterTime;
uniform bool uUseTransTreeMip;
uniform float uTransTreeMipAlpha;
uniform int uLocalLightCount;
uniform vec4 uLocalLightColorInvRadius2[32];
uniform vec4 uLocalLightPositionInvCosRange[32];
uniform vec4 uLocalLightDirectionCosOuter[32];
uniform int uLocalLightIsSpot[32];
uniform float uLocalLightFalloff[32];
uniform int uMaterialMode;
uniform float uSubVisualWeight;
uniform vec3 uVDepEyeVisual;
uniform float uVDepTreeMipMaxZ;
uniform mat4 uVDepViewProjection;
uniform vec3 uCloudBBoxScale;
uniform vec3 uCloudBBoxOffset;
uniform vec3 uSkyCloudsMin;
uniform vec3 uSkyCloudsMax;
uniform mat4 uCloudLightOccProjection;
uniform bool uCloudLightOccLocal;
out vec3 vWorldNormal;
out vec3 vNativeLowNormal;
out float vNativeIsLighted;
out vec3 vWorldPosition;
out vec3 vLocalPosition;
out vec3 vWaterEyeVector;
out vec4 vWaterBumpCoordinates;
out vec4 vColor;
out vec3 vWorldAmbientPrelight;
out vec3 vWorldDirectionalPrelight;
out vec3 vSpecularCoordinate;
out vec3 vSpecularEyeVector;
out vec3 vSpecularNormal;
out vec2 vUv;
out vec2 vWaterFogAlphaUv;
out vec2 vUv1;
out vec2 vUv2;
out vec2 vPreLightUv;
out vec2 vCloudUv;
out vec2 vGrassBlend1Uv;
out vec2 vGrassBlend2Uv;
out vec2 vGrassBlendMaskUv;
out vec2 vGrassStripeUv;
out vec3 vWorldTangent;
out vec3 vWorldBinormal;
out float vTangentSign;
out vec2 vLightFromMapUv;
out vec3 vVehicleLocalLighting;
out vec3 vVehicleDiffuseLighting;
out vec4 vGhostOverlayColor;
out vec4 vVDepDiffuse;
out vec4 vVDepEyeXW;
out vec3 vCloudLightOccProjection;
float terrainDot4(vec4 position, vec4 row) {
    // Native graphics DP4: guarded Y product followed by X/Z/W fused adds.
    vec4 a = mix(position, vec4(0.0), equal(row, vec4(0.0)));
    vec4 b = mix(row, vec4(0.0), equal(position, vec4(0.0)));
    precise float y = a.y * b.y;
    precise float xy = fma(a.x, b.x, y);
    precise float xyz = fma(a.z, b.z, xy);
    return fma(a.w, b.w, xyz);
}
vec3 bayTransformDirection(mat3 transform, vec3 direction) {
    // Native FCOut graphics binary: Y product followed by X/Z fused adds.
    precise vec3 y = transform[1] * direction.y;
    precise vec3 xy = fma(transform[0], vec3(direction.x), y);
    precise vec3 xyz = fma(transform[2], vec3(direction.z), xy);
    return xyz;
}
void main() {
    vec3 localPosition = uSpritePrepared ? aPreparedSpritePosition : aPosition;
    vec4 preparedSpriteColor = aPreparedSpriteColor;
    if (uSpriteExpand) {
        // A prepared sprite's corner, from the point its four vertices hold
        // (NativeSpriteGeometry::Expand, rounding to nearest). Vertices
        // 0-3 take native corners 0, 1, 3, 2; quads start at multiples of 4.
        int corner = gl_VertexID & 3;
        precise float widthSize = aNormal.x * aNormal.z;
        precise vec3 h = uSpriteAxes[0].xyz * aNormal.x;
        precise vec3 w = uSpriteAxes[1].xyz * widthSize;
        precise vec3 first = aPosition + (corner < 2 ? -h : h);
        precise vec3 expanded = first + (corner == 0 || corner == 3 ? w : -w);
        localPosition = expanded;
        preparedSpriteColor = uSpriteCornerColors[corner];
    }
    vec3 localNormal = aNormal;
    if (uMaterialMode == 37) {
        localPosition = mix(aPosition, aPosition1, uSubVisualWeight);
        localNormal = normalize(mix(aNormal, aNormal1, uSubVisualWeight));
    } else if (uMaterialMode == 38) {
        // TexPos NormY PC3 explicitly replaces the visual normal before the
        // common prelight, shadow, and projector vertex generators run.
        localNormal = vec3(0.0, 1.0, 0.0);
    }
    vec3 vdepEyeToPosition = localPosition - uVDepEyeVisual;
    float vdepEyeAbsZ = abs(vdepEyeToPosition.z);
    if (uMaterialMode == 22) {
        float clampAbsX = 0.5 * vdepEyeAbsZ;
        if (vdepEyeAbsZ - uVDepTreeMipMaxZ > 0.0) {
            clampAbsX = 0.0;
        }
        localPosition.x = clamp(
                vdepEyeToPosition.x, -clampAbsX, clampAbsX) +
                uVDepEyeVisual.x;
    }
    vec4 world = uModel * vec4(localPosition, 1.0);
    if (uHasPackedWorldPosition) world = vec4(aPackedWorldPosition, 1.0);
    if (uSprite && !uSpritePrepared) {
        // CPlugVisualSprite stores size in the first extra per-point float.
        // Its four generated vertices retain the center and select a corner
        // through the synthetic UV stream.
        vec2 corner = aUv * 2.0 - 1.0;
        if (uMaterialMode == 60 || uMaterialMode == 63) {
            // Native cloud UVs increase along projected screen-right. The
            // race projection reflects X relative to the camera basis.
            corner.x = -corner.x;
        }
        // CPlugVisualSprite's packed third value is the authored width/height
        // ratio. The native CloudsPC2 stream uses size*ratio horizontally
        // and size vertically; D3D's half-pixel viewport convention accounts
        // for the remaining 1280/1255 projection scale on Y.
        if (uMaterialMode == 63) {
            // Native expands C +/- H +/- W in visual space before the VS.
            vec3 halfW = (transpose(mat3(uModel)) * uCameraRight) * 0.5;
            vec3 halfH = (transpose(mat3(uModel)) * uCameraUp) * 0.5;
            vec3 h = aNormal.x * halfH;
            vec3 w = (aNormal.x * aNormal.z) * halfW;
            localPosition = (localPosition + corner.y * h) + corner.x * w;
            world = uModel * vec4(localPosition, 1.0);
        } else {
            world.xyz += (uCameraRight * corner.x * aNormal.z * aNormal.x +
                          uCameraUp * corner.y * aNormal.x) * 0.5;
        }
    }
    if (uSprite) {
        vWorldNormal = normalize(cross(uCameraRight, uCameraUp));
    } else {
        vWorldNormal = mat3(uModel) * localNormal;
    }
    // The native road permutation writes these values through oD0. The pixel
    // shader consumes the interpolated low normal and visibility bit directly.
    vNativeLowNormal = vWorldNormal;
    vNativeIsLighted = dot(vWorldNormal, normalize(uSunDirection)) > 0.0
            ? 1.0 : 0.0;
    vWorldTangent = mat3(uModel) * aTangent.xyz;
    vWorldBinormal = mat3(uModel) * aBinormal;
    if (uMaterialMode == 24 || uMaterialMode == 25) {
        // PDisp transports the vertex basis without normalizing it again
        // after interpolation. Its cross product uses the raw world normal.
        vWorldBinormal = vWorldNormal.y == 0.0 && vWorldNormal.z == 0.0
                ? vec3(0.0)
                : -normalize(vec3(0.0, -vWorldNormal.z, vWorldNormal.y));
        vWorldTangent = -cross(vWorldBinormal, vWorldNormal);
    }
    vTangentSign = uNativeUnitVectorCompression ? aNativeTangentSign : aTangent.w;
    vWorldPosition = world.xyz;
    vLocalPosition = localPosition;
    vWaterEyeVector = vec3(0.0);
    // Water, PDisp and Island windows share this disjoint eye-vector slot.
    if (uMaterialMode == 24 || uMaterialMode == 25)
        vWaterEyeVector = world.xyz - uCameraPosition;
    vWaterBumpCoordinates = vec4(0.0);
    // Bay's interior grid and water bump coordinates use disjoint materials.
    // Tex Pos Spec FCOut Tex FCInSph computes the grid before interpolation.
    if (uMaterialMode == 32)
        vWaterBumpCoordinates.xyz = (world.xyz - uBayGridOffset) * uBayInvGridSize;
    if (uNativeWaterEye) {
        // SeaTransPC3, RallyLake and IslandWindows subtract before rotating.
        vec3 waterPosition = uVisualProjectionCoordinates >= 2 ? aPackedWorldPosition : localPosition;
        vWaterEyeVector = uWaterVisualToWorld * (uWaterEyeInVisual - waterPosition);
        // SeaTransPC3 generates both bump coordinates in the visual frame
        // before interpolation. Preserve the compiled phase operation order.
        vec4 waterVertex = vec4(waterPosition, 1.0);
        if (uMaterialMode == 33) {
            vec3 screen = vec3(dot(waterVertex, uWaterScreenProjection[0]),
                               dot(waterVertex, uWaterScreenProjection[1]),
                               dot(waterVertex, uWaterScreenProjection[2]));
            vWaterBumpCoordinates = screen.xyzz;
        } else {
            vec2 waterWorld = vec2(dot(waterVertex, uWaterWorldX), dot(waterVertex, uWaterWorldZ));
            vec2 bump = waterWorld * uWaterParameters.x;
            float phase = uWaterParameters.y * uWaterTime;
            vWaterBumpCoordinates.xy = bump - phase * (vec2(1.27389, -0.8975) * 0.5);
            vWaterBumpCoordinates.zw = bump + phase;
        }
    }
    if (uNativeBayEye && (uMaterialMode == 31 || uMaterialMode == 32)) {
        // Both FCOut vertex programs subtract the eye in visual space,
        // rotate the vector, and only then interpolate it for the pixel shader.
        vec3 position = uVisualProjectionCoordinates == 2 ? aPackedWorldPosition : localPosition;
        precise vec3 eyeToPosition = position - uBayEyeInVisual;
        vWaterEyeVector = bayTransformDirection(uBayVisualToWorld, eyeToPosition);
        vWorldNormal = bayTransformDirection(mat3(uModel), localNormal);
    }
    vSpecularCoordinate = vec3(0.0);
    if (uNativeTunnelReflection) {
        // OriginalTunnelPC3 reflects the unnormalized visual-space vector
        // per vertex. Preserve the native graphics binary's Y-first dots
        // and fused reflection, not the post-VS inspector's compute order.
        precise vec3 incident = aPackedWorldPosition - uTunnelEyeVisual;
        precise float projectionY = incident.y * aTunnelPackedNormal.y;
        precise float projectionXY = fma(incident.x, aTunnelPackedNormal.x, projectionY);
        precise float projection = fma(incident.z, aTunnelPackedNormal.z, projectionXY);
        precise float twiceProjection = projection + projection;
        precise vec3 reflected = fma(vec3(-twiceProjection), aTunnelPackedNormal, incident);
        precise float squaredY = reflected.y * reflected.y;
        precise float squaredXY = fma(reflected.x, reflected.x, squaredY);
        precise float squared = fma(reflected.z, reflected.z, squaredXY);
        precise vec3 direction = squared > 0.0 ? reflected * inversesqrt(abs(squared)) : vec3(0.0);
        precise vec2 coordinateY = direction.y * vec2(uTunnelReflectionRows[0].y, uTunnelReflectionRows[1].y);
        precise vec2 coordinateXY = fma(vec2(direction.x),
                vec2(uTunnelReflectionRows[0].x, uTunnelReflectionRows[1].x), coordinateY);
        precise vec2 coordinateXYZ = fma(vec2(direction.z),
                vec2(uTunnelReflectionRows[0].z, uTunnelReflectionRows[1].z), coordinateXY);
        vSpecularCoordinate = vec3(
                coordinateXYZ + vec2(uTunnelReflectionRows[0].w, uTunnelReflectionRows[1].w), 0.0);
    }
    vSpecularEyeVector = vec3(0.0);
    vSpecularNormal = vec3(0.0);
    if (uNativeVertexSpecular || uNativePixelSpecular) {
        // CSpecL vertex variants reflect in visual space before rasterization.
        // The pixel variant transports the eye vector and raw normal instead.
        vec3 specularPosition = uWorldSpaceSpecular ? world.xyz : localPosition;
        vec3 specularNormal = uWorldSpaceSpecular ? vWorldNormal : localNormal;
        vSpecularEyeVector = uSpecularEyeVisual - specularPosition;
        vSpecularNormal = specularNormal;
        if (uNativeVertexSpecular) {
            // Written out as precise scalar operations: drivers expand
            // normalize, reflect and matrix products differently in
            // programs that read the uniforms from different places (the
            // resident windows' records).
            precise vec3 eyeOffset = specularPosition - uSpecularEyeVisual;
            precise float eyeSquared = eyeOffset.x * eyeOffset.x + eyeOffset.y * eyeOffset.y +
                    eyeOffset.z * eyeOffset.z;
            precise vec3 eyeToPosition = eyeOffset * inversesqrt(eyeSquared);
            precise float facing = specularNormal.x * eyeToPosition.x + specularNormal.y * eyeToPosition.y +
                    specularNormal.z * eyeToPosition.z;
            precise vec3 reflected = eyeToPosition - (2.0 * facing) * specularNormal;
            precise vec3 toLight = uSpecularVisualToLight[0] * reflected.x +
                    uSpecularVisualToLight[1] * reflected.y + uSpecularVisualToLight[2] * reflected.z;
            vSpecularCoordinate = -toLight;
        }
    }
    vColor = aColor;
    if (uMaterialMode == 43 && uNativeFixedSkyColor) {
        // Generated fixed-function COLOR0 is saturated before interpolation.
        vColor = clamp(uFixedSkyColor, 0.0, 1.0);
    }
    if (uMaterialMode == 63) {
        // TexPos Sprite HighQ PC3 runs after CPU billboard expansion. D3D9
        // clamps COLOR0 at the vertex output, before interpolation.
        vec3 position01 = localPosition * uCloudBBoxScale + uCloudBBoxOffset;
        vec3 eyeM11 = (uVDepEyeVisual * uCloudBBoxScale +
                uCloudBBoxOffset) * 2.0 - 1.0;
        vColor = clamp(vec4(position01, 1.0 - length(eyeM11) / 15.0),
                       0.0, 1.0);
    }
    if (uMaterialMode == 64) {
        // TexPos Sprite LowQ uses Init's prepared diagonal in COLOR0.
        // The native program subtracts each product before COLOR saturation.
        precise vec3 diagonal = fma(preparedSpriteColor.rgb, vec3(2.0), vec3(-1.0));
        precise float x = fma(-uSpecularLightDirectionVisual.x, diagonal.x, 0.5);
        precise float xy = fma(-uSpecularLightDirectionVisual.y, diagonal.y, x);
        precise float xyz = fma(-uSpecularLightDirectionVisual.z, diagonal.z, xy);
        vColor = vec4(0.0, 0.0, 0.0, clamp(xyz, 0.0, 1.0));
    }
    vWorldAmbientPrelight = vec3(0.0);
    vWorldDirectionalPrelight = vec3(0.0);
    if (uMaterialMode == 65) {
        // The fixed-function emulation lights each vertex (white material):
        // ambient + max(N.L, 0) * light, saturated into COLOR0.
        vWorldDirectionalPrelight = clamp(uAmbientColor + max(dot(vWorldNormal,
                normalize(uSunDirection)), 0.0) * uSunColor, 0.0, 1.0);
    }
    if ((uMaterialMode == 10 || uMaterialMode == 11) && !uHasGeneratedPrelight) {
        // PosPos[Tex]FresnelPC3 remaps the authored COLOR1 with
        // GbxPrelight_ScaleTrans and saturates it before it scales both
        // prelight colors: clamp(c14.x * COLOR1 + c14.y, 0, 1).
        vColor.rgb = clamp(fma(vec3(uVertexPrelightScaleTrans.x), aColor.rgb,
                vec3(uVertexPrelightScaleTrans.y)), 0.0, 1.0);
    }
    if (uNativeBaseDiffusePrelight) {
        // Both TexPosPC3 prelight branches consume the native visual-space
        // light direction and raw normal. Generated COLOR0 and authored
        // COLOR1 remain distinct through MAD, MUL and COLOR saturation.
        vec3 normal = uWorldSpaceSpecular ? vWorldNormal : localNormal;
        float directional = uMaterialMode == 38
                ? max(-uSpecularLightDirectionVisual.y, 0.0)
                : max(dot(normal, -uSpecularLightDirectionVisual), 0.0);
        vec3 ambient = uHasGeneratedPrelight ? aGeneratedPrelight.rgb : uAmbientColor;
        vec3 light = clamp(fma(uSunColor, vec3(directional), ambient), 0.0, 1.0);
        vec3 factor = aColor.rgb;
        if (uHasGeneratedPrelight) {
            vec3 remapped = clamp(fma(vec3(uVertexPrelightScaleTrans.x), aColor.rgb,
                    vec3(uVertexPrelightScaleTrans.y)), 0.0, 1.0);
            precise vec3 product = remapped * aGeneratedPrelight.a;
            factor = product;
        }
        precise vec3 ambientProduct = factor * ambient;
        precise vec3 directionalProduct = factor * light;
        vWorldAmbientPrelight = clamp(ambientProduct, 0.0, 1.0);
        vWorldDirectionalPrelight = clamp(directionalProduct, 0.0, 1.0);
        // NormY replaces the normal in visual space. Its optional fade
        // replaces both COLOR alphas after either prelight generator.
        vColor.a = uMaterialMode == 38 && uUseTransTreeMip
                ? clamp(uTransTreeMipAlpha, 0.0, 1.0) : 1.0;
    }
    if (uNativeTwoSidedDiffusePrelight) {
        // TexPos 2Sided PC3 has no normal dot. Generated COLOR0 is separate
        // from authored COLOR1; keep MAD, MUL and COLOR saturation boundaries.
        vec3 ambient = uHasGeneratedPrelight ? aGeneratedPrelight.rgb : uAmbientColor;
        precise vec3 sum = ambient + uDoubleSidedLightColor;
        vec3 factor = aColor.rgb;
        if (uHasGeneratedPrelight) {
            vec3 remapped = clamp(fma(vec3(uVertexPrelightScaleTrans.x), aColor.rgb,
                    vec3(uVertexPrelightScaleTrans.y)), 0.0, 1.0);
            precise vec3 product = remapped * aGeneratedPrelight.a;
            factor = product;
        }
        precise vec3 ambientProduct = factor * ambient;
        precise vec3 directionalProduct = factor * clamp(sum, 0.0, 1.0);
        vWorldAmbientPrelight = clamp(ambientProduct, 0.0, 1.0);
        vWorldDirectionalPrelight = clamp(directionalProduct, 0.0, 1.0);
        vColor.a = 1.0;
    } else if (!uNativeBaseDiffusePrelight && ((uMaterialMode >= 13 && uMaterialMode <= 19) || uMaterialMode == 34 ||
        uMaterialMode == 10 || uMaterialMode == 11 || uMaterialMode == 24 || uMaterialMode == 25 || uMaterialMode == 29 ||
        uMaterialMode == 31 || uMaterialMode == 32 ||
        uMaterialMode == 38 || uMaterialMode == 41 || uMaterialMode == 42 || uMaterialMode == 46 ||
        uMaterialMode == 48)) {
        // Native PC3 remaps authored COLOR1 before multiplying it
        // into the independently generated ambient/directional COLOR0.
        if (uMaterialMode == 38 && uUseTransTreeMip) vColor.a = uTransTreeMipAlpha;
        if (uHasGeneratedPrelight) {
            // The ordinary translucent permutation writes COLOR0.a = 1;
            // its separate TransTreeMip permutation is not activated here.
            if (uMaterialMode == 17 || uMaterialMode == 31 || uMaterialMode == 32)
                vColor.a = 1.0;
            vColor.rgb = clamp(aColor.rgb * uVertexPrelightScaleTrans.x +
                    uVertexPrelightScaleTrans.y, 0.0, 1.0);
            // Keep the authored visual normal unnormalized. NormY uses its
            // fixed up normal. Saturation precedes interpolation.
            vec3 lightInVisual = transpose(mat3(uModel)) * uSunDirection;
            if (uWorldSpacePrelight) {
                // Mode-0 TreePacked uses an identity model after SetMerge
                // has transformed its vertices and normals into world space.
                lightInVisual = uSunDirection;
                float squared = lightInVisual.y * lightInVisual.y +
                        lightInVisual.x * lightInVisual.x +
                        lightInVisual.z * lightInVisual.z;
                if (squared > 9.99999944e-11) lightInVisual *= 1.0 / sqrt(squared);
            } else if ((uMaterialMode >= 13 && uMaterialMode <= 18) || uMaterialMode == 34 ||
                       uMaterialMode == 10 || uMaterialMode == 11 || uMaterialMode == 24 || uMaterialMode == 25 || uMaterialMode == 29 ||
                       uMaterialMode == 31 || uMaterialMode == 32 || uMaterialMode == 41 ||
                       uMaterialMode == 42 || uMaterialMode == 46 || uMaterialMode == 48) {
                // LoadContext uses NUScaleSetInverse, then GPU_LoadCstFloats
                // normalizes the visual-space light (cases 45/51).
                mat3 scaledBasis = mat3(uModel);
                for (int axis = 0; axis < 3; ++axis) {
                    vec3 basis = scaledBasis[axis];
                    float squared = basis.y * basis.y + basis.x * basis.x +
                            basis.z * basis.z;
                    scaledBasis[axis] *= 1.0 / squared;
                }
                lightInVisual = transpose(scaledBasis) * uSunDirection;
                float squared = lightInVisual.y * lightInVisual.y +
                        lightInVisual.x * lightInVisual.x +
                        lightInVisual.z * lightInVisual.z;
                if (squared > 9.99999944e-11) lightInVisual *= 1.0 / sqrt(squared);
            }
            float directional = uMaterialMode == 38
                    ? max(uSunDirection.y, 0.0)
                    : max(dot(uWorldSpacePrelight ? vWorldNormal : localNormal,
                              lightInVisual), 0.0);
            if (uMaterialMode == 31 || uMaterialMode == 32) {
                // Retain the native SPIR-V multiply/add stages, before the
                // separate alpha/color products and interpolation.
                precise vec3 remapped = aColor.rgb * uVertexPrelightScaleTrans.x;
                vColor.rgb = clamp(remapped + uVertexPrelightScaleTrans.y, 0.0, 1.0);
                precise vec3 nativeFactor = vColor.rgb * aGeneratedPrelight.a;
                precise vec3 sunlight = uSunColor * directional;
                vWorldAmbientPrelight = aGeneratedPrelight.rgb * nativeFactor;
                vWorldDirectionalPrelight = clamp(sunlight +
                        aGeneratedPrelight.rgb, 0.0, 1.0) * nativeFactor;
            } else {
                vec3 factor = vColor.rgb * aGeneratedPrelight.a;
                vWorldAmbientPrelight = aGeneratedPrelight.rgb * factor;
                vWorldDirectionalPrelight = clamp(aGeneratedPrelight.rgb +
                        uSunColor * directional, 0.0, 1.0) * factor;
            }
        }
    }
    if (uMaterialMode == 2 || uMaterialMode == 3 ||
        (uMaterialMode >= 49 && uMaterialMode <= 51)) {
        // Grass/Soil PreLightGen VS programs write directional light to
        // COLOR0, not a normal for a new per-pixel Lambert calculation.
        vec3 normal = uWorldSpaceSpecular ? vWorldNormal : localNormal;
        vWorldDirectionalPrelight = clamp(uSunColor * max(
                dot(normal, -uSpecularLightDirectionVisual), 0.0), 0.0, 1.0);
    }
    vCloudLightOccProjection = vec3(0.0, 0.0, 1.0);
    if (uMaterialMode == 60) {
        // CPlugVisualSprite expands the point stream before CloudsPC2 runs.
        // Consequently the native shader shades and projects each generated
        // corner, not the archived point at the center of the quad.
        vec3 cloudLocalPosition = uSpritePrepared ? localPosition :
                (inverse(uModel) * vec4(world.xyz, 1.0)).xyz;
        // CloudsPC2.VHlsl shades each cloud vertex from its normalized solid
        // position. These five authored layers are literal shader constants.
        vec3 bboxPosition = cloudLocalPosition * uCloudBBoxScale +
                uCloudBBoxOffset;
        float layerIntensity;
        if (bboxPosition.y < 0.136) {
            layerIntensity = mix(0.2, 0.3,
                    clamp(bboxPosition.y / 0.136, 0.0, 1.0));
        } else if (bboxPosition.y < 0.232) {
            layerIntensity = mix(0.3, 0.4,
                    clamp((bboxPosition.y - 0.136) /
                                  (0.232 - 0.136), 0.0, 1.0));
        } else if (bboxPosition.y < 0.384) {
            layerIntensity = mix(0.4, 0.7,
                    clamp((bboxPosition.y - 0.232) /
                                  (0.384 - 0.232), 0.0, 1.0));
        } else {
            layerIntensity = mix(0.7, 1.0,
                    clamp((bboxPosition.y - 0.384) /
                                  (1.0 - 0.384), 0.0, 1.0));
        }
        vec3 bboxDirection = bboxPosition * 2.0 - 1.0;
        // CloudsPC2 shades in visual space. Transform the world-space weather
        // direction back through this cloud root's authored Y rotation.
        vec3 localLightDirection = normalize(
                inverse(mat3(uModel)) * normalize(uSunDirection));
        float lightIntensity = 0.5 + 0.5 * dot(
                bboxDirection, localLightDirection);
        // CloudsPC2 fades over the last 5000 units before the native
        // 50000-unit visibility limit. The normalized solid radius expands
        // the transition so a cloud disappears as a volume instead of a
        // plane cutting through it.
        float eyeDepth = dot(
                world.xyz - uCameraPosition, uCameraForward);
        float distanceFade = clamp(
                (50000.0 - eyeDepth) / 5000.0, 0.0, 1.0);
        float opacity = clamp(
                1.0 + (distanceFade - 1.0) *
                              (sqrt(abs(dot(bboxDirection,
                                            bboxDirection))) + 1.0),
                0.0, 1.0);
        vColor = vec4(mix(uSkyCloudsMin, uSkyCloudsMax,
                          clamp(lightIntensity * layerIntensity,
                                0.0, 1.0)),
                      opacity);
        vec4 lightOccProjection = uCloudLightOccProjection *
                vec4(uCloudLightOccLocal ? cloudLocalPosition : world.xyz, 1.0);
        // Prepared sprites consume native CPU-composed rows in visual space;
        // unsupported sprite expansion retains the legacy world-space path.
        vCloudLightOccProjection = vec3(
                lightOccProjection.x,
                lightOccProjection.y,
                lightOccProjection.w);
    }
    // Direct3D DDS data and TMUF mesh UVs both use a top-left texture origin.
    // Authored programs pass TcDiffuse through. A native-oriented DDS must
    // not acquire a rounded 1-v before interpolation.
    vUv = uNativeDiffuseRows ? aUv : vec2(aUv.x, 1.0 - aUv.y);
    vWaterFogAlphaUv = aUv;
    if (uSprite && uMaterialMode == 60) {
        // CPlugVisualSprite stores the CloudsPC2 4x4 atlas selector in the
        // integer payload reinterpreted by the classic normal stream.
        // Native VS output confirms D3D tile coordinates (x/4, y/4), with
        // selector 0 at the upper-left and rows advancing downward.
        uint tile = floatBitsToUint(aNormal.y);
        vec2 nativeSpriteUv =
                (vec2(float(tile & 3u), float(tile >> 2u)) + aUv) * 0.25;
        // The live D3D9 cloud resource retains vertically flipped compressed
        // rows, so its captured VS coordinate is used without GL's ordinary
        // DDS-coordinate conversion.
        vUv = nativeSpriteUv;
    }
    if (uSprite && (uMaterialMode == 63 || uMaterialMode == 64)) {
        uint tile = uSpriteUseAtlas ? floatBitsToUint(aNormal.y) : 0u;
        if (tile >= uSpriteAtlasGrid.x * uSpriteAtlasGrid.y) tile = 0u;
        vec2 nativeSpriteUv = (vec2(float(tile % uSpriteAtlasGrid.x),
                float(tile / uSpriteAtlasGrid.x)) + aUv) /
                vec2(uSpriteAtlasGrid);
        vUv = vec2(nativeSpriteUv.x, 1.0 - nativeSpriteUv.y);
    }
    vUv1 = vec2(aUv1.x, 1.0 - aUv1.y);
    vUv2 = vec2(aUv2.x, 1.0 - aUv2.y);
    if (uMaterialMode == 57) {
        // AlpineTunnelGlowVolumePC2: COLOR0.a is GbxTransTreeMip.x times
        // the material's diffuse alpha (applied by the pixel stage);
        // TEXCOORD1 is the visual-space reflection of the eye ray through
        // GbxVReflectToTexCoord1 (scale and offset one half).
        vec3 eyeInVisual = (inverse(uModel) * vec4(uCameraPosition, 1.0)).xyz;
        vec3 reflected = normalize(reflect(localPosition - eyeInVisual, localNormal));
        vec2 reflectUv = reflected.xy * 0.5 + 0.5;
        vUv1 = vec2(reflectUv.x, 1.0 - reflectUv.y);
        vColor.a = uUseTransTreeMip ? uTransTreeMipAlpha : 1.0;
    }
    vec2 nativePreLightSource = uPreLightUvIndex == 1 ? aUv1 :
            (uPreLightUvIndex == 2 ? aUv2 : aUv);
    vec2 nativePreLightUv =
            nativePreLightSource * uPreLightScaleOffset.xy +
            uPreLightScaleOffset.zw;
    vPreLightUv = vec2(
            nativePreLightUv.x, 1.0 - nativePreLightUv.y);
    // Preserve the asymmetric float products uploaded by
    // CFuncShaderLayerUV.  Rebuilding these rows from rounded normalized
    // axes moves the projected cloud texture even when the material clock
    // itself is exact.
    vec2 nativeCloudUv = vec2(
            world.x * 3.0492933178472015e-10 -
                    world.y * 0.00035355339059606194 +
                    world.z * 0.0003535534196998924,
            world.x * 0.00040824819006957114 +
                    world.y * 0.00020412444428075105 -
                    world.z * 0.00020412422600202262);
    nativeCloudUv += vec2(uCloudPhase);
    if (uUseNativeCloudUv) {
        vec3 cloudPosition = (uVisualProjectionCoordinates == 2 ||
                uVisualProjectionCoordinates == 3) ? aPackedWorldPosition : localPosition;
        nativeCloudUv = vec2(
                dot(vec4(cloudPosition, 1.0), uCloudUvRows[0]),
                dot(vec4(cloudPosition, 1.0), uCloudUvRows[1]));
        if (uMaterialMode == 64) {
            for (int row = 0; row < 2; ++row) {
                precise float yw = fma(cloudPosition.y, uCloudUvRows[row].y, uCloudUvRows[row].w);
                precise float xyw = fma(cloudPosition.x, uCloudUvRows[row].x, yw);
                precise float xyz = fma(cloudPosition.z, uCloudUvRows[row].z, xyw);
                nativeCloudUv[row] = xyz;
            }
        }
    }
    vCloudUv = vec2(nativeCloudUv.x, 1.0 - nativeCloudUv.y);
    vec2 nativeBlend1Uv = vec2(
            dot(world, uGrassUvRows[0]), dot(world, uGrassUvRows[1]));
    vec2 nativeBlend2Uv = vec2(
            dot(world, uGrassUvRows[2]), dot(world, uGrassUvRows[3]));
    vec2 nativeBlendMaskUv = vec2(
            dot(world, uGrassUvRows[4]), dot(world, uGrassUvRows[5]));
    vec2 nativeStripeUv = vec2(
            dot(world, uGrassUvRows[6]), dot(world, uGrassUvRows[7]));
    if (uNativeTerrainUv != 0) {
        vec4 terrainPosition = vec4(uVisualProjectionCoordinates >= 2
                ? aPackedWorldPosition : localPosition, 1.0);
        nativeBlend1Uv = vec2(terrainDot4(terrainPosition, uTerrainUvRows[0]),
                              terrainDot4(terrainPosition, uTerrainUvRows[1]));
        if (uNativeTerrainUv >= 3) {
            nativeBlend2Uv = vec2(terrainDot4(terrainPosition, uTerrainUvRows[2]),
                                  terrainDot4(terrainPosition, uTerrainUvRows[3]));
            nativeBlendMaskUv = vec2(terrainDot4(terrainPosition, uTerrainUvRows[4]),
                                     terrainDot4(terrainPosition, uTerrainUvRows[5]));
        }
        if (uNativeTerrainUv == 4)
            nativeStripeUv = vec2(terrainDot4(terrainPosition, uTerrainUvRows[6]),
                                  terrainDot4(terrainPosition, uTerrainUvRows[7]));
    } else if (uMaterialMode == 18 || uMaterialMode == 19 ||
               uMaterialMode == 49 || uMaterialMode == 51) {
        nativeBlend2Uv = nativeBlendMaskUv = nativeBlend1Uv;
    }
    vGrassBlend1Uv = vec2(nativeBlend1Uv.x, 1.0 - nativeBlend1Uv.y);
    vGrassBlend2Uv = vec2(nativeBlend2Uv.x, 1.0 - nativeBlend2Uv.y);
    vGrassBlendMaskUv = vec2(
            nativeBlendMaskUv.x, 1.0 - nativeBlendMaskUv.y);
    vGrassStripeUv = vec2(nativeStripeUv.x, 1.0 - nativeStripeUv.y);
    vec3 vehicleLocal = vec3(uVehicleWorldToLocal * world);
    vec2 lightFromMapNdc = vec2(
            -(vehicleLocal.x - uLightFromMapCenterHalf.x) /
                    uLightFromMapCenterHalf.z,
            (vehicleLocal.z - uLightFromMapCenterHalf.y) /
                    uLightFromMapCenterHalf.w);
    // The live Stadium/Sunset vehicle program uploads the first 2x2 atlas
    // cell as U=-0.133864492*x+0.25, V=0.0696059018*z+0.754698753.
    // D3D's first cell is therefore the upper-left OpenGL texture cell.
    vLightFromMapUv = lightFromMapNdc * 0.25 + vec2(0.25, 0.75);
    vVehicleLocalLighting = vec3(0.0);
    vVehicleDiffuseLighting = vec3(0.0);
    // The Play Against ghost's late fixed-function pass uses untextured
    // vertex lighting. These are the exact native D3D material/light rows:
    // cF253, cF252, and cF9.a from event 3370.
    const vec3 ghostAmbient = vec3(149.0, 132.0, 154.0) / 255.0;
    const vec3 ghostDirectional = vec3(255.0, 143.0, 57.0) / 255.0;
    float ghostLight = max(
            dot(vWorldNormal, normalize(uSunDirection)), 0.0);
    vGhostOverlayColor = vec4(
            clamp(ghostAmbient + ghostDirectional * ghostLight,
                  0.0, 1.0),
            0.4);
    vVDepDiffuse = vec4(0.0);
    vVDepEyeXW = vec4(0.0);
    if (uMaterialMode == 22) {
        vec3 projectedLocal = localPosition;
        projectedLocal.y *= clamp(
                vdepEyeAbsZ - uVDepTreeMipMaxZ * 0.5, 0.0, 1.0);
        vec4 projectedWorld = uModel * vec4(projectedLocal, 1.0);
        vVDepDiffuse = uVDepViewProjection * projectedWorld;
        float startZ = 2.0 * abs(vdepEyeToPosition.y);
        float slideZ = 0.4 * clamp(
                1.0 - abs(vdepEyeToPosition.z) /
                        max(startZ, 1e-20), 0.0, 1.0);
        if (localPosition.y < 0.01) {
            localPosition.z -= slideZ * sign(vdepEyeToPosition.z);
            world = uModel * vec4(localPosition, 1.0);
            vWorldPosition = world.xyz;
            vLocalPosition = localPosition;
        }
        vdepEyeToPosition = localPosition - uVDepEyeVisual;
        vVDepEyeXW.w = vdepEyeToPosition.z;
        vVDepEyeXW.x = 0.5 *
                (vVDepEyeXW.w + vdepEyeToPosition.x * 2.0);
        vec3 worldAxis = mat3(uModel) * vec3(1.0, 0.0, 0.0);
        vUv = vec2(0.2 * dot(world.xyz, worldAxis) + aUv.x,
                   1.0 - aUv.y);
    }
    if (uVehicleMaterial) {
        // CarSkinMultiSpecPC3 runs DoLightBall8/DoLightSpot8 before its
        // visual-to-world transform. This matters for suspension visuals:
        // their live axis stretch is nonuniform, so world-space lighting is
        // not equivalent. Native cF24..38 contain positions and cone axes
        // transformed into this visual space; the cone axes deliberately
        // retain their post-transform length.
        mat4 worldToVisual = inverse(uModel);
        mat3 worldToVisualDirection = mat3(worldToVisual);
        vec3 vertexNormal = localNormal;
        for (int lightIndex = 0; lightIndex < 32; ++lightIndex) {
            if (lightIndex >= uLocalLightCount) {
                break;
            }
            vec3 visualLightPosition = vec3(
                    worldToVisual * vec4(
                            uLocalLightPositionInvCosRange[lightIndex].xyz,
                            1.0));
            vec3 toLight = visualLightPosition - localPosition;
            float distanceSquared = dot(toLight, toLight);
            vec3 lightDirection = toLight * inversesqrt(
                    max(distanceSquared, 1e-8));
            float attenuation = max(
                    1.0 - distanceSquared *
                            uLocalLightColorInvRadius2[lightIndex].w,
                    0.0);
            if (uLocalLightIsSpot[lightIndex] != 0) {
                vec3 visualLightDirection =
                        worldToVisualDirection *
                        uLocalLightDirectionCosOuter[lightIndex].xyz;
                float cone = clamp(
                        (dot(lightDirection,
                             -visualLightDirection) -
                         uLocalLightDirectionCosOuter[lightIndex].w) *
                                uLocalLightPositionInvCosRange[lightIndex].w,
                        0.0, 1.0);
                // Common.VHlsl::DoLightSpot multiplies by the saturated
                // cone value directly. GxLight's falloff field is used by
                // the hemisphere light selection path, not this PC3 vertex
                // lighting function.
                attenuation *= cone;
            }
            vVehicleLocalLighting +=
                    max(dot(vertexNormal, lightDirection), 0.0) *
                    attenuation *
                    uLocalLightColorInvRadius2[lightIndex].rgb;
        }
        vVehicleDiffuseLighting = vVehicleLocalLighting +
                // uSunDirection points toward the source and is therefore
                // -GbxLightDirDir0 from the installed vehicle HLSL.
                uSunColor * max(
                        dot(vertexNormal, normalize(
                                worldToVisualDirection * uSunDirection)),
                        0.0);
        // D3D color outputs are saturated before pixel-shader interpolation.
        vVehicleLocalLighting = clamp(vVehicleLocalLighting, 0.0, 1.0);
        vVehicleDiffuseLighting = clamp(
                vVehicleDiffuseLighting, 0.0, 1.0);
    }
    vec4 visualPosition = vec4(uVisualProjectionCoordinates >= 2
            ? aPackedWorldPosition : localPosition, 1.0);
    vNativeFogFactor = clamp(
            dot(uNativeFogPlane, visualPosition), 0.0, 1.0);
    bool nativeRaster = uNativeRaster && uVisualProjectionCoordinates != 0;
    if (nativeRaster) {
        // Native DP4 keeps four guarded products and left-associated sums.
        // Constrain position only; lighting and camera varyings stay independent.
        // The components go to a local first: NVIDIA drops gl_Position
        // writes through a dynamic index.
        mat4 rows = transpose(uVisualProjection);
        vec4 nativePosition;
        for (int component = 0; component < 4; ++component) {
            vec4 a = mix(visualPosition, vec4(0.0), equal(rows[component], vec4(0.0)));
            vec4 b = mix(rows[component], vec4(0.0), equal(visualPosition, vec4(0.0)));
#ifdef GL_ARB_gpu_shader5
            precise float coordinate = ((a.x * b.x + a.y * b.y) + a.z * b.z) + a.w * b.w;
#else
            float coordinate = ((a.x * b.x + a.y * b.y) + a.z * b.z) + a.w * b.w;
#endif
            nativePosition[component] = coordinate;
        }
        gl_Position = nativePosition;
    } else if (uVisualProjectionCoordinates != 0) {
        gl_Position = uVisualProjection * visualPosition;
        gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;
    } else {
        gl_Position = uViewProjection * world;
    }
    // Carry the selected native subpixel viewport origin into clip space when
    // rendering through an integral GL viewport.
    if (!nativeRaster) gl_Position.xy += gl_Position.w *
            vec2(uInverseViewport.x * uViewportOriginXScale,
                 -uInverseViewport.y * uViewportOriginYScale);
    gl_ClipDistance[0] = uClipEnabled && !uIgnoreUserClipPlanes
            ? dot(world, uClipPlane) : 1.0;
}
