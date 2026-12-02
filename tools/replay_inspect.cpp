#include <algorithm>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <iostream>
#include <iomanip>
#include <limits>
#include <map>
#include <string_view>
#include <unordered_set>
#include <vector>

#include <forevervalidator/experimental/physics_sandbox.h>
#include <forevervalidator/native.h>

#include "engine/resources/block_info_catalog.h"
#include "engine/scene/scene_mobil.h"
#include "format/pack/block_info_catalog/installed_pack_asset_repository.h"
#include "format/replay/replay_file.h"

namespace {

namespace fv = forevervalidator;
namespace sandbox = forevervalidator::experimental;

bool ReadFile(const std::filesystem::path &path,
              std::vector<std::uint8_t> *bytes);

fv::Vector3 Add(const fv::Vector3 &a, const fv::Vector3 &b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

fv::Vector3 Subtract(const fv::Vector3 &a, const fv::Vector3 &b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

fv::Vector3 Multiply(const fv::Vector3 &value, float scalar) {
    return {value.x * scalar, value.y * scalar, value.z * scalar};
}

float Dot(const fv::Vector3 &a, const fv::Vector3 &b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

fv::Vector3 Cross(const fv::Vector3 &a, const fv::Vector3 &b) {
    return {a.y * b.z - a.z * b.y,
            a.z * b.x - a.x * b.z,
            a.x * b.y - a.y * b.x};
}

float Length(const fv::Vector3 &value) {
    return std::sqrt(Dot(value, value));
}

fv::Vector3 Normalize(const fv::Vector3 &value) {
    const float length = Length(value);
    return length > 1.0e-20f ? Multiply(value, 1.0f / length)
                             : fv::Vector3{0.0f, 1.0f, 0.0f};
}

fv::Vector3 TransformPoint(const sandbox::PhysicsSandboxTransform &transform,
                           const fv::Vector3 &point) {
    return Add(transform.translation,
               Add(Multiply(transform.basisX, point.x),
                   Add(Multiply(transform.basisY, point.y),
                       Multiply(transform.basisZ, point.z))));
}

float TransformDeterminant(const sandbox::PhysicsSandboxTransform &transform) {
    return Dot(transform.basisX,
               Cross(transform.basisY, transform.basisZ));
}

struct RayTriangleHit {
    bool hit = false;
    float distance = std::numeric_limits<float>::max();
    float determinant = 0.0f;
    std::uint32_t triangle = UINT32_MAX;
    fv::Vector3 a{};
    fv::Vector3 b{};
    fv::Vector3 c{};
};

RayTriangleHit NearestInstanceHit(
        const sandbox::PhysicsSandboxRenderScene &scene,
        std::size_t instanceIndex,
        const fv::Vector3 &origin,
        const fv::Vector3 &direction) {
    RayTriangleHit nearest;
    if (instanceIndex >= scene.instances.size()) return nearest;
    const auto &instance = scene.instances[instanceIndex];
    if (instance.meshIndex >= scene.meshes.size()) return nearest;
    const auto &mesh = scene.meshes[instance.meshIndex];
    constexpr float epsilon = 1.0e-6f;
    const std::size_t triangleCount = mesh.indices.size() / 3u;
    for (std::size_t triangle = 0u; triangle < triangleCount; ++triangle) {
        const std::uint32_t ia = mesh.indices[triangle * 3u + 0u];
        const std::uint32_t ib = mesh.indices[triangle * 3u + 1u];
        const std::uint32_t ic = mesh.indices[triangle * 3u + 2u];
        if (ia >= mesh.vertices.size() || ib >= mesh.vertices.size() ||
            ic >= mesh.vertices.size()) {
            continue;
        }
        const fv::Vector3 a = TransformPoint(
                instance.worldTransform, mesh.vertices[ia].position);
        const fv::Vector3 b = TransformPoint(
                instance.worldTransform, mesh.vertices[ib].position);
        const fv::Vector3 c = TransformPoint(
                instance.worldTransform, mesh.vertices[ic].position);
        const fv::Vector3 edge1 = Subtract(b, a);
        const fv::Vector3 edge2 = Subtract(c, a);
        const fv::Vector3 p = Cross(direction, edge2);
        const float determinant = Dot(edge1, p);
        if (std::abs(determinant) <= epsilon) continue;
        const float inverse = 1.0f / determinant;
        const fv::Vector3 t = Subtract(origin, a);
        const float u = Dot(t, p) * inverse;
        if (u < 0.0f || u > 1.0f) continue;
        const fv::Vector3 q = Cross(t, edge1);
        const float v = Dot(direction, q) * inverse;
        if (v < 0.0f || u + v > 1.0f) continue;
        const float distance = Dot(edge2, q) * inverse;
        if (distance <= epsilon || distance >= nearest.distance) continue;
        nearest.hit = true;
        nearest.distance = distance;
        nearest.determinant = determinant;
        nearest.triangle = static_cast<std::uint32_t>(triangle);
        nearest.a = a;
        nearest.b = b;
        nearest.c = c;
    }
    return nearest;
}

void PrintRayHit(const char *label,
                 const RayTriangleHit &hit,
                 const fv::Vector3 &direction) {
    std::cout << label << "\thit=" << (hit.hit ? 1 : 0);
    if (hit.hit) {
        const fv::Vector3 normal = Normalize(
                Cross(Subtract(hit.b, hit.a), Subtract(hit.c, hit.a)));
        std::cout << "\ttriangle=" << hit.triangle
                  << "\tdistance=" << hit.distance
                  << "\tdeterminant=" << hit.determinant
                  << "\tnormalDotDirection=" << Dot(normal, direction)
                  << "\tnormal=" << normal.x << ',' << normal.y << ','
                  << normal.z
                  << "\ta=" << hit.a.x << ',' << hit.a.y << ',' << hit.a.z
                  << "\tb=" << hit.b.x << ',' << hit.b.y << ',' << hit.b.z
                  << "\tc=" << hit.c.x << ',' << hit.c.y << ',' << hit.c.z;
    }
    std::cout << '\n';
}

struct RenderBounds {
    fv::Vector3 minimum{
            std::numeric_limits<float>::max(),
            std::numeric_limits<float>::max(),
            std::numeric_limits<float>::max()};
    fv::Vector3 maximum{
            -std::numeric_limits<float>::max(),
            -std::numeric_limits<float>::max(),
            -std::numeric_limits<float>::max()};
    std::uint64_t count = 0u;

    void Include(const fv::Vector3 &lower,
                 const fv::Vector3 &upper) {
        minimum.x = std::min(minimum.x, lower.x);
        minimum.y = std::min(minimum.y, lower.y);
        minimum.z = std::min(minimum.z, lower.z);
        maximum.x = std::max(maximum.x, upper.x);
        maximum.y = std::max(maximum.y, upper.y);
        maximum.z = std::max(maximum.z, upper.z);
        ++count;
    }
};

bool HighestDetailInstance(
        const sandbox::PhysicsSandboxRenderInstance &instance) {
    if (instance.lodLevel != 0u) return false;
    for (const auto &binding : instance.mipBindings) {
        if (binding.level != 0u) return false;
    }
    return true;
}

bool StaticWorldInstance(
        const sandbox::PhysicsSandboxRenderInstance &instance) {
    return instance.visible && !instance.dynamicVehicle &&
           !instance.dynamicCloud && HighestDetailInstance(instance) &&
           instance.renderLayer == sandbox::PhysicsSandboxRenderLayer::World;
}

void PrintBounds(const char *label, const RenderBounds &bounds) {
    std::cout << label << "\tcount=" << bounds.count;
    if (bounds.count != 0u) {
        std::cout << "\tbounds="
                  << bounds.minimum.x << ',' << bounds.minimum.y << ','
                  << bounds.minimum.z << ':' << bounds.maximum.x << ','
                  << bounds.maximum.y << ',' << bounds.maximum.z
                  << "\textent="
                  << bounds.maximum.x - bounds.minimum.x << ','
                  << bounds.maximum.y - bounds.minimum.y << ','
                  << bounds.maximum.z - bounds.minimum.z;
    }
    std::cout << '\n';
}

bool InspectRenderShadowBounds(const std::filesystem::path &packsDirectory,
                               const std::filesystem::path &replayPath,
                               std::string_view surface = {}) {
    std::vector<std::uint8_t> replayBytes;
    if (!ReadFile(replayPath, &replayBytes)) return false;

    fv::Result<fv::AssetSource> assets =
            fv::OpenInstalledPackDirectory(packsDirectory.string());
    if (!assets) return false;
    sandbox::PhysicsSandboxOptions options;
    options.backend = fv::SimulationBackend::Reference;
    options.gameDataDirectory =
            (packsDirectory.parent_path() / "GameData").string();
    options.enableGhostVehicleVisual = false;
    auto created = sandbox::CreatePhysicsSandbox(
            std::move(assets).Value(), options);
    if (!created) return false;
    sandbox::PhysicsSandbox session = std::move(created).Value();
    const fv::ReplayIdentity identity{replayPath.filename().string()};
    const fv::ByteView bytes{
            reinterpret_cast<const std::byte *>(replayBytes.data()),
            replayBytes.size()};
    auto loaded = session.LoadReplay(bytes, identity);
    if (!loaded) {
        const auto &error = loaded.Error();
        std::cerr << "replay preparation failed: "
                  << (error.diagnostic.empty()
                              ? "operation failed"
                              : error.diagnostic);
        if (!error.validationError.diagnostic.empty()) {
            std::cerr << ": " << error.validationError.diagnostic;
        }
        std::cerr << " (reason="
                  << static_cast<unsigned>(error.validationError.reason)
                  << ')';
        if (!error.validationError.relatedAsset.empty()) {
            std::cerr << " [" << error.validationError.relatedAsset << ']';
        }
        std::cerr << '\n';
        return false;
    }
    auto sceneResult = session.ReadRenderScene();
    if (!sceneResult) {
        std::cerr << "render scene loading failed: "
                  << (sceneResult.Error().diagnostic.empty()
                              ? "operation failed"
                              : sceneResult.Error().diagnostic)
                  << '\n';
        return false;
    }
    if (!sceneResult.Value()) {
        std::cerr << "render scene loading failed: empty scene\n";
        return false;
    }
    const auto &scene = *sceneResult.Value();
    if (!surface.empty()) {
        const bool allLevels = surface.substr(0u, 4u) == "all:";
        if (allLevels) surface.remove_prefix(4u);
        std::cout << std::setprecision(9);
        for (std::size_t i = 0; i < scene.instances.size(); ++i) {
            const auto &instance = scene.instances[i];
            if ((!allLevels && !StaticWorldInstance(instance)) || instance.materialIndex >= scene.materials.size() ||
                instance.meshIndex >= scene.meshes.size() ||
                scene.materials[instance.materialIndex].sourcePath.find(surface) == std::string::npos) continue;
            const auto &mesh = scene.meshes[instance.meshIndex];
            const auto direction = [&](const fv::Vector3 &value) {
                return Add(Multiply(instance.worldTransform.basisX, value.x),
                        Add(Multiply(instance.worldTransform.basisY, value.y),
                            Multiply(instance.worldTransform.basisZ, value.z)));
            };
            const auto vector = [](const fv::Vector3 &value) {
                std::cout << '\t' << value.x << '\t' << value.y << '\t' << value.z;
            };
            std::cout << "surface\t" << i << '\t' << instance.materialIndex << '\t'
                      << instance.meshIndex << '\t' << instance.corpusIdentity << '\t'
                      << scene.materials[instance.materialIndex].sourcePath << '\n';
            if (allLevels) {
                std::cout << "surface-state\t" << i << '\t' << instance.lodLevel
                          << '\t' << instance.visible << '\t' << instance.castsShadows
                          << '\t' << instance.staticVisionCorpus << '\t' << instance.vpackerRegisteredObject
                          << '\t' << instance.hasVpackerTreeBounds;
                vector(instance.vpackerTreeBoundsMin);
                vector(instance.vpackerTreeBoundsMax);
                for (const auto &binding : instance.mipBindings)
                    std::cout << '\t' << binding.selectorIndex << ':' << binding.level;
                std::cout << '\n';
                for (std::size_t objectIndex = 0; objectIndex < scene.vpackerObjects.size(); ++objectIndex) {
                    const auto &object = scene.vpackerObjects[objectIndex];
                    if (object.sourceInstanceIndex != i) continue;
                    std::cout << "surface-registration\t" << i << '\t' << objectIndex
                              << '\t' << object.mipRecord << '\t' << object.mipSelectorIndex;
                    vector(object.boundsMin);
                    vector(object.boundsMax);
                    vector(object.packingBoundsMin);
                    vector(object.packingBoundsMax);
                    std::cout << '\n';
                }
            }
            for (std::size_t j = 0; j < mesh.vertices.size(); ++j) {
                const auto &v = mesh.vertices[j];
                std::cout << "vertex\t" << i << '\t' << j;
                vector(TransformPoint(instance.worldTransform, v.position));
                vector(direction(v.normal));
                vector(direction({v.tangent.x, v.tangent.y, v.tangent.z}));
                vector(direction(v.binormal));
                std::cout << '\t' << v.uv0.x << '\t' << v.uv0.y
                          << '\t' << v.uv1.x << '\t' << v.uv1.y
                          << '\t' << v.uv2.x << '\t' << v.uv2.y << '\n';
            }
        }
        return true;
    }

    RenderBounds nativeBounds;
    RenderBounds oldBounds;
    RenderBounds warpBounds;
    RenderBounds vpackerObjectBounds;
    RenderBounds vpackerFilteredBounds;
    RenderBounds vpackerOrdinaryFilteredBounds;
    RenderBounds vpackerMipFilteredBounds;
    RenderBounds preLightCorpusBounds;
    std::uint64_t missingVpackerBounds = 0u;
    for (const auto &corpus : scene.preLightCorpuses) {
        preLightCorpusBounds.Include(corpus.boundsMin, corpus.boundsMax);
    }
    for (std::size_t index = 0u; index < scene.instances.size(); ++index) {
        const auto &instance = scene.instances[index];
        if (!StaticWorldInstance(instance) ||
            instance.materialIndex >= scene.materials.size()) {
            continue;
        }
        if (!instance.hasVpackerTreeBounds) {
            ++missingVpackerBounds;
            continue;
        }
        const auto &material = scene.materials[instance.materialIndex];
        const fv::Vector3 lower = instance.vpackerTreeBoundsMin;
        const fv::Vector3 upper = instance.vpackerTreeBoundsMax;
        if ((material.shaderVisibleId & 0x0100u) == 0u) {
            nativeBounds.Include(lower, upper);
            if (instance.provenance.sceneObjectId == "Warp") {
                warpBounds.Include(lower, upper);
            }
        }
        if ((material.shaderVisibleId & 0x0338u) == 0u) {
            oldBounds.Include(lower, upper);
        }
    }
    for (std::size_t objectIndex = 0u;
         objectIndex < scene.vpackerObjects.size(); ++objectIndex) {
        const auto &object = scene.vpackerObjects[objectIndex];
        vpackerObjectBounds.Include(object.boundsMin, object.boundsMax);
        if ((object.shaderVisibleId & 0x1318u) == 0x1000u) {
            vpackerFilteredBounds.Include(object.boundsMin, object.boundsMax);
            if (object.mipRecord) {
                vpackerMipFilteredBounds.Include(
                        object.boundsMin, object.boundsMax);
            } else {
                vpackerOrdinaryFilteredBounds.Include(
                        object.boundsMin, object.boundsMax);
            }
        }
    }
    std::map<std::uint32_t, std::uint64_t> materialVisibleIds;
    std::map<std::uint32_t, std::uint64_t> objectVisibleIds;
    for (const auto &material : scene.materials) {
        ++materialVisibleIds[material.shaderVisibleId & 0xffffu];
    }
    for (const auto &object : scene.vpackerObjects) {
        ++objectVisibleIds[object.shaderVisibleId & 0xffffu];
    }
    std::cout << "render-scene\tinstances=" << scene.instances.size()
              << "\tmaterials=" << scene.materials.size()
              << "\tmeshes=" << scene.meshes.size()
              << "\tmissingVpackerBounds=" << missingVpackerBounds << '\n';
    PrintBounds("all-trees-hq-native", nativeBounds);
    PrintBounds("all-trees-hq-old-0338", oldBounds);
    PrintBounds("warp-vpacker", warpBounds);
    PrintBounds("all-trees-hq-objects", vpackerObjectBounds);
    PrintBounds("all-trees-hq-filtered", vpackerFilteredBounds);
    PrintBounds("all-trees-hq-filtered-ordinary",
                vpackerOrdinaryFilteredBounds);
    PrintBounds("all-trees-hq-filtered-mip", vpackerMipFilteredBounds);
    PrintBounds("prelight-corpuses", preLightCorpusBounds);
    std::cout << "material-visible-ids";
    for (const auto &[visibleId, count] : materialVisibleIds) {
        std::cout << " 0x" << std::hex << visibleId << std::dec << '=' << count;
    }
    std::cout << '\n' << "vpacker-visible-ids";
    for (const auto &[visibleId, count] : objectVisibleIds) {
        std::cout << " 0x" << std::hex << visibleId << std::dec << '=' << count;
    }
    std::cout << '\n';
    // Representative B05 oracle receiver from the native/cached-lightmap
    // comparison.  The map mood stores a direction from the receiver toward
    // the directional source; the shadow camera looks the opposite way.
    const fv::Vector3 receiver{16.381f, 9.0f, 15.619f};
    const fv::Vector3 sunDirection =
            Normalize({0.284016f, 0.641576f, -0.712542f});
    const fv::Vector3 shadowCameraDirection = Multiply(sunDirection, -1.0f);
    if (scene.instances.size() > 171u) {
        const auto &instance = scene.instances[171u];
        std::cout << "instance-171-transform\tdeterminant="
                  << TransformDeterminant(instance.worldTransform)
                  << "\tbasisX=" << instance.worldTransform.basisX.x << ','
                  << instance.worldTransform.basisX.y << ','
                  << instance.worldTransform.basisX.z
                  << "\tbasisY=" << instance.worldTransform.basisY.x << ','
                  << instance.worldTransform.basisY.y << ','
                  << instance.worldTransform.basisY.z
                  << "\tbasisZ=" << instance.worldTransform.basisZ.x << ','
                  << instance.worldTransform.basisZ.y << ','
                  << instance.worldTransform.basisZ.z << '\n';
        PrintRayHit("instance-171-receiver-to-sun",
                    NearestInstanceHit(scene, 171u, receiver, sunDirection),
                    sunDirection);
        // The same triangle viewed in the shadow-map camera direction. Start
        // well beyond the source-side of the map so only winding changes, not
        // which intersection is considered nearest.
        const fv::Vector3 shadowOrigin =
                Subtract(receiver, Multiply(shadowCameraDirection, 4096.0f));
        PrintRayHit("instance-171-shadow-camera",
                    NearestInstanceHit(scene, 171u, shadowOrigin,
                                       shadowCameraDirection),
                    shadowCameraDirection);
    }
    return nativeBounds.count != 0u;
}

bool ReadFile(const std::filesystem::path &path,
              std::vector<std::uint8_t> *bytes) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return false;
    const std::streamsize size = input.tellg();
    if (size < 0) return false;
    bytes->resize(static_cast<std::size_t>(size));
    input.seekg(0);
    return size == 0 || input.read(
            reinterpret_cast<char *>(bytes->data()), size).good();
}

void InspectMobilShadowItems(
        const CSceneMobil *mobil,
        const std::string &source,
        std::unordered_set<const CSceneMobil *> *visited,
        std::uint64_t *visionStaticCount,
        std::uint64_t *visionStaticZeroCount) {
    if (mobil == nullptr || visited == nullptr ||
        !visited->insert(mobil).second) {
        return;
    }
    if (const auto &item = mobil->InitialItemProperties(); item.has_value()) {
        std::cout << "shadow-item\tsource=" << source
                  << "\tvisionStatic=" << (item->visionStatic ? 1 : 0)
                  << "\tshadowCount="
                  << static_cast<unsigned>(item->shadowTexCastedCount)
                  << "\tshadowEnabled="
                  << (item->shadowTexCastedEnabled ? 1 : 0)
                  << "\tactive=" << (item->active ? 1 : 0) << '\n';
        if (item->visionStatic) {
            if (visionStaticCount != nullptr) ++*visionStaticCount;
            if (visionStaticZeroCount != nullptr &&
                item->shadowTexCastedCount == 0u) {
                ++*visionStaticZeroCount;
            }
        }
    }
    for (const auto &linkRef : mobil->Links()) {
        const CSceneObjectLink *link = linkRef.Get();
        const CSceneMobil *child = link != nullptr ? link->Mobil() : nullptr;
        InspectMobilShadowItems(child, source, visited,
                                visionStaticCount, visionStaticZeroCount);
    }
}

bool InspectReplayShadowItems(const std::filesystem::path &packsDirectory,
                              const char *packName,
                              const ReplayFile &replay) {
    std::vector<std::uint8_t> packList;
    std::vector<std::uint8_t> packBytes;
    if (packName == nullptr ||
        !ReadFile(packsDirectory / "packlist.dat", &packList) ||
        !ReadFile(packsDirectory / (std::string(packName) + ".pak"),
                  &packBytes)) {
        return false;
    }
    InstalledPackAssetRepository assets;
    if (!assets.Configure(
                reinterpret_cast<const std::byte *>(packBytes.data()),
                packBytes.size(),
                reinterpret_cast<const std::byte *>(packList.data()),
                packList.size(), packName)) {
        return false;
    }
    const BlockInfoCatalog *catalog = assets.Catalog();
    if (catalog == nullptr) return false;

    std::unordered_set<const CSceneMobil *> visited;
    std::uint64_t visionStaticCount = 0u;
    std::uint64_t visionStaticZeroCount = 0u;
    std::unordered_set<std::string> inspectedBlockVariants;
    for (const CGameCtnReplayMapInputBlock &block : replay.MapInput().Blocks()) {
        bool ambiguous = false;
        const BlockInfoCatalogEntry *entry = catalog->FindForBlock(block, &ambiguous);
        if (entry == nullptr || !entry->asset.IsValid()) continue;
        const bool ground = block.Placement().UsesGroundMobilFamily();
        const u32 variant = block.Placement().VariantIndex();
        const std::string key = entry->identifier + "|" +
                (ground ? "g|" : "a|") + std::to_string(variant);
        if (!inspectedBlockVariants.insert(key).second) continue;
        CSceneMobil *mobil = assets.Mobil(entry->asset, ground, variant);
        InspectMobilShadowItems(mobil, key, &visited,
                                &visionStaticCount, &visionStaticZeroCount);
    }
    std::cout << "shadow-summary\tvisionStatic=" << visionStaticCount
              << "\tzeroCount=" << visionStaticZeroCount << '\n';
    return true;
}

} // namespace

int main(int argc, char **argv) {
    if (argc == 5 && std::string(argv[1]) == "--surface-vertices")
        return InspectRenderShadowBounds(argv[2], argv[3], argv[4]) ? 0 : 1;
    if (argc == 3 && std::string(argv[1]) == "--skins") {
        // Blocks with a skin: name, coordinate, skin path and packs.
        ReplayFile challenge;
        std::vector<std::uint8_t> bytes;
        if (!ReadFile(argv[2], &bytes) ||
            ReadChallengeBytes(bytes.data(), bytes.size(), &challenge) != ReplayFileReadError::Success)
            return 1;
        for (const auto &block : challenge.MapInput().Blocks()) {
            if (!block.Skin()) continue;
            std::cout << block.Identifier().Name() << '\t' << block.Coordinate().x << ',' << block.Coordinate().y
                      << ',' << block.Coordinate().z << "\tauthor=" << block.Skin()->author << "\tpath=" << block.Skin()->path
                      << "\turl=" << block.Skin()->url;
            for (const auto &pack : block.Skin()->packDescriptors) std::cout << "\tpack=" << pack.name << ' ' << pack.url;
            std::cout << '\n';
        }
        return 0;
    }
    if (argc == 4 && std::string(argv[1]) == "--compare-challenge") {
        ReplayFile replay, challenge;
        std::vector<std::uint8_t> bytes;
        if (!ReadFile(argv[2], &bytes) ||
            ReadReplayBytes(bytes.data(), bytes.size(), &replay) != ReplayFileReadError::Success ||
            !ReadFile(argv[3], &bytes) ||
            ReadChallengeBytes(bytes.data(), bytes.size(), &challenge) != ReplayFileReadError::Success)
            return 1;
        const auto &a = replay.MapInput(), &b = challenge.MapInput();
        const auto sameCoordinate = [](const auto &x, const auto &y) {
            return x.x == y.x && x.y == y.y && x.z == y.z;
        };
        const bool sameDecoration = sameCoordinate(a.Size(), b.Size()) &&
                a.DefaultCollectionName() == b.DefaultCollectionName() &&
                a.DecorationMood().Name() == b.DecorationMood().Name() &&
                a.DecorationCollection().Name() == b.DecorationCollection().Name() &&
                a.DecorationAuthor().Name() == b.DecorationAuthor().Name();
        std::size_t different = 0;
        for (std::size_t i = 0; i < std::min(a.Blocks().size(), b.Blocks().size()); ++i) {
            const auto &x = a.Blocks()[i], &y = b.Blocks()[i];
            bool sameSkin = x.Skin().has_value() == y.Skin().has_value();
            if (sameSkin && x.Skin()) {
                sameSkin = x.Skin()->author == y.Skin()->author &&
                        x.Skin()->path == y.Skin()->path && x.Skin()->url == y.Skin()->url;
                for (std::size_t p = 0; p < x.Skin()->packDescriptors.size(); ++p)
                    sameSkin &= x.Skin()->packDescriptors[p].name == y.Skin()->packDescriptors[p].name &&
                            x.Skin()->packDescriptors[p].url == y.Skin()->packDescriptors[p].url;
            }
            different += !(x.Id() == y.Id() && x.Identifier().Name() == y.Identifier().Name() &&
                    x.Collection().Name() == y.Collection().Name() && x.Direction() == y.Direction() &&
                    sameCoordinate(x.Coordinate(), y.Coordinate()) &&
                    x.Placement() == y.Placement() && sameSkin);
        }
        std::cout << "replay-author=" << replay.ChallengeMetadata().mapAuthor
                  << "\tchallenge-author=" << challenge.ChallengeMetadata().mapAuthor
                  << "\treplay-uid=" << replay.ChallengeMetadata().mapIdentifier.id
                  << "\tchallenge-uid=" << challenge.ChallengeMetadata().mapIdentifier.id
                  << "\tdecoration-equal=" << sameDecoration
                  << "\tblocks=" << a.BlockCount() << ',' << b.BlockCount()
                  << "\tdifferent-blocks=" << different << '\n';
        return sameDecoration && a.BlockCount() == b.BlockCount() && different == 0 &&
                replay.ChallengeMetadata().mapIdentifier.id ==
                        challenge.ChallengeMetadata().mapIdentifier.id ? 0 : 1;
    }
    if (argc == 5 && std::string(argv[1]) == "--pose-trace") {
        const std::filesystem::path packs = argv[2], path = argv[3];
        std::vector<std::uint8_t> data;
        auto assets = fv::OpenInstalledPackDirectory(packs.string());
        sandbox::PhysicsSandboxOptions options;
        options.gameDataDirectory = (packs.parent_path() / "GameData").string();
        if (!assets || !ReadFile(path, &data)) return 1;
        auto created = sandbox::CreatePhysicsSandbox(std::move(assets).Value(), options);
        if (!created) return 1;
        auto session = std::move(created).Value();
        auto state = session.LoadReplay({reinterpret_cast<const std::byte *>(data.data()), data.size()},
                {path.filename().string()});
        if (!state) return 1;
        const auto delay = std::stoll(argv[4]);
        if (delay) {
            auto inputs = session.ReadInputs();
            if (!inputs) return 1;
            // Keep the start inputs fixed while probing later edge timing.
            for (auto &event : inputs.Value()) {
                if (event.timeMs > 0) event.timeMs += delay;
            }
            if (!session.ReplaceInputs(std::move(inputs).Value())) return 1;
        }
        std::cout << std::setprecision(9);
        while (state) {
            const auto &s = state.Value();
            std::cout << s.timeMs << ' ' << s.car.position.x << ' ' << s.car.position.y << ' '
                      << s.car.position.z << ' ' << s.accelerate << ' ' << s.brake << ' ' << s.steering << '\n';
            if (s.timeMs >= s.durationMs) break;
            state = session.AdvanceTicks(1);
        }
        return state ? 0 : 1;
    }
    if (argc == 4 && std::string(argv[1]) == "--render-shadow-bounds") {
        if (!InspectRenderShadowBounds(argv[2], argv[3])) {
            std::cerr << "render shadow-bound inspection failed\n";
            return 1;
        }
        return 0;
    }
    if (argc == 5 && std::string(argv[1]) == "--shadow-items") {
        std::vector<std::uint8_t> bytes;
        ReplayFile replay;
        if (!ReadFile(argv[4], &bytes) ||
            ReadReplayBytes(bytes.data(), bytes.size(), &replay) !=
                    ReplayFileReadError::Success ||
            !InspectReplayShadowItems(argv[2], argv[3], replay)) {
            std::cerr << "shadow item inspection failed\n";
            return 1;
        }
        return 0;
    }
    if (argc < 2) {
        std::cerr << "usage: replay_inspect REPLAY...\n"
                  << "       replay_inspect --challenge CHALLENGE...\n"
                  << "       replay_inspect --compare-challenge REPLAY CHALLENGE\n"
                  << "       replay_inspect --surface-vertices PACKS REPLAY MATERIAL-SUBSTRING\n"
                  << "       replay_inspect --inputs REPLAY...\n"
                  << "       replay_inspect --ghost-samples REPLAY...\n"
                  << "       replay_inspect --pose-trace PACKS REPLAY INPUT_EDGE_DELAY_MS\n"
                  << "       replay_inspect --render-shadow-bounds PACKS REPLAY\n"
                  << "       replay_inspect --shadow-items PACKS PACK REPLAY\n";
        return 2;
    }
    const bool challenge = std::string(argv[1]) == "--challenge";
    const bool inputs = std::string(argv[1]) == "--inputs";
    const bool ghosts = std::string(argv[1]) == "--ghost-samples";
    // --media CHALLENGE...: the challenge's MediaTracker graph.
    const bool mediaGraph = std::string(argv[1]) == "--media";
    bool failed = false;
    for (int index = challenge || inputs || ghosts || mediaGraph ? 2 : 1; index < argc; ++index) {
        std::vector<std::uint8_t> bytes;
        ReplayFile replay;
        ReplayFileReadError error = ReplayFileReadError::FileReadFailed;
        if (ReadFile(argv[index], &bytes)) {
            error = challenge || mediaGraph ? ReadChallengeBytes(bytes.data(), bytes.size(), &replay)
                              : ReadReplayBytes(bytes.data(), bytes.size(), &replay);
        }
        std::cout << argv[index] << '\t';
        if (error != ReplayFileReadError::Success) {
            std::cout << "error=" << ReplayFileReadErrorName(error) << '\n';
            failed = true;
            continue;
        }
        std::cout << "environment="
                  << ReplayMapEnvironmentName(replay.MapEnvironment())
                  << '\t' << "mood="
                  << replay.MapInput().DecorationMood().Name()
                  << '\t' << "vehicle="
                  << ReplayVehicleModelName(replay.VehicleModel())
                  << '\t' << "map=" << replay.ChallengeMetadata().mapName
                  << '\t' << "author="
                  << replay.ChallengeMetadata().mapAuthor
                  << '\t' << "uid=" << replay.ChallengeMetadata().mapIdentifier.id
                  << '\t' << "duration="
                  << replay.InputTimeline().Metadata().durationMs
                  << '\n';
        if (mediaGraph) {
            const auto &media = replay.ChallengeMetadata().media;
            std::cout << "media status=" << static_cast<int>(media.status) << " intro=" << media.introClip
                      << " ingame=" << media.inGameGroup << " endrace=" << media.endRaceGroup << " issue=" << std::hex << media.issueChunk << "@" << std::dec << media.issueOffset << '\n';
            for (const auto &[id, node] : media.nodes) {
                std::cout << "node " << id << " class=" << std::hex << node.classId << std::dec << " name=" << node.name;
                if (node.timeRange) std::cout << " range=" << node.timeRange->start << ".." << node.timeRange->end;
                std::cout << " children=";
                for (const auto child : node.children) std::cout << child << ',';
                std::cout << " triggers=" << node.triggers.size();
                if (node.textColor) std::cout << " color=" << (*node.textColor)[0] << ',' << (*node.textColor)[1] << ',' << (*node.textColor)[2];
                std::cout << '\n';
                for (const auto &key : node.effectKeys)
                    std::cout << "  key t=" << key.time << " pos=" << key.x << ',' << key.y << " rot=" << key.rotation
                              << " scale=" << key.scaleX << ',' << key.scaleY << " opacity=" << key.opacity
                              << " depth=" << key.depth << " extra=" << key.extra[0] << ',' << key.extra[1] << ','
                              << key.extra[2] << ',' << key.extra[3] << '\n';
                for (std::size_t zone = 0u; zone < node.triggers.size(); ++zone) {
                    const auto &trigger = node.triggers[zone];
                    std::cout << "  trigger " << zone << " condition=" << trigger.condition << ':'
                              << trigger.conditionValue << " cells=";
                    for (const auto &cell : trigger.cells) std::cout << cell.x << ',' << cell.y << ',' << cell.z << ' ';
                    std::cout << '\n';
                }
            }
        }
        if (inputs) for (const auto &event : replay.InputTimeline().Events()) {
            std::cout << "input time=" << event.timeMs << " action=" << static_cast<unsigned>(event.action)
                      << " kind=" << static_cast<unsigned>(event.value.Kind())
                      << " active=" << event.value.IsActive()
                      << " analog=" << event.value.AnalogValue() << '\n';
        }
        if (ghosts) {
            const auto &trajectory = replay.GhostTrajectory();
            std::cout << std::setprecision(9);
            for (std::size_t sample = 0; sample < trajectory.SampleCount(); ++sample) {
                const auto &p = trajectory.PositionAt(sample);
                const auto &q = trajectory.RotationAt(sample);
                std::cout << "ghost " << sample * trajectory.FixedStepMs() << ' '
                          << p.x << ' ' << p.y << ' ' << p.z << ' '
                          << q.w << ' ' << q.x << ' ' << q.y << ' ' << q.z << '\n';
            }
        }
    }
    return failed ? 1 : 0;
}
