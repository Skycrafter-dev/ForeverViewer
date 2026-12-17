#include "scene/static_render_scene.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <new>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include "engine/core/binary32_math.h"
#include "engine/core/strided_array.h"
#include "engine/physics/dynamics/hms_item.h"
#include "engine/physics/geometry/gm_surface.h"
#include "engine/physics/geometry/plug_surface.h"
#include "engine/scene/plug_solid.h"
#include "engine/scene/static_scene_water_planes.h"
#include "engine/rendering/plug_material.h"
#include "engine/rendering/plug_material.h"
#include "engine/rendering/plug_tree.h"
#include "engine/rendering/plug_vertex_stream.h"
#include "engine/rendering/plug_visual.h"
#include "format/archive/archive_class_ids.h"
#include "engine/rendering/native_bitmap_clear.h"
#include "format/materials/dds_image.h"
#include "format/materials/encoded_texture.h"
#include "format/materials/native_bitmap_opacity.h"
#include "format/materials/tga_image.h"
#include "format/static_solid/static_solid_geometry_decoder.h"
#include "scene/replay_vehicle_collision_model.h"

CHmsItem::Properties BlockMobilDefaultItemProperties() {
    CHmsItem::Properties properties;
    properties.lightEmitter = true;
    properties.collisionStatic = true;
    properties.visionStatic = true;
    properties.collisionGroup = CHmsItem::ECollisionGroup_Static;
    properties.shadowCasterGroupMask = 2u;
    return properties;
}

namespace {

CHmsItem::Properties EffectiveItemProperties(const StaticSceneModel &model) {
    const auto &properties = model.RenderItemProperties();
    if (properties.has_value()) {
        return *properties;
    }
    return BlockMobilDefaultItemProperties();
}

GmVec3 TransformPoint(const GmVec3 &point, const GmIso4 &iso) {
    GmVec3 transformed;
    transformed.SetMult(point, iso);
    return transformed;
}

bool IsSpecialPackBitmapPath(std::string_view path) {
    // Special pack FID remaps are materialized as root-level Interface pack
    // identifiers. Native marks their tree as render-before-parametrization,
    // which keeps the object in the ordinary VPacker list.
    constexpr std::string_view Prefix = "Interface\\";
    constexpr std::size_t PackIdLength = 34u;
    if (path.size() != Prefix.size() + PackIdLength ||
        path.compare(0u, Prefix.size(), Prefix) != 0) {
        return false;
    }
    return std::all_of(
            path.begin() + static_cast<std::ptrdiff_t>(Prefix.size()),
            path.end(),
            [](unsigned char character) { return std::isxdigit(character); });
}

bool HasSpecialPackBitmap(const MaterialRenderDefinition *definition) {
    return definition != nullptr && std::any_of(
            definition->Bitmaps().begin(), definition->Bitmaps().end(),
            [](const MaterialRenderBitmapDefinition &bitmap) {
                return IsSpecialPackBitmapPath(bitmap.selectedPath) ||
                        IsSpecialPackBitmapPath(bitmap.plainPath);
            });
}

void AppendTriangle(std::vector<ReplayStaticCollisionTriangle> &triangles,
                    const GmVec3 &a,
                    const GmVec3 &b,
                    const GmVec3 &c,
                    const GmIso4 &iso) {
    triangles.push_back({
            TransformPoint(a, iso),
            TransformPoint(b, iso),
            TransformPoint(c, iso)});
}

void AppendBox(std::vector<ReplayStaticCollisionTriangle> &triangles,
               const GmSurfBox &box,
               const GmIso4 &iso) {
    const GmVec3 &c = box.center;
    const GmVec3 &h = box.halfExtents;
    const std::array<GmVec3, 8u> vertices{{
            {c.x - h.x, c.y - h.y, c.z - h.z},
            {c.x + h.x, c.y - h.y, c.z - h.z},
            {c.x + h.x, c.y + h.y, c.z - h.z},
            {c.x - h.x, c.y + h.y, c.z - h.z},
            {c.x - h.x, c.y - h.y, c.z + h.z},
            {c.x + h.x, c.y - h.y, c.z + h.z},
            {c.x + h.x, c.y + h.y, c.z + h.z},
            {c.x - h.x, c.y + h.y, c.z + h.z},
    }};
    constexpr std::array<std::array<unsigned, 3u>, 12u> Faces{{
            {{0u, 2u, 1u}}, {{0u, 3u, 2u}},
            {{4u, 5u, 6u}}, {{4u, 6u, 7u}},
            {{0u, 1u, 5u}}, {{0u, 5u, 4u}},
            {{3u, 7u, 6u}}, {{3u, 6u, 2u}},
            {{0u, 4u, 7u}}, {{0u, 7u, 3u}},
            {{1u, 2u, 6u}}, {{1u, 6u, 5u}},
    }};
    for (const auto &face : Faces) {
        AppendTriangle(triangles,
                       vertices[face[0]],
                       vertices[face[1]],
                       vertices[face[2]],
                       iso);
    }
}

void AppendEllipsoid(std::vector<ReplayStaticCollisionTriangle> &triangles,
                     const GmVec3 &radii,
                     const GmIso4 &iso) {
    constexpr unsigned Latitudes = 8u;
    constexpr unsigned Longitudes = 12u;
    constexpr float Pi = 3.14159265358979323846f;
    const auto point = [&](unsigned latitude, unsigned longitude) {
        const float phi = -0.5f * Pi +
                Pi * static_cast<float>(latitude) /
                        static_cast<float>(Latitudes);
        const float theta = 2.0f * Pi * static_cast<float>(longitude) /
                static_cast<float>(Longitudes);
        const float ring = std::cos(phi);
        return GmVec3{
                radii.x * ring * std::cos(theta),
                radii.y * std::sin(phi),
                radii.z * ring * std::sin(theta)};
    };
    for (unsigned latitude = 0u; latitude < Latitudes; ++latitude) {
        for (unsigned longitude = 0u; longitude < Longitudes; ++longitude) {
            const unsigned nextLongitude = (longitude + 1u) % Longitudes;
            const GmVec3 a = point(latitude, longitude);
            const GmVec3 b = point(latitude, nextLongitude);
            const GmVec3 c = point(latitude + 1u, nextLongitude);
            const GmVec3 d = point(latitude + 1u, longitude);
            if (latitude != 0u) {
                AppendTriangle(triangles, a, c, b, iso);
            }
            if (latitude + 1u != Latitudes) {
                AppendTriangle(triangles, a, d, c, iso);
            }
        }
    }
}

void AppendSurface(std::vector<ReplayStaticCollisionTriangle> &triangles,
                   const GmSurf &surface,
                   const GmIso4 &iso) {
    if (const auto *mesh = dynamic_cast<const GmSurfMesh *>(&surface)) {
        for (u32 index = 0u; index < mesh->TriangleCount(); ++index) {
            const GmSurfMeshTriangle &triangle = mesh->Triangle(index);
            AppendTriangle(triangles,
                           mesh->Vertex(triangle.vertexIndex[0]),
                           mesh->Vertex(triangle.vertexIndex[1]),
                           mesh->Vertex(triangle.vertexIndex[2]),
                           iso);
        }
        return;
    }
    if (const auto *polygon = dynamic_cast<const GmSurfPolygon *>(&surface)) {
        for (std::uint8_t index = 1u;
             index + 1u < polygon->vertexCount;
             ++index) {
            AppendTriangle(triangles,
                           polygon->vertices[0],
                           polygon->vertices[index],
                           polygon->vertices[index + 1u],
                           iso);
        }
        return;
    }
    if (const auto *box = dynamic_cast<const GmSurfBox *>(&surface)) {
        AppendBox(triangles, *box, iso);
        return;
    }
    if (const auto *ellipsoid =
                dynamic_cast<const GmSurfEllipsoid *>(&surface)) {
        AppendEllipsoid(triangles, ellipsoid->radii, iso);
        return;
    }
    if (const auto *sphere = dynamic_cast<const GmSurfSphere *>(&surface)) {
        AppendEllipsoid(triangles,
                        {sphere->radius, sphere->radius, sphere->radius},
                        iso);
    }
}

void AppendTree(std::vector<ReplayStaticCollisionTriangle> &triangles,
                const CPlugTree &tree,
                const GmIso4 &parentIso,
                bool everySurface = false) {
    GmIso4 iso;
    tree.ComposeCollisionIso(parentIso, iso);
    if (everySurface || tree.AllowsSurfaceCollision()) {
        const CPlugSurface *surface = tree.Surface();
        if (surface != nullptr && surface->Geometry() != nullptr) {
            AppendSurface(triangles, *surface->Geometry(), iso);
        }
    }
    for (u32 index = 0u; index < tree.GetChildCount(); ++index) {
        const CPlugTree *child = tree.GetChild(index);
        if (child != nullptr) {
            AppendTree(triangles, *child, iso, everySurface);
        }
    }
}

}  // namespace

void AppendModelCollisionTriangles(
        const StaticSceneModel &model,
        std::vector<ReplayStaticCollisionTriangle> &triangles) {
    CPlugSolid *solid = model.Prototype().SourceSolid();
    CPlugTree *tree = solid != nullptr ? solid->CollisionTree() : nullptr;
    if (tree != nullptr) AppendTree(triangles, *tree, model.WorldIso());
}

// The checkpoint and finish triggers, one box per placed block.
bool BuildCheckpointTriggers(const StaticSceneModelCollection &models,
                             std::vector<ReplayCheckpointTrigger> &triggers) {
    try {
        for (const StaticSceneModel &model : models.Models()) {
            if (model.Purpose() != StaticScenePurpose::CheckpointTrigger) {
                continue;
            }
            CPlugSolid *solid = model.Prototype().SourceSolid();
            CPlugTree *tree = solid != nullptr ? solid->CollisionTree() : nullptr;
            if (tree == nullptr) continue;
            std::vector<ReplayStaticCollisionTriangle> surfaces;
            AppendTree(surfaces, *tree, model.WorldIso(), true);
            if (surfaces.empty()) continue;
            GmVec3 low = surfaces.front().a;
            GmVec3 high = low;
            const auto grow = [&](const GmVec3 &point) {
                low.x = std::min(low.x, point.x);
                low.y = std::min(low.y, point.y);
                low.z = std::min(low.z, point.z);
                high.x = std::max(high.x, point.x);
                high.y = std::max(high.y, point.y);
                high.z = std::max(high.z, point.z);
            };
            for (const ReplayStaticCollisionTriangle &triangle : surfaces) {
                grow(triangle.a);
                grow(triangle.b);
                grow(triangle.c);
            }
            const StaticSceneProvenance &provenance = model.Provenance();
            const std::uint64_t placement = provenance.placementIdentity.value_or(
                    provenance.blockInstanceId.value_or(triggers.size()));
            bool merged = false;
            for (ReplayCheckpointTrigger &trigger : triggers) {
                if (trigger.placement != placement) continue;
                const GmVec3 previousLow = trigger.min;
                const GmVec3 previousHigh = trigger.max;
                grow(previousLow);
                grow(previousHigh);
                trigger.min = low;
                trigger.max = high;
                merged = true;
                break;
            }
            if (!merged) {
                triggers.push_back({low, high, provenance.blockName, placement});
            }
        }
    } catch (const std::bad_alloc &) {
        return false;
    }
    return true;
}

bool BuildStaticCollisionTriangles(
        const StaticSceneModelCollection &models,
        std::vector<ReplayStaticCollisionTriangle> &triangles) {
    try {
        for (const StaticSceneModel &model : models.Models()) {
            if (model.Purpose() ==
                        StaticScenePurpose::DedicatedInitialCollision ||
                model.Purpose() == StaticScenePurpose::CheckpointTrigger) {
                continue;
            }
            CPlugSolid *solid = model.Prototype().SourceSolid();
            CPlugTree *tree = solid != nullptr ? solid->CollisionTree() : nullptr;
            if (tree != nullptr) {
                AppendTree(triangles, *tree, model.WorldIso());
            }
        }
    } catch (const std::bad_alloc &) {
        triangles.clear();
        return false;
    }
    return true;
}

namespace {


namespace sandbox = forevervalidator::experimental;

sandbox::PhysicsSandboxScenePurpose PublicPurpose(
        StaticScenePurpose purpose) {
    switch (purpose) {
    case StaticScenePurpose::PlacedBlock:
        return sandbox::PhysicsSandboxScenePurpose::PlacedBlock;
    case StaticScenePurpose::SubMobil:
        return sandbox::PhysicsSandboxScenePurpose::SubMobil;
    case StaticScenePurpose::Clip:
        return sandbox::PhysicsSandboxScenePurpose::Clip;
    case StaticScenePurpose::Helper:
        return sandbox::PhysicsSandboxScenePurpose::Helper;
    case StaticScenePurpose::CheckpointTrigger:
        return sandbox::PhysicsSandboxScenePurpose::CheckpointTrigger;
    case StaticScenePurpose::DedicatedInitialCollision:
        return sandbox::PhysicsSandboxScenePurpose::
                DedicatedInitialCollision;
    case StaticScenePurpose::Pylon:
        return sandbox::PhysicsSandboxScenePurpose::Pylon;
    case StaticScenePurpose::Decoration:
        return sandbox::PhysicsSandboxScenePurpose::Decoration;
    case StaticScenePurpose::Terrain:
        return sandbox::PhysicsSandboxScenePurpose::Terrain;
    case StaticScenePurpose::Generated:
        return sandbox::PhysicsSandboxScenePurpose::Generated;
    case StaticScenePurpose::Environment:
    default:
        return sandbox::PhysicsSandboxScenePurpose::Environment;
    }
}

sandbox::PhysicsSandboxRenderProvenance PublicProvenance(
        const StaticSceneProvenance &source) {
    sandbox::PhysicsSandboxRenderProvenance result;
    result.blockName = source.blockName;
    result.collection = source.collection;
    result.descriptorPath = source.descriptorPath;
    result.sceneObjectId = source.sceneObjectId;
    result.blockSkinPath = source.blockSkinPath;
    for (std::size_t index = 0u;
         index < source.blockSkinPackDescriptors.size(); ++index) {
        const auto &descriptor = source.blockSkinPackDescriptors[index];
        result.blockSkinPackDescriptors[index] = {descriptor.name, descriptor.url};
    }
    for (const auto &remap : source.blockSkinImageRemaps) {
        result.blockSkinImageRemaps.push_back(
                {remap.sourcePath, remap.replacementPrefix});
    }
    for (const auto &remap : source.blockSkinParentImageRemaps) {
        result.blockSkinParentImageRemaps.push_back(
                {remap.sourcePath, remap.replacementPrefix});
    }
    result.placementIdentity = source.placementIdentity;
    result.blockInstanceId = source.blockInstanceId;
    result.variant = source.variant;
    result.componentIndex = source.componentIndex;
    result.authored = source.authored;
    return result;
}

sandbox::PhysicsSandboxTransform PublicTransform(const GmIso4 &source) {
    return {
            {source.rotation.basisX.x,
             source.rotation.basisX.y,
             source.rotation.basisX.z},
            {source.rotation.basisY.x,
             source.rotation.basisY.y,
             source.rotation.basisY.z},
            {source.rotation.basisZ.x,
             source.rotation.basisZ.y,
             source.rotation.basisZ.z},
            {source.translation.x,
             source.translation.y,
             source.translation.z}};
}

void ClassifyRenderLayers(
        sandbox::PhysicsSandboxRenderScene &scene) {
    // GetCorpusCat (0053bc20) uses authored item flags, not mesh size or
    // material names. SkyDay is a world corpus with a custom shader queue.
    for (auto &instance : scene.instances) {
        if (instance.renderLayer == sandbox::PhysicsSandboxRenderLayer::Background)
            instance.castsShadows = false;
    }
}

std::string PreferredPath(const std::string &selected,
                          const std::string &plain) {
    return !selected.empty() ? selected : plain;
}

bool PathSuggestsTransparency(const std::string &path) {
    // Installed "Alpha" materials are alpha-tested ONE/ZERO passes and
    // remain in the depth-writing corpus. Only names which denote actual
    // blending belong in the delayed transparent list.
    return path.find("Glass") != std::string::npos ||
            path.find("glass") != std::string::npos ||
            path.find("Translucent") != std::string::npos ||
            path.find(" Trans") != std::string::npos ||
            path.find("TTrans") != std::string::npos;
}

bool PathSuggestsAdditive(const std::string &path) {
    return path.find("TAdd") != std::string::npos ||
            path.find(" Add.") != std::string::npos ||
            path.find(" Add ") != std::string::npos;
}

class StaticRenderSceneBuilder {
public:
    explicit StaticRenderSceneBuilder(
            std::shared_ptr<sandbox::PhysicsSandboxRenderScene> scene = {},
            const std::vector<VehicleVisualVehicleDefinition> *
                    vehicleVisuals = nullptr,
            GameDataReader readGameData = {},
            bool materialMoodIsNight = false)
            : scene_(std::move(scene)), vehicleVisuals_(vehicleVisuals),
              readGameData_(std::move(readGameData)),
              materialMoodIsNight_(materialMoodIsNight) {}

    sandbox::PhysicsSandboxRenderSceneHandle Build(
            const StaticSceneModelCollection &models) {
        if (!scene_) {
            scene_ = std::make_shared<sandbox::PhysicsSandboxRenderScene>();
        }
        scene_->nightLightsEnabled = materialMoodIsNight_;
        scene_->hasVpackerLightHistory = true;
        std::uint64_t corpusIdentity = 0u;
        if (models.Fog().has_value()) {
            const StaticSceneFog &source = *models.Fog();
            scene_->fog = sandbox::PhysicsSandboxRenderFog{
                    {source.color[0], source.color[1], source.color[2]},
                    source.start, source.end, source.density, source.flags};
        }
        if (models.Ambient().has_value()) {
            const StaticSceneAmbient &source = *models.Ambient();
            scene_->ambient = sandbox::PhysicsSandboxRenderAmbient{
                    source.heightMin, source.heightMax,
                    source.intensityRgb,
                    source.cubeBitmapPath, source.cubeImagePath,
                    source.gradientBitmapPath, source.gradientImagePath};
        }
        if (models.DirectionalLight().has_value()) {
            const auto &source = *models.DirectionalLight();
            scene_->directionalLight = sandbox::PhysicsSandboxRenderDirectionalLight{
                    source.shadowFarPointEnabled, source.shadowFarPoint,
                    source.intensity, source.shadowIntensity, source.shadowColor,
                    source.flags, source.flareIntensity};
        }
        if (models.Water().has_value()) {
            const auto &source = *models.Water();
            scene_->water = sandbox::PhysicsSandboxRenderWater{
                    source.enabled, source.position, source.normal, -1.0f, {}};
        }
        // Falling leaves: one set per leaves model, its emitters in the
        // order the blocks attach them.
        for (const auto &emitter : models.LeafEmitters()) {
            const SceneLeavesModel &source = *emitter.model;
            auto leaves = std::find_if(scene_->leaves.begin(), scene_->leaves.end(),
                    [&](const auto &value) { return value.managerPath == source.managerPath; });
            if (leaves == scene_->leaves.end()) {
                sandbox::PhysicsSandboxLeaves value;
                value.managerPath = source.managerPath;
                if (source.material) value.materialIndex = MaterialIndex(source.material.get());
                value.sizeMean = source.sizeMean;
                value.sizeSpread = source.sizeSpread;
                value.leafCount = source.leafCount;
                value.emitterCapacity = source.emitterCapacity;
                value.fallSpeedMean = source.fallSpeedMean;
                value.fallSpeedSpread = source.fallSpeedSpread;
                value.spinRateA = source.spinRateA;
                value.spinRateB = source.spinRateB;
                value.swingFrequencyMean = source.swingFrequencyMean;
                value.swingFrequencySpread = source.swingFrequencySpread;
                value.swingRadiusMean = source.swingRadiusMean;
                value.swingRadiusSpread = source.swingRadiusSpread;
                value.lifetimeMs = source.lifetimeMs;
                value.radius = source.radius;
                value.bend = source.bend;
                scene_->leaves.push_back(std::move(value));
                leaves = scene_->leaves.end() - 1;
            }
            leaves->emitters.push_back({{emitter.position[0], emitter.position[1], emitter.position[2]},
                                        {emitter.radii[0], emitter.radii[1], emitter.radii[2]}});
        }
        std::uint64_t removalOrder = 0u;
        const auto appendModel = [&](const StaticSceneModel &model, bool retired) {
            const std::size_t firstModelRegistration = scene_->vpackerHistory.size();
            const std::size_t firstModelLight = scene_->lights.size();
            CPlugSolid *diagnosticSolid = model.Prototype().SourceSolid();
            CPlugTree *diagnosticRoot = diagnosticSolid != nullptr
                    ? diagnosticSolid->CollisionTree() : nullptr;
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                const auto countLights = [](const CPlugTree *root) {
                    u32 count = 0u;
                    std::vector<const CPlugTree *> pending;
                    if (root != nullptr) {
                        pending.push_back(root);
                    }
                    while (!pending.empty()) {
                        const CPlugTree *tree = pending.back();
                        pending.pop_back();
                        count += tree->LightDefinition() != nullptr ? 1u : 0u;
                        for (u32 child = 0u; child < tree->GetChildCount();
                             ++child) {
                            pending.push_back(tree->GetChild(child));
                        }
                    }
                    return count;
                };
                const u32 lightCount = countLights(diagnosticRoot);
                if (lightCount != 0u ||
                    model.Provenance().blockName.find("Start") !=
                            std::string::npos) {
                    std::fprintf(stderr,
                                 "render model block=%s descriptor=%s "
                                 "purpose=%u lights=%u item=%u flare=%u position="
                                 "%.3f,%.3f,%.3f\n",
                                 model.Provenance().blockName.c_str(),
                                 model.Provenance().descriptorPath.c_str(),
                                 static_cast<unsigned>(model.Purpose()),
                                 lightCount,
                                 model.ItemProperties().has_value() ? 1u : 0u,
                                 model.ItemProperties().has_value() &&
                                                 model.ItemProperties()->
                                                         lightLensFlareEnabled
                                         ? 1u : 0u,
                                 model.WorldIso().translation.x,
                                 model.WorldIso().translation.y,
                                 model.WorldIso().translation.z);
                }
            }
            const bool packingOnly =
                    (model.Purpose() ==
                             StaticScenePurpose::DedicatedInitialCollision &&
                     !model.HasRenderRepresentationOverride()) ||
                model.Purpose() == StaticScenePurpose::CheckpointTrigger ||
                model.Purpose() == StaticScenePurpose::Helper;
            if (packingOnly) {
                AddDiagnostic(
                        sandbox::PhysicsSandboxRenderDiagnosticCode::
                                CollisionOnlyObjectSkipped,
                        "collision-only object omitted from visual scene",
                        model.Provenance());
            }
            CPlugSolid *solid = model.Prototype().SourceSolid();
            CPlugTree *root =
                    solid != nullptr ? solid->CollisionTree() : nullptr;
            if (root == nullptr) {
                AddDiagnostic(
                        sandbox::PhysicsSandboxRenderDiagnosticCode::
                                UnsupportedVisual,
                        "scene model has no visual tree",
                        model.Provenance());
                return;
            }
            const auto appendCorpus = [&](CPlugTree &corpusRoot,
                                          const GmIso4 &parentIso,
                                          u32 lightMapBlockCount) {
                ++corpusIdentity;
                GmBoxAligned corpusBounds;
                corpusRoot.GetTransformedCollisionBox(parentIso, corpusBounds);
                const bool hasCorpusBounds =
                        corpusBounds.halfExtents.x >= 0.0f &&
                        corpusBounds.halfExtents.y >= 0.0f &&
                        corpusBounds.halfExtents.z >= 0.0f;
                if (hasCorpusBounds && lightMapBlockCount != 0u) {
                    sandbox::PhysicsSandboxPreLightCorpus corpus;
                    corpus.identity = corpusIdentity;
                    corpus.lightMapBlockCount = lightMapBlockCount;
                    corpus.boundsMin = {
                            corpusBounds.center.x - corpusBounds.halfExtents.x,
                            corpusBounds.center.y - corpusBounds.halfExtents.y,
                            corpusBounds.center.z - corpusBounds.halfExtents.z};
                    corpus.boundsMax = {
                            corpusBounds.center.x + corpusBounds.halfExtents.x,
                            corpusBounds.center.y + corpusBounds.halfExtents.y,
                            corpusBounds.center.z + corpusBounds.halfExtents.z};
                    corpus.boundsCenter = {
                            corpusBounds.center.x,
                            corpusBounds.center.y,
                            corpusBounds.center.z};
                    corpus.boundsHalfExtents = {
                            corpusBounds.halfExtents.x,
                            corpusBounds.halfExtents.y,
                            corpusBounds.halfExtents.z};
                    corpus.hasAlignedBounds = true;
                    corpus.provenance = PublicProvenance(model.Provenance());
                    corpus.purpose = PublicPurpose(model.RenderPurpose());
                    scene_->preLightCorpuses.push_back(std::move(corpus));
                }
                const std::size_t firstInstance = scene_->instances.size();
                const std::size_t firstLight = scene_->lights.size();
                const std::size_t firstVpackerObject =
                        scene_->vpackerObjects.size();
                const CHmsItem::Properties itemProperties =
                        EffectiveItemProperties(model);
                if (!retired && !itemProperties.background &&
                    itemProperties.shadowTexCastedCount != 0u &&
                    (itemProperties.shadowCasterGroupMask & 2u) != 0u &&
                    (corpusRoot.State().visible || corpusRoot.State().castsShadows) &&
                    corpusRoot.Box().halfExtents.x >= 0.0f) {
                    const auto &box = corpusRoot.Box();
                    sandbox::PhysicsSandboxShadowCorpus caster;
                    caster.boundsCenter = {box.center.x, box.center.y, box.center.z};
                    caster.boundsHalfExtents = {
                            box.halfExtents.x, box.halfExtents.y, box.halfExtents.z};
                    caster.worldTransform = PublicTransform(parentIso);
                    caster.identity = corpusIdentity;
                    caster.staticVision = itemProperties.visionStatic;
                    scene_->worldShadowCorpuses.push_back(caster);
                }
                const bool vpackerCorpus = itemProperties.active &&
                        itemProperties.visionStatic &&
                        !itemProperties.background;
                const HighMipTreePose corpusPose{PublicTransform(parentIso), {}, true};
                AppendTree(model, corpusRoot, parentIso, nullptr, true, 0u,
                           0.0f, vpackerCorpus, false, nullptr, &corpusPose);
                if (!vpackerCorpus) {
                    scene_->vpackerObjects.resize(firstVpackerObject);
                }
                for (std::size_t index = firstInstance;
                     index < scene_->instances.size(); ++index) {
                    scene_->instances[index].corpusIdentity = corpusIdentity;
                    scene_->instances[index].corpusLightMapBlockCount =
                            lightMapBlockCount;
                    if (!vpackerCorpus) {
                        scene_->instances[index].hasVpackerTreeBounds = false;
                    }
                    scene_->instances[index].visibleId =
                            itemProperties.visibleId;
                    scene_->instances[index].occluderForLightMap =
                            itemProperties.occluderForLightMap;
                    scene_->instances[index].shadowTexCastedCount =
                            itemProperties.shadowTexCastedCount;
                    scene_->instances[index].shadowTexCastedEnabled =
                            itemProperties.shadowTexCastedEnabled;
                    scene_->instances[index].shadowReceiverGroupMask =
                            itemProperties.shadowReceiverGroupMask;
                    // Category 1 tests AL (0053bc46); packing also admits
                    // category 0, so it must retain its separate predicate.
                    scene_->instances[index].staticVisionCorpus =
                            itemProperties.shadowTexCastedCount != 0u &&
                            itemProperties.visionStatic &&
                            !itemProperties.background;
                    if (itemProperties.background) {
                        scene_->instances[index].renderLayer =
                                sandbox::PhysicsSandboxRenderLayer::Background;
                        scene_->instances[index].castsShadows = false;
                    }
                    // The world shadows draw an item's visuals only when the
                    // item casts into a shadow texture of group 1: Speed's
                    // decoration leaves that to its separate 45x45ShadowCaster.
                    if (itemProperties.shadowTexCastedCount == 0u ||
                        (itemProperties.shadowCasterGroupMask & 2u) == 0u) {
                        scene_->instances[index].castsShadows = false;
                    }
                    if (packingOnly) {
                        scene_->instances[index].visible = false;
                        scene_->instances[index].castsShadows = false;
                    }
                }
                if (packingOnly) {
                    scene_->lights.resize(firstLight);
                }
                if (hasCorpusBounds) {
                    const forevervalidator::Vector3 boundsMin{
                            corpusBounds.center.x - corpusBounds.halfExtents.x,
                            corpusBounds.center.y - corpusBounds.halfExtents.y,
                            corpusBounds.center.z - corpusBounds.halfExtents.z};
                    const forevervalidator::Vector3 boundsMax{
                            corpusBounds.center.x + corpusBounds.halfExtents.x,
                            corpusBounds.center.y + corpusBounds.halfExtents.y,
                            corpusBounds.center.z + corpusBounds.halfExtents.z};
                    for (std::size_t index = firstInstance;
                         index < scene_->instances.size(); ++index) {
                        scene_->instances[index].corpusBoundsMin = boundsMin;
                        scene_->instances[index].corpusBoundsMax = boundsMax;
                        scene_->instances[index].hasCorpusBounds = true;
                    }
                }
                // Even without removals, cell bounds depend on corpus order.
                {
                    for (std::size_t index = firstVpackerObject;
                         index < scene_->vpackerObjects.size(); ++index) {
                        const auto &object = scene_->vpackerObjects[index];
                        sandbox::PhysicsSandboxVpackerRegistration registration;
                        registration.object = object;
                        registration.corpusOrder = corpusIdentity;
                        registration.shadowTexCastedCount = itemProperties.shadowTexCastedCount;
                        registration.cachesWorldShadowBounds =
                                itemProperties.shadowTexCastedCount != 0u &&
                                (itemProperties.shadowCasterGroupMask & 2u) != 0u;
                        if (model.Lifetime()) {
                            registration.added = model.Lifetime()->added + 1u;
                            registration.componentOrder = model.Lifetime()->componentOrder;
                            if (model.Lifetime()->removed) {
                                registration.removed = *model.Lifetime()->removed + 1u;
                            }
                        }
                        if (object.sourceInstanceIndex < scene_->instances.size()) {
                            const auto &instance = scene_->instances[object.sourceInstanceIndex];
                            registration.meshIndex = instance.meshIndex;
                            registration.worldTransform = instance.worldTransform;
                            if (!retired) registration.sourceInstanceIndices.push_back(
                                    object.sourceInstanceIndex);
                        } else if (!retired && object.mipRecord) {
                            for (std::size_t i = firstInstance; i < scene_->instances.size(); ++i) {
                                const auto &instance = scene_->instances[i];
                                if (std::any_of(instance.mipBindings.begin(), instance.mipBindings.end(),
                                        [&](const auto &binding) {
                                            return binding.selectorIndex == object.mipSelectorIndex &&
                                                    binding.level == 0u;
                                        })) {
                                    registration.sourceInstanceIndices.push_back(static_cast<std::uint32_t>(i));
                                }
                            }
                        }
                        if (retired) {
                            registration.object.sourceInstanceIndex = UINT32_MAX;
                            registration.object.mipSelectorIndex = UINT32_MAX;
                        }
                        scene_->vpackerHistory.push_back(std::move(registration));
                    }
                }
            };
            const auto &childBlocks =
                    model.Prototype().LightMapChildBlockCounts();
            if (childBlocks.empty()) {
                appendCorpus(*root, model.WorldIso(), solid->LightMapBlockCount());
            } else {
                GmIso4 parentIso;
                root->ComposeCollisionIso(model.WorldIso(), parentIso);
                for (u32 child = 0u; child < root->GetChildCount(); ++child) {
                    appendCorpus(*root->GetChild(child), parentIso,
                                 childBlocks.at(child));
                }
            }
            std::vector<std::size_t> removalIndices;
            for (std::size_t i = firstModelRegistration;
                 i < scene_->vpackerHistory.size(); ++i) {
                removalIndices.push_back(i);
            }
            // RemoveSolid traverses the whole solid, not its light-map blocks:
            // MIP records first, then ordinary trees in CIteratorTree preorder.
            std::stable_sort(removalIndices.begin(), removalIndices.end(),
                    [&](std::size_t a, std::size_t b) {
                        const auto &left = scene_->vpackerHistory[a].object;
                        const auto &right = scene_->vpackerHistory[b].object;
                        if (left.mipRecord != right.mipRecord) return left.mipRecord;
                        return left.treeTraversalIndex < right.treeTraversalIndex;
                    });
            for (const auto index : removalIndices) {
                scene_->vpackerHistory[index].removalOrder = removalOrder++;
            }
            // ObjectAdd enters the solid's sector before OnEnterScene parses
            // lights. ObjectRemove likewise leaves that sector before lights
            // are removed. Only static mobils call SetLightUpdate(0).
            if (EffectiveItemProperties(model).visionStatic) {
                for (std::size_t index = firstModelLight; index < scene_->lights.size(); ++index) {
                    sandbox::PhysicsSandboxVpackerLightRegistration registration;
                    registration.light = scene_->lights[index];
                    registration.corpusOrder = corpusIdentity;
                    if (model.Lifetime()) {
                        registration.added = model.Lifetime()->added + 1u;
                        registration.componentOrder = model.Lifetime()->componentOrder;
                        if (model.Lifetime()->removed)
                            registration.removed = *model.Lifetime()->removed + 1u;
                    }
                    if (!retired) registration.sourceLightIndex = static_cast<std::uint32_t>(index);
                    scene_->vpackerLightHistory.push_back(std::move(registration));
                }
            }
        };
        {
            // Render-only models (linked child mobils) right after theirs.
            const auto &renderOnly = models.RenderOnlyModels();
            std::size_t next = 0u;
            const auto appendRenderOnly = [&](std::size_t through) {
                for (; next < renderOnly.size() && renderOnly[next].afterModel <= through; ++next)
                    appendModel(renderOnly[next].model, false);
            };
            for (std::size_t index = 0u; index < models.Models().size(); ++index) {
                appendRenderOnly(index);
                appendModel(models.Models()[index], false);
            }
            appendRenderOnly(std::numeric_limits<std::size_t>::max());
        }
        const auto instanceCount = scene_->instances.size();
        const auto objectCount = scene_->vpackerObjects.size();
        const auto selectorCount = scene_->mipSelectors.size();
        const auto highMipBranchCount = scene_->highMipBranches.size();
        const auto corpusCount = scene_->preLightCorpuses.size();
        const auto lightCount = scene_->lights.size();
        const auto diagnosticCount = scene_->diagnostics.size();
        for (const auto &model : models.RetiredRenderModels()) appendModel(model, true);
        scene_->instances.resize(instanceCount);
        scene_->vpackerObjects.resize(objectCount);
        scene_->mipSelectors.resize(selectorCount);
        scene_->highMipBranches.resize(highMipBranchCount);
        scene_->preLightCorpuses.resize(corpusCount);
        scene_->lights.resize(lightCount);
        scene_->diagnostics.resize(diagnosticCount);
        scene_->hasNativeShadowCasterInputs = true;
        ClassifyRenderLayers(*scene_);
        return scene_;
    }

    bool AppendVehicle(const StaticSolidPrototype &prototype,
                       const GmBoxAligned &collisionBounds,
                       std::uint32_t vehicleIndex,
                       const std::vector<std::string> &openAirMaterialPaths = {},
                       const std::vector<std::shared_ptr<CPlugMaterial>> &undergroundMaterials = {}) {
        CPlugSolid *solid = prototype.SourceSolid();
        CPlugTree *root = solid != nullptr ? solid->CollisionTree() : nullptr;
        if (!scene_ || root == nullptr) {
            return false;
        }
        const GmBoxAligned visualBounds = root->Box();
        const GmVec3 vehicleMinimum{
                std::min(visualBounds.center.x - visualBounds.halfExtents.x,
                         collisionBounds.center.x -
                                 collisionBounds.halfExtents.x),
                std::min(visualBounds.center.y - visualBounds.halfExtents.y,
                         collisionBounds.center.y -
                                 collisionBounds.halfExtents.y),
                std::min(visualBounds.center.z - visualBounds.halfExtents.z,
                         collisionBounds.center.z -
                                 collisionBounds.halfExtents.z)};
        const GmVec3 vehicleMaximum{
                std::max(visualBounds.center.x + visualBounds.halfExtents.x,
                         collisionBounds.center.x +
                                 collisionBounds.halfExtents.x),
                std::max(visualBounds.center.y + visualBounds.halfExtents.y,
                         collisionBounds.center.y +
                                 collisionBounds.halfExtents.y),
                std::max(visualBounds.center.z + visualBounds.halfExtents.z,
                         collisionBounds.center.z +
                                 collisionBounds.halfExtents.z)};
        const GmBoxAligned vehicleTreeBounds{
                {(vehicleMinimum.x + vehicleMaximum.x) * 0.5f,
                 (vehicleMinimum.y + vehicleMaximum.y) * 0.5f,
                 (vehicleMinimum.z + vehicleMaximum.z) * 0.5f},
                {(vehicleMaximum.x - vehicleMinimum.x) * 0.5f,
                 (vehicleMaximum.y - vehicleMinimum.y) * 0.5f,
                 (vehicleMaximum.z - vehicleMinimum.z) * 0.5f}};
        GmIso4 identity;
        identity.SetIdentity();
        StaticSceneModel model(
                prototype, identity, StaticScenePurpose::Generated);
        StaticSceneProvenance provenance;
        provenance.sceneObjectId = "Vehicle";
        provenance.authored = true;
        model.SetProvenance(std::move(provenance));
        const std::size_t firstInstance = scene_->instances.size();
        const std::size_t firstLight = scene_->lights.size();
        const std::size_t firstDiagnostic = scene_->diagnostics.size();
        scene_->vehicleVisualQualities.clear();
        if (vehicleVisuals_ != nullptr) {
            scene_->vehicleVisualQualities.reserve(vehicleVisuals_->size());
            for (const VehicleVisualVehicleDefinition &visual :
                 *vehicleVisuals_) {
                scene_->vehicleVisualQualities.push_back(visual.quality);
            }
        }
        AppendTree(model, *root, identity, nullptr, true, 0u, 0.0f);
        if (!AppendVehicleArms(*root, identity)) {
            return false;
        }
        for (std::size_t index = firstInstance;
             index < scene_->instances.size(); ++index) {
            scene_->instances[index].dynamicVehicle = true;
            scene_->instances[index].dynamicVehicleIndex = vehicleIndex;
            scene_->instances[index].castsShadows = true;
            scene_->instances[index].corpusBoundsMin = {
                    collisionBounds.center.x -
                            collisionBounds.halfExtents.x,
                    collisionBounds.center.y -
                            collisionBounds.halfExtents.y,
                    collisionBounds.center.z -
                            collisionBounds.halfExtents.z};
            scene_->instances[index].corpusBoundsMax = {
                    collisionBounds.center.x +
                            collisionBounds.halfExtents.x,
                    collisionBounds.center.y +
                            collisionBounds.halfExtents.y,
                    collisionBounds.center.z +
                            collisionBounds.halfExtents.z};
            scene_->instances[index].hasCorpusBounds = true;
            scene_->instances[index].vehicleShadowBoundsMin = {
                    vehicleTreeBounds.center.x -
                            vehicleTreeBounds.halfExtents.x,
                    vehicleTreeBounds.center.y -
                            vehicleTreeBounds.halfExtents.y,
                    vehicleTreeBounds.center.z -
                            vehicleTreeBounds.halfExtents.z};
            scene_->instances[index].vehicleShadowBoundsMax = {
                    vehicleTreeBounds.center.x +
                            vehicleTreeBounds.halfExtents.x,
                    vehicleTreeBounds.center.y +
                            vehicleTreeBounds.halfExtents.y,
                    vehicleTreeBounds.center.z +
                            vehicleTreeBounds.halfExtents.z};
            scene_->instances[index].hasVehicleShadowBounds = true;
            scene_->instances[index].vehicleShadowBoundsCenter = {
                    vehicleTreeBounds.center.x,
                    vehicleTreeBounds.center.y,
                    vehicleTreeBounds.center.z};
            scene_->instances[index].vehicleShadowBoundsHalfExtents = {
                    vehicleTreeBounds.halfExtents.x,
                    vehicleTreeBounds.halfExtents.y,
                    vehicleTreeBounds.halfExtents.z};
            scene_->instances[index].hasVehicleShadowAlignedBounds = true;
        }
        // On a map with underground blocks, the parts with an underground
        // counterpart (the same material file name in the open-air
        // environment list): open-air only, and a copy with the underground
        // material for the underground environment.
        if (!scene_->undergroundProbe.zones.empty() && undergroundMaterials.size() == openAirMaterialPaths.size() &&
            !undergroundMaterials.empty()) {
            const auto fileName = [](const std::string &path) {
                const std::size_t slash = path.find_last_of('\\');
                return slash == std::string::npos ? path : path.substr(slash + 1u);
            };
            const std::size_t vehicleEnd = scene_->instances.size();
            for (std::size_t index = firstInstance; index < vehicleEnd; ++index) {
                if (scene_->instances[index].materialIndex >= scene_->materials.size()) continue;
                const std::string name = fileName(scene_->materials[scene_->instances[index].materialIndex].sourcePath);
                for (std::size_t part = 0u; part < openAirMaterialPaths.size(); ++part) {
                    if (fileName(openAirMaterialPaths[part]) != name || undergroundMaterials[part] == nullptr) continue;
                    auto copy = scene_->instances[index];
                    copy.id = scene_->instances.size() + 1u;
                    copy.materialIndex = MaterialIndex(undergroundMaterials[part].get());
                    copy.vehicleEnvironment = 2u;
                    scene_->instances[index].vehicleEnvironment = 1u;
                    scene_->instances.push_back(std::move(copy));
                    break;
                }
            }
        }
        for (std::size_t index = firstLight;
             index < scene_->lights.size(); ++index) {
            scene_->lights[index].dynamicVehicle = true;
            scene_->lights[index].dynamicVehicleIndex = vehicleIndex;
            // CTrackMania::VehicleSetVisibility enables bit 28 on the
            // vehicle CHmsItem while its selected visual is shown.
            scene_->lights[index].lensFlareEnabled = true;
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                const sandbox::PhysicsSandboxRenderLight &light =
                        scene_->lights[index];
                std::fprintf(stderr,
                             "vehicle render light path=%s flare=%s "
                             "flags=%08x size=%g bias=%g max=%g facing=%g "
                             "position=%g,%g,%g direction=%g,%g,%g "
                             "frustum=%u center=%g,%g,%g half=%g,%g,%g "
                             "frustumFlags=%08x brake=%u target=%u lod=%u\n",
                             light.sourcePath.c_str(),
                             light.flareBitmapPath.c_str(), light.flags,
                             light.flareSize, light.flareZBias,
                             light.flareMaximumDistance,
                             light.flareFacingCosine,
                             light.position.x, light.position.y,
                             light.position.z, light.direction.x,
                             light.direction.y, light.direction.z,
                             light.frustumOrthographic ? 1u : 0u,
                             light.frustumCenter.x,
                             light.frustumCenter.y,
                             light.frustumCenter.z,
                             light.frustumHalfExtents.x,
                             light.frustumHalfExtents.y,
                             light.frustumHalfExtents.z,
                             light.frustumFlags,
                             light.vehicleBrakeInput ? 1u : 0u,
                             static_cast<unsigned>(
                                     light.vehicleVisualTarget),
                             light.lodLevel);
            }
        }
        ClassifyRenderLayers(*scene_);
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "vehicle render instances=%zu diagnostics=%zu\n",
                         scene_->instances.size() - firstInstance,
                         scene_->diagnostics.size() - firstDiagnostic);
            for (std::size_t index = firstDiagnostic;
                 index < scene_->diagnostics.size() &&
                 index < firstDiagnostic + 10u; ++index) {
                std::fprintf(stderr, "vehicle render diagnostic: %s\n",
                             scene_->diagnostics[index].message.c_str());
            }
        }
        return scene_->instances.size() != firstInstance;
    }

    bool AppendCloud(const StaticSolidPrototype &prototype,
                     std::uint32_t cloudSolidIndex,
                     std::uint32_t cloudRootIndex) {
        CPlugSolid *solid = prototype.SourceSolid();
        CPlugTree *root = solid != nullptr ? solid->CollisionTree() : nullptr;
        if (!scene_ || root == nullptr) {
            return false;
        }
        GmIso4 identity;
        identity.SetIdentity();
        StaticSceneModel model(
                prototype, identity, StaticScenePurpose::Generated);
        StaticSceneProvenance provenance;
        provenance.sceneObjectId = "CFuncClouds";
        provenance.authored = true;
        model.SetProvenance(std::move(provenance));
        const std::size_t firstInstance = scene_->instances.size();
        const std::size_t firstDiagnostic = scene_->diagnostics.size();
        AppendTree(model, *root, identity, nullptr, true, 0u, 0.0f);
        for (std::size_t index = firstInstance;
             index < scene_->instances.size(); ++index) {
            scene_->instances[index].dynamicCloud = true;
            scene_->instances[index].cloudSolidIndex = cloudSolidIndex;
            scene_->instances[index].cloudRootIndex = cloudRootIndex;
            scene_->instances[index].castsShadows = false;
        }
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "cloud render solid=%u instances=%zu\n",
                         cloudSolidIndex,
                         scene_->instances.size() - firstInstance);
            for (std::size_t index = firstDiagnostic;
                 index < scene_->diagnostics.size(); ++index) {
                std::fprintf(stderr, "cloud render diagnostic: %s\n",
                             scene_->diagnostics[index].message.c_str());
            }
        }
        return scene_->instances.size() != firstInstance;
    }

    std::uint32_t ParticleMaterialIndex(const CPlugMaterial *material) {
        return MaterialIndex(material);
    }

private:
    std::optional<std::uint32_t> TextureIndex(
            const std::shared_ptr<const MaterialRenderImageDefinition>
                    &image,
            const std::string &loosePlainPath) {
        // Images stay encoded (the file's bytes): renderers decode their
        // texels on the GPU. Decoded images (generated ones) keep theirs.
        std::shared_ptr<const std::vector<std::uint8_t>> encoded;
        EncodedTexture::Kind kind = EncodedTexture::Kind::None;
        std::vector<EncodedTexture::Level> looseLevels;
        std::optional<bool> nativeBlendFromOpacityEligible;
        std::vector<std::optional<bool>> looseMipOpacityEligibility;
        const std::vector<MaterialRenderImageDefinition::MipLevel>
                *archivedMipLevels = nullptr;
        std::string sourcePath;
        std::uint32_t width = 0u;
        std::uint32_t height = 0u;
        const std::vector<std::uint8_t> *pixels = nullptr;
        if (image && image->width != 0u && image->height != 0u &&
            (image->encoded != nullptr ||
             image->rgbaPixels.size() ==
                     static_cast<std::size_t>(image->width) *
                             image->height * 4u)) {
            sourcePath = image->selectedPath;
            width = image->width;
            height = image->height;
            pixels = image->encoded != nullptr ? nullptr : &image->rgbaPixels;
            encoded = image->encoded;
            kind = static_cast<EncodedTexture::Kind>(image->encodedKind);
            archivedMipLevels = &image->mipLevels;
            nativeBlendFromOpacityEligible = image->nativeBlendFromOpacityEligible;
        } else if (readGameData_ && !loosePlainPath.empty()) {
            std::string relative = loosePlainPath;
            std::replace(relative.begin(), relative.end(), '\\', '/');
            const std::filesystem::path path = "gamedata:" + relative;
            const auto cached = textureIndices_.find(path.string());
            if (cached != textureIndices_.end()) {
                return cached->second;
            }
            std::vector<std::uint8_t> bytes;
            if (readGameData_(loosePlainPath, &bytes) && !bytes.empty()) {
                std::string extension = path.extension().string();
                std::transform(extension.begin(), extension.end(),
                               extension.begin(), [](unsigned char value) {
                                   return static_cast<char>(
                                           std::tolower(value));
                               });
                const auto looseKind = extension == ".dds" ? EncodedTexture::Kind::Dds
                        : extension == ".tga" ? EncodedTexture::Kind::Tga : EncodedTexture::Kind::None;
                const auto probed = EncodedTexture::Probe(looseKind, bytes.data(), bytes.size());
                if (probed && !probed->levels.empty()) {
                    if (looseKind == EncodedTexture::Kind::Dds) {
                        looseLevels = probed->levels;
                        for (std::size_t level = 0u; level < looseLevels.size(); ++level) {
                            looseMipOpacityEligibility.push_back(
                                    NativeDdsBlendFromOpacityEligible(
                                            bytes.data(), bytes.size(),
                                            static_cast<std::uint32_t>(level)));
                        }
                        nativeBlendFromOpacityEligible = looseMipOpacityEligibility.front();
                    } else {
                        nativeBlendFromOpacityEligible = NativeTgaBlendFromOpacityEligible(
                                bytes.data(), bytes.size());
                    }
                    sourcePath = path.string();
                    width = probed->levels.front().width;
                    height = probed->levels.front().height;
                    kind = looseKind;
                    encoded = std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes));
                    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                        std::fprintf(stderr,
                                     "loose installed image found path=%s size=%ux%u\n",
                                     sourcePath.c_str(), width, height);
                    }
                }
            }
        }
        if ((pixels == nullptr && encoded == nullptr) || width == 0u || height == 0u ||
            (pixels != nullptr && pixels->size() != static_cast<std::size_t>(width) * height * 4u)) {
            return std::nullopt;
        }
        const auto found = textureIndices_.find(sourcePath);
        if (found != textureIndices_.end()) {
            return found->second;
        }
        sandbox::PhysicsSandboxRenderTexture texture;
        texture.id = scene_->textures.size() + 1u;
        texture.sourcePath = sourcePath;
        texture.width = width;
        texture.height = height;
        if (pixels != nullptr) texture.rgbaPixels = *pixels;
        texture.encoded = encoded;
        texture.encodedKind = static_cast<std::uint8_t>(kind);
        texture.nativeBlendFromOpacityEligible = nativeBlendFromOpacityEligible;
        if (archivedMipLevels != nullptr) {
            texture.mipLevels.reserve(archivedMipLevels->size());
            for (const auto &level : *archivedMipLevels) {
                texture.mipLevels.push_back(
                        {level.width, level.height, level.rgbaPixels,
                         level.nativeBlendFromOpacityEligible});
            }
        } else if (!looseLevels.empty()) {
            texture.mipLevels.reserve(looseLevels.size());
            for (std::size_t index = 0u; index < looseLevels.size(); ++index) {
                texture.mipLevels.push_back(
                        {looseLevels[index].width, looseLevels[index].height, {},
                         looseMipOpacityEligibility[index]});
            }
        }
        const std::uint32_t index =
                static_cast<std::uint32_t>(scene_->textures.size());
        scene_->textures.push_back(std::move(texture));
        textureIndices_.emplace(sourcePath, index);
        return index;
    }

    void AddDiagnostic(
            sandbox::PhysicsSandboxRenderDiagnosticCode code,
            std::string message,
            const StaticSceneProvenance &provenance) {
        scene_->diagnostics.push_back(
                {code, std::move(message), PublicProvenance(provenance)});
    }

    std::uint32_t MaterialIndex(
            const CPlugMaterial *material,
            const MaterialRenderDefinition *directShaderDefinition = nullptr) {
        auto &indices = directShaderDefinition != nullptr
                ? directShaderMaterialIndices_[directShaderDefinition]
                : materialIndices_;
        const auto found = indices.find(material);
        if (found != indices.end()) {
            return found->second;
        }
        auto output = PublicMaterial(
                directShaderDefinition != nullptr ? directShaderDefinition :
                material != nullptr ? &material->ReplayRenderDefinition() : nullptr,
                material != nullptr
                        ? static_cast<std::uint8_t>(material->SurfaceMaterialId())
                        : 0u);
        output.id = scene_->materials.size() + 1u;
        const std::uint32_t index =
                static_cast<std::uint32_t>(scene_->materials.size());
        scene_->materials.push_back(std::move(output));
        indices.emplace(material, index);
        return index;
    }

    struct EffectiveVpackerShader {
        const CPlugShader *shader = nullptr;
        const MaterialRenderDefinition *definition = nullptr;
        std::uint32_t visibleId = 1u;
        std::uint32_t archiveFlags = 0u;
        bool available = false;
        bool usesMaterialParameters = false;
    };

    EffectiveVpackerShader VpackerShader(
            const CPlugTree &tree,
            const CPlugMaterial *material) const {
        if (materialMoodIsNight_ && material != nullptr) {
            const MaterialRenderDefinition *night =
                    material->ReplayRenderDefinition().NightVariant();
            if (night != nullptr) {
                return {nullptr, night, night->EffectiveShaderVisibleId().value_or(night->ShaderVisibleId()),
                        night->ShaderFlags(), !night->ShaderDisabled(), true};
            }
        }
        const CPlugShader *shader = tree.Shader();
        return {shader, nullptr,
                shader != nullptr ? shader->VisibleId() : 1u,
                shader != nullptr ? shader->ArchiveFlags() : 0u,
                shader != nullptr,
                material != nullptr &&
                        (!tree.MaterialPreservesDirectShader() ||
                         shader == material->ReplayArchiveShader())};
    }

    std::uint32_t VpackerShaderIndex(
            const EffectiveVpackerShader &effective,
            const CPlugMaterial *material) {
        if (effective.shader != nullptr) {
            const auto shaderEntry =
                    vpackerShaderIndices_.find(effective.shader);
            if (shaderEntry != vpackerShaderIndices_.end()) {
                return shaderEntry->second;
            }
        }

        std::uint32_t index = UINT32_MAX;
        const bool materialInstantiatedShader = effective.definition != nullptr;
        const MaterialRenderDefinition *definition = effective.definition;
        if (definition == nullptr && material != nullptr) {
            definition = &material->ReplayRenderDefinition();
        }
        const MaterialRenderDefinition *materialDefinition =
                material != nullptr
                ? &material->ReplayRenderDefinition() : nullptr;
        if (definition != nullptr || materialDefinition != nullptr) {
            const std::string shaderPath =
                    definition != nullptr &&
                            !definition->ShaderSelectedPath().empty()
                    ? definition->ShaderSelectedPath()
                    : definition != nullptr
                    ? definition->ShaderPlainPath()
                    : std::string{};
            const std::string materialPath =
                    materialDefinition != nullptr &&
                            !materialDefinition->MaterialPlainPath().empty()
                    ? materialDefinition->MaterialPlainPath()
                    : materialDefinition != nullptr
                    ? materialDefinition->MaterialSelectedPath()
                    : std::string{};
            // Direct archive shaders are loadable FID resources in native and
            // therefore share identity across materials which select the same
            // shader path. Mood variants are material-instantiated shaders;
            // their material FID is the shared resource identity.
            const std::string &path = materialInstantiatedShader &&
                            !materialPath.empty()
                    ? materialPath
                    : !shaderPath.empty() ? shaderPath : materialPath;
            if (!path.empty()) {
                std::map<std::string, std::string> bitmapParameters;
                std::optional<std::array<u32, 5u>> flagsParameter;
                const std::optional<u32> fillValue = effective.usesMaterialParameters && definition != nullptr
                        ? definition->ShaderFillValueParameter() : std::nullopt;
                if (effective.usesMaterialParameters && definition != nullptr) {
                    bitmapParameters = definition->ShaderBitmapParameters();
                    flagsParameter = definition->ShaderFlagsParameter();
                }
                // SBitmap::Compare (00871320) compares the sampler id and
                // bitmap FID. The generic shader filename alone cannot merge
                // shaders loaded with different custom bitmap parameters.
                const auto [entry, inserted] =
                        vpackerShaderResourceIndices_.try_emplace(
                                std::make_tuple(path, std::move(bitmapParameters),
                                                flagsParameter, fillValue),
                                nextVpackerShaderIndex_);
                index = entry->second;
                if (inserted) ++nextVpackerShaderIndex_;
            }
        }
        if (index == UINT32_MAX && material != nullptr) {
            const auto [entry, inserted] =
                    vpackerMaterialIndices_.try_emplace(
                            material, nextVpackerShaderIndex_);
            index = entry->second;
            if (inserted) ++nextVpackerShaderIndex_;
        }
        if (index == UINT32_MAX) {
            index = nextVpackerShaderIndex_++;
        }
        if (effective.shader != nullptr) {
            vpackerShaderIndices_.emplace(effective.shader, index);
        }
        return index;
    }

    sandbox::PhysicsSandboxRenderMaterial PublicMaterial(
            const MaterialRenderDefinition *source,
            std::uint8_t surfaceMaterialId) {
        sandbox::PhysicsSandboxRenderMaterial output;
        if (source != nullptr) {
            const MaterialRenderDefinition &definition = *source;
            output.sourcePath = PreferredPath(
                    definition.MaterialPlainPath(),
                    definition.MaterialSelectedPath());
            output.modelPath = PreferredPath(
                    definition.MaterialModelPlainPath(),
                    definition.MaterialModelSelectedPath());
            output.shaderPath = PreferredPath(
                    definition.ShaderPlainPath(),
                    definition.ShaderSelectedPath());
            output.shaderClassId = definition.ShaderClassId();
            output.shaderRequirementFlags =
                    definition.ShaderRequirementFlags();
            output.effectiveShaderRequirementFlags =
                    definition.EffectiveShaderRequirementFlags();
            output.shaderRequirementsByOpacity = {{
                    definition.EffectiveShaderRequirementFlagsForOpacity(false),
                    definition.EffectiveShaderRequirementFlagsForOpacity(true)}};
            output.shaderFlags = definition.ShaderFlags();
            output.shaderShadowReceiverGroupMask =
                    definition.ShaderShadowReceiverGroupMask();
            output.shaderTransTreeMipEnabled =
                    definition.ShaderTransTreeMipEnabled();
            output.shaderVisibleId = definition.EffectiveShaderVisibleId().value_or(definition.ShaderVisibleId());
            output.shaderApplyField = definition.ShaderApplyField();
            output.shaderApplyField2 = definition.ShaderApplyField2();
            output.shaderTextureOperationConstant =
                    definition.ShaderTextureOperationConstant();
            output.shaderTextureApplyCount =
                    definition.ShaderTextureApplyCount();
            output.shaderTextureApplySlotsComplete =
                    definition.ShaderTextureApplySlotsComplete();
            for (const auto &apply : definition.ShaderTextureApplies()) {
                sandbox::PhysicsSandboxTextureApply address;
                address.classId = apply.classId;
                address.samplerName = apply.samplerName;
                address.hasBitmapReference = apply.hasBitmapReference;
                address.samplerFlags = apply.samplerFlags;
                address.samplerBorderColor = apply.samplerBorderColor;
                address.textureOperation = apply.textureOperation;
                address.mipMapLodBias = apply.mipMapLodBias;
                address.archivedField2c = apply.archivedField2c;
                address.generatedUv = apply.generatedUv;
                address.textureCoordinateIndex = apply.textureCoordinateIndex;
                address.textureCoordinateTransform = apply.textureCoordinateTransform;
                address.textureCoordinateMatrix = apply.textureCoordinateMatrix;
                output.shaderTextureApplies.push_back(std::move(address));
            }
            output.shaderPassesComplete = definition.ShaderPassesComplete();
            if (definition.GenericMaterial()) {
                output.genericMaterialValues =
                        definition.GenericMaterial()->values;
                output.genericMaterialFlags =
                        definition.GenericMaterial()->flags;
                output.hasGenericMaterial = true;
            }
            output.surfaceMaterialId = surfaceMaterialId;
            output.shaderDisabled = definition.ShaderDisabled();
            output.water = definition.HasBitmapRenderWater();
            for (const auto &function : definition.ShaderUvFunctions()) {
                sandbox::PhysicsSandboxShaderUvFunction outputFunction;
                outputFunction.hasLayerBinding = function.hasLayerBinding;
                outputFunction.decoded = function.decoded;
                outputFunction.sourcePath = function.sourcePlainPath;
                outputFunction.selectedPath = function.selectedPath;
                outputFunction.period = function.period;
                outputFunction.phase = function.phase;
                outputFunction.inputId = function.inputId;
                outputFunction.inputName = function.inputName;
                outputFunction.layerName = function.layerName;
                outputFunction.signalFlags = function.signalFlags;
                outputFunction.base = function.base;
                outputFunction.velocity = function.velocity;
                outputFunction.scale = function.scale;
                output.shaderUvFunctions.push_back(std::move(outputFunction));
            }
            for (const MaterialRenderBitmapDefinition &bitmap :
                 definition.Bitmaps()) {
                sandbox::PhysicsSandboxMaterialBitmap outputBitmap;
                outputBitmap.samplerName = bitmap.samplerName;
                outputBitmap.sourcePath = PreferredPath(
                        bitmap.selectedPath, bitmap.plainPath);
                outputBitmap.logicalSourcePath = bitmap.plainPath;
                outputBitmap.imageSourcePath = bitmap.imagePlainPath;
                outputBitmap.bitmapClassId = bitmap.bitmapClassId;
                outputBitmap.renderClassId = bitmap.renderClassId;
                outputBitmap.cameraRenderFlags = bitmap.cameraRenderFlags;
                outputBitmap.cameraRenderPostFlags = bitmap.cameraRenderPostFlags;
                outputBitmap.cameraRenderVisibleFilters = bitmap.cameraRenderVisibleFilters;
                outputBitmap.archivedFlags4c = bitmap.archivedFlags4c;
                outputBitmap.archivedFlags50 = bitmap.archivedFlags50;
                outputBitmap.archivedFlags54 = bitmap.archivedFlags54;
                outputBitmap.archivedSamplerFlags =
                        bitmap.archivedSamplerFlags;
                outputBitmap.archivedSamplerBorderColor =
                        bitmap.archivedSamplerBorderColor;
                outputBitmap.archivedTextureOperation =
                        bitmap.archivedTextureOperation;
                outputBitmap.archivedMipMapLodBias =
                        bitmap.archivedMipMapLodBias;
                outputBitmap.archivedBitmapMipMapLodBias =
                        bitmap.archivedBitmapMipMapLodBias;
                outputBitmap.archivedBumpScale = bitmap.archivedBumpScale;
                outputBitmap.archivedBumpMipScale =
                        bitmap.archivedBumpMipScale;
                outputBitmap.archivedBitmapBorderColor = bitmap.archivedBitmapBorderColor;
                outputBitmap.archivedMipMapLowerAlpha = bitmap.archivedMipMapLowerAlpha;
                outputBitmap.archivedMipAlphaFadeFactors = bitmap.archivedMipAlphaFadeFactors;
                outputBitmap.shaderTextureApplyIndex =
                        bitmap.shaderTextureApplyIndex;
                outputBitmap.generatedUv = bitmap.generatedUv;
                outputBitmap.textureCoordinateIndex =
                        bitmap.textureCoordinateIndex;
                outputBitmap.textureCoordinateTransform =
                        bitmap.textureCoordinateTransform;
                outputBitmap.textureCoordinateMatrix =
                        bitmap.textureCoordinateMatrix;
                outputBitmap.textureIndex = TextureIndex(
                        bitmap.image, bitmap.imagePlainPath);
                if (bitmap.fileGen) {
                    outputBitmap.fileGenKind = bitmap.fileGen->kind;
                    outputBitmap.fileGenIntegerParameters =
                            bitmap.fileGen->integerParameters;
                    outputBitmap.fileGenVectorParameters =
                            bitmap.fileGen->vectorParameters;
                    outputBitmap.fileGenFloatParameters =
                            bitmap.fileGen->floatParameters;
                }
                if (bitmap.hemisphere) {
                    outputBitmap.hemisphereLayout =
                            bitmap.hemisphere->layout;
                    outputBitmap.hemisphereRadius =
                            bitmap.hemisphere->radius;
                    outputBitmap.hemisphereUnderBlend =
                            bitmap.hemisphere->underBlend;
                }
                if (bitmap.lightFromMap) {
                    outputBitmap.lightFromMapMinimumAtlasGrid =
                            bitmap.lightFromMap->minimumAtlasGrid;
                    outputBitmap.lightFromMapMaximumAtlasGrid =
                            bitmap.lightFromMap->maximumAtlasGrid;
                    outputBitmap.lightFromMapObjectYRange =
                            bitmap.lightFromMap->objectYRange;
                    outputBitmap.lightFromMapVisibleFilters =
                            bitmap.lightFromMap->visibleFilters;
                    outputBitmap.lightFromMapRgbRange =
                            bitmap.lightFromMap->rgbRange;
                    outputBitmap.lightFromMapAmbientDiffuseRange =
                            bitmap.lightFromMap->ambientDiffuseRange;
                    outputBitmap.lightFromMapDynamicRange =
                            bitmap.lightFromMap->dynamicRange;
                }
                if (bitmap.lightOcc) {
                    outputBitmap.lightOccProjectionExtent =
                            bitmap.lightOcc->projectionExtent;
                    outputBitmap.lightOccUnderBlend =
                            bitmap.lightOcc->underBlend;
                    outputBitmap.lightOccSourceBitmapPath =
                            bitmap.lightOcc->sourceBitmapPlainPath;
                    outputBitmap.textureIndex = TextureIndex(
                            nullptr,
                            bitmap.lightOcc->sourceBitmapPlainPath.empty()
                                    ? std::string{}
                                    : [&bitmap] {
                                          std::string path = bitmap.lightOcc
                                                  ->sourceBitmapPlainPath;
                                          constexpr std::string_view suffix =
                                                  "\\CloudsMask.Texture.gbx";
                                          const std::size_t marker =
                                                  path.rfind(suffix);
                                          if (marker != std::string::npos) {
                                              path.replace(marker,
                                                           suffix.size(),
                                                           "\\Image\\CloudsMask.dds");
                                          }
                                          return path;
                                      }());
                }
                std::optional<std::uint32_t> looseClearColor;
                if (bitmap.water && !bitmap.water->clearColor &&
                    !bitmap.water->clearBitmapImagePlainPath.empty() && readGameData_) {
                    // The clear image is a loose GameData file: sample it
                    // here as the packed case does while decoding.
                    std::vector<std::uint8_t> bytes;
                    const std::string &imagePath = bitmap.water->clearBitmapImagePlainPath;
                    if (readGameData_(imagePath, &bytes) && !bytes.empty()) {
                        std::string lower = imagePath;
                        std::transform(lower.begin(), lower.end(), lower.begin(),
                                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                        const bool dds = lower.size() >= 4u && lower.compare(lower.size() - 4u, 4u, ".dds") == 0;
                        const auto image = dds ? DdsFormat::DecodeRgba(bytes.data(), bytes.size())
                                               : TgaFormat::DecodeRgba(bytes.data(), bytes.size());
                        if (image && image->width != 0u && image->height != 0u) {
                            const auto x = NativeBitmapClear::PixelCoordinate(image->width, bitmap.water->clearBitmapUv[0]);
                            const auto y = NativeBitmapClear::PixelCoordinate(image->height, bitmap.water->clearBitmapUv[1]);
                            const std::size_t offset = (static_cast<std::size_t>(y) * image->width + x) * 4u;
                            const auto &pixels = image->pixels;
                            looseClearColor =
                                    static_cast<std::uint32_t>(pixels[offset + 3u]) << 24u |
                                    static_cast<std::uint32_t>(pixels[offset + 0u]) << 16u |
                                    static_cast<std::uint32_t>(pixels[offset + 1u]) << 8u |
                                    static_cast<std::uint32_t>(pixels[offset + 2u]);
                        }
                    }
                }
                if (bitmap.water) {
                    outputBitmap.waterFrustum = bitmap.water->frustum;
                    outputBitmap.waterCameraTransform =
                            bitmap.water->cameraTransform;
                    outputBitmap.waterClearColor = looseClearColor ? looseClearColor : bitmap.water->clearColor;
                    outputBitmap.waterFogImageSourcePath =
                            bitmap.water->clearBitmapImagePlainPath;
                    outputBitmap.waterFogBitmapFlags4c =
                            bitmap.water->clearBitmapFlags4c;
                    outputBitmap.waterFogBitmapFlags50 =
                            bitmap.water->clearBitmapFlags50;
                    // Native GPU constant 42 reads RenderWater +184 (chunk 0x09087006).
                    outputBitmap.waterFogDepth = bitmap.water->normalScaleY;
                    outputBitmap.waterFlags = bitmap.water->flags;
                    outputBitmap.waterVisibleFilters = bitmap.water->visibleFilters;
                    outputBitmap.waterMinimumHeight =
                            bitmap.water->minimumHeight;
                    outputBitmap.waterWaveStep = bitmap.water->waveStep;
                    outputBitmap.waterNormalScaleX =
                            bitmap.water->normalScaleX;
                    outputBitmap.waterNormalScaleY =
                            bitmap.water->normalScaleY;
                }
                output.bitmaps.push_back(std::move(outputBitmap));
                output.cubeMap = output.cubeMap ||
                        bitmap.renderClassId ==
                                TMNF_CLASS_CPlugBitmapRenderCubeMap;
                output.renderTarget = output.renderTarget ||
                        bitmap.renderClassId ==
                                TMNF_CLASS_CPlugBitmapRenderScene3d;
                output.transparent = output.transparent ||
                        bitmap.samplerName.find("Translucent") !=
                                std::string::npos;
            }
            const auto publicProgram = [](
                    const MaterialRenderShaderProgramDefinition &program) {
                sandbox::PhysicsSandboxShaderProgram result;
                result.usesFileReference = program.usesFileReference;
                result.sourcePath = program.plainPath;
                result.selectedPath = program.selectedPath;
                result.classId = program.classId;
                result.source = program.source;
                result.outputAlphaTextureApplyIndex =
                        program.outputAlphaTextureApplyIndex;
                result.values = program.values;
                result.skippedSamplers = program.skippedSamplers;
                result.loads.reserve(program.loads.size());
                for (const MaterialRenderShaderLoadDefinition &load :
                     program.loads) {
                    result.loads.push_back(
                            {load.name, load.descriptorWords});
                }
                return result;
            };
            output.shaderPasses.reserve(definition.ShaderPasses().size());
            // FOREVERVIEWER_SHADER_PIPELINES=TEXT (diagnostic): the passes of
            // the materials whose source path contains TEXT.
            if (const char *pipelines = std::getenv("FOREVERVIEWER_SHADER_PIPELINES");
                pipelines != nullptr && output.sourcePath.find(pipelines) != std::string::npos) {
                std::fprintf(stderr,
                             "scene material pipeline source=%s definition_passes=%zu shader=%s\n",
                             output.sourcePath.c_str(),
                             definition.ShaderPasses().size(),
                             output.shaderPath.c_str());
            }
            for (const MaterialRenderShaderPassDefinition &pass :
                 definition.ShaderPasses()) {
                sandbox::PhysicsSandboxShaderPass result;
                result.renderState = pass.renderState;
                result.parameterIds = pass.parameterIds;
                result.vertexProgram = publicProgram(pass.vertexProgram);
                result.pixelProgram = publicProgram(pass.pixelProgram);
                output.shaderPasses.push_back(std::move(result));
            }
            output.transparent = output.transparent || output.water ||
                    ((output.shaderApplyField & 0x1fu) == 4u &&
                     ((output.shaderApplyField >> 5u) & 0x1fu) == 5u) ||
                    PathSuggestsTransparency(output.sourcePath) ||
                    PathSuggestsTransparency(output.modelPath) ||
                    PathSuggestsTransparency(output.shaderPath) ||
                    output.sourcePath.find(
                            "Clouds\\Media\\Material\\Clouds") !=
                            std::string::npos;
            output.additive = PathSuggestsAdditive(output.modelPath) ||
                    PathSuggestsAdditive(output.shaderPath) ||
                    ((output.shaderApplyField & 0x1fu) == 1u &&
                     ((output.shaderApplyField >> 5u) & 0x1fu) == 1u);
            if (definition.NightVariant() != nullptr) {
                output.nightVariant =
                        std::make_shared<const sandbox::PhysicsSandboxRenderMaterial>(
                                PublicMaterial(definition.NightVariant(),
                                               surfaceMaterialId));
            }
        }
        if (!output.hasGenericMaterial && output.sourcePath.empty() &&
            output.modelPath.empty() && output.shaderPath.empty() &&
            output.bitmaps.empty() && output.shaderPasses.empty()) {
            // GetSupportedShader/CPlugTree::SetVisual constructs a
            // CPlugShaderApply when a material or visual has no authored
            // device shader. Preserve its constructor state instead of
            // treating that visual as unrenderable.
            output.genericMaterialValues = {{
                    1.0f, 1.0f, 1.0f, 1.0f,
                    1.0f, 1.0f, 1.0f, 1.0f,
                    1.0f, 1.0f, 20.0f,
                    1.0f, 1.0f, 1.0f,
                    0.0f, 0.0f, 0.0f,
                    1.0f, 1.0f, 1.0f, 1.0f}};
            output.genericMaterialFlags = 0x5u;
            output.hasGenericMaterial = true;
        }
        return output;
    }

    std::optional<std::uint32_t> MeshIndex(
            CPlugVisual &visual,
            const StaticSceneProvenance &provenance) {
        const auto found = meshIndices_.find(&visual);
        if (found != meshIndices_.end()) {
            return found->second;
        }
        const unsigned long vertexCount = visual.GetTotalVertexCount();
        // Empty visual providers are valid archive nodes (notably unused
        // CPlugVisualSprite/LOD arms). The native renderer submits nothing
        // for them; only a non-empty provider that cannot expose its authored
        // vertices is an unsupported visual.
        if (vertexCount == 0u) {
            return std::nullopt;
        }
        std::vector<GxVertex> source =
                visual.CanonicalVertices(1, 1, 1);
        if (source.size() != vertexCount) {
            AddDiagnostic(
                    sandbox::PhysicsSandboxRenderDiagnosticCode::
                            UnsupportedVisual,
                    std::string("visual has no supported vertex stream (type=") +
                            typeid(visual).name() + ", vertices=" +
                            std::to_string(vertexCount) + ", streams=" +
                            std::to_string(visual.VertexStreamCount()) +
                            ", texcoords=" +
                            std::to_string(visual.TexCoordSetCount()) + ')',
                    provenance);
            return std::nullopt;
        }

        sandbox::PhysicsSandboxRenderMesh mesh;
        mesh.id = scene_->meshes.size() + 1u;
        const auto *archiveVisual =
                dynamic_cast<const StaticSolidArchiveVisual *>(&visual);
        mesh.sprite = archiveVisual != nullptr && archiveVisual->IsSprite();
        if (mesh.sprite) {
            mesh.spriteRecordStride = archiveVisual->SpriteRecordStride();
            const StaticSolidArchiveSpriteDefinition &sprite =
                    archiveVisual->SpriteDefinition();
            mesh.spriteFlags = sprite.flags;
            mesh.spriteGlobalDirection = {
                    sprite.globalDirection.x,
                    sprite.globalDirection.y,
                    sprite.globalDirection.z};
            mesh.spritePivotPoint = {
                    sprite.pivotPoint.x, sprite.pivotPoint.y};
            mesh.spriteAtlasGridU = sprite.atlasGridU;
            mesh.spriteAtlasGridV = sprite.atlasGridV;
        }
        mesh.nativeVertexPrelightEligible =
                dynamic_cast<const CPlugVisualIndexedTriangles *>(&visual) !=
                        nullptr &&
                !mesh.sprite;
        mesh.nativeUnitVectorCompressionEligible = visual.IsGeometryStatic() &&
                dynamic_cast<const CPlugVisual3D *>(&visual) != nullptr &&
                !mesh.sprite && visual.VertexStreamCount() == 0u;
        mesh.nativeFaceCullDisabled = visual.NativeFaceCullDisabled();
        mesh.nativeVertexPrelightSplitCount = visual.NativeSplitCount();
        if (mesh.nativeVertexPrelightSplitCount) {
            mesh.nativeVisualSplits.reserve(visual.NativeSplits().size());
            for (const auto &split : visual.NativeSplits()) {
                mesh.nativeVisualSplits.push_back({split.indexStart, split.vertexStart,
                        {split.bounds.center.x, split.bounds.center.y,
                         split.bounds.center.z},
                        {split.bounds.halfExtents.x, split.bounds.halfExtents.y,
                         split.bounds.halfExtents.z}});
            }
        }
        mesh.vertices.resize(mesh.sprite ? vertexCount * 4u : vertexCount);

        GxTexCoordSet uv0;
        GxTexCoordSet uv1;
        GxTexCoordSet uv2;
        mesh.hasUv0 = mesh.sprite ||
                (visual.VStreamOrClassic_GetTexCoordSet(
                         uv0, 0u, nullptr) != 0 &&
                 uv0.Count() == vertexCount);
        mesh.hasUv1 = visual.VStreamOrClassic_GetTexCoordSet(
                uv1, 1u, nullptr) != 0 && uv1.Count() == vertexCount;
        mesh.hasUv2 = visual.VStreamOrClassic_GetTexCoordSet(
                uv2, 2u, nullptr) != 0 && uv2.Count() == vertexCount;
        auto *visual3d = dynamic_cast<CPlugVisual3D *>(&visual);
        if (!mesh.sprite && mesh.hasUv0 && visual.HasVertexNormal() &&
            visual3d != nullptr &&
            (visual3d->TangentCount() != vertexCount ||
             visual3d->BinormalCount() != vertexCount)) {
            // CPlugModelTools requests both native tangent declarations when
            // a material shader advertises them. Generating them eagerly is
            // equivalent for this immutable replay render scene and avoids
            // losing the basis before materials and visuals are flattened.
            visual3d->ComputeTangents(0u, 0, 1, 1);
        }
        mesh.hasTangents = visual3d != nullptr &&
                visual3d->TangentCount() == vertexCount &&
                visual3d->BinormalCount() == vertexCount;
        mesh.hasNormals = !mesh.sprite && visual.HasVertexNormal();
        CStridedArray<GmVec3> position1;
        CStridedArray<GmVec3> normal1;
        mesh.hasPosition1 = !mesh.sprite &&
                visual.GetStridedVertexElem(
                        position1, EPlugVDcl_Position1) != 0 &&
                position1.Count() == vertexCount;
        mesh.hasNormal1 = !mesh.sprite &&
                visual.GetStridedVertexElem(normal1, EPlugVDcl_Normal1) != 0 &&
                normal1.Count() == vertexCount;
        mesh.hasVertexColors = mesh.sprite || visual.HasVertexColor();
        if (!mesh.sprite && visual.VertexStreamCount() == 0u &&
            dynamic_cast<const CPlugVisual3D *>(&visual) != nullptr &&
            visual.HasVertexColor()) {
            mesh.vertexColorUpload = visual.IsGeometryStatic()
                    ? sandbox::PhysicsSandboxVertexColorUpload::ClassicStatic
                    : sandbox::PhysicsSandboxVertexColorUpload::ClassicDynamic;
        }

        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            float maximumAbsolutePosition = 0.0f;
            for (const GxVertex &vertex : source) {
                maximumAbsolutePosition = std::max(
                        maximumAbsolutePosition,
                        std::max({std::abs(vertex.position.x),
                                  std::abs(vertex.position.y),
                                  std::abs(vertex.position.z)}));
            }
            if (maximumAbsolutePosition > 20000.0f) {
                std::fprintf(stderr,
                             "sky visual streams=%u texcoords=%u vertices=%lu\n",
                             visual.VertexStreamCount(),
                             visual.TexCoordSetCount(), vertexCount);
                for (u32 streamIndex = 0u;
                     streamIndex < visual.VertexStreamCount(); ++streamIndex) {
                    const CPlugVertexStream *stream =
                            visual.VertexStreamAt(streamIndex);
                    if (stream == nullptr) continue;
                    for (const auto &declaration :
                         stream->DataDeclarations()) {
                        std::fprintf(stderr,
                                     " sky stream[%u] decl=%u type=%u count=%lu\n",
                                     streamIndex,
                                     static_cast<unsigned>(
                                             declaration.Declaration()),
                                     static_cast<unsigned>(declaration.Type()),
                                     declaration.Count());
                    }
                }
                for (u32 setIndex = 0u;
                     setIndex < visual.TexCoordSetCount(); ++setIndex) {
                    GxTexCoordSet set;
                    if (visual.VStreamOrClassic_GetTexCoordSet(
                                set, setIndex, nullptr) == 0 ||
                        set.Count() != vertexCount) {
                        std::fprintf(stderr,
                                     " sky texcoord[%u]=unavailable\n",
                                     setIndex);
                        continue;
                    }
                    float minU = std::numeric_limits<float>::max();
                    float minV = std::numeric_limits<float>::max();
                    float maxU = std::numeric_limits<float>::lowest();
                    float maxV = std::numeric_limits<float>::lowest();
                    for (u32 vertex = 0u; vertex < vertexCount; ++vertex) {
                        const GxTexCoord4 coordinate =
                                set.Coordinate4At(vertex);
                        minU = std::min(minU, coordinate.u);
                        minV = std::min(minV, coordinate.v);
                        maxU = std::max(maxU, coordinate.u);
                        maxV = std::max(maxV, coordinate.v);
                    }
                    std::fprintf(stderr,
                                 " sky texcoord[%u]=%g,%g..%g,%g\n",
                                 setIndex, minU, minV, maxU, maxV);
                }
            }
        }

        if (std::getenv("FOREVERVIEWER_VERTEX_STREAMS") != nullptr) {
            std::fprintf(stderr,
                         "visual streams block=%s object=%s vertices=%lu "
                         "streams=%u position1=%d normal1=%d\n",
                         provenance.blockName.c_str(),
                         provenance.sceneObjectId.c_str(), vertexCount,
                         visual.VertexStreamCount(),
                         mesh.hasPosition1 ? 1 : 0,
                         mesh.hasNormal1 ? 1 : 0);
            for (u32 streamIndex = 0u;
                 streamIndex < visual.VertexStreamCount(); ++streamIndex) {
                const CPlugVertexStream *stream =
                        visual.VertexStreamAt(streamIndex);
                if (stream == nullptr) continue;
                for (const auto &declaration : stream->DataDeclarations()) {
                    std::fprintf(stderr,
                                 " visual stream[%u] decl=%u type=%u count=%lu\n",
                                 streamIndex,
                                 static_cast<unsigned>(
                                         declaration.Declaration()),
                                 static_cast<unsigned>(declaration.Type()),
                                 declaration.Count());
                }
            }
        }

        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr &&
            provenance.blockName == "StadiumRoadMainStartLine") {
            std::fprintf(stderr,
                         "start visual texcoords=%u vertices=%lu\n",
                         visual.TexCoordSetCount(), vertexCount);
            for (u32 setIndex = 0u;
                 setIndex < visual.TexCoordSetCount(); ++setIndex) {
                GxTexCoordSet set;
                if (visual.VStreamOrClassic_GetTexCoordSet(
                            set, setIndex, nullptr) == 0 ||
                    set.Count() != vertexCount) {
                    continue;
                }
                float minU = std::numeric_limits<float>::max();
                float minV = std::numeric_limits<float>::max();
                float maxU = std::numeric_limits<float>::lowest();
                float maxV = std::numeric_limits<float>::lowest();
                for (u32 vertex = 0u; vertex < vertexCount; ++vertex) {
                    const GxTexCoord4 coordinate = set.Coordinate4At(vertex);
                    minU = std::min(minU, coordinate.u);
                    minV = std::min(minV, coordinate.v);
                    maxU = std::max(maxU, coordinate.u);
                    maxV = std::max(maxV, coordinate.v);
                }
                std::fprintf(stderr,
                             " start texcoord[%u]=%g,%g:%g,%g\n",
                             setIndex, minU, minV, maxU, maxV);
            }
        }

        for (u32 index = 0u; index < vertexCount; ++index) {
            const GxVertex &input = source[index];
            const u32 copyCount = mesh.sprite ? 4u : 1u;
            for (u32 copy = 0u; copy < copyCount; ++copy) {
                auto &output = mesh.vertices[index * copyCount + copy];
                output.position = {
                        input.position.x, input.position.y, input.position.z};
                output.normal = {
                        input.normal.x, input.normal.y, input.normal.z};
                if (mesh.hasPosition1) {
                    GmVec3 value{};
                    const bool read = position1.GetAt(index, value);
                    (void)read;
                    output.position1 = {value.x, value.y, value.z};
                } else {
                    output.position1 = output.position;
                }
                if (mesh.hasNormal1) {
                    GmVec3 value{};
                    const bool read = normal1.GetAt(index, value);
                    (void)read;
                    output.normal1 = {value.x, value.y, value.z};
                } else {
                    output.normal1 = output.normal;
                }
                output.color = {
                        input.color[0], input.color[1],
                        input.color[2], input.color[3]};
                if (mesh.sprite) {
                    static constexpr std::array<
                            sandbox::PhysicsSandboxVector2, 4> Corners{{
                            {0.0f, 0.0f}, {1.0f, 0.0f},
                            {1.0f, 1.0f}, {0.0f, 1.0f}}};
                    output.uv0 = Corners[copy];
                    continue;
                }
                if (mesh.hasTangents) {
                    const GmVec3 &tangent = visual3d->tangents[index];
                    const GmVec3 &binormal = visual3d->binormals[index];
                    output.tangent = {
                            tangent.x, tangent.y, tangent.z, 1.0f};
                    output.binormal = {
                            binormal.x, binormal.y, binormal.z};
                }
                if (mesh.hasUv0) {
                    const GxTexCoord4 uv = uv0.Coordinate4At(index);
                    output.uv0 = {uv.u, uv.v};
                }
                if (mesh.hasUv1) {
                    const GxTexCoord4 uv = uv1.Coordinate4At(index);
                    output.uv1 = {uv.u, uv.v};
                }
                if (mesh.hasUv2) {
                    const GxTexCoord4 uv = uv2.Coordinate4At(index);
                    output.uv2 = {uv.u, uv.v};
                }
            }
        }

        if (mesh.sprite) {
            mesh.indices.reserve(vertexCount * 6u);
            for (u32 index = 0u; index < vertexCount; ++index) {
                const u32 base = index * 4u;
                for (u32 corner : {0u, 1u, 2u, 0u, 2u, 3u}) {
                    mesh.indices.push_back(base + corner);
                }
            }
        } else {
            unsigned long indexCount = 0u;
            unsigned short *indices = nullptr;
            visual.GetVertexIndexation(indexCount, indices);
            if (indexCount == 0u) {
                indexCount = vertexCount;
                mesh.indices.reserve(indexCount);
                for (u32 index = 0u; index < indexCount; ++index) {
                    mesh.indices.push_back(index);
                }
            } else if (indices == nullptr) {
                AddDiagnostic(
                        sandbox::PhysicsSandboxRenderDiagnosticCode::
                                InvalidTopology,
                        "visual index stream has no backing storage",
                        provenance);
                return std::nullopt;
            } else {
                mesh.indices.reserve(indexCount);
                for (u32 index = 0u; index < indexCount; ++index) {
                    mesh.indices.push_back(indices[index]);
                }
            }
        }
        bool topologyValid = mesh.indices.size() % 3u == 0u;
        for (std::uint32_t index : mesh.indices) {
            topologyValid = topologyValid && index < mesh.vertices.size();
        }
        if (!topologyValid) {
            AddDiagnostic(
                    sandbox::PhysicsSandboxRenderDiagnosticCode::
                            InvalidTopology,
                    "visual index stream is not a valid triangle list",
                    provenance);
            return std::nullopt;
        }

        if (std::getenv("FOREVERVIEWER_VERTEX_STREAMS") != nullptr &&
            !mesh.indices.empty()) {
            std::array<std::size_t, 5u> residues{};
            for (std::uint32_t index : mesh.indices) {
                ++residues[index % residues.size()];
            }
            std::fprintf(stderr,
                         "visual indices block=%s object=%s count=%zu "
                         "max=%u mod5=%zu,%zu,%zu,%zu,%zu first=",
                         provenance.blockName.c_str(),
                         provenance.sceneObjectId.c_str(),
                         mesh.indices.size(),
                         *std::max_element(mesh.indices.begin(),
                                           mesh.indices.end()),
                         residues[0], residues[1], residues[2], residues[3],
                         residues[4]);
            for (std::size_t index = 0u;
                 index < std::min<std::size_t>(mesh.indices.size(), 24u);
                 ++index) {
                std::fprintf(stderr, "%s%u", index == 0u ? "" : ",",
                             mesh.indices[index]);
            }
            std::fputc('\n', stderr);
        }

        // DDevice_StreamOffset implements Tween shaders by rebinding a
        // single concatenated classic stream at two sub-visual offsets. The
        // archive therefore has no POSITION1/NORMAL1 declarations: derive
        // the second inputs from the next authored frame exactly as D3D did.
        if (!mesh.sprite && !mesh.indices.empty()) {
            const std::uint32_t indexedVertexCount =
                    *std::max_element(mesh.indices.begin(),
                                      mesh.indices.end()) + 1u;
            if (indexedVertexCount > 0u &&
                mesh.vertices.size() % indexedVertexCount == 0u) {
                const std::size_t subVisualCount =
                        mesh.vertices.size() / indexedVertexCount;
                if (subVisualCount > 1u &&
                    subVisualCount <=
                            std::numeric_limits<std::uint32_t>::max()) {
                    mesh.subVisualVertexCount = indexedVertexCount;
                    mesh.subVisualCount = static_cast<std::uint32_t>(
                            subVisualCount);
                    mesh.hasPosition1 = true;
                    mesh.hasNormal1 = mesh.hasNormals;
                    for (std::size_t frame = 0u;
                         frame < subVisualCount; ++frame) {
                        const std::size_t nextFrame =
                                (frame + 1u) % subVisualCount;
                        for (std::uint32_t vertex = 0u;
                             vertex < indexedVertexCount; ++vertex) {
                            auto &output = mesh.vertices[
                                    frame * indexedVertexCount + vertex];
                            const auto &next = mesh.vertices[
                                    nextFrame * indexedVertexCount + vertex];
                            output.position1 = next.position;
                            output.normal1 = next.normal;
                        }
                    }
                }
            }
        }

        const GmBoxAligned &box = visual.BoundingBox();
        mesh.boundsCenter = forevervalidator::Vector3{
                box.center.x, box.center.y, box.center.z};
        mesh.boundsHalfExtents = forevervalidator::Vector3{
                box.halfExtents.x, box.halfExtents.y, box.halfExtents.z};
        mesh.boundsMin = {
                box.center.x - std::fabs(box.halfExtents.x),
                box.center.y - std::fabs(box.halfExtents.y),
                box.center.z - std::fabs(box.halfExtents.z)};
        mesh.boundsMax = {
                box.center.x + std::fabs(box.halfExtents.x),
                box.center.y + std::fabs(box.halfExtents.y),
                box.center.z + std::fabs(box.halfExtents.z)};
        mesh.subsets.push_back(
                {0u, static_cast<std::uint32_t>(mesh.indices.size()), 0u});
        const std::uint32_t result =
                static_cast<std::uint32_t>(scene_->meshes.size());
        scene_->meshes.push_back(std::move(mesh));
        meshIndices_.emplace(&visual, result);
        return result;
    }

    struct HighMipTreePose {
        sandbox::PhysicsSandboxTransform rootParent;
        std::vector<sandbox::PhysicsSandboxTransform> parentLocals;
        bool root = true;
    };

    static bool CanRetainHighMipTreePose(const CPlugTree &tree) {
        // RenderTree (0053065a) uses surface presence only to select a visual
        // bounds test. It neither pushes nor replaces either transform stack.
        return dynamic_cast<const CPlugTreeVisualMip *>(&tree) == nullptr &&
                tree.FunctionTree() == nullptr &&
                !tree.State().groupingMarker &&
                !tree.State().renderBeforeFidParametrization;
    }

    static bool CanRetainCorpusTreePose(const CPlugTree &tree) {
        // CPlugTreeVisualMip::RenderBefore (0086b110) selects a child but does
        // not replace either transform stack. Other callbacks remain unproved.
        return tree.FunctionTree() == nullptr &&
                !tree.State().groupingMarker &&
                (!tree.State().renderBeforeFidParametrization ||
                 dynamic_cast<const CPlugTreeVisualMip *>(&tree) != nullptr);
    }

    void AppendTree(
            const StaticSceneModel &model,
            CPlugTree &tree,
            const GmIso4 &parentIso,
            const CPlugMaterial *inheritedMaterial,
            bool inheritedVisibility,
            std::uint32_t lodLevel,
            float lodFarDistance,
            bool collectVpackerObjects = true,
            bool suppressVpackerMipRecords = false,
            const HighMipTreePose *highMipPose = nullptr,
            const HighMipTreePose *corpusPose = nullptr) {
        const std::uint64_t treeTraversalIndex = nextTreeTraversalIndex_++;
        const std::size_t firstTreeInstance = scene_->instances.size();
        // Vehicle solids store their three complete render variants under
        // top-level selector trees named 1, 2, and 3.  They are not
        // CPlugTreeVisualMip nodes, so preserve that native selector as the
        // public LOD level instead of flattening all three cars into LOD 0.
        bool vehicleVisualSelector = false;
        if (model.Provenance().sceneObjectId == "Vehicle") {
            const char *treeId = tree.PlugId().GetString();
            if (treeId != nullptr && treeId[1] == '\0' &&
                treeId[0] >= '1' && treeId[0] <= '3') {
                lodLevel = static_cast<std::uint32_t>(treeId[0] - '1');
                vehicleVisualSelector = true;
            }
        }
        GmIso4 worldIso;
        tree.ComposeCollisionIso(parentIso, worldIso);
        // CSceneLight creation (007b4bb0): a model root's first direct
        // child whose name starts with "PlaneReflect" gives its lights'
        // reflection plane.
        struct RestorePlaneReflect {
            std::optional<float> &slot;
            std::optional<float> value;
            int &depth;
            ~RestorePlaneReflect() { slot = value; --depth; }
        } restorePlaneReflect{activePlaneReflectY_, activePlaneReflectY_, ++appendTreeDepth_};
        if (appendTreeDepth_ == 1) {
            activePlaneReflectY_.reset();
            for (unsigned long index = 0u; index < tree.GetChildCount(); ++index) {
                CPlugTree *child = tree.GetChild(index);
                const char *childId = child != nullptr ? child->PlugId().GetString() : nullptr;
                if (childId == nullptr || std::strncmp(childId, "PlaneReflect", 12) != 0) continue;
                GmIso4 planeIso;
                child->ComposeCollisionIso(worldIso, planeIso);
                activePlaneReflectY_ = planeIso.translation.y;
                break;
            }
        }
        // The nearest animated tree on the path wins (CFuncTree updates
        // only its own tree's location; descendants follow it).
        const auto previousFuncTree = activeFuncTree_;
        struct RestoreFuncTree {
            std::optional<sandbox::PhysicsSandboxRenderInstance::FuncTreeAnimation> &slot;
            std::optional<sandbox::PhysicsSandboxRenderInstance::FuncTreeAnimation> value;
            ~RestoreFuncTree() { slot = value; }
        } restoreFuncTree{activeFuncTree_, previousFuncTree};
        if (tree.FuncTransform().has_value()) {
            const CPlugTreeFuncTransform &func = *tree.FuncTransform();
            sandbox::PhysicsSandboxRenderInstance::FuncTreeAnimation animation;
            animation.rotate = func.kind == CPlugTreeFuncTransform::Kind::Rotate;
            animation.period = func.period;
            animation.phase = func.phase;
            animation.axis = {func.rotateAxis[0], func.rotateAxis[1], func.rotateAxis[2]};
            animation.angleStart = func.angleStart;
            animation.angleEnd = func.angleEnd;
            animation.translateFrom = {func.translateFrom[0], func.translateFrom[1], func.translateFrom[2]};
            animation.translateTo = {func.translateTo[0], func.translateTo[1], func.translateTo[2]};
            animation.translateFlags = func.translateFlags;
            animation.parentTransform = PublicTransform(parentIso);
            if (tree.HasLocalTransform()) {
                animation.restLocalTransform = PublicTransform(tree.LocalIso());
            }
            activeFuncTree_ = animation;
        }
        const std::optional<VehicleTargetBinding> previousVehicleTarget =
                activeVehicleTarget_;
        const std::optional<std::uint32_t> previousVehicleArm =
                activeVehicleArm_;
        if (model.Provenance().sceneObjectId == "Vehicle") {
            const char *treeId = tree.PlugId().GetString();
            const std::optional<VehicleTargetBinding> binding =
                    VehicleTargetForTree(
                            treeId, tree.LocalIso(), parentIso, worldIso);
            if (binding.has_value()) {
                activeVehicleTarget_ = binding;
            }
            const std::optional<std::uint32_t> arm =
                    VehicleArmIndexForTree(treeId);
            if (arm.has_value()) {
                activeVehicleArm_ = arm;
            }
        }
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            const char *treeId = tree.PlugId().GetString();
            if (treeId != nullptr && treeId[0] != '\0') {
                std::fprintf(stderr,
                             "render tree id=%s visual=%d local="
                             "%.6f,%.6f,%.6f %.6f,%.6f,%.6f "
                             "%.6f,%.6f,%.6f %.6f,%.6f,%.6f\n",
                             treeId, tree.Visual() != nullptr,
                             worldIso.rotation.basisX.x,
                             worldIso.rotation.basisX.y,
                             worldIso.rotation.basisX.z,
                             worldIso.rotation.basisY.x,
                             worldIso.rotation.basisY.y,
                             worldIso.rotation.basisY.z,
                             worldIso.rotation.basisZ.x,
                             worldIso.rotation.basisZ.y,
                             worldIso.rotation.basisZ.z,
                             worldIso.translation.x,
                             worldIso.translation.y, worldIso.translation.z);
            }
        }
        // The numbered vehicle roots are the mutually-exclusive visual
        // config selectors. CSceneVehicle selects one from the struct's
        // quality table; their archived visibility is not an additional
        // visibility test on that selected config's children.
        const bool visible = inheritedVisibility &&
                (vehicleVisualSelector || tree.IsVisible());
        // The decoration's top "High" and "Low" trees: the archive shows
        // High; the background quality may show Low instead (renderer).
        const std::uint8_t parentBackgroundBranch = backgroundBranch_;
        const bool parentBackgroundBranchVisible = backgroundBranchVisible_;
        struct RestoreBackgroundBranch {
            std::uint8_t &branch;
            bool &branchVisible;
            std::uint8_t savedBranch;
            bool savedVisible;
            ~RestoreBackgroundBranch() {
                branch = savedBranch;
                branchVisible = savedVisible;
            }
        } restoreBackgroundBranch{backgroundBranch_, backgroundBranchVisible_,
                                  parentBackgroundBranch, parentBackgroundBranchVisible};
        if (const char *branchId = tree.PlugId().GetString();
            parentBackgroundBranch == 0u && branchId != nullptr &&
            model.Provenance().sceneObjectId == "Warp" &&
            (std::strcmp(branchId, "High") == 0 || std::strcmp(branchId, "Low") == 0)) {
            backgroundBranch_ = branchId[0] == 'H' ? 1u : 2u;
            backgroundBranchVisible_ = inheritedVisibility;
        } else if (parentBackgroundBranch != 0u) {
            // The archive hides the Low tree node by node; showing it shows
            // the whole branch, its grass ring around the field included.
            backgroundBranchVisible_ = parentBackgroundBranchVisible &&
                    (parentBackgroundBranch == 2u || tree.IsVisible());
        }
        const CPlugMaterial *material =
                tree.Material() != nullptr
                ? tree.Material()
                : inheritedMaterial;
        const EffectiveVpackerShader vpackerShader =
                VpackerShader(tree, material);
        const bool vpackerShaderAccepted = vpackerShader.available &&
                (vpackerShader.visibleId & 0x0100u) == 0u;
        CPlugVisual *vpackerVisual = tree.Visual();
        const bool registeredVpackerVisual =
            collectVpackerObjects && visible && vpackerVisual != nullptr &&
            vpackerShaderAccepted &&
            vpackerVisual->BoundingBox().IsValidForPlugTreeRefresh();
        const char *vpackerTraceBlock =
                std::getenv("FOREVERVIEWER_TRACE_VPACKER_TREE");
        if (vpackerTraceBlock != nullptr &&
            (vpackerTraceBlock[0] == '\0' ||
             model.Provenance().blockName == vpackerTraceBlock) &&
            vpackerVisual != nullptr) {
            const GmBoxAligned &traceBox = vpackerVisual->BoundingBox();
            std::fprintf(stderr,
                         "vpacker tree id=%s lod=%u collect=%u visible=%u "
                         "casts=%u shader=%u shaderId=%04x "
                         "box=%g,%g,%g:%g,%g,%g "
                         "registered=%u world=%g,%g,%g material=%s "
                         "bitmaps=%zu\n",
                         tree.PlugId().GetString(), lodLevel,
                         collectVpackerObjects ? 1u : 0u, visible ? 1u : 0u,
                         tree.IsShadowCaster() ? 1u : 0u,
                         vpackerShader.available ? 1u : 0u,
                         vpackerShader.visibleId & 0xffffu,
                         traceBox.center.x, traceBox.center.y,
                         traceBox.center.z, traceBox.halfExtents.x,
                         traceBox.halfExtents.y, traceBox.halfExtents.z,
                         registeredVpackerVisual ? 1u : 0u,
                         worldIso.translation.x,
                         worldIso.translation.y,
                         worldIso.translation.z,
                         material != nullptr
                                 ? material->ReplayRenderDefinition()
                                           .MaterialPlainPath().c_str()
                                 : "",
                         material != nullptr
                                 ? material->ReplayRenderDefinition()
                                           .Bitmaps().size()
                                 : 0u);
        }
        std::optional<std::size_t> registeredVpackerObjectIndex;
        if (registeredVpackerVisual) {
            GmBoxAligned vpackerBox;
            vpackerBox.SetMult(vpackerVisual->BoundingBox(), worldIso);
            const GmVec3 planeNormal = worldIso.rotation.Row(GmAxis::Y);
            registeredVpackerObjectIndex = scene_->vpackerObjects.size();
            scene_->vpackerObjects.push_back({
                    {vpackerBox.center.x - vpackerBox.halfExtents.x,
                     vpackerBox.center.y - vpackerBox.halfExtents.y,
                     vpackerBox.center.z - vpackerBox.halfExtents.z},
                    {vpackerBox.center.x + vpackerBox.halfExtents.x,
                     vpackerBox.center.y + vpackerBox.halfExtents.y,
                     vpackerBox.center.z + vpackerBox.halfExtents.z},
                    vpackerShader.visibleId});
            auto &vpackerObject = scene_->vpackerObjects.back();
            vpackerObject.treeTraversalIndex = treeTraversalIndex;
            vpackerObject.boundsCenter = {
                    vpackerBox.center.x, vpackerBox.center.y,
                    vpackerBox.center.z};
            vpackerObject.boundsHalfExtents = {
                    vpackerBox.halfExtents.x, vpackerBox.halfExtents.y,
                    vpackerBox.halfExtents.z};
            vpackerObject.hasAlignedBounds = true;
            vpackerObject.packingShaderIndex =
                    VpackerShaderIndex(vpackerShader, material);
            vpackerObject.packingShaderFlags = vpackerShader.archiveFlags;
            vpackerObject.packingVertexCount =
                    vpackerVisual->GetTotalVertexCount();
            if (const auto *triangles =
                        dynamic_cast<const CPlugVisualIndexedTriangles *>(vpackerVisual)) {
                vpackerObject.packingTriangleIndexCount =
                        triangles->GetTriangleIndexsCount(nullptr);
            }
            vpackerObject.packingMode =
                    (vpackerShader.archiveFlags >> 22u) & 3u;
            vpackerObject.packingPlaneY = {
                    planeNormal.x, planeNormal.y, planeNormal.z,
                    -(planeNormal.x * worldIso.translation.x +
                      planeNormal.y * worldIso.translation.y +
                      planeNormal.z * worldIso.translation.z)};
            const MaterialRenderDefinition *materialDefinition =
                    material != nullptr
                    ? &material->ReplayRenderDefinition() : nullptr;
            const bool hasSpecialPackBitmap =
                    HasSpecialPackBitmap(materialDefinition) ||
                    HasSpecialPackBitmap(vpackerShader.definition);
            vpackerObject.packable =
                    dynamic_cast<CPlugVisual3D *>(vpackerVisual) != nullptr &&
                    !tree.State().renderBeforeFidParametrization &&
                    !hasSpecialPackBitmap;
            // AddTree stores its parent CPlugTreeVisualMip at object +0x60.
            // When objects merge into a packed visual that field becomes the
            // number of members without a MIP parent; AllTreesHq skips a
            // packed visual whose count stays zero. Only the last physical
            // MIP level is registered, while its quality-0 aggregate record
            // below supplies the receiver bounds.
            vpackerObject.incrementsPackedShadowCount =
                    activeMipBindings_.empty();
        }
        if (tree.LightDefinition() != nullptr &&
            std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr &&
            model.Provenance().blockName.find("Start") != std::string::npos) {
            std::fprintf(stderr,
                         "start light block=%s inheritedVisible=%d "
                         "treeVisible=%d valid=%d local=%.3f,%.3f,%.3f "
                         "world=%.3f,%.3f,%.3f path=%s flare=%s "
                         "flags=%08x intensity=%g flareIntensity=%g "
                         "size=%g max=%g\n",
                         model.Provenance().blockName.c_str(),
                         inheritedVisibility, tree.IsVisible(),
                         tree.LightDefinition()->IsValid(),
                         tree.LocalIso().translation.x,
                         tree.LocalIso().translation.y,
                         tree.LocalIso().translation.z,
                         worldIso.translation.x, worldIso.translation.y,
                         worldIso.translation.z,
                         tree.LightDefinition()->plainPath.c_str(),
                         tree.LightDefinition()->flareBitmapPath.c_str(),
                         tree.LightDefinition()->flags,
                         tree.LightDefinition()->intensity,
                         tree.LightDefinition()->flareIntensity,
                         tree.LightDefinition()->flareSize,
                         tree.LightDefinition()->flareMaximumDistance);
        }
        if (const CPlugLightDefinition *light = tree.LightDefinition();
            light != nullptr && light->IsValid()) {
            // ComposeCollisionIso stores native GmMat3 lines in the public
            // basis vectors. The Z basis therefore matches the game's
            // GmMat3::GetLine(..., 2) result used by both light selectors.
            const GmVec3 direction = worldIso.rotation.basisZ;
            const float directionLength = std::sqrt(
                    direction.x * direction.x +
                    direction.y * direction.y +
                    direction.z * direction.z);
            if (directionLength > 0.0f) {
                constexpr float Pi = 3.14159265358979323846f;
                sandbox::PhysicsSandboxRenderLight output;
                output.type = light->type == CPlugLightType::Spot
                        ? sandbox::PhysicsSandboxRenderLightType::Spot
                        : (light->type == CPlugLightType::Frustum
                                   ? sandbox::PhysicsSandboxRenderLightType::
                                             Frustum
                                   : sandbox::PhysicsSandboxRenderLightType::
                                             Ball);
                output.position = {
                        worldIso.translation.x,
                        worldIso.translation.y,
                        worldIso.translation.z};
                output.worldTransform = PublicTransform(worldIso);
                output.direction = {
                        direction.x / directionLength,
                        direction.y / directionLength,
                        direction.z / directionLength};
                output.baseColor = {
                        light->baseColor.x, light->baseColor.y,
                        light->baseColor.z};
                output.color = {
                        light->color.x, light->color.y, light->color.z};
                output.specularColor = {
                        light->specularColor.x, light->specularColor.y,
                        light->specularColor.z};
                output.shadowColor = {
                        light->shadowColor.x, light->shadowColor.y,
                        light->shadowColor.z};
                output.flags = light->flags;
                output.radius = light->radius;
                output.specularRadius = light->specularRadius;
                output.shadowRadius = light->shadowRadius;
                output.imageRadius = light->imageRadius;
                output.interactionBoundsRadius =
                        light->interactionBoundsRadius;
                output.innerCosine = std::cos(
                        light->innerAngleDegrees * Pi / 360.0f);
                output.outerCosine = std::cos(
                        light->outerAngleDegrees * Pi / 360.0f);
                output.shadowInnerCosine = std::cos(
                        light->shadowInnerAngleDegrees * Pi / 360.0f);
                output.shadowOuterCosine = std::cos(
                        light->shadowOuterAngleDegrees * Pi / 360.0f);
                output.falloff = light->falloff;
                output.intensity = light->intensity;
                output.diffuseMultiplier = light->diffuseMultiplier;
                output.attenuationFlags = light->attenuationFlags;
                output.attenuationLinear = light->attenuationLinear;
                output.attenuationQuadratic = light->attenuationQuadratic;
                output.ambientColor = {
                        light->ambientColor.x, light->ambientColor.y,
                        light->ambientColor.z};
                output.shadowIntensity = light->shadowIntensity;
                output.flareIntensity = light->flareIntensity;
                output.flareSize = light->flareSize;
                output.flareZBias = light->flareZBias;
                output.flareMaximumDistance =
                        light->flareMaximumDistance;
                output.flareFacingCosine = light->flareFacingCosine;
                output.flareAngleDegrees = light->flareAngleDegrees;
                output.frustumOrthographic = light->frustumOrthographic;
                output.frustumCenter = {
                        light->frustumCenter.x, light->frustumCenter.y,
                        light->frustumCenter.z};
                output.frustumHalfExtents = {
                        light->frustumHalfExtents.x,
                        light->frustumHalfExtents.y,
                        light->frustumHalfExtents.z};
                output.frustumFlags = light->frustumFlags;
                output.flareBitmapPath = light->flareBitmapPath;
                output.projectorBitmapPath = light->projectorBitmapPath;
                output.sourcePath = light->plainPath;
                output.provenance = PublicProvenance(model.Provenance());
                output.lodLevel = lodLevel;
                output.mipBindings = activeMipBindings_;
                // ParseTreeLightInternal keeps a light active when its parent
                // path is active, or when its model tree is absent/hidden.
                // This is why light-only trees such as Stadium start spots
                // remain registered despite their archived visual flag.
                CPlugTree *modelTree =
                        tree.ModelSolidReference() != nullptr
                        ? tree.GetModelTree()
                        : nullptr;
                const bool lightActive = inheritedVisibility ||
                        modelTree == nullptr || !modelTree->IsVisible();
                output.visible = lightActive;
                // LensFlareAdd accepts corpuses without an owning CHmsItem,
                // but requires item physics bit 28 when one is present.
                const auto &renderProperties = model.RenderItemProperties();
                output.lensFlareEnabled =
                        !renderProperties.has_value() ||
                        renderProperties->lightLensFlareEnabled;
                output.nightOnly = (light->plugFlags & 1u) != 0u;
                output.reflectsOnGround = (light->plugFlags & 2u) != 0u;
                // Without a PlaneReflect tree: the plane through the light
                // lowered by its tree's local height (007b48c0).
                output.reflectionPlaneY = activePlaneReflectY_.has_value()
                        ? *activePlaneReflectY_
                        : worldIso.translation.y - tree.LocalIso().translation.y;
                if (activeVehicleTarget_.has_value()) {
                    output.vehicleVisualTarget =
                            activeVehicleTarget_->kind;
                    output.vehicleWheelIndex =
                            activeVehicleTarget_->wheelIndex;
                    output.vehicleTargetRestTransform = PublicTransform(
                            activeVehicleTarget_->restTransform);
                    output.vehicleTargetParentRestTransform = PublicTransform(
                            activeVehicleTarget_->parentRestTransform);
                    output.vehicleTargetLocalRestTransform = PublicTransform(
                            activeVehicleTarget_->localRestTransform);
                    output.vehicleTargetFollowsSurfaceRotation =
                            activeVehicleTarget_->followsSurfaceRotation;
                    output.vehicleTargetAbsolute =
                            activeVehicleTarget_->absoluteTransform;
                }
                const std::optional<VehicleLightBinding> vehicleLight =
                        VehicleVisualLightForTree(tree.PlugId().GetString());
                if (vehicleLight.has_value()) {
                    output.vehicleBrakeInput =
                            vehicleLight->includesBrakeInput;
                    output.vehicleVisualLightIndex =
                            static_cast<std::int32_t>(vehicleLight->index);
                }
                scene_->lights.push_back(std::move(output));
            }
        }
        if (CPlugVisual *visual = tree.Visual()) {
            if (material != nullptr &&
                material->ReplayRenderDefinition().MaterialPlainPath().empty() &&
                material->ReplayRenderDefinition().MaterialSelectedPath().empty() &&
                std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                const char *filter = std::getenv(
                        "FOREVERVIEWER_MISSING_MATERIAL_BLOCK");
                if (filter == nullptr ||
                    model.Provenance().blockName.find(filter) !=
                            std::string::npos) {
                    const CPlugShader *activeShader = tree.Shader();
                    std::fprintf(
                            stderr,
                            "empty material definition block=%s tree=%s "
                            "shader=%d passes=%lu flags=0x%08x surface=%u\n",
                            model.Provenance().blockName.c_str(),
                            tree.PlugId().GetString(),
                            activeShader != nullptr ? 1 : 0,
                            activeShader != nullptr
                                    ? activeShader->GetPassToRenderCount()
                                    : 0ul,
                            activeShader != nullptr
                                    ? activeShader->ArchiveFlags() : 0u,
                            static_cast<unsigned>(
                                    material->SurfaceMaterialId()));
                }
            }
            const std::optional<std::uint32_t> meshIndex =
                    MeshIndex(*visual, model.Provenance());
            if (meshIndex.has_value()) {
                if (registeredVpackerObjectIndex.has_value() &&
                    material != nullptr) {
                    const auto &mesh = scene_->meshes[*meshIndex];
                    const auto hasUv = [&](u32 index) {
                        if (index == 0u) return mesh.hasUv0;
                        if (index == 1u) return mesh.hasUv1;
                        if (index == 2u) return mesh.hasUv2;
                        return false;
                    };
                    bool hasPreLightCoordinate = false;
                    const MaterialRenderDefinition &vpackerDefinition =
                            vpackerShader.definition != nullptr
                            ? *vpackerShader.definition
                            : material->ReplayRenderDefinition();
                    for (const auto &bitmap : vpackerDefinition.Bitmaps()) {
                        if (bitmap.samplerName == "PreLightGen") {
                            hasPreLightCoordinate = hasUv(
                                    bitmap.textureCoordinateIndex.value_or(0u));
                            break;
                        }
                    }
                    // ConvertPreLightVertexToTexel replaces only trees whose
                    // requested prelight coordinate exists in the visual's
                    // vertex declaration. AllTreesHq runs after conversion,
                    // so rejected trees must not expand its shadow volume.
                    scene_->vpackerObjects[
                            *registeredVpackerObjectIndex]
                            .contributesToShadowBounds =
                            hasPreLightCoordinate;
                }
                sandbox::PhysicsSandboxRenderInstance instance;
                instance.shaderVisibleId = vpackerShader.visibleId;
                instance.id = scene_->instances.size() + 1u;
                instance.meshIndex = *meshIndex;
                // RenderVisual_PrepareVisualShader (009a0040) takes the
                // shader at tree+0x94, not the separately retained material.
                instance.materialIndex = MaterialIndex(material,
                        vpackerShader.shader != nullptr &&
                                !vpackerShader.usesMaterialParameters
                                ? vpackerShader.shader->ReplayRenderDefinition()
                                : nullptr);
                instance.worldTransform = PublicTransform(worldIso);
                instance.funcTreeAnimation = activeFuncTree_;
                if (tree.Shader() != nullptr) {
                    instance.sourceShaderFlags = tree.Shader()->ArchiveFlags();
                }
                if (corpusPose != nullptr && CanRetainCorpusTreePose(tree)) {
                    instance.corpusVisualPose.emplace();
                    auto &pose = *instance.corpusVisualPose;
                    pose.parentTransform = corpusPose->rootParent;
                    pose.localTransforms = corpusPose->parentLocals;
                    if (tree.HasLocalTransform()) {
                        pose.localTransforms.push_back(PublicTransform(tree.LocalIso()));
                    }
                }
                if (highMipPose != nullptr && CanRetainHighMipTreePose(tree)) {
                    instance.highMipVisualPose.emplace();
                    auto &pose = *instance.highMipVisualPose;
                    pose.parentTransform = highMipPose->rootParent;
                    pose.localTransforms = highMipPose->parentLocals;
                    if (tree.HasLocalTransform()) {
                        pose.localTransforms.push_back(PublicTransform(tree.LocalIso()));
                    }
                }
                if (model.Provenance().sceneObjectId == "CFuncClouds") {
                    instance.cloudLocalTransform = PublicTransform(tree.LocalIso());
                }
                instance.vpackerRegisteredObject = registeredVpackerVisual;
                const bool vpackerObject = visible && vpackerShaderAccepted;
                if (vpackerObject &&
                    visual->BoundingBox().IsValidForPlugTreeRefresh()) {
                    GmBoxAligned vpackerBox;
                    // CHmsZoneVPacker::AddTree creates an HQ object only for
                    // a visible tree that has both a local-box provider and
                    // its own shader, and rejects shader visible-id bit 8.
                    vpackerBox.SetMult(visual->BoundingBox(), worldIso);
                    instance.vpackerTreeBoundsMin = {
                            vpackerBox.center.x - vpackerBox.halfExtents.x,
                            vpackerBox.center.y - vpackerBox.halfExtents.y,
                            vpackerBox.center.z - vpackerBox.halfExtents.z};
                    instance.vpackerTreeBoundsMax = {
                            vpackerBox.center.x + vpackerBox.halfExtents.x,
                            vpackerBox.center.y + vpackerBox.halfExtents.y,
                            vpackerBox.center.z + vpackerBox.halfExtents.z};
                    instance.vpackerShaderVisibleId =
                            vpackerShader.visibleId;
                    instance.hasVpackerTreeBounds = true;
                }
                instance.provenance =
                        PublicProvenance(model.Provenance());
                instance.purpose = PublicPurpose(model.RenderPurpose());
                instance.lodLevel = lodLevel;
                instance.lodFarDistance = lodFarDistance;
                instance.mipBindings = activeMipBindings_;
                instance.visible = visible;
                instance.backgroundBranch = backgroundBranch_;
                instance.backgroundBranchVisible = backgroundBranch_ != 0u ? backgroundBranchVisible_ : visible;
                // The tree's own caster bit. A visual the vpacker actually
                // merges is drawn from its packed tree, whose state keeps
                // the default caster flag (Bay's BayWindowsTrans leaves clear
                // bit 0x4000, yet their packed visual is drawn into every
                // directional cascade): the renderer sets that once the
                // packed groups are known. A registered visual left alone
                // (a block placed once) keeps its own bit.
                instance.castsShadows = tree.IsShadowCaster();
                if (activeVehicleTarget_.has_value()) {
                    instance.vehicleVisualTarget =
                            activeVehicleTarget_->kind;
                    instance.vehicleWheelIndex =
                            activeVehicleTarget_->wheelIndex;
                    instance.vehicleTargetRestTransform = PublicTransform(
                            activeVehicleTarget_->restTransform);
                    instance.vehicleTargetParentRestTransform = PublicTransform(
                            activeVehicleTarget_->parentRestTransform);
                    instance.vehicleTargetLocalRestTransform = PublicTransform(
                            activeVehicleTarget_->localRestTransform);
                    instance.vehicleTargetFollowsSurfaceRotation =
                            activeVehicleTarget_->followsSurfaceRotation;
                    instance.vehicleTargetAbsolute =
                            activeVehicleTarget_->absoluteTransform;
                }
                if (activeVehicleArm_.has_value()) {
                    instance.vehicleVisualTarget =
                            sandbox::PhysicsSandboxVehicleVisualTarget::Arm;
                    instance.vehicleArmIndex = *activeVehicleArm_;
                }
                scene_->instances.push_back(std::move(instance));
                if (registeredVpackerObjectIndex.has_value()) {
                    scene_->vpackerObjects[*registeredVpackerObjectIndex]
                            .sourceInstanceIndex =
                            static_cast<std::uint32_t>(
                                    scene_->instances.size() - 1u);
                }
                IncludeInActiveMipBounds(
                        scene_->meshes[*meshIndex], worldIso);
                if (!scene_->meshes[*meshIndex].hasUv0) {
                    AddDiagnostic(
                            sandbox::PhysicsSandboxRenderDiagnosticCode::
                                    MissingUv,
                            "visual has no authored UV0 stream",
                            model.Provenance());
                }
                if (!scene_->meshes[*meshIndex].hasTangents) {
                    AddDiagnostic(
                            sandbox::PhysicsSandboxRenderDiagnosticCode::
                                    MissingTangent,
                            "visual has no authored tangent stream",
                            model.Provenance());
                }
                if (material == nullptr) {
                    AddDiagnostic(
                            sandbox::PhysicsSandboxRenderDiagnosticCode::
                                    MissingMaterial,
                            "visual has no final material assignment",
                            model.Provenance());
                    const char *filter = std::getenv(
                            "FOREVERVIEWER_MISSING_MATERIAL_BLOCK");
                    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr &&
                        (filter == nullptr ||
                         model.Provenance().blockName.find(filter) !=
                                 std::string::npos)) {
                        const CPlugShader *activeShader = tree.Shader();
                        std::fprintf(
                                stderr,
                                "missing material block=%s tree=%s "
                                "shader=%d passes=%lu flags=0x%08x "
                                "parentMaterial=%d\n",
                                model.Provenance().blockName.c_str(),
                                tree.PlugId().GetString(),
                                activeShader != nullptr ? 1 : 0,
                                activeShader != nullptr
                                        ? activeShader->GetPassToRenderCount()
                                        : 0ul,
                                activeShader != nullptr
                                        ? activeShader->ArchiveFlags() : 0u,
                                inheritedMaterial != nullptr ? 1 : 0);
                    }
                }
            }
        }

        auto *mip = dynamic_cast<CPlugTreeVisualMip *>(&tree);
        std::uint32_t mipSelectorIndex = UINT32_MAX;
        if (mip != nullptr && mip->LevelCount() != 0u) {
            sandbox::PhysicsSandboxRenderMipSelector selector;
            selector.levelFarDistances.reserve(mip->LevelCount());
            for (u32 level = 0u; level < mip->LevelCount(); ++level) {
                selector.levelFarDistances.push_back(mip->LevelFarZ(level));
            }
            selector.levelBoundsMin.resize(mip->LevelCount());
            selector.levelBoundsMax.resize(mip->LevelCount());
            selector.levelHasBounds.resize(mip->LevelCount(), false);
            if (mip->Box().IsValidForPlugTreeRefresh()) {
                GmBoxAligned worldBox;
                worldBox.SetMult(mip->Box(), worldIso);
                selector.boundsCenter = {
                        worldBox.center.x, worldBox.center.y,
                        worldBox.center.z};
                selector.boundsHalfExtents = {
                        worldBox.halfExtents.x, worldBox.halfExtents.y,
                        worldBox.halfExtents.z};
                selector.hasAlignedBounds = true;
            }
            mipSelectorIndex = static_cast<std::uint32_t>(
                    scene_->mipSelectors.size());
            scene_->mipSelectors.push_back(std::move(selector));
        }
        const std::size_t firstBaseVpackerObject = scene_->vpackerObjects.size();
        std::optional<HighMipTreePose> corpusChildPose;
        if (corpusPose != nullptr && CanRetainCorpusTreePose(tree)) {
            corpusChildPose = *corpusPose;
            if (tree.HasLocalTransform()) {
                corpusChildPose->parentLocals.push_back(PublicTransform(tree.LocalIso()));
            }
        }
        std::optional<HighMipTreePose> highMipChildPose;
        if (highMipPose != nullptr && CanRetainHighMipTreePose(tree)) {
            highMipChildPose = *highMipPose;
            highMipChildPose->root = false;
            if (tree.HasLocalTransform()) {
                highMipChildPose->parentLocals.push_back(
                        PublicTransform(tree.LocalIso()));
            }
        }
        const u32 baseChildCount = mip != nullptr
                ? static_cast<u32>(mip->CPlugTree::GetChildCount())
                : static_cast<u32>(tree.GetChildCount());
        for (u32 childIndex = 0u;
             childIndex < baseChildCount;
             ++childIndex) {
            CPlugTree *child = tree.GetChild(childIndex);
            if (child == nullptr) {
                continue;
            }
            std::uint32_t childLod = lodLevel;
            float childFar = lodFarDistance;
            AppendTree(model, *child, worldIso, material, visible,
                       childLod, childFar, collectVpackerObjects,
                       suppressVpackerMipRecords,
                       highMipChildPose ? &*highMipChildPose : nullptr,
                       corpusChildPose ? &*corpusChildPose : nullptr);
            if (!activeMipBindings_.empty() &&
                activeMipBindings_.back().selectorIndex == mipSelectorIndex) {
                activeMipBindings_.pop_back();
            }
        }
        const std::size_t firstMipVpackerObject = scene_->vpackerObjects.size();
        if (mip != nullptr) {
            const u32 mipLevelCount = static_cast<u32>(mip->LevelCount());
            const bool nativeRegistersMip = collectVpackerObjects &&
                    !suppressVpackerMipRecords && mipLevelCount >= 2u;
            for (u32 level = 0u; level < mipLevelCount; ++level) {
                CPlugTree *child = mip->LevelTree(level);
                if (child == nullptr) {
                    continue;
                }
                activeMipBindings_.push_back({mipSelectorIndex, level});
                const std::size_t firstLevelInstance = scene_->instances.size();
                const bool retainHighMipPose = nativeRegistersMip &&
                        level + 1u < mipLevelCount &&
                        CanRetainHighMipTreePose(*child) &&
                        child->Box().IsValidForPlugTreeRefresh();
                const HighMipTreePose rootPose{PublicTransform(worldIso), {}, true};
                AppendTree(model, *child, worldIso, material, visible,
                           level, mip->LevelFarZ(level),
                           nativeRegistersMip && level + 1u == mipLevelCount,
                           true, retainHighMipPose ? &rootPose : nullptr,
                           corpusChildPose ? &*corpusChildPose : nullptr);
                if (retainHighMipPose) {
                    // Native loaded/static clones retain constructor flag
                    // 0x2000. The first RenderTree frustum test precedes both
                    // the local transform push and any precise corpus tests.
                    const auto &box = child->Box();
                    if (child->GetChildCount() == 0u &&
                        scene_->instances.size() == firstLevelInstance + 1u) {
                        scene_->instances[firstLevelInstance].highMipLeaf =
                                sandbox::PhysicsSandboxRenderInstance::HighMipLeaf{
                                        {box.center.x, box.center.y, box.center.z},
                                        {box.halfExtents.x, box.halfExtents.y,
                                         box.halfExtents.z},
                                        PublicTransform(worldIso)};
                    } else if (child->GetChildCount() != 0u &&
                               scene_->instances.size() > firstLevelInstance) {
                        // Rejection precedes recursion, so it excludes the
                        // branch's entire flattened instance range.
                        scene_->highMipBranches.push_back({
                                static_cast<std::uint32_t>(firstLevelInstance),
                                static_cast<std::uint32_t>(
                                        scene_->instances.size() - firstLevelInstance),
                                {box.center.x, box.center.y, box.center.z},
                                {box.halfExtents.x, box.halfExtents.y, box.halfExtents.z},
                                PublicTransform(worldIso)});
                    }
                }
                activeMipBindings_.pop_back();
            }
        }
        if (mipSelectorIndex != UINT32_MAX && collectVpackerObjects &&
            !suppressVpackerMipRecords && mip->LevelCount() >= 2u) {
            const bool hasPhysicalMipObjects =
                    scene_->vpackerObjects.size() > firstMipVpackerObject;
            if (hasPhysicalMipObjects) {
                // AddCorpus locates every low-detail member using the
                // aggregate MIP box, but retains each member's own bounds.
                // AddTree builds that box by repeatedly recentering a
                // GmBoxAligned after each member in traversal order.
                GmBoxAligned aggregate;
                aggregate.SetInvalidForPlugTree();
                for (std::size_t i = firstMipVpackerObject;
                     i < scene_->vpackerObjects.size(); ++i) {
                    const auto &object = scene_->vpackerObjects[i];
                    if (object.hasAlignedBounds) {
                        aggregate.Union(GmBoxAligned::FromCenterHalfExtents(
                                {object.boundsCenter.x,
                                 object.boundsCenter.y,
                                 object.boundsCenter.z},
                                {object.boundsHalfExtents.x,
                                 object.boundsHalfExtents.y,
                                 object.boundsHalfExtents.z}));
                    } else {
                        GmBoxAligned bounds;
                        bounds.SetMinMax(
                                {object.boundsMin.x, object.boundsMin.y,
                                 object.boundsMin.z},
                                {object.boundsMax.x, object.boundsMax.y,
                                 object.boundsMax.z});
                        aggregate.Union(bounds);
                    }
                }
                const GmVec3 minimum{
                        aggregate.center.x - aggregate.halfExtents.x,
                        aggregate.center.y - aggregate.halfExtents.y,
                        aggregate.center.z - aggregate.halfExtents.z};
                const GmVec3 maximum{
                        aggregate.center.x + aggregate.halfExtents.x,
                        aggregate.center.y + aggregate.halfExtents.y,
                        aggregate.center.z + aggregate.halfExtents.z};
                for (std::size_t i = firstMipVpackerObject;
                     i < scene_->vpackerObjects.size(); ++i) {
                    auto &object = scene_->vpackerObjects[i];
                    object.mipSelectorIndex = mipSelectorIndex;
                    object.hasPackingBounds = true;
                    object.packingBoundsMin = {
                            minimum.x, minimum.y, minimum.z};
                    object.packingBoundsMax = {
                            maximum.x, maximum.y, maximum.z};
                    object.packingBoundsCenter = {
                            aggregate.center.x, aggregate.center.y,
                            aggregate.center.z};
                    object.packingBoundsHalfExtents = {
                            aggregate.halfExtents.x,
                            aggregate.halfExtents.y,
                            aggregate.halfExtents.z};
                    object.hasAlignedPackingBounds = true;
                }
            }
            if (std::getenv("FOREVERVIEWER_TRACE_VPACKER_MIP") != nullptr) {
                std::fprintf(stderr,
                             "vpacker mip block=%s descriptor=%s object=%s "
                             "tree=%s visible=%u "
                             "treeVisible=%u inheritedVisible=%u levels=%lu\n",
                             model.Provenance().blockName.c_str(),
                             model.Provenance().descriptorPath.c_str(),
                             model.Provenance().sceneObjectId.c_str(),
                             tree.PlugId().GetString(), visible ? 1u : 0u,
                             tree.IsVisible() ? 1u : 0u,
                             inheritedVisibility ? 1u : 0u,
                             mip->LevelCount());
            }
            const auto &selector = scene_->mipSelectors[mipSelectorIndex];
            forevervalidator::Vector3 mipBoundsMin{};
            forevervalidator::Vector3 mipBoundsMax{};
            bool hasMipBounds = false;
            if (mip->Box().IsValidForPlugTreeRefresh()) {
                GmBoxAligned worldBox;
                worldBox.SetMult(mip->Box(), worldIso);
                mipBoundsMin = {
                        worldBox.center.x - worldBox.halfExtents.x,
                        worldBox.center.y - worldBox.halfExtents.y,
                        worldBox.center.z - worldBox.halfExtents.z};
                mipBoundsMax = {
                        worldBox.center.x + worldBox.halfExtents.x,
                        worldBox.center.y + worldBox.halfExtents.y,
                        worldBox.center.z + worldBox.halfExtents.z};
                hasMipBounds = true;
            } else if (!selector.levelHasBounds.empty() &&
                       selector.levelHasBounds[0]) {
                mipBoundsMin = selector.levelBoundsMin[0];
                mipBoundsMax = selector.levelBoundsMax[0];
                hasMipBounds = true;
            }
            if (hasMipBounds) {
                // CullOrAllTreeHqCell_IsCulled scans the quality-0 MIP tree
                // with CPlugTree::CIteratorShader and applies the VPacker
                // visible filter to each actual CPlugShader. Material and
                // inherited-material visible ids do not participate here.
                const auto treeMatchesPackLightMapFilter =
                        [&](const auto &self,
                            const CPlugTree *candidate,
                            const CPlugMaterial *candidateInheritedMaterial)
                                -> bool {
                    if (candidate == nullptr) return false;
                    const CPlugMaterial *candidateMaterial =
                            candidate->Material() != nullptr
                            ? candidate->Material()
                            : candidateInheritedMaterial;
                    const EffectiveVpackerShader candidateShader =
                            VpackerShader(*candidate, candidateMaterial);
                    if (candidateShader.available &&
                        (candidateShader.visibleId & 0x1318u) == 0x1000u) {
                        return true;
                    }
                    for (u32 child = 0u;
                         child < candidate->GetChildCount(); ++child) {
                        if (self(self, candidate->GetChild(child),
                                 candidateMaterial)) {
                            return true;
                        }
                    }
                    return false;
                };
                const bool matchesPackLightMapFilter =
                        treeMatchesPackLightMapFilter(
                                treeMatchesPackLightMapFilter,
                                mip->LevelTree(0), material);
                const bool hasPhysicalMipMembers = std::any_of(
                        scene_->vpackerObjects.begin() + firstMipVpackerObject,
                        scene_->vpackerObjects.end(), [&](const auto &object) {
                            return !object.mipRecord &&
                                    object.mipSelectorIndex == mipSelectorIndex;
                        });
                scene_->vpackerObjects.push_back({
                        mipBoundsMin, mipBoundsMax,
                        matchesPackLightMapFilter ? 0x1000u : 1u, true,
                        mipSelectorIndex});
                // AllTreesHq unions the quality-0 MIP tree's aggregate box in
                // addition to any physical low-detail objects AddTree stored.
                scene_->vpackerObjects.back().contributesToShadowBounds = true;
                scene_->vpackerObjects.back().incrementsPackedShadowCount = false;
                auto &mipObject = scene_->vpackerObjects.back();
                mipObject.hasNativeMipRecord = selector.hasAlignedBounds;
                mipObject.directMipRecord = !hasPhysicalMipMembers;
                mipObject.mipRecordBoundsCenter = selector.boundsCenter;
                mipObject.mipRecordBoundsHalfExtents = selector.boundsHalfExtents;
                mipObject.treeTraversalIndex = treeTraversalIndex;
                mipObject.boundsCenter = {
                        (mipBoundsMin.x + mipBoundsMax.x) * 0.5f,
                        (mipBoundsMin.y + mipBoundsMax.y) * 0.5f,
                        (mipBoundsMin.z + mipBoundsMax.z) * 0.5f};
                mipObject.boundsHalfExtents = {
                        (mipBoundsMax.x - mipBoundsMin.x) * 0.5f,
                        (mipBoundsMax.y - mipBoundsMin.y) * 0.5f,
                        (mipBoundsMax.z - mipBoundsMin.z) * 0.5f};
                mipObject.hasAlignedBounds = true;
            }
        }
        // Native AddTree (00558880) registers the lowest MIP subtree before
        // ordinary children. Keep render instance IDs stable and reorder only
        // their packer registrations, after assigning the MIP bounds/flags.
        std::rotate(scene_->vpackerObjects.begin() + firstBaseVpackerObject,
                    scene_->vpackerObjects.begin() + firstMipVpackerObject,
                    scene_->vpackerObjects.end());
        if (highMipPose != nullptr && !highMipPose->root &&
            CanRetainHighMipTreePose(tree) &&
            tree.Box().IsValidForPlugTreeRefresh() &&
            scene_->instances.size() > firstTreeInstance) {
            const auto &box = tree.Box();
            scene_->highMipBranches.push_back({
                    static_cast<std::uint32_t>(firstTreeInstance),
                    static_cast<std::uint32_t>(scene_->instances.size() - firstTreeInstance),
                    {box.center.x, box.center.y, box.center.z},
                    {box.halfExtents.x, box.halfExtents.y, box.halfExtents.z},
                    highMipPose->rootParent, highMipPose->parentLocals});
        }
        activeVehicleTarget_ = previousVehicleTarget;
        activeVehicleArm_ = previousVehicleArm;
    }

    void IncludeInActiveMipBounds(
            const sandbox::PhysicsSandboxRenderMesh &mesh,
            const GmIso4 &worldIso) {
        for (const auto &binding : activeMipBindings_) {
            if (binding.selectorIndex >= scene_->mipSelectors.size()) {
                continue;
            }
            auto &selector = scene_->mipSelectors[binding.selectorIndex];
            for (unsigned corner = 0u; corner < 8u; ++corner) {
                const GmVec3 local{
                        (corner & 1u) != 0u ? mesh.boundsMax.x
                                            : mesh.boundsMin.x,
                        (corner & 2u) != 0u ? mesh.boundsMax.y
                                            : mesh.boundsMin.y,
                        (corner & 4u) != 0u ? mesh.boundsMax.z
                                            : mesh.boundsMin.z};
                const GmVec3 world = TransformPoint(local, worldIso);
                if (!selector.hasBounds) {
                    selector.boundsMin = {world.x, world.y, world.z};
                    selector.boundsMax = selector.boundsMin;
                    selector.hasBounds = true;
                } else {
                    selector.boundsMin.x = std::min(selector.boundsMin.x, world.x);
                    selector.boundsMin.y = std::min(selector.boundsMin.y, world.y);
                    selector.boundsMin.z = std::min(selector.boundsMin.z, world.z);
                    selector.boundsMax.x = std::max(selector.boundsMax.x, world.x);
                    selector.boundsMax.y = std::max(selector.boundsMax.y, world.y);
                    selector.boundsMax.z = std::max(selector.boundsMax.z, world.z);
                }
                if (binding.level < selector.levelHasBounds.size()) {
                    if (!selector.levelHasBounds[binding.level]) {
                        selector.levelBoundsMin[binding.level] = {
                                world.x, world.y, world.z};
                        selector.levelBoundsMax[binding.level] = {
                                world.x, world.y, world.z};
                        selector.levelHasBounds[binding.level] = true;
                    } else {
                        auto &minimum = selector.levelBoundsMin[binding.level];
                        auto &maximum = selector.levelBoundsMax[binding.level];
                        minimum.x = std::min(minimum.x, world.x);
                        minimum.y = std::min(minimum.y, world.y);
                        minimum.z = std::min(minimum.z, world.z);
                        maximum.x = std::max(maximum.x, world.x);
                        maximum.y = std::max(maximum.y, world.y);
                        maximum.z = std::max(maximum.z, world.z);
                    }
                }
            }
        }
    }

    struct VehicleTargetBinding {
        sandbox::PhysicsSandboxVehicleVisualTarget kind =
                sandbox::PhysicsSandboxVehicleVisualTarget::None;
        std::uint32_t wheelIndex = 0u;
        GmIso4 restTransform{};
        GmIso4 parentRestTransform{};
        GmIso4 localRestTransform{};
        bool followsSurfaceRotation = false;
        bool absoluteTransform = false;
    };

    std::optional<VehicleTargetBinding> VehicleTargetForTree(
            const char *treeId,
            const GmIso4 &localRestTransform,
            const GmIso4 &parentRestTransform,
            const GmIso4 &restTransform) const {
        if (treeId == nullptr || treeId[0] == '\0' ||
            vehicleVisuals_ == nullptr) {
            return std::nullopt;
        }
        const auto match = [&](const VehicleVisualTargetDefinition &target,
                               sandbox::PhysicsSandboxVehicleVisualTarget kind,
                               std::uint32_t wheelIndex,
                               bool followsSurfaceRotation)
                -> std::optional<VehicleTargetBinding> {
            if (!target.IsValid() || target.treeId != treeId) {
                return std::nullopt;
            }
            return VehicleTargetBinding{
                    kind,
                    wheelIndex,
                    restTransform,
                    parentRestTransform,
                    localRestTransform,
                    followsSurfaceRotation,
                    target.absoluteTransform};
        };
        for (const VehicleVisualVehicleDefinition &vehicle :
             *vehicleVisuals_) {
            // VehicleInitFromSolid binds config offsets 12 and 4 to the
            // handlers at CSceneVehicle+260 and +368, respectively. The car
            // update applies turbo shake to the first and force-feedback
            // rotations to the second.
            if (const auto body = match(
                        vehicle.targets[0],
                        sandbox::PhysicsSandboxVehicleVisualTarget::Body,
                        0u, false);
                body.has_value()) {
                return body;
            }
            if (const auto pilotHead = match(
                        vehicle.targets[1],
                        sandbox::PhysicsSandboxVehicleVisualTarget::PilotHead,
                        0u, false);
                pilotHead.has_value()) {
                return pilotHead;
            }
            for (const VehicleVisualWheelDefinition &wheel : vehicle.wheels) {
                const std::array<std::pair<
                        const VehicleVisualTargetDefinition *,
                        sandbox::PhysicsSandboxVehicleVisualTarget>, 4u>
                        targets{{
                                {&wheel.wheel,
                                 sandbox::PhysicsSandboxVehicleVisualTarget::
                                         Wheel},
                                {&wheel.secondary,
                                 sandbox::PhysicsSandboxVehicleVisualTarget::
                                         SecondaryWheel},
                                // The third serialized SVisualId is the hub
                                // handler at SVisualWheel+116. Native updates
                                // it from the rest transform plus suspension,
                                // and arm endpoints bind directly to it.
                                {&wheel.armTarget,
                                 sandbox::PhysicsSandboxVehicleVisualTarget::
                                         SecondaryWheel},
                                {&wheel.guard,
                                 sandbox::PhysicsSandboxVehicleVisualTarget::
                                         Guard},
                        }};
                for (const auto &[target, kind] : targets) {
                    const auto binding = match(
                            *target, kind, wheel.simulationWheelIndex,
                            wheel.followsSurfaceRotation);
                    if (binding.has_value()) {
                        return binding;
                    }
                }
            }
        }
        return std::nullopt;
    }

    std::optional<std::uint32_t> VehicleArmIndexForTree(
            const char *treeId) const {
        if (treeId == nullptr || treeId[0] == '\0' ||
            vehicleVisuals_ == nullptr) {
            return std::nullopt;
        }
        std::uint32_t armIndex = 0u;
        for (const VehicleVisualVehicleDefinition &vehicle :
             *vehicleVisuals_) {
            for (const VehicleVisualArmDefinition &arm : vehicle.arms) {
                if (arm.visual.IsValid() && arm.visual.treeId == treeId) {
                    return armIndex;
                }
                ++armIndex;
            }
        }
        return std::nullopt;
    }

    struct VehicleLightBinding {
        std::uint32_t index = 0u;
        bool includesBrakeInput = false;
    };

    std::optional<VehicleLightBinding> VehicleVisualLightForTree(
            const char *treeId) const {
        if (treeId == nullptr || treeId[0] == '\0' ||
            vehicleVisuals_ == nullptr) {
            return std::nullopt;
        }
        for (const VehicleVisualVehicleDefinition &vehicle :
             *vehicleVisuals_) {
            for (std::size_t index = 0u; index < vehicle.lights.size();
                 ++index) {
                const VehicleVisualLightDefinition &light =
                        vehicle.lights[index];
                if (light.visual.IsValid() &&
                    light.visual.treeId == treeId) {
                    return VehicleLightBinding{
                            static_cast<std::uint32_t>(index),
                            light.includesBrakeInput};
                }
            }
        }
        return std::nullopt;
    }

    struct VehicleTreeRecord {
        CPlugTree *tree = nullptr;
        GmIso4 restTransform{};
        std::optional<VehicleTargetBinding> driver;
    };

    void CollectVehicleTreeRecords(
            CPlugTree &tree,
            const GmIso4 &parentIso,
            std::optional<VehicleTargetBinding> driver,
            std::unordered_map<std::string, VehicleTreeRecord> &records) {
        GmIso4 worldIso;
        tree.ComposeCollisionIso(parentIso, worldIso);
        const char *treeId = tree.PlugId().GetString();
        const std::optional<VehicleTargetBinding> direct =
                VehicleTargetForTree(
                        treeId, tree.LocalIso(), parentIso, worldIso);
        if (direct.has_value()) {
            driver = direct;
        }
        if (treeId != nullptr && treeId[0] != '\0') {
            records[treeId] = {&tree, worldIso, driver};
        }
        for (u32 childIndex = 0u;
             childIndex < tree.GetChildCount(); ++childIndex) {
            CPlugTree *child = tree.GetChild(childIndex);
            if (child != nullptr) {
                CollectVehicleTreeRecords(
                        *child, worldIso, driver, records);
            }
        }
    }

    static sandbox::PhysicsSandboxVehicleVisualDriver PublicDriver(
            const std::optional<VehicleTargetBinding> &binding) {
        sandbox::PhysicsSandboxVehicleVisualDriver result;
        if (!binding.has_value()) {
            return result;
        }
        result.target = binding->kind;
        result.wheelIndex = binding->wheelIndex;
        result.restTransform = PublicTransform(binding->restTransform);
        result.targetParentRestTransform = PublicTransform(
                binding->parentRestTransform);
        result.targetLocalRestTransform = PublicTransform(
                binding->localRestTransform);
        result.followsSurfaceRotation = binding->followsSurfaceRotation;
        result.absoluteTransform = binding->absoluteTransform;
        return result;
    }

    bool AppendVehicleArms(CPlugTree &root, const GmIso4 &rootIso) {
        if (vehicleVisuals_ == nullptr) {
            return true;
        }
        std::unordered_map<std::string, VehicleTreeRecord> records;
        CollectVehicleTreeRecords(root, rootIso, std::nullopt, records);
        for (const VehicleVisualVehicleDefinition &vehicle :
             *vehicleVisuals_) {
            for (const VehicleVisualArmDefinition &definition :
                 vehicle.arms) {
                const auto visualIt = records.find(definition.visual.treeId);
                const auto firstIt = records.find(
                        definition.firstEndpoint.treeId);
                const auto secondIt = records.find(
                        definition.secondEndpoint.treeId);
                if (visualIt == records.end() || firstIt == records.end() ||
                    secondIt == records.end() ||
                    visualIt->second.tree == nullptr ||
                    visualIt->second.tree->Visual() == nullptr) {
                    // VehicleInitFromSolid allocates every archived arm but
                    // leaves its enabled word clear when any of the three
                    // SVisualHandlers fails to bind. Several United vehicle
                    // structs deliberately retain arm ids which are absent
                    // from their selected solid/quality tree.
                    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                        std::fprintf(
                                stderr,
                                "vehicle arm unbound visual=%s first=%s "
                                "second=%s\n",
                                definition.visual.treeId.c_str(),
                                definition.firstEndpoint.treeId.c_str(),
                                definition.secondEndpoint.treeId.c_str());
                    }
                    continue;
                }
                const VehicleTreeRecord &visual = visualIt->second;
                const VehicleTreeRecord &first = firstIt->second;
                const VehicleTreeRecord &second = secondIt->second;
                const GmBoxAligned &box =
                        visual.tree->Visual()->BoundingBox();
                GmVec3 firstAnchor = visual.restTransform.translation;
                GmVec3 secondAnchor{0.0f, 0.0f,
                                    box.center.z + box.halfExtents.z};
                secondAnchor.Mult(visual.restTransform);
                const GmVec3 restDelta = secondAnchor - firstAnchor;
                const float restLength = std::sqrt(
                        restDelta.x * restDelta.x +
                        restDelta.y * restDelta.y +
                        restDelta.z * restDelta.z);
                firstAnchor.MultInverse(first.restTransform);
                secondAnchor.MultInverse(second.restTransform);
                sandbox::PhysicsSandboxVehicleVisualArm output;
                output.visualRestTransform =
                        PublicTransform(visual.restTransform);
                output.firstEndpointRestTransform =
                        PublicTransform(first.restTransform);
                output.secondEndpointRestTransform =
                        PublicTransform(second.restTransform);
                output.firstEndpointDriver = PublicDriver(first.driver);
                output.secondEndpointDriver = PublicDriver(second.driver);
                output.firstAnchorLocal = {
                        firstAnchor.x, firstAnchor.y, firstAnchor.z};
                output.secondAnchorLocal = {
                        secondAnchor.x, secondAnchor.y, secondAnchor.z};
                output.restLength = restLength;
                output.wheelIndex = definition.simulationWheelIndex;
                // CSceneVehicle initializes SVisualArm+4 to true for every
                // bound arm. VehicleUpdateAsync tests that runtime byte before
                // stretching line 2, rather than the first archived boolean.
                output.scalesToEndpoints = true;
                output.followsWheelRotation =
                        definition.followsWheelRotation;
                if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                    std::fprintf(
                            stderr,
                            "vehicle arm binding visual=%s first=%s/%u "
                            "second=%s/%u restLength=%.9g\n",
                            definition.visual.treeId.c_str(),
                            definition.firstEndpoint.treeId.c_str(),
                            static_cast<unsigned>(
                                    output.firstEndpointDriver.target),
                            definition.secondEndpoint.treeId.c_str(),
                            static_cast<unsigned>(
                                    output.secondEndpointDriver.target),
                            output.restLength);
                }
                scene_->vehicleVisualArms.push_back(std::move(output));
            }
        }
        return true;
    }

    std::shared_ptr<sandbox::PhysicsSandboxRenderScene> scene_;
    std::uint64_t nextTreeTraversalIndex_ = 0u;
    std::vector<sandbox::PhysicsSandboxRenderInstance::MipBinding>
            activeMipBindings_;
    const std::vector<VehicleVisualVehicleDefinition> *vehicleVisuals_ =
            nullptr;
    std::optional<VehicleTargetBinding> activeVehicleTarget_;
    std::optional<sandbox::PhysicsSandboxRenderInstance::FuncTreeAnimation> activeFuncTree_;
    std::optional<float> activePlaneReflectY_;
    int appendTreeDepth_ = 0;
    std::uint8_t backgroundBranch_ = 0u;
    bool backgroundBranchVisible_ = false;
    std::optional<std::uint32_t> activeVehicleArm_;
    std::unordered_map<const CPlugVisual *, std::uint32_t> meshIndices_;
    std::unordered_map<const CPlugMaterial *, std::uint32_t> materialIndices_;
    std::unordered_map<const MaterialRenderDefinition *,
            std::unordered_map<const CPlugMaterial *, std::uint32_t>>
            directShaderMaterialIndices_;
    std::unordered_map<const CPlugShader *, std::uint32_t>
            vpackerShaderIndices_;
    std::unordered_map<const CPlugMaterial *, std::uint32_t>
            vpackerMaterialIndices_;
    std::map<std::tuple<std::string, std::map<std::string, std::string>,
                       std::optional<std::array<u32, 5u>>, std::optional<u32>>,
             std::uint32_t> vpackerShaderResourceIndices_;
    std::uint32_t nextVpackerShaderIndex_ = 0u;
    std::unordered_map<std::string, std::uint32_t> textureIndices_;
    GameDataReader readGameData_;
    bool materialMoodIsNight_ = false;
};

}  // namespace

GameDataReader GameDataFolderReader(std::string directory) {
    if (directory.empty()) return {};
    return [directory = std::move(directory)](std::string_view gamePath,
                                              std::vector<std::uint8_t> *bytes) {
        std::string relative(gamePath);
        std::replace(relative.begin(), relative.end(), '\\', '/');
        std::ifstream stream(std::filesystem::path(directory) / relative,
                             std::ios::binary | std::ios::ate);
        const std::streamoff length = stream
                ? static_cast<std::streamoff>(stream.tellg())
                : static_cast<std::streamoff>(-1);
        if (length <= 0 || bytes == nullptr) return false;
        bytes->resize(static_cast<std::size_t>(length));
        stream.seekg(0, std::ios::beg);
        return static_cast<bool>(
                stream.read(reinterpret_cast<char *>(bytes->data()), length));
    };
}

sandbox::PhysicsSandboxRenderSceneHandle BuildStaticRenderScene(
        const StaticSceneModelCollection &models,
        const GameDataReader &readGameData,
        const GmNat3 &mapSize,
        float squareSize,
        float squareHeight,
        bool collectionGeometryWaterPlanes,
        std::uint32_t collectionPrelightMode,
        std::uint32_t collectionShadowReceiverMode,
        const std::array<float, 2> &collectionPrelightRange,
        bool materialMoodIsNight) {
    try {
        auto scene = std::const_pointer_cast<sandbox::PhysicsSandboxRenderScene>(
                StaticRenderSceneBuilder(
                        {}, nullptr, readGameData,
                        materialMoodIsNight).Build(models));
        if (scene != nullptr) {
            scene->collectionPrelightMode = collectionPrelightMode;
            scene->collectionShadowReceiverMode = collectionShadowReceiverMode;
            scene->collectionPrelightRange = collectionPrelightRange;
            if (squareSize > 0.0f) scene->collectionSquareSize = squareSize;
            if (squareHeight > 0.0f) scene->collectionSquareHeight = squareHeight;
            if (scene->water) {
                const auto table = BuildNativeSceneWaterPlanes(models,
                        scene->water->enabled && collectionGeometryWaterPlanes
                                ? squareHeight : -1.0f);
                scene->water->renderTileHeight = table.TileHeight();
                scene->water->geometryPlanes = table.Planes();
            }
        }
        if (scene != nullptr && mapSize.x != 0u && mapSize.y != 0u &&
            mapSize.z != 0u && squareSize > 0.0f && squareHeight > 0.0f) {
            constexpr std::uint32_t PackerCellSize = 8u;
            const auto nextPowerOfTwo = [](std::uint32_t value) {
                std::uint32_t result = 1u;
                while (result < value && result <= UINT32_MAX / 2u) {
                    result <<= 1u;
                }
                return result;
            };
            const std::uint32_t cellsX = nextPowerOfTwo(
                    (mapSize.x + PackerCellSize - 1u) / PackerCellSize);
            const std::uint32_t cellsY = nextPowerOfTwo(
                    (mapSize.y + PackerCellSize + 1u) / PackerCellSize);
            const std::uint32_t cellsZ = nextPowerOfTwo(
                    (mapSize.z + PackerCellSize - 1u) / PackerCellSize);
            const auto levelForCells = [](std::uint32_t cells) {
                std::uint32_t level = 0u;
                while ((1u << level) < cells) ++level;
                return level;
            };
            const std::uint32_t gridX = cellsX * PackerCellSize;
            const std::uint32_t gridY = cellsY * PackerCellSize;
            const std::uint32_t gridZ = cellsZ * PackerCellSize;
            const std::uint32_t offsetX = (gridX - mapSize.x + 1u) / 2u;
            const std::uint32_t offsetY = (gridY - mapSize.y + 1u) / 2u;
            const std::uint32_t offsetZ = (gridZ - mapSize.z + 1u) / 2u;
            scene->vpackerBoundsMin = {
                    -static_cast<float>(offsetX) * squareSize,
                    -static_cast<float>(offsetY) * squareHeight,
                    -static_cast<float>(offsetZ) * squareSize};
            scene->vpackerBoundsMax = {
                    static_cast<float>(gridX - offsetX) * squareSize,
                    static_cast<float>(gridY - offsetY) * squareHeight,
                    static_cast<float>(gridZ - offsetZ) * squareSize};
            scene->vpackerLevelX = levelForCells(cellsX);
            scene->vpackerLevelY = levelForCells(cellsY);
            scene->vpackerLevelZ = levelForCells(cellsZ);
            scene->hasVpackerBounds = true;
        }
        return scene;
    } catch (const std::bad_alloc &) {
        return {};
    }
}

std::vector<sandbox::PhysicsSandboxVehicleCorpusShape>
BuildVehicleCorpusShapes(const VehicleCollisionModelDefinition &definition) {
    const auto &entries = definition.ShapesInArchiveOrder();
    std::vector<sandbox::PhysicsSandboxVehicleCorpusShape> result;
    std::vector<GmIso4> rootPoses(entries.size());
    std::vector<std::int32_t> wheelIndices(entries.size(), -1);
    result.reserve(entries.size());
    for (std::size_t index = 0u; index < entries.size(); ++index) {
        const VehicleCollisionShapeEntry &entry = entries[index];
        GmIso4 rootPose = entry.shape.localPose;
        if (entry.parentShapeIndex.has_value()) {
            const std::size_t parent = *entry.parentShapeIndex;
            rootPose.Mult(rootPoses[parent]);
            wheelIndices[index] = wheelIndices[parent];
        }
        if (entry.wheelRole.has_value()) {
            for (std::size_t wheelIndex = 0u; wheelIndex < 4u;
                 ++wheelIndex) {
                if (VehicleWheelCollisionRole(wheelIndex) ==
                    *entry.wheelRole) {
                    wheelIndices[index] = static_cast<std::int32_t>(
                            wheelIndex);
                    break;
                }
            }
        }
        rootPoses[index] = rootPose;
        GmBoxAligned bounds;
        bounds.SetMult(entry.shape.localBounds, rootPose);
        result.push_back({
                {bounds.center.x - bounds.halfExtents.x,
                 bounds.center.y - bounds.halfExtents.y,
                 bounds.center.z - bounds.halfExtents.z},
                {bounds.center.x + bounds.halfExtents.x,
                 bounds.center.y + bounds.halfExtents.y,
                 bounds.center.z + bounds.halfExtents.z},
                wheelIndices[index]});
    }
    return result;
}

namespace {

// Appends extend the scene in place when the session holds its only
// reference, as while a map loads: a Stadium scene carries hundreds of
// megabytes of decoded textures. A scene shared with a reader (a session
// clone or an earlier StaticRenderScene caller) is copied first, so readers
// never see it change.
std::shared_ptr<sandbox::PhysicsSandboxRenderScene> WritableRenderScene(
        sandbox::PhysicsSandboxRenderSceneHandle scene) {
    if (scene.use_count() == 1) {
        return std::const_pointer_cast<sandbox::PhysicsSandboxRenderScene>(
                std::move(scene));
    }
    return std::make_shared<sandbox::PhysicsSandboxRenderScene>(*scene);
}

}  // namespace

sandbox::PhysicsSandboxRenderSceneHandle AttachUndergroundProbe(
        sandbox::PhysicsSandboxRenderSceneHandle source,
        sandbox::PhysicsSandboxUndergroundProbe probe) {
    if (!source) return {};
    auto scene = WritableRenderScene(std::move(source));
    scene->undergroundProbe = std::move(probe);
    return scene;
}

sandbox::PhysicsSandboxRenderSceneHandle AppendVehicleRenderScene(
        sandbox::PhysicsSandboxRenderSceneHandle source,
        const StaticSolidPrototype &prototype,
        const GmBoxAligned &collisionBounds,
        const std::vector<sandbox::PhysicsSandboxVehicleCorpusShape>
                &corpusShapes,
        const std::vector<VehicleVisualVehicleDefinition> &vehicleVisuals,
        const std::vector<VehicleParticleMaterialGroupDefinition>
                &particleMaterialGroups,
        const std::vector<VehicleParticleEmitterDefinition> &particleEmitters,
        const std::vector<VehicleParticleModelAssetDefinition> &particleModels,
        const GameDataReader &readGameData,
        std::uint32_t vehicleIndex,
        bool materialMoodIsNight,
        const std::vector<std::string> &openAirMaterialPaths,
        const std::vector<std::shared_ptr<CPlugMaterial>> &undergroundMaterials) {
    if (!source || !prototype.IsValid()) {
        return {};
    }
    try {
        auto scene = WritableRenderScene(std::move(source));
        StaticRenderSceneBuilder builder(
                scene, &vehicleVisuals, readGameData,
                materialMoodIsNight);
        const std::size_t firstVpackerObject = scene->vpackerObjects.size();
        if (!builder.AppendVehicle(
                    prototype, collisionBounds, vehicleIndex, openAirMaterialPaths, undergroundMaterials)) {
            return {};
        }
        // Vehicles are dynamic corpuses and are never inserted into the
        // zone's static CHmsZoneVPacker used by PackLightMap.
        scene->vpackerObjects.resize(firstVpackerObject);
        if (vehicleIndex == 0u) {
            scene->vehicleCorpusShapes = corpusShapes;
        }
        if (vehicleIndex != 0u) {
            return scene;
        }
        scene->vehicleParticleMaterialGroups.reserve(
                particleMaterialGroups.size());
        for (const auto &source : particleMaterialGroups) {
            sandbox::PhysicsSandboxVehicleParticleMaterialGroup group;
            group.materialIds = source.materialIds;
            scene->vehicleParticleMaterialGroups.push_back(std::move(group));
        }
        scene->vehicleParticleEmitters.reserve(particleEmitters.size());
        for (const auto &source : particleEmitters) {
            sandbox::PhysicsSandboxVehicleParticleEmitter emitter;
            emitter.kind = source.kind;
            emitter.particleModelPaths = source.particleModelPaths;
            emitter.materialGroupIndex = source.materialGroupIndex;
            emitter.requiresWheelSliding = source.requiresWheelSliding;
            emitter.requiresAllWheelsSliding =
                    source.requiresAllWheelsSliding;
            emitter.simulationWheelIndex = source.simulationWheelIndex;
            emitter.visualTargetIndex = source.visualTargetIndex;
            emitter.sourceValue = source.sourceValue;
            emitter.eventMode = source.eventMode;
            emitter.frame = source.frame;
            emitter.zoneScale = source.zoneScale;
            emitter.localFreeValues = source.localFreeValues;
            emitter.orientFromHorizontalVelocity =
                    source.orientFromHorizontalVelocity;
            emitter.baseRate = source.baseRate;
            emitter.absoluteVelocityRate = source.absoluteVelocityRate;
            emitter.groundedRate = source.groundedRate;
            emitter.baseDirection = source.baseDirection;
            emitter.velocityDirectionScale =
                    source.velocityDirectionScale;
            emitter.groundedVelocityDirectionScale =
                    source.groundedVelocityDirectionScale;
            scene->vehicleParticleEmitters.push_back(std::move(emitter));
        }
        scene->vehicleParticleModels.reserve(particleModels.size());
        for (const auto &sourceModel : particleModels) {
            sandbox::PhysicsSandboxVehicleParticleModel model;
            model.sourcePath = sourceModel.sourcePath;
            model.particleTypes.reserve(
                    sourceModel.model.particleTypes.size());
            for (const auto &source : sourceModel.model.particleTypes) {
                sandbox::PhysicsSandboxVehicleParticleType type;
                type.materialPath = source.materialPath;
                type.shaderPath = source.shaderPath;
                if (source.material) {
                    type.materialIndex = builder.ParticleMaterialIndex(
                            source.material.get());
                }
                type.renderKind = source.renderKind;
                type.simulationKind = source.simulationKind;
                type.standardRenderKind = source.standardRenderKind;
                type.multistateRenderKind = source.multistateRenderKind;
                type.linkToEmitter = source.linkToEmitter;
                type.sortSprites = source.sortSprites;
                type.multiState = source.multiState;
                type.maximumParticleCount = source.maximumParticleCount;
                type.positionKind = source.positionKind;
                type.emissionMode = source.emissionMode;
                type.colorMode = source.colorMode;
                type.splashPartCount = source.splashPartCount;
                type.textureScale = source.textureScale;
                type.positionValues = source.positionValues;
                type.angleValues = source.angleValues;
                type.emissionRate = source.emissionRate;
                type.emissionDistance = source.emissionDistance;
                type.trailTextureScale = source.trailTextureScale;
                type.lineSpeedScale = source.lineSpeedScale;
                type.trailRadialSegmentCount =
                        source.trailRadialSegmentCount;
                type.lifetimeMean = source.lifetimeMean;
                type.lifetimeSpread = source.lifetimeSpread;
                type.sizeMean = source.sizeMean;
                type.sizeSpread = source.sizeSpread;
                type.sizeAspectRatio = source.sizeAspectRatio;
                type.sizeEmissionZoneScale = source.sizeEmissionZoneScale;
                type.speedMean = source.speedMean;
                type.speedSpread = source.speedSpread;
                type.rotationMean = source.rotationMean;
                type.rotationSpread = source.rotationSpread;
                type.weightMean = source.weightMean;
                type.weightSpread = source.weightSpread;
                type.alpha = source.alpha;
                type.alphaSpread = source.alphaSpread;
                type.timeScaleMean = source.timeScaleMean;
                type.timeScaleSpread = source.timeScaleSpread;
                type.frictionMean = source.frictionMean;
                type.frictionSpread = source.frictionSpread;
                type.splashRadiusMean = source.splashRadiusMean;
                type.splashRadiusSpread = source.splashRadiusSpread;
                type.splashAngleMean = source.splashAngleMean;
                type.splashAngleSpread = source.splashAngleSpread;
                type.splashMomentumMinimum = source.splashMomentumMinimum;
                type.splashMomentumMaximum = source.splashMomentumMaximum;
                type.splashSpeedMean = source.splashSpeedMean;
                type.splashSpeedSpread = source.splashSpeedSpread;
                type.separateSizeEnvelopeY = source.separateSizeEnvelopeY;
                type.sizeUsesEmitterScale = source.sizeUsesEmitterScale;
                type.sizeUsesEmitterIntensity =
                        source.sizeUsesEmitterIntensity;
                type.premultiplyAlpha = source.premultiplyAlpha;
                type.colorUsesEmitterIntensity =
                        source.colorUsesEmitterIntensity;
                type.alphaUsesEmitterIntensity =
                        source.alphaUsesEmitterIntensity;
                type.frictionUsesEmitterIntensity =
                        source.frictionUsesEmitterIntensity;
                type.atlasMode = source.atlasMode;
                type.atlasColumns = source.atlasColumns;
                type.atlasRows = source.atlasRows;
                type.atlasFixedFrame = source.atlasFixedFrame;
                type.frictionIntensityMinimum =
                        source.frictionIntensityMinimum;
                type.alphaEnvelope.values = source.alphaEnvelope.values;
                type.alphaEnvelope.mode = source.alphaEnvelope.mode;
                type.sizeEnvelopeX.values = source.sizeEnvelopeX.values;
                type.sizeEnvelopeX.mode = source.sizeEnvelopeX.mode;
                type.sizeEnvelopeY.values = source.sizeEnvelopeY.values;
                type.sizeEnvelopeY.mode = source.sizeEnvelopeY.mode;
                type.intensityEnvelope.values =
                        source.intensityEnvelope.values;
                type.intensityEnvelope.mode = source.intensityEnvelope.mode;
                type.colorGradient.values = source.colorGradient.values;
                model.particleTypes.push_back(std::move(type));
            }
            scene->vehicleParticleModels.push_back(std::move(model));
        }
        return scene;
    } catch (const std::bad_alloc &) {
        return {};
    }
}

sandbox::PhysicsSandboxRenderSceneHandle AppendCloudRenderScene(
        sandbox::PhysicsSandboxRenderSceneHandle source,
        const std::vector<StaticSolidPrototype> &prototypes,
        const GameDataReader &readGameData,
        bool materialMoodIsNight) {
    if (!source) {
        return {};
    }
    try {
        auto scene = WritableRenderScene(std::move(source));
        StaticRenderSceneBuilder builder(
                scene, nullptr, readGameData,
                materialMoodIsNight);
        const std::size_t firstVpackerObject = scene->vpackerObjects.size();
        constexpr std::uint32_t CloudRootCountX = 8u;
        constexpr std::uint32_t CloudRootCountZ = 8u;
        constexpr std::uint32_t CloudRootCount =
                CloudRootCountX * CloudRootCountZ;
        for (std::uint32_t rootIndex = 0u;
             rootIndex < CloudRootCount; ++rootIndex) {
            const std::uint32_t solidIndex = static_cast<std::uint32_t>(
                    rootIndex % prototypes.size());
            if (!builder.AppendCloud(
                        prototypes[solidIndex], solidIndex, rootIndex)) {
                if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                    std::fprintf(stderr,
                                 "cloud render append failed: root=%u "
                                 "solid=%u\n",
                                 rootIndex, solidIndex);
                }
                return {};
            }
        }
        // CFuncClouds visuals are appended to the render scene after the
        // static zone has been built; they are not VPacker solid objects.
        scene->vpackerObjects.resize(firstVpackerObject);
        ClassifyRenderLayers(*scene);
        return scene;
    } catch (const std::bad_alloc &) {
        return {};
    }
}

void ClassifyPhysicsSandboxRenderLayers(
        sandbox::PhysicsSandboxRenderScene &scene) {
    ClassifyRenderLayers(scene);
}
