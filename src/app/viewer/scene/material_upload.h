#pragma once

// What uploading the scene's materials shares between its steps: the mood's
// bitmap remaps and pack, the textures uploaded so far by path, the native
// passes and authored shader sources already loaded, and the per-material
// output-alpha and shadow bitmaps the bitmap uploads read.

#include "app/viewer/scene/scene_upload.h"
#include "engine/game/material_render_definition.h"
#include "format/materials/skin_material_remap_catalog.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class CPlugFilePack;
class CPlugShader;

namespace foreverviewer {

class AuthoredPreLight;
class AuthoredTSelfI;
class AuthoredWorldPass;
struct AuthoredFixedPassPrograms;

struct MaterialUpload {
    SceneUpload &upload;
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    // The native world resources' retained passes (loaded once, on demand).
    bool triedNativeWorldResources = false;
    std::unordered_map<CPlugShader *, std::shared_ptr<AuthoredWorldPass>> nativeWorldPasses{};
#endif
    // Per material, whether its UV functions are the projected clouds'.
    std::vector<bool> nativeCloudUvMaterials{};
    // Per material, whether clouds draw with it (their shaders load with
    // LightOcc when the clouds' light occlusion renders).
    std::vector<bool> cloudMaterials{};
    // The mood's UV function and bitmap remaps, and its bitmap pack.
    std::unordered_map<std::string, std::vector<MaterialRenderShaderUvFunctionDefinition>> remappedUvFunctions{};
    std::vector<GameSkinRemapRule> moodBitmapRemaps{};
    std::shared_ptr<const CPlugFilePack> moodBitmapPack{};
    // The textures uploaded so far, by path and flags.
    std::unordered_map<std::string, std::int32_t> installedTextures{};
    // Row-reversed copies of uploaded textures, by the original's index.
    std::unordered_map<std::int32_t, std::int32_t> nativeRowsTextures{};
    // The material being uploaded: its output-alpha and shadow bitmaps.
    const forevervalidator::experimental::PhysicsSandboxMaterialBitmap *outputAlphaBitmap = nullptr;
    const forevervalidator::experimental::PhysicsSandboxMaterialBitmap *shadowBitmap = nullptr;
    std::int32_t shadowTextureIndex = -1;
    std::optional<bool> outputAlphaEligibility{};
    // Per material, whether a vehicle particle model draws with it.
    std::vector<bool> vehicleParticleMaterials{};
    // Per material, whether a static zone object draws with it under active
    // prelight (its shader then loads with PreLightV=1).
    std::optional<std::vector<bool>> prelitMaterials{};
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    // The authored shaders' common sources (vertex, pixel) and the authored
    // programs made so far, by source.
    std::array<std::string, 2> authoredCommon{};
    bool authoredCommonLoaded = false;
    std::unordered_map<std::string, std::shared_ptr<AuthoredPreLight>> authoredPreLightCache{};
    std::unordered_map<std::string, std::shared_ptr<AuthoredTSelfI>> authoredTSelfICache{};
    // Fixed-function program pairs compiled so far, by their texts.
    std::unordered_map<std::string, std::shared_ptr<AuthoredFixedPassPrograms>> fixedPrograms{};
#endif
};

}  // namespace foreverviewer
