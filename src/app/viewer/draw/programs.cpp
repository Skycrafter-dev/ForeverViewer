#include "app/viewer/cloud_composition.h"
#include "app/viewer/draw/glsl_program.h"
#include "app/viewer/draw/render_targets.h"
#include "app/viewer/draw/texture_upload.h"
#include "app/viewer/native_deferred_effects_draw.h"
#include "app/viewer/native_deferred_random_normals.h"
#include "app/viewer/native_shadow_group.h"
#include "app/viewer/native_vehicle_shadow.h"
#include "app/viewer/native_water_multisample_target.h"
#include "app/viewer/native_water_resolve_shader.h"
#include "app/viewer/renderer.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/standalone_lightmap_baker.h"
#include "app/viewer/world_texture_units.h"
#include "bloom_frag.h"
#include "cloud_light_occ_copy_frag.h"
#include "cloud_light_occ_frag.h"
#include "cloud_light_occ_vert.h"
#include "colors_frag.h"
#include "depth_blur_frag.h"
#include "fog_frag.h"
#include "hemi_frag.h"
#include "hemi_vert.h"
#include "lamp_reflection_frag.h"
#include "lamp_reflection_vert.h"
#include "post_frag.h"
#include "post_vert.h"
#include "shadow_frag.h"
#include "shadow_opaque_frag.h"
#include "shadow_vert.h"
#include "sky_frag.h"
#include "sky_vert.h"
#include "vdep_gutter_frag.h"
#include "vehicle_flare_frag.h"
#include "vehicle_flare_occlusion_frag.h"
#include "vehicle_flare_occlusion_vert.h"
#include "vehicle_flare_vert.h"
#include "vehicle_projector_frag.h"
#include "vehicle_projector_vert.h"
#include "vehicle_shadow_blur_frag.h"
#include "vehicle_shadow_blur_vert.h"
#include "vehicle_shadow_caster_frag.h"
#include "vehicle_shadow_caster_vert.h"
#include "vehicle_shadow_receiver_frag.h"
#include "vehicle_shadow_receiver_vert.h"
#include "world_frag.h"
#include "world_vert.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace foreverviewer {


bool Renderer::BuildCloudLightOccProgram(std::string *error) {
    cloudLightOccProgram_ = BuildGlslProgram(*gpu_, CloudLightOccVertexShader, CloudLightOccFragmentShader,
                                             "cloud light occlusion", error);
    if (!cloudLightOccProgram_) return false;
    cloudLightOccCopyProgram_ = BuildGlslProgram(*gpu_, PostVertexShader, CloudLightOccCopyFragmentShader,
                                                 "cloud light occlusion copy", error);
    if (!cloudLightOccCopyProgram_) return false;
    cloudLightOccModelSlot_ = cloudLightOccProgram_->Uniform("uModel");
    cloudLightOccSpritePreparedSlot_ = cloudLightOccProgram_->Uniform("uSpritePrepared");
    cloudLightOccSpriteExpandSlot_ = cloudLightOccProgram_->Uniform("uSpriteExpand");
    cloudLightOccSpriteAxesSlot_ = cloudLightOccProgram_->Uniform("uSpriteAxes");
    cloudLightOccVisualProjectionSlot_ = cloudLightOccProgram_->Uniform("uVisualProjection");
    cloudLightOccInverseViewportSlot_ = cloudLightOccProgram_->Uniform("uInverseViewport");
    cloudLightOccCameraPositionSlot_ = cloudLightOccProgram_->Uniform("uCameraPosition");
    cloudLightOccCameraRightSlot_ = cloudLightOccProgram_->Uniform("uCameraRight");
    cloudLightOccCameraUpSlot_ = cloudLightOccProgram_->Uniform("uCameraUp");
    cloudLightOccRightSlot_ = cloudLightOccProgram_->Uniform("uLightRight");
    cloudLightOccUpSlot_ = cloudLightOccProgram_->Uniform("uLightUp");
    cloudLightOccForwardSlot_ = cloudLightOccProgram_->Uniform("uLightForward");
    cloudLightOccCotHalfFovSlot_ = cloudLightOccProgram_->Uniform("uCotHalfFov");
    cloudLightOccUnderBlendSlot_ = cloudLightOccProgram_->Uniform("uUnderBlend");
    cloudLightOccFadeBoundsMinimumSlot_ = cloudLightOccProgram_->Uniform("uFadeBoundsMinimum");
    cloudLightOccFadeBoundsInverseExtentSlot_ = cloudLightOccProgram_->Uniform("uFadeBoundsInverseExtent");
    cloudLightOccAtlasTextureSlot_ = cloudLightOccProgram_->Uniform("uAtlasTexture");
    cloudLightOccCopyTextureSlot_ = cloudLightOccCopyProgram_->Uniform("uTexture");
    vk::ImageDesc target;
    target.format = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    target.width = target.height = static_cast<std::uint32_t>(cloudLightOccTargetSize_);
    target.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    cloudLightOccTexture_ = gpu_->CreateTexture(target, "cloud light occlusion");
    vk::SamplerDesc &occlusion = gpu_->Sampling(cloudLightOccTexture_);
    occlusion.minFilter = occlusion.magFilter = VK_FILTER_LINEAR;
    occlusion.mipmaps = false;
    occlusion.addressU = occlusion.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    constexpr auto cloudAtlasSampler = NativeCloudAtlasSampler(
            NativeCloudAtlasPass::CloudsPc2Consumer);
    cloudAtlasSampler_ = vk::SamplerDesc{};
    cloudAtlasSampler_.addressU = cloudAtlasSampler.clampU ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
                                                           : VK_SAMPLER_ADDRESS_MODE_REPEAT;
    cloudAtlasSampler_.addressV = cloudAtlasSampler.clampV ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
                                                           : VK_SAMPLER_ADDRESS_MODE_REPEAT;
    cloudAtlasSampler_.minFilter = VK_FILTER_LINEAR;
    cloudAtlasSampler_.mipmap = cloudAtlasSampler.linearMipInterpolation ? VK_SAMPLER_MIPMAP_MODE_LINEAR
                                                                         : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    cloudAtlasSampler_.magFilter = cloudAtlasSampler.linearMagnification ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    cloudAtlasSampler_.minLod = cloudAtlasSampler.minimumLod;
    cloudAtlasSampler_.maxLod = cloudAtlasSampler.maximumLod;
    cloudAtlasSampler_.anisotropy = cloudAtlasSampler.maximumAnisotropy;
    return true;
}

bool Renderer::BuildFogProgram(std::string *error) {
    fogProgram_ = BuildGlslProgram(*gpu_, PostVertexShader, FogFragmentShader, "fog", error);
    if (!fogProgram_) return false;
    fogSceneTextureSlot_ = fogProgram_->Uniform("uSceneTexture");
    fogDepthTextureSlot_ = fogProgram_->Uniform("uDepthTexture");
    fogNearFarSlot_ = fogProgram_->Uniform("uNearFar");
    fogRangeDensitySlot_ = fogProgram_->Uniform("uRangeDensity");
    fogColorSlot_ = fogProgram_->Uniform("uFogColor");
    fogModeSlot_ = fogProgram_->Uniform("uFogMode");
    return true;
}

bool Renderer::BuildVDepGutterProgram(std::string *error) {
    vdepGutterProgram_ = BuildGlslProgram(*gpu_, PostVertexShader, VDepGutterFragmentShader, "vdep gutter", error);
    if (!vdepGutterProgram_) return false;
    vdepGutterSourceSlot_ = vdepGutterProgram_->Uniform("uSource");
    return true;
}

bool Renderer::BuildDepthResetProgram(std::string *error) {
    static constexpr const char *DepthResetFragmentShader = R"glsl(
#version 330 core
void main() {
    gl_FragDepth = 1.0;
}
)glsl";
    depthResetProgram_ = BuildGlslProgram(*gpu_, PostVertexShader, DepthResetFragmentShader, "depth reset", error);
    if (!depthResetProgram_) return false;
    return true;
}

// The race program's shaders taking per-draw state from the storage blocks
// GlDrawStateCache::EnableDrawData fills, for draws whose gl_BaseInstance
// (passed to the fragment shader) is not 0: uModel, uVDepEyeVisual,
// uPreLightScaleOffset, the local lights, and the per-instance streams
// aGeneratedPrelight and aPackedWorldPosition. A slot is 7 vec4s: the model
// matrix's columns, the eye and the stream base (the vertex the streams
// count from), the stream and light words, the prelight scale and offset. WorldVertexShaderSource and WorldFragmentShaderSource themselves when the GL
// lacks what that needs.
static std::pair<std::string, std::string> DrawDataShaders(bool enabled) {
    std::pair<std::string, std::string> sources{WorldVertexShaderSource, WorldFragmentShaderSource};
    if (!enabled) return sources;
    for (const bool vertex : {true, false}) {
        std::string &source = vertex ? sources.first : sources.second;
        const auto replaceAll = [&](const std::string &from, const std::string &to) {
            for (std::size_t at = source.find(from); at != std::string::npos; at = source.find(from, at + to.size())) {
                source.replace(at, from.size(), to);
            }
        };
        const auto insertAfter = [&](const std::string &anchor, const std::string &text) {
            const std::size_t at = source.find(anchor);
            if (at != std::string::npos) source.insert(at + anchor.size(), text);
        };
        // Local lights come from the light block when the slot names a set.
        replaceAll("uLocalLightCount", "fvLightTotal");
        replaceAll("uniform int fvLightTotal;", "uniform int uLocalLightCount;");
        replaceAll("uLocalLightColorInvRadius2[lightIndex]", "fvLightColor(lightIndex)");
        replaceAll("uLocalLightPositionInvCosRange[lightIndex]", "fvLightPosition(lightIndex)");
        replaceAll("uLocalLightDirectionCosOuter[lightIndex]", "fvLightDirection(lightIndex)");
        replaceAll("uLocalLightIsSpot[lightIndex]", "fvLightIsSpot(lightIndex)");
        replaceAll("uLocalLightFalloff[lightIndex]", "fvLightFalloff(lightIndex)");
        insertAfter("uniform float uLocalLightFalloff[32];\n",
                "struct FvLight { vec4 color; vec4 position; vec4 direction; vec4 extra; };\n"
                "layout(std430) readonly buffer FvLights { FvLight fvLights[]; };\n"
                "int fvLightFirst = -1;\n"
                "int fvLightTotal;\n"
                "vec4 fvLightColor(int i) {\n"
                "    return fvLightFirst >= 0 ? fvLights[fvLightFirst + i].color : uLocalLightColorInvRadius2[i];\n"
                "}\n"
                "vec4 fvLightPosition(int i) {\n"
                "    return fvLightFirst >= 0 ? fvLights[fvLightFirst + i].position : uLocalLightPositionInvCosRange[i];\n"
                "}\n"
                "vec4 fvLightDirection(int i) {\n"
                "    return fvLightFirst >= 0 ? fvLights[fvLightFirst + i].direction : uLocalLightDirectionCosOuter[i];\n"
                "}\n"
                "int fvLightIsSpot(int i) {\n"
                "    return fvLightFirst >= 0 ? floatBitsToInt(fvLights[fvLightFirst + i].extra.x) : uLocalLightIsSpot[i];\n"
                "}\n"
                "float fvLightFalloff(int i) {\n"
                "    return fvLightFirst >= 0 ? fvLights[fvLightFirst + i].extra.y : uLocalLightFalloff[i];\n"
                "}\n"
                "void fvLoadLights(int slot) {\n"
                "    fvLightFirst = -1;\n"
                "    fvLightTotal = uLocalLightCount;\n"
                "    if (slot != 0) {\n"
                "        uvec2 lights = floatBitsToUint(fvDrawData[slot * 7 + 5].zw);\n"
                "        if (lights.y != 0xffffffffu) {\n"
                "            fvLightFirst = int(lights.x);\n"
                "            fvLightTotal = int(lights.y);\n"
                "        }\n"
                "    }\n"
                "}\n");
        if (!vertex) {
            insertAfter("#extension GL_ARB_gpu_shader5 : enable\n",
                    "#extension GL_ARB_shader_storage_buffer_object : require\n"
                    "layout(std430) readonly buffer FvDrawData { vec4 fvDrawData[]; };\n"
                    "in float fvDrawSlotValue;\n");
            // The slot arrives interpolated, as a constant: the GL packs a
            // flat varying with interpolated ones in this program.
            const std::string main = "void main() {\n";
            const std::size_t at = source.find(main);
            if (at != std::string::npos) {
                source.insert(at + main.size(), "    fvLoadLights(int(round(fvDrawSlotValue)));\n");
            }
            continue;
        }
        replaceAll("uModel", "fvModel");
        replaceAll("uVDepEyeVisual", "fvVDepEyeVisual");
        replaceAll("uPreLightScaleOffset", "fvPreLightScaleOffset");
        replaceAll("aGeneratedPrelight", "fvGeneratedPrelight");
        replaceAll("aPackedWorldPosition", "fvPackedWorldPosition");
        replaceAll("uniform mat4 fvModel;", "uniform mat4 uModel;\nmat4 fvModel;");
        replaceAll("uniform vec3 fvVDepEyeVisual;", "uniform vec3 uVDepEyeVisual;\nvec3 fvVDepEyeVisual;");
        // uStreamPull: draws without a slot may read the per-instance
        // streams from the storage blocks too (x, y: the prelight and
        // packed-position elements at vertex 0; z, w: 1 when read so).
        replaceAll("uniform vec4 fvPreLightScaleOffset;",
                   "uniform vec4 uPreLightScaleOffset;\nvec4 fvPreLightScaleOffset;\nuniform ivec4 uStreamPull;");
        replaceAll("in vec4 fvGeneratedPrelight;", "in vec4 aGeneratedPrelight;\nvec4 fvGeneratedPrelight;");
        replaceAll("in vec3 fvPackedWorldPosition;", "in vec3 aPackedWorldPosition;\nvec3 fvPackedWorldPosition;");
        insertAfter("#extension GL_ARB_gpu_shader5 : enable\n",
                "#extension GL_ARB_shader_draw_parameters : require\n"
                "#extension GL_ARB_shader_storage_buffer_object : require\n"
                "layout(std430) readonly buffer FvDrawData { vec4 fvDrawData[]; };\n"
                "layout(std430) readonly buffer FvPrelight { uint fvPrelight[]; };\n"
                "layout(std430) readonly buffer FvPacked { float fvPacked[]; };\n"
                "out float fvDrawSlotValue;\n");
        const std::string main = "void main() {\n";
        const std::size_t at = source.find(main);
        if (at != std::string::npos) {
            source.insert(at + main.size(), "    fvLoadDrawData();\n");
            source.insert(at,
                    "void fvLoadDrawData() {\n"
                    "    fvDrawSlotValue = float(gl_BaseInstanceARB);\n"
                    "    fvLoadLights(gl_BaseInstanceARB);\n"
                    "    if (gl_BaseInstanceARB != 0) {\n"
                    "        int base = gl_BaseInstanceARB * 7;\n"
                    "        fvModel = mat4(fvDrawData[base], fvDrawData[base + 1],\n"
                    "                fvDrawData[base + 2], fvDrawData[base + 3]);\n"
                    "        fvVDepEyeVisual = fvDrawData[base + 4].xyz;\n"
                    "        fvPreLightScaleOffset = fvDrawData[base + 6];\n"
                    "        uvec2 streams = floatBitsToUint(fvDrawData[base + 5].xy);\n"
                    "        uint vertex = uint(gl_VertexID) - floatBitsToUint(fvDrawData[base + 4].w);\n"
                    "        if (streams.x < 0xfffffffeu) {\n"
                    "            uint word = fvPrelight[streams.x + vertex];\n"
                    "            fvGeneratedPrelight = unpackUnorm4x8(word).zyxw;\n"
                    "        } else {\n"
                    "            fvGeneratedPrelight = streams.x == 0xffffffffu ? vec4(0.0, 0.0, 0.0, 1.0) : aGeneratedPrelight;\n"
                    "        }\n"
                    "        if (streams.y < 0xfffffffeu) {\n"
                    "            uint first = streams.y + 3u * vertex;\n"
                    "            fvPackedWorldPosition = vec3(fvPacked[first], fvPacked[first + 1u], fvPacked[first + 2u]);\n"
                    "        } else {\n"
                    "            fvPackedWorldPosition = streams.y == 0xffffffffu ? vec3(0.0) : aPackedWorldPosition;\n"
                    "        }\n"
                    "    } else {\n"
                    "        fvModel = uModel;\n"
                    "        fvVDepEyeVisual = uVDepEyeVisual;\n"
                    "        fvPreLightScaleOffset = uPreLightScaleOffset;\n"
                    "        if (uStreamPull.z != 0) {\n"
                    "            // As a B8G8R8A8_UNORM vertex fetch converts (times 1/255).\n"
                    "            uint word = fvPrelight[uint(uStreamPull.x + gl_VertexID)];\n"
                    "            fvGeneratedPrelight = vec4(uvec4(word >> 16u, word >> 8u, word, word >> 24u) & 0xffu) *\n"
                    "                    (1.0 / 255.0);\n"
                    "        } else {\n"
                    "            fvGeneratedPrelight = aGeneratedPrelight;\n"
                    "        }\n"
                    "        if (uStreamPull.w != 0) {\n"
                    "            uint first = 3u * uint(uStreamPull.y + gl_VertexID);\n"
                    "            fvPackedWorldPosition = vec3(fvPacked[first], fvPacked[first + 1u], fvPacked[first + 2u]);\n"
                    "        } else {\n"
                    "            fvPackedWorldPosition = aPackedWorldPosition;\n"
                    "        }\n"
                    "    }\n"
                    "}\n");
        }
    }
    return sources;
}

static bool DrawDataSupported() { return true; }

bool Renderer::BuildProgram(std::string *error) {
    // The race program reads per-draw values from storage slots (see
    // DrawDataShaders) when a draw names one.
    const auto sources = DrawDataShaders(true);
    vk::ProgramSources race;
    race.name = "race";
    race.vertex = sources.first;
    race.fragment = sources.second;
    // Each material mode gets its own pipelines, compiled without the
    // other modes' code (FOREVERVIEWER_SPECIALIZE=0: one program for all).
    const char *specialize = CACHED_GETENV("FOREVERVIEWER_SPECIALIZE");
    // uNoDiscard too: pipelines without discards are built without them.
    if (specialize == nullptr || std::strcmp(specialize, "0") != 0) race.specialized = {"uMaterialMode", "uNoDiscard", "uDeferredPrepass"};
    // The draw's shading flags too, once a background thread has compiled
    // the pipeline for them (until then the draw reads them as uniforms).
    // On the drivers where those pipelines are checked to draw the same
    // pixels: NVIDIA and lavapipe (RADV's differ in a few bytes and run
    // slower). FOREVERVIEWER_LATE_SPECIALIZE=0/1: never/always.
    const char *lateSpecialize = CACHED_GETENV("FOREVERVIEWER_LATE_SPECIALIZE");
    const VkPhysicalDeviceProperties &device = gpu_->GetDevice().Properties();
    const bool lateChecked = device.vendorID == 0x10deu || device.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
    if ((specialize == nullptr || std::strcmp(specialize, "0") != 0) &&
        (lateSpecialize != nullptr ? std::strcmp(lateSpecialize, "0") != 0 : lateChecked)) {
        race.lateSpecialized = {"uHasPackedWorldPosition", "uNativeRaster", "uNativeDiffuseRows", "uSprite",
                                "uNativeUnitVectorCompression", "uSpritePrepared", "uSpriteExpand", "uSpriteUseAtlas",
                                "uHasPreLightMapping", "uUseNativeCloudUv", "uClipEnabled", "uIgnoreUserClipPlanes",
                                "uVehicleMaterial", "uNativeBaseDiffusePrelight", "uNativeTwoSidedDiffusePrelight",
                                "uNativeFixedSkyColor", "uHasGeneratedPrelight", "uWorldSpacePrelight",
                                "uNativeVertexSpecular", "uNativeTunnelReflection", "uNativePixelSpecular",
                                "uWorldSpaceSpecular", "uNativeWaterEye", "uNativeBayEye", "uUseTransTreeMip",
                                "uCloudLightOccLocal"};
    }
    // The values world draws change from instance to instance (160 bytes;
    // a device with 128 keeps the last few in the block): in push
    // constants, the rest of the block uploads only when it changes.
    race.pushConstants = {"uViewportOriginXScale", "uViewportOriginYScale", "uModel", "uPreLightScaleOffset",
                          "uStreamPull", "uLocalLightCount", "uSubVisualWeight", "uVDepEyeVisual",
                          "uVDepTreeMipMaxZ", "uWaterFogHasAlpha", "uWaterFogDayTime", "uVDepTexture", "uTexture",
                          "uSkipFakeSpecTexture", "uWaterTime", "uUseTransTreeMip", "uTransTreeMipAlpha"};
    // What differs between consecutive world draws of one material and
    // state: the instance's place, its prelight scale and streams, its
    // vdep eye, its local lights (the light arrays are large records of
    // their own). Batched draws read these from per-draw records, the rest
    // from the uniform blocks shared by the multi-draw
    // (FOREVERVIEWER_INSTANCE_RECORDS=0: whole records).
    const char *instanceRecords = CACHED_GETENV("FOREVERVIEWER_INSTANCE_RECORDS");
    if (instanceRecords == nullptr || std::strcmp(instanceRecords, "0") != 0) {
        race.instanced = {"uModel", "uPreLightScaleOffset", "uStreamPull", "uVDepEyeVisual", "uVDepTreeMipMaxZ",
                          "uLocalLightCount"};
        // Windows recorded once (vk::ResidentWindow) also take every value
        // that follows the camera or the time and may differ between the
        // instances of a run from their records (see applyInstanceDynamics);
        // those the same for a run's instances (the camera's, the water
        // captures' projections) stay in the constant blocks, written each
        // frame (ResidentSpanValues).
        race.residentInstanced = race.instanced;
        for (const char *name : {"uVisualProjection", "uWaterScreenProjection", "uNativeFogPlane",
                                 "uTerrainUvRows", "uBayEyeInVisual",
                                 "uWaterEyeInVisual", "uSpecularEyeVisual", "uSpecularLightDirectionVisual",
                                 "uSpecularVisualToLight", "uCloudUvRows",
                                 "uCloudLightOccProjection", "uCloudPhase", "uMaterialAnimation", "uSubVisualWeight",
                                 "uTransTreeMipAlpha"}) {
            race.residentInstanced.emplace_back(name);
        }
        // Values set once a frame, before the passes, and never per instance
        // (each has one Set: the frame's setup): the same for every draw of
        // a resident window, read from its frame buffer instead of each
        // constant block (ProgramSources::residentFrame; a recording whose
        // draws write one draws the usual way).
        race.residentFrame = {"uLightViewProjections", "uVehicleHemiPosition", "uVehicleWorldToLocal", "uWorldToHemi",
                              "uCameraUp", "uCameraRight", "uCameraForward", "uFoamTime", "uAlpineSignsPhase"};
    }
    if (residentVariant_.valid()) residentVariant_.wait();
    program_ = vk::Program::Build(gpu_->GetDevice(), race, error);
    if (!program_) return false;
    // Resident windows' variant, compiled ahead on its own thread (its first
    // recording would wait for it).
    residentVariant_ = std::async(std::launch::async, [program = program_.get()] { program->Resident(); });
    // The local lights are read below uLocalLightCount, every entry of which
    // each draw sets (resident windows then leave the rest as they are).
    program_->SetCountBounded({"uLocalLightColorInvRadius2", "uLocalLightPositionInvCosRange",
                               "uLocalLightDirectionCosOuter", "uLocalLightIsSpot", "uLocalLightFalloff"});
    viewProjectionSlot_ = program_->Uniform("uViewProjection");
    visualProjectionSlot_ = program_->Uniform("uVisualProjection");
    visualProjectionCoordinatesSlot_ = program_->Uniform("uVisualProjectionCoordinates");
    nativeRasterSlot_ = program_->Uniform("uNativeRaster");
    nativeDiffuseRowsSlot_ = program_->Uniform("uNativeDiffuseRows");
    inverseViewportSlot_ = program_->Uniform("uInverseViewport");
    viewportOriginXScaleSlot_ = program_->Uniform("uViewportOriginXScale");
    viewportOriginYScaleSlot_ = program_->Uniform("uViewportOriginYScale");
    modelSlot_ = program_->Uniform("uModel");
    tintSlot_ = program_->Uniform("uTint");
    textureSlot_ = program_->Uniform("uTexture");
    hasTextureSlot_ = program_->Uniform("uHasTexture");
    useAlphaSlot_ = program_->Uniform("uUseAlpha");
    alphaCompareSlot_ = program_->Uniform("uAlphaCompare");
    alphaReferenceSlot_ = program_->Uniform("uAlphaReference");
    debugInstanceSlot_ = program_->Uniform("uDebugInstance");
    noDiscardSlot_ = program_->Uniform("uNoDiscard");
    debugInstanceColorSlot_ = program_->Uniform("uDebugInstanceColor");
    ghostOverlaySlot_ = program_->Uniform("uGhostOverlay");
    normalTextureSlot_ = program_->Uniform("uNormalTexture");
    hasNormalTextureSlot_ = program_->Uniform("uHasNormalTexture");
    specularTextureSlot_ = program_->Uniform("uSpecularTexture");
    hasSpecularTextureSlot_ = program_->Uniform("uHasSpecularTexture");
    selfIllumTextureSlot_ = program_->Uniform("uSelfIllumTexture");
    hasSelfIllumTextureSlot_ = program_->Uniform("uHasSelfIllumTexture");
    lightingTextureSlot_ = program_->Uniform("uLightingTexture");
    hasLightingTextureSlot_ = program_->Uniform("uHasLightingTexture");
    generatedLightingSlot_ = program_->Uniform("uGeneratedLighting");
    preLightScaleOffsetSlot_ = program_->Uniform("uPreLightScaleOffset");
    hasPreLightMappingSlot_ = program_->Uniform("uHasPreLightMapping");
    preLightUvIndexSlot_ = program_->Uniform("uPreLightUvIndex");
    grassUvRowsSlot_ = program_->Uniform("uGrassUvRows[0]");
    nativeTerrainUvSlot_ = program_->Uniform("uNativeTerrainUv");
    terrainUvRowsSlot_ = program_->Uniform("uTerrainUvRows[0]");
    grassLightingScaleSlot_ = program_->Uniform("uGrassLightingScale");
    cloudPhaseSlot_ = program_->Uniform("uCloudPhase");
    cloudUvRowsSlot_ = program_->Uniform("uCloudUvRows");
    useNativeCloudUvSlot_ = program_->Uniform("uUseNativeCloudUv");
    vehicleWorldToLocalSlot_ = program_->Uniform("uVehicleWorldToLocal");
    lightFromMapCenterHalfSlot_ = program_->Uniform("uLightFromMapCenterHalf");
    lightFromMapTextureSlot_ = lightingTextureSlot_;
    hasLightFromMapSlot_ = program_->Uniform("uHasLightFromMap");
    cloudTextureSlot_ = program_->Uniform("uCloudTexture");
    skipCloudTextureSlot_ = program_->Uniform("uSkipCloudTexture");
    hasCloudTextureSlot_ = program_->Uniform("uHasCloudTexture");
    cloudBBoxScaleSlot_ = program_->Uniform("uCloudBBoxScale");
    cloudBBoxOffsetSlot_ = program_->Uniform("uCloudBBoxOffset");
    cloudLightOccProjectionSlot_ = program_->Uniform("uCloudLightOccProjection");
    cloudLightOccLocalSlot_ = program_->Uniform("uCloudLightOccLocal");
    cloudLightOccColorSlot_ = program_->Uniform("uCloudLightOccColor");
    materialModeSlot_ = program_->Uniform("uMaterialMode");
    vertexColorIsPrelightSlot_ = program_->Uniform("uVertexColorIsPrelight");
    nativeWarpLightingSlot_ = program_->Uniform("uNativeWarpLighting");
    nativeWarpScreenShadowSlot_ = program_->Uniform("uNativeWarpScreenShadow");
    worldTextureAnisotropicSlot_ = program_->Uniform("uWorldTextureAnisotropic");
    nativeStartLogoSlot_ = program_->Uniform("uNativeStartLogo");
    nativeRoadGridSlot_ = program_->Uniform("uNativeRoadGrid");
    nativeWarpMaterialSlot_ = program_->Uniform("uNativeWarpMaterial");
    nativeFogEnabledSlot_ = program_->Uniform("uNativeFogEnabled");
    nativeWorldFogEnabledSlot_ = program_->Uniform("uNativeWorldFogEnabled");
    nativeFogColorSlot_ = program_->Uniform("uNativeFogColor");
    nativeFogPlaneSlot_ = program_->Uniform("uNativeFogPlane");
    backgroundDepthTextureSlot_ = program_->Uniform("uBackgroundDepthTexture");
    backgroundDepthReadySlot_ = program_->Uniform("uBackgroundDepthReady");
    subVisualWeightSlot_ = program_->Uniform("uSubVisualWeight");
    materialDebugModeSlot_ = program_->Uniform("uMaterialDebugMode");
    blend2TextureSlot_ = program_->Uniform("uBlend2Texture");
    blendMaskTextureSlot_ = program_->Uniform("uBlendMaskTexture");
    stripeTextureSlot_ = program_->Uniform("uStripeTexture");
    occlusionTextureSlot_ = program_->Uniform("uOcclusionTexture");
    preLightTextureSlot_ = program_->Uniform("uPreLightTexture");
    maskTextureSlot_ = program_->Uniform("uMaskTexture");
    dirtTextureSlot_ = program_->Uniform("uDirtTexture");
    hasDirtTextureSlot_ = program_->Uniform("uHasDirtTexture");
    translucentTextureSlot_ = program_->Uniform("uTranslucentTexture");
    hasTranslucentTextureSlot_ = program_->Uniform("uHasTranslucentTexture");
    vehicleGlassPassSlot_ = program_->Uniform("uVehicleGlassPass");
    vehicleHemiPositionSlot_ = program_->Uniform("uVehicleHemiPosition");
    vehicleDirtIntensityGlossSlot_ = program_->Uniform("uVehicleDirtIntensityGloss");
    fresnelTextureSlot_ = program_->Uniform("uFresnelTexture");
    hasFresnelTextureSlot_ = program_->Uniform("uHasFresnelTexture");
    environmentTextureSlot_ = program_->Uniform("uEnvironmentTexture");
    paraSphereTextureSlot_ = program_->Uniform("uParaSphereTexture");
    bayGridOffsetSlot_ = program_->Uniform("uBayGridOffset");
    nativeBayEyeSlot_ = program_->Uniform("uNativeBayEye");
    bayEyeInVisualSlot_ = program_->Uniform("uBayEyeInVisual");
    bayVisualToWorldSlot_ = program_->Uniform("uBayVisualToWorld");
    bayInvGridSizeSlot_ = program_->Uniform("uBayInvGridSize");
    baySphereScaleSlot_ = program_->Uniform("uBaySphereScale");
    hasEnvironmentTextureSlot_ = program_->Uniform("uHasEnvironmentTexture");
    environmentStrengthSlot_ = program_->Uniform("uEnvironmentStrength");
    ambientCubeTextureSlot_ = program_->Uniform("uAmbientCubeTexture");
    skyHorizonTextureSlot_ = program_->Uniform("uSkyHorizonTexture");
    skyCloudsMinSlot_ = program_->Uniform("uSkyCloudsMin");
    skyCloudsMaxSlot_ = program_->Uniform("uSkyCloudsMax");
    skyGradientUSlot_ = program_->Uniform("uSkyGradientU");
    skyGradientVSlot_ = program_->Uniform("uSkyGradientV");
    nativeFixedSkyColorSlot_ = program_->Uniform("uNativeFixedSkyColor");
    fixedSkyColorSlot_ = program_->Uniform("uFixedSkyColor");
    cameraPositionSlot_ = program_->Uniform("uCameraPosition");
    headlightPassSlot_ = program_->Uniform("uHeadlightPass");
    headlightProjectionSlot_ = program_->Uniform("uHeadlightProjection");
    headlightPositionSlot_ = program_->Uniform("uHeadlightPosition");
    headlightColorSlot_ = program_->Uniform("uHeadlightColor");
    headlightTextureSlot_ = program_->Uniform("uHeadlightTexture");
    sunDirectionSlot_ = program_->Uniform("uSunDirection");
    sunColorSlot_ = program_->Uniform("uSunColor");
    lightGenScaleTransSlot_ = program_->Uniform("uLightGenScaleTrans");
    packedPreLightSlot_ = program_->Uniform("uPackedPreLightAD");
    ambientColorSlot_ = program_->Uniform("uAmbientColor");
    vertexPrelightScaleTransSlot_ = program_->Uniform("uVertexPrelightScaleTrans");
    hasGeneratedPrelightSlot_ = program_->Uniform("uHasGeneratedPrelight");
    nativeBaseDiffusePrelightSlot_ = program_->Uniform("uNativeBaseDiffusePrelight");
    nativeTwoSidedDiffusePrelightSlot_ = program_->Uniform("uNativeTwoSidedDiffusePrelight");
    doubleSidedLightColorSlot_ = program_->Uniform("uDoubleSidedLightColor");
    worldSpacePrelightSlot_ = program_->Uniform("uWorldSpacePrelight");
    hasPackedWorldPositionSlot_ = program_->Uniform("uHasPackedWorldPosition");
    streamPullSlot_ = program_->Uniform("uStreamPull");
    nativeVertexSpecularSlot_ = program_->Uniform("uNativeVertexSpecular");
    nativeTunnelReflectionSlot_ = program_->Uniform("uNativeTunnelReflection");
    skipFakeSpecTextureSlot_ = program_->Uniform("uSkipFakeSpecTexture");
    worldSpecularSamplerSkipsSlot_ = program_->Uniform("uWorldSpecularSamplerSkips");
    tunnelEyeVisualSlot_ = program_->Uniform("uTunnelEyeVisual");
    tunnelReflectionRowsSlot_ = program_->Uniform("uTunnelReflectionRows");
    nativePixelSpecularSlot_ = program_->Uniform("uNativePixelSpecular");
    specularLightDirectionVisualSlot_ = program_->Uniform("uSpecularLightDirectionVisual");
    worldSpaceSpecularSlot_ = program_->Uniform("uWorldSpaceSpecular");
    specularEyeVisualSlot_ = program_->Uniform("uSpecularEyeVisual");
    specularVisualToLightSlot_ = program_->Uniform("uSpecularVisualToLight");
    useTransTreeMipSlot_ = program_->Uniform("uUseTransTreeMip");
    transTreeMipAlphaSlot_ = program_->Uniform("uTransTreeMipAlpha");
    materialAmbientColorSlot_ = program_->Uniform("uMaterialAmbientColor");
    materialEmissiveColorSlot_ = program_->Uniform("uMaterialEmissiveColor");
    turboRouletteRgbSlot_ = program_->Uniform("uTurboRouletteRgb");
    trafficLightPhaseSlot_ = program_->Uniform("uTrafficLightPhase");
    selfIllumCSpecLSlot_ = program_->Uniform("uSelfIllumCSpecL");
    soilWithoutOcclusionSlot_ = program_->Uniform("uSoilWithoutOcclusion");
    alpineSignsPhaseSlot_ = program_->Uniform("uAlpineSignsPhase");
    materialAnimationSlot_ = program_->Uniform("uMaterialAnimation");
    vehicleRgbLightFromMapSlot_ = program_->Uniform("uVehicleRgbLightFromMap");
    vehicleLightFromMapAdMappingSlot_ = program_->Uniform("uVehicleLightFromMapScaleAdTransDa");
    vehicleMaterialSlot_ = program_->Uniform("uVehicleMaterial");
    localLightCountSlot_ = program_->Uniform("uLocalLightCount");
    localLightColorInvRadius2Slot_ = program_->Uniform("uLocalLightColorInvRadius2");
    localLightPositionInvCosRangeSlot_ = program_->Uniform("uLocalLightPositionInvCosRange");
    localLightDirectionCosOuterSlot_ = program_->Uniform("uLocalLightDirectionCosOuter");
    localLightIsSpotSlot_ = program_->Uniform("uLocalLightIsSpot");
    localLightFalloffSlot_ = program_->Uniform("uLocalLightFalloff");
    hemiLightCountSlot_ = program_->Uniform("uHemiLightCount");
    hemiLightColorAttenuationSlot_ = program_->Uniform("uHemiLightColorAttenuation");
    hemiLightDirectionSlot_ = program_->Uniform("uHemiLightDirection");
    hemiSpecTextureSlot_ = program_->Uniform("uHemiSpecTexture");
    cubeInvHemiTextureSlot_ = program_->Uniform("uCubeInvHemiTexture");
    hasNormalizationCubeSlot_ = program_->Uniform("uHasNormalizationCube");
    hasHemiSpecSlot_ = program_->Uniform("uHasHemiSpec");
    worldToHemiSlot_ = program_->Uniform("uWorldToHemi");
    spriteSlot_ = program_->Uniform("uSprite");
    nativeUnitVectorCompressionSlot_ = program_->Uniform("uNativeUnitVectorCompression");
    spritePreparedSlot_ = program_->Uniform("uSpritePrepared");
    spriteExpandSlot_ = program_->Uniform("uSpriteExpand");
    spriteAxesSlot_ = program_->Uniform("uSpriteAxes");
    spriteCornerColorsSlot_ = program_->Uniform("uSpriteCornerColors");
    spriteAtlasGridSlot_ = program_->Uniform("uSpriteAtlasGrid");
    spriteUseAtlasSlot_ = program_->Uniform("uSpriteUseAtlas");
    spriteSunDirectionSlot_ = program_->Uniform("uSpriteSunDirection");
    cameraRightSlot_ = program_->Uniform("uCameraRight");
    cameraUpSlot_ = program_->Uniform("uCameraUp");
    lightViewProjectionsSlot_ = program_->Uniform("uLightViewProjections");
    shadowTexturesSlot_ = program_->Uniform("uShadowTextures");
    shadowSplitWeightsSlot_ = program_->Uniform("uShadowSplitWeights");
    shadowFirstSplitSlot_ = program_->Uniform("uShadowFirstSplit");
    cameraForwardSlot_ = program_->Uniform("uCameraForward");
    receivesShadowsSlot_ = program_->Uniform("uReceivesShadows");
    clipPlaneSlot_ = program_->Uniform("uClipPlane");
    clipEnabledSlot_ = program_->Uniform("uClipEnabled");
    ignoreUserClipPlanesSlot_ = program_->Uniform("uIgnoreUserClipPlanes");
    waterReflectionTextureSlot_ = program_->Uniform("uWaterReflectionTexture");
    waterRefractionTextureSlot_ = program_->Uniform("uWaterRefractionTexture");
    waterReflectionProjectionSlot_ = program_->Uniform("uWaterReflectionProjection");
    waterScreenProjectionSlot_ = program_->Uniform("uWaterScreenProjection");
    waterRefractionProjectionSlot_ = program_->Uniform("uWaterRefractionProjection");
    waterTimeSlot_ = program_->Uniform("uWaterTime");
    foamTimeSlot_ = program_->Uniform("uFoamTime");
    waterParametersSlot_ = program_->Uniform("uWaterParameters");
    nativeWaterEyeSlot_ = program_->Uniform("uNativeWaterEye");
    waterEyeInVisualSlot_ = program_->Uniform("uWaterEyeInVisual");
    waterVisualToWorldSlot_ = program_->Uniform("uWaterVisualToWorld");
    waterWorldXSlot_ = program_->Uniform("uWaterWorldX");
    waterWorldZSlot_ = program_->Uniform("uWaterWorldZ");
    waterFogPassSlot_ = program_->Uniform("uWaterFogPass");
    // world.frag discards only under uDebugInstance, uWaterFogPass, uSprite,
    // material modes 22 and 23, or an alpha test (uAlphaCompare != 6: 6 is
    // ALWAYS, whose test passes NaN too); tests/world_occluder_rule_tests.cpp
    // pins those discards. Pipelines without them (uNoDiscard) keep early
    // depth tests: with a discard in the shader NVIDIA shades many more
    // hidden fragments.
    noDiscardFlag_ = {};
    noDiscardFlag_.program = program_.get();
    noDiscardFlag_.target = noDiscardSlot_;
    noDiscardFlag_.terms = {{alphaCompareSlot_, 6, true}, {debugInstanceSlot_, 0, true}, {waterFogPassSlot_, 0, true},
                            {spriteSlot_, 0, true}, {materialModeSlot_, 22, false}, {materialModeSlot_, 23, false}};
    gpu_->Derive(&noDiscardFlag_);
    // Without discards (uNoDiscard) world.frag writes nothing but colour.
    occluderRule_ = {};
    occluderRule_.program = program_.get();
    occluderRule_.terms = {{noDiscardSlot_, 1, true}};
    deferredPrepassSlot_ = program_->Uniform("uDeferredPrepass");
    deferredMaskSlot_ = program_->Uniform("uDeferredMask");
    deferredOcclusionSlot_ = program_->Uniform("uDeferredOcclusion");
    shadowBaseOnlySlot_ = program_->Uniform("uShadowBaseOnly");
    ambientOccMidGraySlot_ = program_->Uniform("uAmbientOccMidGray");
    // Only with the specialized race program: the pre-pass selects its
    // outputs by pipeline (FOREVERVIEWER_SPECIALIZE=0 leaves it off).
    // FOREVERVIEWER_DEFERRED=0 leaves it out (measurements).
    deferredImageSpace_ = (CACHED_GETENV("FOREVERVIEWER_DEFERRED") == nullptr ||
                           std::strcmp(CACHED_GETENV("FOREVERVIEWER_DEFERRED"), "0") != 0) &&
            std::any_of(program_->Specializations().begin(), program_->Specializations().end(),
                        [&](const vk::Specialization &s) { return s.offset == deferredPrepassSlot_.offset; });
    deferredDepthRule_ = {};
    deferredDepthRule_.program = program_.get();
    deferredDepthRule_.forced = deferredPrepassSlot_;
    deferredDepthRule_.forcedValue = 1u;
    if (deferredImageSpace_ && !deferredFlipProgram_) {
        // Row-reversing copy (the pre-pass targets are stored bottom row first).
        static const char *const flipFragment = R"glsl(
#version 330 core
uniform sampler2D uSource;
out vec4 fragColor;
void main() {
    ivec2 size = textureSize(uSource, 0);
    fragColor = texelFetch(uSource, ivec2(gl_FragCoord.x, size.y - 1 - int(gl_FragCoord.y)), 0);
}
)glsl";
        deferredFlipProgram_ = BuildGlslProgram(*gpu_, PostVertexShader, flipFragment, "deferred flip", error);
        if (!deferredFlipProgram_) return false;
        deferredFlipSourceSlot_ = deferredFlipProgram_->Uniform("uSource");
        // The native image-space quad: visual X mirrored, texture V up.
        constexpr std::array<float, 30> quad{{
                1.0f, -1.0f, 0.0f, 0.0f, 0.0f,   -1.0f, -1.0f, 0.0f, 1.0f, 0.0f,   -1.0f, 1.0f, 0.0f, 1.0f, 1.0f,
                1.0f, -1.0f, 0.0f, 0.0f, 0.0f,   -1.0f,  1.0f, 0.0f, 1.0f, 1.0f,    1.0f, 1.0f, 0.0f, 0.0f, 1.0f}};
        deferredQuadBuffer_ = gpu_->CreateBuffer(sizeof(quad), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                                vk::MemoryUse::Device, quad.data());
        deferredQuadInput_.Clear();
        deferredQuadInput_.Binding(0u, gpu_->Handle(deferredQuadBuffer_), 0u, 5u * sizeof(float));
        deferredQuadInput_.Attribute(0u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 0u);
        deferredQuadInput_.Attribute(1u, 0u, VK_FORMAT_R32G32_SFLOAT, 3u * sizeof(float));
        deferredEffects_ = std::make_unique<NativeDeferredEffectsRenderer>(*gpu_,
                NativeDeferredOcclusionArithmetic::ShaderDefined, NativeDeferredBlurArithmetic::ShaderDefined);
    }
    if (deferredImageSpace_ && deferredRandomTexture_ == 0u) {
        const auto randomNormals = NativeDeferredRandomNormals(64u, 64u);
        deferredRandomTexture_ = UploadRgbaTexture(*gpu_, 64u, 64u, randomNormals.data(), false, "deferred random normals");
        vk::SamplerDesc &sampling = gpu_->Sampling(deferredRandomTexture_);
        sampling.minFilter = sampling.magFilter = VK_FILTER_NEAREST;
        sampling.addressU = sampling.addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sampling.mipmaps = false;
    }
    waterFogTextureSlot_ = program_->Uniform("uWaterFogTexture");
    waterFogPlaneSlot_ = program_->Uniform("uWaterFogPlane");
    waterFogFractionPlaneSlot_ = program_->Uniform("uWaterFogFractionPlane");
    waterFogDepthSlot_ = program_->Uniform("uWaterFogDepth");
    waterFogTiledSlot_ = program_->Uniform("uWaterFogTiled");
    waterFogHasAlphaSlot_ = program_->Uniform("uWaterFogHasAlpha");
    waterFogDayTimeSlot_ = program_->Uniform("uWaterFogDayTime");
    vdepTextureSlot_ = program_->Uniform("uVDepTexture");
    worldSamplerUnits_ = {
            {textureSlot_, 0u}, {normalTextureSlot_, 2u}, {specularTextureSlot_, 3u},
            {selfIllumTextureSlot_, 4u}, {environmentTextureSlot_, 5u, true}, {lightingTextureSlot_, 6u},
            {fresnelTextureSlot_, 7u}, {cloudTextureSlot_, 8u}, {dirtTextureSlot_, 9u}, {blend2TextureSlot_, 9u},
            {translucentTextureSlot_, 10u}, {blendMaskTextureSlot_, 10u}, {stripeTextureSlot_, 11u},
            {occlusionTextureSlot_, 12u}, {preLightTextureSlot_, 13u}, {maskTextureSlot_, 14u},
            {ambientCubeTextureSlot_, 15u, true}, {cubeInvHemiTextureSlot_, 16u, true}, {hemiSpecTextureSlot_, 17u},
            {skyHorizonTextureSlot_, 18u}, {waterReflectionTextureSlot_, 19u}, {waterRefractionTextureSlot_, 20u},
            {vdepTextureSlot_, 21u}, {paraSphereTextureSlot_, 22u, true}};
    static_assert(WorldTextureUnitCount == WorldTextureUnits::ShadowFirst);
    drawDataBindings_ = {program_->BlockBinding("FvDrawData"), program_->BlockBinding("FvPrelight"),
                         program_->BlockBinding("FvPacked"), program_->BlockBinding("FvLights")};
    vdepEyeVisualSlot_ = program_->Uniform("uVDepEyeVisual");
    vdepTreeMipMaxZSlot_ = program_->Uniform("uVDepTreeMipMaxZ");
    vdepViewProjectionSlot_ = program_->Uniform("uVDepViewProjection");
    return true;
}

bool Renderer::BuildHemiProgram(std::string *error) {
    hemiProgram_ = BuildGlslProgram(*gpu_, HemiVertexShader, HemiFragmentShader, "hemi", error);
    if (!hemiProgram_) return false;
    hemiNormalTextureSlot_ = hemiProgram_->Uniform("uNormalTexture");
    hemiPassColorAttenuationSlot_ = hemiProgram_->Uniform("uColorAttenuation");
    hemiPassDirectionSlot_ = hemiProgram_->Uniform("uDirection");
    hemiPassWorldToHemiSlot_ = hemiProgram_->Uniform("uWorldToHemi");
    hemiPassDiffuseExponentSlot_ = hemiProgram_->Uniform("uDiffuseExponent");
    hemiPassAlphaExponentSlot_ = hemiProgram_->Uniform("uAlphaExponent");
    hemiPassInverseTargetSizeSlot_ = hemiProgram_->Uniform("uInverseTargetSize");

    // CPlugFileGen::GenHemiReflec(256, 256), recovered directly from the
    // standard bitmap constructor used by TexRender_Hemisphere's PC3 pass.
    constexpr std::uint32_t NormalSize = 256u;
    std::vector<std::uint32_t> normalPixels(
            static_cast<std::size_t>(NormalSize) * NormalSize);
    for (std::uint32_t row = 0u; row < NormalSize; ++row) {
        const int y = static_cast<int>(row) -
                static_cast<int>(NormalSize / 2u);
        const float v = static_cast<float>(y) /
                (static_cast<float>(NormalSize) * 0.5f);
        for (std::uint32_t column = 0u; column < NormalSize; ++column) {
            const int x = static_cast<int>(column) -
                    static_cast<int>(NormalSize / 2u);
            const float u = static_cast<float>(x) /
                    (static_cast<float>(NormalSize) * 0.5f);
            const float radiusSquared = u * u + v * v;
            glm::vec3 normal(0.0f);
            if (radiusSquared < 1.0f) {
                const float root = std::sqrt(1.0f - radiusSquared);
                normal = glm::normalize(glm::vec3(
                        -2.0f * root * u,
                        -2.0f * root * v,
                        1.0f - 2.0f * root * root));
            }
            const glm::vec3 encoded = glm::clamp(
                    (normal + 1.0f) * 32767.0f,
                    glm::vec3(0.0f), glm::vec3(65535.0f));
            // The generator first truncates each channel to UNORM16. The
            // native A2B10G10R10 upload then rounds that value to ten bits
            // with a 31/64 bias. This reproduces every component of the
            // captured 256x256 source texture exactly.
            const auto packed10 = [](float value) {
                const std::uint32_t unorm16 =
                        static_cast<std::uint16_t>(value);
                return std::min((unorm16 + 31u) >> 6u, 1023u);
            };
            const std::uint32_t red = packed10(encoded.x);
            const std::uint32_t green = packed10(encoded.y);
            const std::uint32_t blue = packed10(encoded.z);
            normalPixels[static_cast<std::size_t>(row) * NormalSize +
                         column] = red | (green << 10u) | (blue << 20u);
        }
    }
    hemiNormalTexture_ = CreateRenderTexture(*gpu_, VK_FORMAT_A2B10G10R10_UNORM_PACK32, NormalSize, NormalSize,
                                             VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                             "hemisphere normals");
    gpu_->Upload(hemiNormalTexture_, 0u, 0u, 0u, 0u, NormalSize, NormalSize, normalPixels.data(),
                 normalPixels.size() * sizeof(std::uint32_t));

    // UploadScene resizes the generated bitmap for the active texture quality.
    // The live HemiSpec stage keeps the generator's wrap sampler. This is
    // visible at the bottom edge of the active atlas cell: bilinear samples
    // near V=1 blend its highlight with the empty opposite edge instead of
    // clamping the last texel.
    hemiSpecTexture_ = CreateRenderTexture(*gpu_, VK_FORMAT_R8G8B8A8_UNORM,
                                           static_cast<std::uint32_t>(hemiSpecTargetSize_),
                                           static_cast<std::uint32_t>(hemiSpecTargetSize_), VK_FILTER_LINEAR,
                                           VK_SAMPLER_ADDRESS_MODE_REPEAT, "hemisphere specular");
    hemiVertexInput_.Clear();
    return true;
}

bool Renderer::BuildSkyProgram(std::string *error) {
    skyProgram_ = BuildGlslProgram(*gpu_, SkyVertexShader, SkyFragmentShader, "sky", error);
    if (!skyProgram_) return false;
    skyInverseViewProjectionSlot_ = skyProgram_->Uniform("uInverseViewProjection");
    skyTextureSlot_ = skyProgram_->Uniform("uSkyTexture");
    skyWaterEnvironmentSlot_ = skyProgram_->Uniform("uWaterEnvironment");
    skyEnvironmentTextureSlot_ = skyProgram_->Uniform("uEnvironmentTexture");
    skyColorTextureSlot_ = skyProgram_->Uniform("uSkyColorTexture");
    skyHasColorTextureSlot_ = skyProgram_->Uniform("uHasSkyColorTexture");
    skyCloudsMinFallbackSlot_ = skyProgram_->Uniform("uSkyCloudsMin");
    skyCloudsMaxFallbackSlot_ = skyProgram_->Uniform("uSkyCloudsMax");
    skyVertexInput_.Clear();
    return true;
}

namespace {

}  // namespace

bool Renderer::BuildLampReflectionProgram(std::string *error) {
    lampReflectionProgram_ = BuildGlslProgram(*gpu_, LampReflectionVertexShader, LampReflectionFragmentShader,
                                              "lamp reflection", error);
    if (!lampReflectionProgram_) return false;
    lampReflectionViewProjectionSlot_ = lampReflectionProgram_->Uniform("uViewProjection");
    lampReflectionTextureSlot_ = lampReflectionProgram_->Uniform("uTexture");
    vk::VertexInputState &input = lampReflectionVertexInput_;
    input.Clear();
    constexpr std::uint32_t stride = 10u * sizeof(float);
    input.Binding(0u, VK_NULL_HANDLE, 0u, stride);
    input.Attribute(0u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 0u);
    input.Attribute(1u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, 3u * sizeof(float));
    input.Attribute(2u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 7u * sizeof(float));
    return true;
}


bool Renderer::BuildShadowProgram(std::string *error) {
    // Casters take their values from per-draw slots (see ShadowVertexShader);
    // sprites whose quads each hold one point expand in their own program.
    const auto shadowVertexSource = [](bool expand) {
        std::string vertexSource = ShadowVertexShader;
        if (expand) {
            vertexSource.insert(vertexSource.find('\n', vertexSource.find("#version")) + 1u,
                                "#define FV_SPRITE_EXPAND\n");
        }
        return vertexSource;
    };
    const std::string vertexSource = shadowVertexSource(false);
    shadowProgram_ = BuildGlslProgram(*gpu_, vertexSource, ShadowFragmentShader, "shadow", error);
    if (!shadowProgram_) return false;
    // FOREVERVIEWER_NO_SHADOW_OPAQUE_PROGRAM draws every caster through
    // the alpha-tested program.
    if (std::getenv("FOREVERVIEWER_NO_SHADOW_OPAQUE_PROGRAM") == nullptr) {
        shadowOpaqueProgram_ = BuildGlslProgram(*gpu_, vertexSource, ShadowOpaqueFragmentShader, "shadow opaque",
                                                error);
        if (!shadowOpaqueProgram_) return false;
        shadowOpaqueSpriteProgram_ = BuildGlslProgram(*gpu_, shadowVertexSource(true), ShadowOpaqueFragmentShader,
                                                      "shadow opaque sprite", error);
        if (!shadowOpaqueSpriteProgram_) return false;
    }
    shadowSpriteProgram_ = BuildGlslProgram(*gpu_, shadowVertexSource(true), ShadowFragmentShader,
                                            "shadow sprite", error);
    if (!shadowSpriteProgram_) return false;
    shadowLightViewProjectionSlot_ = shadowProgram_->Uniform("uLightViewProjection");
    shadowTextureSlot_ = shadowProgram_->Uniform("uTexture");
    shadowAlphaCompareSlot_ = shadowProgram_->Uniform("uAlphaCompare");
    shadowAlphaReferenceSlot_ = shadowProgram_->Uniform("uAlphaReference");
    // The variants share the alpha-tested program's constant slots and
    // storage bindings, which the shadow pass sets once for whichever
    // variant draws.
    shadowBlockBindings_ = {shadowProgram_->BlockBinding("FvDrawData"), shadowProgram_->BlockBinding("FvPacked")};
    for (const vk::Program *program :
         {shadowOpaqueProgram_.get(), shadowSpriteProgram_.get(), shadowOpaqueSpriteProgram_.get()}) {
        if (program == nullptr) continue;
        const bool fragmentShared = program == shadowOpaqueProgram_.get() ||
                program == shadowOpaqueSpriteProgram_.get() ||
                (program->Uniform("uTexture").offset == shadowTextureSlot_.offset &&
                 program->Uniform("uAlphaCompare").offset == shadowAlphaCompareSlot_.offset &&
                 program->Uniform("uAlphaReference").offset == shadowAlphaReferenceSlot_.offset);
        if (program->Uniform("uLightViewProjection").offset != shadowLightViewProjectionSlot_.offset ||
            !fragmentShared ||
            program->BlockBinding("FvDrawData") != shadowBlockBindings_[0] ||
            program->BlockBinding("FvPacked") != shadowBlockBindings_[1]) {
            if (error != nullptr) *error = "shadow caster programs disagree on their constants or bindings";
            return false;
        }
    }
    for (const int binding : shadowBlockBindings_) {
        if (binding < 0) {
            if (error != nullptr) *error = "shadow caster program lacks a storage block";
            return false;
        }
    }

    // InitShadows_Default (005e63b0) short-circuits to 2048 for every non-NVIDIA
    // adapter, independently of memory or display settings. Keep the existing
    // 4096 fallback when those additional inputs would be needed or the device
    // is unknown; GL driver strings cannot supply the missing native operands.
    baseWorldShadowMapSize_ = 4096u;
    // FOREVERVIEWER_ADAPTER_VENDOR (PCI id, e.g. 0x10de) renders as the game
    // would on that adapter, so frames compare across GPU vendors.
    const char *const vendorOverride = CACHED_GETENV("FOREVERVIEWER_ADAPTER_VENDOR");
    const std::uint32_t adapterVendor = vendorOverride != nullptr
            ? static_cast<std::uint32_t>(std::strtoul(vendorOverride, nullptr, 0))
            : gpu_->GetDevice().VendorId();
    if (adapterVendor != 0u && adapterVendor != 0x10deu) {
        baseWorldShadowMapSize_ = NativeDefaultWorldShadowSize(adapterVendor, 0u, false);
    }
    // FOREVERVIEWER_ADAPTER_MEMORY_MIB: the adapter memory the game read
    // (its 16-bit word at 0x00d55914). NVIDIA adapters reporting 150 MiB or
    // less get the 2048 base map; under Wine the game reads 0.
    if (const char *memory = CACHED_GETENV("FOREVERVIEWER_ADAPTER_MEMORY_MIB")) {
        baseWorldShadowMapSize_ = NativeDefaultWorldShadowSize(
                adapterVendor, static_cast<std::uint16_t>(std::strtoul(memory, nullptr, 0)), false);
    }
    // The five view-dependent PSSM splits retain the group default 1280 square.
    for (std::size_t cascade = 0u; cascade < ShadowCascadeCount; ++cascade) {
        const std::uint32_t shadowSize = cascade == 0u ? baseWorldShadowMapSize_ : 1280u;
        shadowDepthTextures_[cascade] = CreateRenderTexture(*gpu_, VK_FORMAT_D16_UNORM, shadowSize, shadowSize,
                                                            VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                                            "shadow cascade");
        shadowCascadeCleared_[cascade] = false;
        vk::SamplerDesc &sampling = gpu_->Sampling(shadowDepthTextures_[cascade]);
        sampling.compare = true;
        sampling.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    }
    return true;
}

// A vertex shader reading uModel, made to take it from a per-draw slot
// (see GlDrawStateCache::AppendDrawSlot) when gl_BaseInstance is not 0.
static std::string WithDrawDataModel(std::string vertex) {
    for (std::size_t at = vertex.find("uModel"); at != std::string::npos; at = vertex.find("uModel", at + 7u)) {
        vertex.replace(at, 6u, "fvModel");
    }
    vertex.replace(vertex.find("uniform mat4 fvModel;"), 21u, "uniform mat4 uModel;\nmat4 fvModel;");
    vertex.insert(vertex.find('\n', vertex.find("#version")) + 1u,
            "#extension GL_ARB_shader_draw_parameters : require\n"
            "#extension GL_ARB_shader_storage_buffer_object : require\n"
            "layout(std430) readonly buffer FvDrawData { vec4 fvDrawData[]; };\n");
    const std::string main = "void main() {\n";
    vertex.insert(vertex.find(main) + main.size(),
            "    if (gl_BaseInstanceARB != 0) {\n"
            "        int base = gl_BaseInstanceARB * 7;\n"
            "        fvModel = mat4(fvDrawData[base], fvDrawData[base + 1],\n"
            "                fvDrawData[base + 2], fvDrawData[base + 3]);\n"
            "    } else {\n"
            "        fvModel = uModel;\n"
            "    }\n");
    return vertex;
}

// Whether a WithDrawDataModel program has its slots block (at
// BlockBinding("FvDrawData")).
static bool HasDrawDataModel(const vk::Program &program) {
    return program.BlockBinding("FvDrawData") >= 0;
}

bool Renderer::BuildVehicleShadowProgram(std::string *error) {
    vehicleShadowCasterProgram_ = BuildGlslProgram(*gpu_, VehicleShadowCasterVertexShader,
                                                   VehicleShadowCasterFragmentShader, "vehicle shadow caster", error);
    if (!vehicleShadowCasterProgram_) return false;
    vehicleShadowBlurProgram_ = BuildGlslProgram(*gpu_, VehicleShadowBlurVertexShader,
                                                 VehicleShadowBlurFragmentShader, "vehicle shadow blur", error);
    if (!vehicleShadowBlurProgram_) return false;
    // Receivers take their values from per-draw slots.
    vehicleShadowReceiverProgram_ = BuildGlslProgram(*gpu_, VehicleShadowReceiverVertexShader,
                                                     VehicleShadowReceiverFragmentShader, "vehicle shadow receiver",
                                                     error);
    if (!vehicleShadowReceiverProgram_) return false;
    vehicleShadowReceiverSlotsBinding_ = vehicleShadowReceiverProgram_->BlockBinding("FvDrawData");
    if (vehicleShadowReceiverSlotsBinding_ < 0) {
        if (error != nullptr) *error = "vehicle shadow receiver program lacks its slots block";
        return false;
    }
    vehicleShadowCasterModelSlot_ = vehicleShadowCasterProgram_->Uniform("uModel");
    vehicleShadowCasterViewProjectionSlot_ = vehicleShadowCasterProgram_->Uniform("uProjector");
    vehicleShadowCasterFactorSlot_ = vehicleShadowCasterProgram_->Uniform("uFactor");
    vehicleShadowCasterSubVisualWeightSlot_ = vehicleShadowCasterProgram_->Uniform("uSubVisualWeight");
    vehicleShadowBlurTextureSlot_ = vehicleShadowBlurProgram_->Uniform("uTexture");
    vehicleShadowBlurDirectionSlot_ = vehicleShadowBlurProgram_->Uniform("uDirection");
    vehicleShadowReceiverViewProjectionSlot_ = vehicleShadowReceiverProgram_->Uniform("uViewProjection");
    vehicleShadowReceiverInverseViewportSlot_ = vehicleShadowReceiverProgram_->Uniform("uInverseViewport");
    vehicleShadowReceiverProjectorSlot_ = vehicleShadowReceiverProgram_->Uniform("uProjector");
    vehicleShadowReceiverLightDirectionSlot_ = vehicleShadowReceiverProgram_->Uniform("uLightDirection");
    vehicleShadowReceiverDistanceFadePlaneSlot_ = vehicleShadowReceiverProgram_->Uniform("uDistanceFadePlane");
    vehicleShadowReceiverSurfaceAttenuationSlot_ = vehicleShadowReceiverProgram_->Uniform("uSurfaceAttenuation");
    vehicleShadowReceiverTextureSlot_ = vehicleShadowReceiverProgram_->Uniform("uTexture");
    vehicleShadowReceiverDistanceRampTextureSlot_ = vehicleShadowReceiverProgram_->Uniform("uDistanceRampTexture");
    vehicleShadowReceiverBoundsMinimumSlot_ = vehicleShadowReceiverProgram_->Uniform("uBoundsMinimum");
    vehicleShadowReceiverBoundsMaximumSlot_ = vehicleShadowReceiverProgram_->Uniform("uBoundsMaximum");
    vehicleShadowReceiverClipVolumeSlot_ = vehicleShadowReceiverProgram_->Uniform("uClipVolume");

    constexpr std::uint32_t Size = NativeDirectionalVehicleShadowTextureSize;
    vehicleShadowVertexInput_.Clear();
    for (vk::TextureId &texture : vehicleShadowTextures_) {
        texture = CreateRenderTexture(*gpu_, VK_FORMAT_R8G8B8A8_UNORM, Size, Size, VK_FILTER_LINEAR,
                                      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, "vehicle shadow");
    }
    vehicleShadowScratchTexture_ = CreateRenderTexture(*gpu_, VK_FORMAT_R8G8B8A8_UNORM, Size, Size,
                                                       VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                                       "vehicle shadow scratch");
    vehicleShadowDepthTexture_ = CreateRenderTexture(*gpu_, VK_FORMAT_D16_UNORM, Size, Size, VK_FILTER_NEAREST,
                                                     VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, "vehicle shadow depth");
    std::array<std::uint8_t,
               NativeDirectionalVehicleShadowTextureSize * 4u> ramp{};
    for (std::uint32_t index = 0u;
         index < NativeDirectionalVehicleShadowTextureSize; ++index) {
        const std::uint8_t value =
                NativeDirectionalVehicleShadowDistanceRampByte(index);
        ramp[index * 4u + 0u] = value;
        ramp[index * 4u + 1u] = value;
        ramp[index * 4u + 2u] = value;
        ramp[index * 4u + 3u] =
                NativeDirectionalVehicleShadowDistanceRampAlphaByte(index);
    }
    vk::ImageDesc rampDesc;
    rampDesc.format = VK_FORMAT_R8G8B8A8_UNORM;
    rampDesc.width = NativeDirectionalVehicleShadowTextureSize;
    rampDesc.height = 1u;
    vehicleShadowDistanceRampTexture_ = gpu_->CreateTexture(rampDesc, "vehicle shadow distance ramp");
    vk::SamplerDesc &rampSampling = gpu_->Sampling(vehicleShadowDistanceRampTexture_);
    rampSampling.minFilter = rampSampling.magFilter = VK_FILTER_LINEAR;
    rampSampling.mipmaps = false;
    rampSampling.addressU = rampSampling.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    gpu_->Upload(vehicleShadowDistanceRampTexture_, 0u, 0u, 0u, 0u, NativeDirectionalVehicleShadowTextureSize, 1u,
                 ramp.data(), ramp.size());
    return true;
}

bool Renderer::BuildVehicleProjectorProgram(std::string *error) {
    // Batched receivers take uModel from per-draw slots.
    projectorDrawData_ = DrawDataSupported();
    const std::string vertexSource = projectorDrawData_
            ? WithDrawDataModel(VehicleProjectorVertexShader) : VehicleProjectorVertexShader;
    vehicleProjectorProgram_ = BuildGlslProgram(*gpu_, vertexSource, VehicleProjectorFragmentShader,
                                                "vehicle projector", error);
    if (!vehicleProjectorProgram_) return false;
    if (projectorDrawData_) projectorDrawData_ = HasDrawDataModel(*vehicleProjectorProgram_);
    vehicleProjectorViewProjectionSlot_ = vehicleProjectorProgram_->Uniform("uViewProjection");
    vehicleProjectorViewportOffsetSlot_ = vehicleProjectorProgram_->Uniform("uViewportOffset");
    vehicleProjectorModelSlot_ = vehicleProjectorProgram_->Uniform("uModel");
    vehicleProjectorWorldToLocalSlot_ = vehicleProjectorProgram_->Uniform("uProjectorWorldToLocal");
    vehicleProjectorCenterHalfSlot_ = vehicleProjectorProgram_->Uniform("uFrustumCenterHalf");
    vehicleProjectorDepthCenterHalfSlot_ = vehicleProjectorProgram_->Uniform("uFrustumDepthCenterHalf");
    vehicleProjectorDepthScaleOffsetSlot_ = vehicleProjectorProgram_->Uniform("uProjectorDepthScaleOffset");
    vehicleProjectorUvScaleOffsetSlot_ = vehicleProjectorProgram_->Uniform("uProjectorUvScaleOffset");
    vehicleProjectorTextureSlot_ = vehicleProjectorProgram_->Uniform("uTexture");
    vehicleProjectorSubVisualWeightSlot_ = vehicleProjectorProgram_->Uniform("uSubVisualWeight");
    return true;
}

bool Renderer::BuildVehicleFlareProgram(std::string *error) {
    vehicleFlareProgram_ = BuildGlslProgram(*gpu_, VehicleFlareVertexShader, VehicleFlareFragmentShader, "vehicle flare", error);
    if (!vehicleFlareProgram_) return false;
    vehicleFlareViewProjectionSlot_ = vehicleFlareProgram_->Uniform("uViewProjection");
    vehicleFlareCenterSizeSlot_ = vehicleFlareProgram_->Uniform("uCenterSize");
    vehicleFlareCameraRightSlot_ = vehicleFlareProgram_->Uniform("uCameraRight");
    vehicleFlareCameraUpSlot_ = vehicleFlareProgram_->Uniform("uCameraUp");
    vehicleFlareInverseViewportSlot_ = vehicleFlareProgram_->Uniform("uInverseViewport");
    vehicleFlareColorSlot_ = vehicleFlareProgram_->Uniform("uColor");
    vehicleFlareTextureSlot_ = vehicleFlareProgram_->Uniform("uTexture");
    vehicleFlareLightOccTextureSlot_ = vehicleFlareProgram_->Uniform("uLightOccTexture");
    vehicleFlareUseLightOccSlot_ = vehicleFlareProgram_->Uniform("uUseLightOcc");
    directionalBodySlot_ = vehicleFlareProgram_->Uniform("uDirectionalBody");
    directionalBodyCenterHalfSlot_ = vehicleFlareProgram_->Uniform("uBodyCenterHalf");
    directionalBodyDepthSlot_ = vehicleFlareProgram_->Uniform("uBodyDepth");
    constexpr std::array<float, 24> vertices{{
            -1.0f, -1.0f, 0.0f, 1.0f,
             1.0f, -1.0f, 1.0f, 1.0f,
             1.0f,  1.0f, 1.0f, 0.0f,
            -1.0f, -1.0f, 0.0f, 1.0f,
             1.0f,  1.0f, 1.0f, 0.0f,
            -1.0f,  1.0f, 0.0f, 0.0f,
    }};
    vehicleFlareVertexBuffer_ = gpu_->CreateBuffer(sizeof(vertices), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                                  vk::MemoryUse::Device, vertices.data());
    vehicleFlareVertexInput_.Clear();
    vehicleFlareVertexInput_.Binding(0u, gpu_->Handle(vehicleFlareVertexBuffer_), 0u, 4u * sizeof(float));
    vehicleFlareVertexInput_.Attribute(0u, 0u, VK_FORMAT_R32G32_SFLOAT, 0u);
    vehicleFlareVertexInput_.Attribute(1u, 0u, VK_FORMAT_R32G32_SFLOAT, 2u * sizeof(float));

    vehicleFlareOcclusionProgram_ = BuildGlslProgram(*gpu_, VehicleFlareOcclusionVertexShader,
                                                     VehicleFlareOcclusionFragmentShader, "vehicle flare occlusion",
                                                     error);
    if (!vehicleFlareOcclusionProgram_) return false;
    vehicleFlareOcclusionViewProjectionSlot_ = vehicleFlareOcclusionProgram_->Uniform("uViewProjection");
    vehicleFlareOcclusionPositionSlot_ = vehicleFlareOcclusionProgram_->Uniform("uPosition");
    vehicleFlareOcclusionInverseViewportSlot_ = vehicleFlareOcclusionProgram_->Uniform("uInverseViewport");
    vehicleFlareOcclusionVertexInput_.Clear();
    return true;
}

bool Renderer::BuildPostProgram(std::string *error) {
    postProgram_ = BuildGlslProgram(*gpu_, PostVertexShader, PostFragmentShader, "post", error);
    if (!postProgram_) return false;
    postSceneTextureSlot_ = postProgram_->Uniform("uSceneTexture");
    postDepthTextureSlot_ = postProgram_->Uniform("uDepthBlurTexture");
    postTexelSizeSlot_ = postProgram_->Uniform("uTexelSize");
    postNearFarSlot_ = postProgram_->Uniform("uNearFar");
    postFocusScaleSlot_ = postProgram_->Uniform("uFocusScale");
    postMaximumCocSlot_ = postProgram_->Uniform("uMaximumCoc");
    postEffectsEnabledSlot_ = postProgram_->Uniform("uPostEffectsEnabled");

    depthBlurProgram_ = BuildGlslProgram(*gpu_, PostVertexShader, DepthBlurFragmentShader, "depth blur", error);
    if (!depthBlurProgram_) return false;
    depthBlurDepthTextureSlot_ = depthBlurProgram_->Uniform("uDepthTexture");
    depthBlurNearFarSlot_ = depthBlurProgram_->Uniform("uNearFar");
    depthBlurFocusScaleSlot_ = depthBlurProgram_->Uniform("uFocusScale");

    bloomProgram_ = BuildGlslProgram(*gpu_, PostVertexShader, BloomFragmentShader, "bloom", error);
    if (!bloomProgram_) return false;
    bloomSourceTextureSlot_ = bloomProgram_->Uniform("uSourceTexture");
    bloomTexelSizeSlot_ = bloomProgram_->Uniform("uTexelSize");
    bloomExtractSlot_ = bloomProgram_->Uniform("uExtract");
    bloomHorizontalSlot_ = bloomProgram_->Uniform("uHorizontal");

    colorsProgram_ = BuildGlslProgram(*gpu_, PostVertexShader, ColorsFragmentShader, "colors", error);
    if (!colorsProgram_) return false;
    colorsSceneTextureSlot_ = colorsProgram_->Uniform("uSceneTexture");
    colorsBloomTextureSlot_ = colorsProgram_->Uniform("uBloomTexture");
    colorsDepthTextureSlot_ = colorsProgram_->Uniform("uDepthTexture");
    colorsNearFarSlot_ = colorsProgram_->Uniform("uNearFar");
    colorsDepthRangeSlot_ = colorsProgram_->Uniform("uDepthRange");
    colorsContrastSlot_ = colorsProgram_->Uniform("uContrastPower");
    colorsContrastFarSlot_ = colorsProgram_->Uniform("uContrastPowerZFar");
    colorsLinearRowsSlot_ = colorsProgram_->Uniform("uLinearRows[0]");
    colorsLinearFarRowsSlot_ = colorsProgram_->Uniform("uLinearRowsZFar[0]");
    // Frame targets are made by EnsureFrameTargets and EnsureVDepTarget.
    vk::ProgramSources resolve;
    resolve.name = "water resolve";
    resolve.compute = NativeWaterResolveShader();
    waterResolve_ = std::make_unique<NativeWaterResolveProgram>();
    waterResolve_->program = vk::Program::Build(gpu_->GetDevice(), resolve, error);
    if (!waterResolve_->program) return false;
    waterResolve_->samples = waterResolve_->program->Uniform("uSamples");
    waterResolve_->source = waterResolve_->program->Sampler("uSource");
    waterResolve_->destination = waterResolve_->program->StorageImage("uDestination");
    waterSupportedSamples_ = NativeWaterSupportedSamples(gpu_->GetDevice());
    return true;
}

}  // namespace foreverviewer
