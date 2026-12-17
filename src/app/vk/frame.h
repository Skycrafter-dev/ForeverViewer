#pragma once

// Frames in flight, passes and command recording.
//
// A frame owns, per frame in flight: a fence, a primary command buffer, a
// command pool per recording thread, a ring of host-visible memory for
// constants and streamed data, and resources to destroy once the GPU is
// done with the frame.
//
// Work outside passes (copies, barriers, compute, readback) is recorded on
// the primary command buffer by the frame's thread. A pass (dynamic
// rendering) is an ordered list of segments, each a secondary command
// buffer recorded by one Recorder on any thread; ending the pass executes
// them in their order. Draw order is segment order, then call order.

#include "app/vk/gpu_profile.h"
#include "app/vk/pipeline.h"
#include "app/vk/resources.h"
#include "app/vk/submit_stats.h"

#include <array>
#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace foreverviewer::vk {

constexpr std::uint32_t FramesInFlight = 2u;

class Context;

// One allocation from a ring: where it is, for the GPU and the CPU, and the
// constants descriptor set (set 1) whose bindings read the span's block.
struct RingSpan {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0u;
    std::byte *data = nullptr;
    VkDescriptorSet constants = VK_NULL_HANDLE;
};

// Host-visible memory a frame writes and the GPU reads once: a chain of
// blocks, each with its constants descriptor set. Threads take spans of
// the current block without locking each other; when it is full the next
// block is taken, and made when there is none (blocks are kept for the
// frame's later uses, so a heavy map grows the ring once).
class Ring {
public:
    Ring(Context &context, VkDeviceSize blockBytes);
    ~Ring();
    Ring(const Ring &) = delete;
    Ring &operator=(const Ring &) = delete;
    // Starts over at the first block (the frame's previous use retired).
    void Reset();
    // `size` bytes at an `alignment`-aligned offset within one block.
    RingSpan Allocate(VkDeviceSize size, VkDeviceSize alignment);
    // Bytes taken since Reset, and the blocks' total size.
    VkDeviceSize Used() const;
    VkDeviceSize Size() const;
    void Flush() const;

private:
    struct Block {
        std::unique_ptr<Buffer> buffer;
        VkDeviceSize capacity = 0u;  // usable bytes (the buffer has a constant range more)
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet constants = VK_NULL_HANDLE;
        std::atomic<VkDeviceSize> used{0u};
    };
    std::unique_ptr<Block> MakeBlock(VkDeviceSize capacity);
    Context &context_;
    VkDeviceSize blockBytes_ = 0u;
    // Blocks in use order; current_ is blocks_[currentIndex_].
    std::vector<std::unique_ptr<Block>> blocks_;
    std::size_t currentIndex_ = 0u;
    std::atomic<Block *> current_{nullptr};
    mutable std::mutex mutex_;
};

class Frame;
class Gpu;
class Pass;

// Host-visible memory for draws recorded once and drawn in many frames
// (see Recorder::BeginLog): one buffer, with its constants
// descriptor set, filled from the start. Allocations past its end fail
// (Full() then reports it) and return null data.
class Arena {
public:
    // `device`: in the GPU's memory alone (never evicted from a small
    // host-visible device heap): the CPU writes a copy of it (Data), marks
    // what it wrote after allocating it (Touch), and the ranges written are
    // uploaded (TakeWritten, see ResidentCommands::Upload).
    // `recordOnly`: allocations live in host memory alone (staged, never
    // uploaded; the buffer is the GPU's): for recordings copied elsewhere
    // (CopyFrom) before anything draws with them.
    Arena(Context &context, VkDeviceSize capacity, bool device = false, bool recordOnly = false);
    ~Arena();
    Arena(const Arena &) = delete;
    Arena &operator=(const Arena &) = delete;
    RingSpan Allocate(VkDeviceSize size, VkDeviceSize alignment);
    bool Full() const { return full_; }
    // Starts over from the start (nothing reads what it held any more).
    void Reset() {
        used_ = 0u;
        full_ = false;
        overflow_.clear();
    }
    VkDeviceSize Used() const { return used_; }
    VkDeviceSize Capacity() const { return capacity_; }
    VkBuffer Handle() const { return buffer_->Handle(); }
    std::byte *Data() const {
        return device_ ? copy_.get() : recordOnly_ ? const_cast<std::byte *>(staging_.data()) : buffer_->Mapped();
    }
    void Flush(VkDeviceSize offset = 0u, VkDeviceSize size = VK_WHOLE_SIZE) const {
        if (!device_ && !recordOnly_ && size != 0u) buffer_->Flush(offset, size);
    }
    void Invalidate() const {
        if (!device_ && !recordOnly_) buffer_->Invalidate();
    }
    bool DeviceOnly() const { return device_; }
    bool RecordOnly() const { return recordOnly_; }
    void Touch(VkDeviceSize offset, VkDeviceSize size) {
        if (device_ && size != 0u) written_.emplace_back(offset, size);
    }
    // The ranges written since the last call, merged and widened to 16
    // bytes (device arenas; none else).
    void TakeWritten(std::vector<std::pair<VkDeviceSize, VkDeviceSize>> &out);
    VkDescriptorSet Constants() const { return constants_; }
    // Staging: allocations write host memory, uploaded by FinishStaging
    // into this arena (and into `copy`, which then holds the same
    // allocations): no reads of the mapped memory, which may be slow to read.
    void BeginStaging();
    void FinishStaging(Arena *copy = nullptr);
    // Takes `from`'s allocations (staged or not), at the same offsets.
    void CopyFrom(const Arena &from);
    // Frees the staging memory (a record-only arena copied elsewhere: the
    // GPU never reads it).
    void ReleaseStaging() {
        std::vector<std::byte>().swap(staging_);
        overflow_.clear();
    }

private:
    Context &context_;
    std::unique_ptr<Buffer> buffer_;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet constants_ = VK_NULL_HANDLE;
    VkDeviceSize capacity_ = 0u, used_ = 0u;
    bool full_ = false;
    bool recordOnly_ = false;
    std::deque<std::vector<std::byte>> overflow_;
    std::vector<std::byte> staging_;
    bool staged_ = false;
    bool device_ = false;
    std::unique_ptr<std::byte[]> copy_;
    std::vector<std::pair<VkDeviceSize, VkDeviceSize>> written_;
    std::vector<std::byte> mirror_;
};

// What a pass draws into. Attachment images are moved to attachment
// layouts when the pass begins and to shader-read layouts when it ends.
struct PassTarget {
    std::array<Image *, MaxColorAttachments> colors{};
    std::array<std::uint32_t, MaxColorAttachments> colorLevels{};
    std::array<std::uint32_t, MaxColorAttachments> colorLayers{};
    std::uint32_t colorCount = 0u;
    Image *depth = nullptr;  // depth and/or stencil
    std::uint32_t depthLevel = 0u;
    std::uint32_t depthLayer = 0u;
    // Multisampled colors resolved into these when the pass ends.
    std::array<Image *, MaxColorAttachments> resolves{};
    std::uint32_t width = 0u, height = 0u;
    // External attachments (the swapchain, a host's image) by view.
    std::array<VkImageView, MaxColorAttachments> externalColors{};
    std::array<VkFormat, MaxColorAttachments> externalFormats{};
    // Depth is read-only in the pass (sampled while tested).
    bool depthReadOnly = false;
};

struct PassClear {
    std::array<std::array<float, 4>, MaxColorAttachments> colors{};
    std::uint32_t clearColors = 0u;  // bit per attachment to clear
    bool clearDepth = false;
    float depth = 1.0f;
    bool clearStencil = false;
    std::uint32_t stencil = 0u;
    // Attachments whose previous content is not needed.
    std::uint32_t discardColors = 0u;
    bool discardDepth = false;
};

// Records draws into one secondary command buffer of a pass. Not thread
// safe: one recorder per thread. State binds are skipped when unchanged.
// Draws recorded with the state each draws with (Recorder::BeginLog), to
// draw again in later frames into any segment (Recorder::Replay): a draw
// left out there leaves out its state changes too.
struct CommandLog {
    struct State {
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkDescriptorSet constantsSet = VK_NULL_HANDLE;
        VkDeviceSize constantsOffset = 0u, largeOffset = 0u;
        std::array<std::byte, PushConstantLimit> pushed{};
        std::uint64_t pushedWords = 0u;  // a bit per word pushed
        std::array<VkDescriptorBufferInfo, StorageBufferBindings> storage{};
        std::uint32_t storageBindings = 0u;  // a bit per binding pushed
        std::array<VkBuffer, MaxVertexBindings> vertexBuffers{};
        std::array<VkDeviceSize, MaxVertexBindings> vertexOffsets{};
        VkBuffer indexBuffer = VK_NULL_HANDLE;
        VkDeviceSize indexOffset = 0u;
        VkIndexType indexType = VK_INDEX_TYPE_UINT16;
        VkViewport viewport{};
        VkRect2D scissor{{-1, -1}, {0u, 0u}};
        std::array<float, 3> depthBias{-1.0f, -1.0f, -1.0f};
        std::uint32_t stencilReference = ~0u;
        std::array<std::uint32_t, 2> stencilMasks{~0u, ~0u};
        std::array<float, 4> blendConstants{-1.0f, -1.0f, -1.0f, -1.0f};
        float lineWidth = -1.0f;
    };
    enum class Kind : std::uint8_t { Draw, DrawIndexed, Indirect, IndexedIndirect };
    struct Draw {
        std::uint32_t state = 0u;  // states index
        Kind kind = Kind::Draw;
        VkBuffer buffer = VK_NULL_HANDLE;  // indirect draws' commands
        VkDeviceSize offset = 0u;
        // Draw: vertices, instances, first vertex, -, first instance;
        // DrawIndexed: indices, instances, first index, vertex offset, first
        // instance; indirect: count, stride.
        std::uint32_t a = 0u, b = 0u, c = 0u;
        std::int32_t d = 0;
        std::uint32_t e = 0u;
    };
    std::vector<State> states;
    std::vector<Draw> draws;
    // A command logs do not hold was recorded (clears, queries...).
    bool failed = false;
};

class Recorder {
public:
    Recorder() = default;
    // The segment's command buffer, begun on first use by this thread.
    VkCommandBuffer Cmd();
    // Ends the segment's command buffer, on the thread that recorded it,
    // once it records nothing more (else the pass's end does).
    void Finish();
    // The pass the segment belongs to (null for logs and persistent ones).
    Pass *OwnPass() const { return pass_; }
    Context &Owner() const { return *context_; }

    // Binds a pipeline (Pipelines::Graphics) unless bound.
    void BindPipeline(VkPipeline pipeline);
    VkPipeline CurrentPipeline() const { return pipeline_; }
    // The program's constants for the next draws: copies `bytes` into the
    // ring and binds it. `bytes` must be the program's whole block.
    void SetConstants(const void *bytes, std::uint32_t size, std::uint32_t largeOffset);
    // A ring span the caller fills with constants, then binds.
    RingSpan ConstantSpan(std::uint32_t size);
    // Returns whether the offsets changed (a descriptor bind was recorded).
    // Both spans must be in one ring block (the same RingSpan::constants).
    bool BindConstants(const RingSpan &span, const RingSpan &large);
    // Skipped when the same bytes were pushed last (they persist across
    // pipelines: every pipeline shares one layout).
    void PushConstants(const void *bytes, std::uint32_t size, std::uint32_t offset = 0u);
    void StorageBuffer(std::uint32_t binding, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize range);
    void StorageImage(std::uint32_t binding, VkImageView view);
    // Pushes storage buffer descriptors at set 2 in one call.
    void StorageBuffers(std::uint32_t count, const std::uint32_t *bindings, const VkDescriptorBufferInfo *infos);
    void VertexBuffer(std::uint32_t binding, VkBuffer buffer, VkDeviceSize offset);
    // Bindings 0..count-1 (null buffers skipped), changed runs bound at once.
    void VertexBuffers(std::uint32_t count, const VkBuffer *buffers, const VkDeviceSize *offsets);
    void IndexBuffer(VkBuffer buffer, VkDeviceSize offset, VkIndexType type);

    void Viewport(float x, float y, float width, float height, float minDepth = 0.0f, float maxDepth = 1.0f);
    void Scissor(std::int32_t x, std::int32_t y, std::uint32_t width, std::uint32_t height);
    void DepthBias(float constant, float clamp, float slope);
    void StencilReference(std::uint32_t reference);
    void StencilMasks(std::uint32_t compare, std::uint32_t write);
    void BlendConstants(const float constants[4]);
    void LineWidth(float width);

    void Draw(std::uint32_t vertices, std::uint32_t instances = 1u, std::uint32_t firstVertex = 0u,
              std::uint32_t firstInstance = 0u);
    void DrawIndexed(std::uint32_t indices, std::uint32_t instances = 1u, std::uint32_t firstIndex = 0u,
                     std::int32_t vertexOffset = 0, std::uint32_t firstInstance = 0u);
    void DrawIndexedIndirect(VkBuffer buffer, VkDeviceSize offset, std::uint32_t count, std::uint32_t stride);
    void DrawIndirect(VkBuffer buffer, VkDeviceSize offset, std::uint32_t count, std::uint32_t stride);
    void DrawIndexedIndirectCount(VkBuffer buffer, VkDeviceSize offset, VkBuffer countBuffer,
                                  VkDeviceSize countOffset, std::uint32_t maxCount, std::uint32_t stride);
    void DrawIndirectCount(VkBuffer buffer, VkDeviceSize offset, VkBuffer countBuffer, VkDeviceSize countOffset,
                           std::uint32_t maxCount, std::uint32_t stride);
    // Clears inside the pass, within `rect` (GL's scissored glClear).
    void ClearColor(std::uint32_t attachment, const std::array<float, 4> &color, VkRect2D rect);
    void ClearDepthStencil(bool depth, float depthValue, bool stencil, std::uint32_t stencilValue, VkRect2D rect);

    // Occlusion queries of the frame (see Frame::OcclusionQuery).
    void BeginQuery(std::uint32_t query, bool precise);
    void EndQuery(std::uint32_t query);

    // Streams vertex or index bytes for this frame's draws.
    RingSpan Stream(const void *bytes, std::size_t size, VkDeviceSize alignment = 16u);

    // Records draws into `log` instead of a command buffer (memory from
    // `arena`), for Replay in later frames.
    void BeginLog(Context &context, CommandLog &log, Arena &arena);
    // Draws log.draws[first, last) with their states: counts[i] commands for
    // draw first + i when indirect, none when 0 (then not even its state is
    // set).
    void Replay(const CommandLog &log, std::size_t first, std::size_t last, const std::uint32_t *counts);
    // The same with counted indirect draws: indirect draw first + i reads
    // its count at countOffsets[i] in `countBuffer` (counts[i] at most).
    // `remap`: the log names `from`'s buffer and constants set where it
    // draws with `to`'s (a log shared by arenas holding the same bytes).
    struct ArenaRemap {
        VkBuffer fromBuffer = VK_NULL_HANDLE, toBuffer = VK_NULL_HANDLE;
        VkDescriptorSet fromSet = VK_NULL_HANDLE, toSet = VK_NULL_HANDLE;
        VkBuffer Buffer(VkBuffer buffer) const { return buffer == fromBuffer ? toBuffer : buffer; }
        VkDescriptorSet Set(VkDescriptorSet set) const { return set == fromSet ? toSet : set; }
    };
    void Replay(const CommandLog &log, std::size_t first, std::size_t last, const std::uint32_t *counts,
                VkBuffer countBuffer, const VkDeviceSize *countOffsets, const ArenaRemap *remap = nullptr);
    // Records into `commands`, a secondary command buffer the caller began
    // for a pass with the current pass's formats (Pass::Inheritance), to
    // execute in later frames (Pass::Execute). Only for Replay: it takes no
    // memory.
    void BeginPersistent(Context &context, VkCommandBuffer commands);
    // The arena the recorder takes memory from (null: the frame's ring).
    Arena *MemorySource() const { return arena_; }

    std::uint64_t DrawCount() const { return draws_; }
    // Whether it has a command buffer (the pass executes it as a secondary).
    bool Recorded() const { return commands_ != VK_NULL_HANDLE; }

private:
    friend class Frame;
    friend class Pass;
    void Begin(Context &context, Frame &frame, Pass &pass);
    void Bind();
    RingSpan Take(VkDeviceSize size, VkDeviceSize alignment);
    Arena *arena_ = nullptr;
    // Logging (BeginLog): the log, whether the state changed since its last
    // draw, and the state calls whose skipping this recorder cannot tell
    // (push constants, pushed storage buffers).
    CommandLog *log_ = nullptr;
    bool logChanged_ = true;
    std::array<std::byte, PushConstantLimit> logPushed_{};
    std::uint64_t logPushedWords_ = 0u;
    std::array<VkDescriptorBufferInfo, StorageBufferBindings> logStorage_{};
    std::uint32_t logStorageBindings_ = 0u;
    void LogDraw(const CommandLog::Draw &draw);

    Context *context_ = nullptr;
    Frame *frame_ = nullptr;
    Pass *pass_ = nullptr;
    std::uint32_t BeginDrawQuery();
    void EndDrawQuery(std::uint32_t query);
    VkCommandBuffer commands_ = VK_NULL_HANDLE;
    bool finished_ = false;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    bool setsBound_ = false;
    std::array<std::byte, PushConstantLimit> pushed_{};
    std::uint32_t pushedBytes_ = 0u;  // valid bytes of pushed_ from offset 0
    // The storage buffers pushed (a bit per binding), for Replay's.
    std::array<VkDescriptorBufferInfo, StorageBufferBindings> pushedStorage_{};
    std::uint32_t pushedStorageBindings_ = 0u;
    VkDescriptorSet constantsSet_ = VK_NULL_HANDLE;
    VkDeviceSize constantsOffset_ = ~VkDeviceSize(0);
    VkDeviceSize largeOffset_ = ~VkDeviceSize(0);
    std::array<VkBuffer, MaxVertexBindings> vertexBuffers_{};
    std::array<VkDeviceSize, MaxVertexBindings> vertexOffsets_{};
    VkBuffer indexBuffer_ = VK_NULL_HANDLE;
    VkDeviceSize indexOffset_ = 0u;
    VkIndexType indexType_ = VK_INDEX_TYPE_UINT16;
    VkViewport viewport_{};
    VkRect2D scissor_{{-1, -1}, {0u, 0u}};
    std::array<float, 3> depthBias_{-1.0f, -1.0f, -1.0f};
    std::uint32_t stencilReference_ = ~0u;
    std::array<std::uint32_t, 2> stencilMasks_{~0u, ~0u};
    std::array<float, 4> blendConstants_{-1.0f, -1.0f, -1.0f, -1.0f};
    float lineWidth_ = -1.0f;
    std::uint64_t draws_ = 0u;
    // Thread-local chunk of the ring for small allocations.
    RingSpan chunk_{};
    VkDeviceSize chunkStart_ = 0u;
    VkDeviceSize chunkEnd_ = 0u;
    VkDeviceSize chunkSize_ = 0u;
};

// A pass in progress. Segment() hands out recorders in draw order; segments
// may be recorded on any thread and finished in any order before End.
class Pass {
public:
    Recorder &Segment();
    // Reserves `count` segments in order, for workers to record.
    std::vector<Recorder *> Segments(std::uint32_t count);
    const PassTarget &Target() const { return target_; }
    VkFormat ColorFormat(std::uint32_t index) const { return colorFormats_[index]; }
    VkFormat DepthFormat() const { return depthFormat_; }
    VkFormat StencilFormat() const { return stencilFormat_; }
    VkSampleCountFlagBits Samples() const { return samples_; }
    // Fills a desc's attachment formats and samples for this pass.
    void Describe(PipelineDesc *desc) const;
    // Executes a secondary command buffer recorded for this pass's formats
    // (Recorder::BeginPersistent) as the next segment.
    void Execute(VkCommandBuffer commands);
    // The inheritance a secondary command buffer needs to run in this
    // pass (formats and samples), filled into `rendering`.
    void Inheritance(VkCommandBufferInheritanceRenderingInfoKHR *rendering) const;
    const PassClear &Clear() const { return clear_; }

private:
    friend class Frame;
    friend class GpuProfile;
    friend class Recorder;
    Context *context_ = nullptr;
    Frame *frame_ = nullptr;
    PassTarget target_;
    PassClear clear_;
    std::array<VkFormat, MaxColorAttachments> colorFormats_{};
    VkFormat depthFormat_ = VK_FORMAT_UNDEFINED;
    VkFormat stencilFormat_ = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples_ = VK_SAMPLE_COUNT_1_BIT;
    std::uint32_t index_ = 0u;
    std::uint32_t statisticsQuery_ = ~0u;  // the frame's statistics query, if any
    std::mutex mutex_;
    std::deque<Recorder> recorders_;
};

class Frame {
public:
    Frame(Context &context, std::uint32_t threads);
    ~Frame();
    Frame(const Frame &) = delete;
    Frame &operator=(const Frame &) = delete;

    std::uint64_t Number() const { return number_; }
    // Counts the frame's commands submitted before it ends (Context::Flush):
    // commands recorded before a change run then, before any recorded since.
    std::uint64_t PartsSubmitted() const { return partsSubmitted_; }
    // Its submissions so far (parts, kicks).
    std::uint32_t Submissions() const { return submissions_; }
    // Whether the calling thread records into a slot of this frame.
    bool OnSlotLane() const { return RecordingSlot() != nullptr; }
    // The primary command buffer, for work outside passes (the calling
    // thread's slot's while it records into one, see EnterSlot).
    VkCommandBuffer Commands();
    Ring &Data() { return *ring_; }

    Pass &BeginPass(const PassTarget &target, const PassClear &clear = {});
    void EndPass(Pass &pass);
    // Drops the pass without ending it, after its recording failed: the
    // frame's commands are then not submitted (Context::AbandonFrame).
    void DiscardPass();
    bool InPass();

    // Ordered slots: commands recorded apart from the frame's own (later,
    // or on another thread) that run on the GPU where the slot was opened.
    // OpenSlot (frame thread, outside a pass) ends the frame's command
    // buffer there and begins the slot's; a thread records into the slot
    // between EnterSlot(slot) and EnterSlot(nullptr) (passes, uploads,
    // barriers, timestamps, profile events as in the frame's own), then
    // CloseSlot ends them; JoinSlot (frame thread) puts them in the slot's
    // place (submissions join slots closed by then themselves). Submissions
    // send what comes before the first slot not joined yet; the frame ends
    // with every slot joined.
    class Slot;
    Slot &OpenSlot();
    static void EnterSlot(Slot *slot);
    void CloseSlot(Slot &slot);
    void JoinSlot(Slot &slot);

    // Uploads bytes to a buffer or image through the ring, recorded on the
    // primary command buffer (outside passes).
    void UploadBuffer(VkBuffer buffer, VkDeviceSize offset, const void *bytes, VkDeviceSize size);

    // Called with the frame's fence signalled: the GPU is done with it.
    void Defer(std::function<void()> release);

    // Occlusion queries: index of a new query this frame, read once the
    // frame retires (Results via Context::OnRetire).
    std::uint32_t OcclusionQuery();
    std::uint32_t TimestampQuery();
    void WriteTimestamp(std::uint32_t query, VkPipelineStageFlagBits stage);
    // An optional timestamp: ~0u when the frame has none to spare (the last
    // few are kept for its end).
    std::uint32_t SpareTimestamp();

private:
    friend class Context;
    friend class Recorder;
    friend class Gpu;
    friend class GpuProfile;
    void Start(std::uint64_t number);
    void Retire();
    // Begins the next primary command buffer of the frame.
    void BeginPrimary();
    // Ends the primary command buffer for submission.
    void EndPrimary();
    VkCommandBuffer SecondaryFor(std::uint32_t thread, const Pass &pass);
    // The calling thread's slot of this frame, or null; what it records
    // into: the slot's or the frame's own.
    Slot *RecordingSlot() const;
    VkCommandBuffer &Primary();
    std::unique_ptr<Pass> &OpenPass();
    std::vector<GpuProfile::Event> &Events();

    Context &context_;
    VkFence fence_ = VK_NULL_HANDLE;
    VkCommandPool primaryPool_ = VK_NULL_HANDLE;
    VkCommandBuffer primary_ = VK_NULL_HANDLE;
    // The frame's primary command buffers: one per submission (Kick).
    std::vector<VkCommandBuffer> primaries_;
    std::uint32_t primariesUsed_ = 0u;
    std::uint64_t partsSubmitted_ = 0u;
    std::uint32_t submissions_ = 0u;
    double lastSubmitMs_ = 0.0;   // when the current primary began
    double submittedMs_ = 0.0;    // when the frame's last part was submitted
    std::vector<std::uint64_t> submitTimeResults_;  // SubmitStats' begin/end pairs
    // A recording thread's pool, touched only by that thread while the
    // frame records: it resets the pool at its first segment of a frame.
    struct ThreadPool {
        VkCommandPool pool = VK_NULL_HANDLE;
        std::vector<VkCommandBuffer> buffers;
        std::size_t used = 0u;
        std::uint64_t frame = 0u;  // the frame (number_) its buffers are from
    };
    std::vector<ThreadPool> pools_;
    std::mutex poolMutex_;
    std::unique_ptr<Ring> ring_;
    std::vector<std::function<void()>> deferred_;
    std::mutex deferredMutex_;
    VkQueryPool occlusion_ = VK_NULL_HANDLE;
    VkQueryPool timestamps_ = VK_NULL_HANDLE;
    VkQueryPool statistics_ = VK_NULL_HANDLE;  // FOREVERVIEWER_GPU_STATS: per pass
    // FOREVERVIEWER_DRAW_VISIBILITY: a query per draw, the pass it drew in.
    VkQueryPool drawQueries_ = VK_NULL_HANDLE;
    std::atomic<std::uint32_t> drawQueriesUsed_{0u};
    std::vector<std::uint32_t> drawQueryPass_;
    std::vector<std::string> passLabels_;
    int drawVisibilityEvery_ = 1;
    void RetireDrawQueries();
    std::uint32_t statisticsUsed_ = 0u;
    std::vector<std::uint64_t> statisticsResults_;  // 4 per pass query
    std::atomic<std::uint32_t> occlusionUsed_{0u};
    std::atomic<std::uint32_t> timestampsUsed_{0u};
    std::unique_ptr<Pass> pass_;
    // The primary's commands are unfinished (a discarded pass).
    bool broken_ = false;
    std::atomic<std::uint32_t> passes_{0u};
    std::uint64_t number_ = 0u;
    bool submitted_ = false;
    std::vector<std::uint64_t> occlusionResults_;
    std::vector<std::uint64_t> timestampResults_;
    // Timestamps at the frame's start and end, and the GPU time between.
    std::array<std::uint32_t, 2> frameQueries_{~0u, ~0u};
    double gpuMs_ = 0.0;
    // Timestamps at each submission's start and end (the GPU time the
    // frame's work took, without the gaps between its submissions).
    std::vector<std::uint32_t> submitBegins_, submitEnds_;
    bool timestampsReset_ = false;
    bool profileOverflow_ = false;  // the profile ran out of queries
    double gpuBusyMs_ = 0.0;
    std::vector<GpuProfile::Event> profileEvents_;
    std::vector<std::unique_ptr<Slot>> slots_;
    std::size_t slotsUsed_ = 0u;
    // Ended command buffers not submitted yet, in GPU order; an entry with
    // a slot holds the place of that slot until it is joined.
    struct Queued {
        VkCommandBuffer commands = VK_NULL_HANDLE;
        Slot *slot = nullptr;
    };
    std::vector<Queued> queued_;
    // Guards queued_ (the frame thread submits, a slot's thread may flush
    // the slot, see Context::FlushSlot).
    std::mutex queueMutex_;
    void JoinSlotLocked(Slot &slot);
    // The slots' command buffers' begin and end timestamps (GPU busy time).
    std::vector<std::uint32_t> slotBegins_, slotEnds_;
};

class Frame::Slot {
private:
    friend class Frame;
    friend class Context;
    Frame *frame_ = nullptr;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    std::vector<VkCommandBuffer> buffers_;
    std::size_t used_ = 0u;
    VkCommandBuffer primary_ = VK_NULL_HANDLE;
    std::unique_ptr<Pass> pass_;
    // The pool of its passes' segments (recorded by the slot's thread).
    ThreadPool secondaries_;
    std::vector<VkCommandBuffer> ended_;
    // Ended buffers already submitted by FlushSlot (the first `submitted_`).
    std::size_t submitted_ = 0u;
    VkFence fence_ = VK_NULL_HANDLE;  // FlushSlot's
    // Profile events, put where the slot was opened when joined.
    std::vector<GpuProfile::Event> events_;
    std::size_t eventsAt_ = 0u;
    std::uint32_t beginQuery_ = ~0u, endQuery_ = ~0u;
    // Set by CloseSlot (any thread); a submission joins a closed slot.
    std::atomic<bool> closed_{false};
    bool joined_ = true;
};

// The renderer's Vulkan state: device, memory, tables, pipelines, frames.
class Context {
public:
    Context(Device &device, std::uint32_t recordingThreads);
    ~Context();
    Context(const Context &) = delete;
    Context &operator=(const Context &) = delete;

    Device &GetDevice() { return device_; }
    Allocator &Memory() { return allocator_; }
    SamplerCache &Samplers() { return samplers_; }
    TextureTable &Textures() { return textures_; }
    PipelineLayout &Layout() { return layout_; }
    Pipelines &GetPipelines() { return pipelines_; }
    std::uint32_t Threads() const { return threads_; }
    // Keeps compiled programs and the driver's pipeline cache in `directory`
    // (empty: in memory only) and reads what an earlier run left there.
    // SaveCaches writes them back; the destructor does too.
    void SetCacheDirectory(const std::string &directory);
    void SaveCaches();
    // The calling thread's recording slot (0 for the frame thread).
    static std::uint32_t &ThreadSlot();

    // Starts the next frame: waits for its previous use to retire.
    Frame &BeginFrame();
    Frame *Current() { return current_; }
    // Submits the frame. `wait`/`signal` connect it to a swapchain.
    void EndFrame(VkSemaphore wait = VK_NULL_HANDLE, VkPipelineStageFlags waitStage = 0u,
                  VkSemaphore signal = VK_NULL_HANDLE);
    // Ends a frame whose recording failed (outside a pass; see
    // Gpu::AbandonFrame) so that nothing carries over to the next: it is
    // submitted as recorded, or, when its commands are unfinished, as an
    // empty submission. Either way the semaphores asked for wait and signal
    // once and the frame retires as usual. Without a frame, drops stale
    // semaphores.
    // When the commands are dropped, the image layouts tracked on the CPU
    // already count transitions that never ran: CommandsLost() then stays
    // true, and the images (so the context) should not be used further.
    void AbandonFrame() noexcept;
    bool CommandsLost() const { return commandsLost_; }
    // Semaphores a host shares with the frame: the next submission (a Flush
    // or EndFrame) waits on `semaphore` at `stage`, and EndFrame signals.
    // `value` is a timeline semaphore's value (0 for binary semaphores).
    void WaitOnNextSubmit(VkSemaphore semaphore, VkPipelineStageFlags stage, std::uint64_t value = 0u);
    void SignalAtFrameEnd(VkSemaphore semaphore, std::uint64_t value = 0u);
    // On the thread recording into `slot` (outside a pass): submits the
    // frame's commands queued before the slot and the slot's so far, and
    // waits for them, as Flush does for the frame thread; the slot then
    // continues in a new command buffer. Its fence is its own; no
    // semaphore goes with it.
    void FlushSlot(Frame &frame, Frame::Slot &slot);
    void SubmitSlotPart(Frame &frame, Frame::Slot &slot, bool wait);
    // Waits for every submitted frame.
    void Drain();
    // Submits what the current frame recorded so far without waiting, so
    // the GPU starts on it; the frame continues in a new command buffer.
    // Not inside a pass. On a thread recording into a slot: what comes
    // before the slot and the slot's commands so far (as FlushSlot, not
    // waited for).
    void Kick();
    // Kicks when the frame has recorded for a while since its last
    // submission (FOREVERVIEWER_VK_KICK_US, default 1000; 0: never).
    void KickIfDue();
    // Submits what the current frame recorded so far and waits for it (for
    // readback mid-frame); the frame then continues recording. On a
    // thread recording into a slot: what comes before the slot and the
    // slot's commands so far (see FlushSlot).
    void Flush();
    // Waits until frame `number` (Frame::Number) has executed: flushes it
    // when it is the one recording.
    void WaitFor(std::uint64_t number);
    // Defers `release` until every frame submitted so far has retired.
    void Retire(std::function<void()> release);
    // Query results of the last retired frame that used them.
    const std::vector<std::uint64_t> &OcclusionResults() const { return occlusionResults_; }
    // The samples an occlusion query of frame `number` counted, or nothing
    // while its frame has not executed; `wait` waits for it (flushing the
    // frame when it is the one recording). Queries of frames retired long
    // ago read 0.
    std::optional<std::uint64_t> OcclusionResult(std::uint64_t number, std::uint32_t query, bool wait);
    // The same for several queries of one frame, flushing it once.
    std::vector<std::optional<std::uint64_t>> OcclusionResults(std::uint64_t number,
                                                               const std::vector<std::uint32_t> &queries, bool wait);
    // A timestamp of a frame retired lately (Frame::WriteTimestamp), in
    // device ticks (DeviceCapabilities::timestampPeriodNs), or nothing.
    std::optional<std::uint64_t> TimestampResult(std::uint64_t number, std::uint32_t query) const;
    std::uint64_t RetiredFrame() const { return retired_; }
    SubmitStats &Stats() { return stats_; }
    // GPU milliseconds the frame retired last took (0 before any): the
    // sum of its submissions' times, without the gaps between them
    // (Kick), and from its start to its end, gaps included.
    double LastFrameGpuMs() const { return lastGpuMs_; }
    double LastFrameGpuSpanMs() const { return lastGpuSpanMs_; }

    // Bytes the frame ring gives constants per allocation alignment.
    VkDeviceSize ConstantAlignment() const { return constantAlignment_; }
    std::uint32_t MaxConstantBytes() const { return maxConstantBytes_; }

    // The table index an unbound sampler of a kind (TextureKind) reads:
    // opaque black, as GL's incomplete textures.
    std::uint32_t UnboundIndex(std::uint8_t kind) const;

private:
    std::optional<std::uint64_t> ReadOcclusion(std::uint64_t number, std::uint32_t query, bool wait, bool flush);
    friend class Frame;
    // Ends the frame's current primary command buffer and submits it with
    // the pending waits (and signals when `withSignals`).
    void Submit(Frame &frame, bool withSignals, VkFence fence, const char *operation, bool withCommands = true);
    void WaitFence(VkFence fence, GpuWait place, const char *operation);
    Device &device_;
    Allocator allocator_;
    SamplerCache samplers_;
    TextureTable textures_;
    PipelineLayout layout_;
    Pipelines pipelines_;
    std::uint32_t threads_ = 1u;
    std::string cacheDirectory_;
    std::string pipelineCacheFile_;
    VkDeviceSize constantAlignment_ = 256u;
    std::uint32_t maxConstantBytes_ = 65536u;
    std::array<std::unique_ptr<Frame>, FramesInFlight> frames_;
    Frame *current_ = nullptr;
    std::uint64_t number_ = 0u;
    std::uint64_t retired_ = 0u;
    double lastGpuMs_ = 0.0;
    double lastGpuSpanMs_ = 0.0;
    std::vector<std::uint64_t> occlusionResults_;
    // The occlusion results of the last frames retired, by frame number.
    std::deque<std::pair<std::uint64_t, std::vector<std::uint64_t>>> occlusionHistory_;
    std::deque<std::pair<std::uint64_t, std::vector<std::uint64_t>>> timestampHistory_;
    struct SubmitSemaphore { VkSemaphore semaphore; VkPipelineStageFlags stage; std::uint64_t value; };
    bool commandsLost_ = false;
    std::vector<SubmitSemaphore> pendingWaits_;
    std::vector<SubmitSemaphore> pendingSignals_;
    std::unique_ptr<Image> unbound2D_;
    std::unique_ptr<Image> unboundCube_;
    std::uint32_t unboundCubeIndex_ = 0u;
    SubmitStats stats_;
};

}  // namespace foreverviewer::vk
