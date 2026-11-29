#include "app/viewer/lightmap_bake_pipeline.h"
#include "format/materials/encoded_texture.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>

#include "app/viewer/lightmap_bc1_gpu.h"
#include "app/viewer/native_dxt_texture.h"
#include "app/viewer/native_lightmap_layout.h"
#include "app/viewer/standalone_lightmap_cache.h"
#include "app/vk/device.h"
#include "format/materials/dxt1_compressor.h"

namespace foreverviewer {

namespace {

namespace sandbox = forevervalidator::experimental;
using Clock = std::chrono::steady_clock;

// 64-bit words mixed by multiply and shift: several GB/s, so hashing a
// scene's geometry costs milliseconds, on the job's thread.
class Digest {
public:
    void U64(std::uint64_t value) {
        hash_ ^= value + 0x9e3779b97f4a7c15ull + (hash_ << 6u) + (hash_ >> 2u);
        hash_ *= 0xff51afd7ed558ccdull;
        hash_ ^= hash_ >> 32u;
    }
    void F32(float value) {
        std::uint32_t bits;
        std::memcpy(&bits, &value, sizeof bits);
        U64(bits);
    }
    void Bytes(const void *data, std::size_t size) {
        U64(size);
        const auto *bytes = static_cast<const unsigned char *>(data);
        std::size_t offset = 0u;
        for (; offset + 8u <= size; offset += 8u) {
            std::uint64_t word;
            std::memcpy(&word, bytes + offset, sizeof word);
            U64(word);
        }
        std::uint64_t tail = 0u;
        std::memcpy(&tail, bytes + offset, size - offset);
        U64(tail);
    }
    void Text(const std::string &text) { Bytes(text.data(), text.size()); }
    // Every 61st word and the last: a changed image of the same size (a
    // skin or mod) still changes the digest, at a sixtieth of the cost.
    // Sampled() of the texels an encoded scene image decodes to (level 0:
    // the base), decoding only the sampled words.
    void SampledEncoded(const sandbox::PhysicsSandboxRenderTexture &texture, std::size_t level,
                        std::uint32_t width, std::uint32_t height, std::optional<TgaFormat::RgbaImage> *tga) {
        const auto kind = static_cast<EncodedTexture::Kind>(texture.encodedKind);
        const auto &file = *texture.encoded;
        const std::size_t size = std::size_t(width) * height * 4u;
        U64(size);
        // A DDS layout is parsed once per level, not per sampled word.
        std::optional<EncodedTexture::Detail::DdsLayout> dds;
        if (kind != EncodedTexture::Kind::Tga) dds = EncodedTexture::Detail::Dds(file.data(), file.size());
        const auto decode = [&](std::size_t offset, std::size_t count, std::uint8_t *value) {
            if (kind == EncodedTexture::Kind::Tga) {
                EncodedTexture::DecodedBytes(kind, file.data(), file.size(), level, offset, count, value, tga);
            } else if (dds) {
                EncodedTexture::DecodedDdsBytes(*dds, file.data(), level, offset, count, value);
            }
        };
        const std::size_t words = size / 8u;
        for (std::size_t word = 0u; word < words; word += 61u) {
            std::uint8_t value[8]{};
            decode(word * 8u, 8u, value);
            std::uint64_t packed;
            std::memcpy(&packed, value, sizeof packed);
            U64(packed);
        }
        std::uint64_t tail = 0u;
        if (size != 0u) {
            std::uint8_t value[8]{};
            const std::size_t count = std::min<std::size_t>(8u, size);
            decode(size - count, count, value);
            std::memcpy(&tail, value, count);
        }
        U64(tail);
    }
    void Sampled(const std::vector<std::uint8_t> &bytes) {
        U64(bytes.size());
        const std::size_t words = bytes.size() / 8u;
        for (std::size_t word = 0u; word < words; word += 61u) {
            std::uint64_t value;
            std::memcpy(&value, bytes.data() + word * 8u, sizeof value);
            U64(value);
        }
        std::uint64_t tail = 0u;
        if (!bytes.empty()) std::memcpy(&tail, bytes.data() + bytes.size() - std::min<std::size_t>(8u, bytes.size()),
                                        std::min<std::size_t>(8u, bytes.size()));
        U64(tail);
    }
    template <typename T>
    void Floats(const std::vector<T> &values) {
        static_assert(std::is_trivially_copyable_v<T>);
        Bytes(values.data(), values.size() * sizeof(T));
    }
    template <std::size_t N>
    void Floats(const std::array<float, N> &values) {
        for (const float value : values) F32(value);
    }
    void Vec(const forevervalidator::Vector3 &value) {
        F32(value.x);
        F32(value.y);
        F32(value.z);
    }
    void Transform(const sandbox::PhysicsSandboxTransform &value) {
        Vec(value.basisX);
        Vec(value.basisY);
        Vec(value.basisZ);
        Vec(value.translation);
    }
    std::uint64_t Value() const { return hash_; }

private:
    std::uint64_t hash_ = 0x6c62272e07bb0142ull;
};

// Every vertex member is a float: the vertex array hashes as bytes.
static_assert(sizeof(sandbox::PhysicsSandboxRenderVertex) % sizeof(float) == 0u &&
              std::is_trivially_copyable_v<sandbox::PhysicsSandboxRenderVertex>);

void SetError(std::string *error, std::string text) {
    if (error != nullptr) *error = std::move(text);
}

double Since(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

// Evenly spaced picks of `count` out of `samples` (order kept).
std::vector<std::array<float, 3u>> Thin(
        const std::vector<std::array<float, 3u>> &samples, std::size_t count) {
    if (samples.size() <= count || count == 0u) return samples;
    std::vector<std::array<float, 3u>> thinned;
    thinned.reserve(count);
    for (std::size_t index = 0u; index < count; ++index) {
        thinned.push_back(samples[index * samples.size() / count]);
    }
    return thinned;
}

bool ReadCache(const LightMapBakeRequest &request, std::uint64_t inputHash,
               LightMapBakeOutput *output, std::string *state = nullptr) {
    const auto say = [&](const char *text) {
        if (state != nullptr) *state = text;
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr, "light-map cache %s: %s\n", request.cachePath.string().c_str(), text);
        }
    };
    if (request.cachePath.empty()) {
        if (state != nullptr) *state = "no cache";
        return false;
    }
    StandaloneLightMapCacheEntry entry;
    if (!ReadStandaloneLightMapCache(request.cachePath, &entry)) {
        say(std::filesystem::exists(request.cachePath) ? "unreadable" : "missing");
        return false;
    }
    if (entry.backend != request.backend) {
        say("another backend");
        return false;
    }
    if (entry.inputHash != inputHash) {
        say("stale (inputs changed)");
        return false;
    }
    if (entry.atlasSize != request.options.atlasSize ||
        entry.packedAmbientDirectional != request.options.ambientDirectionalAsRedGreen ||
        entry.instanceMappings.size() != request.scene->instances.size()) {
        say("stale (atlas, encoding or instances differ)");
        return false;
    }
    for (std::size_t level = 0u; level < entry.levels.size(); ++level) {
        const std::size_t blocks = std::max<std::size_t>((entry.atlasSize >> level) / 4u, 1u);
        if (entry.levels[level].size() != blocks * blocks * 8u) {
            say("unreadable (level sizes)");
            return false;
        }
    }
    say("hit");
    output->atlasSize = entry.atlasSize;
    output->packedAmbientDirectional = entry.packedAmbientDirectional;
    output->instanceMappings = std::move(entry.instanceMappings);
    output->levels = std::move(entry.levels);
    output->final = true;
    output->fromCache = true;
    output->backend = std::move(entry.backend);
    return true;
}

// One pass: bake, compress, and (for a full pass) capture and cache.
// How a pass encodes: with the encoder (made on first use) when the
// request has an encode device, leaving the levels on the device too when
// asked.
struct DeviceUse {
    std::unique_ptr<GpuBc1Encoder> *encoder = nullptr;
    bool keepOnDevice = false;
};

bool BakePass(const LightMapBakeRequest &request,
              const StandaloneLightMapBakeOptions &options, bool final,
              std::uint64_t inputHash, const DeviceUse &device,
              LightMapBakeOutput *output, std::string *error) {
    if (request.bake == nullptr || !request.scene) {
        SetError(error, "light-map bake request has no bake or scene");
        return false;
    }
    StandaloneLightMapBakeResult baked;
    const auto bakeStart = Clock::now();
    std::string diagnostic;
    // A GPU bake hands its atlas to the encoder on the device (no readback)
    // unless the atlas is wanted on the CPU (a capture).
    StandaloneLightMapBakeOptions bakeOptions = options;
    bakeOptions.keepAtlasOnGpu = request.encodeDevice != nullptr && device.encoder != nullptr &&
            options.device != nullptr && !(final && !request.capturePath.empty());
    if (!request.bake(*request.scene, bakeOptions, &baked, &diagnostic)) {
        SetError(error, diagnostic.empty() ? "light-map bake failed" : diagnostic);
        return false;
    }
    output->bakeSeconds = Since(bakeStart);
    if (final && !request.capturePath.empty()) {
        std::string captureError;
        if (!WriteStandaloneLightMapPpm(request.capturePath, baked,
                                        options.atlasSize, &captureError)) {
            SetError(error, "light-map capture failed: " + captureError);
            return false;
        }
    }
    GpuBc1Encoder *encoder = nullptr;
    if (request.encodeDevice != nullptr && device.encoder != nullptr) {
        if (!*device.encoder) {
            std::string encoderError;
            *device.encoder = GpuBc1Encoder::Create(*request.encodeDevice, &encoderError, request.encodeQueue);
            if (!*device.encoder) {
                SetError(error, "light-map BC1 encoder: " + encoderError);
                return false;
            }
        }
        encoder = device.encoder->get();
    }
    const auto compressStart = Clock::now();
    std::vector<std::vector<std::uint8_t>> levels;
    if (!CompressLightMapLevels(baked, options.atlasSize, encoder, &levels, error,
                                device.keepOnDevice && encoder != nullptr ? &output->textureLevels : nullptr)) {
        return false;
    }
    output->compressSeconds = Since(compressStart);
    output->atlasSize = options.atlasSize;
    output->packedAmbientDirectional = options.ambientDirectionalAsRedGreen;
    output->instanceMappings = std::move(baked.instanceMappings);
    output->final = final;
    output->fromCache = false;
    output->backend = baked.backend.empty() ? request.backend : baked.backend;
    if (final && !request.cachePath.empty()) {
        StandaloneLightMapCacheEntry entry;
        entry.atlasSize = options.atlasSize;
        entry.packedAmbientDirectional = options.ambientDirectionalAsRedGreen;
        entry.inputHash = inputHash;
        entry.backend = request.backend;
        entry.instanceMappings = output->instanceMappings;
        entry.levels = levels;
        // A failed write only costs the next load a fresh bake.
        static_cast<void>(WriteStandaloneLightMapCache(request.cachePath, entry));
    }
    // The cache keeps the bake's rows; the renderer's textures are GL order.
    for (std::size_t level = 0u; level < levels.size(); ++level) {
        const auto size = std::max(options.atlasSize >> level, 1u);
        if (!NativeDxtFlipVertical(&levels[level], size, size, 0x31545844u)) {
            SetError(error, "light-map row conversion failed");
            return false;
        }
    }
    output->levels = std::move(levels);
    return true;
}

bool FlipCachedLevels(LightMapBakeOutput *output, std::string *error) {
    for (std::size_t level = 0u; level < output->levels.size(); ++level) {
        const auto size = std::max(output->atlasSize >> level, 1u);
        if (!NativeDxtFlipVertical(&output->levels[level], size, size, 0x31545844u)) {
            SetError(error, "light-map row conversion failed");
            return false;
        }
    }
    return true;
}

}  // namespace

std::uint64_t LightMapBakeInputHash(const sandbox::PhysicsSandboxRenderScene &scene,
                                    const StandaloneLightMapBakeOptions &options,
                                    const std::string &backend,
                                    std::uint32_t driverVersion) {
    Digest digest;
    digest.U64(StandaloneLightMapCacheVersion);
    digest.Text(backend);
    digest.U64(driverVersion);
    // Options that shape the output. threadCount, device, queue, cancel,
    // progress and gpuChunkMs only schedule the work.
    digest.U64(options.atlasSize);
    digest.U64(options.lightMapCompute);
    digest.U64(options.shadowMapSize);
    digest.Floats(options.sunDirection);
    digest.Floats(options.directionalColor);
    digest.U64(options.ambientDirectionalAsRedGreen ? 1u : 0u);
    for (const auto &face : options.rgbAmbientCubeFaces) {
        digest.U64(face.size());
        for (const auto &level : face) {
            digest.U64(level.width);
            digest.U64(level.height);
            digest.Bytes(level.rgbaPixels.data(), level.rgbaPixels.size());
        }
    }
    digest.U64(options.ambientSampleCount);
    digest.Floats(options.ambientSamples);
    digest.U64(options.directionalSampleCount);
    digest.U64(options.pointLightSampleCount);
    digest.F32(options.directionalHalfAngleDegrees);
    digest.U64(options.directionalSphereMaximumCount);
    digest.Floats(options.directionalSphereSamples);
    digest.F32(options.ambientPower);
    digest.F32(options.directionalPower);
    digest.U64(options.gutterTexelCount);
    digest.F32(options.shadowExtentScale);

    digest.U64(scene.meshes.size());
    for (const auto &mesh : scene.meshes) {
        digest.Floats(mesh.vertices);
        digest.Floats(mesh.indices);
    }
    digest.U64(scene.instances.size());
    for (const auto &instance : scene.instances) {
        digest.U64(instance.meshIndex);
        digest.U64(instance.materialIndex);
        digest.U64(instance.corpusIdentity);
        digest.U64(instance.lodLevel);
        digest.U64((instance.visible ? 1u : 0u) | (instance.castsShadows ? 2u : 0u));
        digest.Transform(instance.worldTransform);
        digest.U64(instance.mipBindings.size());
        for (const auto &binding : instance.mipBindings) {
            digest.U64((static_cast<std::uint64_t>(binding.selectorIndex) << 32u) | binding.level);
        }
    }
    digest.U64(scene.materials.size());
    for (const auto &material : scene.materials) {
        digest.Text(material.sourcePath);
        digest.Text(material.shaderPath);
    }
    digest.U64(scene.textures.size());
    for (const auto &texture : scene.textures) {
        digest.U64(texture.width);
        digest.U64(texture.height);
        digest.Text(texture.sourcePath);
        if (texture.encoded != nullptr) {
            // The same digest as of the decoded texels.
            std::optional<TgaFormat::RgbaImage> tga;
            digest.SampledEncoded(texture, 0u, texture.width, texture.height, &tga);
            digest.U64(texture.mipLevels.size());
            for (std::size_t level = 0u; level < texture.mipLevels.size(); ++level) {
                digest.SampledEncoded(texture, level, texture.mipLevels[level].width, texture.mipLevels[level].height,
                                      &tga);
            }
        } else {
            digest.Sampled(texture.rgbaPixels);
            digest.U64(texture.mipLevels.size());
            for (const auto &level : texture.mipLevels) digest.Sampled(level.rgbaPixels);
        }
    }
    digest.U64(scene.lights.size());
    for (const auto &light : scene.lights) {
        digest.U64(static_cast<std::uint64_t>(light.type));
        digest.Vec(light.position);
        digest.Vec(light.direction);
        digest.Transform(light.worldTransform);
        digest.Vec(light.color);
        digest.Vec(light.shadowColor);
        digest.U64(light.flags);
        digest.F32(light.radius);
        digest.F32(light.shadowRadius);
        digest.F32(light.innerCosine);
        digest.F32(light.outerCosine);
        digest.F32(light.intensity);
        digest.F32(light.shadowIntensity);
    }
    digest.U64(scene.preLightCorpuses.size());
    for (const auto &corpus : scene.preLightCorpuses) {
        digest.U64(corpus.identity);
        digest.U64(corpus.lightMapBlockCount);
        digest.Vec(corpus.boundsMin);
        digest.Vec(corpus.boundsMax);
    }
    digest.U64(scene.worldShadowCorpuses.size());
    for (const auto &corpus : scene.worldShadowCorpuses) {
        digest.U64(corpus.identity);
        digest.Transform(corpus.worldTransform);
    }
    digest.U64(scene.vpackerObjects.size());
    for (const auto &object : scene.vpackerObjects) {
        digest.Vec(object.boundsMin);
        digest.Vec(object.boundsMax);
        digest.U64(object.shaderVisibleId);
        digest.U64(object.sourceInstanceIndex);
        digest.U64(object.packingShaderIndex);
    }
    digest.U64(scene.vpackerHistory.size());
    digest.U64(scene.mipSelectors.size());
    digest.U64(scene.collectionPrelightMode);
    digest.U64(scene.collectionShadowReceiverMode);
    digest.F32(scene.collectionPrelightRange[0]);
    digest.F32(scene.collectionPrelightRange[1]);
    digest.U64(scene.nightLightsEnabled ? 1u : 0u);
    return digest.Value();
}

StandaloneLightMapBakeOptions CoarseLightMapBakeOptions(
        const StandaloneLightMapBakeOptions &full) {
    StandaloneLightMapBakeOptions coarse = full;
    // About an eighth of the samples, and shadow maps a quarter as wide.
    coarse.ambientSamples = Thin(full.ambientSamples, 16u);
    coarse.ambientSampleCount = std::min(full.ambientSampleCount, 16u);
    coarse.directionalSampleCount = std::min(full.directionalSampleCount, 4u);
    coarse.pointLightSampleCount = std::min(full.pointLightSampleCount, 4u);
    if (!full.directionalSphereSamples.empty()) {
        const std::size_t keep = std::max<std::size_t>(
                full.directionalSphereSamples.size() / 8u, 1u);
        coarse.directionalSphereSamples = Thin(full.directionalSphereSamples, keep);
        coarse.directionalSphereMaximumCount = std::max(
                full.directionalSphereMaximumCount / 8u, 1u);
    }
    coarse.shadowMapSize = std::max(full.shadowMapSize / 4u, 256u);
    coarse.shadowMapSize -= coarse.shadowMapSize % 4u;
    return coarse;
}

void UseRuntimeLightMapBake(vk::Device &device, LightMapBakeRequest *request) {
    request->bake = BakeStandaloneLightMapGpu;
    request->backend = StandaloneLightMapGpuBackend(device);
    request->driverVersion = device.Properties().driverVersion;
    request->options.device = &device;
    // Beside the frames: a second queue of the graphics family when the
    // device has one (the bake rasterizes), else the graphics queue.
    request->options.queue = vk::QueueKind::Background;
    request->encodeDevice = &device;
    request->encodeQueue = vk::QueueKind::Background;
    // One cache file per device kind beside the host's name, so devices
    // sharing a cache directory (a GPU and lavapipe) keep their own bakes.
    if (!request->cachePath.empty()) {
        std::string suffix = request->backend;
        for (char &c : suffix) {
            if (!std::isalnum(static_cast<unsigned char>(c))) c = '-';
        }
        std::filesystem::path path = request->cachePath;
        const std::filesystem::path extension = path.extension();
        path.replace_extension();
        path += "." + suffix;
        path += extension;
        request->cachePath = std::move(path);
    }
}

bool CompressLightMapLevels(const StandaloneLightMapBakeResult &baked,
                            std::uint32_t atlasSize, GpuBc1Encoder *encoder,
                            std::vector<std::vector<std::uint8_t>> *levels,
                            std::string *error,
                            std::shared_ptr<GpuBc1Levels> *texture) {
    if (encoder != nullptr) {
        std::string encoderError;
        const bool encoded = baked.gpuAtlas
                ? encoder->EncodeChain(baked.gpuAtlas->atlas, atlasSize, NativeLightMapMipLevelCount(atlasSize),
                                       levels, &encoderError, texture)
                : encoder->EncodeChain(baked.rgbaPixels.data(), atlasSize, NativeLightMapMipLevelCount(atlasSize),
                                       levels, &encoderError, texture);
        if (!encoded) {
            SetError(error, "light-map BC1 encoding failed: " + encoderError);
            return false;
        }
        return true;
    }
    // RenderLighting exports GetMipMapLevelCount levels: PC3 8k caches
    // contain four, while the 2k path contains two.
    auto chain = DdsFormat::CompressDxt1D3dx9Chain(
            baked.rgbaPixels.data(), baked.rgbaPixels.size(), atlasSize, atlasSize,
            NativeLightMapMipLevelCount(atlasSize));
    if (!chain) {
        SetError(error, "standalone light-map DXT1 compression failed");
        return false;
    }
    *levels = std::move(*chain);
    return true;
}

std::vector<std::vector<std::uint8_t>> ConstantLightMapLevels(
        std::uint32_t atlasSize, std::array<std::uint8_t, 3u> rgb) {
    const std::uint16_t color = static_cast<std::uint16_t>(
            ((rgb[0] >> 3u) << 11u) | ((rgb[1] >> 2u) << 5u) | (rgb[2] >> 3u));
    // color0 == color1 selects index 0 everywhere: one opaque colour.
    const std::array<std::uint8_t, 8u> block{
            static_cast<std::uint8_t>(color & 0xffu), static_cast<std::uint8_t>(color >> 8u),
            static_cast<std::uint8_t>(color & 0xffu), static_cast<std::uint8_t>(color >> 8u),
            0u, 0u, 0u, 0u};
    std::vector<std::vector<std::uint8_t>> levels;
    for (std::uint32_t level = 0u; level < NativeLightMapMipLevelCount(atlasSize); ++level) {
        const std::uint32_t size = std::max(atlasSize >> level, 1u);
        const std::size_t blocks = static_cast<std::size_t>((size + 3u) / 4u) * ((size + 3u) / 4u);
        std::vector<std::uint8_t> bytes(blocks * block.size());
        for (std::size_t index = 0u; index < blocks; ++index) {
            std::memcpy(bytes.data() + index * block.size(), block.data(), block.size());
        }
        levels.push_back(std::move(bytes));
    }
    return levels;
}

std::string ProbeLightMapCache(const LightMapBakeRequest &request) {
    if (!request.scene) return "no scene";
    LightMapBakeOutput ignored;
    std::string state;
    ReadCache(request,
              LightMapBakeInputHash(*request.scene, request.options, request.backend, request.driverVersion),
              &ignored, &state);
    return state;
}

namespace {
std::mutex tapMutex;
LightMapBakeTap tap;
}  // namespace

void SetLightMapBakeTap(LightMapBakeTap newTap) {
    std::lock_guard<std::mutex> lock(tapMutex);
    tap = std::move(newTap);
}

bool RunLightMapBake(const LightMapBakeRequest &request, LightMapBakeOutput *output,
                     std::string *error) {
    {
        std::lock_guard<std::mutex> lock(tapMutex);
        if (tap && !tap(request)) {
            SetError(error, "light-map bake taken by a tool");
            return false;
        }
    }
    if (!request.scene) {
        SetError(error, "light-map bake request has no scene");
        return false;
    }
    const std::uint64_t inputHash = LightMapBakeInputHash(
            *request.scene, request.options, request.backend, request.driverVersion);
    // A cache entry that cannot be used is a miss.
    if (ReadCache(request, inputHash, output) && FlipCachedLevels(output, error)) return true;
    *output = {};
    if (request.cacheOnly) {
        SetError(error, "light map not baked (not in " + request.cachePath.parent_path().string() + ")");
        return false;
    }
    std::unique_ptr<GpuBc1Encoder> encoder;
    DeviceUse device;
    device.encoder = &encoder;
    return BakePass(request, request.options, true, inputHash, device, output, error);
}

struct LightMapBakeJob::State {
    LightMapBakeRequest request;
    std::atomic<bool> cancel{false};
    std::atomic<float> progress{0.0f};
    std::mutex mutex;
    std::condition_variable done;
    std::optional<LightMapBakeOutput> ready;
    bool running = true;
    bool failed = false;
    bool finalTaken = false;
    std::string error;
    std::unique_ptr<GpuBc1Encoder> encoder;

    void Run();
};

LightMapBakeJob::LightMapBakeJob(LightMapBakeRequest request)
    : state_(std::make_shared<State>()) {
    state_->request = std::move(request);
    thread_ = std::thread([state = state_]() { state->Run(); });
}

LightMapBakeJob::~LightMapBakeJob() {
    // The bake stops at its next chunk (CPU) or submission (GPU).
    state_->cancel.store(true);
    if (thread_.joinable()) thread_.join();
}

float LightMapBakeJob::Progress() const { return state_->progress.load(std::memory_order_relaxed); }

void LightMapBakeJob::Cancel() { state_->cancel.store(true); }

void LightMapBakeJob::State::Run() {
    std::string error;
    const auto publish = [&](LightMapBakeOutput output) {
        std::lock_guard<std::mutex> lock(mutex);
        ready = std::move(output);
    };
    const auto fail = [&](std::string text) {
        std::lock_guard<std::mutex> lock(mutex);
        failed = true;
        this->error = std::move(text);
    };
    const auto withControl = [&](StandaloneLightMapBakeOptions options) {
        options.cancel = &cancel;
        options.progress = [this](float fraction) { progress.store(fraction, std::memory_order_relaxed); };
        return options;
    };
    DeviceUse device;
    device.encoder = &encoder;
    device.keepOnDevice = true;
    bool ok = true;
    if (!request.scene) {
        fail("light-map bake request has no scene");
        ok = false;
    }
    std::uint64_t inputHash = 0u;
    if (ok) {
        inputHash = LightMapBakeInputHash(*request.scene, request.options, request.backend, request.driverVersion);
        LightMapBakeOutput cached;
        // A cache entry that cannot be used is a miss.
        if (ReadCache(request, inputHash, &cached) && FlipCachedLevels(&cached, &error)) {
            publish(std::move(cached));
            ok = false;
        } else if (request.cacheOnly) {
            fail("light map not baked (not in " + request.cachePath.parent_path().string() + ")");
            ok = false;
        }
    }
    if (ok && request.progressive && !cancel.load()) {
        LightMapBakeOutput coarse;
        if (BakePass(request, withControl(CoarseLightMapBakeOptions(request.options)), false, inputHash, device,
                     &coarse, &error)) {
            publish(std::move(coarse));
        } else if (cancel.load()) {
            ok = false;
        }
        // A failed coarse pass leaves the full one to report.
    }
    if (ok && !cancel.load()) {
        progress.store(0.0f, std::memory_order_relaxed);
        LightMapBakeOutput full;
        if (BakePass(request, withControl(request.options), true, inputHash, device, &full, &error)) {
            publish(std::move(full));
        } else {
            fail(cancel.load() ? "cancelled" : error);
        }
    }
    encoder.reset();
    std::lock_guard<std::mutex> lock(mutex);
    running = false;
    done.notify_all();
}

std::optional<LightMapBakeOutput> LightMapBakeJob::Take() {
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (!state_->ready) return std::nullopt;
    std::optional<LightMapBakeOutput> output = std::move(state_->ready);
    state_->ready.reset();
    if (output->final) state_->finalTaken = true;
    return output;
}

bool LightMapBakeJob::Finished() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->finalTaken || state_->failed || (!state_->running && !state_->ready);
}

bool LightMapBakeJob::Failed(std::string *error) const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (state_->failed && error != nullptr) *error = state_->error;
    return state_->failed;
}

void LightMapBakeJob::Wait() {
    std::unique_lock<std::mutex> lock(state_->mutex);
    state_->done.wait(lock, [this]() { return !state_->running; });
}

}  // namespace foreverviewer
