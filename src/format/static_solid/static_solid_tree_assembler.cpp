#include "format/static_solid/static_solid_tree_assembler.h"
#include <cstdio>
#include <cstdlib>
#include <string.h>

#include "format/static_solid/static_solid_archive_graph.h"
#include "format/static_solid/static_solid_archive_node_kind.h"
#include <new>
void StaticSolidTreeAssembler::SolidRootDirectory::Clear() {
    roots.clear();
}

void StaticSolidTreeAssembler::SolidRootDirectory::Install(
        CGameCtnReplayStaticSolidArchiveNodeIdentity solid,
        CPlugTree *root,
        const CGameCtnReplayStaticSolidArchiveSolidPhysicsDefinition *physical,
        u32 lightMapBlockCount) {
    if (!solid.IsValid() || root == nullptr) {
        return;
    }
    for (Root &entry : roots) {
        if (entry.solid.Matches(solid)) {
            entry.tree = root;
            entry.physical = physical;
            entry.lightMapBlockCount = lightMapBlockCount;
            return;
        }
    }
    try {
        roots.push_back(Root{solid, root, physical, lightMapBlockCount});
    } catch (const std::bad_alloc &) {
    }
}

CPlugTree *
StaticSolidTreeAssembler::SolidRootDirectory::RootForPayload(
        StaticSolidArchiveId payload) const {
    for (const Root &entry : roots) {
        if (entry.solid.MatchesPayload(payload) &&
            entry.solid.ArchiveIndex() == 0u) {
            return entry.tree;
        }
    }
    for (const Root &entry : roots) {
        if (entry.solid.MatchesPayload(payload)) {
            return entry.tree;
        }
    }
    return nullptr;
}

const CGameCtnReplayStaticSolidArchiveSolidPhysicsDefinition *
StaticSolidTreeAssembler::SolidRootDirectory::
        PhysicalForPayload(
                StaticSolidArchiveId payload) const {
    for (const Root &entry : roots) {
        if (entry.solid.MatchesPayload(payload) &&
            entry.solid.ArchiveIndex() == 0u) {
            return entry.physical;
        }
    }
    for (const Root &entry : roots) {
        if (entry.solid.MatchesPayload(payload)) {
            return entry.physical;
        }
    }
    return nullptr;
}

u32 StaticSolidTreeAssembler::SolidRootDirectory::
LightMapBlockCountForPayload(StaticSolidArchiveId payload) const {
    for (const Root &entry : roots) {
        if (entry.solid.MatchesPayload(payload) &&
            entry.solid.ArchiveIndex() == 0u) {
            return entry.lightMapBlockCount;
        }
    }
    for (const Root &entry : roots) {
        if (entry.solid.MatchesPayload(payload)) {
            return entry.lightMapBlockCount;
        }
    }
    return 0u;
}

int StaticSolidTreeAssembler::SolidRootDirectory::HasRoots()
        const {
    return !roots.empty();
}

void StaticSolidTreeAssembler::Free() {
    trees.Clear();
    solidRoots.Clear();
    treeCount = 0u;
}

int StaticSolidTreeAssembler::BuildTrees(
        const CGameCtnReplayStaticSolidArchiveNodeDirectory &nodes,
        const CGameCtnReplayStaticSolidArchiveTreeGraph &treeGraph) {
    if (nodes.Empty()) {
        return 1;
    }
    nodes.ForEachTree([&](u32, const auto &) {
        treeCount++;
        return 1;
    });
    if (treeCount == 0u) {
        return 1;
    }

    std::vector<u32> childCounts;
    try {
        childCounts.assign(treeCount, 0u);
        if (!trees.Allocate(treeCount)) {
            childCounts.clear();
            treeCount = 0u;
            return 0;
        }
    } catch (const std::bad_alloc &) {
        trees.Clear();
        childCounts.clear();
        treeCount = 0u;
        return 0;
    }

    u32 treeIndex = 0u;
    nodes.ForEachTree([&](u32,
                                  const CGameCtnReplayStaticSolidArchiveNode
                                          &node) {
        if (!trees.ConstructTree(treeIndex, node)) {
            return 0;
        }
        treeIndex++;
        return 1;
    });

    treeGraph.ForEachChildLink([&](
            const CGameCtnReplayStaticSolidArchiveTreeChildLink &link) {
        const u32 parentTree = TreeIndexForNode(link.ParentTree());
        const u32 childTree = TreeIndexForNode(link.ChildTree());
        if (parentTree == UINT32_MAX || childTree == UINT32_MAX) {
            return 1;
        }
        if (link.LinkKind() == 0u) {
            childCounts[parentTree]++;
        }
        return 1;
    });

    for (u32 i = 0; i < treeCount; i++) {
        if (childCounts[i] == 0u) {
            continue;
        }
        if (!trees.AllocateChildren(i, childCounts[i])) {
            return 0;
        }
    }

    treeGraph.ForEachChildLink([&](
            const CGameCtnReplayStaticSolidArchiveTreeChildLink &link) {
        const u32 parentTree = TreeIndexForNode(link.ParentTree());
        const u32 childTree = TreeIndexForNode(link.ChildTree());
        if (parentTree == UINT32_MAX || childTree == UINT32_MAX) {
            return 1;
        }
        const int connected = link.LinkKind() == 1u
                ? trees.ConnectMipLevel(parentTree, childTree, link.FarZ())
                : trees.ConnectChild(parentTree, childTree);
        if (!connected) {
            return 1;
        }
        return 1;
    });

    treeGraph.ForEachTreeState([&](
            const CGameCtnReplayStaticSolidArchiveTreeStateDefinition &state) {
        CPlugTree *tree = TreeForNode(state.Tree());
        if (tree == nullptr) {
            return 1;
        }
        state.ApplyTreeState(tree);
        return 1;
    });

    treeGraph.ForEachTreeFuncLink([&](
            CGameCtnReplayStaticSolidArchiveNodeIdentity treeNode,
            CGameCtnReplayStaticSolidArchiveNodeIdentity funcNode) {
        CPlugTree *tree = TreeForNode(treeNode);
        if (tree != nullptr) {
            const CPlugTreeFuncTransform *transform = treeGraph.FindFuncTransform(funcNode);
            if (transform != nullptr) tree->SetFuncTransform(*transform);
        }
        return 1;
    });

    treeGraph.ForEachTreeLightLink([&](
            const CGameCtnReplayStaticSolidArchiveTreeLightLink &link) {
        CPlugTree *tree = TreeForNode(link.Tree());
        if (tree != nullptr) {
            tree->SetLightDefinition(link.Definition());
        }
        return 1;
    });

    return 1;
}

CPlugTree *StaticSolidTreeAssembler::TreeAt(u32 index) {
    return index < treeCount ? trees.TreeAt(index) : nullptr;
}

CPlugTree *StaticSolidTreeAssembler::TreeForNode(
        CGameCtnReplayStaticSolidArchiveNodeIdentity tree) {
    const u32 treeIndex = TreeIndexForNode(tree);
    return treeIndex != UINT32_MAX ? TreeAt(treeIndex) : nullptr;
}

CPlugTree *StaticSolidTreeAssembler::CollisionRootForPayload(
        StaticSolidArchiveId payload) {
    return solidRoots.RootForPayload(payload);
}

CPlugTree *StaticSolidTreeAssembler::ModelRoot(
        StaticSolidArchiveId payload,
        std::optional<u32> treeNodeIndex) {
    return treeNodeIndex.has_value()
            ? TreeForNode(CGameCtnReplayStaticSolidArchiveNodeIdentity::
                                  FromPayloadAndArchiveIndex(
                                          payload, *treeNodeIndex))
            : CollisionRootForPayload(payload);
}

const CGameCtnReplayStaticSolidArchiveSolidPhysicsDefinition *
StaticSolidTreeAssembler::PhysicsDefinitionForPayload(
        StaticSolidArchiveId payload) {
    return solidRoots.PhysicalForPayload(payload);
}

u32 StaticSolidTreeAssembler::LightMapBlockCountForPayload(
        StaticSolidArchiveId payload) const {
    return solidRoots.LightMapBlockCountForPayload(payload);
}

const CGameCtnReplayStaticSolidArchiveSolidPhysicsDefinition *
StaticSolidTreeAssembler::PhysicsDefinitionForSolid(
        const CGameCtnReplayStaticSolidArchiveTreeGraph &treeGraph,
        CGameCtnReplayStaticSolidArchiveNodeIdentity solid) const {
    if (!solid.IsValid()) {
        return nullptr;
    }
    const CGameCtnReplayStaticSolidArchiveSolidPhysicsDefinition *physical =
            nullptr;
    treeGraph.ForEachSolidPhysicalDefinition([&](
            const CGameCtnReplayStaticSolidArchiveSolidPhysicsDefinition
                    &candidate) {
        if (candidate.MatchesSolid(solid)) {
            physical = &candidate;
        }
        return 1;
    });
    return physical;
}

int StaticSolidTreeAssembler::HasNodeMap() const {
    return trees.HasTrees();
}

int StaticSolidTreeAssembler::HasSolidRoots() const {
    return solidRoots.HasRoots();
}

u32 StaticSolidTreeAssembler::TreeCount() const {
    return treeCount;
}

void StaticSolidTreeAssembler::AttachSurface(
        CPlugTree *tree,
        CPlugSurface *surface) {
    if (tree != nullptr) {
        tree->SetSurface(surface);
    }
}

void StaticSolidTreeAssembler::LinkTreeToSurface(
        CGameCtnReplayStaticSolidArchiveNodeIdentity tree,
        CGameCtnReplayStaticSolidArchiveNodeIdentity surface,
        StaticSolidSurfaceAssembler &surfaces) {
    CPlugTree *treeObject = TreeForNode(tree);
    CPlugSurface *surfaceObject = surfaces.SurfaceForNode(surface);
    if (treeObject == nullptr || surfaceObject == nullptr) {
        return;
    }

    AttachSurface(treeObject, surfaceObject);
}

void StaticSolidTreeAssembler::ApplyTreeSourceLink(
        const CGameCtnReplayStaticSolidArchiveTreeSourceLink &link,
        const CGameCtnReplayStaticSolidArchiveNodeDirectory &nodes,
        StaticSolidSurfaceAssembler &surfaces) {
    if (link.HasVisual()) {
        CPlugTree *tree = TreeForNode(link.Tree());
        StaticSolidArchiveVisual *provider =
                surfaces.VisualProviderForNode(link.Visual());
        if (tree != nullptr && provider != nullptr) {
            AttachVisual(tree, provider->Visual());
        }
    }

    if (link.HasMaterialOrShader()) {
        CPlugTree *tree = TreeForNode(link.Tree());
        if (tree != nullptr) {
            CPlugMaterial *shaderMaterial = link.HasShaderNode()
                    ? surfaces.MaterialForNode(link.Shader())
                    : nullptr;
            CPlugMaterial *material = link.HasMaterialNode()
                    ? surfaces.MaterialForNode(link.Material())
                    : shaderMaterial;
            CPlugShader *shader = link.HasShaderNode()
                    ? surfaces.ShaderForNode(link.Shader())
                    : nullptr;
            // Some legacy source links can name a material-backed shader
            // resource rather than an inline CPlugShader definition. Keep
            // that as a narrow fallback, but do not conflate shader node ids
            // with material ids in the normal archive path.
            if (shader == nullptr && link.HasShaderNode()) {
                shader = shaderMaterial != nullptr
                        ? shaderMaterial->ReplayArchiveShader() : nullptr;
            }
            if (std::getenv("FOREVERVIEWER_MATERIAL_ARCHIVE") != nullptr) {
                std::fprintf(stderr,
                             "tree material link payload=%u tree=%u id=%s "
                             "shader=%u material=%u generic=%d flags=0x%08x\n",
                             link.Tree().ArchiveId(),
                             link.Tree().ArchiveIndex(),
                             tree->PlugId().GetString(),
                             link.HasShaderNode()
                                     ? link.Shader().ArchiveIndex() : UINT32_MAX,
                             link.HasMaterialNode()
                                     ? link.Material().ArchiveIndex() : UINT32_MAX,
                             material != nullptr && material
                                     ->ReplayRenderDefinition()
                                     .GenericMaterial().has_value(),
                             material != nullptr ? material
                                     ->ReplayRenderDefinition().ShaderFlags()
                                     : 0u);
            }
            if (material == nullptr &&
                std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                u32 shaderClass = 0u;
                u32 materialClass = 0u;
                nodes.FindClassId(link.Shader(), &shaderClass);
                nodes.FindClassId(link.Material(), &materialClass);
                std::fprintf(stderr,
                             "tree source material missing payload=%u "
                             "tree=%u shader=%u/0x%08x material=%u/0x%08x\n",
                             link.Tree().ArchiveId(),
                             link.Tree().ArchiveIndex(),
                             link.HasShaderNode()
                                     ? link.Shader().ArchiveIndex() : UINT32_MAX,
                             shaderClass,
                             link.HasMaterialNode()
                                     ? link.Material().ArchiveIndex()
                                     : UINT32_MAX,
                             materialClass);
            }
            if (link.HasShaderNode()) {
                // Native source links carry a direct shader node separately
                // from the optional material. Preserve that shared shader
                // identity: CHmsZoneVPacker uses both its pointer identity and
                // visible id while packing static trees.
                AttachShader(tree, shader);
            }
            if (material != nullptr) {
                if (shader != nullptr) {
                    tree->SetMaterialPreserveShader(material);
                } else {
                    AttachMaterial(tree, material);
                }
            } else if (!link.HasShaderNode()) {
                AttachMaterial(tree, material);
            }
        }
    }
}

void StaticSolidTreeAssembler::ApplySolidTreeLink(
        const CGameCtnReplayStaticSolidArchiveTreeGraph &treeGraph,
        const CGameCtnReplayStaticSolidArchiveSolidTreeLink &link) {
    CPlugTree *tree = TreeForNode(link.Tree());
    if (tree == nullptr) {
        return;
    }
    u32 lightMapBlockCount = link.LightMapBlockCount();
    if (lightMapBlockCount == 0u) {
        lightMapBlockCount = treeGraph.LightMapBlockCountForPayload(
                link.Solid().Payload());
    }
    solidRoots.Install(link.Solid(),
                       tree,
                       PhysicsDefinitionForSolid(treeGraph, link.Solid()),
                       lightMapBlockCount);
    tree->UpdateBoundingBox(0u);
}

void StaticSolidTreeAssembler::ApplyTreeSurfaceLinks(
        const CGameCtnReplayStaticSolidArchiveTreeGraph &treeGraph,
        StaticSolidSurfaceAssembler &surfaces) {
    treeGraph.ForEachTreeSurfaceLink([&](
            const CGameCtnReplayStaticSolidArchiveTreeSurfaceLink &link) {
        LinkTreeToSurface(link.Tree(), link.Surface(), surfaces);
        return 1;
    });
}

void StaticSolidTreeAssembler::ApplyTreeSourceLinks(
        const CGameCtnReplayStaticSolidArchiveNodeDirectory &nodes,
        const CGameCtnReplayStaticSolidArchiveTreeGraph &treeGraph,
        StaticSolidSurfaceAssembler &surfaces) {
    treeGraph.ForEachTreeSourceLink([&](
            const CGameCtnReplayStaticSolidArchiveTreeSourceLink &link) {
        ApplyTreeSourceLink(link, nodes, surfaces);
        return 1;
    });
}

void StaticSolidTreeAssembler::ApplySolidTreeLinks(
        const CGameCtnReplayStaticSolidArchiveTreeGraph &treeGraph) {
    treeGraph.ForEachSolidRootLink([&](
        const CGameCtnReplayStaticSolidArchiveSolidTreeLink &link) {
        ApplySolidTreeLink(treeGraph, link);
        return 1;
    });
}

void StaticSolidTreeAssembler::AttachVisual(
        CPlugTree *tree,
        CPlugVisual *provider) {
    if (tree != nullptr) {
        tree->SetVisual(provider, nullptr, nullptr, 0);
    }
}

void StaticSolidTreeAssembler::AttachShader(
        CPlugTree *tree,
        CPlugShader *shader) {
    if (tree != nullptr && shader != nullptr) {
        tree->SetShader(shader);
    }
}

void StaticSolidTreeAssembler::AttachMaterial(
        CPlugTree *tree,
        CPlugMaterial *material) {
    if (tree != nullptr && material != nullptr) {
        tree->SetMaterial(material);
    }
}
