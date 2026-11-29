#include "engine/scene/static_scene_water_planes.h"

#include "engine/core/native_category_buffer.h"
#include "engine/rendering/plug_shader.h"
#include "engine/rendering/plug_tree.h"
#include "engine/rendering/plug_visual.h"
#include "engine/scene/static_scene_model.h"
#include "format/archive/archive_class_ids.h"

#include <algorithm>
#include <tuple>

namespace {
using NativeWaterGeometry::Plane;
using NativeWaterGeometry::Pose;
constexpr Pose Identity{1,0,0,0,1,0,0,0,1,0,0,0};

Pose NativePose(const GmIso4 &iso) {
    const auto &m = iso.rotation;
    return {m.basisX.x, m.basisY.x, m.basisZ.x,
            m.basisX.y, m.basisY.y, m.basisZ.y,
            m.basisX.z, m.basisY.z, m.basisZ.z,
            iso.translation.x, iso.translation.y, iso.translation.z};
}

Pose TreeToRoot(const CPlugTree &tree, const CPlugTree *stop) {
    if (const auto *parent = tree.ParentTree(); parent != nullptr && parent != stop) {
        const auto pose = TreeToRoot(*parent, stop);
        return tree.State().usesLocation
                ? NativeVisualTransform::Compose(NativePose(tree.LocalIso()), pose) : pose;
    }
    return tree.State().usesLocation ? NativePose(tree.LocalIso()) : Identity;
}

struct Corpus {
    std::optional<Plane> plane;
    std::size_t category;
    std::optional<StaticSceneLifetime> lifetime;
};

std::size_t CorpusCategory(const CHmsItem::Properties &properties) {
    // GetCorpusCat (0053bc20) tests AL, the shadow count, not the
    // independent collision/runtime 'active' property.
    if (properties.background) return 4u;
    if (properties.shadowTexCastedCount != 0u) return properties.visionStatic ? 1u : 2u;
    return properties.visionStatic ? 0u : 3u;
}
} // namespace

std::optional<Plane> NativeWaterCorpusPlane(CPlugTree &root, const GmIso4 &location) {
    CPlugTree::CIteratorShader shaders(&root, CPlugTree::CIteratorTree::Mode_IncludeRoot);
    while (shaders.HasNext()) {
        CPlugTree *tree = nullptr;
        auto *shader = shaders.GetNextShader(&tree);
        const auto *provider = tree != nullptr ? tree->Visual() : nullptr;
        if (shader == nullptr || provider == nullptr ||
            (shader->ArchiveFlags() & 0x00c00000u) != 0x00800000u ||
            shader->FindBitmapRenderByClassId(TMNF_CLASS_CPlugBitmapRenderWater,
                    nullptr, nullptr) == nullptr) continue;
        // A composite clip's wrapper belongs to the portable collision model,
        // not to each separate native render solid's parent chain.
        return NativeWaterGeometry::CorpusPlane(TreeToRoot(*tree, root.ParentTree()),
                NativePose(location), provider->BoundingBox().center.y);
    }
    return std::nullopt;
}

NativeWaterGeometry::PlaneTable BuildNativeSceneWaterPlanes(
        const StaticSceneModelCollection &models, float tileHeight) {
    std::vector<Corpus> corpuses;
    const auto append = [&](const StaticSceneModel &model) {
        const auto *solid = model.Prototype().SourceSolid();
        auto *root = solid != nullptr ? solid->CollisionTree() : nullptr;
        if (root == nullptr) return;
        CHmsItem item;
        item.ApplyBlockMobilDefaults();
        const auto &properties = model.RenderItemProperties();
        const auto category = CorpusCategory(properties ? *properties : item.GetProperties());
        const auto add = [&](CPlugTree &tree) {
            corpuses.push_back({NativeWaterCorpusPlane(tree, model.WorldIso()),
                    category, model.Lifetime()});
        };
        if (!model.RenderCorpusesUseChildSolids()) {
            add(*root);
        } else {
            // ClipAssetPlacements already retains CreateMobilForClip's
            // primary/ReplaceByLastAt submobil order. Do not reorder it again.
            for (u32 i = 0u; i < root->GetChildCount(); ++i) add(*root->GetChild(i));
        }
    };
    for (const auto &model : models.Models()) append(model);
    for (const auto &model : models.RetiredRenderModels()) append(model);

    NativeCategoryBuffer<Corpus, 5> initial;
    std::vector<const Corpus *> added;
    for (auto &corpus : corpuses) {
        if (corpus.lifetime) added.push_back(&corpus);
        else initial.Add(corpus, corpus.category);
    }
    NativeWaterGeometry::PlaneTable table;
    // ChallengeCreateSceneGraph (005fe560) enables collection after loading
    // the archived scene but before UpdateBlockMobils and AddClipsToScene.
    table.SetTileHeight(tileHeight, [&](auto visit) {
        initial.ForEach([&](const Corpus &corpus) { visit(corpus.plane); });
    });
    std::stable_sort(added.begin(), added.end(), [](const Corpus *a, const Corpus *b) {
        return std::tie(a->lifetime->added, a->lifetime->componentOrder) <
                std::tie(b->lifetime->added, b->lifetime->componentOrder);
    });
    // Retired corpuses still append: RemoveCorpus never erases their planes,
    // and this scene-construction path does not change tile height again.
    for (const auto *corpus : added) table.AddCorpus(corpus->plane);
    return table;
}
