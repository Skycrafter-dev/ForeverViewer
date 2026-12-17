#include "app/viewer/scene/material_upload.h"

#include "app/viewer/draw/material_samplers.h"
#include "app/viewer/draw/texture_upload.h"
#include "app/viewer/frame/instance_table.h"
#include "app/viewer/installed_user_content.h"
#include "app/viewer/material_mood.h"
#include "app/viewer/native_bay_interior.h"
#include "app/viewer/native_render_device.h"
#include "app/viewer/native_shader_pass_samplers.h"
#include "app/viewer/native_shader_uv.h"
#include "app/viewer/native_specular_lut_texture.h"
#include "app/viewer/native_surface_sampler.h"
#include "app/viewer/native_untextured_vertex_material.h"
#include "app/viewer/native_visual_projection.h"
#include "app/viewer/native_world_sprite.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/scene/installed_assets.h"
#include "app/viewer/scene/scene_upload.h"
#include "app/viewer/standalone_lightmap_baker.h"
#include "app/viewer/vdep_fence.h"
#include "app/viewer/world_light_binding.h"
#include "engine/resources/plug_file_img.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/config/system_config_display_gbx_reader.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/materials/skin_material_remap_catalog.h"
#include "format/pack/block_info_catalog/decoration_mood_lighting.h"
#include "format/pack/installed/installed_pack_session.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/static_scene_archive_loader.h"

#ifdef FOREVERVIEWER_AUTHORED_SHADERS
#include "app/viewer/authored_prelight.h"
#include "app/viewer/authored_tselfi.h"
#include "app/viewer/authored_world_pass.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/rendering/plug_shader_fixed_pixel.h"
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
#include "app/viewer/authored_shader_compiler.h"
#include "app/viewer/authored_shader_gpu.h"
#include "app/viewer/authored_fixed_pass.h"
#include "engine/rendering/plug_bitmap.h"
#endif
#include "engine/rendering/plug_shader_fixed_vertex.h"
#include "engine/resources/system_fid_parameter_types.h"
#endif

#include <algorithm>
#include <functional>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

namespace {
// A sampler the projected-cloud generator (mode 12) feeds.
template <typename Bitmap>
bool NativeCloudUvSampler(const Bitmap &bitmap, const char *name) {
    return bitmap.samplerName == name && bitmap.generatedUv &&
            NativeShaderUvGenerateMode(*bitmap.generatedUv) == 12u;
}
}  // namespace

// The materials: their retained native passes, programs and textures.
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
void Renderer::LoadAuthoredCommon(MaterialUpload &materials) {
    if (materials.authoredCommonLoaded) return;
    materials.authoredCommonLoaded = true;
    constexpr std::array<const char *, 2> paths{
            "Media\\Text\\VHlsl\\Common.VHlsl.Txt", "Media\\Text\\PHlsl\\Common.PHlsl.Txt"};
    for (std::size_t stage = 0; stage < paths.size(); ++stage) {
        std::vector<unsigned char> bytes;
        if (ExtractInstalledPackFile(materials.upload.files, "Resource", paths[stage], &bytes))
            materials.authoredCommon[stage].assign(bytes.begin(), bytes.end());
    }
}
#endif

#ifdef FOREVERVIEWER_AUTHORED_SHADERS
NativeWorldResources::Material Renderer::RetainedMaterial(MaterialUpload &materials, const sandbox::PhysicsSandboxRenderMaterial &material, bool explain,
                                                          bool fixedFunction, bool prelit, bool lightOcc,
                                                          std::uint32_t projector) {
    std::string diagnostic;
    const auto unavailable = [&](const char *reason) -> NativeWorldResources::Material {
        if (explain) std::fprintf(stderr, "Particle material unavailable (%s): %s [%s]\n",
                reason, material.sourcePath.c_str(), diagnostic.c_str());
        return {};
    };
    if (!materials.triedNativeWorldResources) {
        materials.triedNativeWorldResources = true;
        NativeWorldResources::Options options;
        // This backend exposes SM3, UBYTE4, stream offsets, projected
        // sampling, G16R16, signed volume textures and floating shadows.
        // Only base PreLight/TSelfI families use compiled draws below;
        // water graphs also supply bitmap identity. This is not a
        // substitute for the remaining viewport/device producer.
        auto &caps = options.capabilities;
        caps.deviceType = 1u;
        caps.vertexShaderVersion = 0xfffe0300u;
        caps.pixelShaderVersion = 0xffff0300u;
        caps.declarationTypes = 1u;
        caps.deviceCaps2 = 1u;
        caps.textureCaps = 0x400u;
        const auto device = NativeConfiguredRenderDevice(materials.upload.systemDisplay.shaderQuality);
        caps.supportedDevice = (static_cast<u32>(device.device) << 16u) |
                (device.subDevice << 8u) | static_cast<u32>(device.quality);
        caps.shaderQuality = 5u;
        caps.shadowQuality = 2u;
        caps.formats[0].push_back({34u, 3u});
        caps.formats[2].push_back({63u, 3u});
        caps.formats[5].push_back({114u, 0u});
        options.supportedDevice = device;
        options.parameters.supportedDevice = device.device;
        options.parameters.shadowQuality = options.shadowQuality = 1u;
        options.parameters.shadowDichotomyCount = 3u;
        options.parameters.prelightMode = scene_->collectionPrelightMode == 2u ? 1u : 0u;
        // The vehicles' materials and shaders are Game's.
        nativeWorldResources_ = NativeWorldResources::OpenInstalled(materials.upload.files,
                {materials.upload.environment, (*materials.upload.moodEnvironment), "Game"}, std::move(options), &diagnostic);
        if (!nativeWorldResources_)
            std::fprintf(stderr, "Retained world resources unavailable: %s\n", diagnostic.c_str());
    }
    // A fixed-function material (no programmable pass) only on request.
    if (!nativeWorldResources_ || material.sourcePath.empty() || (material.shaderPasses.empty() && !fixedFunction))
        return unavailable("missing source or passes");
    CSystemFidParameters parameters;
    parameters.AddParam(CSystemFidParameters::SParam_Id(CMwId::CreateFromLocalName("IsNight"),
            materials.upload.moodName == "Sunset" || materials.upload.moodName == "Night", AnyAssetAudience(), 0));
    if (prelit)
        parameters.AddParam(CSystemFidParameters::SParam_Id(CMwId::CreateFromLocalName("PreLightV"), 1u,
                AnyAssetAudience(), 0));
    // The clouds' build (007d32d8) reloads their shader with LightOcc = 1.
    if (lightOcc)
        parameters.AddParam(CSystemFidParameters::SParam_Id(CMwId::CreateFromLocalName("LightOcc"), 1u,
                AnyAssetAudience(), 0));
    // A projector's receivers (the car's headlight) reload it with Projector.
    if (projector != 0u)
        parameters.AddParam(CSystemFidParameters::SParam_Id(CMwId::CreateFromLocalName("Projector"), projector,
                AnyAssetAudience(), 0));
    // The race loads its vehicles' materials (005e6210) with LightFromMap
    // skipped unless the map has a light map and the LightFromMap setting
    // covers the local vehicle, and DirtMarks skipped unless the vehicle
    // passes its dirt check (measured: kept on Stadium, skipped on Island and
    // Desert, which have no light map). Both are skipped together here: a
    // program without LightFromMap alone shifts the layers' sampler names
    // (OnNodLoaded) past DirtMarks.
    const bool vehicleSamplers = std::any_of(material.bitmaps.begin(), material.bitmaps.end(),
            [](const auto &bitmap) { return bitmap.samplerName == "LightFromMap" || bitmap.samplerName == "DirtMarks"; });
    if (vehicleSamplers &&
        !(materials.upload.systemDisplay.LightFromMapAppliesToLocalVehicle() && SceneHasLightMap(materials.upload))) {
        for (const char *name : {"LightFromMap", "DirtMarks"}) {
            SPlugGpuParamSkipSampler skip(CMwId::CreateFromLocalName(name),
                    SPlugGpuParamSkipSampler::EKind::Material, AnyAssetAudience());
            skip.skip = true;
            parameters.AddParam(skip);
        }
    }
    CSystemFidParameters::Scope parameterScope(parameters, 0);
    auto retained = nativeWorldResources_->LoadMaterial(material.sourcePath, &diagnostic);
    if (!retained) return unavailable("load");
    // A material whose device materials load no shader of their own (the
    // cars' skins over their models): the shader the scene resolved for it.
    if (!retained.Shader() && !material.shaderPath.empty()) {
        auto shaderMaterial = nativeWorldResources_->LoadShaderMaterial(material.shaderPath, &diagnostic);
        if (shaderMaterial && shaderMaterial.Shader()) retained = std::move(shaderMaterial);
    }
    // A material of no shader (fixed-function, lit by the scene's ambient and
    // directional light alone): the default generic shader the engine's
    // fixed-function pipeline draws it with.
    const bool defaultShader = !retained.Shader() && fixedFunction && material.shaderPath.empty() &&
            material.shaderPasses.empty();
    if (defaultShader) {
        CMwNodRef<CPlugShaderGeneric> defaults(new CPlugShaderGeneric);
        retained = nativeWorldResources_->WrapShader(*defaults);
    }
    auto owner = retained.Enter();
    auto *shader = retained.Shader();
    if (!shader || shader->GetPassToRenderCount() != material.shaderPasses.size()) {
        if (shader) diagnostic = "engine " + std::to_string(shader->GetPassToRenderCount()) + " scene " +
                std::to_string(material.shaderPasses.size()) + " shader " + material.shaderPath;
        return unavailable("pass count");
    }
    const auto matches = [&](CSystemFid *fid, const std::string &logical) {
        return nativeWorldResources_->IsSource(fid, logical);
    };
    // A skin or a lower-quality material selection must not be replaced
    // by a similarly named unparameterized shader from the pack.
    // (A fixed-function material the scene names no shader for: the one
    // the engine loaded for it.)
    const bool unnamedFixed = fixedFunction && material.shaderPath.empty() && material.shaderPasses.empty();
    if (!defaultShader && !unnamedFixed && !matches(shader->fid, material.shaderPath))
        return unavailable("shader selection");
    for (std::size_t i = 0; i < material.shaderPasses.size(); ++i) {
        const auto *pass = shader->GetPassToRender(i);
        // (A pass whose vertex program the scene left unnamed is not checked
        // on it.)
        // (A pixel stage the scene left unnamed: fixed-function, no program.)
        const bool pixelMatches = material.shaderPasses[i].pixelProgram.sourcePath.empty()
                ? pass->SourceFid(1u) == nullptr
                : matches(pass->SourceFid(1u), material.shaderPasses[i].pixelProgram.sourcePath);
        if ((!material.shaderPasses[i].vertexProgram.sourcePath.empty() &&
             !matches(pass->SourceFid(0u), material.shaderPasses[i].vertexProgram.sourcePath)) || !pixelMatches) {
            diagnostic = "pass " + std::to_string(i) + " scene " + material.shaderPasses[i].vertexProgram.sourcePath +
                    " / " + material.shaderPasses[i].pixelProgram.sourcePath + " engine vertex " +
                    (matches(pass->SourceFid(0u), material.shaderPasses[i].vertexProgram.sourcePath) ? "same" : "differs") +
                    " pixel " + (matches(pass->SourceFid(1u), material.shaderPasses[i].pixelProgram.sourcePath) ? "same" : "differs");
            return unavailable("program selection");
        }
    }
    // A pass with a pixel program over the fixed-function vertex stage (the
    // cars' rear lights): the vertex program the engine generates for it
    // (FixedGenVHlsl), the pass's own from then on.
    if (auto *generic = dynamic_cast<CPlugShaderGeneric *>(shader)) {
        for (std::size_t i = 0; i < material.shaderPasses.size(); ++i) {
            auto *pass = const_cast<CPlugShaderPass *>(shader->GetPassToRender(i));
            if (pass == nullptr || pass->FileGpu(0u) != nullptr || pass->FileGpu(1u) == nullptr) continue;
            const auto input = PlugShaderFixedVertexInput::FromShader(*generic, true);
            if (!input) return unavailable("fixed vertex input");
            auto generated = nativeWorldResources_->CreateGeneratedGpu(false, PlugShaderFixedVHlsl(*input));
            if (!generated) return unavailable("fixed vertex program");
            CMwNodRef<CPlugFileGPU> held(generated.release());
            if (!pass->SetFileGpu(0u, held.Get(), &diagnostic)) return unavailable("fixed vertex program compile");
        }
    }
    // (A selected function the engine loaded too is the same selection.)
    const auto functionLoaded = [&](const std::string &path) {
        std::function<bool(const CFuncShader *)> visit = [&](const CFuncShader *function) {
            if (function == nullptr) return false;
            if (function->fid != nullptr && (nativeWorldResources_->IsSelectedSource(function->fid, path) ||
                                             nativeWorldResources_->IsSource(function->fid, path)))
                return true;
            if (const auto *group = dynamic_cast<const CFuncShaders *>(function))
                for (u32 i = 0; i < group->Count(); ++i)
                    if (visit(group->At(i))) return true;
            return false;
        };
        return visit(shader->GetFuncShader());
    };
    for (const auto &function : material.shaderUvFunctions)
        if (function.layerName != "Clouds" && !function.selectedPath.empty() &&
                function.selectedPath != function.sourcePath && !functionLoaded(function.selectedPath)) {
            diagnostic = "layer " + function.layerName + " source " + function.sourcePath + " selected " +
                    function.selectedPath;
            return unavailable("UV selection");
        }
    return retained;
}
#endif

#ifdef FOREVERVIEWER_AUTHORED_SHADERS
void Renderer::PrepareFixedFunctionPass(MaterialUpload &materials, std::size_t materialIndex) {
    const auto &material = scene_->materials[materialIndex];
    // (No programmable pass, or one whose pixel stage is fixed-function.)
    if (!material.shaderPasses.empty() &&
            !(material.shaderPasses.size() == 1u && material.shaderPasses.front().pixelProgram.sourcePath.empty()))
        return;
    if (!materials.prelitMaterials)
        materials.prelitMaterials = NativeWorldPrelitMaterials(*scene_, materials.upload.systemDisplay.shaderQuality,
                materials.upload.decorationMood.remappedTime);
    const bool prelit = materialIndex < materials.prelitMaterials->size() && (*materials.prelitMaterials)[materialIndex];
    auto retained = RetainedMaterial(materials, material, true, true, prelit);
    if (!retained || !nativeWorldResources_) return;
    // The start traffic lights: the race selects the lit state of their glow
    // layer (its third operation) through the layer's texture-coordinate
    // transform, which the generated program then applies.
    const bool speedLights = material.shaderPath == "Speed\\Media\\Shader\\SpeedAnimatedTrafficLight.Shader.Gbx";
    const bool islandLights = material.shaderPath == "Island\\Media\\Shader\\IslandTrafficLightPC1.Shader.Gbx";
    const bool startSign = material.sourcePath == "Stadium\\Media\\Material\\StadiumStartSignGlow.Material.Gbx";
    if (speedLights || islandLights || startSign) {
        for (const auto &bitmap : material.bitmaps) {
            if (bitmap.archivedTextureOperation != (startSign ? 1u : 3u) || !bitmap.shaderTextureApplyIndex) continue;
            auto owner = retained.Enter();
            if (auto *layer = retained.Shader() ? retained.Shader()->GetBitmapAdrToRenderFromId(*bitmap.shaderTextureApplyIndex)
                                                : nullptr) {
                layer->EnableTexCoordTransfo(true, true);
                materials_.trafficLightGlows[materialIndex] = MaterialTables::TrafficLightGlow{
                        *bitmap.shaderTextureApplyIndex, speedLights, startSign};
            }
        }
    }
    std::string diagnostic;
    std::shared_ptr<AuthoredFixedPass> pass = AuthoredFixedPass::Create(*gpu_, *nativeWorldResources_, retained, &materials.fixedPrograms, &diagnostic);
    if (!pass) {
        std::fprintf(stderr, "Fixed-function fallback (%s): %s\n", material.sourcePath.c_str(), diagnostic.c_str());
        return;
    }
    float maximumAnisotropy = 1.0f;
    const bool anisotropySupported = gpu_->GetDevice().Capabilities().samplerAnisotropy;
    if (anisotropySupported) maximumAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
    std::vector<MaterialTables::FixedLayer> layers;
    for (const auto &sampler : pass->Samplers()) {
        if (sampler.layer >= layers.size()) layers.resize(sampler.layer + 1u);
        const sandbox::PhysicsSandboxMaterialBitmap *bitmap = nullptr;
        for (const auto &candidate : material.bitmaps)
            if (candidate.shaderTextureApplyIndex == sampler.layer) bitmap = &candidate;
        if (bitmap == nullptr || !bitmap->archivedFlags54) {
            std::fprintf(stderr, "Fixed-function fallback (%s): layer %u has no bitmap\n",
                    material.sourcePath.c_str(), sampler.layer);
            return;
        }
        auto remapped = *bitmap;
        if (!ApplyMoodBitmapRemap(materials, remapped, nullptr)) return;
        bitmap = &remapped;
        const bool cube = pass->Stages().stages[sampler.stage].textureDimension == 4u;
        if (pass->Stages().stages[sampler.stage].textureDimension == 3u) {
            std::fprintf(stderr, "Fixed-function fallback (%s): volume layer\n", material.sourcePath.c_str());
            return;
        }
        if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
            std::fprintf(stderr, "fixed-layer material=%s stage=%u layer=%u bitmap=%s image=%s sampler=%s\n",
                    material.sourcePath.c_str(), sampler.stage, sampler.layer, bitmap->sourcePath.c_str(),
                    bitmap->imageSourcePath.c_str(), bitmap->samplerName.c_str());
        auto &layer = layers[sampler.layer];
        const int texture = cube ? UploadCubeBitmap(materials, *bitmap)
                                 : UploadMaterialBitmap(materials, *bitmap, true,
                                       (bitmap->archivedFlags50 & 1u) != 0u ? options_.textureMipSkipCount : 0u);
        if (texture < 0) {
            std::fprintf(stderr, "Fixed-function fallback (%s): layer %u texture\n", material.sourcePath.c_str(), sampler.layer);
            return;
        }
        layer.texture = textures_[static_cast<std::size_t>(texture)].name;
        // DDS_InvertY: the game's DDS rows are reversed from the file's.
        layer.flippedRows = !cube && NativeBitmapIsDds(*bitmap) && !textures_[static_cast<std::size_t>(texture)].nativeDxtRows;
        const auto state = NativeWorldSampler(bitmap->archivedSamplerFlags, bitmap->archivedFlags4c,
                bitmap->archivedFlags50, *bitmap->archivedFlags54, bitmap->archivedMipMapLodBias,
                bitmap->archivedBitmapMipMapLodBias, bitmap->archivedSamplerBorderColor,
                NativeWorldMaximumFiltering(materials.upload.systemDisplay.anisotropicFilterQuality));
        layer.sampler = SharedWorldSampler(state, anisotropySupported,
                static_cast<float>(options_.anisotropicSampleCount), maximumAnisotropy);
    }
    materials_.authoredFixed[materialIndex] = std::move(pass);
    materials_.authoredFixedLayers[materialIndex] = std::move(layers);
}

namespace {

// Whether an image is Techno's DefaultEnvCubic, the placeholder the viewport
// replaces with the mood's environment cube.
bool IsDefaultEnvironmentCubeImage(const std::string &imagePath) {
    const std::size_t slash = imagePath.find_last_of("\\/");
    std::string name = slash == std::string::npos ? imagePath : imagePath.substr(slash + 1u);
    for (char &character : name) character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    return name == "defaultenvcubic.dds";
}

}  // namespace

// The headlight receivers' programs of a material's world pass (Projector =
// 1), at night: copies of the base and of its receiver variants (the shadow
// stays).
void Renderer::PrepareAuthoredWorldProjector(std::size_t materialIndex, const AuthoredWorldPass &base) {
    const auto &material = scene_->materials[materialIndex];
    if (mood_.vehicleRearRunningLightEnabled && material.shaderPasses.size() == 1u) {
        bool canProject = false;
        {
            auto scope = nativeWorldResources_->Enter();
            canProject = base.Shader().ParamId_CanProject();
        }
        auto &projectors = materials_.authoredWorldProjector[materialIndex];
        const std::array<const AuthoredWorldPass *, 3> sources{&base, materials_.authoredWorldShadow[materialIndex].get(),
                                                              materials_.authoredWorldOwnShadowPass[materialIndex].get()};
        for (std::size_t variant = 0u; canProject && variant < sources.size(); ++variant) {
            if (sources[variant] == nullptr) continue;
            std::string projectorDiagnostic;
            if (auto copy = nativeWorldResources_->ReloadWithParameter(sources[variant]->Shader(), "Projector", 1u))
                projectors[variant] = AuthoredWorldPass::Create(*gpu_, std::move(copy), 0u, &projectorDiagnostic);
            if (!projectors[variant] && CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
                std::fprintf(stderr, "world-projector material=%s variant=%zu unavailable: %s\n", material.sourcePath.c_str(),
                             variant, projectorDiagnostic.c_str());
        }
    }
}

void Renderer::PrepareAuthoredWorldPass(MaterialUpload &materials, std::size_t materialIndex) {
    const auto &material = scene_->materials[materialIndex];
    if (material.shaderPasses.empty() || materials_.authoredWorld[materialIndex]) {
        if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
            std::fprintf(stderr, "world-pass-skipped material=%s passes=%zu retained=%d\n", material.sourcePath.c_str(),
                    material.shaderPasses.size(), materials_.authoredWorld[materialIndex] != nullptr);
        // (A prelight material's pass, made with its PreLight programs: its
        // projector programs still.)
        if (materials_.authoredWorld[materialIndex])
            PrepareAuthoredWorldProjector(materialIndex, *materials_.authoredWorld[materialIndex]);
        return;
    }
    // FOREVERVIEWER_AUTHORED_WORLD_SKIP=A;B (diagnostic): shaders whose path
    // contains one of these keep the hand-written modes.
    if (const char *skip = CACHED_GETENV("FOREVERVIEWER_AUTHORED_WORLD_SKIP")) {
        std::string list = skip;
        for (std::size_t start = 0; start <= list.size();) {
            const auto end = std::min(list.find(';', start), list.size());
            const auto item = list.substr(start, end - start);
            if (!item.empty() && material.shaderPath.find(item) != std::string::npos) return;
            start = end + 1;
        }
    }
    if (!materials.prelitMaterials)
        materials.prelitMaterials = NativeWorldPrelitMaterials(*scene_, materials.upload.systemDisplay.shaderQuality,
                materials.upload.decorationMood.remappedTime);
    const bool prelit = materialIndex < materials.prelitMaterials->size() && (*materials.prelitMaterials)[materialIndex];
    std::string diagnostic;
    const bool lightOcc = materialIndex < materials.cloudMaterials.size() && materials.cloudMaterials[materialIndex] &&
            cloudLightOcc_.targetSize > 0;
    auto pass = RetainedBasePass(materials, material, &diagnostic, prelit, lightOcc);
    if (!pass) {
        if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
            std::fprintf(stderr, "world-pass-unavailable material=%s: %s\n", material.sourcePath.c_str(), diagnostic.c_str());
        return;
    }
    // Only a shader that takes PreLightV reads the generated prelight.
    if (prelit) {
        auto scope = nativeWorldResources_->Enter();
        const auto *generic = dynamic_cast<const CPlugShaderGeneric *>(&pass->Shader());
        materials_.authoredWorldPrelit[materialIndex] = generic != nullptr && generic->ParamId_CanPreLightV();
    }
    float maximumAnisotropy = 1.0f;
    const bool anisotropySupported = gpu_->GetDevice().Capabilities().samplerAnisotropy;
    if (anisotropySupported) maximumAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
    // A shader of several passes: the passes after the first, drawn after
    // it in order (each with its own render state).
    std::vector<std::shared_ptr<AuthoredWorldPass>> extraPasses;
    std::vector<AuthoredWorldPass::Contract::Sampler> passSamplers = pass->Inputs().samplers;
    if (material.shaderPasses.size() > 1u) {
        auto retainedMaterial = RetainedMaterial(materials, material,
                CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr, false, prelit, lightOcc);
        for (std::size_t passIndex = 1u; retainedMaterial && passIndex < material.shaderPasses.size(); ++passIndex) {
            std::string passDiagnostic;
            auto extra = AuthoredWorldPass::Create(*gpu_, retainedMaterial, static_cast<std::uint32_t>(passIndex),
                                                   &passDiagnostic);
            if (!extra) {
                std::fprintf(stderr, "World pass %zu of %s unavailable: %s\n", passIndex, material.sourcePath.c_str(),
                             passDiagnostic.c_str());
                return;
            }
            passSamplers.insert(passSamplers.end(), extra->Inputs().samplers.begin(), extra->Inputs().samplers.end());
            extraPasses.push_back(std::move(extra));
        }
        if (extraPasses.size() + 1u != material.shaderPasses.size()) return;
    }
    std::vector<MaterialTables::FixedLayer> layers(pass->Shader().GetBitmapAdrToRenderCount());
    for (const auto &sampler : passSamplers) {
        // The scene's projected clouds and other produced images bind at
        // draw time (a cloud sprite's own Clouds image is a layer).
        const bool projectedClouds = sampler.reflected.name == "Clouds" &&
                (materialIndex >= materials.nativeCloudUvMaterials.size() || materials.nativeCloudUvMaterials[materialIndex]);
        if (projectedClouds || sampler.bitmapIndex >= layers.size()) continue;
        const sandbox::PhysicsSandboxMaterialBitmap *bitmap = nullptr;
        for (const auto &candidate : material.bitmaps)
            if (candidate.shaderTextureApplyIndex == sampler.bitmapIndex) bitmap = &candidate;
        if (bitmap == nullptr) continue;
        auto remapped = *bitmap;
        if (!ApplyMoodBitmapRemap(materials, remapped, nullptr)) continue;
        bitmap = &remapped;
        if (!bitmap->archivedFlags54 || bitmap->renderClassId != 0u) continue;
        auto &layer = layers[sampler.bitmapIndex];
        if (sampler.reflected.name == "GradientV" && mood_.skyHasColorTexture) {
            // The mood replaces the sky's GradientV image with its SkyColor
            // image (already in the game's rows); the layer's sampler stays.
            layer.texture = sceneTextures_.skyColorTexture;
        } else if (bitmap->fileGenKind && (*bitmap->fileGenKind == 0x0eu || *bitmap->fileGenKind == 0x11u ||
                                            *bitmap->fileGenKind == 0x13u || *bitmap->fileGenKind == 0x17u ||
                                            sampler.reflected.name == "CubeSxSySz")) {
            // Images the engine generates (no DDS import, no row reversal):
            // the specular lookup and cubes, the inverse hemisphere, the
            // rotation volume and the normalization cube.
            const u32 kind = *bitmap->fileGenKind;
            const int texture = kind == 0x0eu ? UploadGeneratedSpecularLut(materials, *bitmap)
                    : kind == 0x11u ? UploadGeneratedSpecularCube(materials, *bitmap)
                    : kind == 0x13u ? UploadGeneratedCubeInvHemi(materials, *bitmap)
                    : kind == 0x17u ? UploadGeneratedVolumeRotate(materials, *bitmap)
                    : UploadGeneratedNormalizationCube(materials, *bitmap);
            if (texture < 0) continue;
            layer.texture = textures_[static_cast<std::size_t>(texture)].name;
        } else if (sampler.reflected.dimension == 3u && bitmap->generatedUv && *bitmap->generatedUv == 0x000f8009u &&
                   sceneTextures_.environmentTexture != 0u && IsDefaultEnvironmentCubeImage(bitmap->imageSourcePath)) {
            // The default environment sampler's packed reflection UV on the
            // DefaultEnvCubic placeholder: the viewport binds the mood's
            // environment cube (its soft copy for the ReflectSoft samplers).
            // An authored cube (a vehicle's underground environment's
            // tunnel cube) keeps its image.
            layer.texture = sampler.reflected.name.find("ReflectSoft") != std::string::npos &&
                    sceneTextures_.softEnvironmentTexture != 0u
                    ? sceneTextures_.softEnvironmentTexture : sceneTextures_.environmentTexture;
        } else if (sampler.reflected.dimension == 3u) {
            // A cube layer keeps its upload: the faces' orientation is the
            // cube convention both APIs share.
            const int texture = UploadCubeBitmap(materials, *bitmap);
            if (texture < 0) continue;
            layer.texture = textures_[static_cast<std::size_t>(texture)].name;
        } else {
            const int texture = NativeRowsTexture(materials, *bitmap);
            if (texture < 0) continue;
            layer.texture = textures_[static_cast<std::size_t>(texture)].name;
        }
        const auto state = NativeWorldSampler(bitmap->archivedSamplerFlags, bitmap->archivedFlags4c,
                bitmap->archivedFlags50, *bitmap->archivedFlags54, bitmap->archivedMipMapLodBias,
                bitmap->archivedBitmapMipMapLodBias, bitmap->archivedSamplerBorderColor,
                NativeWorldMaximumFiltering(materials.upload.systemDisplay.anisotropicFilterQuality));
        layer.sampler = SharedWorldSampler(state, anisotropySupported,
                static_cast<float>(options_.anisotropicSampleCount), maximumAnisotropy);
        if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
            std::fprintf(stderr, "world-layer material=%s sampler=%s layer=%u image=%s texture=%d format=%d\n",
                    material.sourcePath.c_str(), sampler.reflected.name.c_str(), sampler.bitmapIndex,
                    bitmap->imageSourcePath.c_str(), static_cast<int>(layer.texture),
                    layer.texture != 0u ? static_cast<int>(gpu_->ImageOf(layer.texture).Desc().format) : -1);
    }
    // The receiver variants: CWorldShaderShadowCache context 3 (shadow, one
    // map) on the shared deferred mask (volume flag 0x4000), and on a map of
    // its own.
    const auto receiverVariants = [&](CPlugShader &shader, std::shared_ptr<AuthoredWorldPass> &shared,
                                      std::shared_ptr<AuthoredWorldPass> &own) {
        auto scope = nativeWorldResources_->Enter();
        const u32 sharedShadow = NativeKeeperSharedShadowFlag(shader);
        nativeWorldResources_->ShadowCache().Keeper(shader).flags |= sharedShadow;
        CMwNodRef<CPlugBitmap> mask(new CPlugBitmap);
        CWorldShaderShadowCache::SVolume volume{0u, 0x4000u, nullptr, nullptr};
        CWorldShaderShadowCache::SViewport viewport;
        viewport.shadowQuality = 1;
        viewport.sharedRenderTarget = [&mask] { return mask.Get(); };
        viewport.ensureImage = [](CPlugBitmap &) {};
        try {
            // The variant on a map of its own first (the cache keeps one shader
            // per context; the pass keeps its own reference).
            const CWorldShaderShadowCache::SVolume ownVolume{0u, 0u, mask.Get(), nullptr};
            if (auto *variant = nativeWorldResources_->CreateShadowShader(shader, 3u, shader, ownVolume, viewport)) {
                std::string ownDiagnostic;
                own = AuthoredWorldPass::Create(*gpu_, nativeWorldResources_->WrapShader(*variant), 0u, &ownDiagnostic);
                if (!own && CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
                    std::fprintf(stderr, "world-own-shadow material=%s unavailable: %s\n", material.sourcePath.c_str(),
                            ownDiagnostic.c_str());
            } else if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr) {
                std::fprintf(stderr, "world-own-shadow material=%s none: fid=%d canShadow=%d shared=%x\n",
                        material.sourcePath.c_str(), shader.fid != nullptr, shader.ParamId_CanShadow() ? 1 : 0, sharedShadow);
            }
            if (auto *variant = nativeWorldResources_->CreateShadowShader(shader, 3u, shader, volume, viewport)) {
                if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
                    std::fprintf(stderr, "world-shadow material=%s passes=%u (shader %u)\n", material.sourcePath.c_str(),
                                 variant->GetPassToRenderCount(), shader.GetPassToRenderCount());
                std::string shadowDiagnostic;
                shared = AuthoredWorldPass::Create(*gpu_, nativeWorldResources_->WrapShader(*variant), 0u,
                                                   &shadowDiagnostic);
                if (!shared && CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
                    std::fprintf(stderr, "world-shadow material=%s unavailable: %s\n", material.sourcePath.c_str(),
                            shadowDiagnostic.c_str());
            } else if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr) {
                std::fprintf(stderr, "world-shadow material=%s none: fid=%d canShadow=%d canShadowMask=%d\n",
                        material.sourcePath.c_str(), shader.fid != nullptr, shader.ParamId_CanShadow() ? 1 : 0,
                        shader.ParamId_CanShadowMask() ? 1 : 0);
            }
        } catch (const std::exception &failure) {
            if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
                std::fprintf(stderr, "world-shadow material=%s failed: %s\n", material.sourcePath.c_str(), failure.what());
        }
        return sharedShadow;
    };
    {
        const u32 sharedShadow = receiverVariants(pass->Shader(), materials_.authoredWorldShadow[materialIndex],
                                                  materials_.authoredWorldOwnShadowPass[materialIndex]);
        auto scope = nativeWorldResources_->Enter();
        materials_.authoredWorldOwnShadow[materialIndex] = sharedShadow == 0u && pass->Shader().ParamId_CanShadow();
    }
    PrepareAuthoredWorldProjector(materialIndex, *pass);
    // A prelit material's programs without PreLightV (objects without prelight).
    if (materials_.authoredWorldPrelit[materialIndex]) {
        std::string unlitDiagnostic;
        auto &unlit = materials_.authoredWorldUnlit[materialIndex];
        // (A copy reloaded with PreLightV = 0: loading the material again
        // would reload the prelit shader's own programs.)
        if (auto copy = nativeWorldResources_->ReloadWithParameter(pass->Shader(), "PreLightV", 0u))
            unlit[0] = AuthoredWorldPass::Create(*gpu_, std::move(copy), 0u, &unlitDiagnostic);
        // (No receiver variants of the copy: the shadow cache reloads a
        // variant from its source's FID parameters, the prelit ones, and
        // would reload the prelit shader's variants in their place.)
        if (!unlit[0] && CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
            std::fprintf(stderr, "world-unlit material=%s unavailable: %s\n", material.sourcePath.c_str(),
                         unlitDiagnostic.c_str());
    }
    // FOREVERVIEWER_TRACE_PASS_DEFINES (diagnostic): the pass's sampler skips per stage.
    if (CACHED_GETENV("FOREVERVIEWER_TRACE_PASS_DEFINES") != nullptr && pass->Pass()) {
        for (unsigned stage = 0; stage < 2u; ++stage) {
            const auto *gpu = dynamic_cast<const AuthoredShaderGpu *>(pass->Pass()->FileGpu(stage));
            if (!gpu || !gpu->CompiledProgram()) continue;
            std::string defines;
            for (const auto &[name, value] : gpu->CompiledProgram()->stage.Macros())
                defines += " " + name + "=" + value;
            std::fprintf(stderr, "pass-defines material=%s stage=%u%s\n", material.sourcePath.c_str(), stage,
                         defines.c_str());
        }
    }
    materials_.authoredWorld[materialIndex] = std::move(pass);
    materials_.authoredWorldLayers[materialIndex] = std::move(layers);
    materials_.authoredWorldExtraPasses[materialIndex] = std::move(extraPasses);
}

std::shared_ptr<AuthoredWorldPass> Renderer::RetainedBasePass(MaterialUpload &materials, const sandbox::PhysicsSandboxRenderMaterial &material,
                                                              std::string *diagnosticOut, bool prelit, bool lightOcc) {
    if (material.shaderPasses.empty()) {
        if (diagnosticOut) *diagnosticOut = "no programmable pass";
        return {};
    }
    auto retained = RetainedMaterial(materials, material,
            CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr, false, prelit, lightOcc);
    if (!retained) {
        if (diagnosticOut) *diagnosticOut = "native material not retained";
        return {};
    }
    auto owner = retained.Enter();
    auto *shader = retained.Shader();
    std::string diagnostic;
    const auto [cached, inserted] = materials.nativeWorldPasses.try_emplace(shader);
    if (inserted) cached->second = AuthoredWorldPass::Create(*gpu_, std::move(retained), 0u, &diagnostic);
    if (!cached->second && !diagnostic.empty())
        std::fprintf(stderr, "Retained world pass unavailable: %s\n", diagnostic.c_str());
    if (diagnosticOut) *diagnosticOut = cached->second ? "" : (inserted ? diagnostic : "failed earlier");
    return cached->second;
}
#endif

// FOREVERVIEWER_AUTHORED_INVENTORY=FILE (diagnostic): one line per material
// appended to FILE: environment, mood, material, shader, programs, this
// renderer's material mode, and whether the game's own program builds here
// (authored pass), with the reason when it does not.
void Renderer::WriteAuthoredInventory(MaterialUpload &materials, std::size_t materialIndex) {
    const char *path = CACHED_GETENV("FOREVERVIEWER_AUTHORED_INVENTORY");
    if (path == nullptr) return;
    const auto &material = scene_->materials[materialIndex];
    std::string diagnostic = "authored shaders not built";
    bool ready = false;
    // The programs' samplers, builtin constants and custom parameters.
    std::string samplers, builtins, parameters;
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    diagnostic.clear();
    const auto pass = RetainedBasePass(materials, material, &diagnostic);
    ready = pass != nullptr;
    if (pass) {
        const auto add = [](std::string *list, std::string_view name) {
            if (list->find(std::string(name)) != std::string::npos) return;
            if (!list->empty()) *list += ',';
            *list += name;
        };
        for (const auto &sampler : pass->Inputs().samplers) add(&samplers, sampler.reflected.name);
        const auto &registry = NativeAuthoredBuiltinRegistry();
        for (const auto &stage : pass->Inputs().stages) {
            for (const auto &bank : stage.bindings.loads)
                for (const auto &load : bank)
                    if (load.builtin && load.definition < registry.size()) add(&builtins, registry[load.definition].name);
            for (const auto &parameter : stage.bindings.parameters) add(&parameters, parameter.name);
        }
    }
#endif
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    // FOREVERVIEWER_FIXED_VHLSL_DUMP=DIR (diagnostic): the vertex program the
    // engine generates for this fixed-function pass, as DIR/fixed-NNNN.txt in
    // the game probe's source layout.
    if (const char *directory = CACHED_GETENV("FOREVERVIEWER_FIXED_VHLSL_DUMP");
            directory != nullptr && material.shaderPasses.empty()) {
        if (!materials.prelitMaterials)
            materials.prelitMaterials = NativeWorldPrelitMaterials(*scene_, materials.upload.systemDisplay.shaderQuality,
                    materials.upload.decorationMood.remappedTime);
        const bool prelit = materialIndex < materials.prelitMaterials->size() && (*materials.prelitMaterials)[materialIndex];
        auto retained = RetainedMaterial(materials, material, true, true, prelit);
        if (retained) {
            auto owner = retained.Enter();
            const auto *generic = dynamic_cast<const CPlugShaderGeneric *>(retained.Shader());
            const auto input = generic != nullptr
                    ? PlugShaderFixedVertexInput::FromShader(*generic, true) : std::nullopt;
            if (input) {
                static unsigned counter = 0u;
                char name[40];
                std::snprintf(name, sizeof name, "/fixed-%04u.txt", counter++);
                if (FILE *out = std::fopen((std::string(directory) + name).c_str(), "wb")) {
                    const std::string text = PlugShaderFixedVHlsl(*input);
                    std::string pixelDiagnostic;
                    const auto pixel = PlugShaderFixedPixel::Record(*generic, true, &pixelDiagnostic);
                    // Compile and link the pair as a draw would.
                    std::string compiled = "no pixel record";
                    std::string pixelText;
                    if (pixel) {
                        pixelText = PlugShaderFixedPHlsl(*pixel, &compiled);
                        if (!pixelText.empty()) {
                            auto vertexGpu = nativeWorldResources_->CreateGeneratedGpu(false, text);
                            auto pixelGpu = nativeWorldResources_->CreateGeneratedGpu(true, pixelText);
                            std::string error;
                            if (!vertexGpu || !vertexGpu->Compile(1, &error)) compiled = "vertex: " + error;
                            else if (!pixelGpu || !pixelGpu->Compile(1, &error)) compiled = "pixel: " + error;
                            else if (!LinkAuthoredShaderStages(vertexGpu->CompiledProgram()->stage,
                                    pixelGpu->CompiledProgram()->stage, &error)) compiled = "link: " + error;
                            else compiled = "ok";
                        }
                    }
                    for (char &c : compiled) if (c == '\n' || c == '\r') c = ' ';
                    const auto &m = generic->Material();
                    std::fprintf(out, "// profile vs_2_0 entry vsMain prelit %d flags %x mode %u material %s\n"
                            "// mat amb %g,%g,%g dif %g,%g,%g,%g amb2 %g,%g,%g pow %g emi %g,%g,%g extra %g,%g,%g final %g,%g,%g,%g\n"
                            "// ff %s\n// compile %s\n// source\n",
                            prelit ? 1 : 0, generic->MaterialFlags(), generic->Requirement().RenderStateWord(0u) & 3u,
                            material.sourcePath.c_str(), m.classicLighting.x, m.classicLighting.y, m.classicLighting.z,
                            m.diffuseColor.x, m.diffuseColor.y, m.diffuseColor.z, m.diffuseColor.w, m.ambientColor.x,
                            m.ambientColor.y, m.ambientColor.z, m.lightPower, m.emissiveColor.x, m.emissiveColor.y,
                            m.emissiveColor.z, m.extraColor.x, m.extraColor.y, m.extraColor.z, m.finalColor.x,
                            m.finalColor.y, m.finalColor.z, m.finalColor.w,
                            pixel ? pixel->Describe().c_str() : pixelDiagnostic.c_str(), compiled.c_str());
                    std::fwrite(text.data(), 1, text.size(), out);
                    std::fclose(out);
                    std::snprintf(name, sizeof name, "/pixel-%04u.txt", counter - 1u);
                    if (!pixelText.empty())
                        if (FILE *ps = std::fopen((std::string(directory) + name).c_str(), "wb")) {
                            std::fwrite(pixelText.data(), 1, pixelText.size(), ps);
                            std::fclose(ps);
                        }
                }
            }
        }
    }
#endif
    for (char &c : diagnostic) if (c == '\t' || c == '\n') c = ' ';
    const auto program = [&](bool pixel) -> std::string {
        if (material.shaderPasses.empty()) return "";
        const auto &pass = material.shaderPasses.front();
        return pixel ? pass.pixelProgram.sourcePath : pass.vertexProgram.sourcePath;
    };
    if (FILE *out = std::fopen(path, "a")) {
        std::fprintf(out, "%s\t%s\t%s\t%s\t%s\t%s\t%d\t%zu\t%d\t%s\t%s\t%s\t%s\n",
                materials.upload.environment.c_str(), materials.upload.moodName.c_str(),
                material.sourcePath.c_str(), material.shaderPath.c_str(), program(false).c_str(), program(true).c_str(),
                materials_.modes[materialIndex], material.shaderPasses.size(), ready ? 1 : 0, diagnostic.c_str(),
                samplers.c_str(), builtins.c_str(), parameters.c_str());
        std::fclose(out);
    }
}











// A material: its retained native pass and program, its bitmaps' textures and
// samplers, its draw facts. False when it cannot be uploaded (the error said).
bool Renderer::UploadMaterial(MaterialUpload &materials, std::size_t materialIndex) {
    const auto &material = scene_->materials[materialIndex];
    materials.outputAlphaBitmap = NativeWorldOutputAlphaBitmap(material);
    if (!PrepareVehicleParticleMaterial(materials, materialIndex, material)) return false;
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    if (std::any_of(material.bitmaps.begin(), material.bitmaps.end(),
            [](const auto &bitmap) { return bitmap.waterFrustum.has_value(); })) {
        auto retained = RetainedMaterial(materials, material);
        if (retained) {
            auto owner = retained.Enter();
            auto *shader = retained.Shader();
            materials_.nativeShaders[materialIndex] = shader;
            for (const auto &bitmap : material.bitmaps) {
                if (!bitmap.waterFrustum || !bitmap.shaderTextureApplyIndex) continue;
                auto *address = shader->GetBitmapAdrToRenderFromId(*bitmap.shaderTextureApplyIndex);
                auto *native = address != nullptr ? address->Bitmap() : nullptr;
                if (native == nullptr || !nativeWorldResources_->IsSelectedSource(native->fid, bitmap.sourcePath) ||
                        address->SamplerName() != CMwId::CreateFromLocalName(bitmap.samplerName.c_str()) ||
                        dynamic_cast<CPlugBitmapRenderWater *>(native->RenderPayload()) == nullptr) continue;
                if (bitmap.samplerName == "Reflect" || bitmap.samplerName == "RenderEnv")
                    materials_.nativeWaterTargets[materialIndex][0] = native;
                else if (bitmap.samplerName == "Refrac")
                    materials_.nativeWaterTargets[materialIndex][1] = native;
            }
        }
    }
#endif
    const auto shadowSampler = std::find_if(material.bitmaps.begin(), material.bitmaps.end(),
            [](const auto &bitmap) { return bitmap.shaderTextureApplyIndex == 0u; });
    materials.shadowBitmap = shadowSampler != material.bitmaps.end() ? &*shadowSampler : nullptr;
    materials.shadowTextureIndex = -1;
    materials_.usesVisualProjection[materialIndex] =
            NativeMaterialUsesVisualProjection(material, materials.upload.systemDisplay.shaderQuality);
    materials.outputAlphaEligibility.reset();
    auto cloudBitmap = std::find_if(material.bitmaps.begin(), material.bitmaps.end(),
            [](const auto &bitmap) { return NativeCloudUvSampler(bitmap, "Clouds"); });
    if (cloudBitmap == material.bitmaps.end())
        cloudBitmap = std::find_if(material.bitmaps.begin(), material.bitmaps.end(),
                [](const auto &bitmap) { return NativeCloudUvSampler(bitmap, "Envmap"); });
    if (materials.nativeCloudUvMaterials[materialIndex] &&
        cloudBitmap != material.bitmaps.end()) {
        const auto selectFunction = [&](const auto &function) {
            const auto action = NativeShaderUvSelectType4(
                    function.hasLayerBinding, function.layerName,
                    cloudBitmap->samplerName, function.decoded,
                    function.signalFlags, function.inputId);
            if (action == NativeShaderUvSelectionAction::Ignore) return;
            materials_.cloudUvFunctions[materialIndex].reset();
            if (action == NativeShaderUvSelectionAction::Invalidate) return;
            sandbox::PhysicsSandboxShaderUvFunction selected;
            selected.hasLayerBinding = true;
            selected.decoded = true;
            selected.selectedPath = function.selectedPath;
            selected.layerName = function.layerName;
            selected.signalFlags = function.signalFlags;
            selected.period = function.period;
            selected.base = function.base;
            selected.velocity = function.velocity;
            selected.scale = function.scale;
            if (CACHED_GETENV("FOREVERVIEWER_TRACE_SHADER_UV") != nullptr) {
                std::fprintf(stderr,
                        "shader-uv material=%zu path=%s period=%g scale=%g,%g\n",
                        materialIndex, selected.selectedPath.c_str(),
                        selected.period, selected.scale[0], selected.scale[1]);
            }
            materials_.cloudUvFunctions[materialIndex] = std::move(selected);
        };
        for (const auto &function : material.shaderUvFunctions) {
            const auto replacement = materials.remappedUvFunctions.find(function.sourcePath);
            if (replacement == materials.remappedUvFunctions.end()) {
                selectFunction(function);
            } else {
                for (const auto &resolved : replacement->second) selectFunction(resolved);
            }
        }
    }
    if (const auto &selected = materials_.cloudUvFunctions[materialIndex]) {
        // CMotionShader::InstallNewMotionOnShader (00570349) eagerly
        // evaluates once, then scheme 10 owns subsequent updates.
        materials_.cloudUvCaches[materialIndex].Install(
                {selected->base, selected->velocity, selected->scale,
                 selected->period, selected->signalFlags},
                shaderFunctionAdapterTimeMs_);
    }
    ReportMaterial(materialIndex, material);
    const sandbox::PhysicsSandboxMaterialBitmap *color = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *normal = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *specular = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *selfIllum = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *lighting = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *fresnel = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *reflection = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *cubeInvHemi = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *normalizationCube = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *blend2 = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *blendMask = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *stripe = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *soil = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *soilFix = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *occlusion = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *preLight = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *mask = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *dirt = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *translucent = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *skyGradient = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *skyHorizon = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *iceGrass = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *iceBorders = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *specularCube = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *rearLightSpecularCube =
            nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *paraSphere = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *transluRgb = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *rotate3D = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *specularLut = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *blend3 = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *waterReflect = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *waterRefract = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *lakeRenderEnvironment =
            nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *vdepDiffuse = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *vdepFence = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *vdepFade = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *shadowSkirt = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *displacementHeight =
            nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *displacementBorders =
            nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *fakeSpec = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *turboMask = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *alpineSignsAnim = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *foam1 = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *foam2 = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *foam3 = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *foamClouds = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *panorama = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *glow = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *envmap = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *tunnelEnvmap = nullptr;
    const sandbox::PhysicsSandboxMaterialBitmap *trafficDiffuse = nullptr;
    int colorPriority = -1;
    if (material.sourcePath.find("StadiumCarSkin.Material") !=
                std::string::npos ||
        material.modelPath.find("StadiumCarSkin.Material") !=
                std::string::npos) {
        materials_.usesVehicleSkin[materialIndex] = true;
    }
    for (const auto &bitmap : material.bitmaps) {
        std::string imagePath = bitmap.imageSourcePath;
        std::transform(imagePath.begin(), imagePath.end(),
                       imagePath.begin(), [](unsigned char value) {
                           return static_cast<char>(std::tolower(value));
                       });
        if (imagePath.find("stadiumcarskin.dds") != std::string::npos) {
            materials_.usesVehicleSkin[materialIndex] = true;
        }
        const int priority = SamplerPriority(bitmap.samplerName);
        if (shadowSkirt == nullptr && bitmap.samplerName.empty() &&
            material.shaderPath ==
                    "Techno\\Media\\Shader\\ShadowSkirtPC1.Shader.Gbx") {
            shadowSkirt = &bitmap;
        }
        if (IsColorSampler(bitmap.samplerName) &&
            priority > colorPriority) {
            color = &bitmap;
            colorPriority = priority;
        }
        if (normal == nullptr && IsNormalSampler(bitmap.samplerName))
            normal = &bitmap;
        if (specular == nullptr && IsSpecularSampler(bitmap.samplerName))
            specular = &bitmap;
        if (selfIllum == nullptr && IsSelfIllumSampler(bitmap.samplerName))
            selfIllum = &bitmap;
        if (lighting == nullptr &&
            (bitmap.samplerName == "Lighting" ||
             bitmap.samplerName == "LightFromMap" ||
             bitmap.samplerName == "PreLight")) {
            lighting = &bitmap;
        }
        if (fresnel == nullptr && bitmap.samplerName == "Fresnel") {
            fresnel = &bitmap;
        }
        if (reflection == nullptr &&
            (bitmap.samplerName.find("ReflectSoft") != std::string::npos ||
             bitmap.samplerName.find("EnvCubic") != std::string::npos ||
             bitmap.samplerName.find("EnvCube") != std::string::npos ||
             bitmap.samplerName.find("CubeReflect") != std::string::npos)) {
            reflection = &bitmap;
        }
        if (cubeInvHemi == nullptr &&
            bitmap.samplerName == "CubeInvHemi" &&
            bitmap.fileGenKind && *bitmap.fileGenKind == 0x13u) {
            cubeInvHemi = &bitmap;
        }
        if (bitmap.samplerName == "CubeSxSySz") normalizationCube = &bitmap;
        if (bitmap.samplerName == "Blend2") blend2 = &bitmap;
        if (bitmap.samplerName == "BlendI") blendMask = &bitmap;
        if (bitmap.samplerName == "Blend3") blend3 = &bitmap;
        if (bitmap.samplerName == "Diffuse" &&
            bitmap.renderClassId ==
                    TMNF_CLASS_CPlugBitmapRenderCamera) {
            vdepDiffuse = &bitmap;
        }
        if (bitmap.samplerName == "FenceA") vdepFence = &bitmap;
        if (bitmap.samplerName == "DispH01")
            displacementHeight = &bitmap;
        if (bitmap.samplerName == "Borders")
            displacementBorders = &bitmap;
        if (bitmap.samplerName == "FadeXZ") vdepFade = &bitmap;
        if (bitmap.samplerName == "FakeSpec") fakeSpec = &bitmap;
        if (bitmap.samplerName == "TurboMask") turboMask = &bitmap;
        if (bitmap.samplerName == "Anim") alpineSignsAnim = &bitmap;
        if (bitmap.samplerName == "Foam 1") foam1 = &bitmap;
        if (bitmap.samplerName == "Foam 2") foam2 = &bitmap;
        if (bitmap.samplerName == "Foam 3") foam3 = &bitmap;
        if (bitmap.samplerName == "Clouds") foamClouds = &bitmap;
        if (bitmap.samplerName == "Panorama") panorama = &bitmap;
        if (bitmap.samplerName == "Glow") glow = &bitmap;
        if (bitmap.samplerName == "Envmap") envmap = &bitmap;
        if (bitmap.samplerName == "EnvMap") tunnelEnvmap = &bitmap;
        if (bitmap.samplerName == "Diffuse") trafficDiffuse = &bitmap;
        if (bitmap.samplerName == "Reflect" && bitmap.waterFlags) {
            waterReflect = &bitmap;
        }
        if (bitmap.samplerName == "Refrac") {
            waterRefract = &bitmap;
        }
        if (bitmap.samplerName == "RenderEnv" && bitmap.waterFlags) {
            lakeRenderEnvironment = &bitmap;
        }
        if (bitmap.samplerName == "Refrac" &&
            !bitmap.waterFogImageSourcePath.empty()) {
            sandbox::PhysicsSandboxMaterialBitmap fogBitmap;
            fogBitmap.bitmapClassId = TMNF_CLASS_CPlugBitmap;
            fogBitmap.archivedSamplerFlags = 1u;
            fogBitmap.imageSourcePath = bitmap.waterFogImageSourcePath;
            fogBitmap.archivedFlags4c = bitmap.waterFogBitmapFlags4c;
            fogBitmap.archivedFlags50 = bitmap.waterFogBitmapFlags50;
            materials_.waterFogTextureIndices[materialIndex] =
                    UploadMaterialBitmap(materials, fogBitmap, false, options_.textureMipSkipCount, true);
        }
        if (bitmap.samplerName == "Stripe") stripe = &bitmap;
        if (bitmap.samplerName == "Soil") soil = &bitmap;
        if (bitmap.samplerName == "SoilFix") soilFix = &bitmap;
        if (bitmap.samplerName == "Occlusion") occlusion = &bitmap;
        if (bitmap.samplerName == "PreLightGen") {
            preLight = &bitmap;
            materials_.hasPreLightGen[materialIndex] = true;
        }
        if (bitmap.samplerName == "Mask") mask = &bitmap;
        if (bitmap.samplerName == "DirtMarks") dirt = &bitmap;
        if (bitmap.samplerName == "Translucent") translucent = &bitmap;
        if (bitmap.samplerName == "GradientV") skyGradient = &bitmap;
        if (bitmap.samplerName == "HorizonClouds") skyHorizon = &bitmap;
        if (bitmap.samplerName == "Grass") iceGrass = &bitmap;
        if (bitmap.samplerName == "Borders") iceBorders = &bitmap;
        if (bitmap.samplerName == "SpecularCubeL" &&
            bitmap.fileGenKind && *bitmap.fileGenKind == 0x11u) {
            specularCube = &bitmap;
        }
        // TDiffG_SelfI CSpecL names its generated lobe Specular.
        if (bitmap.samplerName == "Specular" &&
            bitmap.fileGenKind && *bitmap.fileGenKind == 0x11u &&
            material.shaderPath == "Techno\\Media\\Shader\\TDiffG_SelfI CSpecL PC3.Shader.Gbx") {
            specularCube = &bitmap;
        }
        if (bitmap.samplerName == "Specular" &&
            bitmap.fileGenKind && *bitmap.fileGenKind == 0x11u &&
            material.shaderPath ==
                    "Vehicles\\Media\\Shader\\SportCarRearLightsPC2.Shader.Gbx") {
            rearLightSpecularCube = &bitmap;
        }
        if (bitmap.samplerName == "ParaSCube") paraSphere = &bitmap;
        if (bitmap.samplerName == "TransluRGB") transluRgb = &bitmap;
        if (bitmap.samplerName == "Rotate3D" && bitmap.fileGenKind &&
            *bitmap.fileGenKind == 0x17u) {
            rotate3D = &bitmap;
        }
        if (bitmap.samplerName == "Specular" &&
            bitmap.fileGenKind && *bitmap.fileGenKind == 0x0eu) {
            specularLut = &bitmap;
        }
        materials_.reflectionStrengths[materialIndex] = std::max(
                materials_.reflectionStrengths[materialIndex],
                EnvironmentSamplerStrength(bitmap.samplerName));
    }
    if (color != nullptr)
        materials_.textureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *color, true, options_.textureMipSkipCount,
                materials.vehicleParticleMaterials[materialIndex]);
    if (normal != nullptr)
        materials_.normalTextureIndices[materialIndex] =
                UploadMaterialBitmap(materials, *normal, false, options_.textureMipSkipCount);
    if (specular != nullptr)
        materials_.specularTextureIndices[materialIndex] =
                UploadMaterialBitmap(materials, *specular, false, options_.textureMipSkipCount);
    if (specularLut != nullptr) {
        materials_.specularTextureIndices[materialIndex] =
                UploadGeneratedSpecularLut(materials, *specularLut);
        if (materials_.specularTextureIndices[materialIndex] >= 0 &&
            specularLut->archivedFlags54 &&
            NativeGeneratedSpecularSamplerSupported(specularLut->fileGenIntegerParameters[0],
                    specularLut->archivedFlags4c, specularLut->archivedFlags50,
                    specularLut->archivedSamplerFlags)) {
            const auto state = NativeWorldSampler(
                    specularLut->archivedSamplerFlags, specularLut->archivedFlags4c,
                    specularLut->archivedFlags50, *specularLut->archivedFlags54,
                    specularLut->archivedMipMapLodBias, specularLut->archivedBitmapMipMapLodBias,
                    specularLut->archivedSamplerBorderColor,
                    NativeWorldMaximumFiltering(materials.upload.systemDisplay.anisotropicFilterQuality));
            float maximum = 1.0f;
            const bool anisotropy = gpu_->GetDevice().Capabilities().samplerAnisotropy;
            if (anisotropy) maximum = gpu_->GetDevice().Capabilities().maxAnisotropy;
            materials_.generatedSpecularSamplers[materialIndex] = SharedWorldSampler(state,
                    anisotropy, static_cast<float>(options_.anisotropicSampleCount), maximum);
        }
    }
    if (selfIllum != nullptr)
        materials_.selfIllumTextureIndices[materialIndex] =
                UploadMaterialBitmap(materials, *selfIllum, true, options_.textureMipSkipCount);
    if (lighting != nullptr)
        materials_.lightingTextureIndices[materialIndex] =
                UploadMaterialBitmap(materials, *lighting, false,
                             (lighting->archivedFlags50 & 1u) != 0u
                                     ? options_.textureMipSkipCount
                                     : 0u);
    if (fresnel != nullptr) {
        // Water and Bay sample Fresnel with a procedural eye/normal dot, not an
        // authored UV whose V coordinate the vertex shader reverses.
        const bool nativeBayFresnel =
                NativeBayProgramPairMatches(material.shaderPasses, 31) ||
                NativeBayProgramPairMatches(material.shaderPasses, 32) ||
                std::any_of(material.shaderPasses.begin(), material.shaderPasses.end(),
                        [](const sandbox::PhysicsSandboxShaderPass &pass) {
                            // The CSpecL / Trans FCOut programs (modes 41, 42).
                            return pass.pixelProgram.sourcePath ==
                                    "Techno\\Media\\Text\\PHLSL\\DiffG X2 CSpecL FCOut PC3.PHlsl.Txt" ||
                                   pass.pixelProgram.sourcePath ==
                                    "Techno\\Media\\Text\\PHLSL\\DiffG X2 Spec FCOut Trans PC3.PHlsl.Txt";
                        });
        const std::int32_t fresnelIndex = UploadMaterialBitmap(materials, 
                *fresnel, false,
                (fresnel->archivedFlags50 & 1u) != 0u
                        ? options_.textureMipSkipCount : 0u, material.water || nativeBayFresnel);
        materials_.fresnelTextureIndices[materialIndex] = fresnelIndex;
        if (fresnelIndex >= 0 &&
            static_cast<std::size_t>(fresnelIndex) < textures_.size()) {
            // Live CarSkinMultiSpecPC3 stage 5 binds EnvFresnelPC3 with
            // ClampEdge addressing. Keep the previous mirrored fallback
            // for other generated Fresnel resources until their sampler
            // states are individually recovered.
            const bool vehicleSkinFresnel =
                    fresnel->imageSourcePath.find(
                            "EnvFresnelPC3.dds") != std::string::npos;
            const VkSamplerAddressMode addressMode = vehicleSkinFresnel
                    ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
            vk::SamplerDesc &fresnelSampling =
                    gpu_->Sampling(textures_[static_cast<std::size_t>(fresnelIndex)].name);
            fresnelSampling.addressU = fresnelSampling.addressV = addressMode;
        }
    }
    if (reflection != nullptr && reflection->archivedFlags54) {
        const auto state = NativeWorldSampler(reflection->archivedSamplerFlags,
                reflection->archivedFlags4c, reflection->archivedFlags50, *reflection->archivedFlags54,
                reflection->archivedMipMapLodBias, reflection->archivedBitmapMipMapLodBias,
                reflection->archivedSamplerBorderColor,
                NativeWorldMaximumFiltering(materials.upload.systemDisplay.anisotropicFilterQuality));
        float maximum = 1.0f;
        const bool anisotropy = gpu_->GetDevice().Capabilities().samplerAnisotropy;
        if (anisotropy) maximum = gpu_->GetDevice().Capabilities().maxAnisotropy;
        materials_.environmentCubeSamplers[materialIndex] = SharedWorldSampler(state,
                anisotropy, static_cast<float>(options_.anisotropicSampleCount), maximum);
    }
    if (reflection != nullptr) {
        // Recognize the default environment sampler's packed reflection-UV
        // word to bind the active mood cube rather than the Techno placeholder.
        // This is a CPlugBitmapAddress UV field, not a GPU constant load ID.
        // Leave the material index unset so the draw binds environmentTexture_.
        constexpr std::uint32_t DefaultEnvironmentCubeUv = 0x000f8009u;
        if (!reflection->generatedUv ||
            *reflection->generatedUv !=
                    DefaultEnvironmentCubeUv) {
            materials_.reflectionTextureIndices[materialIndex] =
                    UploadCubeBitmap(materials, *reflection);
        }
    }
    if (specularCube != nullptr) {
        materials_.reflectionTextureIndices[materialIndex] =
                UploadGeneratedSpecularCube(materials, *specularCube);
        // The draw binds the cube for reflective materials only;
        // TDiffG_SelfI CSpecL names its generated lobe "Specular",
        // which no strength rule matches.
        materials_.reflectionStrengths[materialIndex] = std::max(
                materials_.reflectionStrengths[materialIndex], EnvironmentSamplerStrength("SpecularCubeL"));
    }
    if (rearLightSpecularCube != nullptr)
        materials_.reflectionTextureIndices[materialIndex] =
                UploadGeneratedSpecularCube(materials, *rearLightSpecularCube);
    if (paraSphere != nullptr)
        materials_.paraSphereTextureIndices[materialIndex] =
                UploadCubeBitmap(materials, *paraSphere);
    if (cubeInvHemi != nullptr)
        materials_.cubeInvHemiTextureIndices[materialIndex] =
                UploadGeneratedCubeInvHemi(materials, *cubeInvHemi);
    if (normalizationCube != nullptr)
        materials_.normalizationCubeTextureIndices[materialIndex] =
                UploadGeneratedNormalizationCube(materials, *normalizationCube);
    if (blend2 != nullptr)
        materials_.blend2TextureIndices[materialIndex] =
                UploadMaterialBitmap(materials, *blend2, true, options_.textureMipSkipCount);
    if (blendMask != nullptr)
        materials_.blendMaskTextureIndices[materialIndex] =
                UploadMaterialBitmap(materials, *blendMask, false, options_.textureMipSkipCount);
    if (stripe != nullptr)
        materials_.stripeTextureIndices[materialIndex] =
                UploadMaterialBitmap(materials, *stripe, false, options_.textureMipSkipCount);
    if (blend3 != nullptr)
        materials_.stripeTextureIndices[materialIndex] =
                UploadMaterialBitmap(materials, *blend3, true, options_.textureMipSkipCount);
    if (occlusion != nullptr)
        materials_.occlusionTextureIndices[materialIndex] =
                UploadMaterialBitmap(materials, *occlusion, false, options_.textureMipSkipCount);
    if (preLight != nullptr) {
        materials_.preLightTextureIndices[materialIndex] =
                UploadMaterialBitmap(materials, *preLight, false, 0u);
        materials_.preLightUvIndices[materialIndex] = static_cast<std::int32_t>(
                preLight->textureCoordinateIndex.value_or(0u));
    }
    if (mask != nullptr)
        materials_.maskTextureIndices[materialIndex] =
                UploadMaterialBitmap(materials, *mask, false, options_.textureMipSkipCount);
    if (dirt != nullptr)
        materials_.dirtTextureIndices[materialIndex] =
                UploadMaterialBitmap(materials, *dirt, true, options_.textureMipSkipCount);
    if (translucent != nullptr)
        materials_.translucentTextureIndices[materialIndex] =
                UploadMaterialBitmap(materials, *translucent, true, options_.textureMipSkipCount);
    if (transluRgb != nullptr)
        materials_.translucentTextureIndices[materialIndex] =
                UploadMaterialBitmap(materials, *transluRgb, true, options_.textureMipSkipCount);
    if (skyHorizon != nullptr) {
        // Native SkyDayPC2 retains the packed 128x32 DXT5 resource at
        // mip 1 (64x16), independently of the launcher's global
        // three-mip texture-quality reduction.
        materials_.skyHorizonTextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *skyHorizon, true,
                std::min(options_.textureMipSkipCount, 1u));
    }
    if (skyGradient != nullptr) {
        if (skyGradient->textureCoordinateTransform) {
            materials_.skyGradientTransforms[materialIndex] =
                    *skyGradient->textureCoordinateTransform;
        }
    }
    if (blend2 != nullptr && blendMask != nullptr && stripe != nullptr &&
        fresnel != nullptr) {
        if (lighting != nullptr) {
            materials_.modes[materialIndex] = 1;
        } else if (occlusion != nullptr && preLight != nullptr) {
            materials_.modes[materialIndex] = 3;
        } else if (preLight != nullptr) {
            materials_.modes[materialIndex] = 2;
        }
    }
    if (color != nullptr && color->samplerName == "Advert" &&
        mask != nullptr) {
        materials_.modes[materialIndex] = 4;
    }
    const bool exactIceProgram = std::any_of(
            material.shaderPasses.begin(), material.shaderPasses.end(),
            [](const sandbox::PhysicsSandboxShaderPass &pass) {
                return pass.pixelProgram.sourcePath ==
                               "Techno\\Media\\Text\\PHLSL\\"
                               "Diff Fresnel X2 PC3.PHlsl.Txt" ||
                       pass.pixelProgram.sourcePath ==
                               "Techno\\Media\\Text\\PHLSL\\"
                               "Diff Fresnel DiffA X2 PC3.PHlsl.Txt";
            });
    if (exactIceProgram && fresnel != nullptr) {
        const auto *iceDiffuse = iceGrass != nullptr ? iceGrass : color;
        if (iceDiffuse != nullptr) {
            materials_.textureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                    *iceDiffuse, true, options_.textureMipSkipCount);
            if (iceBorders != nullptr) {
                materials_.blend2TextureIndices[materialIndex] =
                        UploadMaterialBitmap(materials, *iceBorders, true,
                                     options_.textureMipSkipCount);
                materials_.modes[materialIndex] = 11;
            } else {
                materials_.modes[materialIndex] = 10;
            }
        }
    }
    const bool exactDiffuseBorderProgram = std::any_of(
            material.shaderPasses.begin(), material.shaderPasses.end(),
            [](const sandbox::PhysicsSandboxShaderPass &pass) {
                return pass.pixelProgram.sourcePath ==
                        "Techno\\Media\\Text\\PHLSL\\"
                        "Diff DiffA X2 PC3.PHlsl.Txt";
            });
    if (exactDiffuseBorderProgram && iceGrass != nullptr &&
        iceBorders != nullptr) {
        materials_.textureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *iceGrass, true, options_.textureMipSkipCount);
        materials_.blend2TextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *iceBorders, true, options_.textureMipSkipCount);
        materials_.modes[materialIndex] = 29;
    }
    if (material.shaderPath ==
            "Techno\\Media\\Shader\\VSelfI PC0.Shader.Gbx" ||
            NativeUntexturedVertexColorMaterial(material)) {
        materials_.modes[materialIndex] = 12;
    }
    if (((material.shaderPath ==
                  "Techno2\\Media\\Shader\\TSelfI Add PC0.Shader.Gbx" &&
          color != nullptr && color->samplerName == "Glow") ||
         (material.shaderPath ==
                  "Vehicles\\Media\\Shader\\SportCarBrakeDiscPC0.Shader.Gbx" &&
          color != nullptr && color->samplerName == "Diffuse")) &&
        material.shaderApplyField == 0x06000021u &&
        material.shaderApplyField2 == 0x007f007fu &&
        material.shaderTextureOperationConstant == 0x01010101u) {
        materials_.modes[materialIndex] = 21;
    }
    if (material.sourcePath ==
            "Stadium\\Media\\Material\\"
            "StadiumStartSignGlow.Material.Gbx") {
        materials_.modes[materialIndex] = 59;
    }
    if (color != nullptr &&
        (material.shaderPath ==
                 "Techno\\Media\\Shader\\TAdd.Shader.Gbx" ||
         material.shaderPath ==
                 "Techno\\Media\\Shader\\TAdd ZBias.Shader.Gbx")) {
        materials_.modes[materialIndex] = 21;
    }
    if (material.shaderPath ==
                "Techno2\\Media\\Shader\\VDep Fence PC3.Shader.Gbx" &&
        vdepDiffuse != nullptr && vdepFence != nullptr &&
        vdepFade != nullptr && vdepDiffuse->fileGenKind &&
        *vdepDiffuse->fileGenKind == 5u &&
        vdepDiffuse->fileGenIntegerParameters.size() >= 2u) {
        materials_.textureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *vdepFence, true, options_.textureMipSkipCount);
        materials_.blend2TextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *vdepFade, false, options_.textureMipSkipCount);
        materials_.modes[materialIndex] = 22;
        vdep_.requestedVDepTargetWidth = std::max(
                vdep_.requestedVDepTargetWidth, static_cast<int>(
                        vdepDiffuse->fileGenIntegerParameters[0]));
        vdep_.requestedVDepTargetHeight = std::max(
                vdep_.requestedVDepTargetHeight, static_cast<int>(
                        vdepDiffuse->fileGenIntegerParameters[1]));
        vdep_.cameraFlags = vdepDiffuse->cameraRenderFlags.value_or(0u);
        vdep_.gutterPassCount = foreverviewer::NativeVDepGutterPassCount(
                vdepDiffuse->cameraRenderPostFlags.value_or(0x7800u));
        vdep_.visibleFilters = vdepDiffuse->cameraRenderVisibleFilters.value_or(
                std::array<std::uint16_t, 4u>{824u, 0u, 824u, 0u});
    }
    if (shadowSkirt != nullptr) {
        materials_.textureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *shadowSkirt, true, options_.textureMipSkipCount);
        materials_.modes[materialIndex] = 23;
    }
    if (displacementHeight != nullptr && color != nullptr &&
        material.shaderPath ==
                "Techno\\Media\\Shader\\PDisp PDiff PX2 PC3.Shader.Gbx") {
        materials_.blend2TextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *displacementHeight, false, options_.textureMipSkipCount);
        materials_.modes[materialIndex] = 24;
    }
    if (displacementHeight != nullptr && displacementBorders != nullptr &&
        color != nullptr && material.shaderPath ==
                "Techno\\Media\\Shader\\PDisp PDiff TDiffA PX2 PC3.Shader.Gbx") {
        materials_.blend2TextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *displacementHeight, false, options_.textureMipSkipCount);
        materials_.blendMaskTextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *displacementBorders, true, options_.textureMipSkipCount);
        materials_.modes[materialIndex] = 25;
    }
    if (material.shaderPath ==
                "Vehicles\\Media\\Shader\\SportCarRearLightsPC2.Shader.Gbx" &&
        rearLightSpecularCube != nullptr) {
        materials_.modes[materialIndex] = 26;
    }
    const bool exactBayBuildingProgram = std::any_of(
            material.shaderPasses.begin(), material.shaderPasses.end(),
            [](const sandbox::PhysicsSandboxShaderPass &pass) {
                return pass.pixelProgram.sourcePath ==
                        "Techno\\Media\\Text\\PHLSL\\"
                        "DiffG_SelfI X2 Spec FCOut PC3.PHlsl.Txt";
            });
    if (exactBayBuildingProgram && color != nullptr &&
        selfIllum != nullptr && fresnel != nullptr &&
        reflection != nullptr && specularLut != nullptr) {
        materials_.modes[materialIndex] = 31;
    }
    const bool exactBayFlatProgram = std::any_of(
            material.shaderPasses.begin(), material.shaderPasses.end(),
            [](const sandbox::PhysicsSandboxShaderPass &pass) {
                return pass.pixelProgram.sourcePath ==
                        "Techno\\Media\\Text\\PHLSL\\"
                        "DiffG X2 Spec FCOut Trans FCInSph PC3.PHlsl.Txt";
            });
    if (exactBayFlatProgram && color != nullptr &&
        transluRgb != nullptr && fresnel != nullptr &&
        reflection != nullptr && paraSphere != nullptr &&
        rotate3D != nullptr && specularLut != nullptr) {
        materials_.modes[materialIndex] = 32;
    }
    const bool exactOriginalTunnelProgram = std::any_of(
            material.shaderPasses.begin(), material.shaderPasses.end(),
            [](const sandbox::PhysicsSandboxShaderPass &pass) {
                return pass.pixelProgram.sourcePath ==
                        "Techno\\Media\\Text\\PHLSL\\"
                        "OriginalTunnelPC3.PHlsl.Txt";
            });
    if (exactOriginalTunnelProgram && color != nullptr &&
        lighting != nullptr) {
        if (fakeSpec != nullptr) {
            materials_.blend2TextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                    *fakeSpec, true, options_.textureMipSkipCount);
            materials_.modes[materialIndex] = 27;
            const bool nativeTunnelVertex = std::any_of(
                    material.shaderPasses.begin(), material.shaderPasses.end(),
                    [](const auto &pass) {
                        return pass.vertexProgram.sourcePath ==
                                "Techno\\Media\\Text\\VHLSL\\OriginalTunnelPC3.VHlsl.Txt";
                    });
            // Cubic/projective generators and runtime UV functions need
            // their own proven transport. Retain the existing fallback.
            materials_.nativeTunnelReflection[materialIndex] = nativeTunnelVertex &&
                    fakeSpec->generatedUv && NativeShaderUvGenerateMode(*fakeSpec->generatedUv) == 9u &&
                    (fakeSpec->archivedFlags4c & 0x80000u) == 0u &&
                    !fakeSpec->textureCoordinateMatrix && material.shaderUvFunctions.empty();
            materials_.tunnelReflectionXy[materialIndex] = fakeSpec->textureCoordinateTransform;
        } else {
            materials_.modes[materialIndex] = 28;
        }
    }
    if (material.shaderPath ==
                "Techno\\Media\\Shader\\TDiffG PX2 CSpecL PC3.Shader.Gbx" &&
        specularCube != nullptr) {
        materials_.modes[materialIndex] = 13;
    }
    if (material.shaderPath ==
                "Techno\\Media\\Shader\\TDiffG PX2 CSpecL Trans PC3.Shader.Gbx" &&
        specularCube != nullptr) {
        materials_.modes[materialIndex] = 15;
    }
    if (material.shaderPath ==
                "Techno\\Media\\Shader\\TDiffG_SelfI CSpecL PC3.Shader.Gbx" &&
        specularCube != nullptr && selfIllum != nullptr) {
        materials_.modes[materialIndex] = 13;
        materials_.selfIllumCSpecL[materialIndex] = true;
    }
    if (material.shaderPath ==
                "Techno\\Media\\Shader\\TDiffG PX2 CSpecL_Pixel PC3.Shader.Gbx" &&
        specularLut != nullptr) {
        materials_.modes[materialIndex] = 14;
    }
    if (material.shaderPath ==
                "Techno\\Media\\Shader\\TDiffG PX2 CSpecL_Pixel TurboRoulette PC3.Shader.Gbx" &&
        color != nullptr && turboMask != nullptr &&
        specularLut != nullptr) {
        materials_.blend2TextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *turboMask, true, options_.textureMipSkipCount);
        materials_.modes[materialIndex] = 34;
    }
    if (IsWorldSpecularMaterialShader(material.shaderPath)) {
        materials_.modes[materialIndex] = 5;
        materials_.projectedSpecular[materialIndex] =
                IsWorldProjectedSpecularMaterialShader(material.shaderPath);
    }
    if (material.shaderPath ==
            "Techno2\\Media\\Shader\\TDiff_Spec_Nrm TOcc CSpecSoft TurboRoulette PC3.Shader.Gbx" ||
        material.shaderPath ==
            "Techno2\\Media\\Shader\\TDiff_Spec_Nrm TLight CSpecSoft TurboRoulette PC3.Shader.Gbx") {
        materials_.modes[materialIndex] = 36;
    }
    if (material.shaderPath ==
            "Techno2\\Media\\Shader\\Tween TDiff_Spec CSpecSoft PC3.Shader.Gbx") {
        materials_.modes[materialIndex] = 37;
    }
    if (material.shaderPath ==
                "Alpine\\Media\\Shader\\AlpineSignsSelfIllumPC0.Shader.Gbx" &&
        selfIllum != nullptr && alpineSignsAnim != nullptr) {
        materials_.blend2TextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *alpineSignsAnim, true, options_.textureMipSkipCount);
        materials_.modes[materialIndex] = 35;
    }
    if (material.shaderPath ==
                "Island\\Media\\Shader\\IslandLightSignsPC0.Shader.Gbx" &&
        selfIllum != nullptr && alpineSignsAnim != nullptr) {
        materials_.blend2TextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *alpineSignsAnim, true, options_.textureMipSkipCount);
        materials_.modes[materialIndex] = 56;
    }
    if (color != nullptr && tunnelEnvmap != nullptr &&
        color->samplerName == "Diffuse" &&
        color->archivedTextureOperation == 17u &&
        tunnelEnvmap->archivedTextureOperation == 2u &&
        material.shaderPath ==
                "Alpine\\Media\\Shader\\AlpineTunnelGlowVolumePC2."
                "Shader.Gbx") {
        materials_.blend2TextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *tunnelEnvmap, true, options_.textureMipSkipCount);
        materials_.modes[materialIndex] = 57;
    }
    if (color != nullptr && color->samplerName == "Diffuse" &&
        color->textureCoordinateIndex.value_or(0u) == 1u &&
        material.shaderPath ==
                "Rally\\Media\\Shader\\RallyTunnelGlowVolumePC2."
                "Shader.Gbx") {
        materials_.modes[materialIndex] = 58;
    }
    if (material.shaderPath ==
            "Techno\\Media\\Shader\\TDiff PX2 PC3.Shader.Gbx") {
        materials_.modes[materialIndex] = 16;
    }
    const bool authoredPreLightMaterial = material.shaderPath ==
            "Techno\\Media\\Shader\\PreLight PC3.Shader.Gbx";
    const bool authoredPreLightAnimation = material.shaderPath ==
            "Techno\\Media\\Shader\\PreLightAnim PC3.Shader.Gbx";
    bool authoredCloudMaterial = false;
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    authoredCloudMaterial = AuthoredTSelfI::Supports(material);
#endif
    if (authoredPreLightMaterial) materials_.modes[materialIndex] = 39;
    if (authoredPreLightMaterial || authoredPreLightAnimation || authoredCloudMaterial) {
        const auto index = materials_.textureIndices[materialIndex];
        if (color != nullptr && color->samplerName == "Diffuse" && index >= 0 &&
                !textures_[static_cast<std::size_t>(index)].cube) {
            const VkFormat format =
                    gpu_->ImageOf(textures_[static_cast<std::size_t>(index)].name).Desc().format;
            if (format == VK_FORMAT_BC1_RGBA_UNORM_BLOCK || format == VK_FORMAT_BC2_UNORM_BLOCK ||
                    format == VK_FORMAT_BC3_UNORM_BLOCK) {
                // DDS_ImportFromBuffer (008793c0) calls DDS_InvertY before
                // GPU upload. Keep the legacy resource for other passes;
                // authored main-camera programs consume unmodified UVs.
                materials_.nativeDiffuseTextureIndices[materialIndex] =
                        UploadBitmapResource(materials, *color, true, options_.textureMipSkipCount, true);
            }
        }
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
        if (materials_.nativeDiffuseTextureIndices[materialIndex] >= 0 &&
                AuthoredPreLight::Supports(material)) {
            LoadAuthoredCommon(materials);
            const auto &pass = material.shaderPasses.front();
            const auto key = std::to_string(pass.vertexProgram.source.size()) + ":" +
                    pass.vertexProgram.source + pass.pixelProgram.source;
            const auto [cached, inserted] = materials.authoredPreLightCache.try_emplace(key);
            if (inserted) {
                std::string diagnostic;
                cached->second = AuthoredPreLight::Create(*gpu_, material,
                        materials.authoredCommon[0], materials.authoredCommon[1], &diagnostic);
                if (!cached->second)
                    std::fprintf(stderr, "Authored PreLight fallback: %s\n", diagnostic.c_str());
            }
            // The collector already emits a classic ordered draw for
            // authored passes. Batching is not a shader specialization.
            materials_.authoredPreLight[materialIndex] = cached->second;
        }
        if (authoredCloudMaterial && materials_.cloudUvCaches[materialIndex].Value() &&
                materials_.nativeDiffuseTextureIndices[materialIndex] >= 0 && sceneTextures_.nativeCloudTexture != 0u &&
                !NativeWorldSkipsPlainSampler(material.shaderPasses.size(), cloudFileGenKind_) &&
                materials.upload.moodCloudBitmap && materials.upload.moodCloudBitmap->archivedFlags54 && material.bitmaps[0].archivedFlags54 &&
                (material.bitmaps[0].archivedSamplerFlags & 0x80u) == 0u &&
                (material.bitmaps[1].archivedSamplerFlags & 0x80u) == 0u) {
            LoadAuthoredCommon(materials);
            const auto &pass = material.shaderPasses.front();
            const auto key = std::to_string(pass.vertexProgram.source.size()) + ":" +
                    pass.vertexProgram.source + pass.pixelProgram.source;
            const auto [cached, inserted] = materials.authoredTSelfICache.try_emplace(key);
            if (inserted) {
                std::string diagnostic;
                cached->second = AuthoredTSelfI::Create(*gpu_, material, materials.authoredCommon[0], materials.authoredCommon[1], &diagnostic);
                if (!cached->second)
                    std::fprintf(stderr, "Authored TSelfI fallback: %s\n", diagnostic.c_str());
            }
            materials_.authoredTSelfI[materialIndex] = cached->second;
            if (cached->second) {
                float maximumAnisotropy = 1.0f;
                const bool anisotropySupported = gpu_->GetDevice().Capabilities().samplerAnisotropy;
                if (anisotropySupported) maximumAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
                auto &samplers = materials_.authoredTSelfISamplers[materialIndex];
                for (std::size_t slot = 0; slot < samplers.size(); ++slot) {
                    const auto &bitmap = material.bitmaps[slot];
                    // Stage/address flags stay with the material, while
                    // automatic filtering/addressing use the mood replacement.
                    const auto state = NativeWorldSampler(bitmap.archivedSamplerFlags,
                            slot == 0 ? bitmap.archivedFlags4c : materials.upload.moodCloudBitmap->archivedFlags4c,
                            slot == 0 ? bitmap.archivedFlags50 : materials.upload.moodCloudBitmap->archivedFlags50,
                            slot == 0 ? *bitmap.archivedFlags54 : *materials.upload.moodCloudBitmap->archivedFlags54,
                            bitmap.archivedMipMapLodBias,
                            slot == 0 ? bitmap.archivedBitmapMipMapLodBias : materials.upload.moodCloudBitmap->archivedBitmapMipMapLodBias,
                            bitmap.archivedSamplerBorderColor,
                            NativeWorldMaximumFiltering(materials.upload.systemDisplay.anisotropicFilterQuality));
                    samplers[slot] = SharedWorldSampler(state, anisotropySupported,
                            static_cast<float>(options_.anisotropicSampleCount), maximumAnisotropy);
                }
            }
        }
        if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
            std::fprintf(stderr, "authored-prelight-material material=%zu supported=%d ready=%d passes=%zu\n",
                    materialIndex, AuthoredPreLight::Supports(material),
                    materials_.authoredPreLight[materialIndex] != nullptr, material.shaderPasses.size());
        if (materials_.nativeDiffuseTextureIndices[materialIndex] >= 0 &&
                (!authoredCloudMaterial || materials_.authoredTSelfI[materialIndex])) {
            materials_.authoredWorld[materialIndex] = RetainedBasePass(materials, material);
            if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
                std::fprintf(stderr, "authored-world-material material=%zu ready=%d path=%s\n",
                        materialIndex, materials_.authoredWorld[materialIndex] != nullptr,
                        material.sourcePath.c_str());
        }
#endif
    }
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    PrepareFixedFunctionPass(materials, materialIndex);
    PrepareAuthoredWorldPass(materials, materialIndex);
#endif
    if (color != nullptr && material.shaderPath ==
                "Clouds\\Media\\Shader\\CloudsPC2.Shader.Gbx") {
        materials_.modes[materialIndex] = 60;
    }
    if (color != nullptr &&
        material.sourcePath.find("BayShopsSigns") != std::string::npos &&
        material.shaderPath ==
                "Techno\\Media\\Shader\\PreLightAnim PC3.Shader.Gbx") {
        materials_.modes[materialIndex] = 54;
    }
    if (color != nullptr && material.shaderPath ==
                "Techno\\Media\\Shader\\TDiff TSelfI PX2 PC3.Shader.Gbx") {
        materials_.modes[materialIndex] = 46;
    }
    if (color != nullptr && material.shaderPath ==
                "Techno\\Media\\Shader\\TSelfI PX2 PC3.Shader.Gbx") {
        materials_.modes[materialIndex] = 47;
    }
    if (color != nullptr && color->generatedUv == 0x000f9004u &&
        material.shaderPath ==
                "Techno\\Media\\Shader\\PDiff PX2 PC3.Shader.Gbx") {
        materials_.modes[materialIndex] = 48;
    }
    if (color != nullptr && normal != nullptr && specular != nullptr &&
        occlusion != nullptr && preLight != nullptr &&
        fresnel != nullptr && reflection != nullptr &&
        material.shaderPath ==
                "Techno2\\Media\\Shader\\TDiff_Occ TSpec_Nrm "
                "CSpecSoft PC3.Shader.Gbx") {
        materials_.modes[materialIndex] = 52;
    }
    if (color != nullptr && normal != nullptr && specular != nullptr &&
        lighting != nullptr && preLight != nullptr &&
        fresnel != nullptr && reflection != nullptr &&
        IsWorldSeparateSpecularRgbMaterialShader(material.shaderPath)) {
        materials_.modes[materialIndex] = 61;
    }
    if (color != nullptr && color->generatedUv == 0x000f9004u &&
        normal != nullptr && specular != nullptr && preLight != nullptr &&
        fresnel != nullptr && reflection != nullptr &&
        material.shaderPath ==
                "Techno2\\Media\\Shader\\PDiff_Spec_Nrm CSpecSoft "
                "PC3.Shader.Gbx") {
        materials_.modes[materialIndex] = 53;
    }
    if (specular != nullptr && fresnel != nullptr &&
        reflection != nullptr &&
        (material.shaderPath ==
                "Island\\Media\\Shader\\IslandWindowsMipPC3.Shader.Gbx" ||
         // The night mood's shader runs the same IslandWindows programs.
         material.shaderPath ==
                "Island\\Media\\Shader\\IslandWindowsMipNightPC3.Shader.Gbx")) {
        materials_.modes[materialIndex] = 55;
    }
    if (color != nullptr && color->generatedUv == 0x000f9004u &&
        normal != nullptr && specular != nullptr && preLight != nullptr &&
        occlusion == nullptr && lighting == nullptr &&
        fresnel != nullptr && reflection != nullptr &&
        IsWorldProjectedRgbMaterialShader(material.shaderPath)) {
        materials_.modes[materialIndex] = 62;
    }
    if (color != nullptr && blend2 != nullptr && blendMask != nullptr &&
        preLight != nullptr &&
        color->generatedUv == 0x000f9004u &&
        blend2->generatedUv == 0x000f9004u &&
        blendMask->generatedUv == 0x000f9004u &&
        ((occlusion != nullptr && material.shaderPath ==
                "Techno2\\Media\\Shader\\SoilGen21 PC3.Shader.Gbx") ||
         // The NoOcc shader runs the same programs without an Occlusion
         // bitmap (TerrainModifier grass).
         material.shaderPath ==
                "Techno2\\Media\\Shader\\SoilGen21NoOcc PC3.Shader.Gbx")) {
        materials_.modes[materialIndex] = 49;
    }
    if (soil != nullptr && occlusion != nullptr && preLight != nullptr &&
        material.shaderPath ==
                "Techno2\\Media\\Shader\\SoilFix PC3.Shader.Gbx") {
        materials_.textureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *soil, true, options_.textureMipSkipCount);
        materials_.modes[materialIndex] = 50;
    }
    if (color != nullptr && blend2 != nullptr && blendMask != nullptr &&
        soilFix != nullptr && occlusion != nullptr &&
        preLight != nullptr && color->generatedUv == 0x000f9004u &&
        blend2->generatedUv == 0x000f9004u &&
        blendMask->generatedUv == 0x000f9004u &&
        material.shaderPath ==
                "Techno2\\Media\\Shader\\SoilFixToGen21 PC3.Shader.Gbx") {
        materials_.stripeTextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *soilFix, true, options_.textureMipSkipCount);
        materials_.modes[materialIndex] = 51;
    }
    if (material.shaderPath ==
                "Island\\Media\\Shader\\IslandBeachFoamPC3.Shader.Gbx" &&
        foam1 != nullptr && foam2 != nullptr && foam3 != nullptr &&
        foamClouds != nullptr &&
        foam1->archivedTextureOperation == 0u &&
        foam3->archivedTextureOperation == 3u &&
        foam2->archivedTextureOperation == 1u &&
        foamClouds->archivedTextureOperation == 2u) {
        const auto vertexColor = std::find_if(
                material.bitmaps.begin(), material.bitmaps.end(),
                [](const auto &bitmap) {
                    return bitmap.samplerName == "VertexColor";
                });
        if (vertexColor != material.bitmaps.end() &&
            vertexColor->archivedTextureOperation == 0x801u) {
            materials_.textureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                    *foam1, true, options_.textureMipSkipCount);
            materials_.blend2TextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                    *foam3, true, options_.textureMipSkipCount);
            materials_.blendMaskTextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                    *foam2, true, options_.textureMipSkipCount);
            materials_.stripeTextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                    *foamClouds, true, options_.textureMipSkipCount);
            materials_.modes[materialIndex] = 40;
        }
    }
    const bool exactYachtAlphaProgram = std::any_of(
            material.shaderPasses.begin(), material.shaderPasses.end(),
            [](const sandbox::PhysicsSandboxShaderPass &pass) {
                return pass.pixelProgram.sourcePath ==
                        "Techno\\Media\\Text\\PHLSL\\"
                        "DiffG X2 Spec FCOut Trans PC3.PHlsl.Txt";
            });
    if (exactYachtAlphaProgram && color != nullptr &&
        reflection != nullptr && specular != nullptr &&
        fresnel != nullptr) {
        // Bay's window permutation names a generated specular lobe cube
        // Specular; the yachts bind an authored cube there.
        const bool generatedLobe = specular->fileGenKind && *specular->fileGenKind == 0x11u;
        materials_.paraSphereTextureIndices[materialIndex] = generatedLobe
                ? UploadGeneratedSpecularCube(materials, *specular)
                : UploadMaterialBitmap(materials, *specular, false, options_.textureMipSkipCount);
        materials_.sunSpaceParaSphere[materialIndex] = generatedLobe;
        materials_.modes[materialIndex] = 41;
    }
    const bool exactYachtProgram = std::any_of(
            material.shaderPasses.begin(), material.shaderPasses.end(),
            [](const sandbox::PhysicsSandboxShaderPass &pass) {
                return pass.pixelProgram.sourcePath ==
                        "Techno\\Media\\Text\\PHLSL\\"
                        "DiffG X2 CSpecL FCOut PC3.PHlsl.Txt";
            });
    if (exactYachtProgram && color != nullptr &&
        reflection != nullptr && specular != nullptr &&
        fresnel != nullptr) {
        materials_.modes[materialIndex] = 42;
    }
    if ((material.shaderPath ==
                 "Island\\Media\\Shader\\IslandSkyPC1.Shader.Gbx" ||
         material.shaderPath ==
                 "Techno\\Media\\Shader\\SkyPC0.Shader.Gbx") &&
        foamClouds != nullptr && panorama != nullptr &&
        foamClouds->archivedTextureOperation == 0u &&
        panorama->archivedTextureOperation == 4u) {
        materials_.textureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *foamClouds, true, options_.textureMipSkipCount);
        materials_.blend2TextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *panorama, true, options_.textureMipSkipCount);
        if (foamClouds->textureCoordinateTransform) {
            materials_.skyCloudTransforms[materialIndex] =
                    *foamClouds->textureCoordinateTransform;
        }
        materials_.modes[materialIndex] = 43;
        mood_.hasNativeSkyMaterial = true;
        for (const auto &function : material.shaderUvFunctions) {
            const auto action = NativeShaderUvSelectType4(
                    function.hasLayerBinding, function.layerName, "Clouds",
                    function.decoded, function.signalFlags, function.inputId);
            if (action == NativeShaderUvSelectionAction::Ignore) continue;
            materials_.skyCloudFunctions[materialIndex].reset();
            if (action == NativeShaderUvSelectionAction::Invalidate) continue;
            materials_.skyCloudFunctions[materialIndex] = NativeShaderUvType4Parameters{
                    function.base, function.velocity, function.scale,
                    function.period, function.signalFlags};
        }
    }
    if (material.shaderPath ==
                "Island\\Media\\Shader\\IslandTrafficLightPC1.Shader.Gbx" &&
        trafficDiffuse != nullptr && foamClouds != nullptr &&
        glow != nullptr &&
        trafficDiffuse->archivedTextureOperation == 1u &&
        foamClouds->archivedTextureOperation == 2u &&
        glow->archivedTextureOperation == 3u) {
        materials_.textureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *trafficDiffuse, true, options_.textureMipSkipCount);
        materials_.blendMaskTextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *glow, true, options_.textureMipSkipCount);
        materials_.modes[materialIndex] = 44;
    }
    if (material.shaderPath ==
                "Speed\\Media\\Shader\\SpeedAnimatedTrafficLight.Shader.Gbx" &&
        trafficDiffuse != nullptr && envmap != nullptr && glow != nullptr &&
        trafficDiffuse->archivedTextureOperation == 1u &&
        envmap->archivedTextureOperation == 2u &&
        glow->archivedTextureOperation == 3u) {
        materials_.textureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *trafficDiffuse, true, options_.textureMipSkipCount);
        materials_.blend2TextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *envmap, true, options_.textureMipSkipCount);
        materials_.blendMaskTextureIndices[materialIndex] = UploadMaterialBitmap(materials, 
                *glow, true, options_.textureMipSkipCount);
        materials_.modes[materialIndex] = 45;
    }
    if (material.shaderPath ==
            "Techno\\Media\\Shader\\TDiff PX2 Trans NormY PC3.Shader.Gbx") {
        materials_.modes[materialIndex] = 38;
    }
    if (NativeIndexedWorldOutputAlphaShader(material.shaderPath) &&
        material.shaderPath != "Techno\\Media\\Shader\\TDiffG PX2 CSpecL Trans PC3.Shader.Gbx") {
        materials_.modes[materialIndex] = 17;
    }
    if (material.shaderPath ==
            "Techno\\Media\\Shader\\PDiff PDiff PA PX2 PC3.Shader.Gbx") {
        materials_.modes[materialIndex] = 18;
    }
    if (material.shaderPath ==
            "Techno\\Media\\Shader\\PDiff PDiff PA TDiffA PX2 PC3.Shader.Gbx") {
        materials_.modes[materialIndex] = 19;
    }
    if (material.shaderPath ==
                "Techno\\Media\\Shader\\SeaTransPC3.Shader.Gbx" &&
        waterReflect != nullptr && waterRefract != nullptr &&
        normal != nullptr && fresnel != nullptr) {
        materials_.modes[materialIndex] = 20;
        const auto setWaterSize = [&](const auto *bitmap) {
            if (bitmap->fileGenKind && *bitmap->fileGenKind == 5u &&
                bitmap->fileGenIntegerParameters.size() >= 2u) {
                water_.requestedWaterTargetWidth = std::max(
                        water_.requestedWaterTargetWidth,
                        static_cast<int>(
                                bitmap->fileGenIntegerParameters[0]));
                water_.requestedWaterTargetHeight = std::max(
                        water_.requestedWaterTargetHeight,
                        static_cast<int>(
                                bitmap->fileGenIntegerParameters[1]));
            }
        };
        setWaterSize(waterReflect);
        setWaterSize(waterRefract);
    }
    if (material.shaderPath ==
                "Techno\\Media\\Shader\\SeaTransMultiY_PC3.Shader.Gbx" &&
        waterReflect != nullptr && waterRefract != nullptr &&
        normal != nullptr && fresnel != nullptr) {
        materials_.modes[materialIndex] = 30;
        const auto setWaterSize = [&](const auto *bitmap) {
            if (bitmap->fileGenKind && *bitmap->fileGenKind == 5u &&
                bitmap->fileGenIntegerParameters.size() >= 2u) {
                water_.requestedWaterTargetWidth = std::max(
                        water_.requestedWaterTargetWidth,
                        static_cast<int>(
                                bitmap->fileGenIntegerParameters[0]));
                water_.requestedWaterTargetHeight = std::max(
                        water_.requestedWaterTargetHeight,
                        static_cast<int>(
                                bitmap->fileGenIntegerParameters[1]));
            }
        };
        setWaterSize(waterReflect);
        setWaterSize(waterRefract);
    }
    if (material.shaderPath ==
                "Rally\\Media\\Shader\\RallyWarpLakePC3.Shader.Gbx" &&
        lakeRenderEnvironment != nullptr) {
        materials_.modes[materialIndex] = 33;
        if (lakeRenderEnvironment->fileGenKind &&
            *lakeRenderEnvironment->fileGenKind == 5u &&
            lakeRenderEnvironment->fileGenIntegerParameters.size() >= 2u) {
            water_.requestedWaterTargetWidth = std::max(
                    water_.requestedWaterTargetWidth,
                    static_cast<int>(lakeRenderEnvironment
                                             ->fileGenIntegerParameters[0]));
            water_.requestedWaterTargetHeight = std::max(
                    water_.requestedWaterTargetHeight,
                    static_cast<int>(lakeRenderEnvironment
                                             ->fileGenIntegerParameters[1]));
        }
    }
    if (IsVehicleDetailsMaterialShader(material.shaderPath)) {
        materials_.modes[materialIndex] = 6;
    } else if (material.shaderPath ==
            "Vehicles\\Media\\Shader\\SportCarSkinPC3.Shader.Gbx") {
        materials_.modes[materialIndex] = 7;
        // NewApplyGeomSkin replaces the Skin material's Diffuse bitmap
        // for every environment, not only Stadium's named material.
        materials_.usesVehicleSkin[materialIndex] = true;
    } else if (material.shaderPath ==
            "Vehicles\\Media\\Shader\\SportCarGlassPC3.Shader.Gbx") {
        materials_.modes[materialIndex] = 8;
    } else if (skyGradient != nullptr && skyHorizon != nullptr &&
               sceneTextures_.skyColorTexture != 0u &&
               materials_.skyHorizonTextureIndices[materialIndex] >= 0 &&
               material.shaderPath ==
                       "Sky\\Media\\Shader\\SkyDayPC2.Shader.Gbx") {
        // CMotionWeather replaces GradientV with the active mood's
        // SkyColor image before the native sky corpus is rendered.
        materials_.modes[materialIndex] = 9;
        mood_.hasNativeSkyMaterial = true;
        // The captured GradientV and HorizonClouds descriptors both use
        // D3D clamp/clamp. UploadBitmap otherwise retains the world
        // texture default (wrap), which changes samples on the authored
        // zero TEXCOORD1 channel and at the dome's vertical endpoints.
        gpu_->Sampling(sceneTextures_.skyColorTexture).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(sceneTextures_.skyColorTexture).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        const std::int32_t horizonIndex =
                materials_.skyHorizonTextureIndices[materialIndex];
        gpu_->Sampling(textures_[static_cast<std::size_t>(
                              horizonIndex)].name).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(textures_[static_cast<std::size_t>(
                              horizonIndex)].name).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (RenderDiagnostics::Get().diagnostics) {
            const auto &transform =
                    materials_.skyGradientTransforms[materialIndex];
            std::fprintf(stderr,
                         "native sky material index=%zu transform="
                         "%g,%g,%g,%g,%g,%g\n",
                         materialIndex, transform[0], transform[1],
                         transform[2], transform[3], transform[4],
                         transform[5]);
        }
    }
    const auto effectiveApply = NativeWorldEffectiveShaderApplyField(
            material.shaderApplyField, materials.outputAlphaEligibility,
            materials.outputAlphaBitmap != nullptr ? materials.outputAlphaBitmap->archivedFlags54
                                         : std::nullopt);
    materials_.effectiveShaderApplyFields[materialIndex] = effectiveApply;
    if (CACHED_GETENV("FOREVERVIEWER_TRACE_OPACITY_NORMALIZATION") != nullptr) {
        std::fprintf(stderr,
                "native-opacity-material material=%zu raw=%08x effective=%08x "
                "known=%d eligible=%d flags54=%08x flags54-known=%d bitmap=%s\n",
                materialIndex, material.shaderApplyField,
                effectiveApply.value_or(material.shaderApplyField),
                effectiveApply.has_value(), materials.outputAlphaEligibility
                        ? (*materials.outputAlphaEligibility ? 1 : 0) : -1,
                materials.outputAlphaBitmap != nullptr
                        ? materials.outputAlphaBitmap->archivedFlags54.value_or(0u) : 0u,
                materials.outputAlphaBitmap != nullptr && materials.outputAlphaBitmap->archivedFlags54.has_value(),
                materials.outputAlphaBitmap != nullptr ? materials.outputAlphaBitmap->sourcePath.c_str() : "");
    }
    // Normalize only after replacement images and their selected mips have
    // been resolved. The raw scene field remains the authored archive value.
    const auto effectiveRequirements = NativeWorldPreparedShaderRequirements(
            material, materials.outputAlphaEligibility);
    materials_.preparedShaderRequirements[materialIndex] = effectiveRequirements;
    // Undirty applies the same requirement/pass rule to sky and world shaders.
    materials_.doubleSided[materialIndex] = NativeWorldDisablesFaceCulling(
            effectiveRequirements.value_or(material.shaderRequirementFlags),
            material.shaderPasses.empty()
                    ? 0u : material.shaderPasses.front().renderState);
    auto shadowShader = NativeShadowShaderForMaterial(
            material, effectiveRequirements, materials.outputAlphaEligibility);
    if (shadowShader.kind == NativeShadowShaderKind::Alpha && materials.shadowBitmap) {
        // The forced shader samples source slot zero with unchanged UV0.
        // DDS_ImportFromBuffer owns compressed-row inversion, including
        // the partial mip tails that a vertex-side V flip cannot match.
        materials.shadowTextureIndex = UploadBitmapResource(materials, 
                *materials.shadowBitmap, false, options_.textureMipSkipCount, true);
    }
    if (shadowShader.kind == NativeShadowShaderKind::Alpha &&
        (!effectiveApply || materials.shadowTextureIndex < 0 || !materials.shadowBitmap ||
         textures_[static_cast<std::size_t>(materials.shadowTextureIndex)].cube ||
         !materials.shadowBitmap->archivedFlags54 || (materials.shadowBitmap->archivedSamplerFlags & 0x80u) != 0u)) {
        // Unresolved resources and per-tree LOD producers remain unknown.
        shadowShader = {};
    }
    materials_.shadowShaders[materialIndex] = shadowShader;
    materials_.shadowTextureIndices[materialIndex] = materials.shadowTextureIndex;
    const auto classicBindings = NativeWorldClassicSamplerBindings(materials_.modes[materialIndex]);
    for (std::size_t slot = 0u; slot < classicBindings.size(); ++slot) {
        if (classicBindings[slot].samplerName.empty()) continue;
        const auto bitmap = std::find_if(material.bitmaps.begin(), material.bitmaps.end(),
                [&](const auto &value) { return value.samplerName == classicBindings[slot].samplerName; });
        if (bitmap == material.bitmaps.end() || !bitmap->archivedFlags54 ||
            (bitmap->archivedSamplerFlags & 0x80u) != 0u) continue;
        // Keep shared texture defaults intact; tree-dependent LOD remains
        // on the existing path until its per-draw producer is available.
        const auto state = NativeWorldSampler(bitmap->archivedSamplerFlags,
                bitmap->archivedFlags4c, bitmap->archivedFlags50, *bitmap->archivedFlags54,
                bitmap->archivedMipMapLodBias, bitmap->archivedBitmapMipMapLodBias,
                bitmap->archivedSamplerBorderColor,
                NativeWorldMaximumFiltering(materials.upload.systemDisplay.anisotropicFilterQuality));
        float maximumAnisotropy = 1.0f;
        const bool anisotropySupported = gpu_->GetDevice().Capabilities().samplerAnisotropy;
        if (anisotropySupported) maximumAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
        auto &sampler = materials_.classicSamplers[materialIndex][slot];
        sampler = SharedWorldSampler(state, anisotropySupported,
                static_cast<float>(options_.anisotropicSampleCount), maximumAnisotropy);
    }
    const auto surfaceBindings = NativeWorldSurfaceSamplerBindings(materials_.modes[materialIndex]);
    for (std::size_t slot = 0; slot < surfaceBindings.size(); ++slot) {
        const auto &binding = surfaceBindings[slot];
        if (binding.samplerName.empty()) continue;
        const auto bitmap = std::find_if(material.bitmaps.begin(), material.bitmaps.end(),
                [&](const auto &value) { return value.samplerName == binding.samplerName; });
        if (bitmap == material.bitmaps.end() || !bitmap->archivedFlags54 ||
            (bitmap->archivedSamplerFlags & 0x80u) != 0u) continue;
        const auto state = NativeWorldSampler(bitmap->archivedSamplerFlags,
                bitmap->archivedFlags4c, bitmap->archivedFlags50, *bitmap->archivedFlags54,
                bitmap->archivedMipMapLodBias, bitmap->archivedBitmapMipMapLodBias,
                bitmap->archivedSamplerBorderColor,
                NativeWorldMaximumFiltering(materials.upload.systemDisplay.anisotropicFilterQuality));
        float maximum = 1;
        const bool anisotropy = gpu_->GetDevice().Capabilities().samplerAnisotropy;
        if (anisotropy) maximum = gpu_->GetDevice().Capabilities().maxAnisotropy;
        const vk::SamplerDesc sampler = SharedWorldSampler(state, anisotropy,
                static_cast<float>(options_.anisotropicSampleCount), maximum);
        materials_.surfaceSamplers[materialIndex][slot] = sampler;
        if (CACHED_GETENV("FOREVERVIEWER_TRACE_SURFACE_SAMPLERS") != nullptr) {
            std::fprintf(stderr, "surface-sampler material=%zu mode=%d unit=%u name=%s "
                    "filter=%u mip=%u aniso=%g bias=%g minlod=%g vkfilter=%d,%d mipmap=%d wrap=%d,%d\n",
                    materialIndex, materials_.modes[materialIndex], binding.textureUnit,
                    bitmap->samplerName.c_str(), state.filtering, state.mipFiltering,
                    sampler.anisotropy, sampler.lodBias, sampler.minLod, sampler.minFilter, sampler.magFilter,
                    sampler.mipmaps ? sampler.mipmap : -1, sampler.addressU, sampler.addressV);
        }
    }
    const auto waterBindings = NativeWorldWaterSamplerBindings(materials_.modes[materialIndex]);
    for (std::size_t slot = 0u; slot < waterBindings.size(); ++slot) {
        if (waterBindings[slot].samplerName.empty()) continue;
        const auto bitmap = std::find_if(material.bitmaps.begin(), material.bitmaps.end(),
                [&](const auto &value) { return value.samplerName == waterBindings[slot].samplerName; });
        if (bitmap == material.bitmaps.end() || !bitmap->archivedFlags54 ||
            (bitmap->archivedSamplerFlags & 0x80u) != 0u) continue;
        const auto state = NativeWorldSampler(bitmap->archivedSamplerFlags,
                bitmap->archivedFlags4c, bitmap->archivedFlags50, *bitmap->archivedFlags54,
                bitmap->archivedMipMapLodBias, bitmap->archivedBitmapMipMapLodBias,
                bitmap->archivedSamplerBorderColor,
                NativeWorldMaximumFiltering(materials.upload.systemDisplay.anisotropicFilterQuality));
        float maximumAnisotropy = 1.0f;
        const bool anisotropySupported = gpu_->GetDevice().Capabilities().samplerAnisotropy;
        if (anisotropySupported) maximumAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
        auto &sampler = materials_.waterSamplers[materialIndex][slot];
        sampler = SharedWorldSampler(state, anisotropySupported,
                static_cast<float>(options_.anisotropicSampleCount), maximumAnisotropy);
    }
    if (shadowShader.kind == NativeShadowShaderKind::Alpha) {
        const auto samplerState = NativeWorldSampler(
                materials.shadowBitmap->archivedSamplerFlags, materials.shadowBitmap->archivedFlags4c,
                materials.shadowBitmap->archivedFlags50, *materials.shadowBitmap->archivedFlags54,
                materials.shadowBitmap->archivedMipMapLodBias, materials.shadowBitmap->archivedBitmapMipMapLodBias,
                materials.shadowBitmap->archivedSamplerBorderColor,
                NativeWorldMaximumFiltering(materials.upload.systemDisplay.anisotropicFilterQuality));
        float maximumAnisotropy = 1.0f;
        const bool anisotropySupported = gpu_->GetDevice().Capabilities().samplerAnisotropy;
        if (anisotropySupported) maximumAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
        materials_.shadowSamplers[materialIndex] = SharedWorldSampler(samplerState,
                anisotropySupported, static_cast<float>(options_.anisotropicSampleCount), maximumAnisotropy);
    }
    // FogRender binds the output-alpha bitmap with the replacement
    // shader's bitmap-default sampler, not the original diffuse sampler.
    if ((effectiveRequirements.value_or(material.shaderRequirementFlags) & 0x80u) != 0u &&
            materials.outputAlphaBitmap && materials.outputAlphaBitmap->archivedFlags54) {
        const auto index = UploadBitmapResource(materials, *materials.outputAlphaBitmap, false, options_.textureMipSkipCount, true);
        if (index >= 0 && !textures_[index].cube &&
                textures_[index].nativeBlendFromOpacityEligible.value_or(false)) {
            materials_.waterFogAlphaTextureIndices[materialIndex] = index;
            const auto state = NativeWorldSampler(1u, materials.outputAlphaBitmap->archivedFlags4c,
                    materials.outputAlphaBitmap->archivedFlags50, *materials.outputAlphaBitmap->archivedFlags54,
                    0.0f, materials.outputAlphaBitmap->archivedBitmapMipMapLodBias,
                    0u,
                    NativeWorldMaximumFiltering(materials.upload.systemDisplay.anisotropicFilterQuality));
            float maximumAnisotropy = 1.0f;
            const bool supported = gpu_->GetDevice().Capabilities().samplerAnisotropy;
            if (supported) maximumAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
            auto &sampler = materials_.waterFogAlphaSamplers[materialIndex];
            sampler = SharedWorldSampler(state, supported,
                    static_cast<float>(options_.anisotropicSampleCount), maximumAnisotropy);
        }
    }
    const bool indexedOpacity = NativeIndexedWorldOpacityShader(material.shaderPath) &&
            (material.shaderApplyField & 0x400000u) != 0u &&
            effectiveRequirements && NativeWorldMainDelayedBufferForRequirementFlags(
                    *effectiveRequirements) == NativeWorldMainDelayedBuffer::Distance424;
    const bool fixedFunctionAdditive = NativeFixedFunctionWorldAdditiveShader(material.shaderPath) &&
            (materials_.modes[materialIndex] == 21 || materials_.modes[materialIndex] == 35 ||
             materials_.modes[materialIndex] == 40 || materials_.modes[materialIndex] == 56 ||
             materials_.modes[materialIndex] == 59) &&
            material.shaderPasses.empty() &&
            effectiveRequirements &&
            NativeWorldMainDelayedBufferForRequirementFlags(
                    *effectiveRequirements) == NativeWorldMainDelayedBuffer::Distance424;
    // Admit the implemented SkyDay program only in its proved custom
    // phase. Other special programs/phases still need their own bindings.
    const bool specialSky = NativeIndexedWorldSpecialShader(material.shaderPath) &&
            materials_.modes[materialIndex] == 9 && effectiveRequirements &&
            NativeSpecialShaderDelayedPhase(*effectiveRequirements) ==
                    NativeSpecialShaderPhase::BeforeOutputAlpha412;
    if ((NativeWorldSpriteShader(material.shaderPath) ||
         ((NativeIndexedWorldOutputAlphaShader(material.shaderPath) || indexedOpacity || fixedFunctionAdditive || specialSky) &&
          effectiveApply.has_value())) &&
            material.shaderPassesComplete &&
            (material.shaderPasses.size() == 1u || fixedFunctionAdditive) &&
            effectiveRequirements &&
            (specialSky || NativeWorldMainDelayedBufferForRequirementFlags(*effectiveRequirements) ==
                    NativeWorldMainDelayedBuffer::OutputAlpha415 ||
             ((indexedOpacity || fixedFunctionAdditive) && NativeWorldMainDelayedBufferForRequirementFlags(
                    *effectiveRequirements) == NativeWorldMainDelayedBuffer::Distance424))) {
        const auto outputAlpha = NativeWorldOutputAlphaAvailable(material, effectiveRequirements);
        if (outputAlpha) {
            NativeWorldRenderStateInput input;
            input.effectiveRequirementFlags = *effectiveRequirements;
            input.shaderApplyField = effectiveApply.value_or(material.shaderApplyField);
            input.provenOutputAlphaAvailable = *outputAlpha;
            input.viewportShadowQuality = materials.upload.systemDisplay.shadowQuality;
            // Undirty creates its default SPassDesc even when the
            // fixed-function shader has no archived programmable pass.
            if (!material.shaderPasses.empty()) {
                input.passRenderState = material.shaderPasses.front().renderState;
                input.passRenderStateAvailable = true;
            }
            const auto state = NativeWorldAutomaticRenderState(input);
            if (state.IsSupported()) materials_.nativeWorldStates[materialIndex] = state;
        }
    }
    // A material with no shader and no texture is drawn by the fixed-function
    // pipeline: the native emulation lights each vertex with the scene's
    // ambient and directional light alone (RallyWarpShadowCaster).
    if (materials_.modes[materialIndex] == 0 && material.shaderPasses.empty() &&
        material.bitmaps.empty() && !material.water) {
        materials_.modes[materialIndex] = 65;
    }
    WriteAuthoredInventory(materials, materialIndex);
    return true;
}

bool Renderer::UploadSceneMaterials(SceneUpload &upload) {
    MaterialUpload materials{upload};
    materials_.textureIndices.assign(scene_->materials.size(), -1);
    materials_.nativeDiffuseTextureIndices.assign(scene_->materials.size(), -1);
    materials_.authoredPreLight.assign(scene_->materials.size(), nullptr);
    materials_.authoredTSelfI.assign(scene_->materials.size(), nullptr);
    materials_.authoredWorld.assign(scene_->materials.size(), nullptr);
    materials_.authoredFixed.assign(scene_->materials.size(), nullptr);
    materials_.authoredFixedLayers.assign(scene_->materials.size(), {});
    materials_.trafficLightGlows.assign(scene_->materials.size(), std::nullopt);
    materials_.authoredWorldLayers.assign(scene_->materials.size(), {});
    materials_.authoredWorldPrelit.assign(scene_->materials.size(), false);
    materials_.authoredWorldShadow.assign(scene_->materials.size(), nullptr);
    materials_.authoredWorldOwnShadowPass.assign(scene_->materials.size(), nullptr);
    materials_.authoredWorldOwnShadow.assign(scene_->materials.size(), false);
    materials_.authoredWorldUnlit.assign(scene_->materials.size(), {});
    materials_.authoredWorldExtraPasses.assign(scene_->materials.size(), {});
    materials_.authoredWorldProjector.assign(scene_->materials.size(), {});
    materials_.particleAuthoredPasses.assign(scene_->materials.size(), {});
    materials_.particleFixedPasses.assign(scene_->materials.size(), nullptr);
    materials_.particleBitmapBindings.assign(scene_->materials.size(), {});
    options_.particleViewportShadowQuality = upload.systemDisplay.shadowQuality;
    materials_.nativeShaders.assign(scene_->materials.size(), nullptr);
    materials_.nativeWaterTargets.assign(scene_->materials.size(), {});
    water_.targets.reset();
    water_.targetViewportWidth = water_.targetViewportHeight = 0;
    nativeWorldResources_.reset();
    materials_.authoredTSelfISamplers.assign(scene_->materials.size(), {});
    materials_.normalTextureIndices.assign(scene_->materials.size(), -1);
    materials_.specularTextureIndices.assign(scene_->materials.size(), -1);
    materials_.selfIllumTextureIndices.assign(scene_->materials.size(), -1);
    materials_.lightingTextureIndices.assign(scene_->materials.size(), -1);
    materials_.fresnelTextureIndices.assign(scene_->materials.size(), -1);
    materials_.waterFogTextureIndices.assign(scene_->materials.size(), -1);
    materials_.waterFogAlphaTextureIndices.assign(scene_->materials.size(), -1);
    materials_.waterFogAlphaSamplers.assign(scene_->materials.size(), {});
    materials_.reflectionTextureIndices.assign(scene_->materials.size(), -1);
    materials_.paraSphereTextureIndices.assign(scene_->materials.size(), -1);
    materials_.cubeInvHemiTextureIndices.assign(scene_->materials.size(), -1);
    materials_.normalizationCubeTextureIndices.assign(scene_->materials.size(), -1);
    materials_.blend2TextureIndices.assign(scene_->materials.size(), -1);
    materials_.blendMaskTextureIndices.assign(scene_->materials.size(), -1);
    materials_.stripeTextureIndices.assign(scene_->materials.size(), -1);
    materials_.occlusionTextureIndices.assign(scene_->materials.size(), -1);
    materials_.preLightTextureIndices.assign(scene_->materials.size(), -1);
    materials_.preLightUvIndices.assign(scene_->materials.size(), 0);
    materials_.maskTextureIndices.assign(scene_->materials.size(), -1);
    materials_.dirtTextureIndices.assign(scene_->materials.size(), -1);
    materials_.translucentTextureIndices.assign(scene_->materials.size(), -1);
    materials_.skyHorizonTextureIndices.assign(scene_->materials.size(), -1);
    materials_.skyGradientTransforms.assign(
            scene_->materials.size(),
            std::array<float, 6u>{0.0f, 0.0f, 0.0f, 0.00006f,
                                  0.5f, 0.0f});
    materials_.skyCloudTransforms.assign(
            scene_->materials.size(),
            std::array<float, 6u>{1.0f, 0.0f, 0.0f, 1.0f,
                                  0.0f, 0.0f});
    materials_.cloudUvFunctions.assign(scene_->materials.size(), std::nullopt);
    materials_.cloudUvCaches.assign(scene_->materials.size(), {});
    materials_.nativeTunnelReflection.assign(scene_->materials.size(), false);
    materials_.tunnelReflectionXy.assign(scene_->materials.size(), std::nullopt);
    materials_.effectiveShaderApplyFields.assign(scene_->materials.size(), std::nullopt);
    materials_.preparedShaderRequirements.assign(scene_->materials.size(), std::nullopt);
    materials_.shadowShaders.assign(scene_->materials.size(), {});
    materials_.shadowTextureIndices.assign(scene_->materials.size(), -1);
    materials_.shadowSamplers.assign(scene_->materials.size(), {});
    materials_.generatedSpecularSamplers.assign(scene_->materials.size(), {});
    materials_.environmentCubeSamplers.assign(scene_->materials.size(), {});
    materials_.skyCloudFunctions.assign(scene_->materials.size(), {});
    materials_.classicSamplers.assign(scene_->materials.size(), {});
    materials_.surfaceSamplers.assign(scene_->materials.size(), {});
    materials_.waterSamplers.assign(scene_->materials.size(), {});
    materials_.nativeWorldStates.assign(scene_->materials.size(), std::nullopt);
    materials_.usesVisualProjection.assign(scene_->materials.size(), false);
    materials.nativeCloudUvMaterials = std::vector<bool>(scene_->materials.size(), false);
    materials.cloudMaterials = std::vector<bool>(scene_->materials.size(), false);
    for (const auto &instance : scene_->instances)
        if (instance.dynamicCloud && instance.materialIndex < materials.cloudMaterials.size())
            materials.cloudMaterials[instance.materialIndex] = true;
    for (const auto &instance : scene_->instances) {
        if (!instance.visible || instance.meshIndex >= scene_->meshes.size() ||
            instance.materialIndex >= scene_->materials.size()) continue;
        const auto &mesh = scene_->meshes[instance.meshIndex];
        if (mesh.sprite && mesh.spriteRecordStride == 28u &&
            NativeWorldSpriteShader(
                    scene_->materials[instance.materialIndex].shaderPath)) {
            materials.nativeCloudUvMaterials[instance.materialIndex] = true;
        }
        const auto &instanceMaterial = scene_->materials[instance.materialIndex];
        // (Vehicles too: their programs project the clouds from the visual.)
        if (!mesh.sprite && !instance.dynamicCloud &&
            ((NativeMaterialUsesVisualProjection(instanceMaterial, upload.systemDisplay.shaderQuality) &&
              std::any_of(instanceMaterial.bitmaps.begin(), instanceMaterial.bitmaps.end(),
                      [](const auto &bitmap) { return NativeCloudUvSampler(bitmap, "Clouds"); })) ||
             // SpeedAnimatedTrafficLight's fixed-function stage 1 reads its
             // Envmap through the same generator (VPositionToTexCoord1).
             std::any_of(instanceMaterial.bitmaps.begin(), instanceMaterial.bitmaps.end(),
                      [](const auto &bitmap) { return NativeCloudUvSampler(bitmap, "Envmap"); })))
            materials.nativeCloudUvMaterials[instance.materialIndex] = true;
    }
    // Vehicle particles project the clouds too (GrassMarkGround), through
    // the mood's clouds function as the world does.
    for (const auto &model : scene_->vehicleParticleModels)
        for (const auto &type : model.particleTypes) {
            if (type.materialIndex >= scene_->materials.size()) continue;
            const auto &bitmaps = scene_->materials[type.materialIndex].bitmaps;
            if (std::any_of(bitmaps.begin(), bitmaps.end(),
                        [](const auto &bitmap) { return NativeCloudUvSampler(bitmap, "Clouds"); }))
                materials.nativeCloudUvMaterials[type.materialIndex] = true;
        }
    const bool hasShaderUvFunctions = std::any_of(
            materials.nativeCloudUvMaterials.begin(), materials.nativeCloudUvMaterials.end(),
            [](bool selected) { return selected; });
    if (hasShaderUvFunctions || !scene_->vehicleParticleModels.empty()) {
        DecorationMoodSkinRemap moodSkin;
        if (!DecodeDecorationMoodSkinRemapGbx(
                    upload.decorationMoodBytes.data(), upload.decorationMoodBytes.size(),
                    &moodSkin)) {
            if (upload.error != nullptr) *upload.error = "could not decode decoration mood skin binding";
            return false;
        }
        const auto skinReference = std::find_if(
                upload.moodReferences.externalReferences.begin(),
                upload.moodReferences.externalReferences.end(),
                [&moodSkin](const auto &reference) {
                    return reference.nodeIndex == moodSkin.skinReference.Index();
                });
        if (skinReference != upload.moodReferences.externalReferences.end()) {
            std::string skinPath;
            std::shared_ptr<const CPlugFilePack> moodPack;
            ByteBuffer skinBytes;
            std::vector<GameSkinRemapRule> rules;
            const auto extractSkin = [&]() {
                if (moodPack->ExtractPath(skinPath.c_str(), &skinBytes)) return true;
                std::array<char, 2048u> selectedPath{};
                return moodPack->SelectedPathForPlainRef(
                               skinPath.c_str(), selectedPath.data(), selectedPath.size()) &&
                        moodPack->ExtractPath(selectedPath.data(), &skinBytes);
            };
            if (!upload.moodReferences.ResolvePlainPathForReference(
                        upload.decorationMoodPath, *skinReference, &skinPath) ||
                !(moodPack = OpenInstalledPack(
                          upload.files, (*upload.moodEnvironment), (*upload.moodEnvironment))) ||
                !extractSkin() ||
                !DecodeGameSkinRemaps(skinBytes.Data(), skinBytes.Size(),
                                     TMNF_CLASS_CFuncShaderLayerUV,
                                     moodSkin.replacementFolder, &rules)) {
                if (upload.error != nullptr) {
                    *upload.error = "could not decode mood shader-function remaps: skin=" + skinPath +
                            " pack=" + (*upload.moodEnvironment) + ".pak" +
                            " bytes=" + std::to_string(skinBytes.Size());
                }
                return false;
            }
            if (!DecodeGameSkinRemaps(skinBytes.Data(), skinBytes.Size(),
                    TMNF_CLASS_CPlugBitmap, moodSkin.replacementFolder, &materials.moodBitmapRemaps)) {
                if (upload.error != nullptr) *upload.error = "could not decode mood bitmap remaps: " + skinPath;
                return false;
            }
            materials.moodBitmapPack = moodPack;
            for (std::size_t index = 0u; index < scene_->materials.size(); ++index) {
                if (!materials.nativeCloudUvMaterials[index]) continue;
                const auto &material = scene_->materials[index];
                for (const auto &function : material.shaderUvFunctions) {
                    if (materials.remappedUvFunctions.count(function.sourcePath)) continue;
                    auto path = ResolveGameSkinRemapPath(
                            *moodPack, function.sourcePath, rules);
                    // A function the mood does not remap, left undecoded with
                    // its shader (SpeedAnimatedTrafficLight's SpeedCloudsUV):
                    // read from the environment pack by its own path.
                    if (!path && !function.decoded && !function.sourcePath.empty()) {
                        std::array<char, 2048u> selectedPath{};
                        if (moodPack->SelectedPathForPlainRef(
                                    function.sourcePath.c_str(), selectedPath.data(), selectedPath.size()))
                            path = std::string(selectedPath.data());
                    }
                    if (!path) continue;
                    ByteBuffer bytes;
                    std::vector<MaterialRenderShaderUvFunctionDefinition> decoded;
                    if (!moodPack->ExtractPath(path->c_str(), &bytes) ||
                        !DecodeShaderUvFunctionsGbx(
                                bytes.Data(), bytes.Size(), function.sourcePath.c_str(),
                                path->c_str(), &decoded)) {
                        if (upload.error != nullptr) *upload.error = "could not decode remapped shader function: " + *path;
                        return false;
                    }
                    materials.remappedUvFunctions.emplace(function.sourcePath, std::move(decoded));
                }
            }
        }
    }
    materials_.modes.assign(scene_->materials.size(), 0);
    capture_.cullEntries.clear();
    ++capture_.cullVersion;
    instanceTable_.Clear();
    materials_.reflectionStrengths.assign(scene_->materials.size(), 0.0f);
    materials_.usesVehicleSkin.assign(scene_->materials.size(), false);
    materials_.doubleSided.assign(scene_->materials.size(), false);
    materials_.hasPreLightGen.assign(scene_->materials.size(), false);
    materials_.selfIllumCSpecL.assign(scene_->materials.size(), false);
    materials_.projectedSpecular.assign(scene_->materials.size(), false);
    materials_.sunSpaceParaSphere.assign(scene_->materials.size(), false);
    materials_.ambientOcclusion.assign(scene_->materials.size(), false);
    for (std::size_t index = 0; index < scene_->materials.size(); ++index) {
        for (const auto &pass : scene_->materials[index].shaderPasses) {
            // DGbxPGenCodePC3_Shadow defines VDepAmbOcc from the light mask.
            if (pass.pixelProgram.source.find("VDepAmbOcc") != std::string::npos) materials_.ambientOcclusion[index] = true;
        }
    }
    water_.requestedWaterTargetWidth = 0;
    water_.requestedWaterTargetHeight = 0;
    water_.targetViewportWidth = 0;
    water_.targetViewportHeight = 0;
    vdep_.requestedVDepTargetWidth = 0;
    vdep_.requestedVDepTargetHeight = 0;
    vdep_.cameraFlags = 0u;
    vdep_.gutterPassCount = 0u;
    vdep_.visibleFilters = {824u, 0u, 824u, 0u};
    mood_.hasNativeSkyMaterial = false;
    // A skin for the game's programs: block-compressed rows as the game
    // reads them (none when the format has no such rows).
    for (const bool ghost : {false, true}) {
        const std::string &path = ghost ? upload.ghostVehicleSkinPath : upload.vehicleSkinPath;
        if (path.empty()) continue;
        const assets::GameFile skinArchive = ResolveUserContent(upload.files, path);
        std::vector<std::uint8_t> zip;
        const bool uploaded = !skinArchive.empty() && skinArchive.Read(&zip) && UploadVehicleSkin(zip, ghost);
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr, "%s skin %s: %s (%s)\n", ghost ? "replay ghost" : "vehicle",
                         uploaded ? "uploaded" : "upload failed", path.c_str(), skinArchive.c_str());
        }
    }
    materials.outputAlphaBitmap = nullptr;
    materials.shadowBitmap = nullptr;
    materials.shadowTextureIndex = -1;
    materials.vehicleParticleMaterials = std::vector<bool>(scene_->materials.size(), false);
    for (const auto &model : scene_->vehicleParticleModels) {
        for (const auto &type : model.particleTypes) {
            if (type.materialIndex < materials.vehicleParticleMaterials.size()) {
                materials.vehicleParticleMaterials[type.materialIndex] = true;
            }
        }
    }
    // The falling leaves draw through the particle batches too.
    for (const auto &leaves : scene_->leaves)
        if (leaves.materialIndex < materials.vehicleParticleMaterials.size())
            materials.vehicleParticleMaterials[leaves.materialIndex] = true;
    for (std::size_t materialIndex = 0u; materialIndex < scene_->materials.size(); ++materialIndex) {
        if (!UploadMaterial(materials, materialIndex)) return false;
    }
    // The projected-night program publishes the shader-load FresnelSpec at
    // stage 5 even when the resolved material inherits GrassFresnel. Reuse a
    // decoded FresnelSpec binding after all authored bitmaps have established
    // their shared texture state.
    std::int32_t projectedFresnelTextureIndex = -1;
    const sandbox::PhysicsSandboxMaterialBitmap *projectedFresnel = nullptr;
    constexpr std::string_view projectedFresnelPath =
            NativeWorldFresnelSpecImageSourcePath;
    for (std::size_t materialIndex = 0u;
         materialIndex < scene_->materials.size(); ++materialIndex) {
        for (const auto &bitmap : scene_->materials[materialIndex].bitmaps) {
            if (bitmap.samplerName != "Fresnel") continue;
            if (bitmap.imageSourcePath == projectedFresnelPath &&
                materials_.fresnelTextureIndices[materialIndex] >= 0) {
                projectedFresnelTextureIndex =
                        materials_.fresnelTextureIndices[materialIndex];
            }
            if (projectedFresnel == nullptr &&
                IsWorldProjectedRgbMaterialShader(
                        scene_->materials[materialIndex].shaderPath)) {
                projectedFresnel = &bitmap;
            }
        }
    }
    if (projectedFresnelTextureIndex < 0 && projectedFresnel != nullptr) {
        auto bitmap = *projectedFresnel;
        bitmap.imageSourcePath = projectedFresnelPath;
        bitmap.replacementImage.reset();
        projectedFresnelTextureIndex = UploadMaterialBitmap(materials, 
                bitmap, false,
                (bitmap.archivedFlags50 & 1u) != 0u
                        ? options_.textureMipSkipCount : 0u);
    }
    for (std::size_t materialIndex = 0u;
         materialIndex < scene_->materials.size(); ++materialIndex) {
        materials_.fresnelTextureIndices[materialIndex] =
                NativeWorldFresnelTextureIndex(
                        scene_->materials[materialIndex].shaderPath,
                        materials_.fresnelTextureIndices[materialIndex],
                        projectedFresnelTextureIndex);
    }
    for (std::size_t materialIndex = 0u;
         materialIndex < materials_.modes.size(); ++materialIndex) {
        const int mode = materials_.modes[materialIndex];
        if (mode == 43 &&
            (sceneTextures_.skyCeilingTexture == 0u || sceneTextures_.skyTexture == 0u)) {
            if (upload.error != nullptr) {
                *upload.error = "native mood sky textures are missing for " +
                        scene_->materials[materialIndex].sourcePath;
            }
            return false;
        }
        if (mode < 6 || mode > 8) {
            continue;
        }
        const std::int32_t cubeIndex =
                materials_.cubeInvHemiTextureIndices[materialIndex];
        const bool hasNativeHemiLookup = cubeIndex >= 0 &&
                static_cast<std::size_t>(cubeIndex) < textures_.size() &&
                textures_[static_cast<std::size_t>(cubeIndex)].name != 0u &&
                textures_[static_cast<std::size_t>(cubeIndex)].cube;
        if (!hasNativeHemiLookup) {
            if (upload.error != nullptr) {
                *upload.error = "native vehicle CubeInvHemi texture is missing: " +
                        scene_->materials[materialIndex].sourcePath;
            }
            return false;
        }
    }
    ReportSky();

    // GrassFresnel is declared by the grass shader model and TMUF binds it to
    // every grass permutation, although older archived material variants omit
    // the bitmap slot. Reuse the copy carried by the companion Grass material.
    std::int32_t grassFresnelTextureIndex = -1;
    for (std::size_t materialIndex = 0u;
         materialIndex < scene_->materials.size(); ++materialIndex) {
        if (scene_->materials[materialIndex].shaderPath.find("Grass") !=
                    std::string::npos &&
            materials_.fresnelTextureIndices[materialIndex] >= 0) {
            grassFresnelTextureIndex =
                    materials_.fresnelTextureIndices[materialIndex];
            break;
        }
    }
    if (grassFresnelTextureIndex >= 0) {
        for (std::size_t materialIndex = 0u;
             materialIndex < scene_->materials.size(); ++materialIndex) {
            if (scene_->materials[materialIndex].shaderPath.find("Grass") ==
                    std::string::npos) {
                continue;
            }
            if (materials_.fresnelTextureIndices[materialIndex] < 0) {
                materials_.fresnelTextureIndices[materialIndex] =
                        grassFresnelTextureIndex;
            }
            if (materials_.blend2TextureIndices[materialIndex] >= 0 &&
                materials_.blendMaskTextureIndices[materialIndex] >= 0 &&
                materials_.stripeTextureIndices[materialIndex] >= 0) {
                if (materials_.lightingTextureIndices[materialIndex] >= 0) {
                    materials_.modes[materialIndex] = 1;
                } else if (lightMap_.texture != 0u &&
                           materials_.occlusionTextureIndices[materialIndex] >=
                                   0) {
                    materials_.modes[materialIndex] = 3;
                } else if (lightMap_.texture != 0u) {
                    materials_.modes[materialIndex] = 2;
                }
            }
        }
    }
    ReportShaderCoverage();
    return true;
}

// The mood's skin remaps a material bitmap to its own (the sky's, for one):
// the remapped bitmap's archive replaces the scene's description.
bool Renderer::ApplyMoodBitmapRemap(MaterialUpload &materials, sandbox::PhysicsSandboxMaterialBitmap &bitmap,
                                    std::string *error) {
    if (materials.moodBitmapPack && !bitmap.logicalSourcePath.empty()) {
        const auto path = ResolveGameSkinRemapPath(*materials.moodBitmapPack,
                bitmap.logicalSourcePath, materials.moodBitmapRemaps);
        if (path) {
            ByteBuffer bytes;
            if (!materials.moodBitmapPack->ExtractPath(path->c_str(), &bytes)) {
                if (error) *error = "could not read remapped bitmap: " + *path;
                return false;
            }
            const auto replacement = DecodeBitmapRenderArchive(bytes.Data(), bytes.Size(), path->c_str());
            if (!replacement) {
                if (error) *error = "could not decode remapped bitmap: " + *path;
                return false;
            }
            bitmap.sourcePath = *path;
            bitmap.imageSourcePath = replacement->imagePlainPath;
            bitmap.textureIndex.reset();
            bitmap.replacementImage.reset();
            bitmap.bitmapClassId = replacement->bitmapClassId;
            bitmap.renderClassId = replacement->renderClassId;
            bitmap.cameraRenderFlags = replacement->cameraRenderFlags;
            bitmap.cameraRenderPostFlags = replacement->cameraRenderPostFlags;
            bitmap.cameraRenderVisibleFilters = replacement->cameraRenderVisibleFilters;
            bitmap.archivedFlags4c = replacement->archivedFlags4c;
            bitmap.archivedFlags50 = replacement->archivedFlags50;
            bitmap.archivedFlags54 = replacement->archivedFlags54;
            bitmap.archivedBitmapMipMapLodBias = replacement->archivedBitmapMipMapLodBias;
            bitmap.archivedBumpScale = replacement->archivedBumpScale;
            bitmap.archivedBumpMipScale = replacement->archivedBumpMipScale;
            bitmap.archivedBitmapBorderColor = replacement->archivedBitmapBorderColor;
            bitmap.archivedMipMapLowerAlpha = replacement->archivedMipMapLowerAlpha;
            bitmap.archivedMipAlphaFadeFactors = replacement->archivedMipAlphaFadeFactors;
            bitmap.fileGenKind = replacement->fileGen ? std::optional<u32>(replacement->fileGen->kind) : std::nullopt;
            bitmap.fileGenIntegerParameters = replacement->fileGen ? replacement->fileGen->integerParameters : std::vector<u32>{};
            bitmap.fileGenVectorParameters = replacement->fileGen ? replacement->fileGen->vectorParameters : std::vector<std::array<float, 4>>{};
            bitmap.fileGenFloatParameters = replacement->fileGen ? replacement->fileGen->floatParameters : std::vector<float>{};
        }
    }
    return true;
}

// A material vehicle particles draw with: its bitmaps' particle bindings.
bool Renderer::PrepareVehicleParticleMaterial(MaterialUpload &materials, std::size_t materialIndex, const sandbox::PhysicsSandboxRenderMaterial &material) {
    if (materials.vehicleParticleMaterials[materialIndex]) {
        auto &bindings = materials_.particleBitmapBindings[materialIndex];
        bindings.resize(material.bitmaps.size());
        float maxAnisotropy = 1.0f;
        const bool anisotropy = gpu_->GetDevice().Capabilities().samplerAnisotropy;
        if (anisotropy) maxAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
        for (std::size_t i = 0; i < material.bitmaps.size(); ++i) {
            auto bitmap = material.bitmaps[i];
            if (!ApplyMoodBitmapRemap(materials, bitmap, materials.upload.error)) return false;
            bindings[i].texture = UploadMaterialBitmap(materials, bitmap, false,
                    (bitmap.archivedFlags50 & 1u) ? options_.textureMipSkipCount : 0u, true);
            const auto sampler = NativeWorldSampler(bitmap.archivedSamplerFlags,
                    bitmap.archivedFlags4c, bitmap.archivedFlags50,
                    bitmap.archivedFlags54.value_or(0u), bitmap.archivedMipMapLodBias,
                    bitmap.archivedBitmapMipMapLodBias, bitmap.archivedSamplerBorderColor,
                    NativeWorldMaximumFiltering(materials.upload.systemDisplay.anisotropicFilterQuality));
            bindings[i].sampler = SharedWorldSampler(sampler, anisotropy,
                    static_cast<float>(options_.anisotropicSampleCount), maxAnisotropy);
            bindings[i].d3dIsotropicLod = sampler.filtering != 3u || !anisotropy;
            bindings[i].lodBias = sampler.lodBias;
        }
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
        auto retained = RetainedMaterial(materials, material, !material.shaderPasses.empty());
        const bool directShader = std::any_of(scene_->vehicleParticleModels.begin(),
                scene_->vehicleParticleModels.end(), [&](const auto &model) {
            return std::any_of(model.particleTypes.begin(),model.particleTypes.end(),[&](const auto &type) {
                return type.materialIndex == materialIndex && type.materialPath.empty() &&
                        type.shaderPath == material.shaderPath;
            });
        });
        if (!retained && directShader && nativeWorldResources_ && !material.shaderPasses.empty()) {
            std::string diagnostic;
            retained = nativeWorldResources_->LoadShaderMaterial(material.shaderPath, &diagnostic);
            if (!retained) std::fprintf(stderr,"particle shader material %zu: %s\n",materialIndex,diagnostic.c_str());
        }
        if (!material.shaderPasses.empty()) std::fprintf(stderr,
                "particle retained material=%zu ready=%d passes=%zu source=%s shader=%s\n",
                materialIndex,static_cast<bool>(retained),material.shaderPasses.size(),
                material.sourcePath.c_str(),material.shaderPath.c_str());
        if (retained) {
            for (std::size_t pass = 0; pass < material.shaderPasses.size(); ++pass) {
                std::string diagnostic;
                auto authored = AuthoredWorldPass::Create(*gpu_, retained, pass, &diagnostic);
                materials_.particleAuthoredPasses[materialIndex].push_back(std::move(authored));
                if (!diagnostic.empty()) std::fprintf(stderr,
                        "particle authored pass %zu/%zu: %s\n", materialIndex, pass, diagnostic.c_str());
            }
        }
        // A fixed-function particle material: the vertex program the engine
        // generates for it and its recorded pixel stages.
        if (material.shaderPasses.empty()) {
            auto fixed = RetainedMaterial(materials, material, false, true);
            if (fixed && nativeWorldResources_) {
                std::string diagnostic;
                materials_.particleFixedPasses[materialIndex] = AuthoredFixedPass::Create(*gpu_,
                        *nativeWorldResources_, std::move(fixed), &materials.fixedPrograms, &diagnostic);
                if (!materials_.particleFixedPasses[materialIndex])
                    std::fprintf(stderr, "particle fixed pass %zu: %s\n", materialIndex, diagnostic.c_str());
            }
        }
#endif
    }
    return true;
}

// FOREVERVIEWER_DIAGNOSTICS: a material as the scene gives it and as it uploads.
void Renderer::ReportMaterial(std::size_t materialIndex, const sandbox::PhysicsSandboxRenderMaterial &material) {
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr,
                     "viewer material[%zu] source=%s model=%s shader=%s "
                     "req=0x%08x flags=0x%08x visible=0x%04x "
                     "apply=%08x,%08x "
                     "transparent=%d "
                     "additive=%d\n",
                     materialIndex, material.sourcePath.c_str(),
                     material.modelPath.c_str(), material.shaderPath.c_str(),
                     material.shaderRequirementFlags, material.shaderFlags,
                     material.shaderVisibleId,
                     material.shaderApplyField,
                     material.shaderApplyField2,
                     material.transparent ? 1 : 0,
                     material.additive ? 1 : 0);
        for (std::size_t passIndex = 0u;
             passIndex < material.shaderPasses.size(); ++passIndex) {
            const auto &pass = material.shaderPasses[passIndex];
            const auto dumpProgram = [&](const char *stage,
                                         const auto &program) {
                std::fprintf(stderr,
                             "viewer shader pass=%zu stage=%s path=%s "
                             "loads=%zu values=%zu\n",
                             passIndex, stage, program.sourcePath.c_str(),
                             program.loads.size(), program.values.size());
                for (const auto &load : program.loads) {
                    std::fprintf(stderr,
                                 "viewer shader load stage=%s name=%s "
                                 "words=%08x,%08x,%08x,%08x\n",
                                 stage, load.name.c_str(),
                                 load.descriptorWords[0],
                                 load.descriptorWords[1],
                                 load.descriptorWords[2],
                                 load.descriptorWords[3]);
                }
                for (std::size_t valueIndex = 0u;
                     valueIndex < program.values.size(); ++valueIndex) {
                    const auto &value = program.values[valueIndex];
                    std::fprintf(stderr,
                                 "viewer shader value stage=%s index=%zu "
                                 "value=%g,%g,%g,%g\n",
                                 stage, valueIndex, value[0], value[1],
                                 value[2], value[3]);
                }
            };
            dumpProgram("vertex", pass.vertexProgram);
            dumpProgram("pixel", pass.pixelProgram);
            if (material.shaderPath ==
                    "Techno2\\Media\\Shader\\VDep Fence PC3.Shader.Gbx") {
                std::fprintf(stderr,
                             "viewer VDep Fence vertex source:\n%s\n",
                             pass.vertexProgram.source.c_str());
                std::fprintf(stderr,
                             "viewer VDep Fence pixel source:\n%s\n",
                             pass.pixelProgram.source.c_str());
            }
        }
        for (const auto &bitmap : material.bitmaps) {
            std::fprintf(stderr,
                         "viewer bitmap sampler=%s source=%s image=%s "
                         "texture=%lld class=0x%08x render=0x%08x "
                         "flags4c=0x%08x flags50=0x%08x mip=%d bumpMip=%g "
                         "sampler=0x%08x filter=%u maxMip=%u bias=%g "
                         "tc=%d gen=%d\n",
                         bitmap.samplerName.c_str(),
                         bitmap.sourcePath.c_str(),
                         bitmap.imageSourcePath.c_str(),
                         bitmap.textureIndex
                                 ? static_cast<long long>(*bitmap.textureIndex)
                                 : -1ll,
                         bitmap.bitmapClassId, bitmap.renderClassId,
                         bitmap.archivedFlags4c,
                         bitmap.archivedFlags50,
                         (bitmap.archivedFlags50 & 1u) != 0u ? 1 : 0,
                         bitmap.archivedBumpMipScale,
                         bitmap.archivedSamplerFlags,
                         (bitmap.archivedSamplerFlags >> 1u) & 3u,
                         (bitmap.archivedSamplerFlags >> 13u) & 15u,
                         bitmap.archivedMipMapLodBias,
                         bitmap.textureCoordinateIndex
                                 ? static_cast<int>(
                                           *bitmap.textureCoordinateIndex)
                                 : -1,
                         bitmap.generatedUv
                                 ? static_cast<int>(*bitmap.generatedUv)
                                 : -1);
            if (bitmap.lightOccProjectionExtent &&
                bitmap.lightOccUnderBlend) {
                std::fprintf(
                        stderr,
                        "viewer bitmap light-occ extent=%g underBlend=%g source=%s\n",
                        *bitmap.lightOccProjectionExtent,
                        *bitmap.lightOccUnderBlend,
                        bitmap.lightOccSourceBitmapPath.c_str());
            }
            if (bitmap.fileGenKind) {
                std::fprintf(stderr,
                             "viewer bitmap generator kind=0x%02x ints=%zu vecs=%zu floats=%zu\n",
                             *bitmap.fileGenKind,
                             bitmap.fileGenIntegerParameters.size(),
                             bitmap.fileGenVectorParameters.size(),
                             bitmap.fileGenFloatParameters.size());
                if (RenderDiagnostics::Get().diagnostics) {
                    std::fputs("viewer bitmap generator ints=", stderr);
                    for (std::uint32_t parameter :
                         bitmap.fileGenIntegerParameters) {
                        std::fprintf(stderr, "%u,", parameter);
                    }
                    std::fputc('\n', stderr);
                }
            }
            if (bitmap.hemisphereLayout) {
                std::fprintf(stderr,
                             "viewer bitmap hemisphere layout=%u radius=%.6f under=%.6f\n",
                             *bitmap.hemisphereLayout,
                             bitmap.hemisphereRadius.value_or(0.0f),
                             bitmap.hemisphereUnderBlend.value_or(0.0f));
            }
            if (bitmap.lightFromMapMinimumAtlasGrid &&
                bitmap.lightFromMapObjectYRange &&
                bitmap.lightFromMapRgbRange &&
                bitmap.lightFromMapAmbientDiffuseRange &&
                bitmap.lightFromMapDynamicRange) {
                std::fprintf(
                        stderr,
                        "viewer bitmap LightFromMap grid=%u..%u objectY=%g,%g rgb=%g,%g ad=%g,%g dynamic=%g,%g\n",
                        *bitmap.lightFromMapMinimumAtlasGrid,
                        bitmap.lightFromMapMaximumAtlasGrid.value_or(0u),
                        (*bitmap.lightFromMapObjectYRange)[0],
                        (*bitmap.lightFromMapObjectYRange)[1],
                        (*bitmap.lightFromMapRgbRange)[0],
                        (*bitmap.lightFromMapRgbRange)[1],
                        (*bitmap.lightFromMapAmbientDiffuseRange)[0],
                        (*bitmap.lightFromMapAmbientDiffuseRange)[1],
                        (*bitmap.lightFromMapDynamicRange)[0],
                        (*bitmap.lightFromMapDynamicRange)[1]);
            }
            if (bitmap.waterFlags && bitmap.waterFrustum) {
                std::fprintf(
                        stderr,
                        "viewer bitmap water flags=0x%08x clear=0x%08x height=%g "
                        "wave=%g normal=%g,%g frustum=%g,%g,%g,%g,%g,%g,%g\n",
                        *bitmap.waterFlags,
                        bitmap.waterClearColor.value_or(0u),
                        bitmap.waterMinimumHeight.value_or(0.0f),
                        bitmap.waterWaveStep.value_or(0.0f),
                        bitmap.waterNormalScaleX.value_or(0.0f),
                        bitmap.waterNormalScaleY.value_or(0.0f),
                        (*bitmap.waterFrustum)[0],
                        (*bitmap.waterFrustum)[1],
                        (*bitmap.waterFrustum)[2],
                        (*bitmap.waterFrustum)[3],
                        (*bitmap.waterFrustum)[4],
                        (*bitmap.waterFrustum)[5],
                        (*bitmap.waterFrustum)[6]);
            }
        }
    }
}


// A skin zip's car image (its Diffuse.dds) as the car's or the ghost car's
// skin, in place of the one it had; an empty zip: none (the car's own
// material). The textures it replaces are released once no frame uses them.
bool Renderer::UploadVehicleSkin(const std::vector<std::uint8_t> &zip, bool ghost) {
    std::uint32_t &texture = ghost ? ghost_.vehicleSkinTexture : sceneTextures_.vehicleSkinTexture;
    std::uint32_t &nativeTexture = ghost ? ghost_.vehicleSkinNativeTexture : sceneTextures_.vehicleSkinNativeTexture;
    std::uint32_t uploaded = 0u, uploadedNative = 0u;
    if (!zip.empty()) {
        std::vector<std::uint8_t> diffuse;
        if (!assets::ExtractZipEntry(zip, "Diffuse.dds", &diffuse) ||
            !UploadDdsBytes(*gpu_, diffuse, true, &uploaded, options_.textureMipSkipCount)) {
            return false;
        }
        // The rows as the game's programs read them.
        uploadedNative = UploadSkinRows(diffuse);
    }
    if (texture != 0u) gpu_->DestroyTexture(texture);
    if (nativeTexture != 0u) gpu_->DestroyTexture(nativeTexture);
    texture = uploaded;
    nativeTexture = uploadedNative;
    return true;
}

vk::TextureId Renderer::UploadSkinRows(const std::vector<std::uint8_t> &diffuse) {
    // Block-compressed levels flip as they are uploaded; others are decoded
    // as stored, then copied with their rows reversed (as a material's
    // image: NativeRowsTexture).
    vk::TextureId texture = 0u;
    bool flipped = false;
    if (!UploadDdsBytes(*gpu_, diffuse, true, &texture, options_.textureMipSkipCount, false, false, true, nullptr,
                        &flipped))
        return 0u;
    if (flipped) return texture;
    const vk::TextureId reversed = ReversedRowsTexture(texture);
    gpu_->DestroyTexture(texture);
    return reversed;
}

bool Renderer::SetGhostSkin(const std::vector<std::uint8_t> &zip) {
    if (!UploadVehicleSkin(zip, true)) return false;
    ApplyInstalledTextureFiltering();
    return true;
}

bool Renderer::SetVehicleSkin(const std::vector<std::uint8_t> &zip) {
    if (!UploadVehicleSkin(zip, false)) return false;
    ApplyInstalledTextureFiltering();
    return true;
}

}  // namespace foreverviewer
