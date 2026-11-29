#pragma once

// Everything around a light-map bake kernel: the cache (input hash,
// backend, entry), the coarse progressive pass, BC1 levels ready for upload,
// and a background job, so a scene can render at once and take its light
// map when the bake finishes.

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <forevervalidator/experimental/physics_sandbox.h>

#include "app/viewer/lightmap_bc1_gpu.h"
#include "app/viewer/standalone_lightmap_baker.h"

namespace foreverviewer {

using LightMapBakeFunction = bool (*)(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &,
        const StandaloneLightMapBakeOptions &, StandaloneLightMapBakeResult *,
        std::string *);

// A 64-bit digest of everything that shapes a bake's output: the options
// (but the ones that only schedule work: threads, device handles, cancel,
// progress, chunking), the scene's geometry, placement, lights and texture
// sizes, the backend and the driver version. Scene identity beyond that
// (pack contents) comes from the cache path the host names.
std::uint64_t LightMapBakeInputHash(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        const StandaloneLightMapBakeOptions &options,
        const std::string &backend, std::uint32_t driverVersion);

// The same bake with a fraction of the samples and a smaller shadow map:
// the first, quick pass of a progressive bake. Same atlas and mappings.
StandaloneLightMapBakeOptions CoarseLightMapBakeOptions(
        const StandaloneLightMapBakeOptions &full);

// A light map ready to upload: BC1 levels with GL row order (row 0 =
// bottom, the order the renderer's textures use), base level first.
struct LightMapBakeOutput {
    std::uint32_t atlasSize = 0u;
    bool packedAmbientDirectional = false;
    std::vector<std::array<float, 4u>> instanceMappings;
    std::vector<std::vector<std::uint8_t>> levels;
    // The same levels on the device, when a GPU encoder made them (background
    // bakes): the renderer copies them into its texture without an upload.
    std::shared_ptr<GpuBc1Levels> textureLevels;
    // False for a coarse pass that a full one will replace.
    bool final = false;
    bool fromCache = false;
    std::string backend;
    double bakeSeconds = 0.0;
    double compressSeconds = 0.0;
};

struct LightMapBakeRequest {
    forevervalidator::experimental::PhysicsSandboxRenderSceneHandle scene;
    StandaloneLightMapBakeOptions options;
    LightMapBakeFunction bake = nullptr;
    // The backend `bake` reports (StandaloneLightMapGpuBackend for the GPU
    // bake) and the device's driver version: both key the cache.
    std::string backend;
    std::uint32_t driverVersion = 0u;
    // Encodes the BC1 levels on this device (GpuBc1Encoder, same bytes as
    // the CPU encoder); nullptr (tests, tools) encodes on the CPU.
    vk::Device *encodeDevice = nullptr;
    // The queue it encodes on: the family of a GPU bake's atlas.
    vk::QueueKind encodeQueue = vk::QueueKind::Compute;
    // Empty: no cache.
    std::filesystem::path cachePath;
    // Bake a coarse pass first (background jobs only).
    bool progressive = false;
    // Never bake: a missing or stale cache entry fails the request
    // (FOREVERVIEWER_LIGHTMAP_NO_BAKE=1, timed runs).
    bool cacheOnly = false;
    // Optional PPM of the final atlas (FOREVERVIEWER_STANDALONE_LIGHTMAP_CAPTURE).
    std::filesystem::path capturePath;
};

// Sets the runtime bake on `device`: the bake function and its backend,
// the device fields of the options, the driver version and the encoder.
void UseRuntimeLightMapBake(vk::Device &device, LightMapBakeRequest *request);

// BC1 levels (native count, D3DX9 encoder) of a bake's RGBA atlas (or its
// GPU atlas), rows as baked; with `encoder` on its device (`texture`: also left there for
// the renderer's texture), else on the CPU.
bool CompressLightMapLevels(const StandaloneLightMapBakeResult &baked,
                            std::uint32_t atlasSize, GpuBc1Encoder *encoder,
                            std::vector<std::vector<std::uint8_t>> *levels,
                            std::string *error,
                            std::shared_ptr<GpuBc1Levels> *texture = nullptr);

// BC1 levels of one constant RGB value: what a scene shows before its bake.
std::vector<std::vector<std::uint8_t>> ConstantLightMapLevels(
        std::uint32_t atlasSize, std::array<std::uint8_t, 3u> rgb);

// Reads the cache, or bakes (full quality only), compresses and writes the
// cache: on the calling thread.
bool RunLightMapBake(const LightMapBakeRequest &request,
                     LightMapBakeOutput *output, std::string *error);

// What the cache holds for this request: "hit", "missing", "unreadable",
// "another backend", "stale (...)" or "no cache".
std::string ProbeLightMapCache(const LightMapBakeRequest &request);

// Tools: sees each RunLightMapBake request before it runs. A tap that
// returns false ends the request there (RunLightMapBake fails), so a tool
// can take a renderer's bake inputs without the renderer baking.
using LightMapBakeTap = std::function<bool(const LightMapBakeRequest &)>;
void SetLightMapBakeTap(LightMapBakeTap tap);

// The same on its own thread: a coarse pass (when asked and there is no
// cache entry) and then the full one. The frame thread takes each finished
// output once. Destroying the job cancels the bake and waits for it to stop
// (at its next chunk of work or submission).
class LightMapBakeJob {
public:
    explicit LightMapBakeJob(LightMapBakeRequest request);
    ~LightMapBakeJob();
    LightMapBakeJob(const LightMapBakeJob &) = delete;
    LightMapBakeJob &operator=(const LightMapBakeJob &) = delete;

    // The newest output not taken yet (a coarse one is skipped when the full
    // one is already there).
    std::optional<LightMapBakeOutput> Take();
    // True once the full output was taken or the bake failed.
    bool Finished() const;
    bool Failed(std::string *error) const;
    // Fraction of the current pass, 0..1.
    float Progress() const;
    void Cancel();
    // Blocks until the thread ends (tests and tools).
    void Wait();

    struct State;

private:
    std::shared_ptr<State> state_;
    std::thread thread_;
};

}  // namespace foreverviewer
