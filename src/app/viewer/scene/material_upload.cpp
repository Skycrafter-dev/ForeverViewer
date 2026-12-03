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
#include "engine/resources/system_fid_parameter_types.h"
#endif

#include <algorithm>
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
NativeWorldResources::Material Renderer::RetainedMaterial(MaterialUpload &materials, const sandbox::PhysicsSandboxRenderMaterial &material, bool explain) {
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
        nativeWorldResources_ = NativeWorldResources::OpenInstalled(materials.upload.files,
                {materials.upload.environment, (*materials.upload.moodEnvironment)}, std::move(options), &diagnostic);
        if (!nativeWorldResources_)
            std::fprintf(stderr, "Retained world resources unavailable: %s\n", diagnostic.c_str());
    }
    if (!nativeWorldResources_ || material.sourcePath.empty() || material.shaderPasses.empty())
        return unavailable("missing source or passes");
    CSystemFidParameters parameters;
    parameters.AddParam(CSystemFidParameters::SParam_Id(CMwId::CreateFromLocalName("IsNight"),
            materials.upload.moodName == "Sunset" || materials.upload.moodName == "Night", AnyAssetAudience(), 0));
    CSystemFidParameters::Scope parameterScope(parameters, 0);
    auto retained = nativeWorldResources_->LoadMaterial(material.sourcePath, &diagnostic);
    if (!retained) return unavailable("load");
    auto owner = retained.Enter();
    auto *shader = retained.Shader();
    if (!shader || shader->GetPassToRenderCount() != material.shaderPasses.size())
        return unavailable("pass count");
    const auto matches = [&](CSystemFid *fid, const std::string &logical) {
        return nativeWorldResources_->IsSource(fid, logical);
    };
    // A skin or a lower-quality material selection must not be replaced
    // by a similarly named unparameterized shader from the pack.
    if (!matches(shader->fid, material.shaderPath)) return unavailable("shader selection");
    for (std::size_t i = 0; i < material.shaderPasses.size(); ++i) {
        const auto *pass = shader->GetPassToRender(i);
        if (!matches(pass->SourceFid(0u), material.shaderPasses[i].vertexProgram.sourcePath) ||
                !matches(pass->SourceFid(1u), material.shaderPasses[i].pixelProgram.sourcePath))
            return unavailable("program selection");
    }
    for (const auto &function : material.shaderUvFunctions)
        if (function.layerName != "Clouds" && !function.selectedPath.empty() &&
                function.selectedPath != function.sourcePath) return unavailable("UV selection");
    return retained;
}
#endif

#ifdef FOREVERVIEWER_AUTHORED_SHADERS
std::shared_ptr<AuthoredWorldPass> Renderer::RetainedBasePass(MaterialUpload &materials, const sandbox::PhysicsSandboxRenderMaterial &material) {
    if (material.shaderPasses.size() != 1u) return {};
    auto retained = RetainedMaterial(materials, material);
    if (!retained) return {};
    auto owner = retained.Enter();
    auto *shader = retained.Shader();
    std::string diagnostic;
    const auto [cached, inserted] = materials.nativeWorldPasses.try_emplace(shader);
    if (inserted) cached->second = AuthoredWorldPass::Create(*gpu_, std::move(retained), 0u, &diagnostic);
    if (!cached->second && !diagnostic.empty())
        std::fprintf(stderr, "Retained world pass unavailable: %s\n", diagnostic.c_str());
    return cached->second;
}
#endif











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
            materialNativeShaders_[materialIndex] = shader;
            for (const auto &bitmap : material.bitmaps) {
                if (!bitmap.waterFrustum || !bitmap.shaderTextureApplyIndex) continue;
                auto *address = shader->GetBitmapAdrToRenderFromId(*bitmap.shaderTextureApplyIndex);
                auto *native = address != nullptr ? address->Bitmap() : nullptr;
                if (native == nullptr || !nativeWorldResources_->IsSelectedSource(native->fid, bitmap.sourcePath) ||
                        address->SamplerName() != CMwId::CreateFromLocalName(bitmap.samplerName.c_str()) ||
                        dynamic_cast<CPlugBitmapRenderWater *>(native->RenderPayload()) == nullptr) continue;
                if (bitmap.samplerName == "Reflect" || bitmap.samplerName == "RenderEnv")
                    materialNativeWaterTargets_[materialIndex][0] = native;
                else if (bitmap.samplerName == "Refrac")
                    materialNativeWaterTargets_[materialIndex][1] = native;
            }
        }
    }
#endif
    const auto shadowSampler = std::find_if(material.bitmaps.begin(), material.bitmaps.end(),
            [](const auto &bitmap) { return bitmap.shaderTextureApplyIndex == 0u; });
    materials.shadowBitmap = shadowSampler != material.bitmaps.end() ? &*shadowSampler : nullptr;
    materials.shadowTextureIndex = -1;
    materialUsesVisualProjection_[materialIndex] =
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
            materialCloudUvFunctions_[materialIndex].reset();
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
            materialCloudUvFunctions_[materialIndex] = std::move(selected);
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
    if (const auto &selected = materialCloudUvFunctions_[materialIndex]) {
        // CMotionShader::InstallNewMotionOnShader (00570349) eagerly
        // evaluates once, then scheme 10 owns subsequent updates.
        materialCloudUvCaches_[materialIndex].Install(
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
        materialUsesVehicleSkin_[materialIndex] = true;
    }
    for (const auto &bitmap : material.bitmaps) {
        std::string imagePath = bitmap.imageSourcePath;
        std::transform(imagePath.begin(), imagePath.end(),
                       imagePath.begin(), [](unsigned char value) {
                           return static_cast<char>(std::tolower(value));
                       });
        if (imagePath.find("stadiumcarskin.dds") != std::string::npos) {
            materialUsesVehicleSkin_[materialIndex] = true;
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
            materialWaterFogTextureIndices_[materialIndex] =
                    UploadMaterialBitmap(materials, fogBitmap, false, textureMipSkipCount_, true);
        }
        if (bitmap.samplerName == "Stripe") stripe = &bitmap;
        if (bitmap.samplerName == "Soil") soil = &bitmap;
        if (bitmap.samplerName == "SoilFix") soilFix = &bitmap;
        if (bitmap.samplerName == "Occlusion") occlusion = &bitmap;
        if (bitmap.samplerName == "PreLightGen") {
            preLight = &bitmap;
            materialHasPreLightGen_[materialIndex] = true;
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
        materialReflectionStrengths_[materialIndex] = std::max(
                materialReflectionStrengths_[materialIndex],
                EnvironmentSamplerStrength(bitmap.samplerName));
    }
    if (color != nullptr)
        materialTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *color, true, textureMipSkipCount_,
                materials.vehicleParticleMaterials[materialIndex]);
    if (normal != nullptr)
        materialNormalTextureIndices_[materialIndex] =
                UploadMaterialBitmap(materials, *normal, false, textureMipSkipCount_);
    if (specular != nullptr)
        materialSpecularTextureIndices_[materialIndex] =
                UploadMaterialBitmap(materials, *specular, false, textureMipSkipCount_);
    if (specularLut != nullptr) {
        materialSpecularTextureIndices_[materialIndex] =
                UploadGeneratedSpecularLut(materials, *specularLut);
        if (materialSpecularTextureIndices_[materialIndex] >= 0 &&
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
            materialGeneratedSpecularSamplers_[materialIndex] = SharedWorldSampler(state,
                    anisotropy, static_cast<float>(anisotropicSampleCount_), maximum);
        }
    }
    if (selfIllum != nullptr)
        materialSelfIllumTextureIndices_[materialIndex] =
                UploadMaterialBitmap(materials, *selfIllum, true, textureMipSkipCount_);
    if (lighting != nullptr)
        materialLightingTextureIndices_[materialIndex] =
                UploadMaterialBitmap(materials, *lighting, false,
                             (lighting->archivedFlags50 & 1u) != 0u
                                     ? textureMipSkipCount_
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
                        ? textureMipSkipCount_ : 0u, material.water || nativeBayFresnel);
        materialFresnelTextureIndices_[materialIndex] = fresnelIndex;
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
        materialEnvironmentCubeSamplers_[materialIndex] = SharedWorldSampler(state,
                anisotropy, static_cast<float>(anisotropicSampleCount_), maximum);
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
            materialReflectionTextureIndices_[materialIndex] =
                    UploadCubeBitmap(materials, *reflection);
        }
    }
    if (specularCube != nullptr) {
        materialReflectionTextureIndices_[materialIndex] =
                UploadGeneratedSpecularCube(materials, *specularCube);
        // The draw binds the cube for reflective materials only;
        // TDiffG_SelfI CSpecL names its generated lobe "Specular",
        // which no strength rule matches.
        materialReflectionStrengths_[materialIndex] = std::max(
                materialReflectionStrengths_[materialIndex], EnvironmentSamplerStrength("SpecularCubeL"));
    }
    if (rearLightSpecularCube != nullptr)
        materialReflectionTextureIndices_[materialIndex] =
                UploadGeneratedSpecularCube(materials, *rearLightSpecularCube);
    if (paraSphere != nullptr)
        materialParaSphereTextureIndices_[materialIndex] =
                UploadCubeBitmap(materials, *paraSphere);
    if (cubeInvHemi != nullptr)
        materialCubeInvHemiTextureIndices_[materialIndex] =
                UploadGeneratedCubeInvHemi(materials, *cubeInvHemi);
    if (normalizationCube != nullptr)
        materialNormalizationCubeTextureIndices_[materialIndex] =
                UploadGeneratedNormalizationCube(materials, *normalizationCube);
    if (blend2 != nullptr)
        materialBlend2TextureIndices_[materialIndex] =
                UploadMaterialBitmap(materials, *blend2, true, textureMipSkipCount_);
    if (blendMask != nullptr)
        materialBlendMaskTextureIndices_[materialIndex] =
                UploadMaterialBitmap(materials, *blendMask, false, textureMipSkipCount_);
    if (stripe != nullptr)
        materialStripeTextureIndices_[materialIndex] =
                UploadMaterialBitmap(materials, *stripe, false, textureMipSkipCount_);
    if (blend3 != nullptr)
        materialStripeTextureIndices_[materialIndex] =
                UploadMaterialBitmap(materials, *blend3, true, textureMipSkipCount_);
    if (occlusion != nullptr)
        materialOcclusionTextureIndices_[materialIndex] =
                UploadMaterialBitmap(materials, *occlusion, false, textureMipSkipCount_);
    if (preLight != nullptr) {
        materialPreLightTextureIndices_[materialIndex] =
                UploadMaterialBitmap(materials, *preLight, false, 0u);
        materialPreLightUvIndices_[materialIndex] = static_cast<std::int32_t>(
                preLight->textureCoordinateIndex.value_or(0u));
    }
    if (mask != nullptr)
        materialMaskTextureIndices_[materialIndex] =
                UploadMaterialBitmap(materials, *mask, false, textureMipSkipCount_);
    if (dirt != nullptr)
        materialDirtTextureIndices_[materialIndex] =
                UploadMaterialBitmap(materials, *dirt, true, textureMipSkipCount_);
    if (translucent != nullptr)
        materialTranslucentTextureIndices_[materialIndex] =
                UploadMaterialBitmap(materials, *translucent, true, textureMipSkipCount_);
    if (transluRgb != nullptr)
        materialTranslucentTextureIndices_[materialIndex] =
                UploadMaterialBitmap(materials, *transluRgb, true, textureMipSkipCount_);
    if (skyHorizon != nullptr) {
        // Native SkyDayPC2 retains the packed 128x32 DXT5 resource at
        // mip 1 (64x16), independently of the launcher's global
        // three-mip texture-quality reduction.
        materialSkyHorizonTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *skyHorizon, true,
                std::min(textureMipSkipCount_, 1u));
    }
    if (skyGradient != nullptr) {
        if (skyGradient->textureCoordinateTransform) {
            materialSkyGradientTransforms_[materialIndex] =
                    *skyGradient->textureCoordinateTransform;
        }
    }
    if (blend2 != nullptr && blendMask != nullptr && stripe != nullptr &&
        fresnel != nullptr) {
        if (lighting != nullptr) {
            materialModes_[materialIndex] = 1;
        } else if (occlusion != nullptr && preLight != nullptr) {
            materialModes_[materialIndex] = 3;
        } else if (preLight != nullptr) {
            materialModes_[materialIndex] = 2;
        }
    }
    if (color != nullptr && color->samplerName == "Advert" &&
        mask != nullptr) {
        materialModes_[materialIndex] = 4;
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
            materialTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                    *iceDiffuse, true, textureMipSkipCount_);
            if (iceBorders != nullptr) {
                materialBlend2TextureIndices_[materialIndex] =
                        UploadMaterialBitmap(materials, *iceBorders, true,
                                     textureMipSkipCount_);
                materialModes_[materialIndex] = 11;
            } else {
                materialModes_[materialIndex] = 10;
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
        materialTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *iceGrass, true, textureMipSkipCount_);
        materialBlend2TextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *iceBorders, true, textureMipSkipCount_);
        materialModes_[materialIndex] = 29;
    }
    if (material.shaderPath ==
            "Techno\\Media\\Shader\\VSelfI PC0.Shader.Gbx" ||
            NativeUntexturedVertexColorMaterial(material)) {
        materialModes_[materialIndex] = 12;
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
        materialModes_[materialIndex] = 21;
    }
    if (material.sourcePath ==
            "Stadium\\Media\\Material\\"
            "StadiumStartSignGlow.Material.Gbx") {
        materialModes_[materialIndex] = 59;
    }
    if (color != nullptr &&
        (material.shaderPath ==
                 "Techno\\Media\\Shader\\TAdd.Shader.Gbx" ||
         material.shaderPath ==
                 "Techno\\Media\\Shader\\TAdd ZBias.Shader.Gbx")) {
        materialModes_[materialIndex] = 21;
    }
    if (material.shaderPath ==
                "Techno2\\Media\\Shader\\VDep Fence PC3.Shader.Gbx" &&
        vdepDiffuse != nullptr && vdepFence != nullptr &&
        vdepFade != nullptr && vdepDiffuse->fileGenKind &&
        *vdepDiffuse->fileGenKind == 5u &&
        vdepDiffuse->fileGenIntegerParameters.size() >= 2u) {
        materialTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *vdepFence, true, textureMipSkipCount_);
        materialBlend2TextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *vdepFade, false, textureMipSkipCount_);
        materialModes_[materialIndex] = 22;
        requestedVDepTargetWidth_ = std::max(
                requestedVDepTargetWidth_, static_cast<int>(
                        vdepDiffuse->fileGenIntegerParameters[0]));
        requestedVDepTargetHeight_ = std::max(
                requestedVDepTargetHeight_, static_cast<int>(
                        vdepDiffuse->fileGenIntegerParameters[1]));
        vdepCameraFlags_ = vdepDiffuse->cameraRenderFlags.value_or(0u);
        vdepGutterPassCount_ = foreverviewer::NativeVDepGutterPassCount(
                vdepDiffuse->cameraRenderPostFlags.value_or(0x7800u));
        vdepVisibleFilters_ = vdepDiffuse->cameraRenderVisibleFilters.value_or(
                std::array<std::uint16_t, 4u>{824u, 0u, 824u, 0u});
    }
    if (shadowSkirt != nullptr) {
        materialTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *shadowSkirt, true, textureMipSkipCount_);
        materialModes_[materialIndex] = 23;
    }
    if (displacementHeight != nullptr && color != nullptr &&
        material.shaderPath ==
                "Techno\\Media\\Shader\\PDisp PDiff PX2 PC3.Shader.Gbx") {
        materialBlend2TextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *displacementHeight, false, textureMipSkipCount_);
        materialModes_[materialIndex] = 24;
    }
    if (displacementHeight != nullptr && displacementBorders != nullptr &&
        color != nullptr && material.shaderPath ==
                "Techno\\Media\\Shader\\PDisp PDiff TDiffA PX2 PC3.Shader.Gbx") {
        materialBlend2TextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *displacementHeight, false, textureMipSkipCount_);
        materialBlendMaskTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *displacementBorders, true, textureMipSkipCount_);
        materialModes_[materialIndex] = 25;
    }
    if (material.shaderPath ==
                "Vehicles\\Media\\Shader\\SportCarRearLightsPC2.Shader.Gbx" &&
        rearLightSpecularCube != nullptr) {
        materialModes_[materialIndex] = 26;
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
        materialModes_[materialIndex] = 31;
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
        materialModes_[materialIndex] = 32;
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
            materialBlend2TextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                    *fakeSpec, true, textureMipSkipCount_);
            materialModes_[materialIndex] = 27;
            const bool nativeTunnelVertex = std::any_of(
                    material.shaderPasses.begin(), material.shaderPasses.end(),
                    [](const auto &pass) {
                        return pass.vertexProgram.sourcePath ==
                                "Techno\\Media\\Text\\VHLSL\\OriginalTunnelPC3.VHlsl.Txt";
                    });
            // Cubic/projective generators and runtime UV functions need
            // their own proven transport. Retain the existing fallback.
            materialNativeTunnelReflection_[materialIndex] = nativeTunnelVertex &&
                    fakeSpec->generatedUv && NativeShaderUvGenerateMode(*fakeSpec->generatedUv) == 9u &&
                    (fakeSpec->archivedFlags4c & 0x80000u) == 0u &&
                    !fakeSpec->textureCoordinateMatrix && material.shaderUvFunctions.empty();
            materialTunnelReflectionXy_[materialIndex] = fakeSpec->textureCoordinateTransform;
        } else {
            materialModes_[materialIndex] = 28;
        }
    }
    if (material.shaderPath ==
                "Techno\\Media\\Shader\\TDiffG PX2 CSpecL PC3.Shader.Gbx" &&
        specularCube != nullptr) {
        materialModes_[materialIndex] = 13;
    }
    if (material.shaderPath ==
                "Techno\\Media\\Shader\\TDiffG PX2 CSpecL Trans PC3.Shader.Gbx" &&
        specularCube != nullptr) {
        materialModes_[materialIndex] = 15;
    }
    if (material.shaderPath ==
                "Techno\\Media\\Shader\\TDiffG_SelfI CSpecL PC3.Shader.Gbx" &&
        specularCube != nullptr && selfIllum != nullptr) {
        materialModes_[materialIndex] = 13;
        materialSelfIllumCSpecL_[materialIndex] = true;
    }
    if (material.shaderPath ==
                "Techno\\Media\\Shader\\TDiffG PX2 CSpecL_Pixel PC3.Shader.Gbx" &&
        specularLut != nullptr) {
        materialModes_[materialIndex] = 14;
    }
    if (material.shaderPath ==
                "Techno\\Media\\Shader\\TDiffG PX2 CSpecL_Pixel TurboRoulette PC3.Shader.Gbx" &&
        color != nullptr && turboMask != nullptr &&
        specularLut != nullptr) {
        materialBlend2TextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *turboMask, true, textureMipSkipCount_);
        materialModes_[materialIndex] = 34;
    }
    if (IsWorldSpecularMaterialShader(material.shaderPath)) {
        materialModes_[materialIndex] = 5;
    }
    if (material.shaderPath ==
            "Techno2\\Media\\Shader\\TDiff_Spec_Nrm TOcc CSpecSoft TurboRoulette PC3.Shader.Gbx") {
        materialModes_[materialIndex] = 36;
    }
    if (material.shaderPath ==
            "Techno2\\Media\\Shader\\Tween TDiff_Spec CSpecSoft PC3.Shader.Gbx") {
        materialModes_[materialIndex] = 37;
    }
    if (material.shaderPath ==
                "Alpine\\Media\\Shader\\AlpineSignsSelfIllumPC0.Shader.Gbx" &&
        selfIllum != nullptr && alpineSignsAnim != nullptr) {
        materialBlend2TextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *alpineSignsAnim, true, textureMipSkipCount_);
        materialModes_[materialIndex] = 35;
    }
    if (material.shaderPath ==
                "Island\\Media\\Shader\\IslandLightSignsPC0.Shader.Gbx" &&
        selfIllum != nullptr && alpineSignsAnim != nullptr) {
        materialBlend2TextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *alpineSignsAnim, true, textureMipSkipCount_);
        materialModes_[materialIndex] = 56;
    }
    if (color != nullptr && tunnelEnvmap != nullptr &&
        color->samplerName == "Diffuse" &&
        color->archivedTextureOperation == 17u &&
        tunnelEnvmap->archivedTextureOperation == 2u &&
        material.shaderPath ==
                "Alpine\\Media\\Shader\\AlpineTunnelGlowVolumePC2."
                "Shader.Gbx") {
        materialBlend2TextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *tunnelEnvmap, true, textureMipSkipCount_);
        materialModes_[materialIndex] = 57;
    }
    if (color != nullptr && color->samplerName == "Diffuse" &&
        color->textureCoordinateIndex.value_or(0u) == 1u &&
        material.shaderPath ==
                "Rally\\Media\\Shader\\RallyTunnelGlowVolumePC2."
                "Shader.Gbx") {
        materialModes_[materialIndex] = 58;
    }
    if (material.shaderPath ==
            "Techno\\Media\\Shader\\TDiff PX2 PC3.Shader.Gbx") {
        materialModes_[materialIndex] = 16;
    }
    const bool authoredPreLightMaterial = material.shaderPath ==
            "Techno\\Media\\Shader\\PreLight PC3.Shader.Gbx";
    const bool authoredPreLightAnimation = material.shaderPath ==
            "Techno\\Media\\Shader\\PreLightAnim PC3.Shader.Gbx";
    bool authoredCloudMaterial = false;
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    authoredCloudMaterial = AuthoredTSelfI::Supports(material);
#endif
    if (authoredPreLightMaterial) materialModes_[materialIndex] = 39;
    if (authoredPreLightMaterial || authoredPreLightAnimation || authoredCloudMaterial) {
        const auto index = materialTextureIndices_[materialIndex];
        if (color != nullptr && color->samplerName == "Diffuse" && index >= 0 &&
                !textures_[static_cast<std::size_t>(index)].cube) {
            const VkFormat format =
                    gpu_->ImageOf(textures_[static_cast<std::size_t>(index)].name).Desc().format;
            if (format == VK_FORMAT_BC1_RGBA_UNORM_BLOCK || format == VK_FORMAT_BC2_UNORM_BLOCK ||
                    format == VK_FORMAT_BC3_UNORM_BLOCK) {
                // DDS_ImportFromBuffer (008793c0) calls DDS_InvertY before
                // GPU upload. Keep the legacy resource for other passes;
                // authored main-camera programs consume unmodified UVs.
                materialNativeDiffuseTextureIndices_[materialIndex] =
                        UploadBitmapResource(materials, *color, true, textureMipSkipCount_, true);
            }
        }
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
        if (materialNativeDiffuseTextureIndices_[materialIndex] >= 0 &&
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
            materialAuthoredPreLight_[materialIndex] = cached->second;
        }
        if (authoredCloudMaterial && materialCloudUvCaches_[materialIndex].Value() &&
                materialNativeDiffuseTextureIndices_[materialIndex] >= 0 && nativeCloudTexture_ != 0u &&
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
            materialAuthoredTSelfI_[materialIndex] = cached->second;
            if (cached->second) {
                float maximumAnisotropy = 1.0f;
                const bool anisotropySupported = gpu_->GetDevice().Capabilities().samplerAnisotropy;
                if (anisotropySupported) maximumAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
                auto &samplers = materialAuthoredTSelfISamplers_[materialIndex];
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
                            static_cast<float>(anisotropicSampleCount_), maximumAnisotropy);
                }
            }
        }
        if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
            std::fprintf(stderr, "authored-prelight-material material=%zu supported=%d ready=%d passes=%zu\n",
                    materialIndex, AuthoredPreLight::Supports(material),
                    materialAuthoredPreLight_[materialIndex] != nullptr, material.shaderPasses.size());
        if (materialNativeDiffuseTextureIndices_[materialIndex] >= 0 &&
                (!authoredCloudMaterial || materialAuthoredTSelfI_[materialIndex])) {
            materialAuthoredWorld_[materialIndex] = RetainedBasePass(materials, material);
            if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
                std::fprintf(stderr, "authored-world-material material=%zu ready=%d path=%s\n",
                        materialIndex, materialAuthoredWorld_[materialIndex] != nullptr,
                        material.sourcePath.c_str());
        }
#endif
    }
    if (color != nullptr && material.shaderPath ==
                "Clouds\\Media\\Shader\\CloudsPC2.Shader.Gbx") {
        materialModes_[materialIndex] = 60;
    }
    if (color != nullptr &&
        material.sourcePath.find("BayShopsSigns") != std::string::npos &&
        material.shaderPath ==
                "Techno\\Media\\Shader\\PreLightAnim PC3.Shader.Gbx") {
        materialModes_[materialIndex] = 54;
    }
    if (color != nullptr && material.shaderPath ==
                "Techno\\Media\\Shader\\TDiff TSelfI PX2 PC3.Shader.Gbx") {
        materialModes_[materialIndex] = 46;
    }
    if (color != nullptr && material.shaderPath ==
                "Techno\\Media\\Shader\\TSelfI PX2 PC3.Shader.Gbx") {
        materialModes_[materialIndex] = 47;
    }
    if (color != nullptr && color->generatedUv == 0x000f9004u &&
        material.shaderPath ==
                "Techno\\Media\\Shader\\PDiff PX2 PC3.Shader.Gbx") {
        materialModes_[materialIndex] = 48;
    }
    if (color != nullptr && normal != nullptr && specular != nullptr &&
        occlusion != nullptr && preLight != nullptr &&
        fresnel != nullptr && reflection != nullptr &&
        material.shaderPath ==
                "Techno2\\Media\\Shader\\TDiff_Occ TSpec_Nrm "
                "CSpecSoft PC3.Shader.Gbx") {
        materialModes_[materialIndex] = 52;
    }
    if (color != nullptr && normal != nullptr && specular != nullptr &&
        lighting != nullptr && preLight != nullptr &&
        fresnel != nullptr && reflection != nullptr &&
        IsWorldSeparateSpecularRgbMaterialShader(material.shaderPath)) {
        materialModes_[materialIndex] = 61;
    }
    if (color != nullptr && color->generatedUv == 0x000f9004u &&
        normal != nullptr && specular != nullptr && preLight != nullptr &&
        fresnel != nullptr && reflection != nullptr &&
        material.shaderPath ==
                "Techno2\\Media\\Shader\\PDiff_Spec_Nrm CSpecSoft "
                "PC3.Shader.Gbx") {
        materialModes_[materialIndex] = 53;
    }
    if (specular != nullptr && fresnel != nullptr &&
        reflection != nullptr &&
        (material.shaderPath ==
                "Island\\Media\\Shader\\IslandWindowsMipPC3.Shader.Gbx" ||
         // The night mood's shader runs the same IslandWindows programs.
         material.shaderPath ==
                "Island\\Media\\Shader\\IslandWindowsMipNightPC3.Shader.Gbx")) {
        materialModes_[materialIndex] = 55;
    }
    if (color != nullptr && color->generatedUv == 0x000f9004u &&
        normal != nullptr && specular != nullptr && preLight != nullptr &&
        occlusion == nullptr && lighting == nullptr &&
        fresnel != nullptr && reflection != nullptr &&
        IsWorldProjectedRgbMaterialShader(material.shaderPath)) {
        materialModes_[materialIndex] = 62;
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
        materialModes_[materialIndex] = 49;
    }
    if (soil != nullptr && occlusion != nullptr && preLight != nullptr &&
        material.shaderPath ==
                "Techno2\\Media\\Shader\\SoilFix PC3.Shader.Gbx") {
        materialTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *soil, true, textureMipSkipCount_);
        materialModes_[materialIndex] = 50;
    }
    if (color != nullptr && blend2 != nullptr && blendMask != nullptr &&
        soilFix != nullptr && occlusion != nullptr &&
        preLight != nullptr && color->generatedUv == 0x000f9004u &&
        blend2->generatedUv == 0x000f9004u &&
        blendMask->generatedUv == 0x000f9004u &&
        material.shaderPath ==
                "Techno2\\Media\\Shader\\SoilFixToGen21 PC3.Shader.Gbx") {
        materialStripeTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *soilFix, true, textureMipSkipCount_);
        materialModes_[materialIndex] = 51;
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
            materialTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                    *foam1, true, textureMipSkipCount_);
            materialBlend2TextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                    *foam3, true, textureMipSkipCount_);
            materialBlendMaskTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                    *foam2, true, textureMipSkipCount_);
            materialStripeTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                    *foamClouds, true, textureMipSkipCount_);
            materialModes_[materialIndex] = 40;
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
        materialParaSphereTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *specular, false, textureMipSkipCount_);
        materialModes_[materialIndex] = 41;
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
        materialModes_[materialIndex] = 42;
    }
    if ((material.shaderPath ==
                 "Island\\Media\\Shader\\IslandSkyPC1.Shader.Gbx" ||
         material.shaderPath ==
                 "Techno\\Media\\Shader\\SkyPC0.Shader.Gbx") &&
        foamClouds != nullptr && panorama != nullptr &&
        foamClouds->archivedTextureOperation == 0u &&
        panorama->archivedTextureOperation == 4u) {
        materialTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *foamClouds, true, textureMipSkipCount_);
        materialBlend2TextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *panorama, true, textureMipSkipCount_);
        if (foamClouds->textureCoordinateTransform) {
            materialSkyCloudTransforms_[materialIndex] =
                    *foamClouds->textureCoordinateTransform;
        }
        materialModes_[materialIndex] = 43;
        hasNativeSkyMaterial_ = true;
        for (const auto &function : material.shaderUvFunctions) {
            const auto action = NativeShaderUvSelectType4(
                    function.hasLayerBinding, function.layerName, "Clouds",
                    function.decoded, function.signalFlags, function.inputId);
            if (action == NativeShaderUvSelectionAction::Ignore) continue;
            materialSkyCloudFunctions_[materialIndex].reset();
            if (action == NativeShaderUvSelectionAction::Invalidate) continue;
            materialSkyCloudFunctions_[materialIndex] = NativeShaderUvType4Parameters{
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
        materialTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *trafficDiffuse, true, textureMipSkipCount_);
        materialBlendMaskTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *glow, true, textureMipSkipCount_);
        materialModes_[materialIndex] = 44;
    }
    if (material.shaderPath ==
                "Speed\\Media\\Shader\\SpeedAnimatedTrafficLight.Shader.Gbx" &&
        trafficDiffuse != nullptr && envmap != nullptr && glow != nullptr &&
        trafficDiffuse->archivedTextureOperation == 1u &&
        envmap->archivedTextureOperation == 2u &&
        glow->archivedTextureOperation == 3u) {
        materialTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *trafficDiffuse, true, textureMipSkipCount_);
        materialBlend2TextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *envmap, true, textureMipSkipCount_);
        materialBlendMaskTextureIndices_[materialIndex] = UploadMaterialBitmap(materials, 
                *glow, true, textureMipSkipCount_);
        materialModes_[materialIndex] = 45;
    }
    if (material.shaderPath ==
            "Techno\\Media\\Shader\\TDiff PX2 Trans NormY PC3.Shader.Gbx") {
        materialModes_[materialIndex] = 38;
    }
    if (NativeIndexedWorldOutputAlphaShader(material.shaderPath) &&
        material.shaderPath != "Techno\\Media\\Shader\\TDiffG PX2 CSpecL Trans PC3.Shader.Gbx") {
        materialModes_[materialIndex] = 17;
    }
    if (material.shaderPath ==
            "Techno\\Media\\Shader\\PDiff PDiff PA PX2 PC3.Shader.Gbx") {
        materialModes_[materialIndex] = 18;
    }
    if (material.shaderPath ==
            "Techno\\Media\\Shader\\PDiff PDiff PA TDiffA PX2 PC3.Shader.Gbx") {
        materialModes_[materialIndex] = 19;
    }
    if (material.shaderPath ==
                "Techno\\Media\\Shader\\SeaTransPC3.Shader.Gbx" &&
        waterReflect != nullptr && waterRefract != nullptr &&
        normal != nullptr && fresnel != nullptr) {
        materialModes_[materialIndex] = 20;
        const auto setWaterSize = [&](const auto *bitmap) {
            if (bitmap->fileGenKind && *bitmap->fileGenKind == 5u &&
                bitmap->fileGenIntegerParameters.size() >= 2u) {
                requestedWaterTargetWidth_ = std::max(
                        requestedWaterTargetWidth_,
                        static_cast<int>(
                                bitmap->fileGenIntegerParameters[0]));
                requestedWaterTargetHeight_ = std::max(
                        requestedWaterTargetHeight_,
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
        materialModes_[materialIndex] = 30;
        const auto setWaterSize = [&](const auto *bitmap) {
            if (bitmap->fileGenKind && *bitmap->fileGenKind == 5u &&
                bitmap->fileGenIntegerParameters.size() >= 2u) {
                requestedWaterTargetWidth_ = std::max(
                        requestedWaterTargetWidth_,
                        static_cast<int>(
                                bitmap->fileGenIntegerParameters[0]));
                requestedWaterTargetHeight_ = std::max(
                        requestedWaterTargetHeight_,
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
        materialModes_[materialIndex] = 33;
        if (lakeRenderEnvironment->fileGenKind &&
            *lakeRenderEnvironment->fileGenKind == 5u &&
            lakeRenderEnvironment->fileGenIntegerParameters.size() >= 2u) {
            requestedWaterTargetWidth_ = std::max(
                    requestedWaterTargetWidth_,
                    static_cast<int>(lakeRenderEnvironment
                                             ->fileGenIntegerParameters[0]));
            requestedWaterTargetHeight_ = std::max(
                    requestedWaterTargetHeight_,
                    static_cast<int>(lakeRenderEnvironment
                                             ->fileGenIntegerParameters[1]));
        }
    }
    if (IsVehicleDetailsMaterialShader(material.shaderPath)) {
        materialModes_[materialIndex] = 6;
    } else if (material.shaderPath ==
            "Vehicles\\Media\\Shader\\SportCarSkinPC3.Shader.Gbx") {
        materialModes_[materialIndex] = 7;
        // NewApplyGeomSkin replaces the Skin material's Diffuse bitmap
        // for every environment, not only Stadium's named material.
        materialUsesVehicleSkin_[materialIndex] = true;
    } else if (material.shaderPath ==
            "Vehicles\\Media\\Shader\\SportCarGlassPC3.Shader.Gbx") {
        materialModes_[materialIndex] = 8;
    } else if (skyGradient != nullptr && skyHorizon != nullptr &&
               skyColorTexture_ != 0u &&
               materialSkyHorizonTextureIndices_[materialIndex] >= 0 &&
               material.shaderPath ==
                       "Sky\\Media\\Shader\\SkyDayPC2.Shader.Gbx") {
        // CMotionWeather replaces GradientV with the active mood's
        // SkyColor image before the native sky corpus is rendered.
        materialModes_[materialIndex] = 9;
        hasNativeSkyMaterial_ = true;
        // The captured GradientV and HorizonClouds descriptors both use
        // D3D clamp/clamp. UploadBitmap otherwise retains the world
        // texture default (wrap), which changes samples on the authored
        // zero TEXCOORD1 channel and at the dome's vertical endpoints.
        gpu_->Sampling(skyColorTexture_).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(skyColorTexture_).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        const std::int32_t horizonIndex =
                materialSkyHorizonTextureIndices_[materialIndex];
        gpu_->Sampling(textures_[static_cast<std::size_t>(
                              horizonIndex)].name).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(textures_[static_cast<std::size_t>(
                              horizonIndex)].name).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (RenderDiagnostics::Get().diagnostics) {
            const auto &transform =
                    materialSkyGradientTransforms_[materialIndex];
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
    materialEffectiveShaderApplyFields_[materialIndex] = effectiveApply;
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
    materialPreparedShaderRequirements_[materialIndex] = effectiveRequirements;
    // Undirty applies the same requirement/pass rule to sky and world shaders.
    materialDoubleSided_[materialIndex] = NativeWorldDisablesFaceCulling(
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
                *materials.shadowBitmap, false, textureMipSkipCount_, true);
    }
    if (shadowShader.kind == NativeShadowShaderKind::Alpha &&
        (!effectiveApply || materials.shadowTextureIndex < 0 || !materials.shadowBitmap ||
         textures_[static_cast<std::size_t>(materials.shadowTextureIndex)].cube ||
         !materials.shadowBitmap->archivedFlags54 || (materials.shadowBitmap->archivedSamplerFlags & 0x80u) != 0u)) {
        // Unresolved resources and per-tree LOD producers remain unknown.
        shadowShader = {};
    }
    materialShadowShaders_[materialIndex] = shadowShader;
    materialShadowTextureIndices_[materialIndex] = materials.shadowTextureIndex;
    const auto classicBindings = NativeWorldClassicSamplerBindings(materialModes_[materialIndex]);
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
        auto &sampler = materialClassicSamplers_[materialIndex][slot];
        sampler = SharedWorldSampler(state, anisotropySupported,
                static_cast<float>(anisotropicSampleCount_), maximumAnisotropy);
    }
    const auto surfaceBindings = NativeWorldSurfaceSamplerBindings(materialModes_[materialIndex]);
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
                static_cast<float>(anisotropicSampleCount_), maximum);
        materialSurfaceSamplers_[materialIndex][slot] = sampler;
        if (CACHED_GETENV("FOREVERVIEWER_TRACE_SURFACE_SAMPLERS") != nullptr) {
            std::fprintf(stderr, "surface-sampler material=%zu mode=%d unit=%u name=%s "
                    "filter=%u mip=%u aniso=%g bias=%g minlod=%g vkfilter=%d,%d mipmap=%d wrap=%d,%d\n",
                    materialIndex, materialModes_[materialIndex], binding.textureUnit,
                    bitmap->samplerName.c_str(), state.filtering, state.mipFiltering,
                    sampler.anisotropy, sampler.lodBias, sampler.minLod, sampler.minFilter, sampler.magFilter,
                    sampler.mipmaps ? sampler.mipmap : -1, sampler.addressU, sampler.addressV);
        }
    }
    const auto waterBindings = NativeWorldWaterSamplerBindings(materialModes_[materialIndex]);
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
        auto &sampler = materialWaterSamplers_[materialIndex][slot];
        sampler = SharedWorldSampler(state, anisotropySupported,
                static_cast<float>(anisotropicSampleCount_), maximumAnisotropy);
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
        materialShadowSamplers_[materialIndex] = SharedWorldSampler(samplerState,
                anisotropySupported, static_cast<float>(anisotropicSampleCount_), maximumAnisotropy);
    }
    // FogRender binds the output-alpha bitmap with the replacement
    // shader's bitmap-default sampler, not the original diffuse sampler.
    if ((effectiveRequirements.value_or(material.shaderRequirementFlags) & 0x80u) != 0u &&
            materials.outputAlphaBitmap && materials.outputAlphaBitmap->archivedFlags54) {
        const auto index = UploadBitmapResource(materials, *materials.outputAlphaBitmap, false, textureMipSkipCount_, true);
        if (index >= 0 && !textures_[index].cube &&
                textures_[index].nativeBlendFromOpacityEligible.value_or(false)) {
            materialWaterFogAlphaTextureIndices_[materialIndex] = index;
            const auto state = NativeWorldSampler(1u, materials.outputAlphaBitmap->archivedFlags4c,
                    materials.outputAlphaBitmap->archivedFlags50, *materials.outputAlphaBitmap->archivedFlags54,
                    0.0f, materials.outputAlphaBitmap->archivedBitmapMipMapLodBias,
                    0u,
                    NativeWorldMaximumFiltering(materials.upload.systemDisplay.anisotropicFilterQuality));
            float maximumAnisotropy = 1.0f;
            const bool supported = gpu_->GetDevice().Capabilities().samplerAnisotropy;
            if (supported) maximumAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
            auto &sampler = materialWaterFogAlphaSamplers_[materialIndex];
            sampler = SharedWorldSampler(state, supported,
                    static_cast<float>(anisotropicSampleCount_), maximumAnisotropy);
        }
    }
    const bool indexedOpacity = NativeIndexedWorldOpacityShader(material.shaderPath) &&
            (material.shaderApplyField & 0x400000u) != 0u &&
            effectiveRequirements && NativeWorldMainDelayedBufferForRequirementFlags(
                    *effectiveRequirements) == NativeWorldMainDelayedBuffer::Distance424;
    const bool fixedFunctionAdditive = NativeFixedFunctionWorldAdditiveShader(material.shaderPath) &&
            (materialModes_[materialIndex] == 21 || materialModes_[materialIndex] == 35 ||
             materialModes_[materialIndex] == 40 || materialModes_[materialIndex] == 56 ||
             materialModes_[materialIndex] == 59) &&
            material.shaderPasses.empty() &&
            effectiveRequirements &&
            NativeWorldMainDelayedBufferForRequirementFlags(
                    *effectiveRequirements) == NativeWorldMainDelayedBuffer::Distance424;
    // Admit the implemented SkyDay program only in its proved custom
    // phase. Other special programs/phases still need their own bindings.
    const bool specialSky = NativeIndexedWorldSpecialShader(material.shaderPath) &&
            materialModes_[materialIndex] == 9 && effectiveRequirements &&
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
            if (state.IsSupported()) materialNativeWorldStates_[materialIndex] = state;
        }
    }
    return true;
}

bool Renderer::UploadSceneMaterials(SceneUpload &upload) {
    MaterialUpload materials{upload};
    materialTextureIndices_.assign(scene_->materials.size(), -1);
    materialNativeDiffuseTextureIndices_.assign(scene_->materials.size(), -1);
    materialAuthoredPreLight_.assign(scene_->materials.size(), nullptr);
    materialAuthoredTSelfI_.assign(scene_->materials.size(), nullptr);
    materialAuthoredWorld_.assign(scene_->materials.size(), nullptr);
    particleAuthoredPasses_.assign(scene_->materials.size(), {});
    particleBitmapBindings_.assign(scene_->materials.size(), {});
    particleViewportShadowQuality_ = upload.systemDisplay.shadowQuality;
    materialNativeShaders_.assign(scene_->materials.size(), nullptr);
    materialNativeWaterTargets_.assign(scene_->materials.size(), {});
    waterTargets_.reset();
    waterTargetViewportWidth_ = waterTargetViewportHeight_ = 0;
    nativeWorldResources_.reset();
    materialAuthoredTSelfISamplers_.assign(scene_->materials.size(), {});
    materialNormalTextureIndices_.assign(scene_->materials.size(), -1);
    materialSpecularTextureIndices_.assign(scene_->materials.size(), -1);
    materialSelfIllumTextureIndices_.assign(scene_->materials.size(), -1);
    materialLightingTextureIndices_.assign(scene_->materials.size(), -1);
    materialFresnelTextureIndices_.assign(scene_->materials.size(), -1);
    materialWaterFogTextureIndices_.assign(scene_->materials.size(), -1);
    materialWaterFogAlphaTextureIndices_.assign(scene_->materials.size(), -1);
    materialWaterFogAlphaSamplers_.assign(scene_->materials.size(), {});
    materialReflectionTextureIndices_.assign(scene_->materials.size(), -1);
    materialParaSphereTextureIndices_.assign(scene_->materials.size(), -1);
    materialCubeInvHemiTextureIndices_.assign(scene_->materials.size(), -1);
    materialNormalizationCubeTextureIndices_.assign(scene_->materials.size(), -1);
    materialBlend2TextureIndices_.assign(scene_->materials.size(), -1);
    materialBlendMaskTextureIndices_.assign(scene_->materials.size(), -1);
    materialStripeTextureIndices_.assign(scene_->materials.size(), -1);
    materialOcclusionTextureIndices_.assign(scene_->materials.size(), -1);
    materialPreLightTextureIndices_.assign(scene_->materials.size(), -1);
    materialPreLightUvIndices_.assign(scene_->materials.size(), 0);
    materialMaskTextureIndices_.assign(scene_->materials.size(), -1);
    materialDirtTextureIndices_.assign(scene_->materials.size(), -1);
    materialTranslucentTextureIndices_.assign(scene_->materials.size(), -1);
    materialSkyHorizonTextureIndices_.assign(scene_->materials.size(), -1);
    materialSkyGradientTransforms_.assign(
            scene_->materials.size(),
            std::array<float, 6u>{0.0f, 0.0f, 0.0f, 0.00006f,
                                  0.5f, 0.0f});
    materialSkyCloudTransforms_.assign(
            scene_->materials.size(),
            std::array<float, 6u>{1.0f, 0.0f, 0.0f, 1.0f,
                                  0.0f, 0.0f});
    materialCloudUvFunctions_.assign(scene_->materials.size(), std::nullopt);
    materialCloudUvCaches_.assign(scene_->materials.size(), {});
    materialNativeTunnelReflection_.assign(scene_->materials.size(), false);
    materialTunnelReflectionXy_.assign(scene_->materials.size(), std::nullopt);
    materialEffectiveShaderApplyFields_.assign(scene_->materials.size(), std::nullopt);
    materialPreparedShaderRequirements_.assign(scene_->materials.size(), std::nullopt);
    materialShadowShaders_.assign(scene_->materials.size(), {});
    materialShadowTextureIndices_.assign(scene_->materials.size(), -1);
    materialShadowSamplers_.assign(scene_->materials.size(), {});
    materialGeneratedSpecularSamplers_.assign(scene_->materials.size(), {});
    materialEnvironmentCubeSamplers_.assign(scene_->materials.size(), {});
    materialSkyCloudFunctions_.assign(scene_->materials.size(), {});
    materialClassicSamplers_.assign(scene_->materials.size(), {});
    materialSurfaceSamplers_.assign(scene_->materials.size(), {});
    materialWaterSamplers_.assign(scene_->materials.size(), {});
    materialNativeWorldStates_.assign(scene_->materials.size(), std::nullopt);
    materialUsesVisualProjection_.assign(scene_->materials.size(), false);
    materials.nativeCloudUvMaterials = std::vector<bool>(scene_->materials.size(), false);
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
        if (!mesh.sprite && !instance.dynamicVehicle && !instance.dynamicCloud &&
            ((NativeMaterialUsesVisualProjection(instanceMaterial, upload.systemDisplay.shaderQuality) &&
              std::any_of(instanceMaterial.bitmaps.begin(), instanceMaterial.bitmaps.end(),
                      [](const auto &bitmap) { return NativeCloudUvSampler(bitmap, "Clouds"); })) ||
             // SpeedAnimatedTrafficLight's fixed-function stage 1 reads its
             // Envmap through the same generator (VPositionToTexCoord1).
             std::any_of(instanceMaterial.bitmaps.begin(), instanceMaterial.bitmaps.end(),
                      [](const auto &bitmap) { return NativeCloudUvSampler(bitmap, "Envmap"); })))
            materials.nativeCloudUvMaterials[instance.materialIndex] = true;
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
    materialModes_.assign(scene_->materials.size(), 0);
    captureCullEntries_.clear();
    ++captureCullVersion_;
    instanceTable_.Clear();
    materialReflectionStrengths_.assign(scene_->materials.size(), 0.0f);
    materialUsesVehicleSkin_.assign(scene_->materials.size(), false);
    materialDoubleSided_.assign(scene_->materials.size(), false);
    materialHasPreLightGen_.assign(scene_->materials.size(), false);
    materialSelfIllumCSpecL_.assign(scene_->materials.size(), false);
    materialAmbientOcclusion_.assign(scene_->materials.size(), false);
    for (std::size_t index = 0; index < scene_->materials.size(); ++index) {
        for (const auto &pass : scene_->materials[index].shaderPasses) {
            // DGbxPGenCodePC3_Shadow defines VDepAmbOcc from the light mask.
            if (pass.pixelProgram.source.find("VDepAmbOcc") != std::string::npos) materialAmbientOcclusion_[index] = true;
        }
    }
    requestedWaterTargetWidth_ = 0;
    requestedWaterTargetHeight_ = 0;
    waterTargetViewportWidth_ = 0;
    waterTargetViewportHeight_ = 0;
    requestedVDepTargetWidth_ = 0;
    requestedVDepTargetHeight_ = 0;
    vdepCameraFlags_ = 0u;
    vdepGutterPassCount_ = 0u;
    vdepVisibleFilters_ = {824u, 0u, 824u, 0u};
    hasNativeSkyMaterial_ = false;
    if (!upload.vehicleSkinPath.empty()) {
        const assets::GameFile skinArchive =
                ResolveUserContent(upload.files, upload.vehicleSkinPath);
        std::vector<unsigned char> diffuse;
        if (!skinArchive.empty() &&
            ExtractZipFile(skinArchive, "Diffuse.dds", &diffuse) &&
            UploadDdsBytes(*gpu_, diffuse, true, &vehicleSkinTexture_,
                           textureMipSkipCount_)) {
            if (RenderDiagnostics::Get().diagnostics) {
                std::fprintf(stderr, "vehicle skin uploaded: %s\n",
                             skinArchive.c_str());
            }
        } else if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr, "vehicle skin upload failed: %s (%s)\n",
                         upload.vehicleSkinPath.c_str(), skinArchive.c_str());
        }
    }
    if (!upload.ghostVehicleSkinPath.empty()) {
        const assets::GameFile skinArchive =
                ResolveUserContent(upload.files, upload.ghostVehicleSkinPath);
        std::vector<unsigned char> diffuse;
        if (!skinArchive.empty() &&
            ExtractZipFile(skinArchive, "Diffuse.dds", &diffuse) &&
            UploadDdsBytes(*gpu_, 
                    diffuse, true, &ghostVehicleSkinTexture_,
                    textureMipSkipCount_)) {
            if (RenderDiagnostics::Get().diagnostics) {
                std::fprintf(stderr, "replay ghost skin uploaded: %s\n",
                             skinArchive.c_str());
            }
        } else if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr,
                         "replay ghost skin upload failed: %s (%s)\n",
                         upload.ghostVehicleSkinPath.c_str(), skinArchive.c_str());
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
                materialFresnelTextureIndices_[materialIndex] >= 0) {
                projectedFresnelTextureIndex =
                        materialFresnelTextureIndices_[materialIndex];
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
                        ? textureMipSkipCount_ : 0u);
    }
    for (std::size_t materialIndex = 0u;
         materialIndex < scene_->materials.size(); ++materialIndex) {
        materialFresnelTextureIndices_[materialIndex] =
                NativeWorldFresnelTextureIndex(
                        scene_->materials[materialIndex].shaderPath,
                        materialFresnelTextureIndices_[materialIndex],
                        projectedFresnelTextureIndex);
    }
    for (std::size_t materialIndex = 0u;
         materialIndex < materialModes_.size(); ++materialIndex) {
        const int mode = materialModes_[materialIndex];
        if (mode == 43 &&
            (skyCeilingTexture_ == 0u || skyTexture_ == 0u)) {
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
                materialCubeInvHemiTextureIndices_[materialIndex];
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
            materialFresnelTextureIndices_[materialIndex] >= 0) {
            grassFresnelTextureIndex =
                    materialFresnelTextureIndices_[materialIndex];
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
            if (materialFresnelTextureIndices_[materialIndex] < 0) {
                materialFresnelTextureIndices_[materialIndex] =
                        grassFresnelTextureIndex;
            }
            if (materialBlend2TextureIndices_[materialIndex] >= 0 &&
                materialBlendMaskTextureIndices_[materialIndex] >= 0 &&
                materialStripeTextureIndices_[materialIndex] >= 0) {
                if (materialLightingTextureIndices_[materialIndex] >= 0) {
                    materialModes_[materialIndex] = 1;
                } else if (lightMapTexture_ != 0u &&
                           materialOcclusionTextureIndices_[materialIndex] >=
                                   0) {
                    materialModes_[materialIndex] = 3;
                } else if (lightMapTexture_ != 0u) {
                    materialModes_[materialIndex] = 2;
                }
            }
        }
    }
    ReportShaderCoverage();
    return true;
}

// A material vehicle particles draw with: its bitmaps' particle bindings.
bool Renderer::PrepareVehicleParticleMaterial(MaterialUpload &materials, std::size_t materialIndex, const sandbox::PhysicsSandboxRenderMaterial &material) {
    if (materials.vehicleParticleMaterials[materialIndex]) {
        auto &bindings = particleBitmapBindings_[materialIndex];
        bindings.resize(material.bitmaps.size());
        float maxAnisotropy = 1.0f;
        const bool anisotropy = gpu_->GetDevice().Capabilities().samplerAnisotropy;
        if (anisotropy) maxAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
        for (std::size_t i = 0; i < material.bitmaps.size(); ++i) {
            auto bitmap = material.bitmaps[i];
            if (materials.moodBitmapPack && !bitmap.logicalSourcePath.empty()) {
                const auto path = ResolveGameSkinRemapPath(*materials.moodBitmapPack,
                        bitmap.logicalSourcePath, materials.moodBitmapRemaps);
                if (path) {
                    ByteBuffer bytes;
                    if (!materials.moodBitmapPack->ExtractPath(path->c_str(), &bytes)) {
                        if (materials.upload.error) *materials.upload.error = "could not read remapped particle bitmap: " + *path;
                        return false;
                    }
                    const auto replacement = DecodeBitmapRenderArchive(bytes.Data(), bytes.Size(), path->c_str());
                    if (!replacement) {
                        if (materials.upload.error) *materials.upload.error = "could not decode remapped particle bitmap: " + *path;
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
            bindings[i].texture = UploadMaterialBitmap(materials, bitmap, false,
                    (bitmap.archivedFlags50 & 1u) ? textureMipSkipCount_ : 0u, true);
            const auto sampler = NativeWorldSampler(bitmap.archivedSamplerFlags,
                    bitmap.archivedFlags4c, bitmap.archivedFlags50,
                    bitmap.archivedFlags54.value_or(0u), bitmap.archivedMipMapLodBias,
                    bitmap.archivedBitmapMipMapLodBias, bitmap.archivedSamplerBorderColor,
                    NativeWorldMaximumFiltering(materials.upload.systemDisplay.anisotropicFilterQuality));
            bindings[i].sampler = SharedWorldSampler(sampler, anisotropy,
                    static_cast<float>(anisotropicSampleCount_), maxAnisotropy);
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
                particleAuthoredPasses_[materialIndex].push_back(std::move(authored));
                if (!diagnostic.empty()) std::fprintf(stderr,
                        "particle authored pass %zu/%zu: %s\n", materialIndex, pass, diagnostic.c_str());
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

}  // namespace foreverviewer
