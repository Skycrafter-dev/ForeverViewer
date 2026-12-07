// Loads maps through the scene loader and prints what it built, with a hash of
// the meshes and textures, so the native and WebAssembly builds can be
// compared byte for byte: fv-scene-probe PACKS GAME_DATA MAP.Challenge.Gbx...
#include <forevervalidator/native.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "scene/map_scene_loader.h"

namespace fv = forevervalidator;
namespace sandbox = forevervalidator::experimental;

namespace {

struct Hash {
    std::uint64_t h = 1469598103934665603ull;  // FNV-1a
    void Add(const void *data, std::size_t size) {
        const auto *p = static_cast<const unsigned char *>(data);
        for (std::size_t i = 0; i < size; ++i) h = (h ^ p[i]) * 1099511628211ull;
    }
    template <class T> void AddVector(const std::vector<T> &v) {
        const std::uint64_t n = v.size();
        Add(&n, sizeof n);
        if (!v.empty()) Add(v.data(), v.size() * sizeof(T));
    }
};

std::vector<std::byte> ReadFile(const char *path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::byte> out(bytes.size());
    if (!bytes.empty()) std::memcpy(out.data(), bytes.data(), bytes.size());
    return out;
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s PACKS GAME_DATA MAP.Challenge.Gbx...\n", argv[0]);
        return 2;
    }
    auto source = fv::OpenInstalledPackDirectory(argv[1]);
    if (!source) {
        std::fprintf(stderr, "packs: %s\n", source.Error().diagnostic.c_str());
        return 2;
    }
    sandbox::PhysicsSandboxOptions options;
    options.gameDataDirectory = argv[2];
    options.timelineMode = sandbox::PhysicsSandboxTimelineMode::Canonical;
    options.simulationHorizonMs = 1000u;
    const auto created = std::chrono::steady_clock::now();
    auto loader = sandbox::MapSceneLoader::Create(std::move(source).Value(), options);
    if (!loader) {
        std::fprintf(stderr, "loader failed\n");
        return 2;
    }
    std::printf("loader %.0f ms\n",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - created).count());
    int failures = 0;
    for (int i = 3; i < argc; ++i) {
        const auto bytes = ReadFile(argv[i]);
        const auto start = std::chrono::steady_clock::now();
        auto map = loader.Value().LoadMap(fv::ByteView{bytes.data(), bytes.size()}, fv::ReplayIdentity{argv[i]});
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (!map) {
            std::printf("%s: FAILED\n", argv[i]);
            ++failures;
            continue;
        }
        const auto &view = map.Value();
        const auto &scene = *view.renderScene;
        Hash meshes, textures;
        std::size_t vertices = 0, indices = 0, texels = 0;
        for (const auto &mesh : scene.meshes) {
            meshes.AddVector(mesh.vertices);
            meshes.AddVector(mesh.indices);
            vertices += mesh.vertices.size();
            indices += mesh.indices.size();
        }
        for (const auto &texture : scene.textures) {
            textures.AddVector(texture.rgbaPixels);
            texels += texture.rgbaPixels.size() / 4;
            for (const auto &level : texture.mipLevels) textures.AddVector(level.rgbaPixels);
        }
        std::printf("%s: '%s' by '%s' mood '%s' | meshes %zu (%zu verts, %zu idx) textures %zu (%zu texels) "
                    "materials %zu instances %zu lights %zu | collision %zu cps %zu | start %d (%.3f %.3f %.3f) | "
                    "mesh %016llx tex %016llx | %.0f ms\n",
                    argv[i], view.mapName.c_str(), view.mapAuthor.c_str(), view.mapMood.c_str(), scene.meshes.size(),
                    vertices, indices, scene.textures.size(), texels, scene.materials.size(), scene.instances.size(),
                    scene.lights.size(), view.collisionTriangles.size(), view.checkpointTriggers.size(),
                    view.hasStart ? 1 : 0, view.startPosition.x, view.startPosition.y, view.startPosition.z,
                    static_cast<unsigned long long>(meshes.h), static_cast<unsigned long long>(textures.h), ms);
    }
    return failures ? 1 : 0;
}
