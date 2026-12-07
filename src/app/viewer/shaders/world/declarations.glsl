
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
uniform bool uProjectedSpecular;
uniform bool uSunSpaceParaSphere;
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
uniform bool uGrassLightMap;
uniform bool uZeroOutputAlpha;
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
uniform float uMaterialDiffuseAlpha;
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

