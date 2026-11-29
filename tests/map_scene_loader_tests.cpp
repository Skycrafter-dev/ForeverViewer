// The map scene loader builds the same render scene as the physics sandbox,
// for an installed map and for a caller-authored scene.
//   foreverviewer-map-scene-tests PACKS_DIR GAME_DATA_DIR MAP.Challenge.Gbx...
#include <forevervalidator/experimental/physics_sandbox.h>
#include <forevervalidator/native.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <type_traits>
#include <vector>

#include "engine/physics/dynamics/hms_item.h"
#include "scene/map_scene_loader.h"
#include "scene/static_render_scene.h"

namespace fv = forevervalidator;
namespace sandbox = forevervalidator::experimental;

namespace {

class Digest {
public:
    void Bytes(const void *data, std::size_t size) {
        const auto *bytes = static_cast<const unsigned char *>(data);
        for (std::size_t i = 0; i < size; ++i) {
            hash_ = (hash_ ^ bytes[i]) * 0x100000001b3ull;
        }
    }
    template <typename T> void Value(const T &value) {
        static_assert(std::is_trivially_copyable_v<T>);
        Bytes(&value, sizeof value);
    }
    template <typename T> void Values(const std::vector<T> &values) {
        static_assert(std::is_trivially_copyable_v<T>);
        Value(values.size());
        if (!values.empty()) Bytes(values.data(), values.size() * sizeof(T));
    }
    void Text(const std::string &text) {
        Value(text.size());
        Bytes(text.data(), text.size());
    }
    std::uint64_t Get() const { return hash_; }

private:
    std::uint64_t hash_ = 0xcbf29ce484222325ull;
};

// Field by field digests of the parts a renderer uploads; equal digests
// with equal names mean equal scenes for these parts.
std::vector<std::pair<std::string, std::uint64_t>> SceneDigests(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    std::vector<std::pair<std::string, std::uint64_t>> out;
    Digest meshes;
    for (const auto &mesh : scene.meshes) {
        meshes.Value(mesh.id);
        meshes.Values(mesh.vertices);
        meshes.Values(mesh.indices);
        meshes.Value(mesh.subsets.size());
        meshes.Value(mesh.boundsMin);
        meshes.Value(mesh.boundsMax);
        meshes.Value(mesh.subVisualCount);
        meshes.Value(mesh.nativeVisualSplits.size());
    }
    out.emplace_back("meshes", meshes.Get());
    Digest textures;
    for (const auto &texture : scene.textures) {
        textures.Value(texture.id);
        textures.Text(texture.sourcePath);
        textures.Value(texture.width);
        textures.Value(texture.height);
        textures.Values(texture.rgbaPixels);
        textures.Value(texture.mipLevels.size());
        for (const auto &level : texture.mipLevels) {
            textures.Values(level.rgbaPixels);
        }
    }
    out.emplace_back("textures", textures.Get());
    Digest materials;
    for (const auto &material : scene.materials) {
        materials.Value(material.id);
        materials.Text(material.sourcePath);
        materials.Text(material.shaderPath);
        materials.Value(material.bitmaps.size());
        materials.Value(material.shaderPasses.size());
        materials.Value(material.shaderFlags);
        materials.Value(material.genericMaterialValues);
        materials.Value(material.transparent);
        materials.Value(material.nightVariant != nullptr);
    }
    out.emplace_back("materials", materials.Get());
    Digest instances;
    for (const auto &instance : scene.instances) {
        instances.Value(instance.id);
        instances.Value(instance.corpusIdentity);
        instances.Value(instance.meshIndex);
        instances.Value(instance.materialIndex);
        instances.Value(instance.worldTransform);
        instances.Value(instance.purpose);
        instances.Value(instance.renderLayer);
        instances.Value(instance.lodLevel);
        instances.Value(instance.mipBindings.size());
    }
    out.emplace_back("instances", instances.Get());
    Digest counts;
    for (std::size_t count :
         {scene.vpackerObjects.size(), scene.vpackerHistory.size(),
          scene.vpackerLightHistory.size(), scene.vehicleCorpusShapes.size(),
          scene.mipSelectors.size(), scene.highMipBranches.size(),
          scene.vehicleVisualArms.size(), scene.vehicleVisualQualities.size(),
          scene.preLightCorpuses.size(), scene.worldShadowCorpuses.size(),
          scene.lights.size(), scene.diagnostics.size(),
          scene.vehicleParticleMaterialGroups.size(),
          scene.vehicleParticleEmitters.size(),
          scene.vehicleParticleModels.size()}) {
        counts.Value(count);
    }
    out.emplace_back("counts", counts.Get());
    Digest scalars;
    scalars.Value(scene.vpackerBoundsMin);
    scalars.Value(scene.vpackerBoundsMax);
    scalars.Value(scene.vpackerLevelX);
    scalars.Value(scene.vpackerLevelY);
    scalars.Value(scene.vpackerLevelZ);
    scalars.Value(scene.hasVpackerBounds);
    scalars.Value(scene.hasVpackerLightHistory);
    scalars.Value(scene.hasNativeShadowCasterInputs);
    scalars.Value(scene.fog.has_value());
    scalars.Value(scene.ambient.has_value());
    scalars.Text(scene.decorationPackName);
    scalars.Value(scene.collectionPrelightMode);
    scalars.Value(scene.collectionShadowReceiverMode);
    scalars.Value(scene.directionalLight.has_value());
    scalars.Value(scene.collectionPrelightRange);
    scalars.Value(scene.nightLightsEnabled);
    scalars.Value(scene.water.has_value());
    out.emplace_back("scalars", scalars.Get());
    return out;
}

bool Same(const char *what, const sandbox::PhysicsSandboxRenderScene &a,
          const sandbox::PhysicsSandboxRenderScene &b) {
    const auto da = SceneDigests(a);
    const auto db = SceneDigests(b);
    bool same = true;
    for (std::size_t i = 0; i < da.size(); ++i) {
        if (da[i].second != db[i].second) {
            std::printf("FAIL %s: %s differ\n", what, da[i].first.c_str());
            same = false;
        }
    }
    if (same) {
        std::printf("ok   %s: %zu meshes, %zu textures, %zu instances\n", what,
                    a.meshes.size(), a.textures.size(), a.instances.size());
    }
    return same;
}

fv::AssetSource Assets(const char *packs) {
    auto source = fv::OpenInstalledPackDirectory(packs);
    if (!source) {
        std::fprintf(stderr, "packs: %s\n", source.Error().diagnostic.c_str());
        std::exit(2);
    }
    return std::move(source).Value();
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s PACKS GAME_DATA [MAP.Challenge.Gbx...]\n",
                     argv[0]);
        return 2;
    }
    sandbox::PhysicsSandboxOptions options;
    options.gameDataDirectory = argv[2];
    options.timelineMode = sandbox::PhysicsSandboxTimelineMode::Canonical;
    options.simulationHorizonMs = 1000u;
    auto loader = sandbox::MapSceneLoader::Create(Assets(argv[1]), options);
    auto reference = sandbox::CreatePhysicsSandbox(Assets(argv[1]), options);
    if (!loader || !reference) {
        std::fprintf(stderr, "setup failed\n");
        return 2;
    }
    int failures = 0;

    {
        CHmsItem item;
        item.ApplyBlockMobilDefaults();
        const CHmsItem::Properties &a = item.GetProperties();
        const CHmsItem::Properties b = BlockMobilDefaultItemProperties();
        const bool same =
                a.contactInterest == b.contactInterest &&
                a.collisionGroup == b.collisionGroup &&
                a.dynamicType == b.dynamicType && a.active == b.active &&
                a.collisionStatic == b.collisionStatic &&
                a.kinematicOnly == b.kinematicOnly &&
                a.forcePointDynamicCollisionResponse ==
                        b.forcePointDynamicCollisionResponse &&
                a.visionStatic == b.visionStatic &&
                a.background == b.background && a.zombie == b.zombie &&
                a.occluderForLightMap == b.occluderForLightMap &&
                a.shadowTexCastedEnabled == b.shadowTexCastedEnabled &&
                a.shadowFakeEnabled == b.shadowFakeEnabled &&
                a.lightLensFlareEnabled == b.lightLensFlareEnabled &&
                a.lightEmitter == b.lightEmitter &&
                a.visibleId == b.visibleId &&
                a.shadowTexCastedCount == b.shadowTexCastedCount &&
                a.shadowCasterGroupMask == b.shadowCasterGroupMask &&
                a.shadowReceiverGroupMask == b.shadowReceiverGroupMask;
        std::printf("%s block mobil default properties\n",
                    same ? "ok  " : "FAIL");
        failures += !same;
    }

    sandbox::PhysicsSandboxAuthoredScene authored;
    authored.name = "two roads";
    authored.decoration = false;
    authored.blocks.push_back({"StadiumRoadMain", 16u, 1u, 16u, 0u, 0u, false});
    authored.blocks.push_back({"StadiumRoadMain", 16u, 1u, 17u, 0u, 0u, false});
    {
        auto expected = reference.Value().LoadAuthoredScene(authored);
        auto actual = loader.Value().LoadAuthored(authored);
        if (!expected || !actual) {
            std::printf("FAIL authored: load (%s / %s)\n",
                        expected ? "" : expected.Error().diagnostic.c_str(),
                        actual ? "" : actual.Error().diagnostic.c_str());
            ++failures;
        } else {
            auto scene = reference.Value().TakeRenderScene();
            const auto state = sandbox::RestingStateView(actual.Value());
            failures += !Same("authored", *scene.Value(),
                              *actual.Value().renderScene);
            if (state.mapMood != expected.Value().mapMood ||
                state.car.wheelVisuals[0].suspensionOffsetY !=
                        expected.Value().car.wheelVisuals[0].suspensionOffsetY) {
                std::printf("FAIL authored: resting state differs\n");
                ++failures;
            }
        }
    }
    for (int i = 3; i < argc; ++i) {
        std::ifstream file(argv[i], std::ios::binary);
        std::vector<char> bytes((std::istreambuf_iterator<char>(file)),
                                std::istreambuf_iterator<char>());
        const fv::ByteView view{reinterpret_cast<const std::byte *>(bytes.data()),
                                bytes.size()};
        const fv::ReplayIdentity identity{argv[i]};
        auto expected = reference.Value().LoadScenario(view, identity);
        auto actual = loader.Value().LoadMap(view, identity);
        if (!expected || !actual) {
            std::printf("FAIL %s: load (%s / %s)\n", argv[i],
                        expected ? "" : expected.Error().diagnostic.c_str(),
                        actual ? "" : actual.Error().diagnostic.c_str());
            ++failures;
            continue;
        }
        auto scene = reference.Value().TakeRenderScene();
        auto collision = reference.Value().ReadScene();
        failures += !Same(argv[i], *scene.Value(), *actual.Value().renderScene);
        const auto resting = sandbox::RestingStateView(actual.Value());
        const auto &car = expected.Value().car;
        if (resting.car.position.x != car.position.x ||
            resting.car.position.y != car.position.y ||
            resting.car.position.z != car.position.z ||
            resting.car.rotationX != car.rotationX ||
            resting.car.rotationY != car.rotationY ||
            resting.car.rotationZ != car.rotationZ ||
            resting.car.rotationW != car.rotationW ||
            resting.mapAuthor != expected.Value().mapAuthor ||
            resting.mapName != expected.Value().mapName) {
            std::printf("FAIL %s: start pose or names differ "
                        "(%g %g %g / %g %g %g)\n", argv[i],
                        resting.car.position.x, resting.car.position.y,
                        resting.car.position.z, car.position.x,
                        car.position.y, car.position.z);
            ++failures;
        }
        if (expected.Value().mapMood != actual.Value().mapMood ||
            collision.Value().collisionTriangles.size() !=
                    actual.Value().collisionTriangles.size() ||
            collision.Value().checkpointTriggers.size() !=
                    actual.Value().checkpointTriggers.size()) {
            std::printf("FAIL %s: mood or collision differs\n", argv[i]);
            ++failures;
        }
    }
    std::printf("%s\n", failures == 0 ? "PASS" : "FAILED");
    return failures == 0 ? 0 : 1;
}
