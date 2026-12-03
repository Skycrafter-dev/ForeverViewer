#pragma once

// Small facts of a material that draws read: whether the race draws it
// (and in which passes), its tint, the Bay shop signs' animation and its
// native alpha tests.

#include "app/viewer/native_untextured_vertex_material.h"
#include "app/viewer/native_world_render_state.h"
#include "app/viewer/renderer_shared.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <string>

namespace foreverviewer {

inline glm::vec4 MaterialTint(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &) {
    // CPlugShaderApply's default SMaterial is white. Collision surface IDs
    // do not select a render color when a tree has no authored material.
    return {1.0f, 1.0f, 1.0f, 1.0f};
}

// The period of a Bay shop sign material's animation (0: none).
inline float BaySignPeriod(const std::string &path) {
    float period = 0.0f;
    if (path.find("BayShopsSignsFastB.Material") != std::string::npos) {
        period = 1.13f;
    } else if (path.find("BayShopsSignsSlowB.Material") !=
                       std::string::npos) {
        period = 10.5f;
    } else if (path.find("BayShopsSignsFast.Material") !=
                       std::string::npos) {
        period = 1.59f;
    } else if (path.find("BayShopsSignsMedium.Material") !=
                       std::string::npos) {
        period = 5.931f;
    } else if (path.find("BayShopsSignsSlow.Material") !=
                       std::string::npos) {
        period = 9.85f;
    }
    return period;
}

inline std::array<float, 2u> BaySignAnimation(const std::string &path,
                                       std::uint32_t adapterTimeMs) {
    return BaySignAnimationWithPeriod(BaySignPeriod(path), adapterTimeMs);
}

using NativeAlphaState = NativeWorldAlphaState;

inline NativeAlphaState NativeAlphaTest(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material,
        bool hasDiffuseTexture, std::uint32_t effectiveShaderApplyField) {
    return NativeWorldAlphaTest(effectiveShaderApplyField,
                               hasDiffuseTexture, material.transparent);
}

inline bool IsRaceHiddenMaterial(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material) {
    // Construction solids retain this editor picking pass, but the race
    // scene never submits it.
    return material.sourcePath ==
                    "Techno\\Media\\Material\\EditorHelpers.Material.Gbx" ||
            material.shaderPath ==
                    "Interface\\Media\\Shader\\EditorHelpers.Shader.Gbx" ||
            material.shaderPath ==
                    "Techno\\Media\\Shader\\EditorHelpersPC3.Shader.Gbx";
}

inline bool IsRaceColorHiddenMaterial(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material) {
    // Shadow-caster surfaces participate in the depth pass only. The native
    // renderer does not submit them to the race color passes.
    return material.shaderDisabled || IsRaceHiddenMaterial(material) ||
            material.shaderPath ==
                    "Speed\\Media\\Shader\\ShadowCaster.Shader.Gbx" ||
            material.shaderPath ==
                    "Effects\\Media\\Shader\\Invisible.Shader.Gbx";
}

inline bool UsesSourceAlphaAdditiveBlend(
        std::uint32_t effectiveShaderApplyField) {
    // EGxBlendFactor 4 maps to D3DBLEND_SRCALPHA and factor 1 maps to
    // D3DBLEND_ONE in CVisionViewportDx9::BlendFactor.
    return (effectiveShaderApplyField & 0x1fu) == 4u &&
            ((effectiveShaderApplyField >> 5u) & 0x1fu) == 1u;
}

inline bool HasRenderableMaterialDefinition(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material) {
    return !material.sourcePath.empty() || !material.modelPath.empty() ||
            !material.shaderPath.empty() || !material.bitmaps.empty() ||
            !material.shaderPasses.empty() || material.hasGenericMaterial;
}

inline bool CastsInShadowPass(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material) {
    // Shadow_RenderCaster forces the depth shader for the ordinary corpus,
    // then replays delayed transparent visuals. Water and additive effects
    // are not members of the native caster corpus.
    return !IsRaceHiddenMaterial(material) &&
            HasRenderableMaterialDefinition(material) &&
            material.shaderPath !=
                    "Effects\\Media\\Shader\\Invisible.Shader.Gbx" &&
            !material.water && !material.additive;
}

inline NativeAlphaState NativeShadowAlphaTest(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material,
        bool hasDiffuseTexture) {
    return foreverviewer::NativeShadowAlphaTest(
            material.shaderApplyField, hasDiffuseTexture,
            material.shaderApplyField2);
}

}  // namespace foreverviewer
