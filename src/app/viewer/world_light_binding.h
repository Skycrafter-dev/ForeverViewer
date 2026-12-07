#ifndef FOREVERVIEWER_WORLD_LIGHT_BINDING_H
#define FOREVERVIEWER_WORLD_LIGHT_BINDING_H

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "forevervalidator/experimental/physics_sandbox.h"

namespace foreverviewer {

inline bool NativeWorldBaseDiffusePrelightShader(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material) {
    // This qualifies the source contract, not the native keeper's live context.
    // TexPos 2Sided uses the NoDot generator; NormY and TransTreeMip have
    // different input/alpha contracts. Do not select them by render mode alone.
    const bool opaque = material.shaderPath == "Techno\\Media\\Shader\\TDiff PX2 PC3.Shader.Gbx";
    if ((!opaque && material.shaderPath != "Techno\\Media\\Shader\\TDiff PX2 Trans PC3.Shader.Gbx") ||
            material.shaderTransTreeMipEnabled || !material.shaderPassesComplete ||
            material.shaderPasses.size() != 1) return false;
    const auto &pass = material.shaderPasses.front();
    if (!pass.parameterIds.empty() ||
            pass.vertexProgram.sourcePath != "Techno\\Media\\Text\\VHLSL\\TexPosPC3.VHlsl.Txt" ||
            pass.pixelProgram.sourcePath != (opaque
                    ? "Techno\\Media\\Text\\PHLSL\\Diff X2 PC3.PHlsl.Txt"
                    : "Techno\\Media\\Text\\PHLSL\\Diff X2 Trans PC3.PHlsl.Txt")) return false;
    for (const auto *program : {&pass.vertexProgram, &pass.pixelProgram})
        if (!program->usesFileReference || program->source.empty() ||
                !program->loads.empty() || !program->values.empty() ||
                !program->skippedSamplers.empty()) return false;
    return true;
}

constexpr bool NativeWorldDirectionalShadowReceiverRejected(
        std::optional<std::uint32_t> itemReceiverMask,
        std::optional<std::uint32_t> shaderReceiverMask) {
    // ShadowReceiverIsOk (009698f0) intersects both receiver masks. World
    // volumes use group 1 (009ad7e0 -> 009ac250), including PSSM splits.
    // This is a necessary gate, not proof of the later frustum/keeper gates.
    return (itemReceiverMask && (*itemReceiverMask & 2u) == 0u) ||
            (shaderReceiverMask && (*shaderReceiverMask & 2u) == 0u);
}

constexpr std::array<float, 2> NativeVertexPrelightScaleTrans(
        const std::array<float, 2> &range) {
    // CHmsZoneVPacker::SetCreateParams clamps both collection endpoints
    // independently before publishing GbxPreLightScaleTrans (GPU case 170).
    const float minimum = std::clamp(range[0], 0.0f, 1.0f);
    const float maximum = std::clamp(range[1], 0.0f, 1.0f);
    return {maximum - minimum, minimum};
}

inline bool NativeWorldShaderHasDefineId(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &
                material,
        std::string_view identifier) {
    constexpr std::uint32_t CPlugFileVHlslClassId = 0x09074000u;
    constexpr std::string_view delimiters =
            " \t\r\n(){}[],;:!?.!=<>+-*/";
    if (material.shaderPasses.empty()) return false;
    const auto &program = material.shaderPasses.front().vertexProgram;
    if (program.classId != CPlugFileVHlslClassId ||
        program.source.empty()) {
        return false;
    }

    // CPlugFileGPU::DefineIdUpdateFromText scans raw source, including
    // comments, for every DGbx token terminated by this exact delimiter set.
    std::size_t offset = 0u;
    for (;;) {
        const std::size_t begin = program.source.find("DGbx", offset);
        if (begin == std::string::npos) return false;
        const std::size_t end = program.source.find_first_of(
                delimiters, begin + 4u);
        if (end == std::string::npos) return false;
        const std::string_view token{program.source.data() + begin,
                                     end - begin};
        if (token == identifier) return true;
        offset = begin + 1u;
    }
}

inline bool NativeWorldTwoSidedDiffusePrelightShader(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material) {
    // NoDot is a distinct source contract, not a culling or render-mode flag.
    if (material.shaderPath != "Techno\\Media\\Shader\\TDiff PX2 Trans 2Sided PC3.Shader.Gbx" ||
            !material.shaderPassesComplete || material.shaderPasses.size() != 1) return false;
    const auto &pass = material.shaderPasses.front();
    if (!pass.parameterIds.empty() || pass.vertexProgram.classId != 0x09074000u ||
            pass.pixelProgram.classId != 0x09077000u ||
            pass.vertexProgram.sourcePath != "Techno\\Media\\Text\\VHLSL\\TexPos 2Sided PC3.VHlsl.Txt" ||
            pass.pixelProgram.sourcePath != "Techno\\Media\\Text\\PHLSL\\Diff X2 2Sided Trans PC3.PHlsl.Txt") return false;
    for (const auto *program : {&pass.vertexProgram, &pass.pixelProgram})
        if (!program->usesFileReference || program->source.empty() ||
                !program->loads.empty() || !program->values.empty() ||
                !program->skippedSamplers.empty()) return false;
    // ApplyFidParameters (0087edd0) never queries ShaderFlags without the
    // TransTreeMip define. The installed NoDot source writes alpha as one,
    // even when a derived material requests tree fading.
    return NativeWorldShaderHasDefineId(material, "DGbxVGenCodePC3_Prelight_NoDot") &&
            !NativeWorldShaderHasDefineId(material, "DGbxVGenCodePC3_TransTreeMip");
}

inline bool NativeWorldNormYDiffusePrelightShader(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material) {
    if (material.shaderPath != "Techno\\Media\\Shader\\TDiff PX2 Trans NormY PC3.Shader.Gbx" ||
            !material.shaderPassesComplete || material.shaderPasses.size() != 1) return false;
    const auto &pass = material.shaderPasses.front();
    if (!pass.parameterIds.empty() || pass.vertexProgram.classId != 0x09074000u ||
            pass.pixelProgram.classId != 0x09077000u ||
            pass.vertexProgram.sourcePath != "Techno\\Media\\Text\\VHLSL\\TexPos NormY PC3.VHlsl.Txt" ||
            pass.pixelProgram.sourcePath != "Techno\\Media\\Text\\PHLSL\\Diff X2 Trans PC3.PHlsl.Txt") return false;
    for (const auto *program : {&pass.vertexProgram, &pass.pixelProgram})
        if (!program->usesFileReference || program->source.empty() ||
                !program->loads.empty() || !program->values.empty() ||
                !program->skippedSamplers.empty()) return false;
    // Unlike NoDot, this source declares the optional alpha replacement.
    // Its live constant must also be known before a faded draw is selected.
    return NativeWorldShaderHasDefineId(material, "DGbxVGenCodePC3_Prelight") &&
            NativeWorldShaderHasDefineId(material, "DGbxVGenCodePC3_TransTreeMip") &&
            !NativeWorldShaderHasDefineId(material, "DGbxVGenCodePC3_Prelight_NoDot");
}

inline std::optional<bool> NativeWorldVertexPrelightUsesNormal(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material) {
    // PrecalcLighting (00560b90) reads the original shader's +0x24 bit 0x40,
    // not the wrapped GPU declaration. The legacy archive snapshot is not
    // necessarily the effective requirement word after material overrides.
    if (!material.effectiveShaderRequirementFlags) return std::nullopt;
    return (*material.effectiveShaderRequirementFlags & 0x40u) != 0u;
}

inline bool NativeWorldPackedNormYPrelightShader(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material) {
    // The merged NormY GPU stream omits NORMAL, while CPU prelight retains
    // the classic normal for local lights and samples ambient with world +Y.
    return NativeWorldNormYDiffusePrelightShader(material) &&
            NativeWorldVertexPrelightUsesNormal(material) == std::optional<bool>{false};
}

inline bool NativeWorldCanVertexPrelight(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &
                material) {
    constexpr std::array<std::string_view, 7u> identifiers{{
            "DGbxGenCodePC3_PrelightCV",
            "DGbxGenCodePC3_PrelightCV_DblSidedAmbient",
            "DGbxVGenCodePC2_Prelight",
            "DGbxVGenCodePC3_Prelight",
            "DGbxVGenCodePC3_Prelight_NoDot",
            "DGbxVGenCodePC3_Prelight_NoAmbient",
            "DGbxVGenCodePC3_Prelight_NoVertexColor"}};
    // ShaderWrapPreLit checks transient CPlugShader state at object +0x14.
    // The transported archive flags are the separate serialized word at
    // object +0x20, so serialized bit 0x1000 is not this eligibility gate.
    return std::any_of(
            identifiers.begin(), identifiers.end(),
            [&](std::string_view identifier) {
                return NativeWorldShaderHasDefineId(material, identifier);
            });
}

inline bool NativeWorldCanVertexPrelight(
        const forevervalidator::experimental::PhysicsSandboxRenderMesh &mesh,
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &
                material) {
    // Native PrecalcLighting accepts a non-sprite
    // CPlugVisualIndexedTriangles with a wrapped generic shader.
    return mesh.nativeVertexPrelightEligible && material.hasGenericMaterial &&
            NativeWorldCanVertexPrelight(material);
}

inline bool NativeWorldVertexPrelightUsesAmbient(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &
                material) {
    // SShaderWrap::hasAmbient starts true and this exact first-pass vertex
    // define is the only native transition to false.
    return NativeWorldCanVertexPrelight(material) &&
            !NativeWorldShaderHasDefineId(
                    material, "DGbxVGenCodePC3_Prelight_NoAmbient");
}

// The zone's prelight flags (+0xf8 bits 2-3) are set: its static objects
// get prelit geometry and shaders. SetCreateParams (00556390) clears mode
// two's flags above 0.25 on PC3. The input is DecorationMood +0x28, not the
// weather remap.
inline bool NativeWorldPrelightActive(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        std::uint32_t shaderQuality, float moodTime) {
    const auto mode = scene.collectionPrelightMode;
    return (mode & 3u) != 0u && !(shaderQuality >= 3u && mode == 2u && moodTime > 0.25f);
}

// Per material, whether a static zone object draws with it under active
// prelight. ShaderPreLit_GetCopy (0055dbf0) then loads the object's shader
// again with PreLightV=1 (if the shader can take it, 008584b0).
inline std::vector<bool> NativeWorldPrelitMaterials(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        std::uint32_t shaderQuality, float moodTime) {
    std::vector<bool> result(scene.materials.size(), false);
    if (!NativeWorldPrelightActive(scene, shaderQuality, moodTime)) return result;
    for (const auto &instance : scene.instances)
        if (!instance.dynamicVehicle && !instance.dynamicCloud && instance.materialIndex < result.size())
            result[instance.materialIndex] = true;
    return result;
}

inline std::vector<bool> NativeWorldPrelightWrappedMeshes(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        std::uint32_t shaderQuality, float moodTime) {
    std::vector<bool> result(scene.meshes.size(), false);
    if (!NativeWorldPrelightActive(scene, shaderQuality, moodTime)) return result;
    // VisualWrapPreLit_GetCopy (0055d890) moves even the shared original
    // geometry into CPlugVertexStream. Its keeper (00972fc0) does not set
    // the classic declaration's compression bit. Preserve float inputs
    // for all users of that mesh, even if this instance is not prelit.
    for (const auto &instance : scene.instances) {
        if (instance.dynamicVehicle || instance.dynamicCloud ||
            instance.meshIndex >= scene.meshes.size() ||
            instance.materialIndex >= scene.materials.size()) continue;
        if (NativeWorldCanVertexPrelight(scene.meshes[instance.meshIndex],
                                        scene.materials[instance.materialIndex]))
            result[instance.meshIndex] = true;
    }
    return result;
}

inline std::vector<bool> NativeWorldUnitVectorCompressionMeshes(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        std::uint32_t shaderQuality, float moodTime) {
    auto result = NativeWorldPrelightWrappedMeshes(scene, shaderQuality, moodTime);
    for (std::size_t i = 0; i < result.size(); ++i)
        result[i] = shaderQuality >= 3u && !result[i] &&
                scene.meshes[i].nativeUnitVectorCompressionEligible;
    return result;
}

constexpr bool NativeWorldSkipsPlainSampler(
        std::size_t shaderPassCount, std::uint32_t fileGenKind) {
    // CPlugShaderApply::OnNodLoaded (0x8696e0) excludes GenPlain bitmap
    // samplers from single-pass GPU programs via DTwk[VP]SkipMap_<name>.
    return shaderPassCount == 1u && fileGenKind == 2u;
}

inline bool NativeWorldUsesDaySpecularShader(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material) {
    return material.shaderPasses.size() == 1u &&
            material.shaderPasses.front().pixelProgram.classId == 0x09077000u &&
            material.shaderPasses.front().pixelProgram.sourcePath ==
                    "Techno2\\Media\\Text\\PHLSL\\TDiff_Spec_Nrm TOcc CSpecSoft PC3.PHlsl.Txt";
}

inline std::array<bool, 4> NativeWorldDaySpecularSamplerSkips(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material) {
    std::array<bool, 4> result{};
    if (!NativeWorldUsesDaySpecularShader(material)) return result;
    constexpr std::array<std::string_view, 4> names{
            "PreLightGen", "Occlusion", "Clouds", "Normal"};
    const auto &skipped = material.shaderPasses.front().pixelProgram.skippedSamplers;
    for (std::size_t i = 0; i < names.size(); ++i)
        result[i] = std::find(skipped.begin(), skipped.end(), names[i]) != skipped.end();
    return result;
}

constexpr bool NativeWorldBitmapUsesMipMaps(
        std::uint32_t bitmapClassId, std::uint32_t flags4c) {
    // CPlugBitmap::SetMipMapping owns bit 20. Missing archive metadata keeps
    // the existing fallback; an explicit non-mipmapped bitmap retains level 0.
    return bitmapClassId == 0u || (flags4c & 0x100000u) != 0u;
}

enum class NativeWorldMainDelayedBuffer : std::uint8_t {
    Opaque406,
    OutputAlpha415,
    Distance424,
    SeparateOrUnsupported,
};

constexpr NativeWorldMainDelayedBuffer
NativeWorldMainDelayedBufferForRequirementFlags(
        std::uint32_t requirementFlags) {
    // CVisionViewportDx9::RenderVisual routes the effective CPlugShader
    // SRequirement word by these bits, in priority order. Render state remains
    // a separate per-material/pass contract.
    if ((requirementFlags & 0x40000u) != 0u) {
        return NativeWorldMainDelayedBuffer::SeparateOrUnsupported;
    }
    if ((requirementFlags & 0x100u) != 0u) {
        return NativeWorldMainDelayedBuffer::Distance424;
    }
    if ((requirementFlags & 0x80u) != 0u) {
        return NativeWorldMainDelayedBuffer::OutputAlpha415;
    }
    return NativeWorldMainDelayedBuffer::Opaque406;
}

constexpr std::optional<std::uint32_t>
NativeWorldEffectiveShaderApplyField(
        std::uint32_t archivedApplyField,
        std::optional<bool> opacityMapFormatEligible,
        std::optional<std::uint32_t> archivedBitmapFlags54) {
    constexpr std::uint32_t BlendFromOpacityMap = 0x00400000u;
    constexpr std::uint32_t Alpha01 = 0x08000000u;
    constexpr std::uint32_t BlendOperation = 0x00001c00u;
    constexpr std::uint32_t BlendFactors = 0x000003ffu;
    constexpr std::uint32_t BitmapAlpha01 = 0x01000000u;
    constexpr std::uint32_t OneZero = 0x00000001u;
    constexpr std::uint32_t SourceAlphaInverseSourceAlpha = 0x000000a4u;

    if ((archivedApplyField & BlendFromOpacityMap) == 0u) {
        // OnNodLoaded (00869afa) also sets Alpha01 for authored SRCALPHA /
        // INVSRCALPHA / ADD. Unlike BlendFromOpacityMapUpdate, it never clears
        // an existing Alpha01 bit and does not rewrite the blend fields.
        if ((archivedApplyField & (BlendOperation | BlendFactors)) !=
                    SourceAlphaInverseSourceAlpha ||
            (archivedApplyField & Alpha01) != 0u) {
            return archivedApplyField;
        }
        if (!opacityMapFormatEligible) return std::nullopt;
        if (!*opacityMapFormatEligible) return archivedApplyField;
        if (!archivedBitmapFlags54) return std::nullopt;
        if ((*archivedBitmapFlags54 & BitmapAlpha01) != 0u) {
            return archivedApplyField | Alpha01;
        }
        return archivedApplyField;
    }
    if (!opacityMapFormatEligible) return std::nullopt;
    if (*opacityMapFormatEligible && !archivedBitmapFlags54) {
        return std::nullopt;
    }

    // Native clears Alpha01 first, SetBlendOpPC2(0) clears the operation, and
    // SetBlending rewrites both factors. Alpha01 is restored only from the
    // eligible output-alpha bitmap's byte +0x57 bit 0 (flags54 bit 24).
    std::uint32_t effective = archivedApplyField &
            ~(Alpha01 | BlendOperation | BlendFactors);
    if (!*opacityMapFormatEligible) return effective | OneZero;
    effective |= SourceAlphaInverseSourceAlpha;
    if ((*archivedBitmapFlags54 & BitmapAlpha01) != 0u) effective |= Alpha01;
    return effective;
}

inline const forevervalidator::experimental::PhysicsSandboxMaterialBitmap *
NativeWorldOutputAlphaBitmap(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &
                material) {
    if (!material.shaderTextureApplyCount ||
        *material.shaderTextureApplyCount == 0u ||
        !material.shaderTextureApplySlotsComplete ||
        !material.shaderPassesComplete) {
        return nullptr;
    }
    const std::uint32_t count = *material.shaderTextureApplyCount;
    std::uint32_t index = 0u;
    if (!material.shaderPasses.empty()) {
        const auto &program = material.shaderPasses.front().pixelProgram;
        const auto selected = program.outputAlphaTextureApplyIndex;
        if (!selected) return nullptr;
        index = *selected < count ? *selected : 0u;
    }
    const auto bitmap = std::find_if(
            material.bitmaps.begin(), material.bitmaps.end(),
            [index](const auto &candidate) {
                return candidate.shaderTextureApplyIndex == index;
            });
    return bitmap != material.bitmaps.end() ? &*bitmap : nullptr;
}

inline std::optional<bool> NativeWorldOutputAlphaAvailable(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material,
        std::optional<std::uint32_t> effectiveRequirementFlags) {
    // Undirty 00970ed1 tests byte [shader+0x1c],0x80. This is the
    // effective requirement bit, not a generic-material float/sign test.
    if (!effectiveRequirementFlags) return std::nullopt;
    if ((*effectiveRequirementFlags & 0x80u) == 0u) return false;
    if (!material.shaderTextureApplyCount) return std::nullopt;
    const std::uint32_t count = *material.shaderTextureApplyCount;
    if (count == 0u) return false;
    if (!material.shaderTextureApplySlotsComplete) return std::nullopt;
    if (!material.shaderPassesComplete) return std::nullopt;
    if (!material.shaderPasses.empty()) {
        const auto &program = material.shaderPasses.front().pixelProgram;
        if (!program.outputAlphaTextureApplyIndex) return std::nullopt;
    }
    const auto *bitmap = NativeWorldOutputAlphaBitmap(material);
    return bitmap != nullptr && (bitmap->archivedFlags4c & 0x200000u) != 0u;
}

inline std::optional<bool> NativeWorldOutputAlphaAvailable(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material) {
    return NativeWorldOutputAlphaAvailable(
            material, material.effectiveShaderRequirementFlags);
}

inline std::optional<std::uint32_t> NativeWorldEffectiveShaderRequirements(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material,
        std::optional<bool> opacityMapFormatEligible) {
    if ((material.shaderApplyField & 0x400000u) == 0u)
        return material.effectiveShaderRequirementFlags;
    // A selected replacement or mip may differ from the archive image. Do
    // not reuse an earlier format decision when the actual image is unknown.
    if (!opacityMapFormatEligible) return std::nullopt;
    return material.shaderRequirementsByOpacity[*opacityMapFormatEligible ? 1u : 0u];
}

inline std::optional<std::uint32_t> NativeWorldPreparedShaderRequirements(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material,
        std::optional<bool> opacityMapFormatEligible) {
    const auto requirements = NativeWorldEffectiveShaderRequirements(
            material, opacityMapFormatEligible);
    if (!requirements) return std::nullopt;
    // Undirty (00970a60) ends with SetDirty(shader, 0, 0), clearing only
    // bits 16/17. Use this after resource resolution, not in the archive.
    return *requirements & ~0x30000u;
}

constexpr bool NativeWorldDisablesFaceCulling(
        std::uint32_t requirementFlags, std::uint32_t passRenderState = 0u) {
    // SetDoubleSided owns requirement bit 10, not texture alpha or blending.
    // Undirty retains culling for the explicit front/back two-pass mode.
    return (requirementFlags & 0x400u) != 0u &&
            (passRenderState & 0x300u) != 0x200u;
}

struct NativeWorldAlphaState {
    std::int32_t compare = 6;
    float reference = 0.0f;
};

constexpr bool NativeShadowMaterialCasts(std::uint32_t shaderFlags) {
    // RenderVisual_PrepareVisualShader (009a0104) rejects this source
    // shader before selecting any of the forced depth variants.
    return (shaderFlags & 0x40000u) == 0u;
}

constexpr std::optional<std::uint32_t> NativeShadowTextureAddress(
        std::uint32_t generatedUv, std::uint32_t textureCoordinateIndex) {
    // CPlugBitmapAddress chunk 09047007 overwrites, rather than merges, the
    // archived index. Generated coordinates then select the reserved slot 31.
    constexpr std::array<std::uint8_t, 24u> sources{{
            0, 1, 1, 1, 1, 1, 2, 2, 3, 3, 2, 3,
            1, 0, 1, 1, 1, 3, 2, 1, 0, 1, 1, 1}};
    const auto mode = generatedUv & 0xffu;
    if (mode >= sources.size()) return std::nullopt;
    const auto address = generatedUv ^
            ((generatedUv ^ (textureCoordinateIndex << 15u)) & 0xf8000u);
    return sources[mode] != 0u ? address | 0xf8000u : address;
}

enum class NativeShadowShaderKind : std::uint8_t {
    Unknown,
    Rejected,
    Opaque,
    Alpha,
};

struct NativeShadowShaderInput {
    std::uint32_t shaderFlags = 0u;
    std::optional<std::uint32_t> requirements;
    std::optional<bool> isApply;
    std::optional<bool> hasOutputAlphaSampler;
    std::optional<std::uint32_t> outputAlphaAddress;
    std::optional<bool> outputAlphaFormatIsRgba;
    std::optional<std::uint32_t> outputAlphaBitmapFlags50;
};

struct NativeShadowShaderSelection {
    NativeShadowShaderKind kind = NativeShadowShaderKind::Unknown;
    bool doubleSided = false;
};

constexpr NativeShadowShaderSelection NativeShadowShader(
        const NativeShadowShaderInput &input) {
    using Kind = NativeShadowShaderKind;
    if (!NativeShadowMaterialCasts(input.shaderFlags)) return {Kind::Rejected};
    if (!input.requirements) return {};
    const auto requirements = *input.requirements;
    const bool doubleSided = (requirements & 0x400u) != 0u;
    if ((requirements & 0x80u) == 0u) return {Kind::Opaque, doubleSided};

    // RenderVisual_PrepareVisualShader (009a0040), forced families 1 and 5.
    // Alpha-only materials with invalid output-alpha inputs are rejected;
    // blended materials with the same inputs instead select opaque depth.
    const bool invalid = input.isApply == false ||
            input.hasOutputAlphaSampler == false ||
            input.outputAlphaFormatIsRgba == false ||
            (input.outputAlphaAddress &&
             ((*input.outputAlphaAddress >> 15u) & 31u) != 0u);
    const bool blended = (requirements & 0x100u) != 0u;
    if (invalid || (blended && input.outputAlphaBitmapFlags50 &&
                   (*input.outputAlphaBitmapFlags50 & 4u) != 0u)) {
        return {blended ? Kind::Opaque : Kind::Rejected, doubleSided};
    }
    if (!input.isApply || !input.hasOutputAlphaSampler ||
        !input.outputAlphaFormatIsRgba || !input.outputAlphaAddress ||
        (blended && !input.outputAlphaBitmapFlags50)) return {};
    return {Kind::Alpha, doubleSided};
}

inline NativeShadowShaderSelection NativeShadowShaderForMaterial(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material,
        std::optional<std::uint32_t> requirements,
        std::optional<bool> outputAlphaFormatIsRgba) {
    NativeShadowShaderInput input;
    input.shaderFlags = material.shaderFlags;
    input.requirements = requirements;
    if (material.shaderClassId == 0x09026000u) input.isApply = true;
    else if (material.shaderClassId == 0x09002000u ||
             material.shaderClassId == 0x09004000u) input.isApply = false;
    if (material.shaderTextureApplyCount == 0u) input.hasOutputAlphaSampler = false;
    if (const auto *bitmap = NativeWorldOutputAlphaBitmap(material)) {
        input.hasOutputAlphaSampler = true;
        input.outputAlphaFormatIsRgba = outputAlphaFormatIsRgba;
        input.outputAlphaBitmapFlags50 = bitmap->archivedFlags50;
        if (bitmap->generatedUv && bitmap->textureCoordinateIndex) {
            input.outputAlphaAddress = NativeShadowTextureAddress(
                    *bitmap->generatedUv, *bitmap->textureCoordinateIndex);
        }
    }
    return NativeShadowShader(input);
}

inline NativeWorldAlphaState NativeShadowAlphaTest(
        std::uint32_t applyField, bool hasDiffuseTexture,
        std::uint32_t applyField2 = 0x007f007fu) {
    if (!hasDiffuseTexture) return {};
    const std::uint32_t authoredCompare = (applyField >> 24u) & 7u;
    if (authoredCompare != 6u) {
        // ShaderTweakSamplerGet (0099b22b) replaces the reference, not
        // the comparison, when the shadow override in SApplyField2 is set.
        const std::uint32_t reference = (applyField2 & 0x80u) != 0u
                ? (applyField2 >> 8u) & 0xffu : (applyField >> 14u) & 0xffu;
        return {static_cast<std::int32_t>(authoredCompare),
                static_cast<float>(reference) / 255.0f};
    }
    // BlendFromOpacityMap enables automatic output alpha. The forced depth
    // shader selected by RenderVisual_PrepareVisualShader uses StdShaderLoad's
    // GREATER 0x33 comparison, not the color pass's 0x80 threshold.
    if ((applyField & 0x400000u) != 0u) return {3, 51.0f / 255.0f};
    return {};
}

inline NativeWorldAlphaState NativeForcedShadowAlphaTest(
        std::uint32_t applyField, std::uint32_t applyField2) {
    // Once the forced alpha variant is selected, ALWAYS retains the standard
    // shader's GREATER 51 even without the source BlendFromOpacityMap bit.
    if (((applyField >> 24u) & 7u) == 6u) return {3, 51.0f / 255.0f};
    return NativeShadowAlphaTest(applyField, true, applyField2);
}

inline NativeWorldAlphaState NativeWorldAlphaTest(
        std::uint32_t applyField, bool hasDiffuseTexture, bool transparent) {
    if (!hasDiffuseTexture) return {};
    const std::uint32_t authoredCompare = (applyField >> 24u) & 7u;
    if (authoredCompare != 6u) {
        return {static_cast<std::int32_t>(authoredCompare),
                static_cast<float>((applyField >> 14u) & 0xffu) / 255.0f};
    }
    // Undirty's automatic paths only admit ZERO or SRCALPHA as the source
    // factor. Other factors cannot acquire an automatic alpha test.
    const std::uint32_t source = applyField & 0x1fu;
    if (source != 0u && source != 4u) return {};
    // Preserve the legacy ZERO/SRCALPHA behavior until this helper receives
    // the output-alpha and render-phase inputs needed for full native state.
    if (transparent) return {};
    return {3, 128.0f / 255.0f};
}

constexpr bool NativeWorldUsesSoftEnvironment(int materialMode) {
    // Tween CSpecSoft shares the viewport EnvCubicSoft binding with the
    // static PC3 soft-specular permutations, not their archived placeholder.
    return materialMode == 5 || materialMode == 36 || materialMode == 37 ||
            materialMode == 52 || materialMode == 53 ||
            materialMode == 61 || materialMode == 62;
}

constexpr bool NativeWorldUsesClampedFresnel(int materialMode) {
    // PC3 world specular and Bay FCOut bind FresnelSpec with ClampEdge on
    // both axes, including negative normal/view dot products at grazing angles.
    return materialMode == 5 || materialMode == 36 || materialMode == 52 || materialMode == 53 ||
            materialMode == 61 || materialMode == 62 ||
            materialMode == 20 || materialMode == 30 || materialMode == 31 || materialMode == 32 ||
            materialMode == 41 || materialMode == 42;
}

constexpr std::uint32_t NativeWorldReflectionTexture(
        int materialMode, std::uint32_t environment,
        std::uint32_t authored, bool moodRemapped,
        bool nativeWarp, std::uint32_t materialEnvironment,
        std::uint32_t softEnvironment) {
    if (materialMode == 8 && environment != 0u) return environment;
    // GameSkin remaps the image resource, independently of the shader's
    // sampler name. ReflectSoft can therefore bind the hard SpecA cube.
    if (moodRemapped && authored != 0u) return authored;
    if (nativeWarp && materialEnvironment != 0u) return materialEnvironment;
    if (NativeWorldUsesSoftEnvironment(materialMode) && softEnvironment != 0u)
        return softEnvironment;
    return authored != 0u ? authored : environment;
}

inline bool NativeWorldUsesPointSampler(std::uint32_t samplerFlags) {
    return ((samplerFlags >> 1u) & 3u) == 0u;
}

constexpr bool NativeWorldUsesAnisotropicSampler(std::uint32_t samplerFlags) {
    // CPlugBitmapSampler stores filtering in bits 1..2. The 0x50 bits
    // belong to U/V addressing, not filtering (0x1655 is clamped trilinear).
    return ((samplerFlags >> 1u) & 3u) == 3u;
}

constexpr bool NativeWorldUsesAnisotropicSampler(
        std::uint32_t samplerFlags, std::uint32_t bitmapFlags50) {
    // OnBitmapDirty applies the bitmap's default filtering when keeper bit 0
    // is set. Explicit keepers retain their own bits 1..2 instead.
    const std::uint32_t filter = (samplerFlags & 1u) != 0u
            ? (bitmapFlags50 >> 21u) & 3u : (samplerFlags >> 1u) & 3u;
    return filter == 3u;
}

struct WorldMaterialSamplerBinding {
    unsigned textureUnit = 0u;
    std::string_view samplerName;
};

constexpr float NativeWorldSamplerLodBias(
        std::uint32_t samplerFlags, float samplerBias, float bitmapBias) {
    // ApplyBitmapDefaults tests byte +0x20, not the signed flags word:
    // tree-MIP bias (bit 7) retains the keeper's own parameter.
    return (samplerFlags & 0x81u) == 1u ? bitmapBias : samplerBias;
}

constexpr std::array<unsigned, 2u> NativeWorldSamplerAddress(
        std::uint32_t samplerFlags, std::uint32_t bitmapFlags4c) {
    // OnBitmapDirty applies this restriction after either address source.
    if ((bitmapFlags4c & 0x80000000u) != 0u) return {{2u, 2u}};
    if ((samplerFlags & 1u) != 0u)
        return {{(bitmapFlags4c >> 25u) & 3u, (bitmapFlags4c >> 27u) & 3u}};
    return {{(samplerFlags >> 3u) & 3u, (samplerFlags >> 5u) & 3u}};
}

constexpr unsigned NativeWorldMaximumFiltering(std::uint32_t quality) {
    // CSystemConfigDisplay::FilterAnisoGetTexFilterFromQ (004372b0).
    return quality == 0u ? 1u : quality == 1u ? 2u : 3u;
}

struct NativeWorldSamplerState {
    std::array<unsigned, 3u> address{};
    unsigned filtering = 0u;
    unsigned mipFiltering = 0u;
    unsigned minimumMipLevel = 0u;
    float lodBias = 0.0f;
    std::uint32_t borderColor = 0u;
    bool treeMipLodBias = false;
};

constexpr NativeWorldSamplerState NativeWorldSampler(
        std::uint32_t flags, std::uint32_t bitmapFlags4c,
        std::uint32_t bitmapFlags50, std::uint32_t bitmapFlags54,
        float samplerBias, float bitmapBias, std::uint32_t borderColor,
        unsigned maximumFiltering, float minimumLodBias = -2.0f) {
    NativeWorldSamplerState state;
    const auto uv = NativeWorldSamplerAddress(flags, bitmapFlags4c);
    state.address = {{uv[0], uv[1], (flags & 1u) != 0u
            ? (bitmapFlags54 >> 8u) & 3u : (flags >> 11u) & 3u}};
    const unsigned filter = (flags & 1u) != 0u
            ? (bitmapFlags50 >> 21u) & 3u : (flags >> 1u) & 3u;
    state.filtering = maximumFiltering == 4u && filter != 0u
            ? 3u : std::min(filter, maximumFiltering);
    state.mipFiltering = (bitmapFlags4c & 0x100000u) == 0u
            ? 0u : state.filtering < 2u ? 1u : 2u;
    state.minimumMipLevel = (flags >> 13u) & 15u;
    state.treeMipLodBias = (flags & 0x80u) != 0u;
    // RecordNewStageBegin marks tree-LOD stages and records zero bias;
    // their per-tree value is applied separately at draw time.
    const float bias = state.treeMipLodBias ? 0.0f
            : NativeWorldSamplerLodBias(flags, samplerBias, bitmapBias);
    state.lodBias = bias <= minimumLodBias ? minimumLodBias : bias;
    state.borderColor = borderColor;
    return state;
}

constexpr std::array<WorldMaterialSamplerBinding, 3u>
NativeWorldMaterialSamplerBindings(int materialMode) {
    if (materialMode == 4) {
        // TSelfI TDiffA PX2 keeps Advert and Mask filtering independent.
        return {{{0u, "Advert"}, {14u, "Mask"}, {}}};
    }
    if (materialMode == 14) {
        // Native IslandHighway draw 9293 binds its inherited bitmap filter
        // through the Diffuse keeper; it has no Clouds or Specular role.
        return {{{0u, "Diffuse"}, {}, {}}};
    }
    if (materialMode == 31) {
        return {{{0u, "Diffuse"}, {4u, "SelfIllum"}, {}}};
    }
    if (materialMode == 32) {
        return {{{0u, "Diffuse"}, {10u, "TransluRGB"}, {}}};
    }
    if (materialMode == 5 || materialMode == 36 || materialMode == 61 || materialMode == 62) {
        return {{{0u, "Diffuse"}, {2u, "Normal"}, {3u, "Specular"}}};
    }
    if (materialMode == 22) {
        return {{{0u, "FenceA"}, {9u, "FadeXZ"}, {}}};
    }
    return {};
}

constexpr std::array<WorldMaterialSamplerBinding, 2u>
NativeWorldClassicSamplerBindings(int materialMode) {
    // TDiff PX2 and its Trans/NormY programs, and TDiffG PX2 CSpecL's,
    // sample independent keepers.
    if ((materialMode >= 13 && materialMode <= 17) || materialMode == 38) {
        return {{{0u, "Diffuse"}, {8u, "Clouds"}}};
    }
    // PreLight PC3 samples its Diffuse keeper with the bitmap's own
    // addressing (IslandTunnelCircular's end caps mirror V below 0).
    if (materialMode == 39) return {{{0u, "Diffuse"}}};
    return {};
}

constexpr std::array<WorldMaterialSamplerBinding, 4u>
NativeWorldWaterSamplerBindings(int materialMode) {
    // SeaTransPC3 and SeaTransMultiY_PC3 declare four independent keepers.
    // Filtering and capture addressing must not inherit shared texture defaults.
    if (materialMode == 20 || materialMode == 30) {
        return {{{2u, "Normal"}, {19u, "Reflect"}, {7u, "Fresnel"}, {20u, "Refrac"}}};
    }
    return {};
}

constexpr bool NativeWorldPromotesTrilinear(
        bool /*authoredLighting*/, bool /*startLogo*/, bool /*transparent*/) {
    // Lighting and blending do not select filtering. Opaque cutout keepers
    // can be trilinear too; resolve automatic filtering from their bitmap.
    return false;
}

inline float NativeWorldSamplerAnisotropy(
        bool requested, bool promoteTrilinear,
        float configured, float hardwareMaximum) {
    return requested || promoteTrilinear
            ? std::max(1.0f, std::min(configured, hardwareMaximum))
            : 1.0f;
}

inline bool NativeWorldUsesAuthoredLighting(std::string_view modelPath) {
    // These presets support complete baked RGB lighting. The resolved day
    // specular shader instead takes the ambient/occlusion path below.
    return modelPath == "Techno2\\Media\\Material\\"
                        "TDiff_Spec_Nrm TOcc CSpecSoft NoLightV.Material.Gbx" ||
           modelPath == "Techno2\\Media\\Material\\"
                        "PDiff PDiff PA TOcc PX2 Grass NoLightV.Material.Gbx";
}

inline bool NativeWorldUsesAmbientOcclusion(
        std::string_view modelPath, std::string_view shaderPath) {
    // NoLightV selects the vertex program, not the mood's pixel lighting.
    // The day TOcc program skips PreLightGen but retains cube ambient,
    // authored scalar occlusion and shadowed directional lighting.
    return modelPath == "Techno2\\Media\\Material\\"
                        "TDiff_Spec_Nrm TOcc CSpecSoft NoLightV.Material.Gbx" &&
           shaderPath == "Techno2\\Media\\Shader\\"
                         "TDiff_Spec_Nrm TOcc CSpecSoft PC3.Shader.Gbx";
}

constexpr float NativeGrassLightingScale(int /*materialMode*/, bool /*authoredLighting*/) {
    // Every grass pixel program (Grass TOcc NoLightGenP, generated Grass
    // PC3) embeds 8 in its scale constant.
    return 8.0f;
}

inline std::int32_t NativeWorldLightingInputIndex(
        int materialMode, std::int32_t lightingTextureIndex,
        std::int32_t occlusionTextureIndex) {
    // The captured VHigh PC3 draw binds the authored Lighting bitmap for the
    // specular world modes. Its RGB is additive light and alpha is occlusion.
    return materialMode == 5 || materialMode == 36
            ? lightingTextureIndex
            : occlusionTextureIndex;
}

} // namespace foreverviewer

#endif
