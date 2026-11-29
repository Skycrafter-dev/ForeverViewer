// The light-map bake pipeline around a stand-in kernel: input hash, cache
// reuse and invalidation, background job passes, constant levels.

#include "app/viewer/lightmap_bake_pipeline.h"
#include "app/viewer/native_lightmap_layout.h"
#include "format/materials/dxt1_compressor.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <thread>

namespace {

namespace fv = foreverviewer;
namespace sandbox = forevervalidator::experimental;

std::atomic<int> bakes{0};
std::atomic<bool> slowBake{false};

// Fills the atlas with the ambient sample count, so passes are told apart.
bool FakeBake(const sandbox::PhysicsSandboxRenderScene &scene,
              const fv::StandaloneLightMapBakeOptions &options,
              fv::StandaloneLightMapBakeResult *result, std::string *diagnostic) {
    ++bakes;
    while (slowBake.load()) {
        if (options.cancel != nullptr && options.cancel->load()) {
            *diagnostic = "cancelled";
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (options.progress) options.progress(1.0f);
    result->instanceMappings.assign(scene.instances.size(), {0.0f, 0.0f, 1.0f, 1.0f});
    result->rgbaPixels.assign(static_cast<std::size_t>(options.atlasSize) * options.atlasSize * 4u,
                              static_cast<std::uint8_t>(options.ambientSampleCount));
    result->coverageMask.assign(static_cast<std::size_t>(options.atlasSize) * options.atlasSize, 1u);
    result->backend = "fake";
    return true;
}

bool Fail(const char *message) {
    std::cerr << message << '\n';
    return false;
}

std::shared_ptr<sandbox::PhysicsSandboxRenderScene> Scene() {
    auto scene = std::make_shared<sandbox::PhysicsSandboxRenderScene>();
    sandbox::PhysicsSandboxRenderMesh mesh;
    mesh.vertices.resize(3u);
    mesh.vertices[1].position.x = 1.0f;
    mesh.vertices[2].position.z = 1.0f;
    mesh.indices = {0u, 1u, 2u};
    scene->meshes.push_back(mesh);
    scene->instances.resize(1u);
    return scene;
}

fv::StandaloneLightMapBakeOptions Options() {
    fv::StandaloneLightMapBakeOptions options;
    options.atlasSize = 64u;
    options.shadowMapSize = 64u;
    options.ambientSampleCount = 100u;
    options.ambientSamples.assign(100u, {0.0f, 1.0f, 0.0f});
    return options;
}

bool TestInputHash() {
    auto scene = Scene();
    const auto options = Options();
    const auto base = fv::LightMapBakeInputHash(*scene, options, "vk-1", 7u);
    auto scheduling = options;
    scheduling.threadCount = 3u;
    scheduling.gpuChunkMs = 2.0f;
    if (fv::LightMapBakeInputHash(*scene, scheduling, "vk-1", 7u) != base) {
        return Fail("scheduling options changed the input hash");
    }
    auto power = options;
    power.ambientPower = 0.5f;
    if (fv::LightMapBakeInputHash(*scene, power, "vk-1", 7u) == base ||
        fv::LightMapBakeInputHash(*scene, options, "vk-2", 7u) == base ||
        fv::LightMapBakeInputHash(*scene, options, "vk-1", 8u) == base) {
        return Fail("an option, backend or driver change kept the input hash");
    }
    scene->meshes[0].vertices[2].position.y = 0.25f;
    if (fv::LightMapBakeInputHash(*scene, options, "vk-1", 7u) == base) {
        return Fail("a moved vertex kept the input hash");
    }
    return true;
}

bool TestCache(const std::filesystem::path &root) {
    fv::LightMapBakeRequest request;
    request.scene = Scene();
    request.options = Options();
    request.bake = FakeBake;
    request.backend = "fake";
    request.cachePath = root / "entry.fvlm";
    bakes = 0;
    fv::LightMapBakeOutput first, second;
    std::string error;
    if (!fv::RunLightMapBake(request, &first, &error) || first.fromCache || bakes != 1 ||
        first.levels.size() != fv::NativeLightMapMipLevelCount(64u) || !first.final) {
        return Fail("first bake did not bake");
    }
    if (!fv::RunLightMapBake(request, &second, &error) || !second.fromCache || bakes != 1 ||
        second.levels != first.levels || second.instanceMappings != first.instanceMappings) {
        return Fail("second bake did not come from the cache unchanged");
    }
    request.options.directionalPower = 0.5f;
    if (!fv::RunLightMapBake(request, &second, &error) || second.fromCache || bakes != 2) {
        return Fail("a changed option reused the cache");
    }
    request.backend = "other";
    if (!fv::RunLightMapBake(request, &second, &error) || second.fromCache || bakes != 3) {
        return Fail("another backend reused the cache");
    }
    return true;
}

bool TestJob(const std::filesystem::path &root) {
    fv::LightMapBakeRequest request;
    request.scene = Scene();
    request.options = Options();
    request.bake = FakeBake;
    request.backend = "fake";
    request.cachePath = root / "job.fvlm";
    request.progressive = true;
    bakes = 0;
    {
        fv::LightMapBakeJob job(request);
        job.Wait();
        // The full pass replaced the coarse one before anything was taken.
        auto output = job.Take();
        if (!output || !output->final || output->fromCache || bakes != 2 || !job.Finished() ||
            job.Failed(nullptr)) {
            return Fail("progressive job did not deliver its full pass");
        }
    }
    {
        fv::LightMapBakeJob job(request);
        job.Wait();
        auto output = job.Take();
        if (!output || !output->fromCache || bakes != 2 || !job.Finished()) {
            return Fail("job did not take its light map from the cache");
        }
    }
    request.options.ambientPower = 0.25f;
    slowBake = true;
    std::chrono::steady_clock::time_point dropped;
    {
        fv::LightMapBakeJob job(request);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (job.Finished() || job.Take()) return Fail("a running job reported a result");
        dropped = std::chrono::steady_clock::now();
        // The bake stops at its next check of the cancel flag.
    }
    if (std::chrono::steady_clock::now() - dropped > std::chrono::milliseconds(50)) {
        return Fail("dropping a job waited for its whole bake");
    }
    slowBake = false;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    return true;
}

bool TestConstantLevels() {
    const auto levels = fv::ConstantLightMapLevels(8192u, {255u, 255u, 0u});
    if (levels.size() != 4u || levels[0].size() != 8192u / 4u * 8192u / 4u * 8u ||
        levels[3].size() != 1024u / 4u * 1024u / 4u * 8u || levels[0][0] != 0xe0u ||
        levels[0][1] != 0xffu) {
        return Fail("constant light-map levels are wrong");
    }
    return true;
}

bool TestCompressionChain() {
    constexpr std::uint32_t Size = 64u;
    std::vector<std::uint8_t> rgba(Size * Size * 4u);
    std::uint32_t state = 12345u;
    for (auto &value : rgba) {
        state = state * 1664525u + 1013904223u;
        value = static_cast<std::uint8_t>(state >> 24u);
    }
    const auto chain = DdsFormat::CompressDxt1D3dx9Chain(rgba.data(), rgba.size(), Size, Size, 4u);
    if (!chain || chain->size() != 4u) return Fail("compression chain failed");
    for (std::uint32_t level = 0u; level < 4u; ++level) {
        const auto single = DdsFormat::CompressDxt1D3dx9Mip(rgba.data(), rgba.size(), Size, Size, level);
        if (!single || *single != (*chain)[level]) return Fail("compression chain differs per level");
    }
    return true;
}

}  // namespace

int main() {
    const auto root = std::filesystem::temp_directory_path() /
            ("fv-bake-pipeline-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const bool passed = TestInputHash() && TestCache(root) && TestJob(root) && TestConstantLevels() &&
            TestCompressionChain();
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    std::cout << (passed ? "lightmap bake pipeline tests passed" : "FAILED") << '\n';
    return passed ? 0 : 1;
}
