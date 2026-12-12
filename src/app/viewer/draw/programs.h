#pragma once

// The renderer's GPU programs, each with the uniform slots and bindings its
// draws set (built by Renderer::Build*Program, draw/programs.cpp and the
// passes' files).

#include "app/vk/gpu.h"

#include <array>
#include <future>
#include <memory>
#include <vector>
#include <string>

namespace foreverviewer {

// The world program (world.vert/world.frag): its program, its uniform slots and
// storage bindings, and its resident variant made in the background.
struct WorldProgram {
    std::unique_ptr<vk::Program> program;
    // The race program's storage bindings: per-draw slots, prelight and
    // packed position streams, lights (-1 where it has none).
    std::array<int, 4> drawDataBindings{-1, -1, -1, -1};
    vk::Constant deferredPrepassSlot;
    std::unique_ptr<vk::Program> deferredFlipProgram;
    vk::Constant deferredFlipSourceSlot;
    vk::Constant viewProjectionSlot;
    vk::Constant visualProjectionSlot;
    vk::Constant visualProjectionCoordinatesSlot;
    vk::Constant nativeRasterSlot;
    vk::Constant nativeDiffuseRowsSlot;
    vk::Constant inverseViewportSlot;
    vk::Constant viewportOriginXScaleSlot;
    vk::Constant viewportOriginYScaleSlot;
    vk::Constant modelSlot;
    vk::Constant tintSlot;
    vk::Constant textureSlot;
    vk::Constant hasTextureSlot;
    vk::Constant useAlphaSlot;
    vk::Constant alphaCompareSlot;
    vk::Constant alphaReferenceSlot;
    vk::Constant debugInstanceSlot;
    vk::Constant noDiscardSlot;
    vk::Constant debugInstanceColorSlot;
    vk::Constant ghostOverlaySlot;
    vk::Constant normalTextureSlot;
    vk::Constant hasNormalTextureSlot;
    vk::Constant specularTextureSlot;
    vk::Constant hasSpecularTextureSlot;
    vk::Constant selfIllumTextureSlot;
    vk::Constant hasSelfIllumTextureSlot;
    vk::Constant lightingTextureSlot;
    vk::Constant hasLightingTextureSlot;
    vk::Constant generatedLightingSlot;
    vk::Constant preLightScaleOffsetSlot;
    vk::Constant hasPreLightMappingSlot;
    vk::Constant preLightUvIndexSlot;
    vk::Constant grassUvRowsSlot;
    vk::Constant nativeTerrainUvSlot;
    vk::Constant terrainUvRowsSlot;
    vk::Constant grassLightingScaleSlot;
    vk::Constant cloudPhaseSlot;
    vk::Constant cloudUvRowsSlot;
    vk::Constant useNativeCloudUvSlot;
    vk::Constant vehicleWorldToLocalSlot;
    vk::Constant lightFromMapCenterHalfSlot;
    vk::Constant lightFromMapTextureSlot;
    vk::Constant hasLightFromMapSlot;
    vk::Constant cloudTextureSlot;
    vk::Constant skipCloudTextureSlot;
    vk::Constant grassLightMapSlot;
    vk::Constant zeroOutputAlphaSlot;
    vk::Constant hasCloudTextureSlot;
    vk::Constant cloudBBoxScaleSlot;
    vk::Constant cloudBBoxOffsetSlot;
    vk::Constant cloudLightOccProjectionSlot;
    vk::Constant cloudLightOccLocalSlot;
    vk::Constant cloudLightOccColorSlot;
    vk::Constant materialModeSlot;
    vk::Constant vertexColorIsPrelightSlot;
    vk::Constant nativeWarpLightingSlot;
    vk::Constant nativeWarpScreenShadowSlot;
    vk::Constant worldTextureAnisotropicSlot;
    vk::Constant nativeStartLogoSlot;
    vk::Constant nativeRoadGridSlot;
    vk::Constant nativeWarpMaterialSlot;
    vk::Constant nativeFogEnabledSlot;
    vk::Constant nativeWorldFogEnabledSlot;
    vk::Constant nativeFogColorSlot;
    vk::Constant nativeFogPlaneSlot;
    vk::Constant backgroundDepthTextureSlot;
    vk::Constant backgroundDepthReadySlot;
    vk::Constant subVisualWeightSlot;
    vk::Constant materialDebugModeSlot;
    vk::Constant blend2TextureSlot;
    vk::Constant blendMaskTextureSlot;
    vk::Constant stripeTextureSlot;
    vk::Constant occlusionTextureSlot;
    vk::Constant preLightTextureSlot;
    vk::Constant maskTextureSlot;
    vk::Constant dirtTextureSlot;
    vk::Constant hasDirtTextureSlot;
    vk::Constant translucentTextureSlot;
    vk::Constant hasTranslucentTextureSlot;
    vk::Constant vehicleGlassPassSlot;
    vk::Constant vehicleHemiPositionSlot;
    vk::Constant vehicleDirtIntensityGlossSlot;
    vk::Constant fresnelTextureSlot;
    vk::Constant hasFresnelTextureSlot;
    vk::Constant environmentTextureSlot;
    vk::Constant paraSphereTextureSlot;
    vk::Constant bayGridOffsetSlot;
    vk::Constant nativeBayEyeSlot;
    vk::Constant bayEyeInVisualSlot;
    vk::Constant bayVisualToWorldSlot;
    vk::Constant bayInvGridSizeSlot;
    vk::Constant baySphereScaleSlot;
    vk::Constant hasEnvironmentTextureSlot;
    vk::Constant environmentStrengthSlot;
    vk::Constant ambientCubeTextureSlot;
    vk::Constant skyHorizonTextureSlot;
    vk::Constant skyCloudsMinSlot;
    vk::Constant skyCloudsMaxSlot;
    vk::Constant skyGradientUSlot;
    vk::Constant skyGradientVSlot;
    vk::Constant nativeFixedSkyColorSlot;
    vk::Constant fixedSkyColorSlot;
    vk::Constant cameraPositionSlot;
    vk::Constant sunDirectionSlot;
    vk::Constant sunColorSlot;
    vk::Constant lightGenScaleTransSlot;
    vk::Constant packedPreLightSlot;
    vk::Constant ambientColorSlot;
    vk::Constant vertexPrelightScaleTransSlot;
    vk::Constant hasGeneratedPrelightSlot;
    vk::Constant worldSpacePrelightSlot;
    vk::Constant hasPackedWorldPositionSlot;
    vk::Constant streamPullSlot;
    vk::Constant nativeVertexSpecularSlot;
    vk::Constant nativeTunnelReflectionSlot;
    vk::Constant skipFakeSpecTextureSlot;
    vk::Constant worldSpecularSamplerSkipsSlot;
    vk::Constant tunnelEyeVisualSlot;
    vk::Constant tunnelReflectionRowsSlot;
    vk::Constant nativePixelSpecularSlot;
    vk::Constant specularLightDirectionVisualSlot;
    vk::Constant nativeBaseDiffusePrelightSlot;
    vk::Constant nativeTwoSidedDiffusePrelightSlot;
    vk::Constant doubleSidedLightColorSlot;
    vk::Constant worldSpaceSpecularSlot;
    vk::Constant specularEyeVisualSlot;
    vk::Constant specularVisualToLightSlot;
    vk::Constant useTransTreeMipSlot;
    vk::Constant transTreeMipAlphaSlot;
    vk::Constant materialDiffuseAlphaSlot;
    vk::Constant materialAmbientColorSlot;
    vk::Constant materialEmissiveColorSlot;
    vk::Constant turboRouletteRgbSlot;
    vk::Constant trafficLightPhaseSlot;
    vk::Constant selfIllumCSpecLSlot;
    vk::Constant projectedSpecularSlot;
    vk::Constant sunSpaceParaSphereSlot;
    vk::Constant soilWithoutOcclusionSlot;
    vk::Constant alpineSignsPhaseSlot;
    vk::Constant materialAnimationSlot;
    vk::Constant vehicleRgbLightFromMapSlot;
    vk::Constant vehicleLightFromMapAdMappingSlot;
    vk::Constant vehicleMaterialSlot;
    vk::Constant localLightCountSlot;
    vk::Constant localLightColorInvRadius2Slot;
    vk::Constant localLightPositionInvCosRangeSlot;
    vk::Constant localLightDirectionCosOuterSlot;
    vk::Constant localLightIsSpotSlot;
    vk::Constant localLightFalloffSlot;
    vk::Constant hemiLightCountSlot;
    vk::Constant hemiLightColorAttenuationSlot;
    vk::Constant hemiLightDirectionSlot;
    vk::Constant hemiSpecTextureSlot;
    vk::Constant cubeInvHemiTextureSlot;
    vk::Constant hasNormalizationCubeSlot;
    vk::Constant hasHemiSpecSlot;
    vk::Constant worldToHemiSlot;
    vk::Constant spriteSlot;
    vk::Constant nativeUnitVectorCompressionSlot;
    vk::Constant spritePreparedSlot;
    vk::Constant spriteExpandSlot;
    vk::Constant spriteAxesSlot;
    vk::Constant spriteCornerColorsSlot;
    vk::Constant spriteAtlasGridSlot;
    vk::Constant spriteUseAtlasSlot;
    vk::Constant spriteSunDirectionSlot;
    vk::Constant cameraRightSlot;
    vk::Constant cameraUpSlot;
    vk::Constant lightViewProjectionsSlot;
    vk::Constant shadowTexturesSlot;
    vk::Constant shadowSplitWeightsSlot;
    vk::Constant shadowFirstSplitSlot;
    vk::Constant cameraForwardSlot;
    vk::Constant receivesShadowsSlot;
    vk::Constant clipPlaneSlot;
    vk::Constant clipEnabledSlot;
    vk::Constant ignoreUserClipPlanesSlot;
    vk::Constant waterReflectionTextureSlot;
    vk::Constant waterRefractionTextureSlot;
    vk::Constant waterReflectionProjectionSlot;
    vk::Constant waterScreenProjectionSlot;
    vk::Constant waterRefractionProjectionSlot;
    vk::Constant waterTimeSlot;
    vk::Constant foamTimeSlot;
    vk::Constant waterParametersSlot;
    vk::Constant nativeWaterEyeSlot;
    vk::Constant waterEyeInVisualSlot;
    vk::Constant waterVisualToWorldSlot;
    vk::Constant waterWorldXSlot;
    vk::Constant waterWorldZSlot;
    vk::Constant waterFogPassSlot;
    vk::Constant waterFogTextureSlot;
    vk::Constant waterFogPlaneSlot;
    vk::Constant waterFogFractionPlaneSlot;
    vk::Constant waterFogDepthSlot;
    vk::Constant waterFogTiledSlot;
    vk::Constant waterFogHasAlphaSlot;
    vk::Constant waterFogDayTimeSlot;
    vk::Constant vdepTextureSlot;
    vk::Constant vdepEyeVisualSlot;
    vk::Constant vdepTreeMipMaxZSlot;
    vk::Constant vdepViewProjectionSlot;
    // The vehicle headlight projector's world pass (see DrawHeadlightProjector).
    vk::Constant headlightPassSlot;
    vk::Constant headlightProjectionSlot;
    vk::Constant headlightPositionSlot;
    vk::Constant headlightColorSlot;
    vk::Constant headlightTextureSlot;
    vk::Constant deferredMaskSlot, deferredOcclusionSlot, ambientOccMidGraySlot, shadowBaseOnlySlot;
    std::future<void> residentVariant;
};

// The sky program and slots.
struct SkyProgram {
    std::unique_ptr<vk::Program> program;
    vk::Constant inverseViewProjectionSlot;
    vk::Constant waterEnvironmentSlot;
    vk::Constant environmentTextureSlot;
    vk::Constant textureSlot;
    vk::Constant colorTextureSlot;
    vk::Constant hasColorTextureSlot;
    vk::Constant cloudsMinFallbackSlot;
    vk::Constant cloudsMaxFallbackSlot;
};

// The HUD program and slots.
struct HudProgram {
    std::unique_ptr<vk::Program> program;
    vk::Constant textureSlot;
    vk::Constant hasTextureSlot;
    vk::Constant fontSupersampleSlot;
    vk::Constant colorSlot;
    vk::Constant sizeSlot;
    vk::Constant radiusSlot;
};

// The vehicle hemisphere program and slots.
struct HemiProgram {
    std::unique_ptr<vk::Program> program;
    vk::Constant normalTextureSlot;
    vk::Constant passColorAttenuationSlot;
    vk::Constant passDirectionSlot;
    vk::Constant passWorldToHemiSlot;
    vk::Constant passDiffuseExponentSlot;
    vk::Constant passAlphaExponentSlot;
    vk::Constant passInverseTargetSizeSlot;
};

// The directional shadow caster programs, slots and storage bindings.
struct ShadowPrograms {
    std::unique_ptr<vk::Program> program;
    std::unique_ptr<vk::Program> opaqueProgram;
    // The programs expanding prepared sprites' quads from their points
    // (see ShadowVertexShader), alpha-tested and opaque.
    std::unique_ptr<vk::Program> spriteProgram;
    std::unique_ptr<vk::Program> opaqueSpriteProgram;
    // The shadow programs' storage bindings: per-draw slots, packed
    // positions.
    std::array<int, 2> blockBindings{-1, -1};
    vk::Constant lightViewProjectionSlot;
    vk::Constant textureSlot;
    vk::Constant alphaCompareSlot;
    vk::Constant alphaReferenceSlot;
    // The game's caster programs as GLSL (alpha-tested, opaque; see
    // NativeGameCasterVertexGlsl), once tried; programs replaced since.
    std::array<std::string, 2> gameVertex;
    bool gameTried = false;
    std::vector<std::unique_ptr<vk::Program>> retired;
};

// The vehicle shadow caster, blur and receiver programs and slots.
struct VehicleShadowPrograms {
    std::unique_ptr<vk::Program> casterProgram;
    std::unique_ptr<vk::Program> blurProgram;
    std::unique_ptr<vk::Program> receiverProgram;
    // The receiver program's per-draw slots binding.
    int receiverSlotsBinding = -1;
    vk::Constant casterModelSlot;
    vk::Constant casterViewProjectionSlot;
    vk::Constant casterFactorSlot;
    vk::Constant casterSubVisualWeightSlot;
    vk::Constant blurTextureSlot;
    vk::Constant blurDirectionSlot;
    vk::Constant receiverViewProjectionSlot;
    vk::Constant receiverInverseViewportSlot;
    vk::Constant receiverProjectorSlot;
    vk::Constant receiverLightDirectionSlot;
    vk::Constant receiverDistanceFadePlaneSlot;
    vk::Constant receiverSurfaceAttenuationSlot;
    vk::Constant receiverTextureSlot;
    vk::Constant receiverDistanceRampTextureSlot;
    vk::Constant receiverBoundsMinimumSlot;
    vk::Constant receiverBoundsMaximumSlot;
    vk::Constant receiverClipVolumeSlot;
    // The pass of a sun shadow receiver whose shader takes no shadow.
    std::unique_ptr<vk::Program> shadowlessProgram;
    vk::Constant shadowlessModelSlot, shadowlessViewProjectionSlot, shadowlessInverseViewportSlot,
            shadowlessShadowProjectionSlot, shadowlessSunDirectionSlot, shadowlessSubVisualWeightSlot,
            shadowlessShadowTextureSlot, shadowlessVolumeColorSlot;
};

// The vehicle projector program and slots.
struct VehicleProjectorProgram {
    // The projector program reads batched draws' uModel from per-draw slots.
    bool projectorDrawData = false;
    std::unique_ptr<vk::Program> program;
    vk::Constant viewProjectionSlot;
    vk::Constant viewportOffsetSlot;
    vk::Constant modelSlot;
    vk::Constant worldToLocalSlot;
    vk::Constant centerHalfSlot;
    vk::Constant depthCenterHalfSlot;
    vk::Constant depthScaleOffsetSlot;
    vk::Constant uvScaleOffsetSlot;
    vk::Constant textureSlot;
    vk::Constant subVisualWeightSlot;
};

// The light from map programs and slots.
struct LightFromMapProgram {
    std::unique_ptr<vk::Program> program;
    std::unique_ptr<vk::Program> mipProgram;
    vk::Constant modelSlot;
    vk::Constant worldToLocalSlot;
    vk::Constant cameraCenterHalfSlot;
    vk::Constant cameraDepthCenterHalfSlot;
    vk::Constant cameraToWhiteSlot;
    vk::Constant rasterOffsetSlot;
    vk::Constant subVisualWeightSlot;
    vk::Constant preLightScaleOffsetSlot;
    vk::Constant preLightUvIndexSlot;
    vk::Constant preLightTextureSlot;
    vk::Constant packedPreLightSlot;
    vk::Constant lightGenScaleTransSlot;
    vk::Constant mipTextureSlot;
    vk::Constant mipSourceLevelSlot;
};

// The lamp reflection program and slots.
struct LampReflectionProgram {
    // Lamps reflected on glossy receivers (DrawLampReflections): program,
    // vertex layout and falloff texture.
    std::unique_ptr<vk::Program> program;
    vk::Constant viewProjectionSlot;
    vk::Constant textureSlot;
};

// The clouds' light occlusion programs and slots.
struct CloudLightOccProgram {
    std::unique_ptr<vk::Program> program;
    std::unique_ptr<vk::Program> copyProgram;
    vk::Constant modelSlot;
    vk::Constant spritePreparedSlot;
    vk::Constant spriteExpandSlot;
    vk::Constant spriteAxesSlot;
    vk::Constant visualProjectionSlot;
    vk::Constant inverseViewportSlot;
    vk::Constant cameraPositionSlot;
    vk::Constant cameraRightSlot;
    vk::Constant cameraUpSlot;
    vk::Constant rightSlot;
    vk::Constant upSlot;
    vk::Constant forwardSlot;
    vk::Constant cotHalfFovSlot;
    vk::Constant underBlendSlot;
    vk::Constant fadeBoundsMinimumSlot;
    vk::Constant fadeBoundsInverseExtentSlot;
    vk::Constant atlasTextureSlot;
    vk::Constant copyTextureSlot;
};

// The vehicle flare programs and slots.
struct VehicleFlareProgram {
    std::unique_ptr<vk::Program> program;
    std::unique_ptr<vk::Program> occlusionProgram;
    vk::Constant viewProjectionSlot;
    vk::Constant centerSizeSlot;
    vk::Constant cameraRightSlot;
    vk::Constant cameraUpSlot;
    vk::Constant inverseViewportSlot;
    vk::Constant colorSlot;
    vk::Constant textureSlot;
    vk::Constant lightOccTextureSlot;
    vk::Constant useLightOccSlot;
    vk::Constant directionalBodySlot;
    vk::Constant directionalBodyCenterHalfSlot;
    vk::Constant directionalBodyDepthSlot;
    vk::Constant occlusionViewProjectionSlot;
    vk::Constant occlusionPositionSlot;
    vk::Constant occlusionInverseViewportSlot;
};

// The vehicle particle program and slots.
struct VehicleParticleProgram {
    std::unique_ptr<vk::Program> program;
    vk::Constant nativeRasterSlot, alphaCompareSlot,
            alphaReferenceSlot, stageOpsSlot, stageResultSlot,
            stageGeneratedSlot, stageUvRowsSlot, stageTexturesSlot,
            stageHasTextureSlot, stageD3dIsotropicLodSlot,
            stageLodBiasSlot, stageCountSlot, textureFactorSlot;
    vk::Constant viewProjectionSlot;
    vk::Constant inverseViewportSlot;
    vk::Constant eyePositionSlot;
    vk::Constant cameraBackSlot;
    vk::Constant textureSlot;
    vk::Constant hasTextureSlot;
    vk::Constant d3dIsotropicLodSlot;
    vk::Constant fixedFogSlot;
    vk::Constant fixedFogEndSlot;
    vk::Constant fogColorSlot;
    vk::Constant clipPlaneSlot;
    vk::Constant clipEnabledSlot;
};

// The post-processing programs (composite, bloom, depth blur, Colors) and slots.
struct PostProgram {
    std::unique_ptr<vk::Program> program;
    std::unique_ptr<vk::Program> depthBlurProgram;
    std::unique_ptr<vk::Program> bloomProgram;
    std::unique_ptr<vk::Program> colorsProgram;
    vk::Constant sceneTextureSlot;
    vk::Constant depthTextureSlot;
    vk::Constant texelSizeSlot;
    vk::Constant nearFarSlot;
    vk::Constant focusScaleSlot;
    vk::Constant maximumCocSlot;
    vk::Constant effectsEnabledSlot;
    vk::Constant depthBlurDepthTextureSlot;
    vk::Constant depthBlurNearFarSlot;
    vk::Constant depthBlurFocusScaleSlot;
    vk::Constant bloomSourceTextureSlot;
    vk::Constant bloomTexelSizeSlot;
    vk::Constant bloomExtractSlot;
    vk::Constant bloomHorizontalSlot;
    vk::Constant colorsSceneTextureSlot;
    vk::Constant colorsBloomTextureSlot;
    vk::Constant colorsDepthTextureSlot;
    vk::Constant colorsNearFarSlot;
    vk::Constant colorsDepthRangeSlot;
    vk::Constant colorsContrastSlot;
    vk::Constant colorsContrastFarSlot;
    vk::Constant colorsLinearRowsSlot;
    vk::Constant colorsLinearFarRowsSlot;
};

// The fog program and slots.
struct FogProgram {
    std::unique_ptr<vk::Program> program;
    vk::Constant sceneTextureSlot;
    vk::Constant depthTextureSlot;
    vk::Constant nearFarSlot;
    vk::Constant rangeDensitySlot;
    vk::Constant colorSlot;
    vk::Constant modeSlot;
};

// The VDep gutter program and slots.
struct VDepGutterProgram {
    std::unique_ptr<vk::Program> program;
    vk::Constant sourceSlot;
};

}  // namespace foreverviewer
