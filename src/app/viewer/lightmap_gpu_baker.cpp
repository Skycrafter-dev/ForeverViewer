// The light-map bake on the GPU (Vulkan). BakeStandaloneLightMap keeps the
// scene preparation (receiver raster, casters, projections, culling) and
// hands every shadow map and light sample to VkLightMapBaker, which records
// them into command buffers and submits only when results are read back.

#include "app/viewer/standalone_lightmap_baker.h"

#include <algorithm>
#include <functional>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "app/viewer/lightmap_bake_passes.h"
#include "app/viewer/lightmap_gpu_shaders.h"
#include "app/viewer/lightmap_gpu_receiver_shaders.h"
#include "app/vk/device.h"
#include "app/vk/program.h"
#include "app/vk/resources.h"

namespace foreverviewer {
namespace {

// Bump when the GPU bake's output bits change for the same inputs.
constexpr unsigned GpuBakeVersion = 1u;

namespace sandbox = forevervalidator::experimental;

// Per draw (per sample): the shadow rows and the caster's record.
struct GpuDraw {
    float rows[5][4];
    float colorYRow[4];
    std::uint32_t ref[4];
};
static_assert(sizeof(GpuDraw) == 112u, "GPU draw record layout");

// Per caster instance, uploaded once.
struct GpuCaster {
    float bias[4];
    std::uint32_t info[4];
    float alpha[4];
    std::int32_t address[4];
    float sourceSize[4];
    std::uint32_t mesh[4];
    float basisX[4];
    float basisY[4];
    float basisZ[4];
    float translation[4];
    float caster[4];
};
static_assert(sizeof(GpuCaster) == 176u, "GPU caster record layout");
static_assert(sizeof(LightMapBakePasses::Vertex) == 20u, "pulled vertex layout");

struct GpuPass {
    float textureRows[3][4];
    float receiverDepthRow[4];
    float center[4];
    float side[4];
    float up[4];
    float direction[4];
    float pixelParameters[4];
    float depth[4];
    float pixelsPerWorld[4];
    float lightPositionRadius[4];
    float lightDirectionInner[4];
    float lightColorOuter[4];
    float sampleDirectionScale[4];
    float directionalColor[4];
    std::uint32_t flags[4];
    std::uint32_t sizes[4];
    std::int32_t cubeFaces[6][4];
};
static_assert(sizeof(GpuPass) == 384u, "GPU pass record layout");

enum PassFlag : std::uint32_t {
    FlagSpot = 1u,
    FlagShadowed = 2u,
    FlagDirect = 4u,
    FlagAmbient = 8u,
    FlagDirectionalMask = 16u,
    FlagIsolateLocal = 32u,
    FlagGenerated = 128u,
};

enum ComputeMode : unsigned {
    ModeLocalAccumulate = 0u,
    ModeLocalDirect = 1u,
    ModeLocalFinish = 2u,
    ModeGlobalAccumulate = 3u,
    ModeGlobalFinish = 4u,
    ModeGlobalRgbFinish = 5u,
    ModeDilate = 6u,
    ModeQueryMask = 7u,
    ModeSpotBounds = 8u,
    ComputeModeCount = 9u,
};

enum Binding : std::uint32_t {
    BindDraws = 0u,
    BindCasters,
    BindAlphaBytes,
    BindAlphaTextures,
    BindAlphaLevels,
    BindShadowMap,
    BindReceivers,
    BindReferences,
    BindAccumulation,
    BindAtlas,
    BindPass,
    BindAux,
    BindVertices,
    BindIndices,
    BindCounter,
    BindCasterRecords,
    BindingCount,
};

struct Slice {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0u;
    VkDeviceSize size = 0u;
    std::byte *mapped = nullptr;
};

// Compute dispatches wider than this go 2D (maxComputeWorkGroupCount is
// at least 65535 per dimension); shaders flatten x + y * width.
constexpr std::uint32_t DispatchWidth = 32768u;

void Error(std::string *error, const std::string &message) {
    if (error != nullptr) *error = message;
}

void Copy4(float *destination, const std::array<float, 3u> &source, float w = 0.0f) {
    destination[0] = source[0u];
    destination[1] = source[1u];
    destination[2] = source[2u];
    destination[3] = w;
}

class VkLightMapBaker final : public LightMapBakePasses {
public:
    VkLightMapBaker(vk::Device &device, vk::QueueKind queue, std::uint32_t family, std::uint32_t atlas,
                    std::uint32_t shadow)
        : device_(device), allocatorOwner_(std::make_shared<vk::Allocator>(device)), allocator_(*allocatorOwner_),
          queue_(queue), family_(family), atlas_(atlas), shadow_(shadow) {}
    ~VkLightMapBaker() override;

    bool Initialize(std::string *error);

    bool SetGeometry(const std::vector<Vertex> &vertices, const std::vector<Receiver> &receivers,
                     const std::vector<std::uint8_t> &initialRgba, std::string *error) override;
    bool RenderShadow(const std::vector<ShadowDraw> &draws, std::string *error) override {
        return RenderShadowPass(draws, nullptr, error);
    }
    bool RenderSpotShadow(const std::vector<ShadowDraw> &draws, const LightSample &sample,
                          std::string *error) override;
    bool BeginLight(const std::vector<ReceiverRef> &receivers, std::string *error,
                    const LightReceiverBounds *bounds = nullptr) override;
    bool Accumulate(const LightSample &sample, std::string *error) override;
    bool FinishLight(const std::array<float, 3u> &color, std::string *error) override;
    bool Readback(std::vector<std::uint8_t> *rgba, std::string *error) override;
    bool ReadShadowPixel(int x, int y, float *depth, std::string *error) override;
    bool SetCasters(const std::vector<Vertex> &vertices, const std::vector<CasterTriangle> &triangles,
                    std::string *error) override;
    bool RenderGlobalShadow(const std::vector<ShadowDraw> &draws, const GlobalShadowProjection &projection,
                            std::string *error) override {
        return RenderShadowPass(draws, &projection, error);
    }
    bool AccumulateGlobal(const GlobalLightSample &sample, std::string *error) override;
    bool FinishGlobal(unsigned channel, const std::vector<std::uint8_t> &powerCurve,
                      std::string *error) override;
    bool FinishGlobalRgb(const std::array<AmbientCubeFace, 6u> &cube, const std::array<float, 3u> &directionalColor,
                         bool isolateLocal, std::string *error) override;
    bool ReadAccumulation(std::vector<std::uint16_t> *units, std::string *error) override;
    bool BuildsCasterTriangles() const override { return true; }
    bool RastersReceivers() const override { return true; }
    bool CanGenerateReceiverReferences() const override { return true; }
    bool CanQuerySpotBounds() const override { return spotBounds_; }
    bool SelectLight(const std::vector<ReceiverRef> *receivers, const std::vector<std::uint32_t> *chartFirstSamples,
                     bool spot, std::string *error) override;
    bool QuerySpotBounds(const LightSample &sample, std::string *error) override;
    bool ReadSpotBounds(std::vector<SpotBounds> *bounds, std::string *error) override;
    bool SetGeometryWithReceiverCharts(const std::vector<Vertex> &vertices, const std::vector<Receiver> &receivers,
                                       const std::vector<std::uint32_t> &charts,
                                       const std::vector<std::uint8_t> &rgba, std::string *error) override;
    bool BeginGeneratedLight(const std::vector<std::uint32_t> &chartFirstSamples, bool spot,
                             const LightReceiverBounds &bounds, std::string *error) override;
    bool RasterReceivers(const std::vector<ReceiverInstance> &instances, bool overlaps,
                         std::vector<std::uint8_t> *coverage, std::string *error) override;
    bool BeginAllReceivers(std::string *error) override;
    bool ReadRasterReceivers(std::vector<Receiver> *receivers, std::vector<std::uint32_t> *charts,
                             std::vector<std::uint32_t> *overlapEnds, std::vector<RasterFragment> *overlaps,
                             std::string *error) override;
    bool Finish(std::uint32_t gutterTexels, std::vector<std::uint8_t> *rgba, std::uint64_t *dilated,
                std::string *error) override;
    bool PrepareCasters(const std::vector<ShadowDraw> &draws, std::string *error) override;

    void SetCancel(const std::atomic<bool> *cancel) { cancel_ = cancel; }
    void SetProgress(std::function<void(float)> progress) { progress_ = std::move(progress); }
    void SetChunkMs(float milliseconds) {
        // FOREVERVIEWER_LIGHTMAP_GPU_MAX_CHUNK_MS raises the chunk cap where a
        // submission's round trip, not its GPU time, sets the chunk time
        // (devices without queue timestamps, measured by the wall clock).
        static const double maximum = [] {
            const char *value = std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_MAX_CHUNK_MS");
            return value != nullptr && std::atof(value) > 0.0 ? std::atof(value) : MaximumChunkMs;
        }();
        chunkMs_ = milliseconds > 0.0f ? std::min<double>(milliseconds, maximum) : maximum;
    }
    void AddExpectedPasses(std::uint64_t passes) override { expectedPasses_ += passes; }
    void KeepAtlasOnGpu(bool keep) { keepAtlas_ = keep; }
    // The final atlas buffer, which then outlives the bake.
    std::shared_ptr<StandaloneLightMapGpuAtlas> TakeAtlas();
    std::string Report() const;

private:
    struct ShadowPipelines {
        // [opaque][cull]: cull 0 none, 1 back with clockwise front, 2 back
        // with counter-clockwise front (GL's sense).
        std::array<std::array<VkPipeline, 3u>, 2u> pipelines{};
    };

    VkCommandBuffer Commands();
    bool Flush(std::string *error);
    Slice Arena(VkDeviceSize bytes, VkDeviceSize alignment = 256u);
    Slice UploadToArena(const void *data, VkDeviceSize bytes);
    // A device-local buffer filled from `data` by a recorded copy.
    VkBuffer DeviceBuffer(const void *data, VkDeviceSize bytes, VkBufferUsageFlags usage);
    // A device buffer whose staging `fill` writes in place (no CPU copy).
    VkBuffer DeviceBuffer(VkDeviceSize bytes, VkBufferUsageFlags usage, const std::function<void(std::byte *)> &fill);
    void Barrier();
    void Bind(Binding binding, VkBuffer buffer, VkDeviceSize offset = 0u, VkDeviceSize range = VK_WHOLE_SIZE);
    void Push(VkPipelineBindPoint point);
    bool ShaderModule(VkShaderStageFlagBits stage, const std::string &source, VkShaderModule *module,
                      std::string *error);
    bool ShadowPipeline(bool orthographic, bool opaque, unsigned cull, VkPipeline *pipeline, std::string *error);
    bool ComputePipeline(ComputeMode mode, VkPipeline *pipeline, std::string *error);
    // `barrier`: false only when the next commands do not read what this
    // dispatch writes (the caller places the barrier).
    bool Dispatch(ComputeMode mode, const GpuPass &pass, std::uint32_t count, std::string *error,
                  bool barrier = true);
    bool RenderShadowPass(const std::vector<ShadowDraw> &draws, const GlobalShadowProjection *projection,
                          std::string *error);
    std::uint32_t AlphaTexture(const sandbox::PhysicsSandboxRenderTexture *source, std::string *error);
    // Caster meshes: position and one uv set per vertex (5 floats), indices.
    struct MeshEntry {
        std::uint32_t firstVertex = 0u, firstIndex = 0u, vertexCount = 0u, triangleCount = 0u;
    };
    const MeshEntry &CasterMesh(const sandbox::PhysicsSandboxRenderMesh *mesh, std::uint32_t uvIndex);
    void UploadCasterMeshes();
    bool UploadAlphaTextures(std::string *error);
    void ClearLight();

    vk::Device &device_;
    std::shared_ptr<vk::Allocator> allocatorOwner_;
    vk::Allocator &allocator_;
    vk::QueueKind queue_ = vk::QueueKind::Graphics;
    std::uint32_t family_ = 0u;
    std::uint32_t atlas_ = 0u;
    std::uint32_t shadow_ = 0u;
    const std::atomic<bool> *cancel_ = nullptr;
    bool keepAtlas_ = false;
    bool separateDraws_ = false;
    bool earlyDepth_ = false;
    std::string arithmeticDefines_;

    // Two command buffers: while the GPU runs one chunk, the next one is
    // recorded (chunk flushes only; reads wait for both).
    struct Slot {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer commands = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkQueryPool chunkTimer = VK_NULL_HANDLE;  // the chunk's start and end
        bool inFlight = false;
        std::uint32_t passes = 0u;
        std::chrono::steady_clock::time_point submitted;
        // Kept until this slot's submission completes.
        std::vector<vk::Buffer> pending;
    };
    std::array<Slot, 2u> slots_{};
    std::uint32_t slot_ = 0u;
    bool recording_ = false;
    // Profiling query pools are shared by every command buffer: with them
    // each chunk is waited for before the next is recorded.
    bool overlap_ = false;
    double timestampMs_ = 0.0;
    bool Submit(std::string *error);
    bool WaitSlot(Slot &slot, std::string *error);
    // Submissions in chunks: the GPU time of the last chunk per shadow
    // pass sizes the next one (gpuChunkMs, at most MaximumChunkMs).
    static constexpr double MaximumChunkMs = 50.0;
    double chunkMs_ = MaximumChunkMs;
    std::uint32_t passesSinceFlush_ = 0u;
    std::uint32_t passesPerChunk_ = 4u;
    std::uint64_t expectedPasses_ = 0u;
    std::function<void(float)> progress_;
    bool MaybeFlush(std::string *error);

    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    std::array<ShadowPipelines, 2u> shadowPipelines_{};  // [orthographic]
    std::array<VkPipeline, ComputeModeCount> computePipelines_{};
    std::vector<VkShaderModule> modules_;
    // Receiver raster: its own descriptor layout (11 storage buffers) and
    // push constants; pipelines per [overlaps][phase].
    VkDescriptorSetLayout rasterSetLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout rasterLayout_ = VK_NULL_HANDLE;
    std::array<std::array<VkPipeline, 6u>, 2u> rasterPipelines_{};
    VkBuffer rasterReceivers_ = VK_NULL_HANDLE;
    VkBuffer rasterReferences_ = VK_NULL_HANDLE;
    VkBuffer rasterOverlaps_ = VK_NULL_HANDLE;
    VkBuffer rasterCursors_ = VK_NULL_HANDLE;
    std::uint32_t rasterReceiverCount_ = 0u;
    std::uint32_t rasterOverlapCount_ = 0u;
    bool rasterKeptOverlaps_ = false;

    std::unique_ptr<vk::Image> shadowColor_;
    std::unique_ptr<vk::Image> shadowDepth_;
    vk::Buffer atlasBuffer_;
    vk::Buffer accumulationBuffer_;
    vk::Buffer dummy_;
    vk::Buffer readback_;

    // Kept for the whole bake.
    std::vector<vk::Buffer> retained_;
    vk::Buffer arena_;
    VkDeviceSize arenaUsed_ = 0u;

    std::array<VkDescriptorBufferInfo, BindingCount> buffers_{};
    VkDescriptorImageInfo shadowInfo_{};

    VkBuffer localVertices_ = VK_NULL_HANDLE;
    std::size_t localVertexCount_ = 0u;
    struct GlobalCasters {
        VkBuffer vertices = VK_NULL_HANDLE;
        VkBuffer triangles = VK_NULL_HANDLE;
        std::size_t vertexCount = 0u;
    };
    std::vector<GlobalCasters> globalCasters_;
    VkBuffer receivers_ = VK_NULL_HANDLE;
    std::size_t receiverCount_ = 0u;
    VkBuffer references_ = VK_NULL_HANDLE;
    std::uint32_t referenceCount_ = 0u;
    bool lightOpen_ = false;
    std::array<bool, 2u> globalChannelDone_{};
    VkBuffer queryMask_ = VK_NULL_HANDLE;
    // Generated lights: (primary receiver, chart) candidates and the
    // current light's chart -> first sample table.
    VkBuffer candidates_ = VK_NULL_HANDLE;
    std::uint32_t candidateCount_ = 0u;
    bool generated_ = false;
    VkBuffer chartTable_ = VK_NULL_HANDLE;
    std::uint32_t chartCount_ = 0u;
    bool useQueryMask_ = false;
    VkRect2D spotRect_{};  // empty: the whole map
    // Ordered spot passes: a point pass sets the stencil at the queried
    // texels, casters shade only there (early tests) and test depth in
    // their fragment shader in primitive order.
    bool interlock_ = false;
    // No geometry shaders: spot passes clip in the vertex shader
    // (ShadowExpandedMain), 21 vertices per caster triangle.
    bool expandedSpot_ = false;
    std::unique_ptr<vk::Image> shadowStencil_;
    VkPipeline maskPointPipeline_ = VK_NULL_HANDLE;
    bool MaskPointPipeline(std::string *error);
    bool queryMasks_ = std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_NO_QUERY_MASK") == nullptr;
    bool rgbDone_ = false;
    // Spot bounds: per queried sample, the texel rectangle its receivers
    // read, in chunks of SpotBoundsChunk slots (minima, then maxima).
    bool spotBounds_ = std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_NO_SPOT_BOUNDS") == nullptr;
    bool subgroupBounds_ = false;
    static constexpr std::uint32_t SpotBoundsChunk = 8192u;
    std::vector<VkBuffer> spotBoundsChunks_;
    std::uint32_t spotBoundsCount_ = 0u;
    // Reference buffers by the caller's receiver list, uploaded once.
    std::unordered_map<const void *, std::pair<VkBuffer, std::uint32_t>> referenceCache_;
    bool UseReferences(const std::vector<ReceiverRef> &receivers, std::string *error);
    // FOREVERVIEWER_LIGHTMAP_GPU_MASK_STATS: per spot sample, the query
    // mask's marked texels and bounds, summarised in Report().
    bool maskStatistics_ = std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_MASK_STATS") != nullptr;
    static constexpr std::uint32_t MaskStatisticsCapacity = 65536u;
    std::uint32_t maskSamples_ = 0u;
    vk::Buffer maskReadback_;

    // Alpha textures: one byte per texel, levels bottom row first.
    std::unordered_map<const sandbox::PhysicsSandboxRenderTexture *, std::uint32_t> alphaIndices_;
    std::vector<std::uint8_t> alphaBytes_;
    std::vector<std::array<std::uint32_t, 4u>> alphaTextures_;
    std::vector<std::array<std::uint32_t, 4u>> alphaLevels_;
    std::size_t alphaUploaded_ = 0u;
    VkBuffer alphaBytesBuffer_ = VK_NULL_HANDLE;
    VkBuffer alphaTexturesBuffer_ = VK_NULL_HANDLE;
    VkBuffer alphaLevelsBuffer_ = VK_NULL_HANDLE;
    struct MeshKeyHash {
        std::size_t operator()(const std::pair<const void *, std::uint32_t> &key) const {
            return std::hash<const void *>()(key.first) * 3u + key.second;
        }
    };
    std::unordered_map<std::pair<const void *, std::uint32_t>, MeshEntry, MeshKeyHash> meshes_;
    std::vector<float> meshVertices_;
    std::vector<std::uint32_t> meshIndices_;
    std::size_t meshesUploaded_ = 0u;
    // Caster records by casterId.
    std::vector<std::uint32_t> casterIndices_;  // casterId -> record + 1
    std::vector<GpuCaster> casterRecords_;
    std::size_t castersUploaded_ = 0u;
    VkBuffer casterRecordBuffer_ = VK_NULL_HANDLE;
    bool CasterRecord(const ShadowDraw &draw, std::uint32_t *index, std::string *error);
    VkBuffer meshVertexBuffer_ = VK_NULL_HANDLE;
    VkBuffer meshIndexBuffer_ = VK_NULL_HANDLE;

    // GPU timestamps per pass kind (FOREVERVIEWER_LIGHTMAP_GPU_PROFILE).
    enum TimerKind : unsigned { TimerShadow = 0u, TimerCompute = 1u, TimerKindCount = 2u };
    void TimerBegin();
    void TimerEnd(TimerKind kind);
    void CollectTimers();
    bool profile_ = std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_PROFILE") != nullptr;
    VkQueryPool timers_ = VK_NULL_HANDLE;
    static constexpr std::uint32_t TimerCapacity = 65536u;
    std::uint32_t timerCount_ = 0u;
    std::vector<TimerKind> timerKinds_;
    std::array<double, TimerKindCount> gpuMilliseconds_{};
    // FOREVERVIEWER_LIGHTMAP_GPU_STATS: spot passes' geometry-shader
    // primitives, rasterized primitives and fragment-shader invocations.
    VkQueryPool statistics_ = VK_NULL_HANDLE;
    static constexpr std::uint32_t StatisticsCapacity = 4096u;
    std::uint32_t statisticsCount_ = 0u;
    std::array<std::uint64_t, 3u> statisticsTotals_{};
    void CollectStatistics();

    // Statistics.
    std::uint64_t shadowPasses_ = 0u, shadowDraws_ = 0u, dispatches_ = 0u, submissions_ = 0u;
    std::uint64_t completedPasses_ = 0u;
    double compileSeconds_ = 0.0, recordSeconds_ = 0.0, waitSeconds_ = 0.0, rasterSeconds_ = 0.0;
    double submitSeconds_ = 0.0, flushSeconds_ = 0.0;
    double finishSeconds_ = 0.0;
};

VkLightMapBaker::~VkLightMapBaker() {
    VkDevice device = device_.Handle();
    // Only a submission nobody waited for can still be running.
    for (Slot &slot : slots_)
        if (slot.inFlight) vkWaitForFences(device, 1u, &slot.fence, VK_TRUE, UINT64_MAX);
    for (auto &orthographic : shadowPipelines_)
        for (auto &opaque : orthographic.pipelines)
            for (VkPipeline pipeline : opaque)
                if (pipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, pipeline, nullptr);
    for (VkPipeline pipeline : computePipelines_)
        if (pipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, pipeline, nullptr);
    if (maskPointPipeline_ != VK_NULL_HANDLE) vkDestroyPipeline(device, maskPointPipeline_, nullptr);
    for (const auto &pipelines : rasterPipelines_)
        for (VkPipeline pipeline : pipelines)
            if (pipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, pipeline, nullptr);
    if (rasterLayout_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, rasterLayout_, nullptr);
    if (rasterSetLayout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, rasterSetLayout_, nullptr);
    for (VkShaderModule module : modules_) vkDestroyShaderModule(device, module, nullptr);
    if (layout_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, layout_, nullptr);
    if (setLayout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, setLayout_, nullptr);
    if (timers_ != VK_NULL_HANDLE) vkDestroyQueryPool(device, timers_, nullptr);
    if (statistics_ != VK_NULL_HANDLE) vkDestroyQueryPool(device, statistics_, nullptr);
    for (Slot &slot : slots_) {
        slot.pending.clear();
        if (slot.fence != VK_NULL_HANDLE) vkDestroyFence(device, slot.fence, nullptr);
        if (slot.chunkTimer != VK_NULL_HANDLE) vkDestroyQueryPool(device, slot.chunkTimer, nullptr);
        if (slot.pool != VK_NULL_HANDLE) vkDestroyCommandPool(device, slot.pool, nullptr);
    }
}

bool VkLightMapBaker::Initialize(std::string *error) {
    VkDevice device = device_.Handle();
    if (device_.cmdPushDescriptorSet == nullptr || device_.cmdBeginRendering == nullptr) {
        Error(error, "GPU light-map bake needs push descriptors and dynamic rendering");
        return false;
    }
    VkPhysicalDeviceFeatures supported{};
    vkGetPhysicalDeviceFeatures(device_.Physical(), &supported);
    // FOREVERVIEWER_LIGHTMAP_GPU_SEPARATE_DRAWS=1: one draw per caster (comparisons).
    separateDraws_ = std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_SEPARATE_DRAWS") != nullptr;
    // Spot bounds reduce per subgroup.
    VkPhysicalDeviceSubgroupProperties subgroup{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
    VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    properties.pNext = &subgroup;
    vkGetPhysicalDeviceProperties2(device_.Physical(), &properties);
    constexpr VkSubgroupFeatureFlags wanted = VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_ARITHMETIC_BIT;
    // Without them each invocation takes its own atomics (same bounds).
    // FOREVERVIEWER_LIGHTMAP_GPU_NO_SUBGROUPS=1 takes that path (tests).
    subgroupBounds_ = (subgroup.supportedStages & VK_SHADER_STAGE_COMPUTE_BIT) != 0u &&
            (subgroup.supportedOperations & wanted) == wanted &&
            std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_NO_SUBGROUPS") == nullptr;
    earlyDepth_ = supported.depthClamp && std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_NO_EARLY_DEPTH") == nullptr;
    // FOREVERVIEWER_LIGHTMAP_GPU_EXPANDED_SPOT=1 takes it with geometry shaders (tests).
    expandedSpot_ = !supported.geometryShader || std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_EXPANDED_SPOT") != nullptr;
    VkFormatProperties stencilFormat{};
    vkGetPhysicalDeviceFormatProperties(device_.Physical(), VK_FORMAT_S8_UINT, &stencilFormat);
    interlock_ = device_.Capabilities().fragmentShaderPixelInterlock && supported.fragmentStoresAndAtomics &&
            queryMasks_ && (stencilFormat.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0u &&
            std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_NO_INTERLOCK") == nullptr;
    // The vendors' own compilers fuse GLSL fma(); elsewhere (Mesa may split
    // it) the exact arithmetic does without it.
    VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 driverProperties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    driverProperties.pNext = &driver;
    vkGetPhysicalDeviceProperties2(device_.Physical(), &driverProperties);
    // FOREVERVIEWER_LIGHTMAP_GPU_FUSED_FMA=1 forces the fused path (to test a driver).
    if (((driver.driverID == VK_DRIVER_ID_NVIDIA_PROPRIETARY || driver.driverID == VK_DRIVER_ID_AMD_PROPRIETARY) ||
         std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_FUSED_FMA") != nullptr) &&
        std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_NO_FUSED_FMA") == nullptr) {
        arithmeticDefines_ = "#define FUSED_FMA\n";
    }
    // Chunk GPU times size the chunks; without timestamps on the queue the
    // host's submit-to-signal time stands in.
    std::uint32_t familyCount = 0u;
    vkGetPhysicalDeviceQueueFamilyProperties(device_.Physical(), &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(device_.Physical(), &familyCount, families.data());
    const bool timestamps = family_ < familyCount && families[family_].timestampValidBits != 0u;
    timestampMs_ = device_.Capabilities().timestampPeriodNs * 1.0e-6;
    for (Slot &slot : slots_) {
        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        poolInfo.queueFamilyIndex = family_;
        if (vkCreateCommandPool(device, &poolInfo, nullptr, &slot.pool) != VK_SUCCESS) {
            Error(error, "GPU light-map command pool creation failed");
            return false;
        }
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = slot.pool;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1u;
        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (vkAllocateCommandBuffers(device, &allocate, &slot.commands) != VK_SUCCESS ||
            vkCreateFence(device, &fenceInfo, nullptr, &slot.fence) != VK_SUCCESS) {
            Error(error, "GPU light-map command buffer creation failed");
            return false;
        }
        if (timestamps) {
            VkQueryPoolCreateInfo queries{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            queries.queryType = VK_QUERY_TYPE_TIMESTAMP;
            queries.queryCount = 2u;
            if (vkCreateQueryPool(device, &queries, nullptr, &slot.chunkTimer) != VK_SUCCESS) {
                slot.chunkTimer = VK_NULL_HANDLE;
            }
        }
    }

    std::array<VkDescriptorSetLayoutBinding, BindingCount> bindings{};
    for (std::uint32_t index = 0u; index < BindingCount; ++index) {
        bindings[index].binding = index;
        bindings[index].descriptorType = index == BindShadowMap ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                                : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[index].descriptorCount = 1u;
        bindings[index].stageFlags = VK_SHADER_STAGE_ALL;
    }
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    setInfo.bindingCount = BindingCount;
    setInfo.pBindings = bindings.data();
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    if (vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &setLayout_) != VK_SUCCESS) {
        Error(error, "GPU light-map descriptor layout creation failed");
        return false;
    }
    layoutInfo.setLayoutCount = 1u;
    layoutInfo.pSetLayouts = &setLayout_;
    if (vkCreatePipelineLayout(device, &layoutInfo, nullptr, &layout_) != VK_SUCCESS) {
        Error(error, "GPU light-map pipeline layout creation failed");
        return false;
    }

    try {
        vk::ImageDesc color;
        color.format = VK_FORMAT_R32_SFLOAT;
        color.width = color.height = shadow_;
        color.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        shadowColor_ = std::make_unique<vk::Image>(allocator_, color, "light-map shadow colour");
        vk::ImageDesc depth;
        depth.format = VK_FORMAT_D32_SFLOAT;
        depth.width = depth.height = shadow_;
        depth.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        shadowDepth_ = std::make_unique<vk::Image>(allocator_, depth, "light-map shadow depth");
        if (interlock_) {
            vk::ImageDesc stencil;
            stencil.format = VK_FORMAT_S8_UINT;
            stencil.width = stencil.height = shadow_;
            stencil.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
            shadowStencil_ = std::make_unique<vk::Image>(allocator_, stencil, "light-map shadow stencil");
        }
        const VkDeviceSize texels = VkDeviceSize(atlas_) * atlas_;
        atlasBuffer_ = vk::Buffer(allocator_, texels * 4u,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                        VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUse::Device);
        accumulationBuffer_ = vk::Buffer(allocator_, texels * 4u,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                        VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUse::Device);
        dummy_ = vk::Buffer(allocator_, 256u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, vk::MemoryUse::Device);
    } catch (const std::exception &exception) {
        Error(error, std::string("GPU light-map resources: ") + exception.what());
        return false;
    }
    for (std::uint32_t index = 0u; index < BindingCount; ++index)
        buffers_[index] = {dummy_.Handle(), 0u, VK_WHOLE_SIZE};
    Bind(BindAtlas, atlasBuffer_.Handle());
    Bind(BindAccumulation, accumulationBuffer_.Handle());
    shadowInfo_ = {VK_NULL_HANDLE, shadowColor_->View(), VK_IMAGE_LAYOUT_GENERAL};

    if (profile_ && device_.Capabilities().timestampBits != 0u) {
        VkQueryPoolCreateInfo queries{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        queries.queryType = VK_QUERY_TYPE_TIMESTAMP;
        queries.queryCount = TimerCapacity;
        if (vkCreateQueryPool(device, &queries, nullptr, &timers_) != VK_SUCCESS) timers_ = VK_NULL_HANDLE;
    }
    if (std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_STATS") != nullptr && supported.pipelineStatisticsQuery) {
        VkQueryPoolCreateInfo queries{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        queries.queryType = VK_QUERY_TYPE_PIPELINE_STATISTICS;
        queries.queryCount = StatisticsCapacity;
        queries.pipelineStatistics = VK_QUERY_PIPELINE_STATISTIC_GEOMETRY_SHADER_PRIMITIVES_BIT |
                VK_QUERY_PIPELINE_STATISTIC_CLIPPING_PRIMITIVES_BIT |
                VK_QUERY_PIPELINE_STATISTIC_FRAGMENT_SHADER_INVOCATIONS_BIT;
        if (vkCreateQueryPool(device, &queries, nullptr, &statistics_) != VK_SUCCESS) statistics_ = VK_NULL_HANDLE;
    }
    overlap_ = timers_ == VK_NULL_HANDLE && statistics_ == VK_NULL_HANDLE &&
            std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_NO_OVERLAP") == nullptr;
    VkCommandBuffer commands = Commands();
    shadowColor_->Transition(commands, VK_IMAGE_LAYOUT_GENERAL);
    shadowDepth_->Transition(commands, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
    if (shadowStencil_) shadowStencil_->Transition(commands, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    vkCmdFillBuffer(commands, accumulationBuffer_.Handle(), 0u, VK_WHOLE_SIZE, 0u);
    // A white 1x1 alpha texture for alpha-tested draws without a texture.
    alphaTextures_.push_back({0u, 1u, 1u, 1u});
    alphaLevels_.push_back({0u, 1u, 1u, 0u});
    alphaBytes_.assign(4u, 255u);
    Barrier();
    return true;
}

VkCommandBuffer VkLightMapBaker::Commands() {
    Slot &slot = slots_[slot_];
    if (!recording_) {
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(slot.commands, &begin);
        recording_ = true;
        if (slot.chunkTimer != VK_NULL_HANDLE) {
            vkCmdResetQueryPool(slot.commands, slot.chunkTimer, 0u, 2u);
            vkCmdWriteTimestamp(slot.commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, slot.chunkTimer, 0u);
        }
        if (timers_ != VK_NULL_HANDLE) vkCmdResetQueryPool(slot.commands, timers_, 0u, TimerCapacity);
        if (statistics_ != VK_NULL_HANDLE) vkCmdResetQueryPool(slot.commands, statistics_, 0u, StatisticsCapacity);
    }
    return slot.commands;
}

// Ends and submits the recording slot; the next recording uses the other.
bool VkLightMapBaker::Submit(std::string *error) {
    Slot &slot = slots_[slot_];
    const auto start = std::chrono::steady_clock::now();
    if (slot.chunkTimer != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp(slot.commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, slot.chunkTimer, 1u);
    }
    if (vkEndCommandBuffer(slot.commands) != VK_SUCCESS) {
        Error(error, "GPU light-map command recording failed");
        return false;
    }
    recording_ = false;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1u;
    submit.pCommandBuffers = &slot.commands;
    vkResetFences(device_.Handle(), 1u, &slot.fence);
    const VkResult submitted = device_.Submit(queue_, submit, slot.fence);
    submitSeconds_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (submitted != VK_SUCCESS) {
        Error(error, "GPU light-map submission failed: " + std::to_string(submitted));
        return false;
    }
    ++submissions_;
    slot.inFlight = true;
    slot.submitted = start;
    slot.passes = passesSinceFlush_;
    passesSinceFlush_ = 0u;
    // The arena's slices are read by this submission.
    if (arena_) slot.pending.push_back(std::move(arena_));
    arena_ = vk::Buffer();
    arenaUsed_ = 0u;
    for (const Binding binding : {BindDraws, BindPass, BindAux}) Bind(binding, VK_NULL_HANDLE);
    slot_ ^= 1u;
    return true;
}

bool VkLightMapBaker::WaitSlot(Slot &slot, std::string *error) {
    if (!slot.inFlight) return true;
    const auto start = std::chrono::steady_clock::now();
    const VkResult waited = vkWaitForFences(device_.Handle(), 1u, &slot.fence, VK_TRUE, UINT64_MAX);
    const auto end = std::chrono::steady_clock::now();
    waitSeconds_ += std::chrono::duration<double>(end - start).count();
    slot.inFlight = false;
    if (waited != VK_SUCCESS) {
        Error(error, "GPU light-map bake failed on the device: " + std::to_string(waited));
        return false;
    }
    if (slot.passes > 0u) {
        // The chunk's GPU time per shadow pass sizes the next chunks.
        double chunkMs = std::chrono::duration<double, std::milli>(end - slot.submitted).count();
        std::array<std::uint64_t, 2u> stamps{};
        if (slot.chunkTimer != VK_NULL_HANDLE &&
            vkGetQueryPoolResults(device_.Handle(), slot.chunkTimer, 0u, 2u, sizeof(stamps), stamps.data(), 8u,
                                  VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && stamps[1] >= stamps[0]) {
            chunkMs = static_cast<double>(stamps[1] - stamps[0]) * timestampMs_;
        }
        const double perPass = chunkMs / slot.passes;
        const double target = chunkMs_ / std::max(perPass, 0.01);
        passesPerChunk_ = static_cast<std::uint32_t>(std::clamp(target, 1.0, 512.0));
    }
    completedPasses_ += slot.passes;
    slot.passes = 0u;
    if (progress_ && expectedPasses_ > 0u) {
        progress_(static_cast<float>(std::min<std::uint64_t>(completedPasses_, expectedPasses_)) /
                  static_cast<float>(expectedPasses_));
    }
    CollectTimers();
    CollectStatistics();
    vkResetCommandPool(device_.Handle(), slot.pool, 0u);
    slot.pending.clear();
    if (cancel_ != nullptr && cancel_->load()) {
        Error(error, "cancelled");
        return false;
    }
    return true;
}

// Submits what is recorded and waits until the GPU has run all of it.
bool VkLightMapBaker::Flush(std::string *error) {
    const auto start = std::chrono::steady_clock::now();
    const bool flushed = (!recording_ || Submit(error)) && WaitSlot(slots_[slot_], error) &&
            WaitSlot(slots_[slot_ ^ 1u], error);
    flushSeconds_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    return flushed;
}

Slice VkLightMapBaker::Arena(VkDeviceSize bytes, VkDeviceSize alignment) {
    constexpr VkDeviceSize ChunkBytes = 16u << 20u;
    bytes = std::max<VkDeviceSize>(bytes, 4u);
    VkDeviceSize offset = (arenaUsed_ + alignment - 1u) / alignment * alignment;
    if (!arena_ || offset + bytes > arena_.Size()) {
        if (arena_) slots_[slot_].pending.push_back(std::move(arena_));
        arena_ = vk::Buffer(allocator_, std::max(ChunkBytes, bytes),
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                        VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, vk::MemoryUse::Upload);
        offset = 0u;
    }
    arenaUsed_ = offset + bytes;
    return {arena_.Handle(), offset, bytes, arena_.Mapped() + offset};
}

Slice VkLightMapBaker::UploadToArena(const void *data, VkDeviceSize bytes) {
    Slice slice = Arena(bytes);
    if (data != nullptr && bytes > 0u) std::memcpy(slice.mapped, data, bytes);
    return slice;
}

VkBuffer VkLightMapBaker::DeviceBuffer(const void *data, VkDeviceSize bytes, VkBufferUsageFlags usage) {
    if (data == nullptr) return DeviceBuffer(bytes, usage, {});
    return DeviceBuffer(bytes, usage, [&](std::byte *mapped) { std::memcpy(mapped, data, bytes); });
}

VkBuffer VkLightMapBaker::DeviceBuffer(VkDeviceSize bytes, VkBufferUsageFlags usage,
                                       const std::function<void(std::byte *)> &fill) {
    bytes = std::max<VkDeviceSize>(bytes, 4u);
    vk::Buffer buffer(allocator_, bytes, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUse::Device);
    if (fill) {
        // Large data gets its own staging buffer rather than an arena chunk.
        vk::Buffer staging(allocator_, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, vk::MemoryUse::Upload);
        fill(reinterpret_cast<std::byte *>(staging.Mapped()));
        staging.Flush();
        VkBufferCopy region{0u, 0u, bytes};
        vkCmdCopyBuffer(Commands(), staging.Handle(), buffer.Handle(), 1u, &region);
        slots_[slot_].pending.push_back(std::move(staging));
    }
    const VkBuffer handle = buffer.Handle();
    retained_.push_back(std::move(buffer));
    return handle;
}

void VkLightMapBaker::Barrier() {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(Commands(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0u,
                         1u, &barrier, 0u, nullptr, 0u, nullptr);
}

void VkLightMapBaker::Bind(Binding binding, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize range) {
    buffers_[binding] = {buffer != VK_NULL_HANDLE ? buffer : dummy_.Handle(), offset, range};
}

void VkLightMapBaker::Push(VkPipelineBindPoint point) {
    std::array<VkWriteDescriptorSet, BindingCount> writes{};
    for (std::uint32_t index = 0u; index < BindingCount; ++index) {
        auto &write = writes[index];
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstBinding = index;
        write.descriptorCount = 1u;
        if (index == BindShadowMap) {
            write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            write.pImageInfo = &shadowInfo_;
        } else {
            write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            write.pBufferInfo = &buffers_[index];
        }
    }
    device_.cmdPushDescriptorSet(Commands(), point, layout_, 0u, BindingCount, writes.data());
}

bool VkLightMapBaker::ShaderModule(VkShaderStageFlagBits stage, const std::string &source,
                                   VkShaderModule *module, std::string *error) {
    std::vector<std::uint32_t> spirv;
    std::string message;
    if (!vk::CompileGlsl(stage, source, &spirv, &message)) {
        Error(error, "GPU light-map shader: " + message);
        return false;
    }
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = spirv.size() * sizeof(std::uint32_t);
    info.pCode = spirv.data();
    if (vkCreateShaderModule(device_.Handle(), &info, nullptr, module) != VK_SUCCESS) {
        Error(error, "GPU light-map shader module creation failed");
        return false;
    }
    modules_.push_back(*module);
    return true;
}

bool VkLightMapBaker::ShadowPipeline(bool orthographic, bool opaque, unsigned cull, VkPipeline *pipeline,
                                     std::string *error) {
    VkPipeline &slot = shadowPipelines_[orthographic ? 1u : 0u].pipelines[opaque ? 1u : 0u][cull];
    if (slot != VK_NULL_HANDLE) {
        *pipeline = slot;
        return true;
    }
    const auto start = std::chrono::steady_clock::now();
    std::string defines;
    if (orthographic) defines += "#define ORTHOGRAPHIC_SHADOW\n";
    if (opaque) defines += "#define OPAQUE_SHADOW\n";
    if (orthographic && earlyDepth_) defines += "#define EARLY_DEPTH\n";
    const bool ordered = !orthographic && interlock_;
    if (ordered) defines += "#extension GL_ARB_fragment_shader_interlock : require\n#define INTERLOCK\n";
    // Timing experiment: the fragment shader does nothing.
    if (std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_NO_FRAGMENTS") != nullptr) defines += "#define EXPERIMENT_DISCARD\n";
    const std::string common = (std::string("#version 450\n") + arithmeticDefines_) + defines + lightmap_gpu::Arithmetic + lightmap_gpu::Common;
    // Orthographic casters pull their triangles in the vertex shader; the
    // geometry shader (clipping) remains for perspective spot shadows.
    const bool pulled = orthographic;
    const bool expanded = !pulled && expandedSpot_;
    const std::string vertexSource = expanded
            ? common + "#define EXPANDED_SHADOW\n" + lightmap_gpu::ShadowVertex + lightmap_gpu::ShadowGeometry +
                    lightmap_gpu::ShadowExpandedMain
            : common + (pulled ? lightmap_gpu::GlobalShadowVertex : lightmap_gpu::ShadowVertex);
    VkShaderModule vertex = VK_NULL_HANDLE, geometry = VK_NULL_HANDLE, fragment = VK_NULL_HANDLE;
    if (!ShaderModule(VK_SHADER_STAGE_VERTEX_BIT, vertexSource, &vertex, error) ||
        (!pulled && !expanded &&
         !ShaderModule(VK_SHADER_STAGE_GEOMETRY_BIT, common + lightmap_gpu::ShadowGeometry, &geometry, error)) ||
        !ShaderModule(VK_SHADER_STAGE_FRAGMENT_BIT, common + lightmap_gpu::ShadowFragment, &fragment, error)) {
        return false;
    }
    std::array<VkPipelineShaderStageCreateInfo, 3u> stages{};
    std::vector<std::pair<VkShaderStageFlagBits, VkShaderModule>> modules{{VK_SHADER_STAGE_VERTEX_BIT, vertex}};
    if (!pulled && !expanded) modules.push_back({VK_SHADER_STAGE_GEOMETRY_BIT, geometry});
    modules.push_back({VK_SHADER_STAGE_FRAGMENT_BIT, fragment});
    for (std::size_t index = 0u; index < modules.size(); ++index) {
        stages[index].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[index].stage = modules[index].first;
        stages[index].module = modules[index].second;
        stages[index].pName = "main";
    }
    // Every caster vertex is pulled from the mesh buffers.
    VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = 1u;
    viewport.scissorCount = 1u;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.depthClampEnable = orthographic && earlyDepth_ ? VK_TRUE : VK_FALSE;
    raster.lineWidth = 1.0f;
    raster.cullMode = cull == 0u ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
    // Vulkan's signed area is GL's negated with the same row order: GL's
    // clockwise front is Vulkan's counter-clockwise.
    raster.frontFace = cull == 1u ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = ordered ? VK_FALSE : VK_TRUE;
    depth.depthWriteEnable = ordered ? VK_FALSE : VK_TRUE;
    depth.depthCompareOp = VK_COMPARE_OP_LESS;
    if (ordered) {
        // Only the queried texels (stencil 1) shade.
        depth.stencilTestEnable = VK_TRUE;
        depth.front = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_EQUAL, 0xffu, 0u, 1u};
        depth.back = depth.front;
    }
    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = ordered ? 0u : 1u;
    blend.pAttachments = &blendAttachment;
    const std::array<VkDynamicState, 2u> dynamicStates{{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR}};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = static_cast<std::uint32_t>(dynamicStates.size());
    dynamic.pDynamicStates = dynamicStates.data();
    const VkFormat colorFormat = VK_FORMAT_R32_SFLOAT;
    VkPipelineRenderingCreateInfoKHR rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR};
    rendering.colorAttachmentCount = ordered ? 0u : 1u;
    rendering.pColorAttachmentFormats = &colorFormat;
    rendering.depthAttachmentFormat = ordered ? VK_FORMAT_UNDEFINED : VK_FORMAT_D32_SFLOAT;
    rendering.stencilAttachmentFormat = ordered ? VK_FORMAT_S8_UINT : VK_FORMAT_UNDEFINED;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &rendering;
    info.stageCount = static_cast<std::uint32_t>(modules.size());
    info.pStages = stages.data();
    info.pVertexInputState = &input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = layout_;
    if (vkCreateGraphicsPipelines(device_.Handle(), VK_NULL_HANDLE, 1u, &info, nullptr, &slot) != VK_SUCCESS) {
        Error(error, "GPU light-map shadow pipeline creation failed");
        return false;
    }
    compileSeconds_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    *pipeline = slot;
    return true;
}

bool VkLightMapBaker::MaskPointPipeline(std::string *error) {
    if (maskPointPipeline_ != VK_NULL_HANDLE) return true;
    const auto start = std::chrono::steady_clock::now();
    VkShaderModule vertex = VK_NULL_HANDLE;
    if (!ShaderModule(VK_SHADER_STAGE_VERTEX_BIT,
                      std::string("#version 450\n") + arithmeticDefines_ + lightmap_gpu::Arithmetic +
                              lightmap_gpu::Common + lightmap_gpu::MaskPointVertex,
                      &vertex, error)) {
        return false;
    }
    VkPipelineShaderStageCreateInfo stage{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    stage.stage = VK_SHADER_STAGE_VERTEX_BIT;
    stage.module = vertex;
    stage.pName = "main";
    VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = 1u;
    viewport.scissorCount = 1u;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.stencilTestEnable = VK_TRUE;
    depth.front = {VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_REPLACE, VK_COMPARE_OP_ALWAYS, 0xffu,
                   0xffu, 1u};
    depth.back = depth.front;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    const std::array<VkDynamicState, 2u> dynamicStates{{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR}};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = static_cast<std::uint32_t>(dynamicStates.size());
    dynamic.pDynamicStates = dynamicStates.data();
    VkPipelineRenderingCreateInfoKHR rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR};
    rendering.stencilAttachmentFormat = VK_FORMAT_S8_UINT;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &rendering;
    info.stageCount = 1u;
    info.pStages = &stage;
    info.pVertexInputState = &input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = layout_;
    if (vkCreateGraphicsPipelines(device_.Handle(), VK_NULL_HANDLE, 1u, &info, nullptr, &maskPointPipeline_) !=
        VK_SUCCESS) {
        Error(error, "GPU light-map mask pipeline creation failed");
        return false;
    }
    compileSeconds_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    return true;
}

bool VkLightMapBaker::ComputePipeline(ComputeMode mode, VkPipeline *pipeline, std::string *error) {
    VkPipeline &slot = computePipelines_[mode];
    if (slot != VK_NULL_HANDLE) {
        *pipeline = slot;
        return true;
    }
    const auto start = std::chrono::steady_clock::now();
    VkShaderModule module = VK_NULL_HANDLE;
    const std::string source = std::string("#version 450\n") +
            (mode != ModeSpotBounds ? ""
             : subgroupBounds_ ? "#extension GL_KHR_shader_subgroup_arithmetic : require\n"
                                 "#extension GL_KHR_shader_subgroup_ballot : require\n"
                               : "#define NO_SUBGROUPS\n") +
            arithmeticDefines_ + "#define MODE " + std::to_string(mode) + "\n" +
            lightmap_gpu::Arithmetic + lightmap_gpu::Common +
            lightmap_gpu::ReceiverCompute;
    if (!ShaderModule(VK_SHADER_STAGE_COMPUTE_BIT, source, &module, error)) return false;
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = module;
    info.stage.pName = "main";
    info.layout = layout_;
    if (vkCreateComputePipelines(device_.Handle(), VK_NULL_HANDLE, 1u, &info, nullptr, &slot) != VK_SUCCESS) {
        Error(error, "GPU light-map compute pipeline creation failed");
        return false;
    }
    compileSeconds_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    *pipeline = slot;
    return true;
}

bool VkLightMapBaker::Dispatch(ComputeMode mode, const GpuPass &source, std::uint32_t count, std::string *error,
                               bool barrier) {
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (!ComputePipeline(mode, &pipeline, error)) return false;
    if (count == 0u) return true;
    GpuPass pass = source;
    const bool localMode = mode == ModeLocalAccumulate || mode == ModeLocalDirect || mode == ModeLocalFinish ||
            mode == ModeQueryMask || mode == ModeSpotBounds;
    if (localMode && generated_) {
        pass.flags[0] |= FlagGenerated;
        pass.sizes[3] = chartCount_;
        Bind(BindAux, chartTable_);
    }
    const Slice slice = UploadToArena(&pass, sizeof(pass));
    Bind(BindPass, slice.buffer, slice.offset, sizeof(pass));
    Bind(BindReceivers, receivers_);
    Bind(BindReferences, references_);
    VkCommandBuffer commands = Commands();
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    Push(VK_PIPELINE_BIND_POINT_COMPUTE);
    TimerBegin();
    const std::uint32_t groups = (count + 63u) / 64u;
    const std::uint32_t groupsX = std::min(groups, DispatchWidth);
    vkCmdDispatch(commands, groupsX, (groups + groupsX - 1u) / groupsX, 1u);
    TimerEnd(TimerCompute);
    if (barrier) Barrier();
    ++dispatches_;
    return true;
}

void VkLightMapBaker::TimerBegin() {
    if (timers_ == VK_NULL_HANDLE || timerCount_ + 2u > TimerCapacity) return;
    vkCmdWriteTimestamp(Commands(), VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, timers_, timerCount_);
}

void VkLightMapBaker::TimerEnd(TimerKind kind) {
    if (timers_ == VK_NULL_HANDLE || timerCount_ + 2u > TimerCapacity) return;
    vkCmdWriteTimestamp(Commands(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timers_, timerCount_ + 1u);
    timerCount_ += 2u;
    timerKinds_.push_back(kind);
}

void VkLightMapBaker::CollectStatistics() {
    if (statistics_ == VK_NULL_HANDLE || statisticsCount_ == 0u) return;
    std::vector<std::uint64_t> values(std::size_t(statisticsCount_) * 3u);
    if (vkGetQueryPoolResults(device_.Handle(), statistics_, 0u, statisticsCount_, values.size() * 8u, values.data(),
                              24u, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        for (std::size_t index = 0u; index < values.size(); ++index) statisticsTotals_[index % 3u] += values[index];
    }
    statisticsCount_ = 0u;
}

void VkLightMapBaker::CollectTimers() {
    if (timers_ == VK_NULL_HANDLE || timerCount_ == 0u) return;
    std::vector<std::uint64_t> values(timerCount_);
    if (vkGetQueryPoolResults(device_.Handle(), timers_, 0u, timerCount_, values.size() * 8u, values.data(), 8u,
                              VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        const double period = device_.Capabilities().timestampPeriodNs * 1.0e-6;
        for (std::size_t index = 0u; index < timerKinds_.size(); ++index) {
            gpuMilliseconds_[timerKinds_[index]] +=
                    static_cast<double>(values[index * 2u + 1u] - values[index * 2u]) * period;
        }
    }
    timerCount_ = 0u;
    timerKinds_.clear();
}

std::uint32_t VkLightMapBaker::AlphaTexture(const sandbox::PhysicsSandboxRenderTexture *source,
                                            std::string *error) {
    if (source == nullptr) return 0u;
    const auto found = alphaIndices_.find(source);
    if (found != alphaIndices_.end()) return found->second;
    const std::size_t count = std::max<std::size_t>(1u, source->mipLevels.size());
    const auto firstLevel = static_cast<std::uint32_t>(alphaLevels_.size());
    for (std::size_t level = 0u; level < count; ++level) {
        const auto width = source->mipLevels.empty() ? source->width : source->mipLevels[level].width;
        const auto height = source->mipLevels.empty() ? source->height : source->mipLevels[level].height;
        const auto &pixels = source->mipLevels.empty() ? source->rgbaPixels : source->mipLevels[level].rgbaPixels;
        if (width == 0u || height == 0u || pixels.size() != std::size_t(width) * height * 4u) {
            Error(error, "GPU light-map alpha image is invalid");
            return UINT32_MAX;
        }
        const auto offset = static_cast<std::uint32_t>(alphaBytes_.size());
        alphaLevels_.push_back({offset, width, height, 0u});
        // Stored as the GL upload was: source rows reversed, so the shader
        // reads row (height - 1 - y) of the flipped image = source row y.
        alphaBytes_.resize(offset + std::size_t(width) * height);
        for (std::uint32_t y = 0u; y < height; ++y) {
            const std::uint8_t *row = pixels.data() + std::size_t(height - 1u - y) * width * 4u;
            std::uint8_t *destination = alphaBytes_.data() + offset + std::size_t(y) * width;
            for (std::uint32_t x = 0u; x < width; ++x) destination[x] = row[x * 4u + 3u];
        }
        alphaBytes_.resize((alphaBytes_.size() + 3u) & ~std::size_t(3u), 0u);
    }
    const auto index = static_cast<std::uint32_t>(alphaTextures_.size());
    alphaTextures_.push_back({firstLevel, static_cast<std::uint32_t>(count), source->width, source->height});
    alphaIndices_.emplace(source, index);
    return index;
}

const VkLightMapBaker::MeshEntry &VkLightMapBaker::CasterMesh(const sandbox::PhysicsSandboxRenderMesh *mesh,
                                                              std::uint32_t uvIndex) {
    const auto key = std::make_pair(static_cast<const void *>(mesh), uvIndex);
    const auto found = meshes_.find(key);
    if (found != meshes_.end()) return found->second;
    MeshEntry entry;
    entry.firstVertex = static_cast<std::uint32_t>(meshVertices_.size() / 5u);
    entry.firstIndex = static_cast<std::uint32_t>(meshIndices_.size());
    entry.vertexCount = static_cast<std::uint32_t>(mesh->vertices.size());
    entry.triangleCount = static_cast<std::uint32_t>(mesh->indices.size() / 3u);
    for (const auto &vertex : mesh->vertices) {
        const auto &uv = uvIndex == 1u ? vertex.uv1 : uvIndex == 2u ? vertex.uv2 : vertex.uv0;
        meshVertices_.insert(meshVertices_.end(),
                             {vertex.position.x, vertex.position.y, vertex.position.z, uv.x, uv.y});
    }
    meshIndices_.insert(meshIndices_.end(), mesh->indices.begin(),
                        mesh->indices.begin() + std::size_t(entry.triangleCount) * 3u);
    return meshes_.emplace(key, entry).first->second;
}

void VkLightMapBaker::UploadCasterMeshes() {
    if (meshesUploaded_ == meshes_.size() && meshVertexBuffer_ != VK_NULL_HANDLE) return;
    meshVertexBuffer_ = DeviceBuffer(meshVertices_.data(), meshVertices_.size() * sizeof(float),
                                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    meshIndexBuffer_ = DeviceBuffer(meshIndices_.data(), meshIndices_.size() * sizeof(std::uint32_t),
                                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    meshesUploaded_ = meshes_.size();
    Barrier();
}

bool VkLightMapBaker::CasterRecord(const ShadowDraw &draw, std::uint32_t *index, std::string *error) {
    if (draw.casterId < casterIndices_.size() && casterIndices_[draw.casterId] != 0u) {
        *index = casterIndices_[draw.casterId] - 1u;
        return true;
    }
    if (draw.mesh == nullptr) {
        Error(error, "GPU light-map casters need meshes");
        return false;
    }
    GpuCaster record{};
    const MeshEntry &mesh = CasterMesh(draw.mesh, draw.uvIndex);
    record.mesh[0] = mesh.firstVertex;
    record.mesh[1] = mesh.firstIndex;
    record.mesh[2] = mesh.vertexCount;
    record.mesh[3] = mesh.triangleCount;
    std::memcpy(record.basisX, &draw.transform[0u], 3u * sizeof(float));
    std::memcpy(record.basisY, &draw.transform[3u], 3u * sizeof(float));
    std::memcpy(record.basisZ, &draw.transform[6u], 3u * sizeof(float));
    std::memcpy(record.translation, &draw.transform[9u], 3u * sizeof(float));
    record.caster[0] = draw.depthOffset;
    record.caster[1] = draw.localTransform ? 1.0f : 0.0f;
    record.bias[0] = draw.constantDepthBias;
    record.bias[1] = draw.slopeDepthBias;
    record.info[1] = draw.doubleSided ? 1u : 0u;
    record.info[2] = draw.alphaCompare;
    if (draw.alphaCompare != 6u) {
        const std::uint32_t alpha = AlphaTexture(draw.alpha, error);
        if (alpha == UINT32_MAX) return false;
        record.info[3] = alpha;
        record.alpha[0] = std::round(draw.alphaReference * 255.0f);
        record.alpha[1] = draw.lodBias;
        record.alpha[2] = draw.anisotropic ? 1.0f : 0.0f;
        record.alpha[3] = draw.alpha != nullptr && !draw.alpha->mipLevels.empty()
                ? static_cast<float>(draw.alpha->mipLevels.size() - 1u) : 0.0f;
        record.address[0] = static_cast<std::int32_t>(draw.address[0u]);
        record.address[1] = static_cast<std::int32_t>(draw.address[1u]);
        record.sourceSize[0] = draw.alpha != nullptr ? static_cast<float>(draw.alpha->width) : 1.0f;
        record.sourceSize[1] = draw.alpha != nullptr ? static_cast<float>(draw.alpha->height) : 1.0f;
    }
    *index = static_cast<std::uint32_t>(casterRecords_.size());
    casterRecords_.push_back(record);
    if (casterIndices_.size() <= draw.casterId) casterIndices_.resize(std::size_t(draw.casterId) + 1u, 0u);
    casterIndices_[draw.casterId] = *index + 1u;
    return true;
}

bool VkLightMapBaker::PrepareCasters(const std::vector<ShadowDraw> &draws, std::string *error) {
    for (const ShadowDraw &draw : draws) {
        std::uint32_t index = 0u;
        if (!CasterRecord(draw, &index, error)) return false;
    }
    UploadCasterMeshes();
    if (castersUploaded_ != casterRecords_.size()) {
        casterRecordBuffer_ = DeviceBuffer(casterRecords_.data(), casterRecords_.size() * sizeof(GpuCaster),
                                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        castersUploaded_ = casterRecords_.size();
        Barrier();
    }
    return UploadAlphaTextures(error);
}

bool VkLightMapBaker::UploadAlphaTextures(std::string *) {
    if (alphaUploaded_ == alphaTextures_.size() && alphaBytesBuffer_ != VK_NULL_HANDLE) return true;
    alphaBytesBuffer_ = DeviceBuffer(alphaBytes_.data(), alphaBytes_.size(), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    alphaTexturesBuffer_ = DeviceBuffer(alphaTextures_.data(), alphaTextures_.size() * 16u,
                                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    alphaLevelsBuffer_ = DeviceBuffer(alphaLevels_.data(), alphaLevels_.size() * 16u,
                                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    alphaUploaded_ = alphaTextures_.size();
    Barrier();
    return true;
}

bool VkLightMapBaker::SetGeometry(const std::vector<Vertex> &vertices, const std::vector<Receiver> &receivers,
                                  const std::vector<std::uint8_t> &rgba, std::string *error) {
    // Empty rgba keeps the atlas the GPU already holds.
    if (!rgba.empty() && rgba.size() != std::size_t(atlas_) * atlas_ * 4u) {
        Error(error, "GPU light-map geometry size is invalid");
        return false;
    }
    for (const auto &r : receivers) {
        if (r.pixel >= std::uint64_t(atlas_) * atlas_) {
            Error(error, "GPU light-map receiver is outside the atlas");
            return false;
        }
    }
    using Row = std::array<float, 4u>;
    receivers_ = DeviceBuffer(std::max<std::size_t>(receivers.size(), 1u) * 4u * sizeof(Row),
                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, [&](std::byte *mapped) {
        auto *data = reinterpret_cast<Row *>(mapped);
        if (receivers.empty()) data[0] = data[1] = data[2] = data[3] = Row{};
        for (std::size_t i = 0u; i < receivers.size(); ++i) {
            const auto &r = receivers[i];
            data[i * 4u] = {r.position[0u], r.position[1u], r.position[2u], 0.0f};
            std::memcpy(&data[i * 4u][3u], &r.pixel, sizeof(r.pixel));
            data[i * 4u + 1u] = {r.normal[0u], r.normal[1u], r.normal[2u], r.primary ? 1.0f : 0.0f};
            data[i * 4u + 2u] = {r.directPosition[0u], r.directPosition[1u], r.directPosition[2u], 0.0f};
            data[i * 4u + 3u] = {r.directNormal[0u], r.directNormal[1u], r.directNormal[2u],
                                 r.ambientEligible ? 1.0f : 0.0f};
        }
    });
    receiverCount_ = receivers.size();
    if (!vertices.empty()) {
        localVertices_ = DeviceBuffer(vertices.data(), vertices.size() * sizeof(Vertex),
                                      VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    }
    localVertexCount_ = vertices.size();
    if (!rgba.empty()) {
        const Slice initial = UploadToArena(rgba.data(), rgba.size());
        VkBufferCopy region{initial.offset, 0u, rgba.size()};
        vkCmdCopyBuffer(Commands(), initial.buffer, atlasBuffer_.Handle(), 1u, &region);
    }
    Barrier();
    return true;
}

bool VkLightMapBaker::SetCasters(const std::vector<Vertex> &vertices, const std::vector<CasterTriangle> &triangles,
                                 std::string *error) {
    if (triangles.size() * 3u != vertices.size()) {
        Error(error, "GPU global caster geometry is invalid");
        return false;
    }
    std::vector<std::array<float, 4u>> data(std::max<std::size_t>(triangles.size(), 1u) * 4u);
    for (std::size_t i = 0u; i < triangles.size(); ++i) {
        const auto &t = triangles[i];
        data[i * 4u] = {t.position[0u], t.position[1u], t.position[2u], t.depthOffset};
        data[i * 4u + 1u] = {t.edge1[0u], t.edge1[1u], t.edge1[2u], t.uv[0u]};
        data[i * 4u + 2u] = {t.edge2[0u], t.edge2[1u], t.edge2[2u], t.uv[1u]};
        data[i * 4u + 3u] = {t.uvEdge1[0u], t.uvEdge1[1u], t.uvEdge2[0u], t.uvEdge2[1u]};
    }
    GlobalCasters casters;
    casters.vertices = DeviceBuffer(vertices.data(), vertices.size() * sizeof(Vertex),
                                    VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    casters.triangles = DeviceBuffer(data.data(), data.size() * sizeof(data[0u]),
                                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    casters.vertexCount = vertices.size();
    globalCasters_.push_back(casters);
    Barrier();
    return true;
}

bool VkLightMapBaker::MaybeFlush(std::string *error) {
    if (passesSinceFlush_ < passesPerChunk_) return true;
    if (!overlap_) return Flush(error);
    // Submit this chunk and record the next one while it runs: wait only
    // for the chunk before it, whose slot the next recording takes.
    const auto start = std::chrono::steady_clock::now();
    const bool flushed = Submit(error) && WaitSlot(slots_[slot_], error);
    flushSeconds_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    return flushed;
}

bool VkLightMapBaker::RenderShadowPass(const std::vector<ShadowDraw> &draws,
                                       const GlobalShadowProjection *projection, std::string *error) {
    if (!MaybeFlush(error)) return false;
    ++passesSinceFlush_;
    const auto start = std::chrono::steady_clock::now();
    const double compileBefore = compileSeconds_;
    const Slice drawSlice = Arena(std::max<std::size_t>(draws.size(), 1u) * sizeof(GpuDraw));
    auto *records = reinterpret_cast<GpuDraw *>(drawSlice.mapped);
    std::vector<std::uint32_t> triangleCounts(draws.size());
    bool newCasters = false;
    for (std::size_t index = 0u; index < draws.size(); ++index) {
        const ShadowDraw &draw = draws[index];
        std::uint32_t caster = 0u;
        const std::size_t before = casterRecords_.size();
        if (!CasterRecord(draw, &caster, error)) return false;
        newCasters = newCasters || casterRecords_.size() != before;
        GpuDraw record;
        for (std::size_t row = 0u; row < 5u; ++row)
            std::memcpy(record.rows[row], draw.rows[row].data(), sizeof(record.rows[row]));
        std::memcpy(record.colorYRow, draw.colorYRow.data(), sizeof(record.colorYRow));
        record.ref[0] = caster;
        record.ref[1] = record.ref[2] = record.ref[3] = 0u;
        std::memcpy(&records[index], &record, sizeof(record));
        triangleCounts[index] = casterRecords_[caster].mesh[3];
    }
    if (newCasters && !PrepareCasters({}, error)) return false;

    GpuPass pass{};
    pass.sizes[0] = shadow_;
    pass.sizes[1] = atlas_;
    pass.sizes[2] = projection == nullptr && useQueryMask_ && !interlock_ ? 1u : 0u;
    if (projection != nullptr) {
        Copy4(pass.center, projection->center);
        Copy4(pass.side, projection->side);
        Copy4(pass.up, projection->up);
        Copy4(pass.direction, projection->direction);
        const float size = static_cast<float>(shadow_);
        pass.pixelParameters[0] = -(size - 2.0f) * 0.5f / size;
        pass.pixelParameters[1] = 0.5f / size + 0.5f;
        pass.pixelParameters[2] = projection->halfExtent[0u];
        pass.pixelParameters[3] = projection->halfExtent[1u];
        pass.depth[0] = projection->nearZ;
        pass.depth[1] = projection->depthRange;
        pass.depth[2] = projection->inverseDepthRange;
        pass.pixelsPerWorld[0] = projection->pixelsPerWorld[0u];
        pass.pixelsPerWorld[1] = projection->pixelsPerWorld[1u];
    }
    const Slice passSlice = UploadToArena(&pass, sizeof(pass));

    VkCommandBuffer commands = Commands();
    TimerBegin();
    VkRenderingAttachmentInfoKHR color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR};
    color.imageView = shadowColor_->View();
    color.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color.float32[0] = 1.0f;
    VkRenderingAttachmentInfoKHR depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR};
    depth.imageView = shadowDepth_->View();
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth.clearValue.depthStencil.depth = 1.0f;
    // Ordered spot passes: stencil only, cleared to zero.
    const bool ordered = projection == nullptr && interlock_;
    VkRenderingAttachmentInfoKHR stencil{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR};
    if (ordered) {
        stencil.imageView = shadowStencil_->View();
        stencil.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        stencil.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        stencil.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    }
    VkRenderingInfoKHR rendering{VK_STRUCTURE_TYPE_RENDERING_INFO_KHR};
    // A spot pass only needs the texels its receivers read.
    const VkRect2D area = projection == nullptr && spotRect_.extent.width != 0u ? spotRect_
                                                                               : VkRect2D{{0, 0}, {shadow_, shadow_}};
    rendering.renderArea = area;
    rendering.layerCount = 1u;
    rendering.colorAttachmentCount = ordered ? 0u : 1u;
    rendering.pColorAttachments = &color;
    rendering.pDepthAttachment = ordered ? nullptr : &depth;
    rendering.pStencilAttachment = ordered ? &stencil : nullptr;
    const bool countPass = statistics_ != VK_NULL_HANDLE && projection == nullptr &&
            statisticsCount_ < StatisticsCapacity;
    if (countPass) vkCmdBeginQuery(commands, statistics_, statisticsCount_, 0u);
    device_.cmdBeginRendering(commands, &rendering);
    // GL's glViewport(1, 1, size - 2, size - 2) for D3D's pixel-centre fixup.
    VkViewport viewport{1.0f, 1.0f, static_cast<float>(shadow_ - 2u), static_cast<float>(shadow_ - 2u),
                        0.0f, 1.0f};
    VkRect2D scissor = area;
    vkCmdSetViewport(commands, 0u, 1u, &viewport);
    vkCmdSetScissor(commands, 0u, 1u, &scissor);
    Bind(BindPass, passSlice.buffer, passSlice.offset, sizeof(GpuPass));
    Bind(BindDraws, drawSlice.buffer, drawSlice.offset, drawSlice.size);
    Bind(BindVertices, meshVertexBuffer_);
    Bind(BindIndices, meshIndexBuffer_);
    Bind(BindCasterRecords, casterRecordBuffer_);
    Bind(BindCounter, projection == nullptr && useQueryMask_ ? queryMask_ : VK_NULL_HANDLE);
    Bind(BindAlphaBytes, alphaBytesBuffer_);
    Bind(BindAlphaTextures, alphaTexturesBuffer_);
    Bind(BindAlphaLevels, alphaLevelsBuffer_);
    // Consecutive draws of one pipeline go out as one draw: the vertex
    // shader finds each vertex's draw record (shadowRunDraw), so the
    // triangles keep their order, which decides equal-depth ties.
    std::uint32_t runStart = 0u, runEnd = 0u, runVertices = 0u;
    const auto flushRun = [&]() {
        if (runEnd == runStart) return;
        records[runStart].ref[2] = runEnd;
        if (runVertices != 0u) vkCmdDraw(commands, runVertices, 1u, 0u, runStart);
        runStart = runEnd;
        runVertices = 0u;
    };
    VkPipeline bound = VK_NULL_HANDLE;
    bool pushed = false;
    if (ordered) {
        if (!MaskPointPipeline(error)) {
            device_.cmdEndRendering(commands);
            return false;
        }
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, maskPointPipeline_);
        bound = maskPointPipeline_;
        Push(VK_PIPELINE_BIND_POINT_GRAPHICS);
        pushed = true;
        const VkViewport full{0.0f, 0.0f, static_cast<float>(shadow_), static_cast<float>(shadow_), 0.0f, 1.0f};
        vkCmdSetViewport(commands, 0u, 1u, &full);
        const VkDeviceSize words = (VkDeviceSize(shadow_) * shadow_ + 31u) / 32u;
        vkCmdDrawIndirect(commands, queryMask_, (words + 8u) * 4u, 1u, sizeof(VkDrawIndirectCommand));
        vkCmdSetViewport(commands, 0u, 1u, &viewport);
    }
    const std::uint32_t verticesPerTriangle = projection == nullptr && expandedSpot_ ? 21u : 3u;
    for (std::size_t index = 0u; index < draws.size(); ++index) {
        const ShadowDraw &draw = draws[index];
        if (draw.count == 0u) {
            // Inside a run it takes no vertices; outside one, nothing reads it.
            if (runEnd != runStart) {
                records[index].ref[1] = runVertices;
                runEnd = static_cast<std::uint32_t>(index) + 1u;
            }
            continue;
        }
        const bool opaque = draw.alphaCompare == 6u;
        const unsigned cull = projection != nullptr || draw.doubleSided ? 0u : (draw.clockwise ? 1u : 2u);
        VkPipeline pipeline = VK_NULL_HANDLE;
        if (!ShadowPipeline(projection != nullptr, opaque, cull, &pipeline, error)) {
            device_.cmdEndRendering(commands);
            return false;
        }
        if (pipeline != bound) {
            flushRun();
            vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            bound = pipeline;
            if (!pushed) {
                Push(VK_PIPELINE_BIND_POINT_GRAPHICS);
                pushed = true;
            }
        }
        if (runEnd == runStart || separateDraws_) {
            flushRun();
            runStart = static_cast<std::uint32_t>(index);
        }
        records[index].ref[1] = runVertices;
        runVertices += triangleCounts[index] * verticesPerTriangle;
        runEnd = static_cast<std::uint32_t>(index) + 1u;
    }
    flushRun();
    device_.cmdEndRendering(commands);
    if (countPass) vkCmdEndQuery(commands, statistics_, statisticsCount_++);
    TimerEnd(TimerShadow);
    Barrier();
    ++shadowPasses_;
    shadowDraws_ += draws.size();
    recordSeconds_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() -
            (compileSeconds_ - compileBefore);
    return true;
}

bool VkLightMapBaker::RenderSpotShadow(const std::vector<ShadowDraw> &draws, const LightSample &sample,
                                       std::string *error) {
    // No receiver lit: nothing reads this sample's map.
    if (sample.hasRect && (sample.rect[0] > sample.rect[2] || sample.rect[1] > sample.rect[3])) return true;
    // As the GL bake: a query mask pays when the light reads few texels.
    // Ordered passes always take the mask: it sets the queried texels'
    // stencil, depth and colour.
    useQueryMask_ = interlock_ || (queryMasks_ && !draws.empty() &&
            std::uint64_t(referenceCount_) * 4u < std::uint64_t(shadow_) * shadow_);
    if (useQueryMask_) {
        const VkDeviceSize words = (VkDeviceSize(shadow_) * shadow_ + 31u) / 32u;
        if (queryMask_ == VK_NULL_HANDLE) {
            // After the mask: statistics (minimum x, y, maximum x, y,
            // marked count), the point pass's indirect draw, its texels and
            // the ordered passes' depth per texel.
            queryMask_ = DeviceBuffer(nullptr, (words + 12u + 2u * VkDeviceSize(shadow_) * shadow_) * 4u,
                                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                              VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
        }
        vkCmdFillBuffer(Commands(), queryMask_, 0u, words * 4u, 0u);
        if (interlock_) {
            const std::uint32_t draw[4] = {0u, 1u, 0u, 0u};
            vkCmdUpdateBuffer(Commands(), queryMask_, (words + 8u) * 4u, sizeof(draw), draw);
        }
        if (maskStatistics_) {
            vkCmdFillBuffer(Commands(), queryMask_, words * 4u, 8u, 0xffffffffu);
            vkCmdFillBuffer(Commands(), queryMask_, words * 4u + 8u, 12u, 0u);
        }
        Barrier();
        GpuPass pass{};
        for (std::size_t row = 0u; row < 3u; ++row)
            std::memcpy(pass.textureRows[row], sample.textureRows[row].data(), sizeof(pass.textureRows[row]));
        Copy4(pass.lightPositionRadius, sample.position, sample.radius);
        Copy4(pass.lightDirectionInner, sample.direction, sample.innerCosine);
        Copy4(pass.lightColorOuter, sample.color, sample.outerCosine);
        pass.flags[0] = (sample.spot ? FlagSpot : 0u) | (sample.direct ? FlagDirect : 0u);
        pass.flags[1] = sample.index;
        pass.flags[2] = referenceCount_;
        pass.sizes[0] = shadow_;
        pass.sizes[1] = atlas_;
        pass.flags[3] = maskStatistics_ ? 1u : 0u;
        pass.sizes[2] = interlock_ ? 1u : 0u;
        Bind(BindCounter, queryMask_);
        if (!Dispatch(ModeQueryMask, pass, referenceCount_, error)) return false;
        if (maskStatistics_ && maskSamples_ < MaskStatisticsCapacity) {
            if (!maskReadback_) {
                maskReadback_ = vk::Buffer(allocator_, MaskStatisticsCapacity * 32u, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                           vk::MemoryUse::Readback);
            }
            VkBufferCopy region{words * 4u, VkDeviceSize(maskSamples_) * 32u, 20u};
            vkCmdCopyBuffer(Commands(), queryMask_, maskReadback_.Handle(), 1u, &region);
            Barrier();
            ++maskSamples_;
        }
    }
    spotRect_ = {};
    if (sample.hasRect) {
        const auto &r = sample.rect;
        spotRect_ = {{r[0], r[1]}, {std::uint32_t(r[2] - r[0] + 1), std::uint32_t(r[3] - r[1] + 1)}};
    }
    // Ordered and without casters: the mask pass set the queried texels.
    const bool result = interlock_ && draws.empty() ? true : RenderShadowPass(draws, nullptr, error);
    useQueryMask_ = false;
    spotRect_ = {};
    return result;
}

void VkLightMapBaker::ClearLight() {
    vkCmdFillBuffer(Commands(), accumulationBuffer_.Handle(), 0u, VK_WHOLE_SIZE, 0u);
    Barrier();
    lightOpen_ = true;
}

bool VkLightMapBaker::SetGeometryWithReceiverCharts(const std::vector<Vertex> &vertices,
                                                     const std::vector<Receiver> &receivers,
                                                     const std::vector<std::uint32_t> &charts,
                                                     const std::vector<std::uint8_t> &rgba, std::string *error) {
    if (charts.size() != receivers.size()) {
        Error(error, "GPU receiver charts do not match the receivers");
        return false;
    }
    if (!SetGeometry(vertices, receivers, rgba, error)) return false;
    std::vector<ReceiverRef> candidates;
    candidates.reserve(receivers.size());
    for (std::size_t index = 0u; index < receivers.size(); ++index) {
        if (receivers[index].primary) candidates.push_back({static_cast<std::uint32_t>(index), charts[index]});
    }
    candidates_ = DeviceBuffer(candidates.data(), candidates.size() * sizeof(ReceiverRef),
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    candidateCount_ = static_cast<std::uint32_t>(candidates.size());
    Barrier();
    return true;
}

bool VkLightMapBaker::BeginGeneratedLight(const std::vector<std::uint32_t> &chartFirstSamples, bool spot,
                                          const LightReceiverBounds &, std::string *error) {
    if (candidates_ == VK_NULL_HANDLE) {
        Error(error, "GPU generated light has no receiver charts");
        return false;
    }
    static_cast<void>(spot);
    references_ = candidates_;
    referenceCount_ = candidateCount_;
    chartTable_ = DeviceBuffer(chartFirstSamples.data(), chartFirstSamples.size() * sizeof(std::uint32_t),
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    Barrier();
    chartCount_ = static_cast<std::uint32_t>(chartFirstSamples.size());
    generated_ = true;
    ClearLight();
    return true;
}

bool VkLightMapBaker::UseReferences(const std::vector<ReceiverRef> &receivers, std::string *error) {
    generated_ = false;
    const auto cached = referenceCache_.find(&receivers);
    if (cached != referenceCache_.end() && cached->second.second == receivers.size()) {
        references_ = cached->second.first;
        referenceCount_ = cached->second.second;
        return true;
    }
    if (std::any_of(receivers.begin(), receivers.end(),
                    [&](const ReceiverRef &r) { return r.index >= receiverCount_; })) {
        Error(error, "GPU light-map light receiver list is invalid");
        return false;
    }
    static_assert(sizeof(ReceiverRef) == 8u, "receiver reference layout");
    references_ = DeviceBuffer(receivers.data(), receivers.size() * sizeof(ReceiverRef),
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    referenceCount_ = static_cast<std::uint32_t>(receivers.size());
    referenceCache_[&receivers] = {references_, referenceCount_};
    Barrier();
    return true;
}

bool VkLightMapBaker::BeginLight(const std::vector<ReceiverRef> &receivers, std::string *error,
                                 const LightReceiverBounds *) {
    if (!UseReferences(receivers, error)) return false;
    ClearLight();
    return true;
}

bool VkLightMapBaker::SelectLight(const std::vector<ReceiverRef> *receivers,
                                  const std::vector<std::uint32_t> *chartFirstSamples, bool,
                                  std::string *error) {
    if (receivers != nullptr) return UseReferences(*receivers, error);
    if (candidates_ == VK_NULL_HANDLE || chartFirstSamples == nullptr) {
        Error(error, "GPU generated light has no receiver charts");
        return false;
    }
    references_ = candidates_;
    referenceCount_ = candidateCount_;
    chartTable_ = DeviceBuffer(chartFirstSamples->data(), chartFirstSamples->size() * sizeof(std::uint32_t),
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    Barrier();
    chartCount_ = static_cast<std::uint32_t>(chartFirstSamples->size());
    generated_ = true;
    return true;
}

bool VkLightMapBaker::QuerySpotBounds(const LightSample &sample, std::string *error) {
    const std::uint32_t slot = spotBoundsCount_ % SpotBoundsChunk;
    if (slot == 0u) {
        // Minima start at UINT_MAX, maxima and tiles at zero.
        const VkDeviceSize half = VkDeviceSize(SpotBoundsChunk) * 8u;
        const VkDeviceSize tiles = VkDeviceSize(SpotBoundsChunk) * 512u;
        VkBuffer chunk = DeviceBuffer(nullptr, half * 2u + tiles,
                                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        vkCmdFillBuffer(Commands(), chunk, 0u, half, 0xffffffffu);
        vkCmdFillBuffer(Commands(), chunk, half, half + tiles, 0u);
        Barrier();
        spotBoundsChunks_.push_back(chunk);
    }
    ++spotBoundsCount_;
    GpuPass pass{};
    for (std::size_t row = 0u; row < 3u; ++row)
        std::memcpy(pass.textureRows[row], sample.textureRows[row].data(), sizeof(pass.textureRows[row]));
    Copy4(pass.lightPositionRadius, sample.position, sample.radius);
    Copy4(pass.lightDirectionInner, sample.direction, sample.innerCosine);
    Copy4(pass.lightColorOuter, sample.color, sample.outerCosine);
    pass.flags[0] = (sample.spot ? FlagSpot : 0u) | (sample.direct ? FlagDirect : 0u);
    pass.flags[1] = sample.index;
    pass.flags[2] = referenceCount_;
    pass.flags[3] = slot;
    pass.sizes[0] = shadow_;
    pass.sizes[1] = atlas_;
    pass.sizes[2] = SpotBoundsChunk;
    Bind(BindCounter, spotBoundsChunks_.back());
    // Each sample's bounds are their own slot (atomics): consecutive
    // queries run together; ReadSpotBounds and the next light's uploads
    // place the barrier.
    return Dispatch(ModeSpotBounds, pass, referenceCount_, error, false);
}

bool VkLightMapBaker::ReadSpotBounds(std::vector<SpotBounds> *bounds, std::string *error) {
    bounds->assign(spotBoundsCount_, SpotBounds{});
    if (spotBoundsCount_ == 0u) return true;
    const VkDeviceSize chunkBytes = VkDeviceSize(SpotBoundsChunk) * (16u + 512u);
    vk::Buffer target(allocator_, chunkBytes * spotBoundsChunks_.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                      vk::MemoryUse::Readback);
    Barrier();
    for (std::size_t chunk = 0u; chunk < spotBoundsChunks_.size(); ++chunk) {
        VkBufferCopy region{0u, chunkBytes * chunk, chunkBytes};
        vkCmdCopyBuffer(Commands(), spotBoundsChunks_[chunk], target.Handle(), 1u, &region);
    }
    if (!Flush(error)) return false;
    target.Invalidate();
    const auto *words = reinterpret_cast<const std::uint32_t *>(target.Mapped());
    for (std::uint32_t index = 0u; index < spotBoundsCount_; ++index) {
        const std::uint32_t *chunk = words + std::size_t(index / SpotBoundsChunk) * SpotBoundsChunk * (4u + 128u);
        const std::uint32_t slot = index % SpotBoundsChunk;
        const std::uint32_t *minimum = chunk + slot * 2u;
        const std::uint32_t *maximum = chunk + SpotBoundsChunk * 2u + slot * 2u;
        if (minimum[0] > maximum[0] || minimum[1] > maximum[1]) continue;
        auto &entry = (*bounds)[index];
        entry.rect = {{std::int32_t(minimum[0]), std::int32_t(minimum[1]), std::int32_t(maximum[0]),
                       std::int32_t(maximum[1])}};
        std::memcpy(entry.tiles.data(), chunk + SpotBoundsChunk * 4u + slot * 128u, sizeof(entry.tiles));
    }
    spotBoundsChunks_.clear();
    spotBoundsCount_ = 0u;
    return true;
}

bool VkLightMapBaker::Accumulate(const LightSample &sample, std::string *error) {
    if (!lightOpen_ || !(sample.radius > 0.0f)) {
        Error(error, "GPU light-map light has not been initialized");
        return false;
    }
    GpuPass pass{};
    for (std::size_t row = 0u; row < 3u; ++row)
        std::memcpy(pass.textureRows[row], sample.textureRows[row].data(), sizeof(pass.textureRows[row]));
    std::memcpy(pass.receiverDepthRow, sample.receiverDepthRow.data(), sizeof(pass.receiverDepthRow));
    Copy4(pass.lightPositionRadius, sample.position, sample.radius);
    Copy4(pass.lightDirectionInner, sample.direction, sample.innerCosine);
    Copy4(pass.lightColorOuter, sample.color, sample.outerCosine);
    pass.sampleDirectionScale[3] = sample.scale;
    pass.flags[0] = (sample.spot ? FlagSpot : 0u) | (sample.shadowed ? FlagShadowed : 0u) |
            (sample.direct ? FlagDirect : 0u);
    pass.flags[1] = sample.index;
    pass.flags[2] = referenceCount_;
    pass.sizes[0] = shadow_;
    pass.sizes[1] = atlas_;
    return Dispatch(sample.direct ? ModeLocalDirect : ModeLocalAccumulate, pass, referenceCount_, error);
}

bool VkLightMapBaker::FinishLight(const std::array<float, 3u> &color, std::string *error) {
    if (!lightOpen_) {
        Error(error, "GPU light-map light has not been initialized");
        return false;
    }
    GpuPass pass{};
    Copy4(pass.lightColorOuter, color);
    pass.flags[1] = UINT32_MAX;
    pass.flags[2] = referenceCount_;
    pass.sizes[0] = shadow_;
    pass.sizes[1] = atlas_;
    lightOpen_ = false;
    return Dispatch(ModeLocalFinish, pass, referenceCount_, error);
}

bool VkLightMapBaker::AccumulateGlobal(const GlobalLightSample &sample, std::string *error) {
    if (!lightOpen_) {
        Error(error, "GPU global accumulation has not been initialized");
        return false;
    }
    GpuPass pass{};
    for (std::size_t row = 0u; row < 3u; ++row)
        std::memcpy(pass.textureRows[row], sample.textureRows[row].data(), sizeof(pass.textureRows[row]));
    Copy4(pass.sampleDirectionScale, sample.direction, sample.scale);
    pass.flags[0] = (sample.ambient ? FlagAmbient : 0u) | (sample.directionalMask ? FlagDirectionalMask : 0u) |
            (sample.shadowed ? FlagShadowed : 0u);
    pass.flags[1] = UINT32_MAX;
    pass.flags[2] = referenceCount_;
    pass.sizes[0] = shadow_;
    pass.sizes[1] = atlas_;
    return Dispatch(ModeGlobalAccumulate, pass, referenceCount_, error);
}

bool VkLightMapBaker::FinishGlobal(unsigned channel, const std::vector<std::uint8_t> &powerCurve,
                                   std::string *error) {
    if (!lightOpen_ || channel >= globalChannelDone_.size() || powerCurve.size() != 65536u ||
        globalChannelDone_[channel]) {
        Error(error, "GPU global power mapping is invalid or repeats a bake-local channel");
        return false;
    }
    const Slice table = UploadToArena(powerCurve.data(), powerCurve.size());
    Bind(BindAux, table.buffer, table.offset, table.size);
    GpuPass pass{};
    pass.flags[1] = UINT32_MAX;
    pass.flags[2] = referenceCount_;
    pass.flags[3] = channel;
    pass.sizes[0] = shadow_;
    pass.sizes[1] = atlas_;
    globalChannelDone_[channel] = true;
    lightOpen_ = false;
    return Dispatch(ModeGlobalFinish, pass, referenceCount_, error);
}

bool VkLightMapBaker::FinishGlobalRgb(const std::array<AmbientCubeFace, 6u> &cube,
                                      const std::array<float, 3u> &directionalColor, bool isolateLocal,
                                      std::string *error) {
    if (!lightOpen_ || rgbDone_) {
        Error(error, "GPU RGB global mapping is invalid or repeats a bake-local base pass");
        return false;
    }
    GpuPass pass{};
    std::vector<std::uint8_t> pixels;
    for (std::size_t face = 0u; face < cube.size(); ++face) {
        const auto &source = cube[face];
        if (source.rgba == nullptr || source.width == 0u || source.height == 0u ||
            std::uint64_t(source.width) * source.height * 4u != source.rgba->size()) {
            continue;
        }
        pass.cubeFaces[face][0] = static_cast<std::int32_t>(pixels.size() / 4u);
        pass.cubeFaces[face][1] = static_cast<std::int32_t>(source.width);
        pass.cubeFaces[face][2] = static_cast<std::int32_t>(source.height);
        pixels.insert(pixels.end(), source.rgba->begin(), source.rgba->end());
    }
    if (pixels.empty()) pixels.resize(4u);
    const Slice table = UploadToArena(pixels.data(), pixels.size());
    Bind(BindAux, table.buffer, table.offset, table.size);
    Copy4(pass.directionalColor, directionalColor);
    pass.flags[0] = isolateLocal ? FlagIsolateLocal : 0u;
    pass.flags[1] = UINT32_MAX;
    pass.flags[2] = referenceCount_;
    pass.sizes[0] = shadow_;
    pass.sizes[1] = atlas_;
    rgbDone_ = true;
    lightOpen_ = false;
    return Dispatch(ModeGlobalRgbFinish, pass, referenceCount_, error);
}

bool VkLightMapBaker::Readback(std::vector<std::uint8_t> *rgba, std::string *error) {
    if (rgba == nullptr) return false;
    const VkDeviceSize bytes = VkDeviceSize(atlas_) * atlas_ * 4u;
    if (!readback_ || readback_.Size() < bytes) {
        readback_ = vk::Buffer(allocator_, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUse::Readback);
    }
    VkBufferCopy region{0u, 0u, bytes};
    vkCmdCopyBuffer(Commands(), atlasBuffer_.Handle(), readback_.Handle(), 1u, &region);
    if (!Flush(error)) return false;
    readback_.Invalidate();
    rgba->resize(bytes);
    std::memcpy(rgba->data(), readback_.Mapped(), bytes);
    return true;
}

bool VkLightMapBaker::ReadAccumulation(std::vector<std::uint16_t> *units, std::string *error) {
    if (units == nullptr) return false;
    const VkDeviceSize texels = VkDeviceSize(atlas_) * atlas_;
    vk::Buffer target(allocator_, texels * 4u, VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUse::Readback);
    VkBufferCopy region{0u, 0u, texels * 4u};
    vkCmdCopyBuffer(Commands(), accumulationBuffer_.Handle(), target.Handle(), 1u, &region);
    if (!Flush(error)) return false;
    target.Invalidate();
    units->resize(texels);
    const auto *source = reinterpret_cast<const std::uint32_t *>(target.Mapped());
    for (VkDeviceSize i = 0u; i < texels; ++i) (*units)[i] = static_cast<std::uint16_t>(source[i]);
    return true;
}

bool VkLightMapBaker::ReadShadowPixel(int x, int y, float *depth, std::string *error) {
    if (depth == nullptr || x < 0 || y < 0 || x >= int(shadow_) || y >= int(shadow_)) {
        Error(error, "GPU light-map shadow pixel is outside the map");
        return false;
    }
    vk::Buffer target(allocator_, 4u, VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUse::Readback);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
    region.imageOffset = {x, y, 0};
    region.imageExtent = {1u, 1u, 1u};
    vkCmdCopyImageToBuffer(Commands(), shadowColor_->Handle(), VK_IMAGE_LAYOUT_GENERAL, target.Handle(), 1u,
                           &region);
    Barrier();
    if (!Flush(error)) return false;
    target.Invalidate();
    std::memcpy(depth, target.Mapped(), sizeof(float));
    return true;
}

bool VkLightMapBaker::BeginAllReceivers(std::string *error) {
    if (rasterReferences_ == VK_NULL_HANDLE) {
        Error(error, "GPU receivers have not been rasterized");
        return false;
    }
    references_ = rasterReferences_;
    referenceCount_ = rasterReceiverCount_;
    ClearLight();
    return true;
}

bool VkLightMapBaker::ReadRasterReceivers(std::vector<Receiver> *receivers, std::vector<std::uint32_t> *charts,
                                          std::vector<std::uint32_t> *overlapEnds,
                                          std::vector<RasterFragment> *overlaps, std::string *error) {
    if (rasterReceivers_ == VK_NULL_HANDLE || receivers == nullptr) {
        Error(error, "GPU receivers have not been rasterized");
        return false;
    }
    const VkDeviceSize receiverBytes = VkDeviceSize(std::max(rasterReceiverCount_, 1u)) * 64u;
    const VkDeviceSize cursorBytes = rasterKeptOverlaps_ ? VkDeviceSize(std::max(rasterReceiverCount_, 1u)) * 4u : 0u;
    const VkDeviceSize overlapBytes = rasterKeptOverlaps_ ? VkDeviceSize(std::max(rasterOverlapCount_, 1u)) * 80u : 0u;
    vk::Buffer read(allocator_, receiverBytes + cursorBytes + overlapBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                    vk::MemoryUse::Readback);
    const VkBufferCopy receiverRegion{0u, 0u, receiverBytes};
    vkCmdCopyBuffer(Commands(), rasterReceivers_, read.Handle(), 1u, &receiverRegion);
    if (rasterKeptOverlaps_) {
        const VkBufferCopy cursorRegion{0u, receiverBytes, cursorBytes};
        vkCmdCopyBuffer(Commands(), rasterCursors_, read.Handle(), 1u, &cursorRegion);
        const VkBufferCopy overlapRegion{0u, receiverBytes + cursorBytes, overlapBytes};
        vkCmdCopyBuffer(Commands(), rasterOverlaps_, read.Handle(), 1u, &overlapRegion);
    }
    if (!Flush(error)) return false;
    read.Invalidate();
    const auto *bytes = reinterpret_cast<const std::uint8_t *>(read.Mapped());
    const auto vec3 = [](const std::uint8_t *v) {
        std::array<float, 3u> value;
        std::memcpy(value.data(), v, sizeof(value));
        return value;
    };
    const auto word = [](const std::uint8_t *v) {
        std::uint32_t value;
        std::memcpy(&value, v, sizeof(value));
        return value;
    };
    receivers->resize(rasterReceiverCount_);
    if (charts != nullptr) charts->resize(rasterReceiverCount_);
    for (std::uint32_t index = 0u; index < rasterReceiverCount_; ++index) {
        const std::uint8_t *v = bytes + std::size_t(index) * 64u;
        Receiver &r = (*receivers)[index];
        r.position = vec3(v);
        r.pixel = word(v + 12u);
        r.normal = vec3(v + 16u);
        r.primary = true;
        r.directPosition = vec3(v + 32u);
        r.directNormal = vec3(v + 48u);
        float ambient;
        std::memcpy(&ambient, v + 60u, sizeof(ambient));
        r.ambientEligible = ambient != 0.0f;
        if (charts != nullptr) (*charts)[index] = word(v + 44u);
    }
    if (overlapEnds != nullptr) overlapEnds->clear();
    if (overlaps != nullptr) overlaps->clear();
    if (!rasterKeptOverlaps_) return true;
    if (overlapEnds != nullptr) {
        overlapEnds->resize(rasterReceiverCount_);
        std::memcpy(overlapEnds->data(), bytes + receiverBytes, std::size_t(rasterReceiverCount_) * 4u);
    }
    if (overlaps != nullptr) {
        overlaps->resize(rasterOverlapCount_);
        for (std::uint32_t index = 0u; index < rasterOverlapCount_; ++index) {
            const std::uint8_t *v = bytes + receiverBytes + cursorBytes + std::size_t(index) * 80u;
            RasterFragment &fragment = (*overlaps)[index];
            fragment.receiver.pixel = word(v);
            fragment.ordinal = word(v + 4u);
            fragment.chart = word(v + 8u);
            fragment.receiver.position = vec3(v + 16u);
            fragment.receiver.normal = vec3(v + 32u);
            fragment.receiver.directPosition = vec3(v + 48u);
            fragment.receiver.directNormal = vec3(v + 64u);
            float ambient;
            std::memcpy(&ambient, v + 76u, sizeof(ambient));
            fragment.receiver.ambientEligible = ambient != 0.0f;
            fragment.receiver.primary = false;
        }
    }
    return true;
}

bool VkLightMapBaker::RasterReceivers(const std::vector<ReceiverInstance> &instances, bool overlaps,
                                      std::vector<std::uint8_t> *coverage, std::string *error) {
    const auto start = std::chrono::steady_clock::now();
    VkDevice device = device_.Handle();
    constexpr std::uint32_t RasterBindings = 11u;
    const std::uint32_t variant = overlaps ? 1u : 0u;
    if (rasterLayout_ == VK_NULL_HANDLE) {
        std::array<VkDescriptorSetLayoutBinding, RasterBindings> bindings{};
        for (std::uint32_t index = 0u; index < RasterBindings; ++index) {
            bindings[index] = {index, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        }
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
        setInfo.bindingCount = RasterBindings;
        setInfo.pBindings = bindings.data();
        VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0u, 20u};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1u;
        layoutInfo.pSetLayouts = &rasterSetLayout_;
        layoutInfo.pushConstantRangeCount = 1u;
        layoutInfo.pPushConstantRanges = &range;
        if (vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &rasterSetLayout_) != VK_SUCCESS ||
            vkCreatePipelineLayout(device, &layoutInfo, nullptr, &rasterLayout_) != VK_SUCCESS) {
            Error(error, "GPU receiver raster layout creation failed");
            return false;
        }
    }
    auto &pipelines = rasterPipelines_[variant];
    if (pipelines[0u] == VK_NULL_HANDLE) {
        const auto compileStart = std::chrono::steady_clock::now();
        for (std::uint32_t phase = 0u; phase < pipelines.size(); ++phase) {
            if (phase == 5u && !overlaps) continue;
            VkShaderModule module = VK_NULL_HANDLE;
            const std::string source = std::string(lightmap_gpu::ReceiverRaster) + arithmeticDefines_ +
                    "#define PHASE " + std::to_string(phase) + "\n#define RGB " + std::to_string(variant) + "\n" +
                    lightmap_gpu::Arithmetic + lightmap_gpu::ReceiverRasterBody;
            if (!ShaderModule(VK_SHADER_STAGE_COMPUTE_BIT, source, &module, error)) return false;
            VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
            info.stage.module = module;
            info.stage.pName = "main";
            info.layout = rasterLayout_;
            if (vkCreateComputePipelines(device, VK_NULL_HANDLE, 1u, &info, nullptr, &pipelines[phase]) !=
                VK_SUCCESS) {
                Error(error, "GPU receiver raster pipeline creation failed");
                return false;
            }
        }
        compileSeconds_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - compileStart).count();
    }

    // Vertex stream per (mesh, uv set, normals): position, raster normal, uv.
    struct Key {
        const void *mesh;
        const void *normals;
        std::uint32_t uv;
        bool operator==(const Key &other) const {
            return mesh == other.mesh && normals == other.normals && uv == other.uv;
        }
    };
    struct KeyHash {
        std::size_t operator()(const Key &key) const {
            return std::hash<const void *>()(key.mesh) ^ (std::hash<const void *>()(key.normals) * 7u) ^ key.uv;
        }
    };
    std::unordered_map<Key, std::array<std::uint32_t, 2u>, KeyHash> streams;
    std::vector<float> vertices;
    std::vector<std::uint32_t> indices;
    struct Instance {
        float basisX[4], basisY[4], basisZ[4], translation[4], mapping[4];
        std::uint32_t mesh[4], info[4];
    };
    static_assert(sizeof(Instance) == 112u, "receiver instance layout");
    std::vector<Instance> records;
    records.reserve(instances.size());
    std::uint32_t workItems = 0u;
    for (const ReceiverInstance &source : instances) {
        if (source.mesh == nullptr || source.rasterNormals == nullptr ||
            source.rasterNormals->size() != source.mesh->vertices.size()) {
            Error(error, "GPU receiver instance is invalid");
            return false;
        }
        const Key key{source.mesh, source.rasterNormals, source.uvIndex};
        auto found = streams.find(key);
        if (found == streams.end()) {
            const std::array<std::uint32_t, 2u> offsets{static_cast<std::uint32_t>(vertices.size() / 8u),
                                                        static_cast<std::uint32_t>(indices.size())};
            for (std::size_t vertex = 0u; vertex < source.mesh->vertices.size(); ++vertex) {
                const auto &v = source.mesh->vertices[vertex];
                const auto &n = (*source.rasterNormals)[vertex];
                const auto &uv = source.uvIndex == 1u ? v.uv1 : source.uvIndex == 2u ? v.uv2 : v.uv0;
                vertices.insert(vertices.end(),
                                {v.position.x, v.position.y, v.position.z, n[0u], n[1u], n[2u], uv.x, uv.y});
            }
            const std::size_t triangleIndices = source.mesh->indices.size() / 3u * 3u;
            indices.insert(indices.end(), source.mesh->indices.begin(),
                           source.mesh->indices.begin() + triangleIndices);
            found = streams.emplace(key, offsets).first;
        }
        Instance record{};
        std::memcpy(record.basisX, &source.transform[0u], 3u * sizeof(float));
        std::memcpy(record.basisY, &source.transform[3u], 3u * sizeof(float));
        std::memcpy(record.basisZ, &source.transform[6u], 3u * sizeof(float));
        std::memcpy(record.translation, &source.transform[9u], 3u * sizeof(float));
        std::memcpy(record.mapping, source.mapping.data(), 4u * sizeof(float));
        const auto triangles = static_cast<std::uint32_t>(source.mesh->indices.size() / 3u);
        record.mesh[0] = found->second[0u];
        record.mesh[1] = found->second[1u];
        record.mesh[2] = static_cast<std::uint32_t>(source.mesh->vertices.size());
        record.mesh[3] = triangles;
        record.info[0] = source.ordinalBase;
        record.info[1] = source.chart;
        record.info[2] = (source.packed ? 1u : 0u) | (source.ambientEligible ? 2u : 0u);
        record.info[3] = workItems;
        if (triangles == 0u) continue;
        workItems += triangles;
        records.push_back(record);
    }
    const VkDeviceSize texels = VkDeviceSize(atlas_) * atlas_;
    const std::uint32_t blocks = static_cast<std::uint32_t>((texels + 255u) / 256u);
    const VkBuffer instanceBuffer = DeviceBuffer(records.data(), records.size() * sizeof(Instance),
                                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    const VkBuffer vertexBuffer = DeviceBuffer(vertices.data(), vertices.size() * sizeof(float),
                                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    const VkBuffer indexBuffer = DeviceBuffer(indices.data(), indices.size() * sizeof(std::uint32_t),
                                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    const VkBuffer winners = DeviceBuffer(nullptr, texels * 4u,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    const VkBuffer slots = DeviceBuffer(nullptr, texels * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    const VkBuffer counters = DeviceBuffer(nullptr, (2u + 2u * blocks) * 4u,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    VkCommandBuffer commands = Commands();
    vkCmdFillBuffer(commands, winners, 0u, VK_WHOLE_SIZE, 0u);
    if (overlaps) vkCmdFillBuffer(commands, slots, 0u, VK_WHOLE_SIZE, 0u);
    vkCmdFillBuffer(commands, counters, 0u, VK_WHOLE_SIZE, 0u);
    vkCmdFillBuffer(commands, atlasBuffer_.Handle(), 0u, VK_WHOLE_SIZE, 0u);
    Barrier();

    std::array<VkDescriptorBufferInfo, RasterBindings> infos{};
    const auto push = [&](VkBuffer receivers, VkBuffer references, VkBuffer overlapList, VkBuffer cursors) {
        const auto or_ = [&](VkBuffer buffer) { return buffer != VK_NULL_HANDLE ? buffer : dummy_.Handle(); };
        const std::array<VkBuffer, RasterBindings> buffers{{instanceBuffer, vertexBuffer, indexBuffer, winners, slots,
                or_(receivers), or_(references), atlasBuffer_.Handle(), counters, or_(overlapList), or_(cursors)}};
        std::array<VkWriteDescriptorSet, RasterBindings> writes{};
        for (std::uint32_t index = 0u; index < RasterBindings; ++index) {
            infos[index] = {buffers[index], 0u, VK_WHOLE_SIZE};
            writes[index] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[index].dstBinding = index;
            writes[index].descriptorCount = 1u;
            writes[index].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[index].pBufferInfo = &infos[index];
        }
        device_.cmdPushDescriptorSet(Commands(), VK_PIPELINE_BIND_POINT_COMPUTE, rasterLayout_, 0u,
                                     RasterBindings, writes.data());
    };
    std::array<std::uint32_t, 5u> constants{{workItems, static_cast<std::uint32_t>(records.size()), atlas_, 0u, 0u}};
    const auto run = [&](std::uint32_t phase, std::uint32_t invocations) {
        VkCommandBuffer current = Commands();
        vkCmdBindPipeline(current, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines[phase]);
        vkCmdPushConstants(current, rasterLayout_, VK_SHADER_STAGE_COMPUTE_BIT, 0u, sizeof(constants),
                           constants.data());
        TimerBegin();
        const std::uint32_t groups = std::max(1u, (invocations + 63u) / 64u);
        const std::uint32_t groupsX = std::min(groups, DispatchWidth);
        vkCmdDispatch(current, groupsX, (groups + groupsX - 1u) / groupsX, 1u);
        TimerEnd(TimerCompute);
        Barrier();
    };
    push(VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE);
    run(0u, workItems);
    run(1u, blocks);
    run(2u, 1u);
    // The receiver and overlap counts size their buffers: read them back.
    vk::Buffer readCounters(allocator_, 8u, VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUse::Readback);
    vk::Buffer readWinners(allocator_, texels * 4u, VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUse::Readback);
    VkBufferCopy countRegion{0u, 0u, 8u};
    vkCmdCopyBuffer(Commands(), counters, readCounters.Handle(), 1u, &countRegion);
    VkBufferCopy winnerRegion{0u, 0u, texels * 4u};
    vkCmdCopyBuffer(Commands(), winners, readWinners.Handle(), 1u, &winnerRegion);
    if (!Flush(error)) return false;
    readCounters.Invalidate();
    readWinners.Invalidate();
    std::uint32_t counts[2] = {0u, 0u};
    std::memcpy(counts, readCounters.Mapped(), sizeof(counts));
    const std::uint32_t covered = counts[0];
    if (coverage != nullptr) {
        coverage->assign(texels, 0u);
        const auto *winnerValues = reinterpret_cast<const std::uint32_t *>(readWinners.Mapped());
        for (VkDeviceSize texel = 0u; texel < texels; ++texel) {
            if (winnerValues[texel] != 0u) (*coverage)[texel] = 255u;
        }
    }
    rasterReceivers_ = DeviceBuffer(nullptr, std::max<VkDeviceSize>(covered, 1u) * 64u,
                                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    rasterReferences_ = DeviceBuffer(nullptr, std::max<VkDeviceSize>(covered, 1u) * 8u,
                                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    rasterReceiverCount_ = covered;
    rasterKeptOverlaps_ = overlaps;
    rasterOverlapCount_ = overlaps ? counts[1] : 0u;
    rasterOverlaps_ = rasterCursors_ = VK_NULL_HANDLE;
    if (overlaps) {
        rasterOverlaps_ = DeviceBuffer(nullptr, std::max<VkDeviceSize>(counts[1], 1u) * 80u,
                                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        rasterCursors_ = DeviceBuffer(nullptr, std::max<VkDeviceSize>(covered, 1u) * 4u,
                                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    }
    push(rasterReceivers_, rasterReferences_, rasterOverlaps_, rasterCursors_);
    run(3u, blocks);
    run(4u, workItems);
    if (overlaps) {
        constants[3] = covered;
        run(5u, covered);
    }
    receivers_ = rasterReceivers_;
    receiverCount_ = covered;
    rasterSeconds_ = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    return true;
}

bool VkLightMapBaker::Finish(std::uint32_t gutterTexels, std::vector<std::uint8_t> *rgba, std::uint64_t *dilated,
                             std::string *error) {
    const auto finishStart = std::chrono::steady_clock::now();
    struct FinishTimer {
        std::chrono::steady_clock::time_point start;
        double *seconds;
        ~FinishTimer() { *seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); }
    } finishTimer{finishStart, &finishSeconds_};
    const std::uint32_t texels = atlas_ * atlas_;
    const VkBuffer counter = DeviceBuffer(nullptr, 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                           VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    vkCmdFillBuffer(Commands(), counter, 0u, VK_WHOLE_SIZE, 0u);
    Barrier();
    Bind(BindCounter, counter);
    // Each pass reads one buffer and writes the other; an even pass count
    // leaves the result where it started.
    for (std::uint32_t pass = 0u; pass < gutterTexels; ++pass) {
        const bool fromAtlas = pass % 2u == 0u;
        Bind(BindAccumulation, fromAtlas ? atlasBuffer_.Handle() : accumulationBuffer_.Handle());
        Bind(BindAtlas, fromAtlas ? accumulationBuffer_.Handle() : atlasBuffer_.Handle());
        GpuPass pass_{};
        pass_.flags[2] = texels;
        pass_.sizes[0] = shadow_;
        pass_.sizes[1] = atlas_;
        if (!Dispatch(ModeDilate, pass_, texels, error)) return false;
    }
    if (gutterTexels % 2u != 0u) {
        VkBufferCopy region{0u, 0u, VkDeviceSize(texels) * 4u};
        vkCmdCopyBuffer(Commands(), accumulationBuffer_.Handle(), atlasBuffer_.Handle(), 1u, &region);
        Barrier();
    }
    Bind(BindAccumulation, accumulationBuffer_.Handle());
    Bind(BindAtlas, atlasBuffer_.Handle());
    vk::Buffer readCounter(allocator_, 4u, VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUse::Readback);
    VkBufferCopy counterRegion{0u, 0u, 4u};
    vkCmdCopyBuffer(Commands(), counter, readCounter.Handle(), 1u, &counterRegion);
    if (rgba == nullptr) return false;
    if (keepAtlas_) {
        Barrier();
        if (!Flush(error)) return false;
        rgba->clear();
    } else if (!Readback(rgba, error)) {
        return false;
    }
    readCounter.Invalidate();
    std::uint32_t count = 0u;
    std::memcpy(&count, readCounter.Mapped(), sizeof(count));
    if (dilated != nullptr) *dilated = count;
    return true;
}

std::shared_ptr<StandaloneLightMapGpuAtlas> VkLightMapBaker::TakeAtlas() {
    struct Owner final : StandaloneLightMapGpuAtlas {
        std::shared_ptr<vk::Allocator> allocator;  // outlives the buffer
        vk::Buffer buffer;
    };
    auto owner = std::make_shared<Owner>();
    owner->allocator = allocatorOwner_;
    owner->bytes = atlasBuffer_.Size();
    owner->buffer = std::move(atlasBuffer_);
    owner->atlas = owner->buffer.Handle();
    owner->queueFamily = family_;
    return owner;
}

std::string VkLightMapBaker::Report() const {
    char text[400];
    std::snprintf(text, sizeof(text),
                  "gpu shadow-passes=%llu draws=%llu dispatches=%llu submissions=%llu compile=%.3fs "
                  "shadow-record=%.3fs flush=%.3fs (submit %.3fs, wait %.3fs) receiver-raster=%.3fs finish=%.3fs "
                  "gpu-shadow=%.1fms gpu-compute=%.1fms",
                  static_cast<unsigned long long>(shadowPasses_), static_cast<unsigned long long>(shadowDraws_),
                  static_cast<unsigned long long>(dispatches_), static_cast<unsigned long long>(submissions_),
                  compileSeconds_, recordSeconds_, flushSeconds_, submitSeconds_, waitSeconds_, rasterSeconds_,
                  finishSeconds_,
                  gpuMilliseconds_[TimerShadow],
                  gpuMilliseconds_[TimerCompute]);
    std::string report = text;
    if (statistics_ != VK_NULL_HANDLE) {
        std::snprintf(text, sizeof(text), " spot-gs-primitives=%llu spot-rasterized=%llu spot-fragments=%llu",
                      static_cast<unsigned long long>(statisticsTotals_[0]),
                      static_cast<unsigned long long>(statisticsTotals_[1]),
                      static_cast<unsigned long long>(statisticsTotals_[2]));
        report += text;
    }
    if (maskStatistics_ && maskSamples_ > 0u && maskReadback_) {
        // Shares of the shadow map: marked texels and their bounding box.
        const auto *words = reinterpret_cast<const std::uint32_t *>(maskReadback_.Mapped());
        const double area = double(shadow_) * shadow_;
        double marked = 0.0, box = 0.0;
        std::uint32_t empty = 0u;
        for (std::uint32_t sample = 0u; sample < maskSamples_; ++sample) {
            const std::uint32_t *w = words + sample * 8u;
            if (w[4] == 0u) {
                ++empty;
                continue;
            }
            marked += w[4] / area;
            box += double(w[2] - w[0] + 1u) * double(w[3] - w[1] + 1u) / area;
        }
        std::snprintf(text, sizeof(text), " mask-samples=%u empty=%u marked=%.4f box=%.4f", maskSamples_, empty,
                      marked / maskSamples_, box / maskSamples_);
        report += text;
    }
    return report;
}

} // namespace

std::string StandaloneLightMapGpuBackend(const vk::Device &device) {
    char text[64];
    std::snprintf(text, sizeof(text), "vk-%u-%04x:%04x", GpuBakeVersion,
                  device.Properties().vendorID, device.Properties().deviceID);
    return text;
}

bool BakeStandaloneLightMapGpu(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        const StandaloneLightMapBakeOptions &options,
        StandaloneLightMapBakeResult *result,
        std::string *diagnostic) {
    if (result == nullptr || options.device == nullptr || options.atlasSize == 0u || options.shadowMapSize < 4u) {
        if (diagnostic != nullptr) *diagnostic = "GPU light-map request is invalid";
        return false;
    }
    const auto start = std::chrono::steady_clock::now();
    vk::Device &device = *options.device;
    vk::QueueKind queue = options.queue;
    {
        std::uint32_t familyCount = 0u;
        vkGetPhysicalDeviceQueueFamilyProperties(device.Physical(), &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(device.Physical(), &familyCount, families.data());
        const std::uint32_t requested = device.FamilyFor(queue);
        if (requested >= familyCount || (families[requested].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0u) {
            queue = vk::QueueKind::Graphics;
        }
    }
    const std::uint32_t family = device.FamilyFor(queue);
    std::unique_ptr<VkLightMapBaker> baker;
    try {
        baker = std::make_unique<VkLightMapBaker>(device, queue, family, options.atlasSize, options.shadowMapSize);
    } catch (const std::exception &exception) {
        if (diagnostic != nullptr) *diagnostic = std::string("GPU light-map bake: ") + exception.what();
        return false;
    }
    if (!baker->Initialize(diagnostic)) return false;
    const auto initialized = std::chrono::steady_clock::now();
    baker->SetCancel(options.cancel);
    baker->SetProgress(options.progress);
    // FOREVERVIEWER_LIGHTMAP_GPU_CHUNK_MS overrides the chunk length (tests).
    const char *chunkMs = std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_CHUNK_MS");
    baker->SetChunkMs(chunkMs != nullptr ? static_cast<float>(std::atof(chunkMs)) : options.gpuChunkMs);
    baker->KeepAtlasOnGpu(options.keepAtlasOnGpu);
    StandaloneLightMapBakeOptions gpuOptions = options;
    gpuOptions.passes = baker.get();
    try {
        if (!BakeStandaloneLightMap(scene, gpuOptions, result, diagnostic)) return false;
    } catch (const std::exception &exception) {
        if (diagnostic != nullptr) *diagnostic = std::string("GPU light-map bake: ") + exception.what();
        return false;
    }
    result->backend = StandaloneLightMapGpuBackend(device);
    if (options.keepAtlasOnGpu) result->gpuAtlas = baker->TakeAtlas();
    if (std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_PROFILE") != nullptr) {
        std::fprintf(stderr, "gpu light-map bake wall=%.3fs init=%.3fs %s\n",
                     std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(),
                     std::chrono::duration<double>(initialized - start).count(), baker->Report().c_str());
    }
    return true;
}

} // namespace foreverviewer
