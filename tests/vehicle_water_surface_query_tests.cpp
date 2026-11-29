#include "engine/physics/collision/hms_collision_manager.h"
#include "engine/physics/dynamics/hms_corpus.h"
#include "engine/physics/geometry/gm_surface.h"
#include "engine/physics/geometry/plug_surface.h"
#include "engine/scene/plug_solid.h"

#include <cmath>
#include <iostream>
#include <memory>
#include <vector>

namespace {

bool Check(bool value, const char *message) {
    if (!value) std::cerr << message << '\n';
    return value;
}

bool Close(float left, float right) {
    return std::fabs(left - right) < 1.0e-6f;
}

std::unique_ptr<GmSurfMesh> Plane(float height, std::uint16_t material = 0u) {
    auto mesh = std::make_unique<GmSurfMesh>();
    GmSurfMeshTriangle triangle;
    triangle.vertexIndex = {0u, 1u, 2u};
    triangle.material = GmLocalMaterialIndex::FromIndex(material);
    if (!mesh->SetGeometry({{-2.0f, height, -2.0f}, {0.0f, height, 2.0f},
                            {2.0f, height, -2.0f}}, {triangle})) return nullptr;
    return mesh;
}

std::unique_ptr<CPlugTree> Tree(std::unique_ptr<GmSurf> shape,
                                 EPlugSurfaceMaterialId material) {
    auto geometry = MakeMwNod<CPlugSurfaceGeom>();
    geometry->SetGmSurf(std::move(shape));
    auto physicalMaterial = MakeMwNod<CPlugMaterial>();
    physicalMaterial->SetSurfaceMaterialId(material);
    auto surface = MakeMwNod<CPlugSurface>();
    surface->SetGeometry(geometry.Get());
    surface->AttachSingleMaterial(*physicalMaterial);
    auto tree = std::make_unique<CPlugTree>();
    tree->SetSurface(surface.Get());
    tree->SetCollisionEnabled(true);
    tree->UpdateBoundingBox(1);
    return tree;
}

struct SurfaceCorpus {
    CHmsItem item;
    CHmsCorpus corpus;

    SurfaceCorpus(CHmsCollisionManagerSZone &zone,
                  std::unique_ptr<CPlugTree> tree,
                  CHmsItem::ECollisionGroup group = CHmsItem::ECollisionGroup_Static) {
        auto solid = MakeMwNod<CPlugSolid>();
        solid->SetOwnedTree(std::move(tree), 0);
        item.SetSolid(solid.Get());
        item.SetCollisionGroup(group);
        corpus.SetItem(&item);
        GmIso4 identity;
        identity.SetIdentity();
        corpus.SetLocation(identity);
        zone.AddCorpus(&corpus);
    }
};

bool TestSurfacePrimitives() {
    GmIso4 identity;
    identity.SetIdentity();
    const auto mesh = Plane(0.0f, 3u);
    float ratio = -1.0f;
    GmLocalMaterialIndex material;
    bool okay = Check(GmSurf::ClipSegment3({mesh.get(), &identity},
            {0.0f, 5.0f, 0.0f}, {0.0f, -10.0f, 0.0f}, ratio, material) &&
            Close(ratio, 0.5f) && material.Index() == 3u,
            "mesh query lost its nearest ratio/local material");
    okay &= Check(!GmSurf::ClipSegment3({mesh.get(), &identity},
            {0.0f, -5.0f, 0.0f}, {0.0f, 10.0f, 0.0f}, ratio, material),
            "mesh query accepted a back face");
    okay &= Check(!GmSurf::ClipSegment3({mesh.get(), &identity},
            {0.0f, 5.0f, 0.0f}, {0.0f, -5.0f, 0.0f}, ratio, material),
            "mesh query accepted native-excluded terminal endpoint");
    okay &= Check(!GmSurf::ClipSegment3({mesh.get(), &identity},
            {1.5f, 5.0f, 1.5f}, {0.0f, -10.0f, 0.0f}, ratio, material),
            "triangle query accepted its AABB outside the triangle");
    okay &= Check(!GmSurf::ClipSegment3({mesh.get(), &identity},
            {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, ratio, material),
            "coplanar triangle query divided by zero");
    okay &= Check(GmSurf::ClipSegment3({mesh.get(), &identity},
            {-2.0f, 5.0f, -2.0f}, {0.0f, -10.0f, 0.0f}, ratio, material),
            "triangle query rejected a boundary vertex");

    GmIso4 rotated;
    rotated.SetIdentity();
    rotated.rotation.basisX = {0.0f, 1.0f, 0.0f};
    rotated.rotation.basisY = {-1.0f, 0.0f, 0.0f};
    rotated.rotation.basisZ = {0.0f, 0.0f, 1.0f};
    rotated.translation = {7.0f, 5.0f, -3.0f};
    okay &= Check(GmSurf::ClipSegment3({mesh.get(), &rotated},
            {2.0f, 5.0f, -3.0f}, {10.0f, 0.0f, 0.0f}, ratio, material) &&
            Close(ratio, 0.5f), "mesh query ignored its rigid transform");

    GmSurfSphere sphere;
    sphere.radius = 1.0f;
    sphere.material = GmLocalMaterialIndex::FromIndex(4u);
    okay &= Check(GmSurf::ClipSegment3({&sphere, &identity},
            {0.0f, 3.0f, 0.0f}, {0.0f, -4.0f, 0.0f}, ratio, material) &&
            Close(ratio, 0.5f) && material.Index() == 4u,
            "sphere query lost its entry intersection");
    okay &= Check(GmSurf::ClipSegment3({&sphere, &identity},
            {0.0f, 3.0f, 0.0f}, {0.0f, -2.0f, 0.0f}, ratio, material) &&
            Close(ratio, 1.0f), "sphere query rejected its inclusive endpoint");
    okay &= Check(!GmSurf::ClipSegment3({&sphere, &identity},
            {0.0f, 0.0f, 0.0f}, {0.0f, -4.0f, 0.0f}, ratio, material),
            "sphere query substituted an exit hit for a negative entry");
    GmSurfBox box;
    okay &= Check(!GmSurf::ClipSegment3({&box, &identity},
            {0.0f, 3.0f, 0.0f}, {0.0f, -4.0f, 0.0f}, ratio, material),
            "segment3 invented unsupported box intersections");
    GmSurfMesh tiedMesh;
    GmSurfMeshTriangle first = mesh->Triangle(0u);
    GmSurfMeshTriangle second = first;
    second.material = GmLocalMaterialIndex::FromIndex(5u);
    const GmBoxAligned bounds{{0.0f, 0.0f, 0.0f}, {2.0f, 0.0f, 2.0f}};
    auto root = GmMeshOctreeCell::Branch(bounds);
    root.SetSubtreeEntryCount(3u);
    okay &= Check(tiedMesh.SetGeometry(
            {mesh->Vertex(0u), mesh->Vertex(1u), mesh->Vertex(2u)},
            {first, second}, {root, GmMeshOctreeCell::Triangle(bounds, 0u),
                                   GmMeshOctreeCell::Triangle(bounds, 1u)}) &&
            GmSurf::ClipSegment3({&tiedMesh, &identity},
                    {0.0f, 5.0f, 0.0f}, {0.0f, -10.0f, 0.0f}, ratio, material) &&
            material.Index() == 5u,
            "equal mesh intersections did not retain the last octree triangle");
    return okay;
}

bool TestNearestSurfaceAndGroups() {
    CHmsCollisionManagerSZone zone(0u, nullptr);
    SurfaceCorpus water(zone, Tree(Plane(0.0f), EPlugSurfaceMaterialId_Water));
    SurfaceCorpus ground(zone, Tree(Plane(1.0f), EPlugSurfaceMaterialId_Grass));
    SurfaceCorpus unrelated(zone, Tree(Plane(2.0f), EPlugSurfaceMaterialId_Metal),
                            CHmsItem::ECollisionGroup_Dynamic);
    float ratio;
    EPlugSurfaceMaterialId material = EPlugSurfaceMaterialId_Concrete;
    const auto query = [&]() {
        return zone.IntersectSegment3(CHmsItem::ECollisionGroup_Static,
                {0.0f, 3.0f, 0.0f}, {0.0f, -50.0f, 0.0f}, ratio, material);
    };
    bool okay = Check(query() && material == EPlugSurfaceMaterialId_Grass &&
            Close(ratio, 0.04f),
            "visual water query saw the submerged plane through solid ground");
    ground.item.SetIsCollisionStatic(1);
    water.item.SetIsCollisionStatic(1);
    zone.UpdateStaticCollisionTrees();
    okay &= Check(query() && material == EPlugSurfaceMaterialId_Grass &&
            Close(ratio, 0.04f), "static octree changed nearest material");
    zone.RemoveCorpus(&ground.corpus);
    okay &= Check(query() && material == EPlugSurfaceMaterialId_Water &&
            Close(ratio, 0.06f), "uncovered water stopped emitting spray");
    SurfaceCorpus tiedGround(zone, Tree(Plane(0.0f), EPlugSurfaceMaterialId_Grass));
    okay &= Check(query() && material == EPlugSurfaceMaterialId_Water,
            "equal surface intersections displaced the first corpus material");
    okay &= Check(zone.IntersectSegment3(CHmsItem::ECollisionGroup_Dynamic,
            {0.0f, 3.0f, 0.0f}, {0.0f, -50.0f, 0.0f}, ratio, material) &&
            material == EPlugSurfaceMaterialId_Metal,
            "segment query lost one-based collision group selection");
    okay &= Check(!zone.IntersectSegment3(CHmsItem::ECollisionGroup_None,
            {0.0f, 3.0f, 0.0f}, {0.0f, -50.0f, 0.0f}, ratio, material),
            "unregistered collision group produced a surface hit");
    return okay;
}

bool TestTransformedTreeAndBounds() {
    CHmsCollisionManagerSZone zone(0u, nullptr);
    auto root = std::make_unique<CPlugTree>();
    auto leaf = Tree(Plane(0.0f), EPlugSurfaceMaterialId_Water);
    GmIso4 local;
    local.SetIdentity();
    local.translation = {10.0f, 1.0f, -5.0f};
    leaf->SetUseLocation(1);
    leaf->SetLocation(local);
    root->AddChild(leaf.release());
    root->SetCollisionEnabled(true);
    root->UpdateBoundingBox(1);
    SurfaceCorpus water(zone, std::move(root));
    float ratio;
    EPlugSurfaceMaterialId material;
    bool okay = Check(zone.IntersectSegment3(CHmsItem::ECollisionGroup_Static,
            {10.0f, 3.0f, -5.0f}, {0.0f, -50.0f, 0.0f}, ratio, material) &&
            material == EPlugSurfaceMaterialId_Water && Close(ratio, 0.04f),
            "tree segment query lost the child location");
    water.item.SetIsCollisionStatic(1);
    zone.UpdateStaticCollisionTrees();
    okay &= Check(zone.IntersectSegment3(CHmsItem::ECollisionGroup_Static,
            {10.0f, 3.0f, -5.0f}, {0.0f, -50.0f, 0.0f}, ratio, material) &&
            material == EPlugSurfaceMaterialId_Water && Close(ratio, 0.04f),
            "static surface query composed the child location twice");
    const GmBoxAligned box{{0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}};
    okay &= Check(!box.TestInterSegment({2.0f, 0.0f, 0.0f}, {0.0f, 2.1f, 0.0f}) &&
            box.TestInterSegment({2.0f, 0.0f, 0.0f}, {0.0f, 2.0f, 0.0f}),
            "segment box query lost its separating-axis or tangent boundary");
    return okay;
}

} // namespace

int main() {
    return TestSurfacePrimitives() && TestNearestSurfaceAndGroups() &&
            TestTransformedTreeAndBounds() ? 0 : 1;
}
