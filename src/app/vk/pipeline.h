#pragma once

// Graphics and compute pipelines, made from value descriptions and cached.
//
// Every pipeline shares one layout:
//   set 0: the bindless texture table (TextureTable)
//   set 1: the program's constant block, a dynamic uniform buffer in the
//          frame ring
//   set 2: push descriptors: storage buffers 0-7, storage images 8-11
//   push constants: PushConstantBytes(device), graphics stages (PushConstantStages)
// so binding a pipeline never invalidates the other bindings.

#include "app/vk/program.h"
#include "app/vk/resources.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <cstdint>
#include <cstring>
#include <functional>
#include <future>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace foreverviewer::vk {

constexpr std::uint32_t MaxColorAttachments = 4u;
constexpr std::uint32_t MaxVertexBindings = 16u;
constexpr std::uint32_t MaxVertexAttributes = 16u;
constexpr std::uint32_t StorageBufferBindings = 8u;
constexpr std::uint32_t StorageImageFirstBinding = 8u;
// The storage binding (set 2) a program's record variant reads its draws'
// records from (see Program::Records).
constexpr std::uint32_t RecordBinding = StorageBufferBindings - 1u;
// Where its large arrays' records are (see Program::Records).
constexpr std::uint32_t LargeRecordBinding = StorageBufferBindings - 2u;
// Where a resident variant reads its frame uniforms from (see
// ProgramSources::residentFrame).
constexpr std::uint32_t FrameBinding = StorageBufferBindings - 3u;
constexpr std::uint32_t StorageImageBindings = 4u;

struct AttachmentBlend {
    std::uint8_t enable = 0u;
    std::uint8_t sourceColor = VK_BLEND_FACTOR_ONE;
    std::uint8_t destinationColor = VK_BLEND_FACTOR_ZERO;
    std::uint8_t colorOp = VK_BLEND_OP_ADD;
    std::uint8_t sourceAlpha = VK_BLEND_FACTOR_ONE;
    std::uint8_t destinationAlpha = VK_BLEND_FACTOR_ZERO;
    std::uint8_t alphaOp = VK_BLEND_OP_ADD;
    std::uint8_t writeMask = 0xfu;  // VkColorComponentFlags
};

struct StencilFace {
    std::uint8_t fail = VK_STENCIL_OP_KEEP;
    std::uint8_t pass = VK_STENCIL_OP_KEEP;
    std::uint8_t depthFail = VK_STENCIL_OP_KEEP;
    std::uint8_t compare = VK_COMPARE_OP_ALWAYS;
};

struct VertexAttribute {
    std::uint8_t location = 0u;
    std::uint8_t binding = 0u;
    std::uint16_t offset = 0u;
    std::uint32_t format = VK_FORMAT_UNDEFINED;
};

// Everything a pipeline is made of, as plain bytes: equal bytes, same
// pipeline. Construct with {} so padding is zero.
struct PipelineDesc {
    const Program *source = nullptr;  // with `program`, which outlives reuse of the address
    std::uint32_t program = 0u;  // Program::Id
    std::uint32_t topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    std::uint8_t polygonMode = VK_POLYGON_MODE_FILL;
    std::uint8_t cullMode = VK_CULL_MODE_NONE;
    std::uint8_t frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    std::uint8_t depthTest = 0u;
    std::uint8_t depthWrite = 0u;
    std::uint8_t depthCompare = VK_COMPARE_OP_LESS;
    std::uint8_t depthBias = 0u;
    std::uint8_t depthClamp = 0u;
    std::uint8_t stencilTest = 0u;
    std::uint8_t alphaToCoverage = 0u;
    std::uint8_t sampleShading = 0u;
    std::uint8_t logicOp = 0u;  // 0 none, else VkLogicOp + 1
    StencilFace front;
    StencilFace back;
    // GL clip control: 0 = -1..1 depth (GL's default), 1 = 0..1.
    std::uint8_t zeroToOneDepth = 0u;
    // gl_ClipDistance planes GL had enabled (bit per plane).
    std::uint8_t clipPlanes = 0u;
    std::uint8_t samples = VK_SAMPLE_COUNT_1_BIT;
    std::uint8_t colorCount = 0u;
    std::uint8_t primitiveRestart = 0u;
    std::uint8_t vertexBindingCount = 0u;
    std::uint8_t vertexAttributeCount = 0u;
    // D3D9's first-vertex flat shading instead of GL's last vertex.
    std::uint8_t provokingFirst = 0u;
    std::array<AttachmentBlend, MaxColorAttachments> blend{};
    std::array<std::uint32_t, MaxColorAttachments> colorFormats{};
    std::uint32_t depthFormat = VK_FORMAT_UNDEFINED;
    std::uint32_t stencilFormat = VK_FORMAT_UNDEFINED;
    std::array<std::uint16_t, MaxVertexBindings> vertexStrides{};
    std::uint16_t instanceBindings = 0u;  // bit per binding stepped per instance
    // Built without the program's fragment stage (depth-only draws, colour
    // writes off: DrawState::DepthOnly).
    std::uint8_t fragmentless = 0u;
    std::uint8_t pad2[1]{};
    std::array<VertexAttribute, MaxVertexAttributes> attributes{};
    // Values of the program's specialized uniforms (Program::Specializations),
    // taken from its constants when a draw resolves its pipeline.
    std::array<std::uint32_t, MaxSpecialized> specialized{};

    bool operator==(const PipelineDesc &other) const { return std::memcmp(this, &other, sizeof(*this)) == 0; }
};

struct PipelineDescHash {
    std::size_t operator()(const PipelineDesc &desc) const;
};

// The stages push constants are visible to (the layout's one range).
VkShaderStageFlags PushConstantStages();

class PipelineLayout {
public:
    PipelineLayout(Device &device, VkDescriptorSetLayout textureTable);
    ~PipelineLayout();
    VkPipelineLayout Handle() const { return layout_; }
    VkDescriptorSetLayout ConstantsLayout() const { return constants_; }
    VkDescriptorSetLayout PushLayout() const { return push_; }
    std::uint32_t PushBytes() const { return pushBytes_; }

private:
    Device &device_;
    VkDescriptorSetLayout constants_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout push_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    std::uint32_t pushBytes_ = 128u;
};

// Graphics pipeline libraries: each pipeline is linked from four parts
// (vertex input, pre-rasterization shaders, fragment shader, fragment
// output), each made once for the descriptions that share it, so a new
// fixed-function state costs a link, not a shader compile. Thread-safe;
// threads asking for a part being made wait for it.
class PipelineParts {
public:
    enum Kind : std::uint32_t { VertexInput, PreRasterization, FragmentShader, FragmentOutput, KindCount };
    using Libraries = std::array<VkPipeline, KindCount>;
    explicit PipelineParts(Device &device);
    ~PipelineParts();
    PipelineParts(const PipelineParts &) = delete;
    PipelineParts &operator=(const PipelineParts &) = delete;
    void Use(VkPipelineLayout layout, VkPipelineCache cache);
    bool Enabled() const { return enabled_; }
    // Whether fast-linked pipelines get optimized links later.
    bool Optimizing() const { return optimizing_; }
    // Links a pipeline for `desc` fast, making missing parts with `make`;
    // `used` gets the parts.
    VkPipeline Link(const PipelineDesc &desc, const Program &program, const std::function<VkPipeline(Kind)> &make,
                    Libraries *used);
    // The parts for `desc`, making missing ones with `make`.
    Libraries Make(const PipelineDesc &desc, const std::function<VkPipeline(Kind)> &make);
    // Links the parts with link-time optimization (slow: a compile).
    VkPipeline LinkOptimized(const Libraries &libraries);
    // Destroys a program's shader parts.
    void Forget(std::uint32_t program);

private:
    VkPipeline Part(Kind kind, const PipelineDesc &desc, const std::function<VkPipeline(Kind)> &make);
    Device &device_;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipelineCache cache_ = VK_NULL_HANDLE;
    bool enabled_ = false;
    bool optimizing_ = false;
    std::mutex mutex_;
    std::array<std::unordered_map<PipelineDesc, std::shared_future<VkPipeline>, PipelineDescHash>, KindCount> parts_;
};

class Pipelines {
public:
    Pipelines(Device &device, PipelineLayout &layout);
    ~Pipelines();
    Pipelines(const Pipelines &) = delete;
    Pipelines &operator=(const Pipelines &) = delete;

    // Registers a program so descs can name it by id.
    void Register(const Program &program);
    void Unregister(const Program &program);
    VkPipeline Graphics(const PipelineDesc &desc);
    VkPipeline Compute(const Program &program);
    std::size_t Count() const;
    // Counts Unregister calls: pipelines looked up before may be gone.
    std::uint64_t Generation() const { return generation_.load(std::memory_order_acquire); }
    // Counts Unregister calls alone (a pipeline replaced by its optimized
    // link stays alive until then).
    std::uint64_t Destroyed() const { return destroyed_.load(std::memory_order_acquire); }
    // The pipeline that replaced `pipeline` (its optimized link), or
    // `pipeline` itself.
    VkPipeline Current(VkPipeline pipeline) const;

    // The driver's pipeline cache, saved between runs, and next to it
    // (path + ".list") the descriptions of the pipelines made, by their
    // programs' keys. LoadCache leaves out a driver cache over 256 MiB (the
    // driver keeps every pipeline merged in), reading its list alone.
    // SaveCache writes only when the cache grew since it was read or
    // written; the device's other files (other builds' and drivers') go,
    // but for the newest few.
    void LoadCache(const std::string &path);
    void SaveCache(const std::string &path) const;
    // Makes, on `threads` threads, the pipelines earlier runs made for the
    // programs alive now, so draws find them made. Returns how many.
    std::size_t Prewarm(std::uint32_t threads);
    // Prewarm on other threads; the future gives the count.
    std::future<std::size_t> PrewarmAsync(std::uint32_t threads) {
        return std::async(std::launch::async, [this, threads] { return Prewarm(threads); });
    }

private:
    struct Recorded {
        ProgramKey key{};
        PipelineDesc desc{};
    };
    VkPipeline Create(const PipelineDesc &desc, const Program &program,
                      PipelineParts::Libraries *libraries = nullptr);
    void Optimize(const PipelineDesc &desc, const PipelineParts::Libraries &libraries, const Program &program);
    // The parts of `desc` (its late bools compiled in), made as needed.
    PipelineParts::Libraries MakeParts(const PipelineDesc &desc, const Program &program);
    void OptimizeLoop();
    // One part of `filled` (the pipeline's create infos).
    VkPipeline CreatePart(PipelineParts::Kind kind, const void *filled, const Program &program);
    Device &device_;
    PipelineLayout &layout_;
    VkPipelineCache cache_ = VK_NULL_HANDLE;
    mutable std::shared_mutex mutex_;
    std::unordered_map<PipelineDesc, VkPipeline, PipelineDescHash> graphics_;
    std::unordered_map<std::uint32_t, VkPipeline> compute_;
    std::unordered_map<std::uint32_t, const Program *> programs_;
    // What earlier runs made (read by LoadCache) and what this run made.
    std::vector<Recorded> earlier_;
    // The cache's size when last read or written.
    mutable std::size_t savedBytes_ = 0u;
    std::vector<Recorded> made_;
    std::atomic<std::uint64_t> generation_{0u};
    std::atomic<std::uint64_t> destroyed_{0u};
    PipelineParts parts_;
    // Fast-linked pipelines an optimized link replaced, by program id;
    // kept while frames may still use them.
    std::vector<std::pair<std::uint32_t, VkPipeline>> replaced_;
    std::unordered_map<VkPipeline, VkPipeline> successors_;
    struct OptimizeJob {
        PipelineDesc desc;
        PipelineParts::Libraries libraries;
        // Optimized from parts compiled for its late bools (made then, for
        // the program of that key still alive).
        bool late = false;
        ProgramKey key{};
    };
    std::uint32_t lateLinked_ = 0u;  // FOREVERVIEWER_OPTIMIZE_LOG
    std::mutex optimizeMutex_;  // the queue
    std::mutex linkingMutex_;   // an optimized link in progress
    std::condition_variable optimizeWake_;
    std::deque<OptimizeJob> optimizeQueue_;
    bool stopOptimizing_ = false;
    std::thread optimizer_;
};

}  // namespace foreverviewer::vk
