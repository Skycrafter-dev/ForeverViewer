#pragma once

// The renderer's GPU interface: textures, buffers and render targets by
// handle, and drawing through DrawState.
//
// Handles are small integers the renderer stores in its own structures
// (meshes, material tables). 0 is no object.
//
// Drawing: the frame thread selects a render target (SetTarget); the first
// draw or clear on it begins a pass, and anything that cannot run inside a
// pass (copies, readback, compute, another target) ends it. DrawState holds
// what the next draw uses: program, constant values, textures, fixed
// function state and vertex input. The frame thread draws through Main();
// recording workers each draw through their own DrawState into the pass's
// segments, starting from a snapshot of the frame thread's state.

#include "app/vk/frame.h"
#include "app/vk/kernels.h"
#include "app/vk/state_audit.h"

#include <algorithm>
#include <array>
#include <functional>
#include <atomic>
#include <stdexcept>
#include <initializer_list>
#include <cstdint>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace foreverviewer::vk {

class Culler;
class HiZ;
struct CullPass;

using TextureId = std::uint32_t;
using BufferId = std::uint32_t;

// A texture: its image and the sampling state the GL kept with it.
struct Texture {
    std::unique_ptr<Image> image;
    SamplerDesc sampling;
    // Mip levels holding content (GL's base/max level).
    std::uint32_t baseLevel = 0u;
    std::uint32_t maxLevel = 1000u;
    // Table indices by sampler and view, for the pairs in use.
    // Draw states on any thread read them without locking: entries are
    // only appended (under Gpu's lock) and published by entryCount.
    struct TableEntry { SamplerDesc sampling; VkImageView view; std::uint32_t index; };
    static constexpr std::uint32_t MaxTableEntries = 32u;
    std::array<TableEntry, MaxTableEntries> entries{};
    std::atomic<std::uint32_t> entryCount{0u};
    bool srgb = false;  // sample through the sRGB view
};

struct GpuBuffer {
    Buffer buffer;
    VkBufferUsageFlags usage = 0u;
    MemoryUse use = MemoryUse::Device;
};

// Vertex input: buffers by binding and attributes, as a pipeline sees them.
struct VertexInputState {
    std::array<VkBuffer, MaxVertexBindings> buffers{};
    std::array<VkDeviceSize, MaxVertexBindings> offsets{};
    std::array<std::uint16_t, MaxVertexBindings> strides{};
    std::uint16_t instanceBindings = 0u;
    std::uint8_t bindingCount = 0u;
    std::array<VertexAttribute, MaxVertexAttributes> attributes{};
    std::uint8_t attributeCount = 0u;
    VkBuffer indexBuffer = VK_NULL_HANDLE;
    VkDeviceSize indexOffset = 0u;
    VkIndexType indexType = VK_INDEX_TYPE_UINT32;
    // Locations without an array read a constant: (0, 0, 0, 1) unless set
    // here (GL's glVertexAttrib4f). They stream through ConstantBinding.
    std::array<std::array<float, 4>, MaxVertexAttributes> constants{};
    std::uint32_t constantMask = 0u;  // bit per location set
    void Constant(std::uint32_t location, float x, float y = 0.0f, float z = 0.0f, float w = 1.0f) {
        constants[location] = {x, y, z, w};
        constantMask |= 1u << location;
    }
    void Attribute(std::uint32_t location, std::uint32_t binding, VkFormat format, std::uint32_t offset);
    void RemoveAttribute(std::uint32_t location);
    void Binding(std::uint32_t binding, VkBuffer buffer, VkDeviceSize offset, std::uint32_t stride,
                 bool perInstance = false);
    void Clear() { *this = VertexInputState{}; }
};

class Gpu;
class Culler;
struct CullPass;

// What DrawState notes while it records draws for execution in later
// frames (DrawState::RecordResident): the runs (one indirect multi-draw
// each, whose commands later frames rewrite), the constant spans they
// bind, and each draw's run and record.
// Offsets are into the recorder's Arena.
struct ResidentRecording {
    // Each draw a run of its own (see ResidentWindow::RunPerDraw).
    bool runPerDraw = false;
    struct Run {
        VkDeviceSize records = 0u;   // the run's first record
        std::uint32_t recordBytes = 0u;
        VkDeviceSize commands = 0u;  // VkDrawIndexedIndirectCommand[draws] (or VkDrawIndirectCommand)
        std::uint32_t draws = 0u;
        std::uint32_t span = 0u;     // spans index
        bool indexed = true;
    };
    struct Span {
        VkDeviceSize offset = 0u;    // the constant block's bytes
        std::uint32_t bytes = 0u;
        const Program *program = nullptr;
        // The program's words the recorded draws wrote before the block was
        // written, a bit per word (the others hold the start state's).
        std::vector<std::uint64_t> written;
    };
    struct Draw {
        std::uint32_t run = 0u, index = 0u;  // record index within the run
        std::uint32_t count = 0u, first = 0u;
        std::int32_t vertexOffset = 0;
    };
    std::vector<Run> runs;
    std::vector<Span> spans;
    std::vector<Draw> draws;
    // The large records written (the program's bytes from LargeOffset).
    std::vector<Span> larges;
    // Per program whose resident variant has frame uniforms: the buffer its
    // draws read them from (FrameBinding), `bytes` long (the window writes
    // the frame uniforms' start values there each frame).
    struct Frame {
        VkDeviceSize offset = 0u;
        std::uint32_t bytes = 0u;
        const Program *program = nullptr;
        VkBuffer buffer = VK_NULL_HANDLE;  // (the recording's)
    };
    std::vector<Frame> frames;
    // A draw could not be recorded so (no resident variant, not batchable).
    bool failed = false;
};

// The vertex binding constant attributes read from (stride 0).
constexpr std::uint32_t ConstantBinding = MaxVertexBindings - 1u;

// What the next draw uses. One per recording thread.
class DrawState {
public:
    explicit DrawState(Gpu &gpu) : gpu_(gpu) {}

    // The program and its constant values. Values persist per program, as
    // GL uniforms do, until set again.
    void UseProgram(const Program *program);
    const Program *CurrentProgram() const { return program_; }
    void Set(const Constant &slot, float value);
    void Set(const Constant &slot, float x, float y);
    void Set(const Constant &slot, float x, float y, float z);
    void Set(const Constant &slot, float x, float y, float z, float w);
    void Set(const Constant &slot, int value);
    void Set(const Constant &slot, int x, int y);
    void Set(const Constant &slot, int x, int y, int z, int w);
    void SetUnsigned(const Constant &slot, std::uint32_t value);
    void SetUnsigned(const Constant &slot, std::uint32_t x, std::uint32_t y);
    void Set(const Constant &slot, bool value) { Set(slot, value ? 1 : 0); }
    // Arrays of `count` elements of `components` floats (or ints) each.
    void SetFloats(const Constant &slot, const float *values, std::uint32_t components, std::uint32_t count = 1u,
                   std::uint32_t firstElement = 0u);
    void SetInts(const Constant &slot, const std::int32_t *values, std::uint32_t components,
                 std::uint32_t count = 1u, std::uint32_t firstElement = 0u);
    // Column-major matrices, `count` of them (transpose as glUniformMatrix).
    void SetMatrix4(const Constant &slot, const float *values, std::uint32_t count = 1u, bool transpose = false);
    void SetMatrix3(const Constant &slot, const float *values, std::uint32_t count = 1u, bool transpose = false);
    void SetMatrix2(const Constant &slot, const float *values, std::uint32_t count = 1u, bool transpose = false);
    // Reads back a value (for code that saves and restores one).
    void Get(const Constant &slot, float *values, std::uint32_t components) const;

    // A sampler uniform reads `texture` with its own sampling state, or with
    // `sampling` when given (GL's sampler objects). 0 reads opaque black.
    void SetTexture(const Constant &slot, TextureId texture, std::uint32_t element = 0u);
    void SetTexture(const Constant &slot, TextureId texture, const SamplerDesc &sampling,
                    std::uint32_t element = 0u);
    // A texture whose view or sampler the caller made.
    void SetTextureView(const Constant &slot, VkImageView view, VkSampler sampler, std::uint32_t element = 0u);
    // The bindless table's index of a texture with a sampling (0: the
    // table's unbound entry of `kind`).
    std::uint32_t BindlessIndex(TextureId texture, const SamplerDesc *sampling, std::uint8_t kind);
    // While set, value and texture sets of `program` do nothing (the
    // caller's draw will take another program); null ends it.
    void SuppressValues(const Program *program) { suppressed_ = program; }
    const Program *SuppressedValues() const { return suppressed_; }

    // Fixed-function state (the pipeline parts the renderer controls).
    PipelineDesc &Pipeline() { return desc_; }
    void Blend(bool enable, VkBlendFactor source = VK_BLEND_FACTOR_ONE,
               VkBlendFactor destination = VK_BLEND_FACTOR_ZERO, VkBlendOp op = VK_BLEND_OP_ADD);
    void BlendSeparate(bool enable, VkBlendFactor sourceColor, VkBlendFactor destinationColor,
                       VkBlendFactor sourceAlpha, VkBlendFactor destinationAlpha,
                       VkBlendOp colorOp = VK_BLEND_OP_ADD, VkBlendOp alphaOp = VK_BLEND_OP_ADD,
                       std::uint32_t attachment = ~0u);
    void ColorMask(bool red, bool green, bool blue, bool alpha, std::uint32_t attachment = ~0u);
    // Each piece of state on its own, as renderer code sets it.
    void BlendEnable(bool enable, std::uint32_t attachment = ~0u);
    void BlendFunc(VkBlendFactor source, VkBlendFactor destination, std::uint32_t attachment = ~0u);
    void BlendFuncSeparate(VkBlendFactor sourceColor, VkBlendFactor destinationColor, VkBlendFactor sourceAlpha,
                           VkBlendFactor destinationAlpha, std::uint32_t attachment = ~0u);
    void BlendEquation(VkBlendOp colorOp, VkBlendOp alphaOp, std::uint32_t attachment = ~0u);
    void BlendEquation(VkBlendOp op) { BlendEquation(op, op); }
    void CullEnable(bool enable) { AuditWrite(AuditCull); cullEnabled_ = enable; UpdateCull(); }
    void CullFace(VkCullModeFlags face) { AuditWrite(AuditCull); cullFace_ = face; UpdateCull(); }
    void FrontFace(VkFrontFace front) { AuditWrite(AuditCull); desc_.frontFace = static_cast<std::uint8_t>(front); }
    void PolygonOffsetEnable(bool enable) { AuditWrite(AuditDepthBias); desc_.depthBias = enable; }
    void PolygonOffsetValues(float factor, float units, float clamp = 0.0f) {
        AuditWrite(AuditDepthBiasValues);
        depthBias_ = {units, clamp, factor};
    }
    bool BlendEnabled(std::uint32_t attachment = 0u) const { return desc_.blend[attachment].enable != 0u; }
    bool DepthTestEnabled() const { return desc_.depthTest != 0u; }
    bool DepthWriteEnabled() const { return desc_.depthWrite != 0u; }
    VkCompareOp DepthCompareOp() const { return static_cast<VkCompareOp>(desc_.depthCompare); }
    bool CullEnabled() const { return cullEnabled_; }
    VkCullModeFlags CullFaceMode() const { return cullFace_; }
    const std::array<float, 3> &DepthBiasValues() const { return depthBias_; }
    std::uint32_t ColorWriteMask(std::uint32_t attachment = 0u) const { return desc_.blend[attachment].writeMask; }
    void Depth(bool test, bool write, VkCompareOp compare = VK_COMPARE_OP_LESS);
    void DepthTest(bool test) { AuditWrite(AuditDepthTest); desc_.depthTest = test; }
    void DepthWrite(bool write) { AuditWrite(AuditDepthWrite); desc_.depthWrite = write; }
    void DepthCompare(VkCompareOp compare) {
        AuditWrite(AuditDepthCompare);
        desc_.depthCompare = static_cast<std::uint8_t>(compare);
    }
    // `front` is the winding as GL sees it (the renderer's coordinates).
    void Cull(VkCullModeFlags mode, VkFrontFace front = VK_FRONT_FACE_COUNTER_CLOCKWISE);
    void PolygonOffset(bool enable, float factor = 0.0f, float units = 0.0f, float clamp = 0.0f);
    void Stencil(bool enable);
    void StencilFunction(VkCompareOp compare, std::uint32_t reference, std::uint32_t mask,
                         VkStencilFaceFlags faces = VK_STENCIL_FACE_FRONT_AND_BACK);
    void StencilOperation(VkStencilOp fail, VkStencilOp depthFail, VkStencilOp pass,
                          VkStencilFaceFlags faces = VK_STENCIL_FACE_FRONT_AND_BACK);
    void StencilWriteMask(std::uint32_t mask);
    void StencilReference(std::uint32_t reference) { AuditWrite(AuditStencilState); stencil_[0] = reference; }
    void Topology(VkPrimitiveTopology topology) { AuditWrite(AuditTopology); desc_.topology = topology; }
    void PolygonMode(VkPolygonMode mode) {
        AuditWrite(AuditPolygonMode);
        desc_.polygonMode = static_cast<std::uint8_t>(mode);
    }
    void DepthClamp(bool clamp) { AuditWrite(AuditDepthClamp); desc_.depthClamp = clamp; }
    void ZeroToOneDepth(bool zeroToOne) { AuditWrite(AuditZeroToOne); desc_.zeroToOneDepth = zeroToOne; }
    bool ZeroToOne() const { return desc_.zeroToOneDepth != 0u; }
    // GL's upper-left clip origin: NDC +1 lands on row 0, and winding keeps
    // its sense (the native top-origin raster of multisample captures).
    void TopOrigin(bool top) { AuditWrite(AuditTopOrigin); topOrigin_ = top; }
    bool IsTopOrigin() const { return topOrigin_; }
    void ClipPlanes(std::uint32_t mask) { AuditWrite(AuditClipPlanes); desc_.clipPlanes = static_cast<std::uint8_t>(mask); }
    void AlphaToCoverage(bool enable) { AuditWrite(AuditAlphaToCoverage); desc_.alphaToCoverage = enable; }
    void ProvokingFirst(bool first) { AuditWrite(AuditProvoking); desc_.provokingFirst = first; }
    void BlendConstants(float red, float green, float blue, float alpha);
    void LineWidth(float width) { AuditWrite(AuditLineWidth); lineWidth_ = width; }

    // Where draws land in the target (GL window coordinates: origin at the
    // bottom left, as images are stored).
    void Viewport(float x, float y, float width, float height);
    void DepthRange(float nearValue, float farValue);
    void Scissor(bool enable, std::int32_t x = 0, std::int32_t y = 0, std::int32_t width = 0,
                 std::int32_t height = 0);
    void ScissorEnable(bool enable) { AuditWrite(AuditScissorEnable); scissorEnabled_ = enable; }
    void ScissorBox(std::int32_t x, std::int32_t y, std::int32_t width, std::int32_t height) {
        AuditWrite(AuditScissorBox);
        scissor_ = {x, y, width, height};
    }
    void ClipPlaneEnable(std::uint32_t plane, bool enable) {
        AuditWrite(AuditClipPlanes);
        if (enable) desc_.clipPlanes = static_cast<std::uint8_t>(desc_.clipPlanes | (1u << plane));
        else desc_.clipPlanes = static_cast<std::uint8_t>(desc_.clipPlanes & ~(1u << plane));
    }
    bool ScissorEnabled() const { return scissorEnabled_; }
    std::array<std::int32_t, 4> ScissorBox() const { return scissor_; }
    struct Rect { float x, y, width, height; };
    Rect CurrentViewport() const { return {viewport_[0], viewport_[1], viewport_[2], viewport_[3]}; }

    // Vertex input for the next draws.
    VertexInputState &Vertices() {
        AuditWrite(AuditVertexInput);
        return vertices_;
    }
    void StorageBuffer(std::uint32_t binding, VkBuffer buffer, VkDeviceSize offset = 0u,
                       VkDeviceSize range = VK_WHOLE_SIZE);
    void StorageBuffer(std::uint32_t binding, BufferId buffer, VkDeviceSize offset = 0u,
                       VkDeviceSize range = VK_WHOLE_SIZE);

    // Batching: while on, draws of programs with a record variant (see
    // Program::Records) put their constants in a record and an indirect
    // command in this frame's ring instead of drawing, and consecutive ones
    // whose state is equal but for those constants go as one multi-draw.
    // The pending run is drawn before anything else this state records,
    // and when batching stops or the state records elsewhere.
    void Batch(bool on);
    bool Batching() const { return batching_; }
    // While set (with Batch on and a logging recorder, see
    // Recorder::BeginLog), draws are recorded for later frames: through the
    // programs' resident variants (Program::Resident), each run one logged
    // indirect draw, every draw its own command (no instance folding), all
    // noted in `recording`.
    void RecordResident(ResidentRecording *recording) {
        FlushBatch();
        if (recording != nullptr && recording != resident_) {
            // A new recording: no word written yet, and no replay skips
            // words an earlier draw wrote (see BeginReplay).
            for (auto &entry : values_) {
                entry.second.residentWritten.clear();
                entry.second.overlay = false;
            }
        }
        resident_ = recording;
        arenaFrame_ = ~std::uint64_t(0);
    }
    void FlushBatch();
    // Forgets the pending run and the recorder of a frame being abandoned,
    // recording nothing.
    void DiscardFrame();
    // GPU culling of batched indexed runs: while a pass is set, each run
    // is added to it (Culler::Add) against `view` and draws the commands
    // the cull keeps. Bounds gives the following draws' world box (center,
    // half extent) and CullFlags; a draw with flags 0 is always kept.
    // Depth-only drawing (an occluder depth pre-pass): while a rule is set,
    // draws write no colour and run without their fragment stage, and only
    // those the rule allows draw: the rule's program, constants as it says
    // (the fragment stage then cannot discard or write anything but colour:
    // the rule's maker vouches for that), depth tested LEQUAL and written,
    // no blending, logic op, stencil or alpha to coverage. The others are
    // left out (captured all the same: a replay decides again).
    struct DepthOnlyRule {
        const Program *program = nullptr;
        struct Term {
            Constant constant;
            std::int32_t value = 0;
            bool equal = true;  // the constant's first word == value, else !=
        };
        std::vector<Term> terms;
        // A pre-pass instead (forcedValue != 0): the draws keep their
        // fragment stage and colour writes, with the specialized uniform
        // `forced` (an int) taken as forcedValue, so that the program
        // writes what that value selects into the pass's targets.
        Constant forced;
        std::uint32_t forcedValue = 0u;
    };
    void DepthOnly(const DepthOnlyRule *rule) { depthOnly_ = rule; }
    const DepthOnlyRule *DepthOnlyMode() const { return depthOnly_; }
    // A constant derived from others: before each draw with the flag's
    // program, `target` (an int) is set to 1 if every term holds, else 0.
    struct DerivedFlag {
        const Program *program = nullptr;
        Constant target;
        std::vector<DepthOnlyRule::Term> terms;
    };
    void Derive(const DerivedFlag *flag) { derived_ = flag; }
    void CullInto(Culler *culler, CullPass *pass, std::uint32_t view = 0u);
    // The flags take the pipeline's window mapping (CullFlipY,
    // CullDepthDirect); CullOcclusion is dropped where the state lets a
    // hidden draw change something.
    void Bounds(const std::array<float, 4> &center, const std::array<float, 4> &half, std::uint32_t flags);
    // The same with the draw's own clip matrix (column-major), the box in
    // the coordinates it transforms (CullRecordClip is added to `flags`).
    void Bounds(const float *clip, const std::array<float, 4> &center, const std::array<float, 4> &half,
                std::uint32_t flags);
    // Draws with everything above.
    void Draw(std::uint32_t vertices, std::uint32_t firstVertex = 0u, std::uint32_t instances = 1u,
              std::uint32_t firstInstance = 0u);
    void DrawIndexed(std::uint32_t indices, std::uint32_t firstIndex = 0u, std::int32_t vertexOffset = 0,
                     std::uint32_t instances = 1u, std::uint32_t firstInstance = 0u);
    void DrawIndexedIndirect(VkBuffer buffer, VkDeviceSize offset, std::uint32_t count, std::uint32_t stride);
    void DrawIndexedIndirectCount(VkBuffer buffer, VkDeviceSize offset, VkBuffer countBuffer,
                                  VkDeviceSize countOffset, std::uint32_t maxCount, std::uint32_t stride);
    void DrawIndirect(VkBuffer buffer, VkDeviceSize offset, std::uint32_t count, std::uint32_t stride);
    // Streams vertices/indices for one draw (GL's client-side arrays).
    RingSpan Stream(const void *bytes, std::size_t size, VkDeviceSize alignment = 16u);

    // Clears within the scissor (or the whole target), honouring nothing
    // else: GL's glClear with full masks.
    void ClearColor(float red, float green, float blue, float alpha, std::uint32_t attachment = 0u);
    void ClearDepthStencil(bool depth, float value, bool stencil = false, std::uint32_t stencilValue = 0u);

    void BeginQuery(std::uint32_t query);
    void EndQuery(std::uint32_t query);

    // Everything but program constant values, for code that restores the
    // state it changed.
    struct Saved {
        const Program *program;
        PipelineDesc desc;
        VertexInputState vertices;
        std::array<float, 4> viewport;
        std::array<float, 2> depthRange;
        bool scissorEnabled;
        std::array<std::int32_t, 4> scissor;
        std::array<float, 3> depthBias;
        std::array<std::uint32_t, 3> stencil;
        std::array<float, 4> blendConstants;
        float lineWidth;
        bool topOrigin;
        bool cullEnabled;
        VkCullModeFlags cullFace;
        std::array<std::array<VkDeviceSize, 3>, StorageBufferBindings> storage;
        std::array<VkBuffer, StorageBufferBindings> storageBuffers;
        // The audit's field marks then (FOREVERVIEWER_STATE_AUDIT).
        std::uint64_t auditGeneration = 0u;
        std::uint32_t auditFields = 0u;
        std::array<std::uint64_t, AuditFieldCount> auditFieldWriters{};
    };
    Saved Save() const {
        Saved saved{program_, desc_, vertices_, viewport_, depthRange_, scissorEnabled_, scissor_, depthBias_,
                    stencil_, blendConstants_, lineWidth_, topOrigin_, cullEnabled_, cullFace_, {}, {}};
        for (std::uint32_t binding = 0u; binding < StorageBufferBindings; ++binding) {
            saved.storageBuffers[binding] = storage_[binding].buffer;
            saved.storage[binding] = {storage_[binding].offset, storage_[binding].range, 0u};
        }
        saved.auditGeneration = auditGeneration_;
        saved.auditFields = auditFields_;
        saved.auditFieldWriters = auditFieldWriters_;
        return saved;
    }
    void Restore(const Saved &saved) {
        program_ = saved.program; desc_ = saved.desc; vertices_ = saved.vertices; viewport_ = saved.viewport;
        depthRange_ = saved.depthRange; scissorEnabled_ = saved.scissorEnabled; scissor_ = saved.scissor;
        depthBias_ = saved.depthBias; stencil_ = saved.stencil; blendConstants_ = saved.blendConstants;
        lineWidth_ = saved.lineWidth; topOrigin_ = saved.topOrigin;
        cullEnabled_ = saved.cullEnabled; cullFace_ = saved.cullFace;
        for (std::uint32_t binding = 0u; binding < StorageBufferBindings; ++binding) {
            storage_[binding] = {saved.storageBuffers[binding], saved.storage[binding][0], saved.storage[binding][1]};
        }
        storageDirty_ = ~0u;
        // The fields hold what they held then: written in this stage only
        // if they were then.
        if (StateAudit::On()) {
            AuditSync();
            auditFields_ = saved.auditGeneration == auditGeneration_ ? saved.auditFields : 0u;
            auditFieldWriters_ = saved.auditFieldWriters;
        }
    }

    // Capturing: each draw also appends what it drew (see CapturedDraw) to
    // a list, and the constant words written meanwhile are noted, so that
    // later frames can draw the same again over their own pass state.
    struct CapturedDraw;
    void Capture(std::vector<CapturedDraw> *draws);
    // Draws a captured draw again: its state, the constant words its
    // instance wrote over the current values, then patch(this) to change
    // values for this frame, then the draw.
    // (`vertexOffset`: added to the draw's.)
    template <typename Patch>
    void Replay(const CapturedDraw &draw, const Patch &patch, std::int32_t vertexOffset = 0);
    // The same without the draw: only the state and values it leaves.
    template <typename Patch>
    void ReplayWithoutDraw(const CapturedDraw &draw, const Patch &patch) {
        BeginReplay(draw);
        patch(*this);
    }
    // While capturing: appends what the code changed after its last draw
    // (a CapturedDraw with `end` set and no draw), if anything; ReplayEnd
    // sets it again.
    void CaptureEnd();
    void ReplayEnd(const CapturedDraw &end);
    // Whether a captured draw replayed while recording resident draws goes
    // as a record of a run (else it would be recorded as is, for every
    // frame: see RecordResident).
    static bool ResidentBatchable(const CapturedDraw &draw);

    // Copies the frame thread's state (for workers starting a run); other
    // must not change while this state draws.
    void CopyStateFrom(const DrawState &other);
    // Takes the state a worker left after drawing (having started with
    // CopyStateFrom this state): its fixed-function state and the values
    // of the programs it wrote, as if this state had drawn what it drew.
    void AdoptStateFrom(DrawState &other);
    // Holds a copy of every program value `other` holds now (leaving
    // other's change tracking, see SnapshotOf, as it is).
    void KeepValuesOf(const DrawState &other);
    // Takes back every program value `kept` (KeepValuesOf this state)
    // holds, and the state `saved`: as this state was then.
    void RestoreFrom(DrawState &kept, const Saved &saved);
    // Makes this state a copy of other's that holds every program's values
    // itself (other's changed since the last snapshot are copied again), so
    // workers can start from it (CopyStateFrom) while other keeps drawing.
    void SnapshotOf(DrawState &other);
    // The bytes of a program's constant block as this state holds them.
    const std::vector<std::byte> &ValuesOf(const Program &program) const;
    // The recorder draws go to: the frame thread's segment or a worker's.
    void RecordInto(Recorder *recorder) {
        FlushBatch();
        if (pendingEnd_ != nullptr) WritePendingEnd();
        // A segment left draws nothing more: end it on this thread.
        if (recorder_ != nullptr && recorder_ != recorder) recorder_->Finish();
        recorder_ = recorder;
        // Batch memory taken from another source (ring, arena) is not for
        // this recorder's commands.
        if (recorder != nullptr && recorder->MemorySource() != batchSource_) {
            batchSource_ = recorder->MemorySource();
            arenaFrame_ = ~std::uint64_t(0);
        }
        lastInstanceKey_ = 0u;
        recorderPass_ = recorder == nullptr ? nullptr
                : recorder->OwnPass() != nullptr ? recorder->OwnPass() : CurrentPassOf(gpu_);
        // A new command buffer has none of the storage buffers pushed.
        storageDirty_ = ~0u;
    }
    Recorder *CurrentRecorder() const { return recorder_; }
    // Drops the values of programs destroyed since the last call.
    void ForgetDeadPrograms();
    // Drops bindings of a buffer being destroyed, so that no later draw
    // reads it (or a new buffer given the same handle) by accident.
    void ForgetBuffer(VkBuffer buffer) {
        for (StorageBinding &binding : storage_) {
            if (binding.buffer == buffer) binding = {};
        }
        storageDirty_ = ~0u;
        for (VkBuffer &bound : vertices_.buffers) {
            if (bound == buffer) bound = VK_NULL_HANDLE;
        }
        if (vertices_.indexBuffer == buffer) vertices_.indexBuffer = VK_NULL_HANDLE;
    }
    std::uint64_t Draws() const { return draws_; }
    // Diagnostic (FOREVERVIEWER_INSTANCE_STATS): draws since the last call,
    // those drawing what the state's previous draw drew (same state and
    // arguments but constants and firstInstance: one instanced draw), and
    // the distinct such keys among them (fully regrouped). Null when off.
    struct InstanceStats {
        long draws = 0, adjacent = 0, distinct = 0;
        // Distinct keys leaving out the constant attributes, the vertex
        // buffer offsets, the large arrays.
        long anyAttributes = 0, anyOffsets = 0, anyLarge = 0;
    };
    static bool TakeInstanceStats(InstanceStats *stats);

    // What draws cost in work, counted while FOREVERVIEWER_DRAW_STATS is
    // set (Gpu prints them every that many frames).
    struct Stats {
        std::uint64_t draws = 0u, resolves = 0u, uploads = 0u,
                      uploadBytes = 0u, largeUploads = 0u, largeBytes = 0u, largeReused = 0u, constantBinds = 0u,
                      valueCopies = 0u;
    };
    static bool Counting();
    Stats &Counts() { return stats_; }
    // With FOREVERVIEWER_DRAW_STATS_UNIFORMS also: per program, uploads of
    // its constants and how often each 16-byte row changed between them.
    struct UploadRows {
        std::vector<std::byte> previous;
        std::uint64_t uploads = 0u;
        std::vector<std::uint64_t> changes;
        std::uint64_t draws = 0u, frameThreadDraws = 0u;
    };
    std::unordered_map<const Program *, UploadRows> &RowCounts() { return uploadRows_; }

private:
    const Program *suppressed_ = nullptr;
    friend class Gpu;
    struct ProgramValues {
        std::vector<std::byte> bytes;
        // Bit 0: the constants changed since uploaded, bit 1: the large arrays.
        std::uint32_t dirty = 3u;
        RingSpan last{};
        RingSpan lastLarge{};
        // The frame (Frame::Number) whose ring holds last and lastLarge.
        std::uint64_t frame = ~std::uint64_t(0);
        // Counts changes of the large arrays.
        std::uint64_t largeVersion = 0u;
        // Constant words outside the program's instanced uniforms (see
        // Program::InstanceWord) changed since the last check, a bit per
        // word (all: every word): runs of instance records end where they
        // differ from the run's first draw.
        std::vector<std::uint64_t> sharedWritten;
        // While recording resident draws: the words written, a bit per word.
        std::vector<std::uint64_t> residentWritten;
        void ResidentWritten(std::size_t offset, std::size_t size) {
            const std::size_t first = offset / 4u, end = (offset + size + 3u) / 4u;
            if (residentWritten.size() * 64u < end) residentWritten.resize((end + 63u) / 64u, 0u);
            for (std::size_t word = first; word < end; ++word) residentWritten[word / 64u] |= 1ull << (word % 64u);
        }
        bool sharedAll = false;
        bool sharedAny = false;
        // Marks the words of [offset, offset + size) outside the program's
        // instanced uniforms.
        void SharedWritten(const Program &program, std::uint32_t offset, std::uint32_t size) {
            const std::uint32_t first = offset / 4u, end = (offset + size + 3u) / 4u;
            if (sharedWritten.size() * 64u < end) sharedWritten.resize((end + 63u) / 64u, 0u);
            for (std::uint32_t word = first; word < end;) {
                const std::uint32_t bit = word % 64u, bits = std::min(64u - bit, end - word);
                const std::uint64_t mask = ((bits == 64u ? ~0ull : (1ull << bits) - 1u) << bit) &
                        ~program.InstanceMask(word / 64u);
                sharedWritten[word / 64u] |= mask;
                if (mask != 0u) sharedAny = true;
                word += bits;
            }
        }
        // copyEpoch_ when the bytes were taken from source_ (or set), and
        // when they were last written.
        std::uint64_t epoch = 0u;
        std::uint64_t writeEpoch = ~std::uint64_t(0);
        // While overlay is set: the last replayed draw's words outside the
        // instanced uniforms (CapturedDraw::shared) and the words written
        // since (a bit per word): a replay of equal words then only writes
        // those again (see BeginReplay).
        bool overlay = false;
        bool touchedAny = false;
        std::uint64_t overlaySerial = 0u;  // CapturedDraw::Words::serial
        std::vector<std::uint64_t> touched;
        void Touch(std::size_t offset, std::size_t size) {
            const std::size_t first = offset / 4u, end = (offset + size + 3u) / 4u;
            if (touched.size() * 64u < end) touched.resize((end + 63u) / 64u, 0u);
            for (std::size_t word = first; word < end;) {
                const std::size_t bit = word % 64u, bits = std::min<std::size_t>(64u - bit, end - word);
                touched[word / 64u] |= (bits == 64u ? ~0ull : (1ull << bits) - 1u) << bit;
                word += bits;
            }
            touchedAny = true;
        }
        // The large arrays' last uploads in frame recentFrame: values that
        // come back (instances sharing their lights) reuse their span.
        struct LargeUpload {
            RingSpan span{};
            std::vector<std::byte> bytes;
        };
        std::array<LargeUpload, 4> recentLarge{};
        std::uint32_t recentLargeNext = 0u;
        std::uint64_t recentFrame = ~std::uint64_t(0);
        // Counts changes of the bytes; in a snapshot, the version copied.
        std::uint64_t version = 0u;
        std::uint64_t copiedVersion = ~std::uint64_t(0);
        // Listed in changedPrograms_ since the last snapshot.
        bool listed = false;
    };
    ProgramValues &Values();
    // Copies `from`'s bytes into this state's values of program `id`.
    void TakeValues(std::uint32_t id, const ProgramValues &from);
    std::byte *Slot(const Constant &slot, std::uint32_t element);
    void BeginReplay(const CapturedDraw &draw);
    // BeginReplay's parts: the captured state, and the captured words
    // written over the values (overlay: the draw's own, else words written
    // after a draw, see CaptureEnd).
    void ReplayState(const Saved &state);
    void ReplayWords(const CapturedDraw &draw, bool overlay);
    void EndReplay(const CapturedDraw &draw, std::int32_t vertexOffset = 0);
    void CaptureDraw(bool indexed, std::uint32_t count, std::uint32_t first, std::int32_t vertexOffset,
                     std::uint32_t instances, std::uint32_t firstInstance);
    // Writes into the current program's values (from Slot), marking them
    // for upload when they change.
    void Write(std::byte *at, const void *bytes, std::size_t size);
    // Marks the parts of the current program's values that bytes at
    // offset changed (for upload; the large arrays' version too).
    void MarkChanged(ProgramValues &values, std::size_t offset, std::size_t size);
    // Notes a program's values changed, for the next SnapshotOf this state.
    void NoteChanged(ProgramValues &values);
    void WriteMatrix(std::byte *at, const float *values, std::uint32_t size, bool transpose);
    Recorder &Target();
    // pipelineProgram: the program the pipeline is made of (a record
    // variant) when not the current one.
    void Prepare(const Program *pipelineProgram = nullptr);
    bool BatchDraw(bool indexed, std::uint32_t count, std::uint32_t first, std::int32_t vertexOffset,
                   std::uint32_t instances, std::uint32_t firstInstance);
    bool SameRun(bool indexed) const;
    bool SharedUnchanged(ProgramValues &values) const;
    void NoteSharedBreak(std::size_t at) const;
    // A run of batched draws: the state they share, where their records
    // and commands are (consecutive), and how many.
    struct BatchRun {
        // Records; commands: indirect commands, fewer when consecutive draws
        // of the same mesh go as instances of one command.
        std::uint32_t count = 0u;
        std::uint32_t commandCount = 0u;
        std::uint32_t commandBytes = 0u;
        // Instance records: what a record takes from the constants, and the
        // shared constants the run was started with (see BatchDraw).
        const std::vector<RecordCopy> *copies = nullptr;
        const void *values = nullptr;
        std::uint64_t largeVersion = 0u;
        // The constants before the large arrays at the run's first draw.
        std::vector<std::byte> shared;
        struct Command {
            std::uint32_t count = 0u, first = 0u;
            std::int32_t vertexOffset = 0;
            std::uint32_t instances = 0u;
        } last;
        std::uint32_t capacity = 0u;
        bool indexed = false;
        std::uint32_t recordBytes = 0u;
        // The program's constants in a record, and whether its large
        // record's index follows them.
        std::uint32_t constantBytes = 0u;
        bool large = false;
        Recorder *recorder = nullptr;
        std::byte *records = nullptr;
        std::byte *commands = nullptr;
        VkBuffer commandBuffer = VK_NULL_HANDLE;
        // Resident recording: where the records start, the constant span.
        VkDeviceSize recordsOffset = 0u;
        std::uint32_t span = 0u;
        VkDeviceSize commandOffset = 0u;
        Saved state{};
        std::uint64_t largeOffset = 0u;
        // Culled runs: the pass and view, and each record's bounds (two
        // vec4) and flags, consecutive like the records.
        CullPass *cullPass = nullptr;
        std::uint32_t cullView = 0u;
        std::byte *bounds = nullptr;
        RingSpan boundsSpan{};
        std::byte *flags = nullptr;
        RingSpan flagsSpan{};
    } run_;
    Culler *culler_ = nullptr;
    CullPass *cullPass_ = nullptr;
    std::uint32_t cullView_ = 0u;
    std::array<float, 24> bounds_{};  // clip matrix, center, half extent
    std::uint32_t boundsFlags_ = 0u;
    // This frame's ring memory the runs take records and commands from.
    struct BatchArena {
        RingSpan span{};
        VkDeviceSize size = 0u, used = 0u;
    } recordArena_, commandArena_, largeArena_, boundsArena_, flagsArena_;
    // The large record last written: whose values, their version, where.
    const ProgramValues *largeValues_ = nullptr;
    std::uint64_t largeVersion_ = 0u;
    std::uint32_t largeIndex_ = 0u;
    std::uint64_t arenaFrame_ = ~std::uint64_t(0);
    bool batching_ = false;
    ResidentRecording *resident_ = nullptr;
    // The memory the batch arenas were taken from (Recorder::MemorySource).
    const Arena *batchSource_ = nullptr;
    // The constant span Prepare bound last while recording resident draws.
    std::uint32_t residentSpan_ = 0u;
    // The resident variant's words before the large arrays that its
    // records hold (a run's other words must equal its first draw's).
    bool ResidentSharedUnchanged(const ProgramValues &values, const Program &records) const;
    // The last pipeline Prepare resolved and what it was resolved from.
    struct ResolveKey {
        const Program *program = nullptr;
        PipelineDesc desc{};
        std::array<std::uint16_t, MaxVertexBindings> strides{};
        std::array<VertexAttribute, MaxVertexAttributes> attributes{};
        std::array<std::array<float, 4>, MaxVertexAttributes> constants{};
        std::uint32_t constantMask = 0u;
        std::uint32_t nullBuffers = 0u;
        std::uint16_t instanceBindings = 0u;
        std::uint8_t bindingCount = 0u;
        std::uint8_t attributeCount = 0u;
        bool topOrigin = false;
        std::uint8_t pad[3]{};
    };
    struct Resolved {
        bool valid = false;
        ResolveKey key{};
        PipelineDesc desc{};
        VkPipeline pipeline = VK_NULL_HANDLE;
        std::uint64_t pipelinesGeneration = 0u;  // Pipelines::Generation when looked up
        std::array<float, 4 * MaxVertexAttributes> constants{};
        std::uint32_t constantCount = 0u;
        RingSpan span{};
        const Recorder *recorder = nullptr;
        std::uint64_t frame = 0u;
    };
    // The pipelines Prepare resolved last, most recent at resolvedLast_.
    static constexpr std::uint32_t ResolvedEntries = 8u;
    std::array<Resolved, ResolvedEntries> resolved_{};
    std::uint32_t resolvedLast_ = 0u;
    std::uint32_t resolvedNext_ = 0u;
    ResolveKey key_{};
    std::uint32_t TextureIndex(TextureId texture, const SamplerDesc *sampling);

    static Pass *CurrentPassOf(Gpu &gpu);
    Gpu &gpu_;
    const Program *program_ = nullptr;
    // By Program::Id: a program made after another was destroyed may take
    // its address, never its Id.
    std::unordered_map<std::uint32_t, ProgramValues> values_;
    // values_'s entry for the program last looked up.
    ProgramValues *currentValues_ = nullptr;
    std::uint32_t currentValuesProgram_ = 0u;
    // Program::Destroyed when values_ last dropped dead programs' entries.
    std::uint64_t programsDestroyedSeen_ = 0u;
    // The last few entries looked up (by Program::Id).
    struct RecentValues {
        std::uint32_t program = 0u;
        ProgramValues *values = nullptr;
    };
    std::array<RecentValues, 4> recentValues_{};
    std::uint32_t recentNext_ = 0u;
    // Where values of programs not in values_ come from (CopyStateFrom).
    const DrawState *source_ = nullptr;
    // The frame thread's state lists the programs whose values changed since
    // the last SnapshotOf it (all of them after changesLost_).
    bool trackChanges_ = false;
    bool changesLost_ = true;
    std::vector<std::uint32_t> changedPrograms_;
    // Counts CopyStateFrom calls: values_ entries of an older epoch are
    // stale, their bytes taken from source_ again on first use.
    std::uint64_t copyEpoch_ = 0u;
    // The programs whose values were written in copyEpoch_ (writtenEpoch_),
    // for AdoptStateFrom.
    std::vector<std::uint32_t> written_;
    std::uint64_t writtenEpoch_ = ~std::uint64_t(0);
    void NoteWritten(ProgramValues &values, std::uint32_t id);
    // An epoch no state reaches: the entry is stale whatever copyEpoch_ is.
    static constexpr std::uint64_t StaleEpoch = ~std::uint64_t(0);
    // Counts values_ entries made current (new, or stale ones taken again);
    // in a KeepValuesOf copy, the count of the state kept then: RestoreFrom
    // knows when entries the copy has none for may exist.
    std::uint64_t valuesTaken_ = 0u;
    std::uint64_t keptValuesTaken_ = 0u;
    std::vector<CapturedDraw> *capture_ = nullptr;
    // The state BeginReplay last set.
    const Saved *replayState_ = nullptr;
    // An end record (ReplayEnd) whose words are not written yet: the next
    // replay writes them over when it writes them all anyway, else they
    // are written before anything uses the values (Values()).
    const CapturedDraw *pendingEnd_ = nullptr;
    void WritePendingEnd();
    static bool EndCovered(const CapturedDraw &end, const CapturedDraw &draw);
    // While capturing: a bit per constant word written since the last draw.
    std::vector<std::uint64_t> captureWritten_;
    PipelineDesc desc_{};
    const DepthOnlyRule *depthOnly_ = nullptr;
    // FOREVERVIEWER_STATE_AUDIT: the fields and, per program, the constant
    // words written in the stage auditGeneration_ names (StateAudit).
    std::uint64_t auditGeneration_ = 0u;
    std::uint32_t auditFields_ = 0u;
    std::unordered_map<const Program *, std::vector<std::uint8_t>> auditWords_;
    // The stage (generation) that last wrote each field and, per program,
    // each constant word, in any stage (0: none since the state began).
    std::array<std::uint64_t, AuditFieldCount> auditFieldWriters_{};
    std::unordered_map<const Program *, std::vector<std::uint64_t>> auditWordWriters_;
    // The carried reads this state reported in the stage (reported once).
    std::uint32_t auditReportedFields_ = 0u;
    std::unordered_set<const Constant *> auditReported_;
    void AuditSync() {
        const std::uint64_t generation = StateAudit::Generation();
        if (generation == auditGeneration_) return;
        auditGeneration_ = generation;
        auditFields_ = 0u;
        auditWords_.clear();
        auditReportedFields_ = 0u;
        auditReported_.clear();
    }
    void AuditWrite(std::uint32_t fields) {
        if (!StateAudit::On()) return;
        AuditSync();
        auditFields_ |= fields;
        for (std::uint32_t bit = 0u; bit < AuditFieldCount; ++bit) {
            if ((fields >> bit & 1u) != 0u) auditFieldWriters_[bit] = auditGeneration_;
        }
    }
    // The current program's words [offset, offset + size) are written.
    void AuditWords(std::size_t offset, std::size_t size);
    // Takes `other`'s marks (copy: replace; merge: add) when of this stage.
    void AuditTake(const DrawState &other, bool merge);
    // A draw: records the carried fields and uniforms it depends on.
    void AuditDraw();
    const DerivedFlag *derived_ = nullptr;
    bool TermsHold(const std::vector<DepthOnlyRule::Term> &terms);
    void SetDerived();
    bool DepthOnlyAllows();
    void DepthOnlyDesc(PipelineDesc *desc) const;
    std::uint32_t RecordCullFlags() const;
    // FOREVERVIEWER_BATCH_STATS: the pass target, and the constant that
    // last broke a run.
    std::string StatsTarget() const;
    mutable std::string lastSharedBreak_;
    VertexInputState vertices_;
    std::array<float, 4> viewport_{0.0f, 0.0f, 1.0f, 1.0f};
    std::array<float, 2> depthRange_{0.0f, 1.0f};
    bool scissorEnabled_ = false;
    std::array<std::int32_t, 4> scissor_{};
    std::array<float, 3> depthBias_{};
    std::array<std::uint32_t, 3> stencil_{0u, 0xffu, 0xffu};  // reference, compare, write
    std::array<float, 4> blendConstants_{};
    float lineWidth_ = 1.0f;
    bool topOrigin_ = false;
    bool cullEnabled_ = false;
    VkCullModeFlags cullFace_ = VK_CULL_MODE_BACK_BIT;
    void UpdateCull() {
        desc_.cullMode = static_cast<std::uint8_t>(cullEnabled_ ? cullFace_ : VK_CULL_MODE_NONE);
    }
    struct StorageBinding { VkBuffer buffer = VK_NULL_HANDLE; VkDeviceSize offset = 0u, range = 0u; };
    std::array<StorageBinding, StorageBufferBindings> storage_{};
    std::uint32_t storageDirty_ = 0u;
    Recorder *recorder_ = nullptr;
    Pass *recorderPass_ = nullptr;
    std::uint64_t draws_ = 0u;
    std::uint64_t lastInstanceKey_ = 0u;
    std::vector<std::byte> statsPrevious_;
    void NoteInstanceStats(bool indexed, std::uint32_t count, std::uint32_t first, std::int32_t vertexOffset,
                           std::uint32_t instances);
    Stats stats_{};
    std::unordered_map<const Program *, UploadRows> uploadRows_;
};

class Gpu {
public:
    explicit Gpu(Context &context);
    ~Gpu();
    Gpu(const Gpu &) = delete;
    Gpu &operator=(const Gpu &) = delete;

    Context &Vulkan() { return context_; }
    Device &GetDevice() { return context_.GetDevice(); }

    // --- textures
    TextureId CreateTexture(const ImageDesc &desc, const char *name = nullptr);
    void DestroyTexture(TextureId texture);  // after the frames using it retire
    bool IsTexture(TextureId texture) const;
    Texture &Tex(TextureId texture);
    const Texture &Tex(TextureId texture) const;
    Image &ImageOf(TextureId texture) { return *Tex(texture).image; }
    SamplerDesc &Sampling(TextureId texture) { return Tex(texture).sampling; }
    // Writes texels (tightly packed rows of the image's format, or blocks).
    void Upload(TextureId texture, std::uint32_t level, std::uint32_t layer, std::uint32_t x, std::uint32_t y,
                std::uint32_t width, std::uint32_t height, const void *bytes, std::size_t size);
    void GenerateMipmaps(TextureId texture);
    // The same for several textures at once: each level's blits for all of
    // them, then one barrier, so the chains advance side by side.
    void GenerateMipmaps(const TextureId *textures, std::size_t count);
    // Bytes on the GPU for kernels: `Stage` copies host bytes into upload
    // memory, `Scratch` gives device memory; both live until the work
    // recorded with them (Record) has run. Offsets are 16-byte aligned.
    struct Bytes {
        std::shared_ptr<Buffer> buffer;
        VkDeviceSize offset = 0u;
        VkBuffer Handle() const { return buffer->Handle(); }
    };
    Bytes StageBytes(const void *bytes, VkDeviceSize size);
    Bytes Scratch(VkDeviceSize size);
    // Reads `size` bytes back now (waits for the GPU).
    std::vector<std::byte> ReadBytes(const Bytes &bytes, VkDeviceSize size);
    // Records GPU work outside passes: into the frame when one is
    // recording, else into the load batch. `keep` lives until it ran.
    void Record(const std::function<void(VkCommandBuffer)> &record,
                std::initializer_list<std::shared_ptr<void>> keep = {});
    Kernels &GetKernels() { return kernels_; }
    // Copies tightly packed texels (or blocks) from a buffer into a level.
    void CopyToTexture(VkCommandBuffer commands, TextureId texture, std::uint32_t level, std::uint32_t layer,
                       VkBuffer buffer, VkDeviceSize offset, std::uint32_t width, std::uint32_t height);
    // Several levels in one copy (one layout change for all of them).
    struct LevelCopy { std::uint32_t level; VkDeviceSize offset; std::uint32_t width, height; };
    void CopyLevelsToTexture(VkCommandBuffer commands, TextureId texture, std::uint32_t layer, VkBuffer buffer,
                             const std::vector<LevelCopy> &levels);
    // Texture uploads so far (calls, bytes) and textures made.
    struct UploadStats { std::uint64_t uploads = 0u, bytes = 0u, textures = 0u; };
    UploadStats Uploads() const { return uploadStats_; }
    // Device memory held by live textures, by name, largest first.
    std::vector<std::pair<std::string, VkDeviceSize>> TextureMemoryByName() const;
    // Copies a region between images (glCopyImageSubData / glCopyTexSubImage2D).
    void CopyImage(Image &source, std::uint32_t sourceLevel, std::uint32_t sourceLayer, std::int32_t sourceX,
                   std::int32_t sourceY, Image &destination, std::uint32_t destinationLevel,
                   std::uint32_t destinationLayer, std::int32_t destinationX, std::int32_t destinationY,
                   std::uint32_t width, std::uint32_t height, VkImageAspectFlags aspect = 0u);
    // Scaled copy (glBlitFramebuffer); coordinates as GL's, bottom-left origin.
    void Blit(Image &source, std::int32_t x0, std::int32_t y0, std::int32_t x1, std::int32_t y1,
              Image &destination, std::int32_t dx0, std::int32_t dy0, std::int32_t dx1, std::int32_t dy1,
              VkFilter filter, VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT);
    void Resolve(Image &source, Image &destination);
    // Copies every level and layer of an uncompressed image into one of the
    // same shape with the rows of each level reversed.
    void CopyReversedRows(Image &source, Image &destination);
    // Reads texels back now (waits for the GPU): rows bottom-up, as GL.
    std::vector<std::byte> Read(Image &image, std::uint32_t level, std::uint32_t layer, std::int32_t x,
                                std::int32_t y, std::uint32_t width, std::uint32_t height,
                                VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT);

    // Lets go of the staging and scratch buffers kept for later uploads (a
    // load is done; the next upload makes new ones).
    void ReleaseStaging() {
        staging_ = {};
        scratch_ = {};
    }
    // --- buffers
    // A buffer's device address (0 without buffer device addresses).
    VkDeviceAddress BufferAddress(VkBuffer buffer);
    // The table of the buffers programs read by address (a storage buffer
    // of uvec4: address low, high, size low, high; entry 0 is none): its
    // entries live while their buffers may be read, so that reads checked
    // against them stay inside live memory. A buffer's index (0: none; not
    // one of CreateBuffer's, or no buffer device addresses).
    std::uint32_t BufferTableIndex(VkBuffer buffer);
    VkBuffer BufferTable() const { return bufferTable_.Handle(); }
    VkDeviceSize BufferTableBytes() const { return bufferTable_.Size(); }
    BufferId CreateBuffer(VkDeviceSize size, VkBufferUsageFlags usage, MemoryUse use = MemoryUse::Device,
                          const void *initial = nullptr);
    void DestroyBuffer(BufferId buffer);
    // Counts destroyed textures and buffers: handles and table indices
    // kept since a value read here may name something else now.
    std::uint64_t ResourceGeneration() const { return resourceGeneration_.load(std::memory_order_relaxed); }
    GpuBuffer &Buf(BufferId buffer);
    VkBuffer Handle(BufferId buffer) { return buffer == 0u ? VK_NULL_HANDLE : Buf(buffer).buffer.Handle(); }
    // Writes bytes: directly when mapped, else through the frame (or now).
    void UpdateBuffer(BufferId buffer, VkDeviceSize offset, const void *bytes, VkDeviceSize size);
    // Makes the buffer `size` bytes, keeping nothing (glBufferData).
    void ResizeBuffer(BufferId buffer, VkDeviceSize size, const void *initial = nullptr);

    // --- frames and targets
    // Begins a frame; one left open by a failure (an exception out of the
    // last frame's drawing) is abandoned first.
    Frame &BeginFrame();
    void EndFrame(VkSemaphore wait = VK_NULL_HANDLE, VkPipelineStageFlags waitStage = 0u,
                  VkSemaphore signal = VK_NULL_HANDLE);
    // After a failure while recording: drops the draws batched so far and
    // ends the open pass (or drops it when it cannot end), so that commands
    // can be recorded outside a pass again.
    void AbandonPass() noexcept;
    // AbandonPass, then ends the frame without presenting
    // (Context::AbandonFrame).
    void AbandonFrame() noexcept;
    Frame *CurrentFrame() { return context_.Current(); }
    // Selects where draws land; the pass begins on the first draw or clear.
    void SetTarget(const PassTarget &target);
    const PassTarget &CurrentTarget() { return L().target; }
    // Begins the target's pass now if not begun (clearing as asked).
    Pass &EnsurePass(const PassClear *clear = nullptr);
    Pass *CurrentPass() { return L().pass; }
    // Ends the pass in progress (before copies, compute, readback).
    void EndPass();
    // GPU culling (cull.h). CullNextPass: the next pass to begin gets a
    // cull recorded before it (against `hiz` when given) that its draws'
    // runs join while it records; CurrentCullPass names it, or null.
    Culler &Culling();
    void CullNextPass(const HiZ *hiz = nullptr) { L().cullNext = true; L().cullHiz = hiz; }
    CullPass *CurrentCullPass() { return L().cullPass; }
    // The primary command buffer, with no pass in progress.
    VkCommandBuffer Outside();

    // The state the calling thread draws with in its lane (see Lane): the
    // frame thread's own (main_) outside slots.
    DrawState &Main();

    // Recording lanes: where the calling thread's draws land (target, pass,
    // cull) and the state that draws there as Main() does in the frame's
    // own lane (beginning passes as it draws). EnterLane(lane, slot) makes
    // the calling thread record into `lane` and the frame's `slot` (see
    // Frame::OpenSlot); EnterLane(nullptr, nullptr) back into the frame's.
    struct Lane {
        PassTarget target{};
        Pass *pass = nullptr;
        bool cullNext = false;
        const HiZ *cullHiz = nullptr;
        CullPass *cullPass = nullptr;
        DrawState *state = nullptr;
    };
    void EnterLane(Lane *lane, Frame::Slot *slot);
    // A small zeroed storage buffer, bound where a program's block has none.
    VkBuffer Dummy() const { return dummy_.Handle(); }
    VkDeviceSize DummyBytes() const { return dummyBytes_; }
    // A worker's state for `segment`, starting from the frame thread's.
    DrawState &Worker(std::uint32_t worker);
    // A state workers start from while the frame thread keeps drawing
    // through Main(): SnapshotOf(Main()) before the workers run.
    DrawState &Snapshot() { return snapshot_; }
    // DrawState::Derive for the main state, the snapshot and the workers
    // (those made later take it too).
    void Derive(const DrawState::DerivedFlag *flag) {
        derived_ = flag;
        main_.Derive(flag);
        snapshot_.Derive(flag);
        for (auto &worker : workers_) worker->Derive(flag);
    }
    // DrawState::DepthOnly for the main state, the snapshot and the workers.
    void DepthOnly(const DrawState::DepthOnlyRule *rule) {
        depthOnly_ = rule;
        main_.DepthOnly(rule);
        snapshot_.DepthOnly(rule);
        for (auto &worker : workers_) worker->DepthOnly(rule);
    }

    // Runs a compute program outside passes with `values`' constants for it
    // and its storage buffers; storage images (a level of each) are written
    // in GENERAL layout and returned to shader-read afterwards.
    struct StorageImageBinding {
        int slot = -1;
        Image *image = nullptr;
        std::uint32_t level = 0u;
    };
    void Dispatch(const Program &program, const DrawState &values,
                  std::initializer_list<StorageImageBinding> storageImages,
                  std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ = 1u);
    // The same with the group counts read from `buffer` at `offset`
    // (VkDispatchIndirectCommand) when the GPU runs it.
    void DispatchIndirect(const Program &program, const DrawState &values, VkBuffer buffer, VkDeviceSize offset);

    // Runs `record` on a one-time command buffer and waits (loading).
    void Immediate(const std::function<void(VkCommandBuffer)> &record) { context_.GetDevice().Immediate(record); }

private:
    friend class DrawState;
    void ReportDrawStats();
    VkCommandBuffer BindCompute(const Program &program, const DrawState &values,
                                std::initializer_list<StorageImageBinding> storageImages);
    Context &context_;
    // Textures by id. Entries never move (blocks of fixed size), so other
    // recording threads (lanes, workers) read entries while the frame
    // thread adds one; only the frame thread adds and drops.
    class TextureSlots {
    public:
        std::size_t size() const { return size_.load(std::memory_order_acquire); }
        std::unique_ptr<Texture> &operator[](std::size_t id) { return (*blocks_[id >> BlockBits])[id & BlockMask]; }
        const std::unique_ptr<Texture> &operator[](std::size_t id) const {
            return (*blocks_[id >> BlockBits])[id & BlockMask];
        }
        void push_back(std::unique_ptr<Texture> texture) {
            const std::size_t id = size_.load(std::memory_order_relaxed);
            if ((id >> BlockBits) >= Blocks) throw std::runtime_error("Too many textures");
            auto &block = blocks_[id >> BlockBits];
            if (!block) block = std::make_unique<std::array<std::unique_ptr<Texture>, BlockMask + 1u>>();
            (*block)[id & BlockMask] = std::move(texture);
            size_.store(id + 1u, std::memory_order_release);
        }

    private:
        static constexpr std::size_t BlockBits = 10u, BlockMask = (1u << BlockBits) - 1u, Blocks = 1024u;
        std::array<std::unique_ptr<std::array<std::unique_ptr<Texture>, BlockMask + 1u>>, Blocks> blocks_;
        std::atomic<std::size_t> size_{0u};
    };
    TextureSlots textures_;
    std::vector<TextureId> freeTextures_;
    std::vector<std::unique_ptr<GpuBuffer>> buffers_;
    std::vector<BufferId> freeBuffers_;
    // The frame's own lane (state: main_) and the calling thread's.
    Lane lane_;
    Lane &L();
    DrawState main_;
    DrawState snapshot_;
    std::vector<std::unique_ptr<DrawState>> workers_;
    const DrawState::DerivedFlag *derived_ = nullptr;
    const DrawState::DepthOnlyRule *depthOnly_ = nullptr;
    std::mutex workersMutex_;
    std::mutex textureIndexMutex_;
    std::atomic<std::uint64_t> resourceGeneration_{0u};
    Buffer dummy_;
    VkDeviceSize dummyBytes_ = 4096u;
    // The buffer table (see BufferTableIndex).
    Buffer bufferTable_;
    std::unordered_map<VkBuffer, std::uint32_t> bufferTableIndices_;
    std::vector<std::uint32_t> freeTableIndices_;
    std::uint32_t nextTableIndex_ = 1u;
    std::shared_mutex bufferTableMutex_;
    void AddToBufferTable(VkBuffer buffer, VkDeviceSize size);
    void RemoveFromBufferTable(VkBuffer buffer);
    UploadStats uploadStats_;
    // Staging for work recorded outside frames (Device::Batch): bytes
    // copied into a shared upload buffer, kept by the batch until it ran.
    struct Staged { std::shared_ptr<Buffer> buffer; VkDeviceSize offset = 0u; };
    Staged Stage(const void *bytes, VkDeviceSize size, VkDeviceSize alignment);
    void CountBatchBytes(VkDeviceSize size);
    // A bump allocator over shared buffers, reused once nothing else holds them.
    struct Arena {
        std::shared_ptr<Buffer> buffer;
        VkDeviceSize used = 0u;
    };
    Staged Allocate(Arena &arena, VkDeviceSize size, VkDeviceSize alignment, MemoryUse use);
    Arena scratch_;
    Kernels kernels_;
    void Batch(const std::function<void(VkCommandBuffer)> &record, std::shared_ptr<void> keep = nullptr);
    Arena staging_;
    VkDeviceSize batchBytes_ = 0u;
    std::unique_ptr<Culler> culler_;
    std::uint64_t statsFrames_ = 0u;
};

// A draw as DrawState drew it: its whole state, the constant words its own
// code wrote (runs of words from the block's start) with their values, and
// its arguments.
struct DrawState::CapturedDraw {
    // Written words: runs (first word, count) and their values.
    struct Words {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> runs;
        std::vector<std::uint32_t> words;
        // Unique to these contents while they live.
        std::uint64_t serial = 0u;
        // Shared words only: a bit per word written, and the values by word.
        std::vector<std::uint64_t> mask;
        std::vector<std::uint32_t> dense;
    };
    // Draws of one material mostly have equal states and equal words but
    // for the instanced uniforms: those are kept once (equal contents, one
    // object), so replays read memory that stays in cache.
    std::shared_ptr<const DrawState::Saved> state;
    std::shared_ptr<const Words> shared;
    std::uint64_t sharedSerial = 0u;
    // The words of the program's instanced uniforms (Program::InstanceWord),
    // kept in the draw when they fit (a draw's few: no other memory to
    // read), else in `more`.
    struct InstanceWords {
        static constexpr std::uint32_t MaxRuns = 6u, MaxWords = 32u;
        std::uint8_t runCount = 0u, wordCount = 0u;
        std::array<std::pair<std::uint16_t, std::uint16_t>, MaxRuns> runs{};
        std::array<std::uint32_t, MaxWords> words{};
        std::shared_ptr<const Words> more;
        bool Empty() const { return runCount == 0u && more == nullptr; }
    } instance;
    bool indexed = false;
    std::uint32_t count = 0u, first = 0u, instances = 1u, firstInstance = 0u;
    std::int32_t vertexOffset = 0;
    std::uint64_t generation = 0u;  // Gpu::ResourceGeneration when captured
    // The state and words after the last draw (DrawState::CaptureEnd).
    bool end = false;
    // End records: how the state differs from `endBase` (the last draw's):
    // EndField bits, and the pipeline description's bytes that differ
    // (offset, value) when few (else EndDesc).
    enum EndField : std::uint16_t {
        EndProgram = 1u << 0, EndDesc = 1u << 1, EndVertices = 1u << 2, EndViewport = 1u << 3,
        EndScissor = 1u << 4, EndDepthBias = 1u << 5, EndStencil = 1u << 6, EndBlendConstants = 1u << 7,
        EndLineWidth = 1u << 8, EndTopOrigin = 1u << 9, EndCull = 1u << 10,
    };
    const DrawState::Saved *endBase = nullptr;
    std::uint16_t endFields = 0u;
    std::uint8_t descPatchCount = 0u;
    std::array<std::pair<std::uint16_t, std::uint8_t>, 12> descPatches{};
};

template <typename Patch>
void DrawState::Replay(const CapturedDraw &draw, const Patch &patch, std::int32_t vertexOffset) {
    BeginReplay(draw);
    patch(*this);
    EndReplay(draw, vertexOffset);
}

}  // namespace foreverviewer::vk
