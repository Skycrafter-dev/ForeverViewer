#pragma once

// Draws of the game's programs gathered as multi-draws. A program pair is
// rewritten to read each draw's registers, texture indices, alpha test,
// fog, clip plane and vertex streams from a slot of a storage buffer (the
// slot of its instance index), so that consecutive draws of one program in
// one pipeline state go as one indirect multi-draw.

#include "app/viewer/authored_shader_compiler.h"
#include "app/viewer/authored_shader_geometry.h"
#include "app/viewer/authored_shader_pipeline.h"
#include "app/vk/frame.h"
#include "app/vk/gpu.h"

#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace forevervalidator::experimental {
struct PhysicsSandboxRenderInstance;
}

namespace foreverviewer {

// A crowd's variant of a batched program (crowd/crowd_shading.cpp): each
// instance is a car of a crowd. The slot's units `carUnits` are the car's
// own: values in a buffer from fvCrowdAt on, in their order (both programs
// read them: `declarations` declare the buffer fvCrowdValues; the vertex
// program's `library` defines uint fvCrowdValueBase(), the instance's
// first value or ~0 for none); the other units are the slot's at
// fvCrowdPart.x, the part's template.
struct GameBatchCrowd {
    std::vector<std::uint32_t> carUnits;  // ascending
    std::string declarations, library;
};

class GameBatchProgram {
public:
    // `vertexInputs`: the vertex program's inputs (their locations and
    // declarations), as AuthoredShaderGeometry routes them.
    static std::unique_ptr<GameBatchProgram> Create(vk::Gpu &gpu, const CompiledAuthoredShaderPair &shaders,
                                                    std::string *error, const GameBatchCrowd *crowd = nullptr);
    ~GameBatchProgram();

    const vk::Program *Program() const { return program_.get(); }
    // A slot's size, in 16-byte units.
    std::uint32_t SlotUnits() const { return slotUnits_; }

    struct Bank {
        unsigned stage = 0;
        AuthoredConstantBank bank = AuthoredConstantBank::Float;
        std::uint32_t first = 0, registers = 0;
    };
    struct Sampler {
        unsigned stage = 1;
        std::uint32_t slot = 0;   // the reflected slot (AuthoredShaderSampler::slot)
        std::uint32_t word = 0;   // its index's word in the slot
        std::uint8_t kind = 0;    // vk bindless kind (0 2D, 1 cube, 2 3D)
    };
    struct Attribute {
        std::uint32_t location = 0;
        EPlugVDcl declaration = EPlugVDcl_Position;
        std::uint32_t unit = 0;
        std::uint32_t usedMask = 0;
    };
    const std::vector<Bank> &Banks() const { return banks_; }
    const std::vector<Sampler> &Samplers() const { return samplers_; }
    const std::vector<Attribute> &Attributes() const { return attributes_; }
    // Units: alpha test and zero alpha (compare, reference, precision,
    // zero), fog (enabled, colour), clip plane.
    std::uint32_t AlphaUnit() const { return alphaUnit_; }
    std::uint32_t FogUnit() const { return fogUnit_; }
    std::uint32_t ClipUnit() const { return clipUnit_; }
    // The frame values the program still reads as uniforms.
    const vk::Constant &DsySign() const { return dsySign_; }
    int SlotBinding() const { return slotBinding_; }
    // The buffer table's block (see VertexFetchFunction; -1: none).
    int TableBinding() const { return tableBinding_; }
    VkBuffer Table() const { return table_; }
    VkDeviceSize TableBytes() const { return tableBytes_; }
    // A crowd variant's blocks (the work, which a glass variant does not
    // read: -1, and the draw lists) and values.
    int CrowdWorkBinding() const { return crowdWorkBinding_; }
    int CrowdListsBinding() const { return crowdListsBinding_; }
    int CrowdValuesBinding() const { return crowdValuesBinding_; }
    const vk::Constant &CrowdPart() const { return crowdPart_; }

private:
    GameBatchProgram() = default;
    std::unique_ptr<vk::Program> program_;
    std::uint32_t slotUnits_ = 0, alphaUnit_ = 0, fogUnit_ = 0, clipUnit_ = 0;
    std::vector<Bank> banks_;
    std::vector<Sampler> samplers_;
    std::vector<Attribute> attributes_;
    vk::Constant dsySign_{};
    int slotBinding_ = -1, tableBinding_ = -1;
    VkBuffer table_ = VK_NULL_HANDLE;
    VkDeviceSize tableBytes_ = 0u;
    int crowdWorkBinding_ = -1, crowdListsBinding_ = -1, crowdValuesBinding_ = -1;
    vk::Constant crowdPart_{};
};

// A draw state's pending run of batched draws (one per thread and state).
class GameBatch {
public:
    // The batch that draws through `ds` on this thread.
    static GameBatch &For(vk::DrawState &ds);
    // Appends a draw (its slot's words and command) in the state `state`
    // (`interned`: one of InternGameState's, else copied); a draw of
    // another run draws the pending one first.
    void Add(vk::DrawState &ds, const vk::DrawState::Saved &state, bool interned, const GameBatchProgram &program,
             VkBuffer indices,
             const std::uint32_t *slotWords, std::uint32_t indexCount, std::uint32_t firstIndex,
             std::int32_t vertexOffset);
    // Appends a draw as Add does, its slot's words left to the caller (at
    // the pointer returned, until the next append); DropLast takes the last
    // one back.
    std::uint32_t *Append(vk::DrawState &ds, const vk::DrawState::Saved &state, bool interned,
                          const GameBatchProgram &program, VkBuffer indices, std::uint32_t indexCount,
                          std::uint32_t firstIndex, std::int32_t vertexOffset);
    void DropLast();
    // The run the last append went to, and DropLast of that run's last draw.
    std::size_t LastRun() const { return last_; }
    void DropLastOf(std::size_t run);
    // Draws the pending runs, if any (in the order they began).
    void Flush(vk::DrawState &ds);
    bool Empty() const { return runs_ == 0u; }
    // Unordered: draws of any pending run's program, indices and state join
    // it (the order of draws of different runs is not kept: for passes
    // whose result does not depend on it); else only the last run is
    // pending and another draws it first.
    void Unordered(bool on) { unordered_ = on; }

private:
    struct Run {
        const GameBatchProgram *program = nullptr;
        VkBuffer indices = VK_NULL_HANDLE;
        const vk::DrawState::Saved *state = nullptr;
        vk::DrawState::Saved owned{};
        std::vector<std::uint32_t> slots;
        std::vector<VkDrawIndexedIndirectCommand> commands;
    };
    void FlushRun(vk::DrawState &ds, Run &run);
    // Pending runs: the first runs_ of runList_ (kept for their vectors;
    // a deque: a run's state may point at its own copy).
    std::deque<Run> runList_;
    std::size_t runs_ = 0u, last_ = 0u;
    bool unordered_ = false;
};

// Built-ins that follow the camera or the time (and read no light, layer
// or fixed register): what a kept draw makes again each frame.
bool GameBuiltinPerFrame(std::uint32_t definition);
// Built-ins made from a pass's layers (their transforms follow the time,
// some texture projections the camera): made again each frame too.
bool GameBuiltinReadsLayers(std::uint32_t definition);
// Built-ins kept draws cannot make again (the clouds' light occlusion):
// their draws are not kept.
bool GameBuiltinUnkept(std::uint32_t definition);

// A batched draw kept to draw again in later frames (see GameSlotRecorder):
// its slot words but for its per-frame built-ins (made again).
struct GameSlotAdd {
    const GameBatchProgram *program = nullptr;
    const vk::DrawState::Saved *state = nullptr;
    VkBuffer indices = VK_NULL_HANDLE;
    std::uint32_t count = 0u, firstIndex = 0u;
    std::int32_t vertexOffset = 0;
    // (Its texture indices hold while no resource is destroyed: see
    // GameSlotEntry::generation.)
    std::vector<std::uint32_t> words;
    struct Dynamic {
        std::uint32_t unit = 0u, usage = 0u;
        std::uint16_t count = 0u, definition = 0u;
        AuthoredConstantBank bank = AuthoredConstantBank::Float;
        // Made from the pass's layers (see GameBuiltinReadsLayers).
        bool layer = false;
        // The clouds' shadow layer (AuthoredWorldPass::ProjectsClouds when
        // kept; its resources' generation keeps it so).
        bool clouds = false;
        // Record form: the bank's uniform and the register's element in it
        // (`unit` then counts the words before this value in the draw's).
        vk::Constant uniform{};
        std::uint32_t element = 0u;
    };
    std::vector<Dynamic> dynamics;
    // The pass whose layers its layer built-ins read (null: none).
    std::shared_ptr<class AuthoredWorldPass> layers;
    // A fixed-function pass's draw (its clip matrix is the draw's own).
    std::shared_ptr<class AuthoredFixedPass> fixed;
    // What the draw's inputs add (see DrawGameWorld's completeInputs):
    // 1 the shadow mask receiver's (with the mask's size).
    std::uint8_t complete = 0u;
    std::array<std::uint32_t, 2> maskSize{};
};

// While set (on this thread), the batched draws made are also kept here;
// `uncacheable` when something drawn cannot be drawn again so.
class AuthoredWorldPass;
// A pass whose layers follow the time, and their version (see
// AuthoredWorldPass::LayersVersion) the draws were made with.
struct GameSlotTimed {
    std::shared_ptr<AuthoredWorldPass> pass;
    std::uint64_t version = 0u;
};
// An instance's kept draws of one pass: the pass (its key), the resources
// they were made with (Gpu::ResourceGeneration) and what its pose and
// inputs are made from.
struct GameSlotEntry {
    std::uint64_t passKey = 0u, generation = 0u;
    std::vector<GameSlotAdd> adds;
    std::vector<GameSlotTimed> timed;
    // Times its timed passes' values changed (made again each time); past
    // a few, the instance draws whole in this pass (`never`).
    std::uint32_t changes = 0u;
    bool never = false;
    // A tweened mesh's (see GameSlotRecorder::tween): its draws' vertex
    // offsets and weight follow the frame.
    bool tween = false;
    std::int32_t tweenVertex = 0;
    int visualCoordinates = 0;
    std::array<float, 12> cloudWorld{};
    std::uint32_t projectionRequirements = 0u;
    bool hasPreLightMapping = false, cameraBitmap = false;
    // A packed object's member (its group, -1: none): whether it drew the
    // group whole (as its list's first member) or itself.
    std::int32_t packedGroup = -1;
    bool packedWhole = false;
    std::array<float, 4> preLightMapping{};
};
struct GameSlotRecorder {
    // Record form: draws bound (BindNative) rather than batched, kept for
    // packets (their per-frame values only).
    bool records = false;
    std::vector<GameSlotAdd> adds;
    std::vector<GameSlotTimed> timed;
    // The pass drawing (whose layers its draws read), or the fixed-function
    // pass drawing.
    std::shared_ptr<AuthoredWorldPass> pass;
    std::shared_ptr<class AuthoredFixedPass> fixed;
    // Record form: what the instance's poses and inputs are made from (its
    // adds and timed passes are the recorder's), once DrawGameInstanceFast
    // set it (`posed`).
    GameSlotEntry pose;
    bool posed = false;
    bool uncacheable = false;
    // A tweened mesh's draws (the frame's vertices, its weight): the frame's
    // first vertex when recorded.
    bool tween = false;
    std::int32_t tweenVertex = 0;
    // (Why, for the trace: a bit per cause.)
    std::uint32_t reasons = 0u;
    std::uint8_t complete = 0u;
    std::array<std::uint32_t, 2> maskSize{};
};
GameSlotRecorder *&GameSlotRecording();

struct GameSlotEntries {
    std::vector<GameSlotEntry> entries;
};
// One copy of each draw state kept draws use.
const vk::DrawState::Saved *InternGameState(const vk::DrawState::Saved &state);

// A window's game program draws recorded once (Renderer::DrawGameWindow):
// its instances' kept draws (GameSlotEntry, the window's pass key) in runs
// of one program, indices and state, each run's slots (static words,
// written once; per-frame words written each frame) and commands in an
// arena per frame in flight, with a command log of one indirect draw per
// run replayed each frame with the runs' visible draws' counts.
struct GameWindow {
    enum State : std::uint8_t { Missing, Kept, Never };
    struct Variant {
        std::uint32_t firstDraw = 0u, draws = 0u;
        State state = Missing;
        bool wanted = false;  // (in GameWindow::wanted)
        // Its poses for the GPU's values (GameWindow::poses, in floats; ~0u:
        // none), and its chain's length.
        std::uint32_t posesOffset = ~0u, chain = 0u;
        // Whether its chain is its model's world pose (checked each frame
        // against GameWindow::posesHost).
        bool fromModel = false;
        // Its material's place in GameWindow::cloudMaterials (~0u: none;
        // its poses then end with its cloud generated rows).
        std::uint32_t cloudSlot = ~0u;
        // Its values all made by the GPU from the slots' kept tasks (when its
        // requirement's and cloud's entries are this frame's), and its
        // requirement's place in GameWindow::requirements.
        bool gpuValues = false, timed = false;
        std::uint32_t requirement = ~0u;
        std::shared_ptr<const GameSlotEntry> entry;
    };
    // Its draws alone, and (a packed object's member) as the one that
    // draws the object whole.
    struct Instance {
        std::array<Variant, 2> variants;
    };
    struct Draw {
        std::uint32_t run = 0u, index = 0u;
    };
    struct Run {
        const GameBatchProgram *program = nullptr;
        const vk::DrawState::Saved *state = nullptr;
        VkBuffer indices = VK_NULL_HANDLE;
        std::uint32_t draws = 0u;
        // Its slots' place in the window's region, and its first draw's
        // first instance (its first slot there).
        VkDeviceSize slotOffset = 0u, slotBytes = 0u, commandOffset = 0u;
        std::uint32_t firstBase = 0u;
        std::vector<VkDrawIndexedIndirectCommand> commands;
    };
    struct FrameSlot {
        std::unique_ptr<vk::Arena> arena;
        std::vector<VkDeviceSize> slotOffsets, commandOffsets;
        VkDeviceSize regionOffset = 0u;
        VkDeviceAddress address = 0u;  // (the arena's)
        // The kept tasks of its draws whose values the GPU makes
        // (GameValuesGpu::StaticTask each).
        std::unique_ptr<vk::Arena> tasks;
        VkDeviceAddress tasksAddress = 0u;
        std::uint32_t taskCount = 0u;
        vk::CommandLog log;
        bool recorded = false;
        // Its runs' draw counts (written each frame) and the commands of its
        // log kept for the pass it draws in (recorded once: their draws read
        // the counts), for `keptKey` (0: none).
        VkDeviceSize countsOffset = 0u;
        VkCommandBuffer kept = VK_NULL_HANDLE;
        std::uint64_t keptKey = 0u, keptEpoch = 0u;
        std::uint64_t linked = ~std::uint64_t(0), drawnFrame = ~std::uint64_t(0);
    };
    std::vector<Instance> instances;  // by master index (draws 0: not in the window)
    std::vector<Draw> draws;
    std::vector<Run> runs;
    VkDeviceSize regionBytes = 0u;  // (its runs' slots)
    // Its kept draws' poses for the GPU's values (each: the inverse world
    // pose, then the chain), and the requirements of their projections (one
    // instance of each).
    std::unique_ptr<vk::Arena> poses;
    std::vector<float> posesHost;
    VkDeviceAddress posesAddress = 0u;
    std::vector<std::uint32_t> requirements;
    std::vector<std::uint32_t> requirementInstance;
    // The materials of its draws' cloud rows; the mask sizes of its mask
    // receivers.
    std::vector<std::uint32_t> cloudMaterials;
    std::vector<std::array<std::uint32_t, 2>> maskSizes;
    // The packed objects with members in its master list: each group, its
    // members' master indices (in order) from packedFirst[at] to
    // packedFirst[at + 1]; made for packedVersion.
    std::vector<std::uint32_t> packedGroups, packedFirst, packedMembers;
    std::uint64_t packedVersion = ~std::uint64_t(0);
    // This frame's entries: views, projections and constants (by
    // requirement), masks (by requirement, then mask size), clouds (by
    // material).
    std::vector<std::uint32_t> frameViews, frameProjections, frameConstants, frameMasks, frameClouds;
    // This frame's table of the slots' kept tasks, and whether each
    // requirement's entries are all made.
    std::vector<std::uint32_t> frameTable;
    std::vector<std::uint8_t> frameReady;
    std::array<FrameSlot, vk::FramesInFlight> slots;
    // What it was built for, and when; whether built.
    std::uint64_t masterVersion = ~std::uint64_t(0), generation = ~std::uint64_t(0), startKey = 0u;
    std::uint64_t builtFrame = 0u, frame = 0u, usedFrame = 0u;
    bool valid = false, failed = false;
    // An instance it could hold drew the usual way for want of kept draws
    // (which that keeps): built again.
    bool missing = false;
    std::uint64_t rebuildFrames = 8u;
    // Those (master index * 2 + variant), for the next build to look up.
    std::vector<std::uint32_t> wanted;
    // The passes of its kept draws whose layers move with time.
    std::vector<AuthoredWorldPass *> timed;
    // Their layers' versions when built; whether one changed this frame
    // (its draws' values then made on the CPU, which finds them stale).
    std::vector<std::uint64_t> timedVersions;
    bool timedChanged = false;
    // This frame: per run its visible draws, per master index whether the
    // window draws it.
    std::vector<std::uint32_t> counts;
    std::vector<std::uint8_t> drawing;
    std::vector<std::uint32_t> drawn;
    std::vector<std::uint8_t> made, variant;
    std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> visible;
    // (Their master indices; the workers' slices of the tests and choice.)
    std::vector<std::uint32_t> visibleIndex;
    std::vector<std::vector<std::uint32_t>> sliceIndices, sliceDrawn, sliceWanted;
    std::vector<std::vector<std::uint8_t>> sliceVariant;
    std::vector<std::uint8_t> sliceMissing;
};

// Flushes `ds`'s batch, if it has one (before anything else draws).
void FlushGameBatch(vk::DrawState &ds);
// While one lives (on this thread), draws through `ds` may batch: it draws
// the batch at its end. Elsewhere every draw goes alone.
class GameBatchScope {
public:
    // `unordered`: its batch keeps runs of any program (see
    // GameBatch::Unordered).
    explicit GameBatchScope(vk::DrawState &ds, bool unordered = false);
    ~GameBatchScope();
    GameBatchScope(const GameBatchScope &) = delete;
    GameBatchScope &operator=(const GameBatchScope &) = delete;
    static bool Active(const vk::DrawState &ds);

private:
    vk::DrawState &ds_;
    const vk::DrawState *previous_;
};


}  // namespace foreverviewer
