#include "engine/rendering/plug_tree_pack_shader.h"

#include <cstddef>
#include <string>
#include <vector>

#include "engine/rendering/plug_material.h"
#include "engine/rendering/plug_shader.h"
#include "engine/rendering/plug_tree.h"
#include "engine/rendering/plug_visual.h"
#include "engine/rendering/plug_visual_brother_merge.h"

namespace {

constexpr u32 PackShaderMask = 0x00c00000u;

struct PackCandidate {
    CPlugShader *shader = nullptr;
    CPlugMaterial *material = nullptr;
    const CPlugTree::SFlags *treeState = nullptr;
};

struct TraversalChild {
    CPlugTree *tree = nullptr;
    bool visualClearedByMerge = false;
};

void RewriteNearestMipParent(CPlugTree *tree) {
    CPlugTreeVisualMip *mip = nullptr;
    for (CPlugTree *parent = tree->ParentTree(); parent != nullptr;
         parent = parent->ParentTree()) {
        mip = dynamic_cast<CPlugTreeVisualMip *>(parent);
        if (mip != nullptr) {
            break;
        }
    }
    if (mip == nullptr) {
        return;
    }

    for (unsigned long level = mip->LevelCount(); level != 0u; --level) {
        const unsigned long index = level - 1u;
        const double scaled =
                static_cast<double>(index) * static_cast<double>(0.01f);
        const float farZ = static_cast<float>((scaled + 1.0) * 2000.0);
        mip->SetLevelFarZ(index, farZ);
    }
}

bool ProbeCanBePacked(CPlugTree *tree,
                      bool treeAlwaysHighQuality,
                      bool visualClearedByMerge,
                      PackCandidate *outCandidate) {
    if (tree == nullptr || visualClearedByMerge) {
        return false;
    }

    CPlugShader *shader = tree->Shader();
    if (shader == nullptr ||
        (shader->ArchiveFlags() & PackShaderMask) != 0u) {
        return false;
    }
    CPlugMaterial *material = tree->Material();
    if (material == nullptr ||
        tree->State().renderBeforeFidParametrization) {
        return false;
    }

    CPlugVisual *visual = tree->Visual();
    if (visual == nullptr) {
        return false;
    }
    const bool isSprite = visual->IsSprite();
    if (!isSprite &&
        dynamic_cast<CPlugVisualIndexedTriangles *>(visual) != nullptr) {
        if (outCandidate != nullptr) {
            outCandidate->shader = shader;
            outCandidate->material = material;
            outCandidate->treeState = &tree->State();
        }
        return true;
    }

    if (treeAlwaysHighQuality && isSprite) {
        RewriteNearestMipParent(tree);
    }
    return false;
}

bool CanMerge(const PackCandidate &current,
              const PackCandidate &previous,
              bool sameShader) {
    if (!sameShader ||
        current.material == previous.material ||
        current.treeState == nullptr || previous.treeState == nullptr) {
        return false;
    }
    const CPlugTree::SFlags &currentState = *current.treeState;
    const CPlugTree::SFlags &previousState = *previous.treeState;
    return currentState.visible == previousState.visible &&
           currentState.castsShadows == previousState.castsShadows &&
           !currentState.usesLocation && !previousState.usesLocation;
}

void PackShaderRecur(CPlugTree *tree, bool treeAlwaysHighQuality) {
    if (tree == nullptr) {
        return;
    }

    std::vector<TraversalChild> children;
    children.reserve(tree->GetChildCount());
    for (unsigned long index = 0u; index < tree->GetChildCount(); ++index) {
        children.push_back({tree->GetChild(index), false});
    }

    if (dynamic_cast<CPlugTreeVisualMip *>(tree) == nullptr) {
        std::size_t currentIndex = 0u;
        while (currentIndex < children.size()) {
            TraversalChild &currentChild = children[currentIndex];
            PackCandidate current;
            const bool currentPackable = ProbeCanBePacked(
                    currentChild.tree, treeAlwaysHighQuality,
                    currentChild.visualClearedByMerge, &current);
            bool merged = false;
            if (currentPackable) {
                for (std::size_t previousIndex = 0u;
                     previousIndex < currentIndex; ++previousIndex) {
                    TraversalChild &previousChild = children[previousIndex];
                    PackCandidate previous;
                    if (ProbeCanBePacked(
                                previousChild.tree, treeAlwaysHighQuality,
                                previousChild.visualClearedByMerge,
                                &previous) &&
                        CanMerge(current, previous,
                                 current.shader == previous.shader)) {
                        currentChild.visualClearedByMerge = true;
                        merged = true;
                        break;
                    }
                }
            }

            if (merged && currentChild.tree->GetChildCount() == 0u) {
                children.erase(children.begin() + currentIndex);
            } else {
                ++currentIndex;
            }
        }
    }

    for (const TraversalChild &child : children) {
        PackShaderRecur(child.tree, treeAlwaysHighQuality);
    }
}

bool SameLoadedShader(const CPlugTree &current, const CPlugTree &previous) {
    if (current.Shader() == previous.Shader()) {
        return true;
    }
    const CPlugMaterial *currentMaterial = current.Material();
    const CPlugMaterial *previousMaterial = previous.Material();
    if (currentMaterial == nullptr || previousMaterial == nullptr) {
        return false;
    }
    const auto &currentDefinition = currentMaterial->ReplayRenderDefinition();
    const auto &previousDefinition = previousMaterial->ReplayRenderDefinition();
    const auto &currentPath = currentDefinition.ShaderSelectedPath().empty()
            ? currentDefinition.ShaderPlainPath() : currentDefinition.ShaderSelectedPath();
    const auto &previousPath = previousDefinition.ShaderSelectedPath().empty()
            ? previousDefinition.ShaderPlainPath() : previousDefinition.ShaderSelectedPath();
    if (currentPath.empty() || currentPath != previousPath) {
        return false;
    }
    if (currentDefinition.ShaderFillValueParameter() !=
        previousDefinition.ShaderFillValueParameter()) return false;
    const bool currentParameters = !current.MaterialPreservesDirectShader() ||
            current.Shader() == currentMaterial->ReplayArchiveShader();
    const bool previousParameters = !previous.MaterialPreservesDirectShader() ||
            previous.Shader() == previousMaterial->ReplayArchiveShader();
    if (!currentParameters || !previousParameters) {
        // An unrelated direct shader cannot inherit its metadata holder's
        // resource identity. Only the identical-pointer case above is proven.
        return false;
    }
    const auto &currentPasses = currentDefinition.ShaderPasses();
    const auto &previousPasses = previousDefinition.ShaderPasses();
    if (currentPasses.size() != previousPasses.size()) return false;
    for (std::size_t index = 0u; index < currentPasses.size(); ++index) {
        if (currentPasses[index].vertexProgram.skippedSamplers !=
                    previousPasses[index].vertexProgram.skippedSamplers ||
            currentPasses[index].pixelProgram.skippedSamplers !=
                    previousPasses[index].pixelProgram.skippedSamplers) return false;
    }
    // Archive placeholders are per-material; native ShaderLoadFromFidParam
    // (00871200) shares the parameterized resource. Use the VPacker identity,
    // not the shader filename alone.
    return currentDefinition.ShaderBitmapParameters() == previousDefinition.ShaderBitmapParameters() &&
           currentDefinition.ShaderFlagsParameter() == previousDefinition.ShaderFlagsParameter();
}

void ReplacePrototypeVisual(CPlugTree *tree,
                            CPlugVisual *original,
                            CPlugVisual *replacement) {
    if (tree->Visual() == original) {
        CPlugMaterial *material = tree->Material();
        const bool preservesShader = tree->MaterialPreservesDirectShader();
        tree->SetVisual(replacement, tree->Shader(), nullptr, 0);
        if (preservesShader) {
            tree->SetMaterialPreserveShader(material);
        } else if (material != nullptr) {
            tree->SetMaterial(material);
        }
    }
    for (unsigned long index = 0u; index < tree->GetChildCount(); ++index) {
        ReplacePrototypeVisual(tree->GetChild(index), original, replacement);
    }
}

unsigned MergeShaderRecur(CPlugTree *root, CPlugTree *tree, bool treeAlwaysHighQuality) {
    unsigned mergedCount = 0u;
    if (dynamic_cast<CPlugTreeVisualMip *>(tree) == nullptr) {
        unsigned long currentIndex = 0u;
        while (currentIndex < tree->GetChildCount()) {
            CPlugTree *currentTree = tree->GetChild(currentIndex);
            PackCandidate current;
            bool merged = false;
            if (ProbeCanBePacked(currentTree, treeAlwaysHighQuality, false, &current)) {
                for (unsigned long previousIndex = 0u;
                     previousIndex < currentIndex; ++previousIndex) {
                    CPlugTree *previousTree = tree->GetChild(previousIndex);
                    PackCandidate previous;
                    if (!ProbeCanBePacked(previousTree, treeAlwaysHighQuality, false, &previous) ||
                        !CanMerge(current, previous, SameLoadedShader(*currentTree, *previousTree))) {
                        continue;
                    }
                    // These prototypes also carry non-render state. Do not
                    // delete a mixed-purpose leaf through the render-only path.
                    if (currentTree->GetChildCount() == 0u &&
                        (currentTree->Surface() != nullptr || currentTree->FunctionTree() != nullptr ||
                         currentTree->Generator() != nullptr || currentTree->LightDefinition() != nullptr)) {
                        break;
                    }
                    int prelightIndex = -1;
                    for (const auto &bitmap : previous.material->ReplayRenderDefinition().Bitmaps()) {
                        if (bitmap.samplerName == "PreLightGen" && bitmap.textureCoordinateIndex) {
                            prelightIndex = static_cast<int>(*bitmap.textureCoordinateIndex);
                            break;
                        }
                    }
                    CPlugVisual *original = previousTree->Visual();
                    std::unique_ptr<CPlugVisual> replacement = MergeNativeBrotherVisuals(
                            *static_cast<CPlugVisualIndexedTriangles *>(original),
                            *static_cast<CPlugVisualIndexedTriangles *>(currentTree->Visual()),
                            prelightIndex);
                    if (replacement == nullptr) {
                        // Do not merge into a later sibling when the native
                        // first match uses a not-yet-supported geometry layout.
                        break;
                    }
                    // PackShaderRecur (0085448b) resets AddMerge's temporary
                    // split buffer before the surviving provider reaches VPacker.
                    replacement->SetNativeSplits(0u, {});
                    CMwNodRef<CPlugVisual> retained(replacement.release());
                    ReplacePrototypeVisual(root, original, retained.Get());
                    currentTree->SetVisual(nullptr, nullptr, nullptr, 0);
                    merged = true;
                    ++mergedCount;
                    break;
                }
            }
            if (merged && currentTree->GetChildCount() == 0u) {
                tree->DeleteChild(currentIndex);
            } else {
                ++currentIndex;
            }
        }
    }
    for (unsigned long index = 0u; index < tree->GetChildCount(); ++index) {
        mergedCount += MergeShaderRecur(root, tree->GetChild(index), treeAlwaysHighQuality);
    }
    return mergedCount;
}

} // namespace

void ApplyNativePackBrotherShaderMipDistances(
        CPlugTree *tree,
        bool treeAlwaysHighQuality) {
    if (!treeAlwaysHighQuality) {
        return;
    }
    PackShaderRecur(tree, treeAlwaysHighQuality);
}

unsigned ApplyNativePackBrotherShaders(CPlugTree *tree, bool treeAlwaysHighQuality) {
    if (tree == nullptr) {
        return 0u;
    }
    const unsigned mergedCount = MergeShaderRecur(tree, tree, treeAlwaysHighQuality);
    if (mergedCount != 0u) {
        tree->UpdateBoundingBox(0);
    }
    return mergedCount;
}
