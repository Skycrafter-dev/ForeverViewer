#include "engine/game/fixed_advertising.h"

#include <algorithm>
#include <memory>
#include <string_view>

#include "engine/game/material_render_definition.h"
#include "engine/rendering/plug_material.h"
#include "engine/rendering/plug_tree.h"

namespace {

bool SameLogicalFid(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) return false;
    const auto normalize = [](char c) {
        if (c == '/') return '\\';
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
    };
    return std::equal(left.begin(), left.end(), right.begin(),
                      [&](char a, char b) { return normalize(a) == normalize(b); });
}

const MaterialRenderBitmapDefinition *SelectedBitmap(
        const MaterialRenderDefinition &definition) {
    const auto &bitmaps = definition.Bitmaps();
    for (const char *name : {"Advert", "Diffuse"}) {
        const auto bitmap = std::find_if(bitmaps.begin(), bitmaps.end(),
                [&](const auto &value) { return value.samplerName == name; });
        if (bitmap != bitmaps.end()) return &*bitmap;
        // A present but unresolved Advert layer must not fall back to Diffuse.
        for (const auto &apply : definition.ShaderTextureApplies()) {
            if (apply.samplerName == name) return nullptr;
        }
    }
    return nullptr;
}

void ApplyTree(CPlugTree &tree, const FixedAdvertisingDefinition &advertising,
               bool occlusionQueriesSupported, bool materialMoodIsNight) {
    const CPlugShader *shader = tree.Shader();
    if (shader == nullptr || !tree.IsVisible()) return;
    const CPlugMaterial *material = tree.Material();
    const MaterialRenderDefinition *definition = shader->ReplayRenderDefinition();
    if (material != nullptr &&
        (!tree.MaterialPreservesDirectShader() ||
         shader == material->ReplayArchiveShader() || definition == nullptr)) {
        definition = &material->ReplayRenderDefinition();
    }
    if (materialMoodIsNight && material != nullptr &&
        material->ReplayRenderDefinition().NightVariant() != nullptr) {
        definition = material->ReplayRenderDefinition().NightVariant();
    }
    if (definition == nullptr || definition->ShaderDisabled()) return;
    const auto *bitmap = SelectedBitmap(*definition);
    if (bitmap == nullptr || !advertising.ContainsImage(bitmap->imagePlainPath)) return;

    if (occlusionQueriesSupported &&
        (!definition->ShaderPlainPath().empty() ||
         !definition->ShaderSelectedPath().empty())) {
        // Reload the same FID with its existing parameters plus FillValue=1.
        // The decoded definition owns the original selected bitmap bindings;
        // copying it preserves the native post-reload SetBitmap operation.
        MaterialRenderDefinition replacement = *definition;
        replacement.SetShaderFillValueParameter(1u);
        auto holder = MakeMwNod<CPlugMaterial>();
        holder->SetReplayRenderDefinition(replacement);
        if (material != nullptr) holder->SetSurfaceMaterialId(material->SurfaceMaterialId());
        tree.SetShader(holder->ReplayArchiveShader());
        tree.SetMaterialPreserveShader(holder.Get());
    }
    auto state = tree.State();
    state.renderBeforeFidParametrization = true; // Native tree bit 0x1000.
    tree.ApplyLoadedState(state);
}

} // namespace

bool FixedAdvertisingDefinition::ContainsImage(const std::string &logicalPath) const {
    if (logicalPath.empty()) return false;
    const std::size_t count = retainAllImages ? imagePaths.size()
            : std::min<std::size_t>(13u, imagePaths.size());
    for (std::size_t i = 0u; i < count; ++i) {
        if (SameLogicalFid(imagePaths[i], logicalPath)) return true;
    }
    return false;
}

void ApplyNativeFixedAdvertising(CPlugTree *root,
                                 const FixedAdvertisingDefinition &definition,
                                 bool occlusionQueriesSupported,
                                 bool materialMoodIsNight) {
    if (root == nullptr) return;
    ApplyTree(*root, definition, occlusionQueriesSupported, materialMoodIsNight);
    for (u32 i = 0u; i < root->GetChildCount(); ++i) {
        ApplyNativeFixedAdvertising(root->GetChild(i), definition,
                                    occlusionQueriesSupported, materialMoodIsNight);
    }
}
