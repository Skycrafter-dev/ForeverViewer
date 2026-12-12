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
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
#include "app/viewer/native_game_caster_program.h"
#endif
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
#include "shadow_receiver_pass_frag.h"
#include "shadow_receiver_pass_vert.h"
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
    cloudLightOccProgram_.program = BuildGlslProgram(*gpu_, CloudLightOccVertexShader, CloudLightOccFragmentShader,
                                             "cloud light occlusion", error);
    if (!cloudLightOccProgram_.program) return false;
    cloudLightOccProgram_.copyProgram = BuildGlslProgram(*gpu_, PostVertexShader, CloudLightOccCopyFragmentShader,
                                                 "cloud light occlusion copy", error);
    if (!cloudLightOccProgram_.copyProgram) return false;
    cloudLightOccProgram_.modelSlot = cloudLightOccProgram_.program->Uniform("uModel");
    cloudLightOccProgram_.spritePreparedSlot = cloudLightOccProgram_.program->Uniform("uSpritePrepared");
    cloudLightOccProgram_.spriteExpandSlot = cloudLightOccProgram_.program->Uniform("uSpriteExpand");
    cloudLightOccProgram_.spriteAxesSlot = cloudLightOccProgram_.program->Uniform("uSpriteAxes");
    cloudLightOccProgram_.visualProjectionSlot = cloudLightOccProgram_.program->Uniform("uVisualProjection");
    cloudLightOccProgram_.inverseViewportSlot = cloudLightOccProgram_.program->Uniform("uInverseViewport");
    cloudLightOccProgram_.cameraPositionSlot = cloudLightOccProgram_.program->Uniform("uCameraPosition");
    cloudLightOccProgram_.cameraRightSlot = cloudLightOccProgram_.program->Uniform("uCameraRight");
    cloudLightOccProgram_.cameraUpSlot = cloudLightOccProgram_.program->Uniform("uCameraUp");
    cloudLightOccProgram_.rightSlot = cloudLightOccProgram_.program->Uniform("uLightRight");
    cloudLightOccProgram_.upSlot = cloudLightOccProgram_.program->Uniform("uLightUp");
    cloudLightOccProgram_.forwardSlot = cloudLightOccProgram_.program->Uniform("uLightForward");
    cloudLightOccProgram_.cotHalfFovSlot = cloudLightOccProgram_.program->Uniform("uCotHalfFov");
    cloudLightOccProgram_.underBlendSlot = cloudLightOccProgram_.program->Uniform("uUnderBlend");
    cloudLightOccProgram_.fadeBoundsMinimumSlot = cloudLightOccProgram_.program->Uniform("uFadeBoundsMinimum");
    cloudLightOccProgram_.fadeBoundsInverseExtentSlot = cloudLightOccProgram_.program->Uniform("uFadeBoundsInverseExtent");
    cloudLightOccProgram_.atlasTextureSlot = cloudLightOccProgram_.program->Uniform("uAtlasTexture");
    cloudLightOccProgram_.copyTextureSlot = cloudLightOccProgram_.copyProgram->Uniform("uTexture");
    vk::ImageDesc target;
    target.format = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    target.width = target.height = static_cast<std::uint32_t>(cloudLightOcc_.targetSize);
    target.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    cloudLightOcc_.texture = gpu_->CreateTexture(target, "cloud light occlusion");
    vk::SamplerDesc &occlusion = gpu_->Sampling(cloudLightOcc_.texture);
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
    fogProgram_.program = BuildGlslProgram(*gpu_, PostVertexShader, FogFragmentShader, "fog", error);
    if (!fogProgram_.program) return false;
    fogProgram_.sceneTextureSlot = fogProgram_.program->Uniform("uSceneTexture");
    fogProgram_.depthTextureSlot = fogProgram_.program->Uniform("uDepthTexture");
    fogProgram_.nearFarSlot = fogProgram_.program->Uniform("uNearFar");
    fogProgram_.rangeDensitySlot = fogProgram_.program->Uniform("uRangeDensity");
    fogProgram_.colorSlot = fogProgram_.program->Uniform("uFogColor");
    fogProgram_.modeSlot = fogProgram_.program->Uniform("uFogMode");
    return true;
}

bool Renderer::BuildVDepGutterProgram(std::string *error) {
    vdepGutterProgram_.program = BuildGlslProgram(*gpu_, PostVertexShader, VDepGutterFragmentShader, "vdep gutter", error);
    if (!vdepGutterProgram_.program) return false;
    vdepGutterProgram_.sourceSlot = vdepGutterProgram_.program->Uniform("uSource");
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
    // FOREVERVIEWER_INSTANCE_IDS=triangles: ids name the triangle too (gl_PrimitiveID).
    if (const char *ids = std::getenv("FOREVERVIEWER_INSTANCE_IDS"); ids != nullptr && std::strcmp(ids, "triangles") == 0)
    {
        const std::size_t version = race.fragment.find("#version");
        const std::size_t at = version == std::string::npos ? 0u : race.fragment.find('\n', version) + 1u;
        race.fragment.insert(at, "#define FV_TRIANGLE_IDS 1\n");
    }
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
    if (worldProgram_.residentVariant.valid()) worldProgram_.residentVariant.wait();
    worldProgram_.program = vk::Program::Build(gpu_->GetDevice(), race, error);
    if (!worldProgram_.program) return false;
    // Resident windows' variant, compiled ahead on its own thread (its first
    // recording would wait for it).
    worldProgram_.residentVariant = std::async(std::launch::async, [program = worldProgram_.program.get()] { program->Resident(); });
    // The local lights are read below uLocalLightCount, every entry of which
    // each draw sets (resident windows then leave the rest as they are).
    worldProgram_.program->SetCountBounded({"uLocalLightColorInvRadius2", "uLocalLightPositionInvCosRange",
                               "uLocalLightDirectionCosOuter", "uLocalLightIsSpot", "uLocalLightFalloff"});
    worldProgram_.viewProjectionSlot = worldProgram_.program->Uniform("uViewProjection");
    worldProgram_.visualProjectionSlot = worldProgram_.program->Uniform("uVisualProjection");
    worldProgram_.visualProjectionCoordinatesSlot = worldProgram_.program->Uniform("uVisualProjectionCoordinates");
    worldProgram_.nativeRasterSlot = worldProgram_.program->Uniform("uNativeRaster");
    worldProgram_.nativeDiffuseRowsSlot = worldProgram_.program->Uniform("uNativeDiffuseRows");
    worldProgram_.inverseViewportSlot = worldProgram_.program->Uniform("uInverseViewport");
    worldProgram_.viewportOriginXScaleSlot = worldProgram_.program->Uniform("uViewportOriginXScale");
    worldProgram_.viewportOriginYScaleSlot = worldProgram_.program->Uniform("uViewportOriginYScale");
    worldProgram_.modelSlot = worldProgram_.program->Uniform("uModel");
    worldProgram_.tintSlot = worldProgram_.program->Uniform("uTint");
    worldProgram_.textureSlot = worldProgram_.program->Uniform("uTexture");
    worldProgram_.hasTextureSlot = worldProgram_.program->Uniform("uHasTexture");
    worldProgram_.useAlphaSlot = worldProgram_.program->Uniform("uUseAlpha");
    worldProgram_.alphaCompareSlot = worldProgram_.program->Uniform("uAlphaCompare");
    worldProgram_.alphaReferenceSlot = worldProgram_.program->Uniform("uAlphaReference");
    worldProgram_.debugInstanceSlot = worldProgram_.program->Uniform("uDebugInstance");
    worldProgram_.noDiscardSlot = worldProgram_.program->Uniform("uNoDiscard");
    worldProgram_.debugInstanceColorSlot = worldProgram_.program->Uniform("uDebugInstanceColor");
    worldProgram_.ghostOverlaySlot = worldProgram_.program->Uniform("uGhostOverlay");
    worldProgram_.normalTextureSlot = worldProgram_.program->Uniform("uNormalTexture");
    worldProgram_.hasNormalTextureSlot = worldProgram_.program->Uniform("uHasNormalTexture");
    worldProgram_.specularTextureSlot = worldProgram_.program->Uniform("uSpecularTexture");
    worldProgram_.hasSpecularTextureSlot = worldProgram_.program->Uniform("uHasSpecularTexture");
    worldProgram_.selfIllumTextureSlot = worldProgram_.program->Uniform("uSelfIllumTexture");
    worldProgram_.hasSelfIllumTextureSlot = worldProgram_.program->Uniform("uHasSelfIllumTexture");
    worldProgram_.lightingTextureSlot = worldProgram_.program->Uniform("uLightingTexture");
    worldProgram_.hasLightingTextureSlot = worldProgram_.program->Uniform("uHasLightingTexture");
    worldProgram_.generatedLightingSlot = worldProgram_.program->Uniform("uGeneratedLighting");
    worldProgram_.preLightScaleOffsetSlot = worldProgram_.program->Uniform("uPreLightScaleOffset");
    worldProgram_.hasPreLightMappingSlot = worldProgram_.program->Uniform("uHasPreLightMapping");
    worldProgram_.preLightUvIndexSlot = worldProgram_.program->Uniform("uPreLightUvIndex");
    worldProgram_.grassUvRowsSlot = worldProgram_.program->Uniform("uGrassUvRows[0]");
    worldProgram_.nativeTerrainUvSlot = worldProgram_.program->Uniform("uNativeTerrainUv");
    worldProgram_.terrainUvRowsSlot = worldProgram_.program->Uniform("uTerrainUvRows[0]");
    worldProgram_.grassLightingScaleSlot = worldProgram_.program->Uniform("uGrassLightingScale");
    worldProgram_.cloudPhaseSlot = worldProgram_.program->Uniform("uCloudPhase");
    worldProgram_.cloudUvRowsSlot = worldProgram_.program->Uniform("uCloudUvRows");
    worldProgram_.useNativeCloudUvSlot = worldProgram_.program->Uniform("uUseNativeCloudUv");
    worldProgram_.vehicleWorldToLocalSlot = worldProgram_.program->Uniform("uVehicleWorldToLocal");
    worldProgram_.lightFromMapCenterHalfSlot = worldProgram_.program->Uniform("uLightFromMapCenterHalf");
    worldProgram_.lightFromMapTextureSlot = worldProgram_.lightingTextureSlot;
    worldProgram_.hasLightFromMapSlot = worldProgram_.program->Uniform("uHasLightFromMap");
    worldProgram_.cloudTextureSlot = worldProgram_.program->Uniform("uCloudTexture");
    worldProgram_.skipCloudTextureSlot = worldProgram_.program->Uniform("uSkipCloudTexture");
    worldProgram_.grassLightMapSlot = worldProgram_.program->Uniform("uGrassLightMap");
    worldProgram_.zeroOutputAlphaSlot = worldProgram_.program->Uniform("uZeroOutputAlpha");
    worldProgram_.hasCloudTextureSlot = worldProgram_.program->Uniform("uHasCloudTexture");
    worldProgram_.cloudBBoxScaleSlot = worldProgram_.program->Uniform("uCloudBBoxScale");
    worldProgram_.cloudBBoxOffsetSlot = worldProgram_.program->Uniform("uCloudBBoxOffset");
    worldProgram_.cloudLightOccProjectionSlot = worldProgram_.program->Uniform("uCloudLightOccProjection");
    worldProgram_.cloudLightOccLocalSlot = worldProgram_.program->Uniform("uCloudLightOccLocal");
    worldProgram_.cloudLightOccColorSlot = worldProgram_.program->Uniform("uCloudLightOccColor");
    worldProgram_.materialModeSlot = worldProgram_.program->Uniform("uMaterialMode");
    worldProgram_.vertexColorIsPrelightSlot = worldProgram_.program->Uniform("uVertexColorIsPrelight");
    worldProgram_.nativeWarpLightingSlot = worldProgram_.program->Uniform("uNativeWarpLighting");
    worldProgram_.nativeWarpScreenShadowSlot = worldProgram_.program->Uniform("uNativeWarpScreenShadow");
    worldProgram_.worldTextureAnisotropicSlot = worldProgram_.program->Uniform("uWorldTextureAnisotropic");
    worldProgram_.nativeStartLogoSlot = worldProgram_.program->Uniform("uNativeStartLogo");
    worldProgram_.nativeRoadGridSlot = worldProgram_.program->Uniform("uNativeRoadGrid");
    worldProgram_.nativeWarpMaterialSlot = worldProgram_.program->Uniform("uNativeWarpMaterial");
    worldProgram_.nativeFogEnabledSlot = worldProgram_.program->Uniform("uNativeFogEnabled");
    worldProgram_.nativeWorldFogEnabledSlot = worldProgram_.program->Uniform("uNativeWorldFogEnabled");
    worldProgram_.nativeFogColorSlot = worldProgram_.program->Uniform("uNativeFogColor");
    worldProgram_.nativeFogPlaneSlot = worldProgram_.program->Uniform("uNativeFogPlane");
    worldProgram_.backgroundDepthTextureSlot = worldProgram_.program->Uniform("uBackgroundDepthTexture");
    worldProgram_.backgroundDepthReadySlot = worldProgram_.program->Uniform("uBackgroundDepthReady");
    worldProgram_.subVisualWeightSlot = worldProgram_.program->Uniform("uSubVisualWeight");
    worldProgram_.materialDebugModeSlot = worldProgram_.program->Uniform("uMaterialDebugMode");
    worldProgram_.blend2TextureSlot = worldProgram_.program->Uniform("uBlend2Texture");
    worldProgram_.blendMaskTextureSlot = worldProgram_.program->Uniform("uBlendMaskTexture");
    worldProgram_.stripeTextureSlot = worldProgram_.program->Uniform("uStripeTexture");
    worldProgram_.occlusionTextureSlot = worldProgram_.program->Uniform("uOcclusionTexture");
    worldProgram_.preLightTextureSlot = worldProgram_.program->Uniform("uPreLightTexture");
    worldProgram_.maskTextureSlot = worldProgram_.program->Uniform("uMaskTexture");
    worldProgram_.dirtTextureSlot = worldProgram_.program->Uniform("uDirtTexture");
    worldProgram_.hasDirtTextureSlot = worldProgram_.program->Uniform("uHasDirtTexture");
    worldProgram_.translucentTextureSlot = worldProgram_.program->Uniform("uTranslucentTexture");
    worldProgram_.hasTranslucentTextureSlot = worldProgram_.program->Uniform("uHasTranslucentTexture");
    worldProgram_.vehicleGlassPassSlot = worldProgram_.program->Uniform("uVehicleGlassPass");
    worldProgram_.vehicleHemiPositionSlot = worldProgram_.program->Uniform("uVehicleHemiPosition");
    worldProgram_.vehicleDirtIntensityGlossSlot = worldProgram_.program->Uniform("uVehicleDirtIntensityGloss");
    worldProgram_.fresnelTextureSlot = worldProgram_.program->Uniform("uFresnelTexture");
    worldProgram_.hasFresnelTextureSlot = worldProgram_.program->Uniform("uHasFresnelTexture");
    worldProgram_.environmentTextureSlot = worldProgram_.program->Uniform("uEnvironmentTexture");
    worldProgram_.paraSphereTextureSlot = worldProgram_.program->Uniform("uParaSphereTexture");
    worldProgram_.bayGridOffsetSlot = worldProgram_.program->Uniform("uBayGridOffset");
    worldProgram_.nativeBayEyeSlot = worldProgram_.program->Uniform("uNativeBayEye");
    worldProgram_.bayEyeInVisualSlot = worldProgram_.program->Uniform("uBayEyeInVisual");
    worldProgram_.bayVisualToWorldSlot = worldProgram_.program->Uniform("uBayVisualToWorld");
    worldProgram_.bayInvGridSizeSlot = worldProgram_.program->Uniform("uBayInvGridSize");
    worldProgram_.baySphereScaleSlot = worldProgram_.program->Uniform("uBaySphereScale");
    worldProgram_.hasEnvironmentTextureSlot = worldProgram_.program->Uniform("uHasEnvironmentTexture");
    worldProgram_.environmentStrengthSlot = worldProgram_.program->Uniform("uEnvironmentStrength");
    worldProgram_.ambientCubeTextureSlot = worldProgram_.program->Uniform("uAmbientCubeTexture");
    worldProgram_.skyHorizonTextureSlot = worldProgram_.program->Uniform("uSkyHorizonTexture");
    worldProgram_.skyCloudsMinSlot = worldProgram_.program->Uniform("uSkyCloudsMin");
    worldProgram_.skyCloudsMaxSlot = worldProgram_.program->Uniform("uSkyCloudsMax");
    worldProgram_.skyGradientUSlot = worldProgram_.program->Uniform("uSkyGradientU");
    worldProgram_.skyGradientVSlot = worldProgram_.program->Uniform("uSkyGradientV");
    worldProgram_.nativeFixedSkyColorSlot = worldProgram_.program->Uniform("uNativeFixedSkyColor");
    worldProgram_.fixedSkyColorSlot = worldProgram_.program->Uniform("uFixedSkyColor");
    worldProgram_.cameraPositionSlot = worldProgram_.program->Uniform("uCameraPosition");
    worldProgram_.headlightPassSlot = worldProgram_.program->Uniform("uHeadlightPass");
    worldProgram_.headlightProjectionSlot = worldProgram_.program->Uniform("uHeadlightProjection");
    worldProgram_.headlightPositionSlot = worldProgram_.program->Uniform("uHeadlightPosition");
    worldProgram_.headlightColorSlot = worldProgram_.program->Uniform("uHeadlightColor");
    worldProgram_.headlightTextureSlot = worldProgram_.program->Uniform("uHeadlightTexture");
    worldProgram_.sunDirectionSlot = worldProgram_.program->Uniform("uSunDirection");
    worldProgram_.sunColorSlot = worldProgram_.program->Uniform("uSunColor");
    worldProgram_.lightGenScaleTransSlot = worldProgram_.program->Uniform("uLightGenScaleTrans");
    worldProgram_.packedPreLightSlot = worldProgram_.program->Uniform("uPackedPreLightAD");
    worldProgram_.ambientColorSlot = worldProgram_.program->Uniform("uAmbientColor");
    worldProgram_.vertexPrelightScaleTransSlot = worldProgram_.program->Uniform("uVertexPrelightScaleTrans");
    worldProgram_.hasGeneratedPrelightSlot = worldProgram_.program->Uniform("uHasGeneratedPrelight");
    worldProgram_.nativeBaseDiffusePrelightSlot = worldProgram_.program->Uniform("uNativeBaseDiffusePrelight");
    worldProgram_.nativeTwoSidedDiffusePrelightSlot = worldProgram_.program->Uniform("uNativeTwoSidedDiffusePrelight");
    worldProgram_.doubleSidedLightColorSlot = worldProgram_.program->Uniform("uDoubleSidedLightColor");
    worldProgram_.worldSpacePrelightSlot = worldProgram_.program->Uniform("uWorldSpacePrelight");
    worldProgram_.hasPackedWorldPositionSlot = worldProgram_.program->Uniform("uHasPackedWorldPosition");
    worldProgram_.streamPullSlot = worldProgram_.program->Uniform("uStreamPull");
    worldProgram_.nativeVertexSpecularSlot = worldProgram_.program->Uniform("uNativeVertexSpecular");
    worldProgram_.nativeTunnelReflectionSlot = worldProgram_.program->Uniform("uNativeTunnelReflection");
    worldProgram_.skipFakeSpecTextureSlot = worldProgram_.program->Uniform("uSkipFakeSpecTexture");
    worldProgram_.worldSpecularSamplerSkipsSlot = worldProgram_.program->Uniform("uWorldSpecularSamplerSkips");
    worldProgram_.tunnelEyeVisualSlot = worldProgram_.program->Uniform("uTunnelEyeVisual");
    worldProgram_.tunnelReflectionRowsSlot = worldProgram_.program->Uniform("uTunnelReflectionRows");
    worldProgram_.nativePixelSpecularSlot = worldProgram_.program->Uniform("uNativePixelSpecular");
    worldProgram_.specularLightDirectionVisualSlot = worldProgram_.program->Uniform("uSpecularLightDirectionVisual");
    worldProgram_.worldSpaceSpecularSlot = worldProgram_.program->Uniform("uWorldSpaceSpecular");
    worldProgram_.specularEyeVisualSlot = worldProgram_.program->Uniform("uSpecularEyeVisual");
    worldProgram_.specularVisualToLightSlot = worldProgram_.program->Uniform("uSpecularVisualToLight");
    worldProgram_.useTransTreeMipSlot = worldProgram_.program->Uniform("uUseTransTreeMip");
    worldProgram_.transTreeMipAlphaSlot = worldProgram_.program->Uniform("uTransTreeMipAlpha");
    worldProgram_.materialAmbientColorSlot = worldProgram_.program->Uniform("uMaterialAmbientColor");
    worldProgram_.materialEmissiveColorSlot = worldProgram_.program->Uniform("uMaterialEmissiveColor");
    worldProgram_.materialDiffuseAlphaSlot = worldProgram_.program->Uniform("uMaterialDiffuseAlpha");
    worldProgram_.turboRouletteRgbSlot = worldProgram_.program->Uniform("uTurboRouletteRgb");
    worldProgram_.trafficLightPhaseSlot = worldProgram_.program->Uniform("uTrafficLightPhase");
    worldProgram_.selfIllumCSpecLSlot = worldProgram_.program->Uniform("uSelfIllumCSpecL");
    worldProgram_.projectedSpecularSlot = worldProgram_.program->Uniform("uProjectedSpecular");
    worldProgram_.sunSpaceParaSphereSlot = worldProgram_.program->Uniform("uSunSpaceParaSphere");
    worldProgram_.soilWithoutOcclusionSlot = worldProgram_.program->Uniform("uSoilWithoutOcclusion");
    worldProgram_.alpineSignsPhaseSlot = worldProgram_.program->Uniform("uAlpineSignsPhase");
    worldProgram_.materialAnimationSlot = worldProgram_.program->Uniform("uMaterialAnimation");
    worldProgram_.vehicleRgbLightFromMapSlot = worldProgram_.program->Uniform("uVehicleRgbLightFromMap");
    worldProgram_.vehicleLightFromMapAdMappingSlot = worldProgram_.program->Uniform("uVehicleLightFromMapScaleAdTransDa");
    worldProgram_.vehicleMaterialSlot = worldProgram_.program->Uniform("uVehicleMaterial");
    worldProgram_.localLightCountSlot = worldProgram_.program->Uniform("uLocalLightCount");
    worldProgram_.localLightColorInvRadius2Slot = worldProgram_.program->Uniform("uLocalLightColorInvRadius2");
    worldProgram_.localLightPositionInvCosRangeSlot = worldProgram_.program->Uniform("uLocalLightPositionInvCosRange");
    worldProgram_.localLightDirectionCosOuterSlot = worldProgram_.program->Uniform("uLocalLightDirectionCosOuter");
    worldProgram_.localLightIsSpotSlot = worldProgram_.program->Uniform("uLocalLightIsSpot");
    worldProgram_.localLightFalloffSlot = worldProgram_.program->Uniform("uLocalLightFalloff");
    worldProgram_.hemiLightCountSlot = worldProgram_.program->Uniform("uHemiLightCount");
    worldProgram_.hemiLightColorAttenuationSlot = worldProgram_.program->Uniform("uHemiLightColorAttenuation");
    worldProgram_.hemiLightDirectionSlot = worldProgram_.program->Uniform("uHemiLightDirection");
    worldProgram_.hemiSpecTextureSlot = worldProgram_.program->Uniform("uHemiSpecTexture");
    worldProgram_.cubeInvHemiTextureSlot = worldProgram_.program->Uniform("uCubeInvHemiTexture");
    worldProgram_.hasNormalizationCubeSlot = worldProgram_.program->Uniform("uHasNormalizationCube");
    worldProgram_.hasHemiSpecSlot = worldProgram_.program->Uniform("uHasHemiSpec");
    worldProgram_.worldToHemiSlot = worldProgram_.program->Uniform("uWorldToHemi");
    worldProgram_.spriteSlot = worldProgram_.program->Uniform("uSprite");
    worldProgram_.nativeUnitVectorCompressionSlot = worldProgram_.program->Uniform("uNativeUnitVectorCompression");
    worldProgram_.spritePreparedSlot = worldProgram_.program->Uniform("uSpritePrepared");
    worldProgram_.spriteExpandSlot = worldProgram_.program->Uniform("uSpriteExpand");
    worldProgram_.spriteAxesSlot = worldProgram_.program->Uniform("uSpriteAxes");
    worldProgram_.spriteCornerColorsSlot = worldProgram_.program->Uniform("uSpriteCornerColors");
    worldProgram_.spriteAtlasGridSlot = worldProgram_.program->Uniform("uSpriteAtlasGrid");
    worldProgram_.spriteUseAtlasSlot = worldProgram_.program->Uniform("uSpriteUseAtlas");
    worldProgram_.spriteSunDirectionSlot = worldProgram_.program->Uniform("uSpriteSunDirection");
    worldProgram_.cameraRightSlot = worldProgram_.program->Uniform("uCameraRight");
    worldProgram_.cameraUpSlot = worldProgram_.program->Uniform("uCameraUp");
    worldProgram_.lightViewProjectionsSlot = worldProgram_.program->Uniform("uLightViewProjections");
    worldProgram_.shadowTexturesSlot = worldProgram_.program->Uniform("uShadowTextures");
    worldProgram_.shadowSplitWeightsSlot = worldProgram_.program->Uniform("uShadowSplitWeights");
    worldProgram_.shadowFirstSplitSlot = worldProgram_.program->Uniform("uShadowFirstSplit");
    worldProgram_.cameraForwardSlot = worldProgram_.program->Uniform("uCameraForward");
    worldProgram_.receivesShadowsSlot = worldProgram_.program->Uniform("uReceivesShadows");
    worldProgram_.clipPlaneSlot = worldProgram_.program->Uniform("uClipPlane");
    worldProgram_.clipEnabledSlot = worldProgram_.program->Uniform("uClipEnabled");
    worldProgram_.ignoreUserClipPlanesSlot = worldProgram_.program->Uniform("uIgnoreUserClipPlanes");
    worldProgram_.waterReflectionTextureSlot = worldProgram_.program->Uniform("uWaterReflectionTexture");
    worldProgram_.waterRefractionTextureSlot = worldProgram_.program->Uniform("uWaterRefractionTexture");
    worldProgram_.waterReflectionProjectionSlot = worldProgram_.program->Uniform("uWaterReflectionProjection");
    worldProgram_.waterScreenProjectionSlot = worldProgram_.program->Uniform("uWaterScreenProjection");
    worldProgram_.waterRefractionProjectionSlot = worldProgram_.program->Uniform("uWaterRefractionProjection");
    worldProgram_.waterTimeSlot = worldProgram_.program->Uniform("uWaterTime");
    worldProgram_.foamTimeSlot = worldProgram_.program->Uniform("uFoamTime");
    worldProgram_.waterParametersSlot = worldProgram_.program->Uniform("uWaterParameters");
    worldProgram_.nativeWaterEyeSlot = worldProgram_.program->Uniform("uNativeWaterEye");
    worldProgram_.waterEyeInVisualSlot = worldProgram_.program->Uniform("uWaterEyeInVisual");
    worldProgram_.waterVisualToWorldSlot = worldProgram_.program->Uniform("uWaterVisualToWorld");
    worldProgram_.waterWorldXSlot = worldProgram_.program->Uniform("uWaterWorldX");
    worldProgram_.waterWorldZSlot = worldProgram_.program->Uniform("uWaterWorldZ");
    worldProgram_.waterFogPassSlot = worldProgram_.program->Uniform("uWaterFogPass");
    // world.frag discards only under uDebugInstance, uWaterFogPass, uSprite,
    // material modes 22 and 23, or an alpha test (uAlphaCompare != 6: 6 is
    // ALWAYS, whose test passes NaN too); tests/world_occluder_rule_tests.cpp
    // pins those discards. Pipelines without them (uNoDiscard) keep early
    // depth tests: with a discard in the shader NVIDIA shades many more
    // hidden fragments.
    noDiscardFlag_ = {};
    noDiscardFlag_.program = worldProgram_.program.get();
    noDiscardFlag_.target = worldProgram_.noDiscardSlot;
    noDiscardFlag_.terms = {{worldProgram_.alphaCompareSlot, 6, true}, {worldProgram_.debugInstanceSlot, 0, true}, {worldProgram_.waterFogPassSlot, 0, true},
                            {worldProgram_.spriteSlot, 0, true}, {worldProgram_.materialModeSlot, 22, false}, {worldProgram_.materialModeSlot, 23, false}};
    gpu_->Derive(&noDiscardFlag_);
    // Without discards (uNoDiscard) world.frag writes nothing but colour.
    occluderRule_ = {};
    occluderRule_.program = worldProgram_.program.get();
    occluderRule_.terms = {{worldProgram_.noDiscardSlot, 1, true}};
    worldProgram_.deferredPrepassSlot = worldProgram_.program->Uniform("uDeferredPrepass");
    worldProgram_.deferredMaskSlot = worldProgram_.program->Uniform("uDeferredMask");
    worldProgram_.deferredOcclusionSlot = worldProgram_.program->Uniform("uDeferredOcclusion");
    worldProgram_.shadowBaseOnlySlot = worldProgram_.program->Uniform("uShadowBaseOnly");
    worldProgram_.ambientOccMidGraySlot = worldProgram_.program->Uniform("uAmbientOccMidGray");
    // Only with the specialized race program: the pre-pass selects its
    // outputs by pipeline (FOREVERVIEWER_SPECIALIZE=0 leaves it off).
    // FOREVERVIEWER_DEFERRED=0 leaves it out (measurements).
    deferred_.imageSpace = (CACHED_GETENV("FOREVERVIEWER_DEFERRED") == nullptr ||
                           std::strcmp(CACHED_GETENV("FOREVERVIEWER_DEFERRED"), "0") != 0) &&
            std::any_of(worldProgram_.program->Specializations().begin(), worldProgram_.program->Specializations().end(),
                        [&](const vk::Specialization &s) { return s.offset == worldProgram_.deferredPrepassSlot.offset; });
    deferred_.depthRule = {};
    deferred_.depthRule.program = worldProgram_.program.get();
    deferred_.depthRule.forced = worldProgram_.deferredPrepassSlot;
    deferred_.depthRule.forcedValue = 1u;
    if (deferred_.imageSpace && !worldProgram_.deferredFlipProgram) {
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
        worldProgram_.deferredFlipProgram = BuildGlslProgram(*gpu_, PostVertexShader, flipFragment, "deferred flip", error);
        if (!worldProgram_.deferredFlipProgram) return false;
        worldProgram_.deferredFlipSourceSlot = worldProgram_.deferredFlipProgram->Uniform("uSource");
        // The native image-space quad: visual X mirrored, texture V up.
        constexpr std::array<float, 30> quad{{
                1.0f, -1.0f, 0.0f, 0.0f, 0.0f,   -1.0f, -1.0f, 0.0f, 1.0f, 0.0f,   -1.0f, 1.0f, 0.0f, 1.0f, 1.0f,
                1.0f, -1.0f, 0.0f, 0.0f, 0.0f,   -1.0f,  1.0f, 0.0f, 1.0f, 1.0f,    1.0f, 1.0f, 0.0f, 0.0f, 1.0f}};
        deferred_.quadBuffer = gpu_->CreateBuffer(sizeof(quad), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                                vk::MemoryUse::Device, quad.data());
        deferred_.quadInput.Clear();
        deferred_.quadInput.Binding(0u, gpu_->Handle(deferred_.quadBuffer), 0u, 5u * sizeof(float));
        deferred_.quadInput.Attribute(0u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 0u);
        deferred_.quadInput.Attribute(1u, 0u, VK_FORMAT_R32G32_SFLOAT, 3u * sizeof(float));
        deferred_.effects = std::make_unique<NativeDeferredEffectsRenderer>(*gpu_,
                NativeDeferredOcclusionArithmetic::ShaderDefined, NativeDeferredBlurArithmetic::ShaderDefined);
    }
    if (deferred_.imageSpace && deferred_.randomTexture == 0u) {
        const auto randomNormals = NativeDeferredRandomNormals(64u, 64u);
        deferred_.randomTexture = UploadRgbaTexture(*gpu_, 64u, 64u, randomNormals.data(), false, "deferred random normals");
        vk::SamplerDesc &sampling = gpu_->Sampling(deferred_.randomTexture);
        sampling.minFilter = sampling.magFilter = VK_FILTER_NEAREST;
        sampling.addressU = sampling.addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sampling.mipmaps = false;
    }
    worldProgram_.waterFogTextureSlot = worldProgram_.program->Uniform("uWaterFogTexture");
    worldProgram_.waterFogPlaneSlot = worldProgram_.program->Uniform("uWaterFogPlane");
    worldProgram_.waterFogFractionPlaneSlot = worldProgram_.program->Uniform("uWaterFogFractionPlane");
    worldProgram_.waterFogDepthSlot = worldProgram_.program->Uniform("uWaterFogDepth");
    worldProgram_.waterFogTiledSlot = worldProgram_.program->Uniform("uWaterFogTiled");
    worldProgram_.waterFogHasAlphaSlot = worldProgram_.program->Uniform("uWaterFogHasAlpha");
    worldProgram_.waterFogDayTimeSlot = worldProgram_.program->Uniform("uWaterFogDayTime");
    worldProgram_.vdepTextureSlot = worldProgram_.program->Uniform("uVDepTexture");
    worldSamplerUnits_ = {
            {worldProgram_.textureSlot, 0u}, {worldProgram_.normalTextureSlot, 2u}, {worldProgram_.specularTextureSlot, 3u},
            {worldProgram_.selfIllumTextureSlot, 4u}, {worldProgram_.environmentTextureSlot, 5u, true}, {worldProgram_.lightingTextureSlot, 6u},
            {worldProgram_.fresnelTextureSlot, 7u}, {worldProgram_.cloudTextureSlot, 8u}, {worldProgram_.dirtTextureSlot, 9u}, {worldProgram_.blend2TextureSlot, 9u},
            {worldProgram_.translucentTextureSlot, 10u}, {worldProgram_.blendMaskTextureSlot, 10u}, {worldProgram_.stripeTextureSlot, 11u},
            {worldProgram_.occlusionTextureSlot, 12u}, {worldProgram_.preLightTextureSlot, 13u}, {worldProgram_.maskTextureSlot, 14u},
            {worldProgram_.ambientCubeTextureSlot, 15u, true}, {worldProgram_.cubeInvHemiTextureSlot, 16u, true}, {worldProgram_.hemiSpecTextureSlot, 17u},
            {worldProgram_.skyHorizonTextureSlot, 18u}, {worldProgram_.waterReflectionTextureSlot, 19u}, {worldProgram_.waterRefractionTextureSlot, 20u},
            {worldProgram_.vdepTextureSlot, 21u}, {worldProgram_.paraSphereTextureSlot, 22u, true}};
    static_assert(WorldTextureUnitCount == WorldTextureUnits::ShadowFirst);
    worldProgram_.drawDataBindings = {worldProgram_.program->BlockBinding("FvDrawData"), worldProgram_.program->BlockBinding("FvPrelight"),
                         worldProgram_.program->BlockBinding("FvPacked"), worldProgram_.program->BlockBinding("FvLights")};
    worldProgram_.vdepEyeVisualSlot = worldProgram_.program->Uniform("uVDepEyeVisual");
    worldProgram_.vdepTreeMipMaxZSlot = worldProgram_.program->Uniform("uVDepTreeMipMaxZ");
    worldProgram_.vdepViewProjectionSlot = worldProgram_.program->Uniform("uVDepViewProjection");
    return true;
}

bool Renderer::BuildHemiProgram(std::string *error) {
    hemiProgram_.program = BuildGlslProgram(*gpu_, HemiVertexShader, HemiFragmentShader, "hemi", error);
    if (!hemiProgram_.program) return false;
    hemiProgram_.normalTextureSlot = hemiProgram_.program->Uniform("uNormalTexture");
    hemiProgram_.passColorAttenuationSlot = hemiProgram_.program->Uniform("uColorAttenuation");
    hemiProgram_.passDirectionSlot = hemiProgram_.program->Uniform("uDirection");
    hemiProgram_.passWorldToHemiSlot = hemiProgram_.program->Uniform("uWorldToHemi");
    hemiProgram_.passDiffuseExponentSlot = hemiProgram_.program->Uniform("uDiffuseExponent");
    hemiProgram_.passAlphaExponentSlot = hemiProgram_.program->Uniform("uAlphaExponent");
    hemiProgram_.passInverseTargetSizeSlot = hemiProgram_.program->Uniform("uInverseTargetSize");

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
    hemi_.normalTexture = CreateRenderTexture(*gpu_, VK_FORMAT_A2B10G10R10_UNORM_PACK32, NormalSize, NormalSize,
                                             VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                             "hemisphere normals");
    gpu_->Upload(hemi_.normalTexture, 0u, 0u, 0u, 0u, NormalSize, NormalSize, normalPixels.data(),
                 normalPixels.size() * sizeof(std::uint32_t));

    // UploadScene resizes the generated bitmap for the active texture quality.
    // The live HemiSpec stage keeps the generator's wrap sampler. This is
    // visible at the bottom edge of the active atlas cell: bilinear samples
    // near V=1 blend its highlight with the empty opposite edge instead of
    // clamping the last texel.
    hemi_.specTexture = CreateRenderTexture(*gpu_, VK_FORMAT_R8G8B8A8_UNORM,
                                           static_cast<std::uint32_t>(hemi_.specTargetSize),
                                           static_cast<std::uint32_t>(hemi_.specTargetSize), VK_FILTER_LINEAR,
                                           VK_SAMPLER_ADDRESS_MODE_REPEAT, "hemisphere specular");
    hemi_.vertexInput.Clear();
    return true;
}

bool Renderer::BuildSkyProgram(std::string *error) {
    skyProgram_.program = BuildGlslProgram(*gpu_, SkyVertexShader, SkyFragmentShader, "sky", error);
    if (!skyProgram_.program) return false;
    skyProgram_.inverseViewProjectionSlot = skyProgram_.program->Uniform("uInverseViewProjection");
    skyProgram_.textureSlot = skyProgram_.program->Uniform("uSkyTexture");
    skyProgram_.waterEnvironmentSlot = skyProgram_.program->Uniform("uWaterEnvironment");
    skyProgram_.environmentTextureSlot = skyProgram_.program->Uniform("uEnvironmentTexture");
    skyProgram_.colorTextureSlot = skyProgram_.program->Uniform("uSkyColorTexture");
    skyProgram_.hasColorTextureSlot = skyProgram_.program->Uniform("uHasSkyColorTexture");
    skyProgram_.cloudsMinFallbackSlot = skyProgram_.program->Uniform("uSkyCloudsMin");
    skyProgram_.cloudsMaxFallbackSlot = skyProgram_.program->Uniform("uSkyCloudsMax");
    geometry_.skyVertexInput.Clear();
    return true;
}

namespace {

}  // namespace

bool Renderer::BuildLampReflectionProgram(std::string *error) {
    lampReflectionProgram_.program = BuildGlslProgram(*gpu_, LampReflectionVertexShader, LampReflectionFragmentShader,
                                              "lamp reflection", error);
    if (!lampReflectionProgram_.program) return false;
    lampReflectionProgram_.viewProjectionSlot = lampReflectionProgram_.program->Uniform("uViewProjection");
    lampReflectionProgram_.textureSlot = lampReflectionProgram_.program->Uniform("uTexture");
    vk::VertexInputState &input = geometry_.lampReflectionVertexInput;
    input.Clear();
    constexpr std::uint32_t stride = 10u * sizeof(float);
    input.Binding(0u, VK_NULL_HANDLE, 0u, stride);
    input.Attribute(0u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 0u);
    input.Attribute(1u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, 3u * sizeof(float));
    input.Attribute(2u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 7u * sizeof(float));
    return true;
}


bool Renderer::BuildShadowProgram(std::string *error) {
    if (!BuildShadowCasterPrograms(error)) return false;
    return BuildShadowTargets();
}

bool Renderer::BuildShadowCasterPrograms(std::string *error) {
    // Casters take their values from per-draw slots (see ShadowVertexShader);
    // sprites whose quads each hold one point expand in their own program.
    // With the game's programs, its caster programs (standard shaders 2 and
    // 1) transform the vertices our front end rebuilds.
    const auto shadowVertexSource = [&](bool expand, bool opaque = false) {
        std::string vertexSource = ShadowVertexShader;
        const std::string &game = shadowPrograms_.gameVertex[opaque ? 1 : 0];
        if (!game.empty()) {
            const auto main = vertexSource.rfind("\nvoid main()");
            vertexSource.insert(main + 1u, "#define FV_GAME_PROGRAM\n" + game + "\n");
        }
        if (expand) {
            vertexSource.insert(vertexSource.find('\n', vertexSource.find("#version")) + 1u,
                                "#define FV_SPRITE_EXPAND\n");
        }
        return vertexSource;
    };
    const std::string vertexSource = shadowVertexSource(false);
    shadowPrograms_.program = BuildGlslProgram(*gpu_, vertexSource, ShadowFragmentShader, "shadow", error);
    if (!shadowPrograms_.program) return false;
    // FOREVERVIEWER_NO_SHADOW_OPAQUE_PROGRAM draws every caster through
    // the alpha-tested program.
    if (std::getenv("FOREVERVIEWER_NO_SHADOW_OPAQUE_PROGRAM") == nullptr) {
        shadowPrograms_.opaqueProgram = BuildGlslProgram(*gpu_, shadowVertexSource(false, true),
                                                         ShadowOpaqueFragmentShader, "shadow opaque", error);
        if (!shadowPrograms_.opaqueProgram) return false;
        shadowPrograms_.opaqueSpriteProgram = BuildGlslProgram(*gpu_, shadowVertexSource(true, true), ShadowOpaqueFragmentShader,
                                                      "shadow opaque sprite", error);
        if (!shadowPrograms_.opaqueSpriteProgram) return false;
    }
    shadowPrograms_.spriteProgram = BuildGlslProgram(*gpu_, shadowVertexSource(true), ShadowFragmentShader,
                                            "shadow sprite", error);
    if (!shadowPrograms_.spriteProgram) return false;
    shadowPrograms_.lightViewProjectionSlot = shadowPrograms_.program->Uniform("uLightViewProjection");
    shadowPrograms_.textureSlot = shadowPrograms_.program->Uniform("uTexture");
    shadowPrograms_.alphaCompareSlot = shadowPrograms_.program->Uniform("uAlphaCompare");
    shadowPrograms_.alphaReferenceSlot = shadowPrograms_.program->Uniform("uAlphaReference");
    // The variants share the alpha-tested program's constant slots and
    // storage bindings, which the shadow pass sets once for whichever
    // variant draws.
    shadowPrograms_.blockBindings = {shadowPrograms_.program->BlockBinding("FvDrawData"), shadowPrograms_.program->BlockBinding("FvPacked")};
    for (const vk::Program *program :
         {shadowPrograms_.opaqueProgram.get(), shadowPrograms_.spriteProgram.get(), shadowPrograms_.opaqueSpriteProgram.get()}) {
        if (program == nullptr) continue;
        const bool fragmentShared = program == shadowPrograms_.opaqueProgram.get() ||
                program == shadowPrograms_.opaqueSpriteProgram.get() ||
                (program->Uniform("uTexture").offset == shadowPrograms_.textureSlot.offset &&
                 program->Uniform("uAlphaCompare").offset == shadowPrograms_.alphaCompareSlot.offset &&
                 program->Uniform("uAlphaReference").offset == shadowPrograms_.alphaReferenceSlot.offset);
        if (program->Uniform("uLightViewProjection").offset != shadowPrograms_.lightViewProjectionSlot.offset ||
            !fragmentShared ||
            program->BlockBinding("FvDrawData") != shadowPrograms_.blockBindings[0] ||
            program->BlockBinding("FvPacked") != shadowPrograms_.blockBindings[1]) {
            if (error != nullptr) *error = "shadow caster programs disagree on their constants or bindings";
            return false;
        }
    }
    for (const int binding : shadowPrograms_.blockBindings) {
        if (binding < 0) {
            if (error != nullptr) *error = "shadow caster program lacks a storage block";
            return false;
        }
    }
    return true;
}

// Swaps in the caster programs calling the game's (once its programs can be
// compiled: the installed resources open with the first map). The previous
// programs stay alive: frames in flight may still use them.
void Renderer::EnsureGameShadowPrograms() {
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    if (shadowPrograms_.gameTried || !nativeWorldResources_)
        return;
    shadowPrograms_.gameTried = true;
    std::string error;
    auto alpha = NativeGameCasterVertexGlsl(*nativeWorldResources_, 2u, &error);
    auto opaque = alpha ? NativeGameCasterVertexGlsl(*nativeWorldResources_, 1u, &error) : std::nullopt;
    if (!alpha || !opaque) {
        std::fprintf(stderr, "Game caster programs unavailable: %s\n", error.c_str());
        return;
    }
    for (auto *program : {&shadowPrograms_.program, &shadowPrograms_.opaqueProgram, &shadowPrograms_.spriteProgram,
                          &shadowPrograms_.opaqueSpriteProgram})
        if (*program) shadowPrograms_.retired.push_back(std::move(*program));
    shadowPrograms_.gameVertex = {*alpha, *opaque};
    if (BuildShadowCasterPrograms(&error)) {
        if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
            std::fprintf(stderr, "game caster programs in use\n%s\n", alpha->c_str());
        return;
    }
    std::fprintf(stderr, "Game caster programs failed: %s\n", error.c_str());
    if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
        std::fprintf(stderr, "%s\n", alpha->c_str());
    shadowPrograms_.gameVertex = {};
    if (!BuildShadowCasterPrograms(&error))
        std::fprintf(stderr, "Shadow caster programs failed: %s\n", error.c_str());
#endif
}

bool Renderer::BuildShadowTargets() {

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
        shadow_.depthTextures[cascade] = CreateRenderTexture(*gpu_, VK_FORMAT_D16_UNORM, shadowSize, shadowSize,
                                                            VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                                            "shadow cascade");
        shadow_.cascadeCleared[cascade] = false;
        vk::SamplerDesc &sampling = gpu_->Sampling(shadow_.depthTextures[cascade]);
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
    vehicleShadowPrograms_.casterProgram = BuildGlslProgram(*gpu_, VehicleShadowCasterVertexShader,
                                                   VehicleShadowCasterFragmentShader, "vehicle shadow caster", error);
    if (!vehicleShadowPrograms_.casterProgram) return false;
    vehicleShadowPrograms_.blurProgram = BuildGlslProgram(*gpu_, VehicleShadowBlurVertexShader,
                                                 VehicleShadowBlurFragmentShader, "vehicle shadow blur", error);
    if (!vehicleShadowPrograms_.blurProgram) return false;
    // Receivers take their values from per-draw slots.
    vehicleShadowPrograms_.receiverProgram = BuildGlslProgram(*gpu_, VehicleShadowReceiverVertexShader,
                                                     VehicleShadowReceiverFragmentShader, "vehicle shadow receiver",
                                                     error);
    if (!vehicleShadowPrograms_.receiverProgram) return false;
    vehicleShadowPrograms_.receiverSlotsBinding = vehicleShadowPrograms_.receiverProgram->BlockBinding("FvDrawData");
    if (vehicleShadowPrograms_.receiverSlotsBinding < 0) {
        if (error != nullptr) *error = "vehicle shadow receiver program lacks its slots block";
        return false;
    }
    vehicleShadowPrograms_.casterModelSlot = vehicleShadowPrograms_.casterProgram->Uniform("uModel");
    vehicleShadowPrograms_.casterViewProjectionSlot = vehicleShadowPrograms_.casterProgram->Uniform("uProjector");
    vehicleShadowPrograms_.casterFactorSlot = vehicleShadowPrograms_.casterProgram->Uniform("uFactor");
    vehicleShadowPrograms_.casterSubVisualWeightSlot = vehicleShadowPrograms_.casterProgram->Uniform("uSubVisualWeight");
    vehicleShadowPrograms_.blurTextureSlot = vehicleShadowPrograms_.blurProgram->Uniform("uTexture");
    vehicleShadowPrograms_.blurDirectionSlot = vehicleShadowPrograms_.blurProgram->Uniform("uDirection");
    vehicleShadowPrograms_.receiverViewProjectionSlot = vehicleShadowPrograms_.receiverProgram->Uniform("uViewProjection");
    vehicleShadowPrograms_.receiverInverseViewportSlot = vehicleShadowPrograms_.receiverProgram->Uniform("uInverseViewport");
    vehicleShadowPrograms_.receiverProjectorSlot = vehicleShadowPrograms_.receiverProgram->Uniform("uProjector");
    vehicleShadowPrograms_.receiverLightDirectionSlot = vehicleShadowPrograms_.receiverProgram->Uniform("uLightDirection");
    vehicleShadowPrograms_.receiverDistanceFadePlaneSlot = vehicleShadowPrograms_.receiverProgram->Uniform("uDistanceFadePlane");
    vehicleShadowPrograms_.receiverSurfaceAttenuationSlot = vehicleShadowPrograms_.receiverProgram->Uniform("uSurfaceAttenuation");
    vehicleShadowPrograms_.receiverTextureSlot = vehicleShadowPrograms_.receiverProgram->Uniform("uTexture");
    vehicleShadowPrograms_.receiverDistanceRampTextureSlot = vehicleShadowPrograms_.receiverProgram->Uniform("uDistanceRampTexture");
    vehicleShadowPrograms_.receiverBoundsMinimumSlot = vehicleShadowPrograms_.receiverProgram->Uniform("uBoundsMinimum");
    vehicleShadowPrograms_.receiverBoundsMaximumSlot = vehicleShadowPrograms_.receiverProgram->Uniform("uBoundsMaximum");
    vehicleShadowPrograms_.receiverClipVolumeSlot = vehicleShadowPrograms_.receiverProgram->Uniform("uClipVolume");
    auto &shadowless = vehicleShadowPrograms_;
    shadowless.shadowlessProgram = BuildGlslProgram(*gpu_, ShadowReceiverPassVertexShader,
                                                    ShadowReceiverPassFragmentShader, "shadow receiver pass", error);
    if (!shadowless.shadowlessProgram) return false;
    shadowless.shadowlessModelSlot = shadowless.shadowlessProgram->Uniform("uModel");
    shadowless.shadowlessViewProjectionSlot = shadowless.shadowlessProgram->Uniform("uViewProjection");
    shadowless.shadowlessInverseViewportSlot = shadowless.shadowlessProgram->Uniform("uInverseViewport");
    shadowless.shadowlessShadowProjectionSlot = shadowless.shadowlessProgram->Uniform("uShadowProjection");
    shadowless.shadowlessSunDirectionSlot = shadowless.shadowlessProgram->Uniform("uSunDirection");
    shadowless.shadowlessSubVisualWeightSlot = shadowless.shadowlessProgram->Uniform("uSubVisualWeight");
    shadowless.shadowlessShadowTextureSlot = shadowless.shadowlessProgram->Uniform("uShadowTexture");
    shadowless.shadowlessVolumeColorSlot = shadowless.shadowlessProgram->Uniform("uVolumeColor");

    constexpr std::uint32_t Size = NativeDirectionalVehicleShadowTextureSize;
    vehicleShadow_.vertexInput.Clear();
    for (vk::TextureId &texture : vehicleShadow_.textures) {
        texture = CreateRenderTexture(*gpu_, VK_FORMAT_R8G8B8A8_UNORM, Size, Size, VK_FILTER_LINEAR,
                                      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, "vehicle shadow");
    }
    vehicleShadow_.scratchTexture = CreateRenderTexture(*gpu_, VK_FORMAT_R8G8B8A8_UNORM, Size, Size,
                                                       VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                                       "vehicle shadow scratch");
    vehicleShadow_.depthTexture = CreateRenderTexture(*gpu_, VK_FORMAT_D16_UNORM, Size, Size, VK_FILTER_NEAREST,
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
    vehicleShadow_.distanceRampTexture = gpu_->CreateTexture(rampDesc, "vehicle shadow distance ramp");
    vk::SamplerDesc &rampSampling = gpu_->Sampling(vehicleShadow_.distanceRampTexture);
    rampSampling.minFilter = rampSampling.magFilter = VK_FILTER_LINEAR;
    rampSampling.mipmaps = false;
    rampSampling.addressU = rampSampling.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    gpu_->Upload(vehicleShadow_.distanceRampTexture, 0u, 0u, 0u, 0u, NativeDirectionalVehicleShadowTextureSize, 1u,
                 ramp.data(), ramp.size());
    return true;
}

bool Renderer::BuildVehicleProjectorProgram(std::string *error) {
    // Batched receivers take uModel from per-draw slots.
    vehicleProjectorProgram_.projectorDrawData = DrawDataSupported();
    const std::string vertexSource = vehicleProjectorProgram_.projectorDrawData
            ? WithDrawDataModel(VehicleProjectorVertexShader) : VehicleProjectorVertexShader;
    vehicleProjectorProgram_.program = BuildGlslProgram(*gpu_, vertexSource, VehicleProjectorFragmentShader,
                                                "vehicle projector", error);
    if (!vehicleProjectorProgram_.program) return false;
    if (vehicleProjectorProgram_.projectorDrawData) vehicleProjectorProgram_.projectorDrawData = HasDrawDataModel(*vehicleProjectorProgram_.program);
    vehicleProjectorProgram_.viewProjectionSlot = vehicleProjectorProgram_.program->Uniform("uViewProjection");
    vehicleProjectorProgram_.viewportOffsetSlot = vehicleProjectorProgram_.program->Uniform("uViewportOffset");
    vehicleProjectorProgram_.modelSlot = vehicleProjectorProgram_.program->Uniform("uModel");
    vehicleProjectorProgram_.worldToLocalSlot = vehicleProjectorProgram_.program->Uniform("uProjectorWorldToLocal");
    vehicleProjectorProgram_.centerHalfSlot = vehicleProjectorProgram_.program->Uniform("uFrustumCenterHalf");
    vehicleProjectorProgram_.depthCenterHalfSlot = vehicleProjectorProgram_.program->Uniform("uFrustumDepthCenterHalf");
    vehicleProjectorProgram_.depthScaleOffsetSlot = vehicleProjectorProgram_.program->Uniform("uProjectorDepthScaleOffset");
    vehicleProjectorProgram_.uvScaleOffsetSlot = vehicleProjectorProgram_.program->Uniform("uProjectorUvScaleOffset");
    vehicleProjectorProgram_.textureSlot = vehicleProjectorProgram_.program->Uniform("uTexture");
    vehicleProjectorProgram_.subVisualWeightSlot = vehicleProjectorProgram_.program->Uniform("uSubVisualWeight");
    return true;
}

bool Renderer::BuildVehicleFlareProgram(std::string *error) {
    vehicleFlareProgram_.program = BuildGlslProgram(*gpu_, VehicleFlareVertexShader, VehicleFlareFragmentShader, "vehicle flare", error);
    if (!vehicleFlareProgram_.program) return false;
    vehicleFlareProgram_.viewProjectionSlot = vehicleFlareProgram_.program->Uniform("uViewProjection");
    vehicleFlareProgram_.centerSizeSlot = vehicleFlareProgram_.program->Uniform("uCenterSize");
    vehicleFlareProgram_.cameraRightSlot = vehicleFlareProgram_.program->Uniform("uCameraRight");
    vehicleFlareProgram_.cameraUpSlot = vehicleFlareProgram_.program->Uniform("uCameraUp");
    vehicleFlareProgram_.inverseViewportSlot = vehicleFlareProgram_.program->Uniform("uInverseViewport");
    vehicleFlareProgram_.colorSlot = vehicleFlareProgram_.program->Uniform("uColor");
    vehicleFlareProgram_.textureSlot = vehicleFlareProgram_.program->Uniform("uTexture");
    vehicleFlareProgram_.lightOccTextureSlot = vehicleFlareProgram_.program->Uniform("uLightOccTexture");
    vehicleFlareProgram_.useLightOccSlot = vehicleFlareProgram_.program->Uniform("uUseLightOcc");
    vehicleFlareProgram_.directionalBodySlot = vehicleFlareProgram_.program->Uniform("uDirectionalBody");
    vehicleFlareProgram_.directionalBodyCenterHalfSlot = vehicleFlareProgram_.program->Uniform("uBodyCenterHalf");
    vehicleFlareProgram_.directionalBodyDepthSlot = vehicleFlareProgram_.program->Uniform("uBodyDepth");
    constexpr std::array<float, 24> vertices{{
            -1.0f, -1.0f, 0.0f, 1.0f,
             1.0f, -1.0f, 1.0f, 1.0f,
             1.0f,  1.0f, 1.0f, 0.0f,
            -1.0f, -1.0f, 0.0f, 1.0f,
             1.0f,  1.0f, 1.0f, 0.0f,
            -1.0f,  1.0f, 0.0f, 0.0f,
    }};
    vehicleFlare_.vertexBuffer = gpu_->CreateBuffer(sizeof(vertices), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                                  vk::MemoryUse::Device, vertices.data());
    vehicleFlare_.vertexInput.Clear();
    vehicleFlare_.vertexInput.Binding(0u, gpu_->Handle(vehicleFlare_.vertexBuffer), 0u, 4u * sizeof(float));
    vehicleFlare_.vertexInput.Attribute(0u, 0u, VK_FORMAT_R32G32_SFLOAT, 0u);
    vehicleFlare_.vertexInput.Attribute(1u, 0u, VK_FORMAT_R32G32_SFLOAT, 2u * sizeof(float));

    vehicleFlareProgram_.occlusionProgram = BuildGlslProgram(*gpu_, VehicleFlareOcclusionVertexShader,
                                                     VehicleFlareOcclusionFragmentShader, "vehicle flare occlusion",
                                                     error);
    if (!vehicleFlareProgram_.occlusionProgram) return false;
    vehicleFlareProgram_.occlusionViewProjectionSlot = vehicleFlareProgram_.occlusionProgram->Uniform("uViewProjection");
    vehicleFlareProgram_.occlusionPositionSlot = vehicleFlareProgram_.occlusionProgram->Uniform("uPosition");
    vehicleFlareProgram_.occlusionInverseViewportSlot = vehicleFlareProgram_.occlusionProgram->Uniform("uInverseViewport");
    vehicleFlare_.occlusionVertexInput.Clear();
    return true;
}

bool Renderer::BuildPostProgram(std::string *error) {
    postProgram_.program = BuildGlslProgram(*gpu_, PostVertexShader, PostFragmentShader, "post", error);
    if (!postProgram_.program) return false;
    postProgram_.sceneTextureSlot = postProgram_.program->Uniform("uSceneTexture");
    postProgram_.depthTextureSlot = postProgram_.program->Uniform("uDepthBlurTexture");
    postProgram_.texelSizeSlot = postProgram_.program->Uniform("uTexelSize");
    postProgram_.nearFarSlot = postProgram_.program->Uniform("uNearFar");
    postProgram_.focusScaleSlot = postProgram_.program->Uniform("uFocusScale");
    postProgram_.maximumCocSlot = postProgram_.program->Uniform("uMaximumCoc");
    postProgram_.effectsEnabledSlot = postProgram_.program->Uniform("uPostEffectsEnabled");

    postProgram_.depthBlurProgram = BuildGlslProgram(*gpu_, PostVertexShader, DepthBlurFragmentShader, "depth blur", error);
    if (!postProgram_.depthBlurProgram) return false;
    postProgram_.depthBlurDepthTextureSlot = postProgram_.depthBlurProgram->Uniform("uDepthTexture");
    postProgram_.depthBlurNearFarSlot = postProgram_.depthBlurProgram->Uniform("uNearFar");
    postProgram_.depthBlurFocusScaleSlot = postProgram_.depthBlurProgram->Uniform("uFocusScale");

    postProgram_.bloomProgram = BuildGlslProgram(*gpu_, PostVertexShader, BloomFragmentShader, "bloom", error);
    if (!postProgram_.bloomProgram) return false;
    postProgram_.bloomSourceTextureSlot = postProgram_.bloomProgram->Uniform("uSourceTexture");
    postProgram_.bloomTexelSizeSlot = postProgram_.bloomProgram->Uniform("uTexelSize");
    postProgram_.bloomExtractSlot = postProgram_.bloomProgram->Uniform("uExtract");
    postProgram_.bloomHorizontalSlot = postProgram_.bloomProgram->Uniform("uHorizontal");

    postProgram_.colorsProgram = BuildGlslProgram(*gpu_, PostVertexShader, ColorsFragmentShader, "colors", error);
    if (!postProgram_.colorsProgram) return false;
    postProgram_.colorsSceneTextureSlot = postProgram_.colorsProgram->Uniform("uSceneTexture");
    postProgram_.colorsBloomTextureSlot = postProgram_.colorsProgram->Uniform("uBloomTexture");
    postProgram_.colorsDepthTextureSlot = postProgram_.colorsProgram->Uniform("uDepthTexture");
    postProgram_.colorsNearFarSlot = postProgram_.colorsProgram->Uniform("uNearFar");
    postProgram_.colorsDepthRangeSlot = postProgram_.colorsProgram->Uniform("uDepthRange");
    postProgram_.colorsContrastSlot = postProgram_.colorsProgram->Uniform("uContrastPower");
    postProgram_.colorsContrastFarSlot = postProgram_.colorsProgram->Uniform("uContrastPowerZFar");
    postProgram_.colorsLinearRowsSlot = postProgram_.colorsProgram->Uniform("uLinearRows[0]");
    postProgram_.colorsLinearFarRowsSlot = postProgram_.colorsProgram->Uniform("uLinearRowsZFar[0]");
    // Frame targets are made by EnsureFrameTargets and EnsureVDepTarget.
    vk::ProgramSources resolve;
    resolve.name = "water resolve";
    resolve.compute = NativeWaterResolveShader();
    water_.resolve = std::make_unique<NativeWaterResolveProgram>();
    water_.resolve->program = vk::Program::Build(gpu_->GetDevice(), resolve, error);
    if (!water_.resolve->program) return false;
    water_.resolve->samples = water_.resolve->program->Uniform("uSamples");
    water_.resolve->source = water_.resolve->program->Sampler("uSource");
    water_.resolve->destination = water_.resolve->program->StorageImage("uDestination");
    water_.supportedSamples = NativeWaterSupportedSamples(gpu_->GetDevice());
    return true;
}

}  // namespace foreverviewer
