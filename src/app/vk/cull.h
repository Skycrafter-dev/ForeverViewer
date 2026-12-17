#pragma once

// GPU visibility of indirect draws: frustum and Hi-Z occlusion in compute.
//
// Input per window: VkDrawIndexedIndirectCommand[] in draw order, whose
// firstInstance indexes per-record bounds (a world AABB as two vec4:
// center, half extent) and a flags word. Output: the same commands with
// instanceCount 0 for the draws that cannot produce a fragment, in the same
// order (never an atomic append: draw order, and so every image, is kept).
//
// A draw is removed only when that is exact:
// - frustum (CullFrustum): its box lies wholly outside one clip plane of
//   the window's clip volume (homogeneous test of the 8 corners, so boxes
//   behind the eye are handled; a relative margin absorbs rounding);
// - occlusion (CullOcclusion): every corner is in front of the eye and the
//   box's nearest window depth, less a margin of several depth quanta, lies
//   strictly behind the maximum Hi-Z depth of every texel its screen
//   rectangle touches. The Hi-Z must hold only depths that opaque,
//   depth-writing, fully overwriting draws of the same target leave there
//   (same frame), never last frame's.
// The CPU's instanceCount 0 stays 0; a command of N instances (records
// firstInstance .. firstInstance + N - 1, consecutive) is removed only when
// all N are.

#include "app/vk/gpu.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace foreverviewer::vk {

enum CullFlags : std::uint32_t {
    CullFrustum = 1u << 0,    // triangles, position inside the box, no depth clamp
    CullOcclusion = 1u << 1,  // LESS/LEQUAL test, no depth export, depth-fail stencil KEEP, no query, no bias
    CullHasBias = 1u << 2,    // drawn with a depth bias (disables occlusion)
    CullOccluder = 1u << 3,   // opaque, depth write, no blend, full colour mask, no discard
    CullClipPlanes = 1u << 4, // clipped by every one of the window's CullView::planes
    // The box is in the draw's own coordinates and the record holds the
    // draw's clip matrix (column-major, 4 vec4) just before its bounds; the
    // view's matrix is not used for it (its viewport, depth and margin are).
    CullRecordClip = 1u << 5,
    // The window depth is the clip z / w itself, not the view's mapping of
    // it: the pipeline's clip depth is 0..w, or the draw's shader maps a
    // 0..w clip depth to -w..w on its own. The near plane is then z = 0.
    CullDepthDirect = 1u << 6,
    // Drawn through a viewport with its rows flipped against the view's
    // (VkViewport height negated): the window y follows -y / w.
    CullFlipY = 1u << 7,
};

// How a window's clip space maps to its target, as the pipeline does it.
struct CullView {
    std::array<float, 16> clip{};          // world -> clip, column-major
    std::array<float, 4> viewport{};       // VkViewport x, y, width, height (height may be negative)
    std::array<float, 2> depthRange{0.0f, 1.0f};
    bool negativeOneToOne = true;          // clip z in -w..w (depth clip control) or 0..w
    // User clip planes (world space, kept where dot(plane.xyz, p) + plane.w
    // >= 0), for records flagged CullClipPlanes.
    std::uint32_t planeCount = 0u;
    std::array<std::array<float, 4>, 4> planes{};
    // How far (pixels) the draws' positions may lie from `clip` * world,
    // when the view's matrix is not exactly the draws' own (subpixel
    // origin shifts, raster conversions, rounding of composed matrices).
    float marginPixels = 0.0f;
    // Test the near and far planes; off where draws may change depth
    // (shader projection bias, depth remapping).
    bool depthPlanes = true;
};

// A max-depth pyramid of a depth image: level 0 is ceil(size / 2) rounded
// up to a power of two; each texel is the largest depth of the pixels it
// covers (0 where it covers none).
class HiZ {
public:
    explicit HiZ(Gpu &gpu);
    ~HiZ();
    HiZ(const HiZ &) = delete;
    HiZ &operator=(const HiZ &) = delete;
    // Outside passes. `depth` is any depth format; it is left shader-read.
    void Build(TextureId depth);
    // Makes the pyramid's image for `depth`'s size now (where making GPU
    // objects is safe), records nothing; whether one fits it already.
    void Reserve(TextureId depth);
    bool Fits(TextureId depth) const;
    TextureId Texture() const { return texture_; }
    std::uint32_t Width() const { return width_; }     // level 0
    std::uint32_t Height() const { return height_; }
    std::uint32_t Levels() const { return levels_; }
    std::uint32_t SourceWidth() const { return sourceWidth_; }
    std::uint32_t SourceHeight() const { return sourceHeight_; }
    // Window depths within this of a stored one may pass its test.
    float DepthMargin() const { return margin_; }

private:
    Gpu &gpu_;
    DrawState values_;
    std::unique_ptr<Program> first_, next_;
    Constant firstSource_, firstSize_, nextSize_;
    TextureId texture_ = 0u;
    std::uint32_t width_ = 0u, height_ = 0u, levels_ = 0u, sourceWidth_ = 0u, sourceHeight_ = 0u;
    float margin_ = 0.0f;
};

struct CullGroup {
    std::uint32_t firstCommand = 0u, commandCount = 0u;
};

// One window to cull. Records are `recordStride` vec4 apart in `records`;
// a record's bounds (center, half extent: a world AABB containing every
// position its draw makes) start `boundsOffset` vec4 into it.
struct CullWindow {
    VkBuffer commands = VK_NULL_HANDLE;       // VkDrawIndexedIndirectCommand[count], read
    VkDeviceSize commandsOffset = 0u;
    std::uint32_t count = 0u;
    VkBuffer records = VK_NULL_HANDLE;
    VkDeviceSize recordsOffset = 0u;
    std::uint32_t recordStride = 2u;
    std::uint32_t boundsOffset = 0u;
    VkBuffer flags = VK_NULL_HANDLE;          // uint CullFlags per record; none: `windowFlags` for all
    std::uint32_t windowFlags = 0u;
    // Where the culled commands go; none: a span of the culler's own
    // per-frame buffer (see CullOutput).
    VkBuffer output = VK_NULL_HANDLE;
    VkDeviceSize outputOffset = 0u;
    CullView view;
    const HiZ *hiz = nullptr;                 // occlusion when set
    // Instanced: each command's instance slots [firstInstance, firstInstance
    // + instanceCount) of `slots` hold record indices (the shader reads
    // record = slots[gl_InstanceIndex]). The kept ones are packed, in order,
    // at the start of the command's slots in CullOutput::slots (same slot
    // numbers), and instanceCount becomes how many; `slots` is only read.
    VkBuffer slots = VK_NULL_HANDLE;
    VkDeviceSize slotsOffset = 0u;
    std::uint32_t slotCount = 0u;
    // With groups (runs of commands drawn by one vkCmdDrawIndexedIndirectCount
    // each), each group's kept commands are packed, in order, at its start
    // in the output, and its count written to CullOutput::counts.
    const std::vector<CullGroup> *groups = nullptr;
};

// Where a window's culled commands are, for vkCmdDrawIndexedIndirect (or
// with groups, vkCmdDrawIndexedIndirectCount: group g's commands at
// offset + firstCommand * 20, its count the uint at countsOffset + 4 * g).
struct CullOutput {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0u;
    VkBuffer counts = VK_NULL_HANDLE;
    VkDeviceSize countsOffset = 0u;
    VkBuffer slots = VK_NULL_HANDLE;          // instanced windows: the kept records' slots
    VkDeviceSize slotsOffset = 0u;
};

// A run of commands one pass draws with vkCmdDrawIndexedIndirectCount,
// for the cull recorded before the pass (Culler::Reserve). The buffers are
// read by device address: they need VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT
// (the frame's data ring has it) and must hold their contents when the
// frame is submitted.
struct CullRun {
    VkBuffer commands = VK_NULL_HANDLE;       // VkDrawIndexedIndirectCommand[count]
    VkDeviceSize commandsOffset = 0u;         // 4-byte aligned
    std::uint32_t count = 0u;
    VkBuffer records = VK_NULL_HANDLE;        // firstInstance indexes records from here
    VkDeviceSize recordsOffset = 0u;          // 16-byte aligned
    std::uint32_t recordStride = 2u;          // in vec4
    std::uint32_t boundsOffset = 0u;          // in vec4 within a record
    VkBuffer flags = VK_NULL_HANDLE;          // a uint per record; none: windowFlags for all
    VkDeviceSize flagsOffset = 0u;
    std::uint32_t windowFlags = 0u;
    std::uint32_t view = 0u;                  // Culler::View
    // Instanced: each command's instance slots [firstInstance, firstInstance
    // + instanceCount) name records, through `slots` (a uint per slot) or
    // as themselves without it; `slotCount` covers every slot the run's
    // commands use. The kept records are packed, in order, from each
    // command's firstInstance in CullOutput::slots (read as
    // record = slots[gl_InstanceIndex]), commands keeping none are dropped.
    bool instanced = false;
    VkBuffer slots = VK_NULL_HANDLE;
    VkDeviceSize slotsOffset = 0u;
    std::uint32_t slotCount = 0u;
};

class Culler;

// A pass being culled (Culler::Reserve); valid until its frame's slot
// comes round again.
struct CullPass {
    void *frame = nullptr;                    // the culler's per-frame state
    std::uint32_t index = 0u, firstRun = 0u;
    const HiZ *hiz = nullptr;
};

class Culler {
public:
    explicit Culler(Gpu &gpu);
    ~Culler();
    Culler(const Culler &) = delete;
    Culler &operator=(const Culler &) = delete;

    // Outside passes. Waits for transfers and host writes of the inputs
    // and makes the outputs visible to indirect draws and shaders.
    std::vector<CullOutput> Cull(const std::vector<CullWindow> &windows);

    // Culling of draws recorded inside a pass, decided while it records:
    // Reserve records the cull before the pass begins (outside passes);
    // View and Add (any thread) describe the pass's views and runs as they
    // are recorded; Close sets how many there were, after the pass's last
    // Add and before the command buffer holding the cull is submitted
    // (Gpu::EndPass may submit a frame part: close before it, as the
    // Gpu's own hook, Gpu::CullNextPass, does).
    // Add's output is the run's kept commands, in order, and their number:
    // vkCmdDrawIndexedIndirectCount(buffer, offset, counts, countsOffset,
    // count, 20). With no room left this frame (the next one grows), the
    // output is the run itself with no counts: draw it with
    // vkCmdDrawIndexedIndirect(buffer, offset, count, 20) (instanced: with
    // the run's own slots, or slot = record when it has none).
    using Pass = CullPass;
    // Null when this frame has no room for another pass, or the device
    // lacks bufferDeviceAddress or drawIndirectCount (its runs draw
    // unculled). Windows with groups need drawIndirectCount too.
    Pass *Reserve(const HiZ *hiz = nullptr);
    std::uint32_t View(Pass *pass, const CullView &view);
    CullOutput Add(Pass *pass, const CullRun &run);
    void Close(Pass *pass);

    // Draws tested, removed by frustum and by Hi-Z over a whole frame, of
    // the latest retired frame that counted (when counting is on).
    void Count(bool on) { counting_ = on; }
    // Whether runs draw their output with its count. Add's output is
    // followed, up to the run's count, by commands drawing nothing, so
    // vkCmdDrawIndexedIndirect(buffer, offset, count, 20) draws the same;
    // false on llvmpipe (Mesa 26.0), where plain indirect draws after a
    // count draw read that stale count (draws went missing).
    bool CountDraws() const { return countDraws_; }
    struct Counts { std::uint64_t tested = 0u, frustum = 0u, occlusion = 0u; };
    Counts LastCounts() const { return lastCounts_; }

private:
    Gpu &gpu_;
    DrawState values_;
    struct CullProgram {
        std::unique_ptr<Program> program;
        Constant clip, viewport, depth, options, record, words, planes, margin, hizTexture, hizInfo;
    };
    CullProgram program_, instanced_;
    std::unique_ptr<Program> compact_;
    Constant compactWords_;
    // Per frame in flight: the outputs of windows without their own, and
    // the groups (uploaded) and their counts.
    std::array<BufferId, FramesInFlight> outputs_{}, groups_{}, counts_{}, slots_{};
    std::array<VkDeviceSize, FramesInFlight> outputSizes_{}, groupsSizes_{}, slotsSizes_{};
    // Reading the counters and clearing them: once per frame, first use.
    VkDeviceSize StartFrame(VkCommandBuffer commands, std::uint32_t slot, std::uint64_t number);

    // Runs of passes: per frame in flight, tables in mapped memory and the
    // kept commands and counts on the device, sized from earlier frames.
    static constexpr std::uint32_t MaxPasses = 256u;
    struct RunFrame {
        std::uint64_t number = ~0ull;
        BufferId runs = 0u, views = 0u, passes = 0u, output = 0u, counts = 0u, slots = 0u;
        std::uint32_t runCapacity = 0u, viewCapacity = 0u, commandCapacity = 0u, slotCapacity = 0u;
        std::atomic<std::uint32_t> runCount{0u}, viewCount{0u}, commandCount{0u}, slotCount{0u};
        std::uint32_t passCount = 0u;
        std::array<Pass, MaxPasses> passList{};
    };
    std::array<RunFrame, FramesInFlight> runFrames_;
    std::unique_ptr<Program> runsProgram_;
    Constant runsOptions_, runsHiz_, runsHizInfo_;
    RunFrame &RunsOf(Frame &frame);
    CullOutput Unculled(const CullRun &run);
    bool counting_ = false;
    bool countDraws_ = true;
    BufferId counters_ = 0u;
    std::uint64_t countedFrame_ = ~0ull;
    std::array<bool, FramesInFlight> slotCounted_{};
    Counts lastCounts_;
};

}  // namespace foreverviewer::vk
