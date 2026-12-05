#pragma once

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <utility>
#include <string_view>

namespace foreverviewer {

inline const std::string &DecorationMoodEnvironment(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        const std::string &mapEnvironment) {
    // CGameCtnDecoration::Init uses its own mood, not the block collection.
    return scene.decorationPackName.empty()
            ? mapEnvironment : scene.decorationPackName;
}

inline constexpr std::string_view NativeWorldFresnelSpecImageSourcePath =
        "Techno2\\Media\\Texture\\Image\\FresnelSpec.dds";

inline std::string_view NativeMoodCloudImageSourcePath(
        std::string_view archivedImage, std::string_view fallbackImage) {
    // The remapped Clouds bitmap owns its image. Sunrise can explicitly
    // reference the neutral Night image without being an IsNight mood.
    return archivedImage.empty() ? fallbackImage : archivedImage;
}

inline bool IsWorldProjectedRgbMaterialShader(std::string_view path) {
    return path == "Techno2\\Media\\Shader\\PDiff_Spec_Nrm Night CSpecSoft PC3.Shader.Gbx";
}

inline std::string_view NativeWorldFresnelImageSourcePath(
        std::string_view shaderPath, std::string_view authoredPath) {
    // The projected-night program's stage 5 is the shader-load FresnelSpec
    // binding. Its material inherits GrassFresnel, but that bitmap is not the
    // resource published to the live draw.
    return IsWorldProjectedRgbMaterialShader(shaderPath)
            ? NativeWorldFresnelSpecImageSourcePath
            : authoredPath;
}

inline std::int32_t NativeWorldFresnelTextureIndex(
        std::string_view shaderPath, std::int32_t authoredIndex,
        std::int32_t fresnelSpecIndex) {
    return IsWorldProjectedRgbMaterialShader(shaderPath) &&
                    fresnelSpecIndex >= 0
            ? fresnelSpecIndex : authoredIndex;
}

inline bool IsWorldSeparateSpecularRgbMaterialShader(std::string_view path) {
    return path == "Techno2\\Media\\Shader\\TDiff_Light TSpec_Nrm CSpecSoft PC3.Shader.Gbx";
}

// PDiff_Spec_Nrm TOcc and TLight run the TDiff programs on the
// position-generated diffuse address, with Lighting and Occlusion on UV0.
inline bool IsWorldProjectedSpecularMaterialShader(std::string_view path) {
    return path == "Techno2\\Media\\Shader\\PDiff_Spec_Nrm TOcc CSpecSoft PC3.Shader.Gbx" ||
           path == "Techno2\\Media\\Shader\\PDiff_Spec_Nrm TLight CSpecSoft PC3.Shader.Gbx";
}

inline bool IsWorldSpecularMaterialShader(std::string_view path) {
    // TOcc and TLight are the packed-AD and RGB-light permutations already
    // implemented by the world specular program, including NoLightV.
    return path == "Techno2\\Media\\Shader\\TDiff_Spec_Nrm TOcc CSpecSoft PC3.Shader.Gbx" ||
           path == "Techno2\\Media\\Shader\\TDiff_Spec_Nrm TLight CSpecSoft PC3.Shader.Gbx" ||
           path == "Techno2\\Media\\Shader\\TDiff_Spec_Nrm TLight CSpecSoft NoLightV PC3.Shader.Gbx" ||
           IsWorldProjectedSpecularMaterialShader(path);
}

inline bool IsVehicleDetailsMaterialShader(std::string_view path) {
    return path == "Vehicles\\Media\\Shader\\SportCarDetailsPC3.Shader.Gbx" ||
           path == "Vehicles\\Media\\Shader\\SportCarDetailsNightPC3.Shader.Gbx";
}

inline void ApplyMaterialMood(
        forevervalidator::experimental::PhysicsSandboxRenderScene *scene,
        bool isNight) {
    if (scene == nullptr || !isNight) return;
    for (auto &material : scene->materials) {
        if (!material.nightVariant) continue;
        const auto id = material.id;
        auto selected = *material.nightVariant;
        material = std::move(selected);
        material.id = id;
    }
}

}  // namespace foreverviewer
