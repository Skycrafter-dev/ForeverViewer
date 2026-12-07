#include "app/vk/resident.h"

#include <algorithm>
#include <cstdlib>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

namespace foreverviewer::vk {

ResidentWindow::ResidentWindow(Gpu &gpu, bool deviceArenas) : gpu_(gpu), deviceArenas_(deviceArenas) {}

ResidentWindow::~ResidentWindow() {
    Clear();
}

void ResidentWindow::Clear() {
    valid_ = false;
    runFrames_.clear();
    // The GPU may still read the arenas.
    std::vector<std::unique_ptr<Arena>> arenas;
    for (SlotData &slot : slots_) {
        if (slot.arena) arenas.push_back(std::move(slot.arena));
        slot.logs.clear();
        slot.sharedLogs = false;
        slot.partRuns.clear();
        slot.recording = ResidentRecording{};
        slot.spanStale.clear();
        slot.state.reset();
        slot.recorders.clear();
    }
    for (auto &seen : startSeen_) seen.clear();
    if (arenas.empty()) return;
    auto held = std::make_shared<std::vector<std::unique_ptr<Arena>>>(std::move(arenas));
    gpu_.Vulkan().Retire([held]() { held->clear(); });
}

DrawState &ResidentWindow::Begin(std::uint32_t index, const DrawState &start, VkDeviceSize arenaBytes, bool fit) {
    SlotData &slot = slots_[index];
    slot.arena = std::make_unique<Arena>(gpu_.Vulkan(), arenaBytes, deviceArenas_, fit);
    slot.sharedLogs = false;
    slot.arena->BeginStaging();
    slot.recording = ResidentRecording{};
    slot.spanStale.clear();
    slot.state = std::make_unique<DrawState>(gpu_);
    DrawState &state = *slot.state;
    state.CopyStateFrom(start);
    // A depth-only window (occluders, deferred pre-pass) records under its rule.
    state.DepthOnly(start.DepthOnlyMode());
    start_ = &start;
    BeginPart(slot);
    return state;
}

void ResidentWindow::BeginPart(SlotData &slot) {
    if (gpu_.CurrentPass() == nullptr) throw std::runtime_error("Resident windows record inside a pass");
    slot.logs.emplace_back();
    slot.partRuns.push_back(static_cast<std::uint32_t>(slot.recording.runs.size()));
    slot.recorders.emplace_back();
    Recorder &recorder = slot.recorders.back();
    recorder.BeginLog(gpu_.Vulkan(), slot.logs.back(), *slot.arena);
    slot.state->RecordInto(&recorder);
    slot.state->Batch(true);
    slot.state->RecordResident(&slot.recording);
    slot.recording.runPerDraw = runPerDraw_;
}

void ResidentWindow::Split(std::uint32_t index) {
    SlotData &slot = slots_[index];
    // The part's runs end here.
    slot.state->FlushBatch();
    BeginPart(slot);
}

bool ResidentWindow::End(bool fit) {
    valid_ = false;
    bool ok = true;
    if (!slots_[0].state) return false;
    for (SlotData &slot : slots_) {
        // Slots not recorded take slot 0's recording (below).
        if (!slot.state) continue;
        slot.state->Batch(false);
        slot.state->RecordResident(nullptr);
        slot.state->RecordInto(nullptr);
        ok = ok && !slot.arena->Full() && !slot.recording.failed;
        // The frame uniforms come from the window's start values: no draw
        // may write one (else the recording fails).
        const auto writesFrame = [](const ResidentRecording::Span &span) {
            const Program *variant = span.program != nullptr ? span.program->Resident() : nullptr;
            if (variant == nullptr || variant->FrameBytes() == 0u) return false;
            for (std::size_t block = 0u; block < span.written.size(); ++block) {
                for (std::uint64_t bits = span.written[block]; bits != 0u; bits &= bits - 1u) {
                    const auto word = static_cast<std::uint32_t>(block * 64u + static_cast<std::uint32_t>(__builtin_ctzll(bits)));
                    if (variant->FrameWord(word)) return true;
                }
            }
            return false;
        };
        for (const auto &span : slot.recording.spans) ok = ok && !writesFrame(span);
        for (const auto &large : slot.recording.larges) ok = ok && !writesFrame(large);
        // One logged draw per run, part by part.
        slot.partRuns.push_back(static_cast<std::uint32_t>(slot.recording.runs.size()));
        for (std::size_t part = 0u; ok && part < slot.logs.size(); ++part) {
            ok = !slot.logs[part].failed &&
                    slot.logs[part].draws.size() == slot.partRuns[part + 1u] - slot.partRuns[part];
        }
    }
    // Fitted: every slot's arena holds slot 0's recording and the runs'
    // counts, no more (the logs name their new arena).
    const auto rehome = [](SlotData &slot, const Arena &from, Arena &to) {
        const VkBuffer fromBuffer = from.Handle(), toBuffer = to.Handle();
        const VkDescriptorSet fromSet = from.Constants(), toSet = to.Constants();
        const auto swap = [&](VkBuffer &buffer) {
            if (buffer == fromBuffer) buffer = toBuffer;
        };
        for (CommandLog &log : slot.logs) {
            for (CommandLog::Draw &draw : log.draws) swap(draw.buffer);
            for (CommandLog::State &state : log.states) {
                if (state.constantsSet == fromSet) state.constantsSet = toSet;
                for (VkBuffer &buffer : state.vertexBuffers) swap(buffer);
                swap(state.indexBuffer);
                for (VkDescriptorBufferInfo &info : state.storage) swap(info.buffer);
            }
        }
        for (ResidentRecording::Frame &frame : slot.recording.frames) swap(frame.buffer);
    };
    const auto alignUp = [](VkDeviceSize value, VkDeviceSize alignment) {
        return (value + alignment - 1u) / alignment * alignment;
    };
    const VkDeviceSize fitBytes = ok && fit
            ? alignUp(alignUp(slots_[0].arena->Used(), 16u) + 4u * std::max<std::size_t>(slots_[0].recording.runs.size(), 1u),
                      4096u)
            : 0u;
    // (A recording in host memory alone always moves.)
    const bool fitted = fitBytes != 0u && (fitBytes < slots_[0].arena->Capacity() || slots_[0].arena->RecordOnly());
    if (fitted) {
        std::unique_ptr<Arena> recorded = std::move(slots_[0].arena);
        for (std::uint32_t index = 0u; index < FramesInFlight; ++index) {
            SlotData &slot = slots_[index];
            slot.arena = std::make_unique<Arena>(gpu_.Vulkan(), fitBytes, deviceArenas_);
            slot.arena->CopyFrom(*recorded);
            if (index != 0u) {
                slot.recording = slots_[0].recording;
                slot.partRuns = slots_[0].partRuns;
                // (Slot 0's logs, drawn with this arena's buffer: see
                // DrawRuns.)
                slot.logs.clear();
                slot.sharedLogs = true;
                for (ResidentRecording::Frame &frame : slot.recording.frames) {
                    if (frame.buffer == recorded->Handle()) frame.buffer = slot.arena->Handle();
                }
            }
            slot.arena->Flush();
        }
        rehome(slots_[0], *recorded, *slots_[0].arena);
        // (The logs replay later; its recorders are done.)
        slots_[0].recorders.clear();
        if (recorded->RecordOnly()) recorded->ReleaseStaging();
        std::shared_ptr<Arena> held(std::move(recorded));
        gpu_.Vulkan().Retire([held]() {});
    }
    // Slots not recorded: slot 0's recording in an arena of their own (the
    // same bytes at the same offsets; its logs name their arena).
    for (std::uint32_t index = 1u; ok && index < FramesInFlight; ++index) {
        SlotData &slot = slots_[index];
        if (slot.state || fitted) continue;
        SlotData &from = slots_[0];
        slot.arena = std::make_unique<Arena>(gpu_.Vulkan(), from.arena->Capacity(), deviceArenas_);
        from.arena->FinishStaging(slot.arena.get());
        slot.recording = from.recording;
        slot.partRuns = from.partRuns;
        slot.logs = from.logs;
        slot.sharedLogs = false;
        const VkBuffer fromBuffer = from.arena->Handle(), toBuffer = slot.arena->Handle();
        const VkDescriptorSet fromSet = from.arena->Constants(), toSet = slot.arena->Constants();
        const auto swap = [&](VkBuffer &buffer) {
            if (buffer == fromBuffer) buffer = toBuffer;
        };
        for (CommandLog &log : slot.logs) {
            for (CommandLog::Draw &draw : log.draws) swap(draw.buffer);
            for (CommandLog::State &state : log.states) {
                if (state.constantsSet == fromSet) state.constantsSet = toSet;
                for (VkBuffer &buffer : state.vertexBuffers) swap(buffer);
                swap(state.indexBuffer);
                for (VkDescriptorBufferInfo &info : state.storage) swap(info.buffer);
            }
        }
        slot.arena->Flush();
    }
    for (SlotData &slot : slots_) {
        if (slot.arena) {
            slot.arena->FinishStaging();
            slot.arena->Flush();
        }
    }
    const ResidentRecording &first = slots_[0].recording;
    for (const SlotData &slot : slots_) {
        const ResidentRecording &other = slot.recording;
        if (other.runs.size() != first.runs.size() || other.draws.size() != first.draws.size() ||
            other.spans.size() != first.spans.size() || slot.partRuns != slots_[0].partRuns) {
            ok = false;
            break;
        }
        for (std::size_t run = 0u; ok && run < first.runs.size(); ++run) {
            ok = other.runs[run].draws == first.runs[run].draws && other.runs[run].span == first.runs[run].span &&
                    other.runs[run].recordBytes == first.runs[run].recordBytes;
        }
    }
    // Per slot and run: the run's count (for counted draws), and the
    // commands holding instances (all, as recorded).
    for (SlotData &slot : slots_) {
        if (!ok) break;
        const RingSpan counts = slot.arena->Allocate(4u * std::max<std::size_t>(slot.recording.runs.size(), 1u), 16u);
        ok = !slot.arena->Full();
        slot.counts = counts.offset;
        slot.written.resize(slot.recording.runs.size());
        for (std::size_t run = 0u; run < slot.recording.runs.size(); ++run) {
            slot.written[run] = slot.recording.runs[run].draws;
            std::memcpy(counts.data + 4u * run, &slot.recording.runs[run].draws, 4u);
        }
        slot.arena->Flush();
    }
    // (A failed recording is cleared by the caller, on the frame thread.)
    if (!ok) return false;
    runFrames_.assign(first.runs.size(), RunFrame{});
    runSeen_.assign(first.runs.size(), 0u);
    static std::atomic<std::uint64_t> builds{0u};
    build_ = ++builds;
    // The frame whose start values the blocks were recorded with (`start`
    // is this frame's, unchanged since Begin).
    const std::uint64_t recordedFrame = gpu_.Vulkan().Current() != nullptr ? gpu_.Vulkan().Current()->Number() : 0u;
    for (std::uint32_t index = 0u; index < FramesInFlight; ++index) {
        auto &seen = startSeen_[index];
        seen.clear();
        const ResidentRecording &recording = slots_[index].recording;
        const auto see = [&](const Program *program) {
            if (std::none_of(seen.begin(), seen.end(), [&](const auto &entry) { return entry.first == program; })) {
                seen.emplace_back(program, recordedFrame);
            }
        };
        for (const auto &span : recording.spans) see(span.program);
        for (const auto &large : recording.larges) see(large.program);
    }
    programs_.clear();
    for (const auto &entry : startSeen_[0]) programs_.push_back(entry.first);
    static const bool log = std::getenv("FVW_MEMORY_LOG") != nullptr;
    if (log) {
        for (const SlotData &slot : slots_) {
            std::printf("ARENALOG capacity %.2f MB used %.3f MB runs %zu draws %zu\n", slot.arena->Capacity() / 1048576.0,
                        slot.arena->Used() / 1048576.0, slot.recording.runs.size(), slot.recording.draws.size());
        }
    }
    start_ = nullptr;
    valid_ = true;
    return true;
}

std::uint32_t ResidentWindow::Slot() const {
    const Frame *frame = gpu_.Vulkan().Current();
    return static_cast<std::uint32_t>((frame != nullptr ? frame->Number() : 0u) % FramesInFlight);
}

void ResidentWindow::BeginFrame() {
    frameSlot_ = Slot();
    std::fill(runFrames_.begin(), runFrames_.end(), RunFrame{});
}

void ResidentWindow::Add(std::uint32_t index) {
    const SlotData &slot = slots_[frameSlot_];
    const ResidentRecording::Draw &draw = slot.recording.draws[index];
    const ResidentRecording::Run &run = slot.recording.runs[draw.run];
    RunFrame &frame = runFrames_[draw.run];
    std::byte *commands = slot.arena->Data() + run.commands;
    if (frame.commands != 0u && frame.lastCount == draw.count && frame.lastFirst == draw.first &&
        frame.lastVertexOffset == draw.vertexOffset && frame.lastRecord + 1u == draw.index) {
        // The next record drawing the same elements: one more instance.
        // (Kept here: the commands' memory is only written.)
        std::byte *last = commands + static_cast<std::size_t>(frame.commands - 1u) *
                (run.indexed ? sizeof(VkDrawIndexedIndirectCommand) : sizeof(VkDrawIndirectCommand));
        ++frame.lastInstances;
        std::memcpy(last + 4u, &frame.lastInstances, 4u);
    } else if (run.indexed) {
        const VkDrawIndexedIndirectCommand command{draw.count, 1u, draw.first, draw.vertexOffset, draw.index};
        std::memcpy(commands + static_cast<std::size_t>(frame.commands) * sizeof command, &command, sizeof command);
        ++frame.commands;
        frame.lastInstances = 1u;
    } else {
        const VkDrawIndirectCommand command{draw.count, 1u, draw.first, draw.index};
        std::memcpy(commands + static_cast<std::size_t>(frame.commands) * sizeof command, &command, sizeof command);
        ++frame.commands;
        frame.lastInstances = 1u;
    }
    frame.lastCount = draw.count;
    frame.lastFirst = draw.first;
    frame.lastVertexOffset = draw.vertexOffset;
    frame.lastRecord = draw.index;
}

void ResidentWindow::EndFrame(std::uint64_t frame, bool counted, bool gpuCommands) {
    SlotData &slot = slots_[frameSlot_];
    std::byte *data = slot.arena->Data();
    if (gpuCommands) {
        for (std::size_t index = 0u; index < runFrames_.size(); ++index) {
            if (RunDraws(static_cast<std::uint32_t>(index))) runSeen_[index] = frame;
        }
        // Any of the runs' commands may hold instances now.
        for (std::size_t index = 0u; index < slot.written.size(); ++index) {
            slot.written[index] = slot.recording.runs[index].draws;
        }
        slot.arena->Flush();
        return;
    }
    for (std::size_t index = 0u; index < runFrames_.size(); ++index) {
        const std::uint32_t now = runFrames_[index].commands;
        if (now != 0u) runSeen_[index] = frame;
        const ResidentRecording::Run &run = slot.recording.runs[index];
        const std::size_t stride = run.indexed ? sizeof(VkDrawIndexedIndirectCommand) : sizeof(VkDrawIndirectCommand);
        slot.arena->Touch(run.commands, std::max<std::size_t>(now, slot.written[index]) * stride);
        if (counted) {
            std::memcpy(data + slot.counts + 4u * index, &now, 4u);
            slot.arena->Touch(slot.counts + 4u * index, 4u);
            continue;
        }
        // The commands after those written now draw no instances.
        const std::uint32_t none = 0u;
        for (std::uint32_t command = now; command < slot.written[index]; ++command) {
            std::memcpy(data + run.commands + command * stride + 4u, &none, 4u);
        }
        slot.written[index] = now;
    }
    slot.arena->Flush();
}

bool ResidentWindow::Relink(const Pipelines &pipelines) {
    bool changed = false;
    for (SlotData &slot : slots_) {
        for (CommandLog &log : slot.logs) {
            for (CommandLog::State &state : log.states) {
                if (state.pipeline == VK_NULL_HANDLE) continue;
                const VkPipeline current = pipelines.Current(state.pipeline);
                if (current == state.pipeline) continue;
                state.pipeline = current;
                changed = true;
            }
        }
    }
    if (changed) {
        static std::atomic<std::uint64_t> relinks{0u};
        build_ = (std::uint64_t(1) << 63u) | ++relinks;
    }
    return changed;
}

void ResidentWindow::DrawRuns(Recorder &recorder, std::uint32_t slotIndex, std::uint32_t part,
                              const std::uint8_t *included, bool counted) const {
    const SlotData &slot = slots_[slotIndex];
    const std::uint32_t first = slot.partRuns[part], last = slot.partRuns[part + 1u];
    thread_local std::vector<std::uint32_t> counts;
    thread_local std::vector<VkDeviceSize> countOffsets;
    counts.resize(last - first);
    countOffsets.resize(last - first);
    for (std::uint32_t run = first; run < last; ++run) {
        counts[run - first] = included[run - first] != 0u ? slot.recording.runs[run].draws : 0u;
        countOffsets[run - first] = slot.counts + 4u * run;
    }
    const Recorder::ArenaRemap remap = RemapOf(slot);
    recorder.Replay((slot.sharedLogs ? slots_[0] : slot).logs[part], 0u, last - first, counts.data(),
                    counted ? slot.arena->Handle() : VK_NULL_HANDLE, counted ? countOffsets.data() : nullptr,
                    slot.sharedLogs ? &remap : nullptr);
}

Recorder::ArenaRemap ResidentWindow::RemapOf(const SlotData &slot) const {
    Recorder::ArenaRemap remap;
    if (!slot.sharedLogs) return remap;
    remap.fromBuffer = slots_[0].arena->Handle();
    remap.toBuffer = slot.arena->Handle();
    remap.fromSet = slots_[0].arena->Constants();
    remap.toSet = slot.arena->Constants();
    return remap;
}

void ResidentWindow::DrawRun(Recorder &recorder, std::uint32_t slotIndex, std::uint32_t run, bool counted) const {
    const SlotData &slot = slots_[slotIndex];
    const auto part = static_cast<std::uint32_t>(
            std::upper_bound(slot.partRuns.begin(), slot.partRuns.end(), run) - slot.partRuns.begin() - 1);
    const std::uint32_t at = run - slot.partRuns[part];
    const std::uint32_t count = slot.recording.runs[run].draws;
    const VkDeviceSize countOffset = slot.counts + 4u * run;
    const Recorder::ArenaRemap remap = RemapOf(slot);
    recorder.Replay((slot.sharedLogs ? slots_[0] : slot).logs[part], at, at + 1u, &count,
                    counted ? slot.arena->Handle() : VK_NULL_HANDLE, counted ? &countOffset : nullptr,
                    slot.sharedLogs ? &remap : nullptr);
}

void ResidentWindow::RefreshConstants(const DrawState &start, const ResidentStartValues &values, bool blocksByGpu) {
    const SlotData &slot = slots_[frameSlot_];
    auto &seen = startSeen_[frameSlot_];
    const auto &recording = slot.recording;
    // The frame uniforms' buffers: the start values of this frame.
    for (const auto &frame : recording.frames) {
        const Program *variant = frame.program->Resident();
        if (variant == nullptr) continue;
        const std::vector<std::byte> &now = start.ValuesOf(*frame.program);
        std::byte *data = slot.arena->Data() + frame.offset;
        for (const RecordCopy &range : variant->FrameRanges()) {
            if (range.from + range.size > now.size() || range.from + range.size > frame.bytes) continue;
            // (A device arena's copy is host memory: only what changed is
            // written, and uploaded.)
            if (slot.arena->DeviceOnly() && std::memcmp(data + range.from, now.data() + range.from, range.size) == 0) {
                continue;
            }
            std::memcpy(data + range.from, now.data() + range.from, range.size);
            slot.arena->Touch(frame.offset + range.from, range.size);
        }
    }
    // Per program, the words of its start values that changed since the
    // slot's blocks last took them (all when not known).
    std::vector<std::pair<const Program *, const std::vector<std::uint32_t> *>> changed;
    thread_local std::vector<std::vector<std::uint32_t>> every;
    std::size_t everyUsed = 0u;
    for (auto &entry : seen) {
        const std::vector<std::uint32_t> *words = values.Changed(entry.first, entry.second);
        if (words == nullptr) {
            if (every.size() <= everyUsed) every.emplace_back();
            std::vector<std::uint32_t> &all = every[everyUsed++];
            all.clear();
            const std::vector<std::byte> &now = start.ValuesOf(*entry.first);
            for (std::uint32_t word = 0u; word < now.size() / 4u; ++word) {
                if (!ResidentStartValues::Skipped(entry.first, word)) all.push_back(word);
            }
            words = &all;
        }
        entry.second = values.Frame();
        if (words->empty()) continue;
        changed.emplace_back(entry.first, words);
    }
    if (changed.empty()) return;
    const auto written = [](const std::vector<std::uint64_t> &bits, std::uint32_t word) {
        return word / 64u < bits.size() && (bits[word / 64u] >> (word % 64u) & 1u) != 0u;
    };
    // The blocks' words the recorded draws did not write before them: only
    // in the blocks of runs that may draw this frame; the others take every
    // such word when they next do (stale).
    std::vector<std::uint8_t> &stale = slots_[frameSlot_].spanStale;
    stale.resize(recording.spans.size(), 0u);
    std::vector<std::uint8_t> needed(recording.spans.size(), 0u);
    for (std::size_t run = 0u; run < recording.runs.size(); ++run) {
        if (RunDraws(static_cast<std::uint32_t>(run))) needed[recording.runs[run].span] = 1u;
    }
    for (std::size_t index = 0u; !blocksByGpu && index < recording.spans.size(); ++index) {
        const auto &span = recording.spans[index];
        const auto entry = std::find_if(changed.begin(), changed.end(),
                                        [&](const auto &item) { return item.first == span.program; });
        if (needed[index] == 0u) {
            if (entry != changed.end()) stale[index] = 1u;
            continue;
        }
        std::byte *block = slot.arena->Data() + span.offset;
        const std::vector<std::byte> &now = start.ValuesOf(*span.program);
        if (stale[index] != 0u) {
            stale[index] = 0u;
            slot.arena->Touch(span.offset, span.bytes);
            for (std::uint32_t word = 0u; 4u * word + 4u <= span.bytes && 4u * word + 4u <= now.size(); ++word) {
                if (!written(span.written, word) && !ResidentStartValues::Skipped(span.program, word)) {
                    std::memcpy(block + 4u * word, now.data() + 4u * word, 4u);
                }
            }
            continue;
        }
        if (entry == changed.end()) continue;
        // (Marked as one range: what lies between holds already.)
        std::uint32_t low = ~0u, high = 0u;
        for (const std::uint32_t word : *entry->second) {
            if (4u * word + 4u > span.bytes) break;
            if (written(span.written, word)) continue;
            std::memcpy(block + 4u * word, now.data() + 4u * word, 4u);
            low = std::min(low, word);
            high = word + 1u;
        }
        if (low < high) slot.arena->Touch(span.offset + 4u * low, 4u * (high - low));
    }
    for (const auto &[program, wordList] : changed) {
        const std::vector<std::uint32_t> &words = *wordList;
        const std::vector<std::byte> &now = start.ValuesOf(*program);
        const std::uint32_t largeOffset = program->LargeOffset();
        const auto first = std::lower_bound(words.begin(), words.end(), largeOffset / 4u);
        if (first == words.end()) continue;
        // (Every large record: one may serve runs after the one it was
        // written for.)
        for (const auto &large : recording.larges) {
            if (large.program != program) continue;
            std::byte *block = slot.arena->Data() + large.offset;
            std::uint32_t low = ~0u, high = 0u;
            for (auto word = first; word != words.end(); ++word) {
                if (4u * *word + 4u > largeOffset + large.bytes) break;
                if (!written(large.written, *word) && !program->Unread(*word)) {
                    std::memcpy(block + (4u * *word - largeOffset), now.data() + 4u * *word, 4u);
                    low = std::min(low, 4u * *word - largeOffset);
                    high = 4u * *word - largeOffset + 4u;
                }
            }
            if (low < high) slot.arena->Touch(large.offset + low, high - low);
        }
    }
}

// ---------------------------------------------------- ResidentStartValues

void ResidentStartValues::Update(const DrawState &start, std::uint64_t frame,
                                 const std::vector<const Program *> &programs) {
    frame_ = frame;
    for (const Program *program : programs) {
        auto found = std::find_if(entries_.begin(), entries_.end(), [&](const auto &item) { return item.first == program; });
        if (found == entries_.end()) {
            entries_.emplace_back(program, Entry{});
            found = entries_.end() - 1;
            found->second.frames.fill(~std::uint64_t(0));
        }
        Entry &entry = found->second;
        if (entry.updated == frame) continue;
        entry.updated = frame;
        const std::vector<std::byte> &now = start.ValuesOf(*program);
        entry.values[frame % Kept] = now;
        entry.frames[frame % Kept] = frame;
        entry.changed[0].clear();
        entry.known[0] = true;
        for (std::uint32_t age = 1u; age < Kept; ++age) {
            entry.known[age] = false;
            if (frame < age) continue;
            const std::uint32_t at = static_cast<std::uint32_t>((frame - age) % Kept);
            const std::vector<std::byte> &before = entry.values[at];
            if (entry.frames[at] != frame - age || before.size() != now.size()) continue;
            std::vector<std::uint32_t> &words = entry.changed[age];
            words.clear();
            for (std::uint32_t word = 0u; word < now.size() / 4u; ++word) {
                if (std::memcmp(before.data() + 4u * word, now.data() + 4u * word, 4u) != 0 && !Skipped(program, word)) {
                    words.push_back(word);
                }
            }
            entry.known[age] = true;
        }
    }
}

const std::vector<std::uint32_t> *ResidentStartValues::Changed(const Program *program, std::uint64_t since) const {
    if (since > frame_ || frame_ - since >= Kept) return nullptr;
    const auto found = std::find_if(entries_.begin(), entries_.end(), [&](const auto &item) { return item.first == program; });
    if (found == entries_.end() || found->second.updated != frame_) return nullptr;
    const std::uint32_t age = static_cast<std::uint32_t>(frame_ - since);
    return found->second.known[age] ? &found->second.changed[age] : nullptr;
}

// --------------------------------------------------------- CaptureScratch

CaptureScratch::CaptureScratch(Gpu &gpu) : gpu_(gpu), threads_(gpu.Vulkan().Threads() + 1u) {}

CaptureScratch::~CaptureScratch() = default;

Recorder &CaptureScratch::Begin() {
    Thread &thread = threads_[std::min<std::size_t>(Context::ThreadSlot(), threads_.size() - 1u)];
    if (gpu_.CurrentPass() == nullptr) throw std::runtime_error("Captures record inside a pass");
    const std::uint64_t frame = gpu_.Vulkan().Current()->Number();
    if (thread.frame == frame && thread.pass == gpu_.CurrentPass()) return thread.recorder;
    thread.frame = frame;
    thread.pass = gpu_.CurrentPass();
    if (!thread.arena) thread.arena = std::make_unique<Arena>(gpu_.Vulkan(), 1u << 20u);
    // Never drawn: the log and the arena are free again.
    thread.arena->Reset();
    thread.log = CommandLog{};
    thread.recorder = Recorder{};
    thread.recorder.BeginLog(gpu_.Vulkan(), thread.log, *thread.arena);
    return thread.recorder;
}

void CaptureScratch::Trim() {
    for (Thread &thread : threads_) {
        if (thread.arena) thread.arena->Reset();
        thread.log = CommandLog{};
        thread.recorder = Recorder{};
        thread.frame = ~std::uint64_t(0);
        thread.pass = nullptr;
    }
}

// ---------------------------------------------------------- ResidentBundle

ResidentBundle::ResidentBundle(Gpu &gpu) : gpu_(gpu) {}

ResidentBundle::~ResidentBundle() {
    for (Slot &slot : slots_) {
        if (slot.commands != VK_NULL_HANDLE) retired_.push_back(slot.commands);
    }
    Retire();
    if (pool_ == VK_NULL_HANDLE) return;
    Context &context = gpu_.Vulkan();
    const VkCommandPool pool = pool_;
    VkDevice device = context.GetDevice().Handle();
    context.Retire([pool, device] { vkDestroyCommandPool(device, pool, nullptr); });
}

void ResidentBundle::SetItems(std::vector<Item> items) {
    items_ = std::move(items);
    included_.clear();
    for (const Item &item : items_) {
        included_.emplace_back(item.window->PartRuns(item.part + 1u) - item.window->PartRuns(item.part), 0u);
    }
    ++version_;
}

VkCommandBuffer ResidentBundle::Commands(std::uint64_t frame, std::uint32_t slotIndex, std::uint32_t staleFrames,
                                         Pass &pass, bool counted, bool every) {
    bool grow = false, stale = false;
    runs_ = 0u;
    for (std::size_t item = 0u; item < items_.size(); ++item) {
        const ResidentWindow &window = *items_[item].window;
        const std::uint32_t first = window.PartRuns(items_[item].part);
        std::vector<std::uint8_t> &included = included_[item];
        for (std::uint32_t run = 0u; run < included.size(); ++run) {
            if (every || window.RunDraws(first + run)) {
                if (included[run] == 0u) grow = true;
                included[run] = 1u;
            } else if (included[run] != 0u && window.RunSeen(first + run) + staleFrames < frame) {
                stale = true;
            }
            runs_ += included[run];
        }
    }
    if (stale) {
        // Trimmed to the runs drawn lately (in the last half of the time).
        runs_ = 0u;
        for (std::size_t item = 0u; item < items_.size(); ++item) {
            const ResidentWindow &window = *items_[item].window;
            const std::uint32_t first = window.PartRuns(items_[item].part);
            std::vector<std::uint8_t> &included = included_[item];
            for (std::uint32_t run = 0u; run < included.size(); ++run) {
                included[run] = window.RunSeen(first + run) + staleFrames / 2u >= frame ? 1u : 0u;
                runs_ += included[run];
            }
        }
    }
    if (grow || stale) ++version_;
    Slot &slot = slots_[slotIndex];
    if (slot.commands != VK_NULL_HANDLE && slot.version == version_ && slot.counted == counted) return slot.commands;
    Context &context = gpu_.Vulkan();
    Device &device = context.GetDevice();
    if (pool_ == VK_NULL_HANDLE) {
        VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        info.queueFamilyIndex = device.QueueFamily();
        Check(vkCreateCommandPool(device.Handle(), &info, nullptr, &pool_), "Create resident bundle pool");
    }
    if (slot.commands != VK_NULL_HANDLE) retired_.push_back(slot.commands);
    VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocate.commandPool = pool_;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
    allocate.commandBufferCount = 1u;
    Check(vkAllocateCommandBuffers(device.Handle(), &allocate, &slot.commands), "Allocate resident bundle commands");
    VkCommandBufferInheritanceRenderingInfoKHR rendering{};
    pass.Inheritance(&rendering);
    VkCommandBufferInheritanceInfo inheritance{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
    inheritance.pNext = &rendering;
    inheritance.occlusionQueryEnable = device.Capabilities().inheritedQueries;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT | VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
    begin.pInheritanceInfo = &inheritance;
    Check(vkBeginCommandBuffer(slot.commands, &begin), "Begin resident bundle commands");
    Recorder recorder;
    recorder.BeginPersistent(context, slot.commands);
    for (std::size_t item = 0u; item < items_.size(); ++item) {
        items_[item].window->DrawRuns(recorder, slotIndex, items_[item].part, included_[item].data(), counted);
    }
    Check(vkEndCommandBuffer(slot.commands), "End resident bundle commands");
    slot.version = version_;
    slot.counted = counted;
    ++recordings_;
    return slot.commands;
}

void ResidentBundle::Retire() {
    if (retired_.empty()) return;
    Context &context = gpu_.Vulkan();
    VkDevice device = context.GetDevice().Handle();
    const VkCommandPool pool = pool_;
    std::vector<VkCommandBuffer> buffers = std::move(retired_);
    retired_.clear();
    context.Retire([device, pool, buffers] {
        vkFreeCommandBuffers(device, pool, static_cast<std::uint32_t>(buffers.size()), buffers.data());
    });
}

// -------------------------------------------------------- ResidentCommands

namespace {

const char *const ResidentCommandsSource = R"glsl(#version 450
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
layout(local_size_x = 64) in;
layout(buffer_reference, std430, buffer_reference_align = 4) buffer Words { uint words[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Vectors { vec4 vectors[]; };
// Words: dispatch (3), run count, runs address (2), boxes address (2), bits
// address (2), missing (1), margin (float), frame values address (2),
// program tables address (2), planes (6 vec4) from word 16; patches
// (48-54, see the patch kernel); block values address (56-57). Per run, 20
// words: commands address (2), draws address (2), draw count, flags (1:
// indexed, 2: in the set), records address (2), record words, program
// table, count address (2: where the run's command count goes, for
// counted draws; 0: none), its block's address (2), key (~0: none),
// bytes, written words' bits address (2), unused (2). Per draw, 64 words: instance, count, first, vertex
// offset, values flags (1: written here, 2: model-view composed here, bits 8
// on: its chain's poses), requirements key, animation key, far key,
// coast-road cloud phase, cloud uv key, chain address (2), inverse model (16
// floats), cloud world (12 floats), eye poses address (2), model-view
// values set (WorldDynamicValues' set), animated sub-visual key and frame
// 0's vertex offset (flags 16), unused.
layout(std430, binding = 0) buffer Params { uint params[]; };
const uint DrawWords = 64u;
shared uint sums[64];
shared uint visibleLast;
// The CPU's tests that remove visible geometry, done here (params 40-41:
// the tests' words, else the bits the CPU made): per master entry (8
// words: scene instance, flags (1 drawable in the main pass, 2 tested by
// the cell planes, 4 by the high-mip branches, 8 decided by the CPU's bit,
// 16 by its high-mip leaf's item, 32 a fence's deformed box),
// first and count of mip bindings, leaf item, branch, fence); mip bindings (selector, level); the
// main mip levels; per scene instance a byte of plane visibility and of
// branch rejection; the CPU's bits.
// std::min, std::max and std::clamp, as the CPU's tests take them.
float StdMin(float a, float b) { return b < a ? b : a; }
float StdMax(float a, float b) { return a < b ? b : a; }
float StdClamp(float v, float lo, float hi) { return v < lo ? lo : hi < v ? hi : v; }
// A fence's deformed box (Renderer's outsideFrustumPlanes, in its
// operations' order) wholly outside a plane of the view (with the planes'
// margin). Tests words 32-40: the fences (21 words: model columns 0-3 xyz,
// the inverse model's rows x and z, its class), the classes (8 words: mesh
// bounds min x, max x, min y, max y, min z, max z), the classes' maximum
// depths this frame, the camera.
bool FenceOutside(Words tests, uint fence) {
    Words fences = Words(uvec2(tests.words[32], tests.words[33]));
    Words classes = Words(uvec2(tests.words[34], tests.words[35]));
    Words depths = Words(uvec2(tests.words[36], tests.words[37]));
    vec3 camera = vec3(uintBitsToFloat(tests.words[38]), uintBitsToFloat(tests.words[39]),
                       uintBitsToFloat(tests.words[40]));
    float f[21];
    for (uint k = 0u; k < 21u; ++k) f[k] = uintBitsToFloat(fences.words[fence * 21u + k]);
    uint kind = fences.words[fence * 21u + 20u];
    float minX = uintBitsToFloat(classes.words[kind * 8u]), maxX = uintBitsToFloat(classes.words[kind * 8u + 1u]);
    float minY = uintBitsToFloat(classes.words[kind * 8u + 2u]), maxY = uintBitsToFloat(classes.words[kind * 8u + 3u]);
    float minZ = uintBitsToFloat(classes.words[kind * 8u + 4u]), maxZ = uintBitsToFloat(classes.words[kind * 8u + 5u]);
    float maximumDepth = uintBitsToFloat(depths.words[kind]);
    // glm's mat4 * vec4: (m0 x + m1 y) + (m2 z + m3 w).
    precise float eyeX = (f[12] * camera.x + f[13] * camera.y) + (f[14] * camera.z + f[15]);
    precise float eyeZ = (f[16] * camera.x + f[17] * camera.y) + (f[18] * camera.z + f[19]);
    float minimumX = uintBitsToFloat(0x7f7fffffu), maximumX = -uintBitsToFloat(0x7f7fffffu);
    float zs[5];
    uint tested = 0u;
    zs[tested++] = minZ;
    zs[tested++] = maxZ;
    precise float below = eyeZ - maximumDepth;
    precise float above = eyeZ + maximumDepth;
    if (eyeZ >= minZ && eyeZ <= maxZ) zs[tested++] = eyeZ;
    if (below >= minZ && below <= maxZ) zs[tested++] = below;
    if (above >= minZ && above <= maxZ) zs[tested++] = above;
    for (uint at = 0u; at < tested; ++at) {
        precise float depth = abs(zs[at] - eyeZ);
        precise float half_ = depth * 0.5;
        float radius = depth > maximumDepth ? 0.0 : half_;
        precise float a = minX - eyeX;
        precise float first = eyeX + StdClamp(a, -radius, radius);
        minimumX = StdMin(minimumX, first);
        maximumX = StdMax(maximumX, first);
        precise float b = maxX - eyeX;
        precise float second = eyeX + StdClamp(b, -radius, radius);
        minimumX = StdMin(minimumX, second);
        maximumX = StdMax(maximumX, second);
    }
    if (minZ < below || maxZ > above) {
        minimumX = StdMin(minimumX, eyeX);
        maximumX = StdMax(maximumX, eyeX);
    }
    precise float lowZ = minZ - 0.4;
    precise float highZ = maxZ + 0.4;
    precise vec3 localCenter = (vec3(minimumX, minY, lowZ) + vec3(maximumX, maxY, highZ)) * 0.5;
    precise vec3 localHalf = (vec3(maximumX, maxY, highZ) - vec3(minimumX, minY, lowZ)) * 0.5;
    precise vec3 center;
    precise vec3 extent;
    for (uint row = 0u; row < 3u; ++row) {
        precise float c = (f[row] * localCenter.x + f[3u + row] * localCenter.y) +
                          (f[6u + row] * localCenter.z + f[9u + row]);
        // glm's mat3 * vec3, of the rotation's magnitudes: (x + y) + z.
        precise float e = (abs(f[row]) * localHalf.x + abs(f[3u + row]) * localHalf.y) + abs(f[6u + row]) * localHalf.z;
        center[row] = c;
        extent[row] = e;
    }
    for (uint plane = 0u; plane < 6u; ++plane) {
        vec4 p = vec4(uintBitsToFloat(params[16u + plane * 4u]), uintBitsToFloat(params[17u + plane * 4u]),
                      uintBitsToFloat(params[18u + plane * 4u]), uintBitsToFloat(params[19u + plane * 4u]));
        precise float side = (p.x * center.x + p.y * center.y) + p.z * center.z;
        precise float reach = (abs(p.x) * extent.x + abs(p.y) * extent.y) + abs(p.z) * extent.z;
        precise float distance = (side + p.w) + reach;
        if (distance < -0.5) return true;
    }
    return false;
}
bool Tested(uint instance) {
    Words tests = Words(uvec2(params[40], params[41]));
    Words entries = Words(uvec2(tests.words[0], tests.words[1]));
    uint scene = entries.words[instance * 8u], flags = entries.words[instance * 8u + 1u];
    if ((flags & 8u) != 0u) {
        Words cpu = Words(uvec2(tests.words[10], tests.words[11]));
        return (cpu.words[instance >> 5u] & (1u << (instance & 31u))) != 0u;
    }
    if ((flags & 1u) == 0u) return false;
    Words mips = Words(uvec2(tests.words[2], tests.words[3]));
    Words levels = Words(uvec2(tests.words[4], tests.words[5]));
    uint first = entries.words[instance * 8u + 2u], count = entries.words[instance * 8u + 3u];
    for (uint binding = 0u; binding < count; ++binding) {
        uint selector = mips.words[(first + binding) * 2u], level = mips.words[(first + binding) * 2u + 1u];
        if (selector >= tests.words[12] || levels.words[selector] != level) return false;
    }
    if ((flags & 2u) != 0u && tests.words[13] != 0u) {
        Words planes = Words(uvec2(tests.words[6], tests.words[7]));
        if (((planes.words[scene >> 2u] >> ((scene & 3u) * 8u)) & 255u) == 0u) return false;
    }
    if ((flags & 4u) != 0u) {
        if (tests.words[14] != 0u) {
            // The items' results: its chain of branches, innermost first.
            Words results = Words(uvec2(tests.words[22], tests.words[23]));
            Words parents = Words(uvec2(tests.words[30], tests.words[31]));
            for (uint branch = entries.words[instance * 8u + 5u]; branch != ~0u; branch = parents.words[branch]) {
                if (results.words[branch] != 0u) return false;
            }
        } else {
            Words branches = Words(uvec2(tests.words[8], tests.words[9]));
            if (((branches.words[scene >> 2u] >> ((scene & 3u) * 8u)) & 255u) != 0u) return false;
        }
    }
    if ((flags & 16u) != 0u) {
        Words results = Words(uvec2(tests.words[22], tests.words[23]));
        if (results.words[entries.words[instance * 8u + 4u]] != 0u) return false;
    }
    // A fence: its deformed box (word 6: its fence).
    if ((flags & 32u) != 0u && FenceOutside(tests, entries.words[instance * 8u + 6u])) return false;
    return true;
}
bool InBox(uint instance) {
    Vectors boxes = Vectors(uvec2(params[6], params[7]));
    vec4 center = boxes.vectors[instance * 2u];
    if (center.w == 0.0) return true;
    vec3 half_ = boxes.vectors[instance * 2u + 1u].xyz;
    float margin = uintBitsToFloat(params[11]);
    for (uint plane = 0u; plane < 6u; ++plane) {
        vec4 p = vec4(uintBitsToFloat(params[16u + plane * 4u]), uintBitsToFloat(params[17u + plane * 4u]),
                      uintBitsToFloat(params[18u + plane * 4u]), uintBitsToFloat(params[19u + plane * 4u]));
        // As the CPU's test (Renderer's outsideFrustumPlanes, glm::dot without
        // contraction): ((x + y) + z), then + w, then + the extent.
        precise float side = (p.x * center.x + p.y * center.y) + p.z * center.z;
        precise float extent = (abs(p.x) * half_.x + abs(p.y) * half_.y) + abs(p.z) * half_.z;
        precise float distance = (side + p.w) + extent;
        if (distance < -margin) return false;
    }
    return true;
}
bool Inside(uint instance) {
    bool tested;
    if (params[40] != 0u || params[41] != 0u) {
        tested = Tested(instance);
    } else {
        Words bits = Words(uvec2(params[8], params[9]));
        tested = (bits.words[instance >> 5u] & (1u << (instance & 31u))) != 0u;
    }
    bool inside = tested && InBox(instance);
    // Checks (params 42-43): per master entry, 1 | tested 2 | inside 4.
    if (params[42] != 0u || params[43] != 0u) {
        Words check = Words(uvec2(params[42], params[43]));
        check.words[instance] = 1u | (tested ? 2u : 0u) | (inside ? 4u : 0u);
    }
    return inside;
}
// The instance's per-frame record words (see Renderer's
// evaluateInstanceDynamics): from the frame's tables by key, or computed as
// the CPU computes them (binary32, the same operations in the same order).
// Frame values: camera (vec4), cloud basis (12), cloud phases (2: none, coast
// road), table bases (words: requirements: visual projection 16 + fog plane
// 4 + projection with its depth 16 + unused 1; animation 2; far 1; cloud uv
// 6), view pose (12, from word 22), fog inverse range and end, the
// animated sub-visuals' table base (word 36: per key, the frame's vertex
// offset and blend weight), the window's eye (37-39: the specular and
// terrain eyes' camera). Program
// table (12 words): record byte
// offsets of the visual projection, fog plane, cloud uv rows (and their
// stride), animation, cloud phase, slot eye, tree-mip max Z, sub-visual
// weight, specular eye, terrain uv rows (and their stride) (~0: none).
float FrameFloat(Words frame, uint word) { return uintBitsToFloat(frame.words[word]); }
float DrawFloat(Words draws, uint draw, uint word) { return uintBitsToFloat(draws.words[draw * DrawWords + word]); }
void Put(Words records, uint base, uint byteOffset, float value) {
    records.words[base + byteOffset / 4u] = floatBitsToUint(value);
}
void Compose(in float a[12], in float b[12], out float r[12]) {
    precise float t0 = (b[0] * a[0] + a[3] * b[1]) + a[6] * b[2];
    precise float t1 = (b[0] * a[1] + a[4] * b[1]) + a[7] * b[2];
    precise float t2 = (b[0] * a[2] + a[5] * b[1]) + a[8] * b[2];
    precise float t3 = (b[4] * a[3] + b[3] * a[0]) + b[5] * a[6];
    precise float t4 = (b[4] * a[4] + a[1] * b[3]) + b[5] * a[7];
    precise float t5 = (b[4] * a[5] + b[3] * a[2]) + b[5] * a[8];
    precise float t6 = (a[6] * b[8] + a[0] * b[6]) + a[3] * b[7];
    precise float t7 = (a[1] * b[6] + a[4] * b[7]) + b[8] * a[7];
    precise float t8 = (b[7] * a[5] + b[6] * a[2]) + b[8] * a[8];
    precise float t9 = ((a[10] * b[1] + a[9] * b[0]) + a[11] * b[2]) + b[9];
    precise float t10 = ((b[4] * a[10] + b[3] * a[9]) + b[5] * a[11]) + b[10];
    precise float t11 = ((b[7] * a[10] + a[9] * b[6]) + b[8] * a[11]) + b[11];
    r[0] = t0; r[1] = t1; r[2] = t2; r[3] = t3; r[4] = t4; r[5] = t5;
    r[6] = t6; r[7] = t7; r[8] = t8; r[9] = t9; r[10] = t10; r[11] = t11;
}
#ifdef RESIDENT_FP64
// NativeVisualTransform::Compose and Project as NativeFloat computes them
// (binary64 operations rounded to 24 bits like x87 PC24, then binary32):
// the same results as their binary32 path wherever it is taken.
double RoundMantissa(double value) {
    uvec2 bits = unpackDouble2x32(value);
    if ((bits.y & 0x7ff00000u) == 0x7ff00000u) return value;
    uint carry;
    bits.x = uaddCarry(bits.x, 0x0fffffffu + ((bits.x >> 29u) & 1u), carry);
    bits.y += carry;
    bits.x &= ~0x1fffffffu;
    return packDouble2x32(bits);
}
double Mul(float a, float b) {
    precise double p = double(a) * double(b);
    return RoundMantissa(p);
}
double Sum(double a, double b) {
    precise double s = a + b;
    return RoundMantissa(s);
}
void ComposePose(in float local[12], in float parent[12], out float r[12]) {
    for (uint row = 0u; row < 3u; ++row) {
        for (uint column = 0u; column < 3u; ++column) {
            r[row * 3u + column] = float(Sum(Sum(Mul(parent[row * 3u], local[column]),
                                                 Mul(parent[row * 3u + 1u], local[3u + column])),
                                             Mul(parent[row * 3u + 2u], local[6u + column])));
        }
        r[9u + row] = float(Sum(Sum(Sum(Mul(parent[row * 3u + 1u], local[10]), Mul(parent[row * 3u], local[9])),
                                    Mul(parent[row * 3u + 2u], local[11])),
                                double(parent[9u + row])));
    }
}
void Project(in float mv[12], in float projection[16], out float r[16]) {
    float visual[16] = float[16](mv[0], mv[1], mv[2], mv[9], mv[3], mv[4], mv[5], mv[10],
                                 mv[6], mv[7], mv[8], mv[11], 0.0, 0.0, 0.0, 1.0);
    for (uint row = 0u; row < 4u; ++row) {
        for (uint column = 0u; column < 4u; ++column) {
            r[row * 4u + column] = float(Sum(Sum(Sum(Mul(projection[row * 4u], visual[column]),
                                                     Mul(projection[row * 4u + 1u], visual[4u + column])),
                                                 Mul(projection[row * 4u + 2u], visual[8u + column])),
                                             Mul(projection[row * 4u + 3u], visual[12u + column])));
        }
    }
}
// NativeShaderTransform::Transform of the camera by the pose at word
// `first` of `poses`, with its translation.
vec3 EyeIn(Words poses, uint first, vec3 camera) {
    float p[12];
    for (uint k = 0u; k < 12u; ++k) p[k] = uintBitsToFloat(poses.words[first + k]);
    vec3 eye;
    for (uint row = 0u; row < 3u; ++row) {
        eye[row] = float(Sum(Sum(Sum(Mul(p[row * 3u], camera.x), Mul(p[row * 3u + 1u], camera.y)),
                                 Mul(p[row * 3u + 2u], camera.z)),
                             double(p[9u + row])));
    }
    return eye;
}
#endif
// A run's constant block's values of its key (params 56-57: per key, 72
// words: values set, camera, water reflection and refraction rows, view
// projection, tunnel eye, VDep view projection; see Renderer), at the
// block offsets of the program table's words 12-19 (camera, reflection and
// its stride, refraction and its stride, view projection, tunnel eye, VDep
// view projection): those the block holds whole.
void CopyWords(Words block, uint bytes, uint offset, Words from, uint at, uint words) {
    if (offset == ~0u || offset + 4u * words > bytes) return;
    for (uint k = 0u; k < words; ++k) block.words[offset / 4u + k] = from.words[at + k];
}
void WriteBlock(Words block, uint bytes, uint key, uint table) {
    Words keys = Words(uvec2(params[56], params[57]));
    Words programs = Words(uvec2(params[14], params[15]));
    uint at = key * 72u, set = keys.words[at], t = table * 32u;
    if ((set & 8u) != 0u) CopyWords(block, bytes, programs.words[t + 12u], keys, at + 4u, 3u);
    for (uint row = 0u; row < 3u; ++row) {
        uint reflection = programs.words[t + 13u], refraction = programs.words[t + 15u];
        if ((set & 65536u) != 0u && reflection != ~0u) {
            CopyWords(block, bytes, reflection + row * programs.words[t + 14u], keys, at + 8u + 4u * row, 4u);
        }
        if ((set & 131072u) != 0u && refraction != ~0u) {
            CopyWords(block, bytes, refraction + row * programs.words[t + 16u], keys, at + 20u + 4u * row, 4u);
        }
    }
    if ((set & 1u) != 0u) CopyWords(block, bytes, programs.words[t + 17u], keys, at + 32u, 16u);
    if ((set & 8192u) != 0u) CopyWords(block, bytes, programs.words[t + 18u], keys, at + 48u, 3u);
    if ((set & 16u) != 0u) CopyWords(block, bytes, programs.words[t + 19u], keys, at + 52u, 16u);
}
void WriteValues(Words draws, uint draw, Words records, uint base, uint table) {
    Words frame = Words(uvec2(params[12], params[13]));
    Words programs = Words(uvec2(params[14], params[15]));
    uint at = draw * DrawWords;
    uint offsets[12];
    for (uint k = 0u; k < 12u; ++k) offsets[k] = programs.words[table * 32u + k];
    // Only the values the instance sets (word 52: WorldDynamicValues' set):
    // visual projection, fog plane, cloud uv rows, (stride), animation,
    // cloud phase, slot eye, tree-mip max Z, sub-visual weight, specular
    // eye, terrain uv rows, (stride).
    uint set = draws.words[at + 52u];
    const uint bits[12] = uint[12](2u, 4u, 512u, 0u, 64u, 32u, 128u, 256u, 524288u, 16384u, 1024u, 0u);
    for (uint k = 0u; k < 12u; ++k) {
        if (k != 3u && k != 11u && (set & bits[k]) == 0u) offsets[k] = ~0u;
    }
    uint requirementsBase = frame.words[18] + draws.words[at + 5u] * 37u;
    if ((draws.words[at + 4u] & 2u) != 0u) {
#ifdef RESIDENT_FP64
        // Its model-view: the camera's pose, composed with each pose of its
        // chain (words 10-11, count in flags' bits 8 on); visual projection
        // = Project(model-view, projection with the requirements' depth),
        // stored transposed (as NativeVisualClipMatrix's glm matrix); the
        // fog plane from its row 4.
        Words chain = Words(uvec2(draws.words[at + 10u], draws.words[at + 11u]));
        uint count = draws.words[at + 4u] >> 8u;
        float pose[12], local[12], next[12], projection[16], native[16];
        for (uint k = 0u; k < 12u; ++k) pose[k] = FrameFloat(frame, 22u + k);
        for (uint link = 0u; link < count; ++link) {
            for (uint k = 0u; k < 12u; ++k) local[k] = uintBitsToFloat(chain.words[link * 12u + k]);
            ComposePose(local, pose, next);
            pose = next;
        }
        for (uint k = 0u; k < 16u; ++k) projection[k] = FrameFloat(frame, requirementsBase + 20u + k);
        Project(pose, projection, native);
        if (offsets[0] != ~0u) {
            for (uint column = 0u; column < 4u; ++column) {
                for (uint row = 0u; row < 4u; ++row) Put(records, base, offsets[0] + 4u * (column * 4u + row), native[row * 4u + column]);
            }
        }
        if (offsets[1] != ~0u) {
            float inverseRange = FrameFloat(frame, 34u), end = FrameFloat(frame, 35u);
            precise float x = -inverseRange * native[12];
            precise float y = -inverseRange * native[13];
            precise float z = -inverseRange * native[14];
            precise float d = end - native[15];
            precise float w = inverseRange * d;
            Put(records, base, offsets[1], x);
            Put(records, base, offsets[1] + 4u, y);
            Put(records, base, offsets[1] + 8u, z);
            Put(records, base, offsets[1] + 12u, w);
        }
#endif
    } else {
        if (offsets[0] != ~0u) {
            for (uint k = 0u; k < 16u; ++k) records.words[base + offsets[0] / 4u + k] = frame.words[requirementsBase + k];
        }
        if (offsets[1] != ~0u) {
            for (uint k = 0u; k < 4u; ++k) records.words[base + offsets[1] / 4u + k] = frame.words[requirementsBase + 16u + k];
        }
    }
    if (offsets[2] != ~0u) {
        float world[12];
        for (uint k = 0u; k < 12u; ++k) world[k] = DrawFloat(draws, draw, 28u + k);
        float basis[12];
        for (uint k = 0u; k < 12u; ++k) basis[k] = FrameFloat(frame, 4u + k);
        uint uv = frame.words[21] + draws.words[at + 9u] * 6u;
        float transform[12] = float[12](FrameFloat(frame, uv), FrameFloat(frame, uv + 1u), 0.0,
                                        FrameFloat(frame, uv + 2u), FrameFloat(frame, uv + 3u), 0.0,
                                        0.0, 0.0, 1.0, FrameFloat(frame, uv + 4u), FrameFloat(frame, uv + 5u), 0.0);
        float generated[12];
        Compose(world, basis, generated);
        float result[12];
        Compose(generated, transform, result);
        uint rows = offsets[2], stride = offsets[3];
        Put(records, base, rows, result[0]);
        Put(records, base, rows + 4u, result[1]);
        Put(records, base, rows + 8u, result[2]);
        Put(records, base, rows + 12u, result[9]);
        Put(records, base, rows + stride, result[3]);
        Put(records, base, rows + stride + 4u, result[4]);
        Put(records, base, rows + stride + 8u, result[5]);
        Put(records, base, rows + stride + 12u, result[10]);
    }
    if (offsets[4] != ~0u) {
        uint animation = frame.words[19] + draws.words[at + 6u] * 2u;
        records.words[base + offsets[4] / 4u] = frame.words[animation];
        records.words[base + offsets[4] / 4u + 1u] = frame.words[animation + 1u];
    }
    if (offsets[5] != ~0u) records.words[base + offsets[5] / 4u] = frame.words[16u + min(draws.words[at + 8u], 1u)];
    if (offsets[6] != ~0u) {
        // glm's mat4 * vec4: (m0 x + m1 y) + (m2 z + m3 w), w = 1.
        vec4 m0 = vec4(DrawFloat(draws, draw, 12u), DrawFloat(draws, draw, 13u), DrawFloat(draws, draw, 14u), DrawFloat(draws, draw, 15u));
        vec4 m1 = vec4(DrawFloat(draws, draw, 16u), DrawFloat(draws, draw, 17u), DrawFloat(draws, draw, 18u), DrawFloat(draws, draw, 19u));
        vec4 m2 = vec4(DrawFloat(draws, draw, 20u), DrawFloat(draws, draw, 21u), DrawFloat(draws, draw, 22u), DrawFloat(draws, draw, 23u));
        vec4 m3 = vec4(DrawFloat(draws, draw, 24u), DrawFloat(draws, draw, 25u), DrawFloat(draws, draw, 26u), DrawFloat(draws, draw, 27u));
        vec3 eye = vec3(FrameFloat(frame, 0u), FrameFloat(frame, 1u), FrameFloat(frame, 2u));
        precise vec4 mul0 = m0 * eye.x;
        precise vec4 mul1 = m1 * eye.y;
        precise vec4 add0 = mul0 + mul1;
        precise vec4 mul2 = m2 * eye.z;
        precise vec4 mul3 = m3 * 1.0;
        precise vec4 add1 = mul2 + mul3;
        precise vec4 slot = add0 + add1;
        Put(records, base, offsets[6], slot.x);
        Put(records, base, offsets[6] + 4u, slot.y);
        Put(records, base, offsets[6] + 8u, slot.z);
    }
    if (offsets[7] != ~0u) records.words[base + offsets[7] / 4u] = frame.words[frame.words[20] + draws.words[at + 7u]];
#ifdef RESIDENT_FP64
    if (offsets[9] != ~0u || offsets[10] != ~0u) {
        // The specular and terrain eyes: the camera in the instance's
        // inverse poses (words 40-41: specular pose, terrain pose (12 words
        // each), terrain layers (count, bit 8 + layer: rebased), per layer
        // its rows' words x, y, z, w of each). The rows but for their
        // translations, and the specular light, are the recording's.
        Words poses = Words(uvec2(draws.words[at + 40u], draws.words[at + 41u]));
        vec3 camera = vec3(FrameFloat(frame, 37u), FrameFloat(frame, 38u), FrameFloat(frame, 39u));
        if (offsets[9] != ~0u) {
            vec3 eye = EyeIn(poses, 0u, camera);
            Put(records, base, offsets[9], eye.x);
            Put(records, base, offsets[9] + 4u, eye.y);
            Put(records, base, offsets[9] + 8u, eye.z);
        }
        if (offsets[10] != ~0u) {
            // NativeTerrainUvRows' rebase: the translations less the floor
            // of the eye's coordinates.
            vec3 eye = EyeIn(poses, 12u, camera);
            uint layers = poses.words[24];
            uint rows = offsets[10], stride = offsets[11];
            for (uint layer = 0u; layer < (layers & 255u); ++layer) {
                float r[8];
                for (uint k = 0u; k < 8u; ++k) r[k] = uintBitsToFloat(poses.words[25u + layer * 8u + k]);
                float tu = r[3], tv = r[7];
                if ((layers & (256u << layer)) != 0u) {
                    precise float u = ((r[0] * eye.x + r[1] * eye.y) + r[2] * eye.z) + r[3];
                    precise float v = ((r[4] * eye.x + r[5] * eye.y) + r[6] * eye.z) + r[7];
                    precise float du = r[3] - floor(u);
                    precise float dv = r[7] - floor(v);
                    tu = du;
                    tv = dv;
                }
                Put(records, base, rows + 2u * layer * stride + 12u, tu);
                Put(records, base, rows + (2u * layer + 1u) * stride + 12u, tv);
            }
        }
    }
#endif
    // An animated sub-visual's blend weight (its key: word 53).
    if (offsets[8] != ~0u) records.words[base + offsets[8] / 4u] = frame.words[frame.words[36] + draws.words[at + 53u] * 2u + 1u];
}
#ifdef RESIDENT_ITEMS
#ifdef RESIDENT_FP64
// NativeCloudVisibility::Transform and Intersects as NativeFloat computes
// them (see ComposePose).
float Sum32(float a, float b) { return float(Sum(double(a), double(b))); }
float Mul32(float a, float b) { return float(Mul(a, b)); }
#endif
// Binary32 operations that round as NativeFloat's (x87 PC24) do: while no
// operand or result is subnormal or infinite (the GPU may flush
// subnormals), else `bad` (then the binary64 way).
bool Unusual(float value) {
    uint bits = floatBitsToUint(value) & 0x7fffffffu;
    return (bits >= 0x7f800000u) || (bits != 0u && bits < 0x00800000u);
}
float FMul(float a, float b, inout bool bad) {
    precise float p = a * b;
    uint pa = floatBitsToUint(a) & 0x7fffffffu, pb = floatBitsToUint(b) & 0x7fffffffu;
    uint pp = floatBitsToUint(p) & 0x7fffffffu;
    bad = bad || Unusual(a) || Unusual(b) || pp >= 0x7f800000u || (pp < 0x00800000u && pa != 0u && pb != 0u);
    return p;
}
float FAdd(float a, float b, inout bool bad) {
    precise float s = a + b;
    uint pa = floatBitsToUint(a) & 0x7fffffffu, pb = floatBitsToUint(b) & 0x7fffffffu;
    uint ps = floatBitsToUint(s) & 0x7fffffffu;
    // (A sum is zero exactly when a = -b; else below the normal range it is
    // subnormal or flushed.)
    bad = bad || Unusual(a) || Unusual(b) || ps >= 0x7f800000u || (ps < 0x00800000u && pa != pb);
    return s;
}
// A high-MIP test item (see main): rejected; `bad` when the binary32 way
// may differ.
bool ItemFast(Words items, Words poses, Words frame, Words tests, uint item, out bool bad) {
    bad = false;
    float pose[12], next[12], box[6], v[6];
    for (uint k = 0u; k < 12u; ++k) pose[k] = FrameFloat(frame, 22u + k);
    uint first = items.words[item * 8u], count = items.words[item * 8u + 1u];
    for (uint link = 0u; link < count; ++link) {
        float l[12];
        for (uint k = 0u; k < 12u; ++k) l[k] = uintBitsToFloat(poses.words[(first + link) * 12u + k]);
        for (uint row = 0u; row < 3u; ++row) {
            for (uint column = 0u; column < 3u; ++column) {
                next[row * 3u + column] = FAdd(FAdd(FMul(pose[row * 3u], l[column], bad),
                                                    FMul(pose[row * 3u + 1u], l[3u + column], bad), bad),
                                               FMul(pose[row * 3u + 2u], l[6u + column], bad), bad);
            }
            next[9u + row] = FAdd(FAdd(FAdd(FMul(pose[row * 3u + 1u], l[10], bad), FMul(pose[row * 3u], l[9], bad), bad),
                                       FMul(pose[row * 3u + 2u], l[11], bad), bad),
                                  pose[9u + row], bad);
        }
        pose = next;
    }
    for (uint k = 0u; k < 6u; ++k) box[k] = uintBitsToFloat(items.words[item * 8u + 2u + k]);
    for (uint k = 0u; k < 6u; ++k) v[k] = uintBitsToFloat(tests.words[24u + k]);
    float b[6];
    b[0] = FAdd(FAdd(FAdd(FMul(pose[1], box[1], bad), FMul(pose[0], box[0], bad), bad), FMul(pose[2], box[2], bad), bad), pose[9], bad);
    b[1] = FAdd(FAdd(FAdd(FMul(pose[3], box[0], bad), FMul(pose[4], box[1], bad), bad), FMul(pose[5], box[2], bad), bad), pose[10], bad);
    b[2] = FAdd(FAdd(FAdd(FMul(pose[6], box[0], bad), FMul(pose[7], box[1], bad), bad), FMul(pose[8], box[2], bad), bad), pose[11], bad);
    for (uint axis = 0u; axis < 3u; ++axis) {
        b[axis + 3u] = FAdd(FAdd(FMul(abs(pose[axis * 3u + 1u]), box[4], bad), FMul(abs(pose[axis * 3u]), box[3], bad), bad),
                            FMul(abs(pose[axis * 3u + 2u]), box[5], bad), bad);
    }
    float maximumZ = FAdd(b[5], b[2], bad);
    float minimumZ = FAdd(b[2], -b[5], bad);
    bool s0 = (floatBitsToUint(v[0]) >> 31u) != 0u, s1 = (floatBitsToUint(v[1]) >> 31u) != 0u;
    bool s3 = (floatBitsToUint(v[3]) >> 31u) != 0u, s4 = (floatBitsToUint(v[4]) >> 31u) != 0u;
    float left = FMul(s0 ? maximumZ : minimumZ, v[0], bad);
    float bottom = FMul(s1 ? maximumZ : minimumZ, v[1], bad);
    float right = FMul(s3 ? minimumZ : maximumZ, v[3], bad);
    float top = FMul(s4 ? minimumZ : maximumZ, v[4], bad);
    float minimumX = FAdd(b[0], -b[3], bad);
    float minimumY = FAdd(b[1], -b[4], bad);
    float maximumX = FAdd(b[0], b[3], bad);
    float maximumY = FAdd(b[4], b[1], bad);
    bool inside = !(v[2] > maximumZ) && !(v[5] < minimumZ) && minimumX <= right && maximumX >= left &&
            minimumY <= top && maximumY >= bottom;
    return !inside;
}
#ifdef RESIDENT_FP64
bool ItemExact(Words items, Words poses, Words frame, Words tests, uint item) {
    float pose[12], local[12], next[12], box[6], v[6];
    for (uint k = 0u; k < 12u; ++k) pose[k] = FrameFloat(frame, 22u + k);
    uint first = items.words[item * 8u], count = items.words[item * 8u + 1u];
    for (uint link = 0u; link < count; ++link) {
        for (uint k = 0u; k < 12u; ++k) local[k] = uintBitsToFloat(poses.words[(first + link) * 12u + k]);
        ComposePose(local, pose, next);
        pose = next;
    }
    for (uint k = 0u; k < 6u; ++k) box[k] = uintBitsToFloat(items.words[item * 8u + 2u + k]);
    for (uint k = 0u; k < 6u; ++k) v[k] = uintBitsToFloat(tests.words[24u + k]);
    // Transform: the center (NativeRenderTransformPoint), the half extents.
    float b[6];
    b[0] = float(Sum(Sum(Sum(Mul(pose[1], box[1]), Mul(pose[0], box[0])), Mul(pose[2], box[2])), double(pose[9])));
    b[1] = float(Sum(Sum(Sum(Mul(pose[3], box[0]), Mul(pose[4], box[1])), Mul(pose[5], box[2])), double(pose[10])));
    b[2] = float(Sum(Sum(Sum(Mul(pose[6], box[0]), Mul(pose[7], box[1])), Mul(pose[8], box[2])), double(pose[11])));
    for (uint axis = 0u; axis < 3u; ++axis) {
        b[axis + 3u] = float(Sum(Sum(Mul(abs(pose[axis * 3u + 1u]), box[4]), Mul(abs(pose[axis * 3u]), box[3])),
                                 Mul(abs(pose[axis * 3u + 2u]), box[5])));
    }
    // Intersects (perspective, far tested).
    float maximumZ = Sum32(b[5], b[2]);
    float minimumZ = Sum32(b[2], -b[5]);
    bool s0 = (floatBitsToUint(v[0]) >> 31u) != 0u, s1 = (floatBitsToUint(v[1]) >> 31u) != 0u;
    bool s3 = (floatBitsToUint(v[3]) >> 31u) != 0u, s4 = (floatBitsToUint(v[4]) >> 31u) != 0u;
    float left = Mul32(s0 ? maximumZ : minimumZ, v[0]);
    float bottom = Mul32(s1 ? maximumZ : minimumZ, v[1]);
    float right = Mul32(s3 ? minimumZ : maximumZ, v[3]);
    float top = Mul32(s4 ? minimumZ : maximumZ, v[4]);
    float minimumX = Sum32(b[0], -b[3]);
    float minimumY = Sum32(b[1], -b[4]);
    float maximumX = Sum32(b[0], b[3]);
    float maximumY = Sum32(b[4], b[1]);
    bool inside = !(v[2] > maximumZ) && !(v[5] < minimumZ) && minimumX <= right && maximumX >= left &&
            minimumY <= top && maximumY >= bottom;
    return !inside;
}
#endif
// The high-MIP tests' items, one per invocation: an item's box through the
// camera's pose composed with its poses, tested against the camera's
// frustum (RenderTree); results 1 when rejected. Binary32 where that
// rounds as NativeFloat, else binary64. Tests' header words: 16 item
// count, 18 items (8 words: first pose, count, box), 20 poses, 22
// results, 24 frustum (left, bottom, near, right, top, far).
void main() {
#ifdef RESIDENT_FP64
    Words tests = Words(uvec2(params[40], params[41]));
    uint item = gl_WorkGroupID.x * 64u + gl_LocalInvocationID.x;
    if (item >= tests.words[16]) return;
    Words items = Words(uvec2(tests.words[18], tests.words[19]));
    Words poses = Words(uvec2(tests.words[20], tests.words[21]));
    Words results = Words(uvec2(tests.words[22], tests.words[23]));
    Words frame = Words(uvec2(params[12], params[13]));
    bool bad;
    bool rejected = ItemFast(items, poses, frame, tests, item, bad);
    if (bad) rejected = ItemExact(items, poses, frame, tests, item);
    results.words[item] = rejected ? 1u : 0u;
#endif
}
#elif defined(RESIDENT_PATCH)
// The bytes the CPU wrote into device arenas, before the commands: per
// patch (params 52-53, count 54; 8 words each: destination and source
// addresses, words), a workgroup copies its words.
void main() {
    uint entry = gl_WorkGroupID.y * gl_NumWorkGroups.x + gl_WorkGroupID.x;
    if (entry >= params[54]) return;
    Words list = Words(uvec2(params[52], params[53]));
    Words to = Words(uvec2(list.words[entry * 8u], list.words[entry * 8u + 1u]));
    Words from = Words(uvec2(list.words[entry * 8u + 2u], list.words[entry * 8u + 3u]));
    uint words = list.words[entry * 8u + 4u];
    for (uint word = gl_LocalInvocationID.x; word < words; word += 64u) to.words[word] = from.words[word];
}
#else
void main() {
    uint lane = gl_LocalInvocationID.x;
    uint run = gl_WorkGroupID.y * gl_NumWorkGroups.x + gl_WorkGroupID.x;
    if (run >= params[3]) return;
    Words runs = Words(uvec2(params[4], params[5]));
    Words commands = Words(uvec2(runs.words[run * 20u], runs.words[run * 20u + 1u]));
    Words draws = Words(uvec2(runs.words[run * 20u + 2u], runs.words[run * 20u + 3u]));
    uint count = runs.words[run * 20u + 4u], flags = runs.words[run * 20u + 5u];
    Words records = Words(uvec2(runs.words[run * 20u + 6u], runs.words[run * 20u + 7u]));
    uint recordWords = runs.words[run * 20u + 8u], programTable = runs.words[run * 20u + 9u];
    bool indexed = (flags & 1u) != 0u, inSet = (flags & 2u) != 0u;
    uint stride = indexed ? 5u : 4u;
    for (uint draw = lane; draw < count; draw += 64u) commands.words[draw * stride + 1u] = 0u;
    uvec2 counted = uvec2(runs.words[run * 20u + 10u], runs.words[run * 20u + 11u]);
    if (!inSet) {
        // (Drawn by a bundle all the same: no instances.)
        if (lane == 0u && counted != uvec2(0u)) Words(counted).words[0] = 0u;
        for (uint draw = lane; draw < count; draw += 64u) {
            if (Inside(draws.words[draw * DrawWords])) atomicAdd(params[10], 1u);
        }
        return;
    }
    // Its block (run words 12-17: address, key, bytes, written words'
    // bits): the window's start values but for the words its draws wrote
    // (program table words 24-28: start values, refresh list and count),
    // then its key's values.
    uvec2 blockAddress = uvec2(runs.words[run * 20u + 12u], runs.words[run * 20u + 13u]);
    if (blockAddress != uvec2(0u)) {
        Words block = Words(blockAddress);
        uint blockKey = runs.words[run * 20u + 14u], bytes = runs.words[run * 20u + 15u];
        Words written = Words(uvec2(runs.words[run * 20u + 16u], runs.words[run * 20u + 17u]));
        Words programs = Words(uvec2(params[14], params[15]));
        uint t = programTable * 32u, refresh = programs.words[t + 28u];
        Words start = Words(uvec2(programs.words[t + 24u], programs.words[t + 25u]));
        Words list = Words(uvec2(programs.words[t + 26u], programs.words[t + 27u]));
        for (uint at = lane; at < refresh; at += 64u) {
            uint word = list.words[at];
            if (4u * word + 4u > bytes || (written.words[word >> 5u] & (1u << (word & 31u))) != 0u) continue;
            block.words[word] = start.words[word];
        }
        if (lane == 0u && blockKey != ~0u) WriteBlock(block, bytes, blockKey, programTable);
    }
    if (lane == 0u) visibleLast = 0u;
    memoryBarrierBuffer();
    barrier();
    uint base = 0u;
    for (uint chunk = 0u; chunk < count; chunk += 64u) {
        uint draw = chunk + lane;
        bool visible = draw < count && Inside(draws.words[draw * DrawWords]);
        sums[lane] = visible ? 1u : 0u;
        barrier();
        // Folded into the previous command: the run's previous draw is
        // visible and draws the same elements (its record is the next).
        bool previousVisible = lane == 0u ? visibleLast != 0u : sums[lane - 1u] != 0u;
        bool start = false;
        if (visible) {
            uint at = draw * DrawWords;
            // (Animated sub-visuals' offsets follow the frame: not folded.)
            start = draw == 0u || !previousVisible || (draws.words[at + 4u] & 16u) != 0u ||
                    (draws.words[at - DrawWords + 4u] & 16u) != 0u ||
                    draws.words[at + 1u] != draws.words[at - DrawWords + 1u] ||
                    draws.words[at + 2u] != draws.words[at - DrawWords + 2u] ||
                    draws.words[at + 3u] != draws.words[at - DrawWords + 3u];
        }
        barrier();
        if (lane == 63u) visibleLast = visible ? 1u : 0u;
        sums[lane] = start ? 1u : 0u;
        barrier();
        for (uint offset = 1u; offset < 64u; offset <<= 1u) {
            uint value = lane >= offset ? sums[lane - offset] : 0u;
            barrier();
            sums[lane] += value;
            barrier();
        }
        if (visible) {
            uint command = base + sums[lane] - 1u;
            uint at = command * stride;
            if (start) {
                commands.words[at] = draws.words[draw * DrawWords + 1u];
                commands.words[at + 2u] = draws.words[draw * DrawWords + 2u];
                if (indexed) {
                    commands.words[at + 3u] = draws.words[draw * DrawWords + 3u];
                    if ((draws.words[draw * DrawWords + 4u] & 16u) != 0u) {
                        // Its frame's: frame 0's (word 54) plus the key's.
                        Words frame = Words(uvec2(params[12], params[13]));
                        commands.words[at + 3u] = uint(int(draws.words[draw * DrawWords + 54u]) +
                                                       int(frame.words[frame.words[36] + draws.words[draw * DrawWords + 53u] * 2u]));
                    }
                    commands.words[at + 4u] = draw;
                } else {
                    commands.words[at + 3u] = draw;
                }
            }
            atomicAdd(commands.words[at + 1u], 1u);
            if ((draws.words[draw * DrawWords + 4u] & 1u) != 0u) WriteValues(draws, draw, records, draw * recordWords, programTable);
        }
        base += sums[63];
        barrier();
    }
    // Counted draws walk only the commands written.
    if (lane == 0u && counted != uvec2(0u)) Words(counted).words[0] = base;
}
#endif
)glsl";

constexpr std::uint32_t ParamsWords = 64u;
// Bytes per patch at most (a workgroup's), and per upload in the frame's
// own memory (larger ones get staging of their own).
constexpr VkDeviceSize PatchBytes = 64u * 1024u, FrameUploadBytes = 1u << 20u;

}  // namespace

ResidentCommands::ResidentCommands(Gpu &gpu) : gpu_(gpu) {
    ProgramSources sources;
    sources.name = "resident commands";
    // (Model-view poses need binary64: see ComposePose.)
    sources.compute = ResidentCommandsSource;
    if (gpu.GetDevice().Capabilities().shaderFloat64) {
        sources.compute.insert(sources.compute.find('\n') + 1u, "#define RESIDENT_FP64 1\n");
    }
    std::string error;
    program_ = Program::Build(gpu.GetDevice(), sources, &error);
    if (!program_) throw std::runtime_error("resident commands: " + error);
    if (gpu.GetDevice().Capabilities().shaderFloat64) {
        sources.name = "resident items";
        sources.compute.insert(sources.compute.find('\n') + 1u, "#define RESIDENT_ITEMS 1\n");
        items_ = Program::Build(gpu.GetDevice(), sources, &error);
        if (!items_) throw std::runtime_error("resident items: " + error);
    }
    {
        ProgramSources patch = sources;
        patch.name = "resident patches";
        patch.compute = ResidentCommandsSource;
        patch.compute.insert(patch.compute.find('\n') + 1u, "#define RESIDENT_PATCH 1\n");
        patch_ = Program::Build(gpu.GetDevice(), patch, &error);
        if (!patch_) throw std::runtime_error("resident patches: " + error);
    }
    values_ = std::make_unique<DrawState>(gpu);
    for (BufferId &params : params_) {
        params = gpu.CreateBuffer(ParamsWords * 4u,
                                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                                  MemoryUse::Upload);
        std::memset(gpu.Buf(params).buffer.Mapped(), 0, ParamsWords * 4u);
    }
}

ResidentCommands::~ResidentCommands() {
    for (BufferId params : params_) gpu_.DestroyBuffer(params);
}

const std::uint32_t *ResidentCommands::Checks(std::uint32_t slot, std::size_t words) const {
    if (!checks_[slot] || checkWords_[slot] < words) return nullptr;
    checks_[slot]->Invalidate();
    return reinterpret_cast<const std::uint32_t *>(checks_[slot]->Mapped());
}

std::uint64_t ResidentCommands::FrameNumber() const {
    const Frame *frame = gpu_.Vulkan().Current();
    return frame != nullptr ? frame->Number() : 0u;
}

VkDeviceAddress ResidentCommands::Address(VkBuffer buffer, VkDeviceSize offset) const {
    VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    info.buffer = buffer;
    return vkGetBufferDeviceAddress(gpu_.GetDevice().Handle(), &info) + offset;
}

void ResidentCommands::Reserve() {
    const std::uint64_t frame = FrameNumber();
    if (reservedFrame_ == frame) return;
    reservedFrame_ = frame;
    const auto slot = static_cast<std::uint32_t>(frame % FramesInFlight);
    auto *words = reinterpret_cast<std::uint32_t *>(gpu_.Buf(params_[slot]).buffer.Mapped());
    // The slot's last frame is done: its count of missing draws holds.
    missing_ = words[3] != 0u ? words[10] : missing_;
    // Nothing to do until Write says otherwise.
    words[0] = 0u;
    words[1] = 1u;
    words[2] = 1u;
    words[3] = 0u;
    words[10] = 0u;
    words[44] = 0u;
    words[45] = 1u;
    words[46] = 1u;
    words[48] = 0u;
    words[49] = 1u;
    words[50] = 1u;
    words[54] = 0u;
    patches_.clear();
    RecordDispatches(slot);
}

bool ResidentCommands::Stale() const {
    return Reserved() && gpu_.Vulkan().Current()->PartsSubmitted() != reservedPart_;
}

void ResidentCommands::Refresh() {
    if (Stale()) RecordDispatches(static_cast<std::uint32_t>(FrameNumber() % FramesInFlight));
}

void ResidentCommands::RecordDispatches(std::uint32_t slot) {
    reservedPart_ = gpu_.Vulkan().Current()->PartsSubmitted();
    VkCommandBuffer commands = gpu_.Outside();
    VkMemoryBarrier before{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    before.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
    before.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT |
                                           VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0u, 1u, &before,
                         0u, nullptr, 0u, nullptr);
    {
        // The device arenas' patches first: everything after reads them.
        values_->UseProgram(patch_.get());
        for (std::uint32_t binding = 0u; binding < StorageBufferBindings; ++binding) {
            values_->StorageBuffer(binding, gpu_.Dummy());
        }
        values_->StorageBuffer(0u, params_[slot]);
        gpu_.DispatchIndirect(*patch_, *values_, gpu_.Handle(params_[slot]), 48u * 4u);
        VkMemoryBarrier patched{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        patched.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        patched.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_UNIFORM_READ_BIT |
                VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT |
                                     VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0u, 1u, &patched, 0u, nullptr, 0u, nullptr);
    }
    values_->UseProgram(program_.get());
    for (std::uint32_t binding = 0u; binding < StorageBufferBindings; ++binding) {
        values_->StorageBuffer(binding, gpu_.Dummy());
    }
    values_->StorageBuffer(0u, params_[slot]);
    if (items_) {
        // The high-MIP tests' items first (the commands read their results).
        values_->UseProgram(items_.get());
        for (std::uint32_t binding = 0u; binding < StorageBufferBindings; ++binding) {
            values_->StorageBuffer(binding, gpu_.Dummy());
        }
        values_->StorageBuffer(0u, params_[slot]);
        gpu_.DispatchIndirect(*items_, *values_, gpu_.Handle(params_[slot]), 44u * 4u);
        VkMemoryBarrier results{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        results.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        results.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u,
                             1u, &results, 0u, nullptr, 0u, nullptr);
        values_->UseProgram(program_.get());
        for (std::uint32_t binding = 0u; binding < StorageBufferBindings; ++binding) {
            values_->StorageBuffer(binding, gpu_.Dummy());
        }
        values_->StorageBuffer(0u, params_[slot]);
    }
    gpu_.DispatchIndirect(*program_, *values_, gpu_.Handle(params_[slot]), 0u);
    // The draws read what it wrote as indirect commands, storage (records)
    // and uniform buffers (blocks), in both shader stages.
    VkMemoryBarrier after{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    after.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    after.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT |
            VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                         0u, 1u, &after, 0u, nullptr, 0u, nullptr);
}

void ResidentCommands::Upload(Arena &arena) {
    if (!Reserved()) throw std::logic_error("ResidentCommands::Upload without Reserve this frame");
    arena.TakeWritten(written_);
    if (written_.empty()) return;
    VkDeviceSize bytes = 0u;
    for (const auto &range : written_) bytes += range.second;
    // The bytes in host memory: the frame's, or (large) staging of their
    // own, kept until the frame is done.
    std::byte *data = nullptr;
    VkDeviceAddress source = 0u;
    std::shared_ptr<Buffer> staging;
    if (bytes <= FrameUploadBytes) {
        const RingSpan span = gpu_.Vulkan().Current()->Data().Allocate(bytes, 16u);
        data = span.data;
        source = Address(span.buffer, span.offset);
    } else {
        staging = std::make_shared<Buffer>(gpu_.Vulkan().Memory(), bytes,
                                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                   VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                           MemoryUse::Staging);
        data = staging->Mapped();
        source = Address(staging->Handle(), 0u);
    }
    const VkDeviceAddress destination = Address(arena.Handle(), 0u);
    VkDeviceSize at = 0u;
    for (const auto &[offset, size] : written_) {
        std::memcpy(data + at, arena.Data() + offset, static_cast<std::size_t>(size));
        for (VkDeviceSize piece = 0u; piece < size; piece += PatchBytes) {
            const VkDeviceAddress to = destination + offset + piece, from = source + at + piece;
            const auto words = static_cast<std::uint32_t>(std::min(PatchBytes, size - piece) / 4u);
            patches_.insert(patches_.end(), {static_cast<std::uint32_t>(to), static_cast<std::uint32_t>(to >> 32u),
                                             static_cast<std::uint32_t>(from),
                                             static_cast<std::uint32_t>(from >> 32u), words, 0u, 0u, 0u});
        }
        at += size;
    }
    if (staging) {
        staging->Flush();
        gpu_.Vulkan().Retire([staging] {});
    }
}

void ResidentCommands::Write(const std::vector<Run> &runs, VkDeviceAddress boxes,
                             const std::vector<std::uint32_t> &visible,
                             const std::array<std::array<float, 4>, 6> &planes, float margin,
                             VkDeviceAddress frameValues, VkDeviceAddress programTables, VkDeviceAddress blockValues,
                             VkDeviceAddress tests,
                             std::size_t checkWords, std::uint32_t items) {
    if (!Reserved()) throw std::logic_error("ResidentCommands::Write without Reserve this frame");
    Frame &frame = *gpu_.Vulkan().Current();
    const RingSpan runSpan = frame.Data().Allocate(std::max<std::size_t>(runs.size(), 1u) * 80u, 16u);
    auto *runWords = reinterpret_cast<std::uint32_t *>(runSpan.data);
    for (std::size_t index = 0u; index < runs.size(); ++index) {
        const Run &run = runs[index];
        std::uint32_t *at = runWords + index * 20u;
        at[0] = static_cast<std::uint32_t>(run.commands);
        at[1] = static_cast<std::uint32_t>(run.commands >> 32u);
        at[2] = static_cast<std::uint32_t>(run.draws);
        at[3] = static_cast<std::uint32_t>(run.draws >> 32u);
        at[4] = run.drawCount;
        at[5] = (run.indexed ? 1u : 0u) | (run.inSet ? 2u : 0u);
        at[6] = static_cast<std::uint32_t>(run.records);
        at[7] = static_cast<std::uint32_t>(run.records >> 32u);
        at[8] = run.recordWords;
        at[9] = run.programTable;
        at[10] = static_cast<std::uint32_t>(run.count);
        at[11] = static_cast<std::uint32_t>(run.count >> 32u);
        at[12] = static_cast<std::uint32_t>(run.block);
        at[13] = static_cast<std::uint32_t>(run.block >> 32u);
        at[14] = run.blockKey;
        at[15] = run.blockBytes;
        at[16] = static_cast<std::uint32_t>(run.blockWritten);
        at[17] = static_cast<std::uint32_t>(run.blockWritten >> 32u);
        at[18] = at[19] = 0u;
    }
    const RingSpan bitSpan = frame.Data().Allocate(std::max<std::size_t>(visible.size(), 1u) * 4u, 16u);
    std::memcpy(bitSpan.data, visible.data(), visible.size() * 4u);
    const VkDeviceAddress runAddress = Address(runSpan.buffer, runSpan.offset);
    const VkDeviceAddress bitAddress = Address(bitSpan.buffer, bitSpan.offset);
    const auto slot = static_cast<std::uint32_t>(FrameNumber() % FramesInFlight);
    auto *words = reinterpret_cast<std::uint32_t *>(gpu_.Buf(params_[slot]).buffer.Mapped());
    if (Stale()) throw std::logic_error("ResidentCommands::Write after its dispatches ran (Refresh first)");
    if (!patches_.empty()) {
        const RingSpan list = frame.Data().Allocate(patches_.size() * 4u, 16u);
        std::memcpy(list.data, patches_.data(), patches_.size() * 4u);
        const VkDeviceAddress listAddress = Address(list.buffer, list.offset);
        const auto count = static_cast<std::uint32_t>(patches_.size() / 8u);
        words[48] = std::min<std::uint32_t>(count, 65535u);
        words[49] = (count + 65534u) / 65535u;
        words[52] = static_cast<std::uint32_t>(listAddress);
        words[53] = static_cast<std::uint32_t>(listAddress >> 32u);
        words[54] = count;
        patches_.clear();
    }
    const auto groups = static_cast<std::uint32_t>(runs.size());
    words[0] = std::min<std::uint32_t>(groups, 65535u);
    words[1] = (groups + 65534u) / 65535u;
    words[2] = 1u;
    words[3] = groups;
    words[4] = static_cast<std::uint32_t>(runAddress);
    words[5] = static_cast<std::uint32_t>(runAddress >> 32u);
    words[6] = static_cast<std::uint32_t>(boxes);
    words[7] = static_cast<std::uint32_t>(boxes >> 32u);
    words[8] = static_cast<std::uint32_t>(bitAddress);
    words[9] = static_cast<std::uint32_t>(bitAddress >> 32u);
    words[10] = 0u;
    std::memcpy(words + 11, &margin, 4u);
    words[12] = static_cast<std::uint32_t>(frameValues);
    words[13] = static_cast<std::uint32_t>(frameValues >> 32u);
    words[56] = static_cast<std::uint32_t>(blockValues);
    words[57] = static_cast<std::uint32_t>(blockValues >> 32u);
    words[14] = static_cast<std::uint32_t>(programTables);
    words[15] = static_cast<std::uint32_t>(programTables >> 32u);
    for (std::uint32_t plane = 0u; plane < 6u; ++plane) std::memcpy(words + 16u + plane * 4u, planes[plane].data(), 16u);
    words[40] = static_cast<std::uint32_t>(tests);
    words[41] = static_cast<std::uint32_t>(tests >> 32u);
    words[42] = words[43] = 0u;
    words[44] = items_ ? (items + 63u) / 64u : 0u;
    if (checkWords != 0u) {
        // (A slot's buffer is free again: its last frame is done.)
        if (!checks_[slot] || checkWords_[slot] < checkWords) {
            if (checks_[slot]) gpu_.Vulkan().Retire([held = checks_[slot]] {});
            checks_[slot] = std::make_shared<Buffer>(gpu_.Vulkan().Memory(), checkWords * 4u,
                                                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                             VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                     MemoryUse::Readback);
            checkWords_[slot] = checkWords;
        }
        std::memset(checks_[slot]->Mapped(), 0, checkWords * 4u);
        checks_[slot]->Flush();
        const VkDeviceAddress check = Address(checks_[slot]->Handle(), 0u);
        words[42] = static_cast<std::uint32_t>(check);
        words[43] = static_cast<std::uint32_t>(check >> 32u);
    }
    if (groups == 0u) words[0] = 0u;
}

// ----------------------------------------------------------- RecordWriter

void RecordWriter::Write(std::uint32_t offset, const void *bytes, std::uint32_t size) {
    // A value lies in one uniform: one copy holds all of it, or none.
    for (const RecordCopy *entry = copies_; entry != copies_ + copyCount_; ++entry) {
        const RecordCopy &copy = *entry;
        if (offset >= copy.from && offset + size <= copy.from + copy.size) {
            std::memcpy(record_ + copy.to + (offset - copy.from), bytes, size);
            return;
        }
    }
    for (std::uint32_t at = 0u; at < size; at += 4u) {
        const std::uint32_t from = offset + at;
        for (const RecordCopy *entry = copies_; entry != copies_ + copyCount_; ++entry) {
        const RecordCopy &copy = *entry;
            if (from >= copy.from && from < copy.from + copy.size) {
                std::memcpy(record_ + copy.to + (from - copy.from), static_cast<const std::byte *>(bytes) + at,
                            std::min<std::uint32_t>(4u, size - at));
                break;
            }
        }
    }
}

void RecordWriter::SetFloats(const Constant &slot, const float *values, std::uint32_t components, std::uint32_t count,
                             std::uint32_t firstElement) {
    if (!slot.Valid()) return;
    const bool integer = slot.type == ConstantType::Int || slot.type == ConstantType::Bool ||
            slot.type == ConstantType::UInt || slot.type == ConstantType::IVec2 ||
            slot.type == ConstantType::IVec3 || slot.type == ConstantType::IVec4;
    for (std::uint32_t element = 0u; element < count; ++element) {
        if (firstElement + element >= slot.count) return;
        const std::uint32_t at = slot.offset + (firstElement + element) * slot.arrayStride;
        if (integer) {
            for (std::uint32_t component = 0u; component < components; ++component) {
                const std::int32_t value = static_cast<std::int32_t>(values[element * components + component]);
                Write(at + component * 4u, &value, 4u);
            }
        } else {
            Write(at, values + element * components, components * 4u);
        }
    }
}

void RecordWriter::SetInts(const Constant &slot, const std::int32_t *values, std::uint32_t components,
                           std::uint32_t count, std::uint32_t firstElement) {
    if (!slot.Valid()) return;
    const bool boolean = slot.type == ConstantType::Bool;
    for (std::uint32_t element = 0u; element < count; ++element) {
        if (firstElement + element >= slot.count) return;
        const std::uint32_t at = slot.offset + (firstElement + element) * slot.arrayStride;
        for (std::uint32_t component = 0u; component < components; ++component) {
            std::int32_t value = values[element * components + component];
            if (boolean) value = value != 0 ? 1 : 0;
            Write(at + component * 4u, &value, 4u);
        }
    }
}

void RecordWriter::WriteMatrix(std::uint32_t offset, const float *values, std::uint32_t size, bool transpose) {
    for (std::uint32_t column = 0u; column < size; ++column) {
        float out[4]{};
        for (std::uint32_t row = 0u; row < size; ++row) {
            out[row] = transpose ? values[row * size + column] : values[column * size + row];
        }
        Write(offset + column * 16u, out, size * 4u);
    }
}

void RecordWriter::SetMatrix4(const Constant &slot, const float *values, std::uint32_t count, bool transpose) {
    for (std::uint32_t element = 0u; element < count; ++element) {
        if (!slot.Valid() || element >= slot.count) return;
        if (!transpose) {
            // Columns of 16 bytes, one after the other.
            Write(slot.offset + element * slot.arrayStride, values + element * 16u, 64u);
            continue;
        }
        WriteMatrix(slot.offset + element * slot.arrayStride, values + element * 16u, 4u, transpose);
    }
}

void RecordWriter::SetMatrix3(const Constant &slot, const float *values, std::uint32_t count, bool transpose) {
    for (std::uint32_t element = 0u; element < count; ++element) {
        if (!slot.Valid() || element >= slot.count) return;
        WriteMatrix(slot.offset + element * slot.arrayStride, values + element * 9u, 3u, transpose);
    }
}

}  // namespace foreverviewer::vk
