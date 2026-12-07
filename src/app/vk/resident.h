#pragma once

// Resident windows: a window of world draws recorded once, as batched runs
// (DrawState::RecordResident), per frame in flight into a command log
// (Recorder::BeginLog) with an arena of records, commands and constant
// blocks. Later frames draw any subset of the recorded draws in their
// recorded order: they write the visible draws' commands packed at the
// start of each run's commands, the draws' per-frame record words and the
// constant words that changed, then replay the runs that draw (with their
// state) into the pass. No draw is recorded per frame, and runs with
// nothing to draw cost nothing.

#include "app/vk/gpu.h"

#include <array>
#include <deque>
#include <cstdint>
#include <memory>
#include <vector>

namespace foreverviewer::vk {

class ResidentWindow {
public:
    // `deviceArenas`: its recordings in the GPU's memory alone (see Arena):
    // what the CPU writes into them later (Data) it marks (Touch), and
    // ResidentCommands::Upload sends it.
    explicit ResidentWindow(Gpu &gpu, bool deviceArenas = false);
    ~ResidentWindow();
    ResidentWindow(const ResidentWindow &) = delete;
    ResidentWindow &operator=(const ResidentWindow &) = delete;

    // Recording: for each frame slot, Begin gives the state to record the
    // window's draws with (a copy of `start`, recording into the slot's
    // first log, inside the current pass); Split ends that part and goes on
    // in a new log (later frames draw other things between parts); End
    // checks them. Both slots must record the same draws and parts in the
    // same order.
    // (Windows record on any thread, one window per thread; Clear only on
    // the frame thread.)
    // (`fit`: as End's, recording into host memory alone.)
    DrawState &Begin(std::uint32_t slot, const DrawState &start, VkDeviceSize arenaBytes, bool fit = false);
    void Split(std::uint32_t slot);
    // Recordings from Begin on: each draw a run of its own, so that runs
    // may draw in any order (DrawRun).
    void RunPerDraw(bool on) { runPerDraw_ = on; }
    std::uint32_t Parts() const { return static_cast<std::uint32_t>(slots_[0].logs.size()); }
    // False when the recording failed (arena full, a draw not batchable)
    // or the slots differ; the window must then be cleared. `fit`: the
    // slots' arenas shrink to what the recording holds (no Table after).
    bool End(bool fit = false);
    bool Valid() const { return valid_; }
    // The recording ran out of room (End failed: record again with more).
    bool Full() const { return slots_[0].arena && slots_[0].arena->Full(); }
    void Clear();
    // A slot's recording: the slots record the same draws and runs, at
    // offsets of their own.
    const ResidentRecording &Recording(std::uint32_t slot) const { return slots_[slot].recording; }

    // The frame slot the current frame writes and draws.
    std::uint32_t Slot() const;
    std::byte *Data(std::uint32_t slot) const { return slots_[slot].arena->Data(); }
    void Touch(std::uint32_t slot, VkDeviceSize offset, VkDeviceSize size) const {
        slots_[slot].arena->Touch(offset, size);
    }
    // Each slot's arena, for ResidentCommands::Upload (null: none).
    Arena *SlotArena(std::uint32_t slot) const { return slots_[slot].arena.get(); }
    // Before reading what the GPU wrote into the slot's arena.
    void Invalidate(std::uint32_t slot) const { slots_[slot].arena->Invalidate(); }
    // Per frame, for the current slot: run commands. Add appends a
    // recorded draw (index into the recording's draws) to its run, folding
    // it into the run's last command when it draws the same elements with
    // the next record; EndFrame ends the frame's writes.
    void BeginFrame();
    void Add(std::uint32_t draw);
    // Counted: the runs' counts are written; else the runs' commands after
    // those written draw no instances (none of it when the GPU writes the
    // commands). Runs that draw are seen at `frame`.
    void EndFrame(std::uint64_t frame, bool counted, bool gpuCommands = false);
    // Runs of `part` (Recording's runs, from PartRuns(part)): drawn this
    // frame (BeginFrame/Add), last frame drawn (EndFrame).
    std::uint32_t PartRuns(std::uint32_t part) const { return slots_[0].partRuns[part]; }
    bool RunDraws(std::uint32_t run) const {
        return runFrames_[run].commands != 0u || (run < mayDraw_.size() && mayDraw_[run] != 0u);
    }
    // When the GPU writes the commands (ResidentCommands): this frame's runs
    // that may draw (a byte per run; RunDraws then), set before EndFrame.
    void SetMayDraw(std::vector<std::uint8_t> mayDraw) { mayDraw_ = std::move(mayDraw); }
    // The slot's arena (records, commands, blocks) and a table of `bytes`
    // in it for the GPU (in slot 0's arena, kept with the recording; null
    // data when it has no room).
    VkBuffer Buffer(std::uint32_t slot) const { return slots_[slot].arena->Handle(); }
    // The offset of run `run`'s count (for counted draws) in the slot's arena.
    VkDeviceSize CountOffset(std::uint32_t slot, std::uint32_t run) const { return slots_[slot].counts + 4u * run; }
    RingSpan Table(VkDeviceSize bytes) {
        RingSpan span = slots_[0].arena->Allocate(bytes, 16u);
        if (slots_[0].arena->Full()) span.data = nullptr;
        return span;
    }
    void Flush(std::uint32_t slot) const { slots_[slot].arena->Flush(); }
    std::uint64_t RunSeen(std::uint32_t run) const { return runSeen_[run]; }
    // Takes the pipelines replacing the recorded ones (their optimized
    // links); whether any changed (the recording is then named anew).
    bool Relink(const Pipelines &pipelines);
    // Names the last successful recording (End), unique among windows.
    std::uint64_t Build() const { return build_; }
    // Records the runs of `part` with `included` set (one byte per run of
    // the part) for the frame slot `slot`, each drawing all its commands
    // (instances or counts as later frames write them), into `recorder`.
    void DrawRuns(Recorder &recorder, std::uint32_t slot, std::uint32_t part, const std::uint8_t *included,
                  bool counted) const;
    // Records run `run` alone, as DrawRuns would, into `recorder` (its
    // state set whole: runs draw in any order).
    void DrawRun(Recorder &recorder, std::uint32_t slot, std::uint32_t run, bool counted) const;
    // This frame's runs that draw, all runs, commands drawn, all commands.
    std::array<std::uint64_t, 4> FrameStats() const {
        std::array<std::uint64_t, 4> out{};
        const auto &recording = slots_[frameSlot_].recording;
        for (std::size_t run = 0; run < runFrames_.size(); ++run) {
            out[0] += runFrames_[run].commands != 0u;
            out[1] += 1u;
            out[2] += runFrames_[run].commands;
            out[3] += recording.runs[run].draws;
        }
        return out;
    }
    // The constant blocks' words the recorded draws did not write before
    // them come from the window's start state: RefreshConstants writes the
    // start state's words that changed since the slot's blocks took them
    // (`values`: the start values of this frame and the frames before,
    // Update'd this frame). `blocksByGpu`: the GPU writes the blocks' (see
    // ResidentCommands' blocks), the frame uniforms' and large records'
    // alone here.
    void RefreshConstants(const DrawState &start, const class ResidentStartValues &values, bool blocksByGpu = false);
    // The programs of the window's blocks.
    const std::vector<const Program *> &Programs() const { return programs_; }

private:
    struct SlotData {
        std::unique_ptr<Arena> arena;
        // Per part: its log, with its recorder; the parts' first runs (and
        // the runs' end, once recorded).
        std::deque<CommandLog> logs;
        // Its logs are slot 0's, which name slot 0's arena (fitted slots).
        bool sharedLogs = false;
        std::deque<Recorder> recorders;
        std::vector<std::uint32_t> partRuns;
        ResidentRecording recording;
        std::unique_ptr<DrawState> state;
        // Per run: its count's offset (counts + 4 * run); the commands
        // holding instances.
        VkDeviceSize counts = 0u;
        std::vector<std::uint32_t> written;
        // Per span: start values changed while its runs did not draw.
        std::vector<std::uint8_t> spanStale;
    };
    void BeginPart(SlotData &slot);
    Gpu &gpu_;
    Recorder::ArenaRemap RemapOf(const SlotData &slot) const;
    std::array<SlotData, FramesInFlight> slots_;
    bool valid_ = false;
    bool runPerDraw_ = false;
    // Per run, this frame: commands written, the last one's (count, first,
    // vertexOffset, record).
    struct RunFrame {
        std::uint32_t commands = 0u;
        std::uint32_t lastCount = 0u, lastFirst = 0u, lastRecord = 0u, lastInstances = 0u;
        std::int32_t lastVertexOffset = 0;
    };
    std::vector<RunFrame> runFrames_;
    std::vector<std::uint64_t> runSeen_;
    std::vector<std::uint8_t> mayDraw_;
    std::uint64_t build_ = 0u;
    bool deviceArenas_ = false;
    std::uint32_t frameSlot_ = 0u;
    const DrawState *start_ = nullptr;
    // Per slot and program: the frame whose start values the slot's blocks
    // hold.
    std::array<std::vector<std::pair<const Program *, std::uint64_t>>, FramesInFlight> startSeen_;
    std::vector<const Program *> programs_;
};

// The resident windows' start values (DrawState::ValuesOf) of this frame
// and the frames in flight before, by program, and the words that changed
// since each: made once a frame for every window to refresh its blocks by.
class ResidentStartValues {
public:
    void Update(const DrawState &start, std::uint64_t frame, const std::vector<const Program *> &programs);
    std::uint64_t Frame() const { return frame_; }
    // Words the windows' blocks need not take: those no draw reads, and
    // the frame uniforms and instanced uniforms of the program's resident
    // variant (read from the frame buffer and the draws' records).
    static bool Skipped(const Program *program, std::uint32_t word) {
        if (program->Unread(word)) return true;
        const Program *variant = program->Resident();
        return variant != nullptr && (variant->FrameWord(word) || variant->InstanceWord(4u * word));
    }
    // The words of the program's values (but those Skipped) that
    // changed since frame `since`; null when not known (then every word).
    const std::vector<std::uint32_t> *Changed(const Program *program, std::uint64_t since) const;

private:
    static constexpr std::uint32_t Kept = FramesInFlight + 1u;
    struct Entry {
        std::array<std::vector<std::byte>, Kept> values;
        std::array<std::uint64_t, Kept> frames{};
        // By age (frames ago): the words changed since then, and whether known.
        std::array<std::vector<std::uint32_t>, Kept> changed;
        std::array<bool, Kept> known{};
        std::uint64_t updated = ~std::uint64_t(0);
    };
    std::vector<std::pair<const Program *, Entry>> entries_;
    std::uint64_t frame_ = 0u;
};

// Consecutive parts of resident windows drawn by one secondary command
// buffer per frame slot, recorded once and executed every frame: it holds
// the parts' runs drawn in any of the last frames (its run set), each
// drawing all its commands, as the frame wrote them (packed, the rest with
// no instances or past the count). It is recorded again when a run outside
// the set draws, or when runs of the set have not drawn for a while.
class ResidentBundle {
public:
    struct Item {
        const ResidentWindow *window = nullptr;
        std::uint32_t part = 0u;
        std::uint64_t build = 0u;
        bool operator==(const Item &other) const {
            return window == other.window && part == other.part && build == other.build;
        }
        bool operator!=(const Item &other) const { return !(*this == other); }
    };
    explicit ResidentBundle(Gpu &gpu);
    ~ResidentBundle();
    ResidentBundle(const ResidentBundle &) = delete;
    ResidentBundle &operator=(const ResidentBundle &) = delete;

    const std::vector<Item> &Items() const { return items_; }
    // The set's flags (a byte per run) of `part` of `window`, or null.
    const std::vector<std::uint8_t> *Included(const ResidentWindow *window, std::uint32_t part) const {
        for (std::size_t item = 0u; item < items_.size(); ++item) {
            if (items_[item].window == window && items_[item].part == part) return &included_[item];
        }
        return nullptr;
    }
    // New items: the run set starts empty (no recording kept).
    void SetItems(std::vector<Item> items);
    // This frame (after the windows' EndFrame): adds the runs that draw;
    // drops, once one has not drawn for `staleFrames`, every run not drawn
    // since. Then the current slot's commands, recorded first when out of
    // date (on any thread; one thread per bundle at a time). Old command
    // buffers wait for Retire. With `every`, the set is every run (the GPU
    // writes the commands: those of runs not drawing get no instances).
    VkCommandBuffer Commands(std::uint64_t frame, std::uint32_t slot, std::uint32_t staleFrames, Pass &pass,
                             bool counted, bool every = false);
    // On the frame thread: frees command buffers replaced since, once the
    // GPU is done with them.
    void Retire();
    // Runs in the set, and recordings made (diagnostics).
    std::uint64_t Runs() const { return runs_; }
    std::uint64_t Recordings() const { return recordings_; }

private:
    Gpu &gpu_;
    std::vector<Item> items_;
    // Per item, per run of its part: in the set.
    std::vector<std::vector<std::uint8_t>> included_;
    std::uint64_t version_ = 1u;
    struct Slot {
        VkCommandBuffer commands = VK_NULL_HANDLE;
        std::uint64_t version = 0u;
        bool counted = false;
    };
    std::array<Slot, FramesInFlight> slots_;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    std::vector<VkCommandBuffer> retired_;
    std::uint64_t runs_ = 0u, recordings_ = 0u;
};

// The commands of resident windows' runs written by the GPU, in a compute
// pass before the pass that draws them: per
// run, its visible draws' commands packed in order, folded as
// ResidentWindow::Add folds them, the run's other commands drawing no
// instances. A draw is visible when its instance's bit is set (the CPU's
// rejections that can remove visible geometry) and its box (when it has
// one) is not wholly outside the view's planes, tested with a margin: it
// only drops draws that make no fragments. Runs outside the recorded set
// only count their visible draws (Missing: must stay 0).
class ResidentCommands {
public:
    explicit ResidentCommands(Gpu &gpu);
    ~ResidentCommands();
    ResidentCommands(const ResidentCommands &) = delete;
    ResidentCommands &operator=(const ResidentCommands &) = delete;

    // Outside passes, before the pass drawing the runs: records the pass's
    // dispatch, sized by Write later in the frame (no Write: nothing).
    void Reserve();
    bool Reserved() const { return reservedFrame_ == FrameNumber(); }
    // Whether the frame's commands up to Reserve were submitted since
    // (Context::Flush, by a read of the GPU's): its dispatches ran then,
    // before this frame's work was known. Refresh records them again
    // where the frame's commands are now (ending the pass).
    bool Stale() const;
    void Refresh();
    struct Run {
        VkDeviceAddress commands = 0u;  // Vk(Indexed)IndirectCommand[drawCount]
        VkDeviceAddress draws = 0u;     // per draw, DrawWords words (see the kernel)
        std::uint32_t drawCount = 0u;
        bool indexed = true;
        // Drawn with instances: in its bundle's set and the CPU's run test
        // passed (its values are written); else none, and its draws the GPU
        // finds visible are counted (Missing).
        bool inSet = true;
        // The run's records (draw i's at records + 4 * i * recordWords) and
        // the program table its draws' values are written by.
        VkDeviceAddress records = 0u;
        std::uint32_t recordWords = 0u;
        std::uint32_t programTable = 0u;
        // Where the run's command count is written, for counted draws (0:
        // not counted).
        VkDeviceAddress count = 0u;
        // Its constant block (0: none), the bits of the words its draws
        // wrote (the others take the window's start values, see the program
        // tables), its key whose values it takes (~0u: none; see Write's
        // blockValues), and the block's bytes.
        VkDeviceAddress block = 0u, blockWritten = 0u;
        std::uint32_t blockKey = ~0u, blockBytes = 0u;
    };
    static constexpr std::uint32_t DrawWords = 64u;
    static constexpr std::uint32_t ProgramTableWords = 32u;
    // While the pass records, before the frame is submitted: the runs, the
    // instances' boxes (two vec4 each: center and kind 1 = culled by its
    // box; half extents), their bits, and the view's planes.
    // `frameValues` and `programTables`: the tables the draws flagged so
    // take their per-frame record words from (0: none); `blockValues`: the
    // runs' block values by key (72 words a key, see the kernel).
    void Write(const std::vector<Run> &runs, VkDeviceAddress boxes, const std::vector<std::uint32_t> &visible,
               const std::array<std::array<float, 4>, 6> &planes, float margin, VkDeviceAddress frameValues = 0u,
               VkDeviceAddress programTables = 0u, VkDeviceAddress blockValues = 0u, VkDeviceAddress tests = 0u,
               std::size_t checkWords = 0u, std::uint32_t items = 0u);
    // Whether the high-MIP tests' items can run (`items` given to Write:
    // their count, in the tests' header).
    bool Items() const { return items_ != nullptr; }
    // With `checkWords` (the master list's size) given to Write: what the
    // GPU found of each master entry in the slot's last frame (once done):
    // 1 if tested, | 2 its tests passed, | 4 inside (box too); null when
    // none was written.
    const std::uint32_t *Checks(std::uint32_t slot, std::size_t words) const;
    // Visible draws of runs outside the set, in the latest frame of this
    // slot known done (~0u: not known yet).
    std::uint32_t Missing() const { return missing_; }
    // The device address of `offset` in `buffer`.
    VkDeviceAddress Address(VkBuffer buffer, VkDeviceSize offset) const;
    // Sends what the CPU wrote into a device arena (Arena::TakeWritten)
    // since the last call: copied by the GPU before this frame's commands
    // (Reserve's first dispatch), from host memory. Before Write.
    void Upload(Arena &arena);

private:
    std::uint64_t FrameNumber() const;
    Gpu &gpu_;
    std::unique_ptr<Program> program_, items_, patch_;
    // This frame's patches (8 words each: destination and source addresses,
    // words), and the ranges taken from an arena.
    std::vector<std::uint32_t> patches_;
    std::vector<std::pair<VkDeviceSize, VkDeviceSize>> written_;
    std::unique_ptr<DrawState> values_;
    std::array<BufferId, FramesInFlight> params_{};
    std::array<std::shared_ptr<Buffer>, FramesInFlight> checks_{};
    std::array<std::size_t, FramesInFlight> checkWords_{};
    std::uint64_t reservedFrame_ = ~std::uint64_t(0);
    // The frame's parts submitted when the dispatches were recorded.
    std::uint64_t reservedPart_ = 0u;
    // Records the patches', items' and commands' dispatches (their
    // parameters written later, by Write) where the frame's commands are.
    void RecordDispatches(std::uint32_t slot);
    std::uint32_t missing_ = ~0u;
};

// Recorders whose draws are never drawn (logs), one per recording thread
// (Context::ThreadSlot): for draws made only to be captured
// (DrawState::Capture) in a pass, outside the frame's segments.
class CaptureScratch {
public:
    explicit CaptureScratch(Gpu &gpu);
    ~CaptureScratch();
    CaptureScratch(const CaptureScratch &) = delete;
    CaptureScratch &operator=(const CaptureScratch &) = delete;
    // The calling thread's recorder for the current pass (begun anew on
    // its first call in the pass).
    Recorder &Begin();
    // Once the captures are done: what they recorded goes (the arenas'
    // overflow, the logs); the next Begin starts anew.
    void Trim();

private:
    struct Thread {
        std::unique_ptr<Arena> arena;
        CommandLog log;
        Recorder recorder;
        // The frame and pass it was begun for.
        std::uint64_t frame = ~std::uint64_t(0);
        const void *pass = nullptr;
    };
    Gpu &gpu_;
    std::vector<Thread> threads_;
};

// Writes constant values into a record as DrawState's setters would write
// them into the constant block (same conversions and matrix layout), at
// the record offsets `copies` give (Program::RecordCopies of the record's
// variant); values for words the record does not hold are dropped.
class RecordWriter {
public:
    RecordWriter(const std::vector<RecordCopy> &copies, std::byte *record)
        : copies_(copies.data()), copyCount_(copies.size()), record_(record) {}
    // Into a constant block of `bytes` (values at their own offsets).
    RecordWriter(std::byte *block, std::uint32_t bytes)
        : block_{0u, 0u, bytes}, copies_(&block_), copyCount_(1u), record_(block) {}
    void Set(const Constant &slot, float value) { SetFloats(slot, &value, 1u); }
    void Set(const Constant &slot, int value) { SetInts(slot, &value, 1u); }
    void Set(const Constant &slot, bool value) { Set(slot, value ? 1 : 0); }
    void SetFloats(const Constant &slot, const float *values, std::uint32_t components, std::uint32_t count = 1u,
                   std::uint32_t firstElement = 0u);
    void SetInts(const Constant &slot, const std::int32_t *values, std::uint32_t components,
                 std::uint32_t count = 1u, std::uint32_t firstElement = 0u);
    void SetMatrix4(const Constant &slot, const float *values, std::uint32_t count = 1u, bool transpose = false);
    void SetMatrix3(const Constant &slot, const float *values, std::uint32_t count = 1u, bool transpose = false);

private:
    void Write(std::uint32_t offset, const void *bytes, std::uint32_t size);
    void WriteMatrix(std::uint32_t offset, const float *values, std::uint32_t size, bool transpose);
    RecordCopy block_{};
    const RecordCopy *copies_;
    std::size_t copyCount_;
    std::byte *record_;
};

}  // namespace foreverviewer::vk
