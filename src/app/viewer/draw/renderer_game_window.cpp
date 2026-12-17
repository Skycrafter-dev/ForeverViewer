// Game windows: a resident window's game program draws recorded once and
// drawn again each frame from their recording (see GameWindow).

#include "app/viewer/renderer_resident_window.h"

#include "app/viewer/game_batch.h"
#include "app/viewer/authored_world_pass.h"
#include "app/viewer/draw/game_values_gpu.h"
#include "engine/core/native_float.h"
#include "app/viewer/native_authored_bindings.h"
#include "app/viewer/native_world_shader_constants.h"
#include "app/viewer/native_shader_uv.h"
#include "app/viewer/renderer_mesh.h"
#include "app/viewer/native_visual_projection.h"
#include "engine/rendering/native_shader_transform.h"
#include "app/viewer/native_authored_bindings.h"
#include "app/viewer/draw/instance_recording.h"
#include "app/viewer/lighting/headlights.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <condition_variable>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_set>
#include <string>
#include <tuple>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

namespace {

bool TraceGameWindows() {
    static const bool trace = std::getenv("FOREVERVIEWER_TRACE_GAME_WINDOWS") != nullptr;
    return trace;
}

// Builds again this often while instances it could hold had nothing kept.
constexpr std::uint64_t RebuildFrames = 8u;
// Room in each frame slot's arena past the slots and commands (the log's
// constants).
constexpr VkDeviceSize LogBytes = 1u << 20u;

}  // namespace

namespace {

// A kept draw's value the GPU makes from the slots' kept tasks (as
// ComputeKeptValues' tasks), or one the same each frame (identity: the
// shadow rows of a draw without a shadow map); false: made on the CPU.
bool StaticGameValue(const GameSlotAdd &add, const GameSlotAdd::Dynamic &dynamic, const GameWindow::Variant &held,
                     const GameWindow &window, GameValuesGpu::StaticTask &task, bool &identity) {
    identity = false;
    task.chain = held.chain;
    task.requirement = held.requirement;
    task.selector = 0u;
    if (dynamic.bank != AuthoredConstantBank::Float || held.requirement == ~0u) return false;
    if (dynamic.layer) {
        if (dynamic.definition != 152u || dynamic.count != 2u || add.fixed != nullptr || !dynamic.clouds ||
                held.cloudSlot == ~0u)
            return false;
        task.kind = GameValuesGpu::Cloud;
        task.selector = held.cloudSlot;
        return true;
    }
    switch (dynamic.definition) {
    case 0u:
        if (dynamic.count != 4u || add.fixed != nullptr) return false;
        task.kind = GameValuesGpu::Project;
        return true;
    case 35u: task.kind = GameValuesGpu::Eye; return dynamic.count == 1u;
    case 137u: task.kind = GameValuesGpu::Fog; return dynamic.count == 1u;
    case 7u: task.kind = GameValuesGpu::Row; return dynamic.count == 1u;
    case 140u: task.kind = GameValuesGpu::Copy; return dynamic.count == 1u;
    case 118u:
    case 119u: {
        if (dynamic.count != 4u || dynamic.usage >= 4u) return false;
        if (dynamic.usage == 0u && add.complete == 2u) return false;
        if (dynamic.usage == 0u && add.complete == 1u) {
            const auto found = std::find(window.maskSizes.begin(), window.maskSizes.end(), add.maskSize);
            if (found == window.maskSizes.end() || add.maskSize[0] == 0u || add.maskSize[1] == 0u) return false;
            task.kind = GameValuesGpu::Mask;
            task.selector = static_cast<std::uint32_t>(found - window.maskSizes.begin());
            return true;
        }
        identity = true;
        return true;
    }
    default: return false;
    }
}

}  // namespace

bool Renderer::BuildGameWindow(ResidentWindowRun &win, GameWindow &window, const vk::DrawState::Saved &start,
                               bool prepass, bool unordered, bool extend) {
    const FrameContext &frame = win.context;
    const std::uint64_t generation = gpu_->ResourceGeneration();
    // (Set first: a window that fails is not built again until RebuildFrames
    // later, or for another list or resources.)
    window.masterVersion = win.masterVersion;
    window.generation = generation;
    std::size_t skipDynamic = 0u, skipPacked = 0u, skipNotGame = 0u, skipNever = 0u, skipNone = 0u, skipOld = 0u;
    std::size_t seenKept = 0u, seenNever = 0u, seenNone = 0u;
    gameKeyState_ = &start;
    // (From the window's start, a draw's key differs only by whether it
    // draws a packed object whole: the two keys, once.)
    std::array<std::uint64_t, 2> keys{};
    for (std::uint32_t variant = 0u; variant < 2u; ++variant) {
        gamePackedKey_ = static_cast<int>(variant);
        keys[variant] = GamePassKey(win.main, frame, prepass, ~std::size_t(0));
    }
    gamePackedKey_ = -1;
    gameKeyState_ = nullptr;
    // An instance's kept draws for the window's key (Kept), or Never, or
    // none yet (Missing); true when it found either.
    const auto find = [&](std::size_t index, std::uint32_t variant) {
        const auto &instance = *win.master[index];
        const auto instanceIndex = static_cast<std::size_t>(&instance - scene_->instances.data());
        GameStaticValues &kept = gameStaticValues_[instanceIndex];
        GameWindow::Variant &held = window.instances[index].variants[variant];
        GameStaticValues::Lock lock(kept);
        if (!kept.slots) return false;
        for (const auto &candidate : kept.slots->entries) {
            if (candidate.passKey != keys[variant]) continue;
            if (candidate.never) {
                held.state = GameWindow::Never;
                return true;
            }
            if (candidate.generation == generation && !candidate.adds.empty()) {
                held.entry = std::make_shared<const GameSlotEntry>(candidate);
                held.state = GameWindow::Kept;
                return true;
            }
            ++skipOld;
            return false;
        }
        return false;
    };
    if (extend) {
        // Only the instances wanted since (drawn the usual way for want of
        // kept draws): the rest stays as it was.
        std::size_t found = 0u;
        for (const std::uint32_t wanted : window.wanted) {
            const std::size_t index = wanted >> 1u;
            const std::uint32_t variant = wanted & 1u;
            if (index >= window.instances.size()) continue;
            window.instances[index].variants[variant].wanted = false;
            if (window.instances[index].variants[variant].state != GameWindow::Missing) continue;
            found += find(index, variant) ? 1u : 0u;
        }
        window.wanted.clear();
        window.missing = false;
        window.builtFrame = window.frame;
        if (found == 0u) return true;
    } else {
        window.valid = false;
        window.wanted.clear();
        window.instances.assign(win.master.size(), {});
        for (std::size_t index = 0u; index < win.master.size(); ++index) {
            const auto &instance = *win.master[index];
            const auto instanceIndex = static_cast<std::size_t>(&instance - scene_->instances.data());
            GameWindow::Instance &into = window.instances[index];
            if (instanceIndex >= gameStaticValues_.size() || instance.dynamicVehicle || instance.dynamicCloud ||
                    instance.funcTreeAnimation.has_value()) {
                ++skipDynamic;
                for (auto &variant : into.variants) variant.state = GameWindow::Never;
                continue;
            }
            const bool packed = instanceIndex < packedDraws_.instanceGroup.size() && packedDraws_.instanceGroup[instanceIndex] >= 0;
            const std::uint32_t materialIndex = instance.materialIndex;
            const bool game = prepass || (materialIndex < materials_.authoredWorld.size() && materials_.authoredWorld[materialIndex]) ||
                    (materialIndex < materials_.authoredFixed.size() && materials_.authoredFixed[materialIndex]);
            if (!game) {
                ++skipNotGame;
                for (auto &variant : into.variants) variant.state = GameWindow::Never;
                continue;
            }
            if (packed) ++skipPacked;
            // Its draws alone, and a packed object's member's as the one
            // that draws the object whole.
            if (!packed) into.variants[1].state = GameWindow::Never;
            for (std::uint32_t variant = 0u; variant < (packed ? 2u : 1u); ++variant) {
                find(index, variant);
                const GameWindow::Variant &held = into.variants[variant];
                if (held.state != GameWindow::Kept) ++(held.state == GameWindow::Never ? skipNever : skipNone);
                if (variant == 0u && TraceGameWindows() && ResidentExactKept(win, index) == 2u) {
                    ++(held.state == GameWindow::Kept ? seenKept : held.state == GameWindow::Never ? seenNever : seenNone);
                    if (held.state == GameWindow::Missing) {
                        static std::mutex mutex;
                        static std::map<std::string, std::size_t> why;
                        std::lock_guard<std::mutex> guard(mutex);
                        const auto &material = scene_->materials[materialIndex];
                        const std::string reason = materials_.authoredFixed[materialIndex] ? "fixed"
                                : material.water ? "water" : scene_->meshes[instance.meshIndex].sprite ? "sprite"
                                : "mode " + std::to_string(materials_.modes[materialIndex]);
                        ++why[reason + (packed ? " packed" : "")];
                        if (index + 1u == win.master.size()) {
                            std::fprintf(stderr, "game-window none reasons:");
                            for (const auto &[name, count] : why) std::fprintf(stderr, " [%s] %zu", name.c_str(), count);
                            std::fprintf(stderr, "\n");
                        }
                    }
                }
            }
        }
    }
    // The layout: the kept draws in the master's order, into runs (ordered:
    // a run goes on while program, indices and state stay; unordered: one
    // run per program, indices and state).
    window.valid = false;
    window.draws.clear();
    window.runs.clear();
    for (auto &slot : window.slots) {
        slot.recorded = false;
        slot.log = vk::CommandLog{};
    }
    std::map<std::tuple<const void *, VkBuffer, const void *>, std::uint32_t> buckets;
    for (GameWindow::Instance &instance : window.instances) {
        for (GameWindow::Variant &held : instance.variants) {
            if (held.state != GameWindow::Kept) continue;
            held.firstDraw = static_cast<std::uint32_t>(window.draws.size());
            held.draws = static_cast<std::uint32_t>(held.entry->adds.size());
            for (const GameSlotAdd &add : held.entry->adds) {
                std::uint32_t run = static_cast<std::uint32_t>(window.runs.size());
                const auto bucket = std::make_tuple(static_cast<const void *>(add.program), add.indices,
                                                    static_cast<const void *>(add.state));
                if (unordered) {
                    const auto found = buckets.find(bucket);
                    if (found != buckets.end()) run = found->second;
                    else buckets.emplace(bucket, run);
                } else if (!window.runs.empty()) {
                    const GameWindow::Run &last = window.runs.back();
                    if (last.program == add.program && last.indices == add.indices && last.state == add.state) --run;
                }
                if (run == window.runs.size()) {
                    GameWindow::Run made;
                    made.program = add.program;
                    made.state = add.state;
                    made.indices = add.indices;
                    window.runs.push_back(std::move(made));
                }
                GameWindow::Run &into = window.runs[run];
                VkDrawIndexedIndirectCommand command{};
                command.indexCount = add.count;
                command.instanceCount = 1u;
                command.firstIndex = add.firstIndex;
                command.vertexOffset = add.vertexOffset;
                command.firstInstance = into.draws;
                into.commands.push_back(command);
                window.draws.push_back({run, into.draws++});
            }
        }
    }
    if (window.runs.empty()) {
        if (TraceGameWindows() && !extend) {
            static std::set<std::size_t> told;
            if (told.insert(win.master.size()).second)
                std::fprintf(stderr, "game-window empty (%zu instances): dynamic %zu not game %zu never %zu none %zu old %zu; "
                             "capture %d prepass %d main %d\n", win.master.size(), skipDynamic, skipNotGame, skipNever, skipNone,
                             skipOld, frame.pass.water.capture != nullptr, prepass, frame.pass.mainSceneColor);
        }
        return false;
    }
    // (FOREVERVIEWER_TRACE_GAME_VALUES: the per-frame values its draws make.)
    if (std::getenv("FOREVERVIEWER_TRACE_GAME_VALUES") != nullptr) {
        std::map<std::string, std::size_t> made;
        std::size_t draws = 0u, values = 0u;
        const auto &registry = NativeAuthoredBuiltinRegistry();
        for (const GameWindow::Instance &instance : window.instances)
            for (const GameWindow::Variant &held : instance.variants)
                if (held.state == GameWindow::Kept)
                    for (const GameSlotAdd &add : held.entry->adds) {
                        ++draws;
                        for (const auto &dynamic : add.dynamics) {
                            ++values;
                            ++made[std::string(registry[dynamic.definition].name) + (dynamic.layer ? " (layer)" : "") + " x" +
                                   std::to_string(dynamic.count)];
                        }
                    }
        std::fprintf(stderr, "game-window values (%zu instances): %zu draws, %zu values\n", win.master.size(), draws, values);
        for (const auto &[name, count] : made) std::fprintf(stderr, "  %6zu %s\n", count, name.c_str());
    }
    // The kept draws' poses for the GPU's values (GameValuesGpu): each
    // draw's inverse world pose, then the poses its model-view composes the
    // view with; and the projections' requirements (an instance of each).
    window.requirements.clear();
    window.requirementInstance.clear();
    window.cloudMaterials.clear();
    window.maskSizes.clear();
    window.posesAddress = 0u;
    std::map<std::array<std::uint32_t, 4>, std::uint32_t> blocked;
    std::array<std::uint32_t, 4> gpuHeld{};
    if (gpu_->GetDevice().Capabilities().bufferDeviceAddress) {
        std::vector<float> poses;
        std::vector<std::array<float, 12>> chain;
        for (std::size_t index = 0u; index < window.instances.size(); ++index) {
            for (GameWindow::Variant &held : window.instances[index].variants) {
                held.posesOffset = ~0u;
                held.chain = 0u;
                held.fromModel = false;
                held.cloudSlot = ~0u;
                held.gpuValues = false;
                held.requirement = ~0u;
                if (held.state != GameWindow::Kept) continue;
                const auto &instance = *win.master[index];
                const auto instanceIndex = static_cast<std::size_t>(&instance - scene_->instances.data());
                if (!GameVisualChain(instance, instanceIndex, frame.poses.Model(instance), held.entry->visualCoordinates,
                                     chain))
                    continue;
                held.posesOffset = static_cast<std::uint32_t>(poses.size());
                held.chain = static_cast<std::uint32_t>(chain.size());
                held.fromModel = held.entry->visualCoordinates == 1 &&
                        !(instanceIndex < visualChains_.size() && visualChains_.size() == scene_->instances.size() &&
                          !visualChains_[instanceIndex].empty());
                const auto inverse = NativeShaderTransform::Inverse(held.entry->cloudWorld);
                poses.insert(poses.end(), inverse.begin(), inverse.end());
                for (const auto &pose : chain) poses.insert(poses.end(), pose.begin(), pose.end());
                bool clouds = false;
                for (const GameSlotAdd &add : held.entry->adds) {
                    for (const auto &dynamic : add.dynamics)
                        clouds = clouds || (dynamic.definition == 152u && dynamic.layer && add.fixed == nullptr);
                    if (add.complete == 1u && std::find(window.maskSizes.begin(), window.maskSizes.end(), add.maskSize) ==
                            window.maskSizes.end())
                        window.maskSizes.push_back(add.maskSize);
                }
                if (clouds) {
                    const auto generated = NativeCloudUvGenerated(held.entry->cloudWorld);
                    poses.insert(poses.end(), generated.begin(), generated.end());
                    const auto material = static_cast<std::uint32_t>(instance.materialIndex);
                    auto found = std::find(window.cloudMaterials.begin(), window.cloudMaterials.end(), material);
                    if (found == window.cloudMaterials.end())
                        found = window.cloudMaterials.insert(window.cloudMaterials.end(), material);
                    held.cloudSlot = static_cast<std::uint32_t>(found - window.cloudMaterials.begin());
                }
                const std::uint32_t requirement = held.entry->projectionRequirements;
                auto known = std::find(window.requirements.begin(), window.requirements.end(), requirement);
                if (known == window.requirements.end()) {
                    known = window.requirements.insert(window.requirements.end(), requirement);
                    window.requirementInstance.push_back(static_cast<std::uint32_t>(index));
                }
                held.requirement = static_cast<std::uint32_t>(known - window.requirements.begin());
                // (Its values all the GPU's: none from time-driven layers or
                // a model that may move.)
                held.timed = !held.entry->timed.empty();
                held.gpuValues = !held.fromModel;
                for (const GameSlotTimed &timed : held.entry->timed)
                    held.gpuValues = held.gpuValues && timed.pass->LayersVersion() == timed.version;
                for (const GameSlotAdd &add : held.entry->adds)
                    for (const auto &dynamic : add.dynamics) {
                        GameValuesGpu::StaticTask task;
                        bool identity = false;
                        const bool gpu = StaticGameValue(add, dynamic, held, window, task, identity);
                        if (!gpu && held.gpuValues && TraceGameWindows())
                            ++blocked[{dynamic.definition, dynamic.layer ? 1u : 0u, add.complete,
                                       add.fixed != nullptr ? 1u : 0u}];
                        held.gpuValues = held.gpuValues && gpu;
                    }
                if (TraceGameWindows()) ++gpuHeld[held.gpuValues ? 0 : held.fromModel ? 2 : held.timed ? 3 : 1];
            }
        }
        if (window.poses) {
            auto held = std::shared_ptr<vk::Arena>(std::move(window.poses));
            gpu_->Vulkan().Retire([held] {});
        }
        if (!poses.empty()) {
            window.poses = std::make_unique<vk::Arena>(gpu_->Vulkan(), poses.size() * sizeof(float));
            std::memcpy(window.poses->Data(), poses.data(), poses.size() * sizeof(float));
            window.poses->Flush();
            window.posesAddress = gpu_->BufferAddress(window.poses->Handle());
        }
        window.posesHost = std::move(poses);
    }
    if (TraceGameWindows()) {
        std::fprintf(stderr, "game-window values kept on GPU %u, CPU: values %u model %u timed %u; blocking (definition "
                     "layer complete fixed: draws):", gpuHeld[0], gpuHeld[1], gpuHeld[2], gpuHeld[3]);
        for (const auto &[key, count] : blocked) std::fprintf(stderr, " %u/%u/%u/%u:%u", key[0], key[1], key[2], key[3], count);
        std::fprintf(stderr, "\n");
    }
    // The passes whose layers move with time (brought to the frame's time
    // before the values are made).
    window.timed.clear();
    for (const GameWindow::Instance &instance : window.instances)
        for (const GameWindow::Variant &held : instance.variants)
            if (held.state == GameWindow::Kept)
                for (const GameSlotTimed &timed : held.entry->timed) window.timed.push_back(timed.pass.get());
    std::sort(window.timed.begin(), window.timed.end());
    window.timed.erase(std::unique(window.timed.begin(), window.timed.end()), window.timed.end());
    window.timedVersions.clear();
    for (AuthoredWorldPass *pass : window.timed) window.timedVersions.push_back(pass->LayersVersion());
    NoteTimedPasses(window);
    // The arenas: the runs' slots in one region (bound once: a run's draws
    // find their slots by their first instance, counted from the region's
    // start in slots of their program's size), then the runs' commands;
    // the log after.
    const VkDeviceSize alignment = std::max<VkDeviceSize>(
            gpu_->GetDevice().Properties().limits.minStorageBufferOffsetAlignment, 16u);
    VkDeviceSize region = 0u, bytes = 0u;
    for (GameWindow::Run &run : window.runs) {
        const VkDeviceSize slotSize = static_cast<VkDeviceSize>(run.program->SlotUnits()) * 16u;
        run.slotBytes = static_cast<VkDeviceSize>(run.draws) * slotSize;
        region = (region + slotSize - 1u) / slotSize * slotSize;
        run.slotOffset = region;
        const auto base = static_cast<std::uint32_t>(region / slotSize);
        for (VkDrawIndexedIndirectCommand &command : run.commands)
            command.firstInstance = base + (command.firstInstance - run.firstBase);
        run.firstBase = base;
        region += std::max<VkDeviceSize>(run.slotBytes, 16u);
        bytes += run.draws * sizeof(VkDrawIndexedIndirectCommand) + 16u;
    }
    bytes += region + alignment + window.runs.size() * sizeof(std::uint32_t) + 16u;
    window.regionBytes = std::max<VkDeviceSize>(region, 16u);
    for (auto &slot : window.slots) {
        // (New arenas: the GPU may still read the old ones, retired.)
        if (slot.arena) {
            auto held = std::shared_ptr<vk::Arena>(std::move(slot.arena));
            gpu_->Vulkan().Retire([held] {});
        }
        slot.arena = std::make_unique<vk::Arena>(gpu_->Vulkan(), bytes + LogBytes);
        slot.address = gpu_->BufferAddress(slot.arena->Handle());
        slot.drawnFrame = ~std::uint64_t(0);
        slot.slotOffsets.assign(window.runs.size(), 0u);
        slot.commandOffsets.assign(window.runs.size(), 0u);
        const vk::RingSpan slots = slot.arena->Allocate(window.regionBytes, alignment);
        if (slot.arena->Full() || slots.data == nullptr) return false;
        slot.regionOffset = slots.offset;
        const vk::RingSpan counts = slot.arena->Allocate(window.runs.size() * sizeof(std::uint32_t), 16u);
        if (slot.arena->Full() || counts.data == nullptr) return false;
        slot.countsOffset = counts.offset;
        RetireGameWindowCommands(slot.kept, slot.keptEpoch);
        slot.kept = VK_NULL_HANDLE;
        slot.keptKey = 0u;
        for (std::size_t index = 0u; index < window.runs.size(); ++index) {
            const GameWindow::Run &run = window.runs[index];
            const vk::RingSpan commands = slot.arena->Allocate(run.draws * sizeof(VkDrawIndexedIndirectCommand), 16u);
            if (slot.arena->Full() || commands.data == nullptr) return false;
            slot.slotOffsets[index] = slots.offset + run.slotOffset;
            slot.commandOffsets[index] = commands.offset;
        }
        // The draws' static words.
        for (std::size_t index = 0u; index < window.instances.size(); ++index)
            for (const GameWindow::Variant &held : window.instances[index].variants)
            for (std::uint32_t at = 0u; held.state == GameWindow::Kept && at < held.draws; ++at) {
                const GameWindow::Draw &draw = window.draws[held.firstDraw + at];
                const GameWindow::Run &run = window.runs[draw.run];
                const GameSlotAdd &add = held.entry->adds[at];
                std::byte *into = slot.arena->Data() + slot.slotOffsets[draw.run] +
                        static_cast<std::size_t>(draw.index) * run.program->SlotUnits() * 16u;
                std::memcpy(into, add.words.data(),
                            std::min<std::size_t>(add.words.size(), run.program->SlotUnits() * 4u) * sizeof(std::uint32_t));
            }
        // The kept tasks of the draws whose values the GPU makes (identity
        // shadow rows: in their static words).
        std::vector<GameValuesGpu::StaticTask> tasks;
        for (std::size_t index = 0u; index < window.instances.size(); ++index)
            for (const GameWindow::Variant &held : window.instances[index].variants)
            for (std::uint32_t at = 0u; held.state == GameWindow::Kept && held.gpuValues && at < held.draws; ++at) {
                const GameWindow::Draw &draw = window.draws[held.firstDraw + at];
                const GameWindow::Run &run = window.runs[draw.run];
                const GameSlotAdd &add = held.entry->adds[at];
                const VkDeviceSize base = slot.slotOffsets[draw.run] +
                        static_cast<VkDeviceSize>(draw.index) * run.program->SlotUnits() * 16u;
                for (const auto &dynamic : add.dynamics) {
                    GameValuesGpu::StaticTask task;
                    bool identity = false;
                    (void)StaticGameValue(add, dynamic, held, window, task, identity);
                    if (identity) {
                        const float rows[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
                        std::memcpy(slot.arena->Data() + base + dynamic.unit * 16u, rows, sizeof rows);
                        continue;
                    }
                    task.destination = slot.address + base + dynamic.unit * 16u;
                    task.poses = window.posesAddress + static_cast<VkDeviceAddress>(held.posesOffset) * sizeof(float);
                    tasks.push_back(task);
                }
            }
        if (slot.tasks) {
            auto held = std::shared_ptr<vk::Arena>(std::move(slot.tasks));
            gpu_->Vulkan().Retire([held] {});
        }
        slot.taskCount = 0u;
        slot.tasksAddress = 0u;
        if (!tasks.empty() && window.posesAddress != 0u && slot.address != 0u) {
            slot.tasks = std::make_unique<vk::Arena>(gpu_->Vulkan(), tasks.size() * 32u);
            auto *words = reinterpret_cast<std::uint32_t *>(slot.tasks->Data());
            for (std::size_t at = 0u; at < tasks.size(); ++at) {
                std::memcpy(words + at * 8u, &tasks[at].destination, 8u);
                std::memcpy(words + at * 8u + 2u, &tasks[at].poses, 8u);
                words[at * 8u + 4u] = tasks[at].kind;
                words[at * 8u + 5u] = tasks[at].chain;
                words[at * 8u + 6u] = tasks[at].requirement;
                words[at * 8u + 7u] = tasks[at].selector;
            }
            slot.tasks->Flush();
            slot.tasksAddress = gpu_->BufferAddress(slot.tasks->Handle());
            slot.taskCount = static_cast<std::uint32_t>(tasks.size());
        }
        slot.arena->Flush();
    }
    window.counts.assign(window.runs.size(), 0u);
    window.drawing.assign(win.master.size(), 0u);
    window.masterVersion = win.masterVersion;
    window.generation = generation;
    window.builtFrame = window.frame;
    window.valid = true;
    window.missing = false;
    if (TraceGameWindows())
        std::fprintf(stderr, "game-window built%s: %zu instances, %zu draws, %zu runs%s; skipped dynamic %zu packed %zu "
                     "not game %zu never %zu none %zu (old %zu); visible alone: kept %zu never %zu none %zu; capture %d prepass %d\n",
                     extend ? " (extended)" : "", win.master.size(),
                     window.draws.size(), window.runs.size(), unordered ? " (unordered)" : "", skipDynamic, skipPacked,
                     skipNotGame, skipNever, skipNone, skipOld, seenKept, seenNever, seenNone,
                     frame.pass.water.capture != nullptr, prepass);
    return true;
}

bool Renderer::RecordGameWindowLog(ResidentWindowRun &win, GameWindow &window, std::uint32_t index) {
    GameWindow::FrameSlot &slot = window.slots[index];
    slot.log = vk::CommandLog{};
    slot.recorded = false;
    vk::Recorder recorder;
    recorder.BeginLog(gpu_->Vulkan(), slot.log, *slot.arena);
    vk::DrawState state(*gpu_);
    state.CopyStateFrom(win.main);
    state.DepthOnly(win.main.DepthOnlyMode());
    // Unlike the lane's own DrawState, the logging state cannot open a
    // pass in Target(). Prepare resolves the actual pipeline here, not
    // when the secondary is executed. Supply its attachments even when
    // the window is the first draw after an off-screen pass.
    gpu_->EnsurePass();
    state.RecordInto(&recorder);
    state.Batch(false);
    for (std::size_t at = 0u; at < window.runs.size(); ++at) {
        const GameWindow::Run &run = window.runs[at];
        const GameBatchProgram &program = *run.program;
        state.Restore(*run.state);
        state.UseProgram(program.Program());
        vk::VertexInputState &vertices = state.Vertices();
        vertices.Clear();
        vertices.indexBuffer = run.indices;
        vertices.indexType = VK_INDEX_TYPE_UINT32;
        state.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        if (program.DsySign().Valid()) {
            const float sign = state.IsTopOrigin() ? 1.0f : -1.0f;
            state.SetFloats(program.DsySign(), &sign, 1u, 1);
        }
        if (program.TableBinding() >= 0)
            state.StorageBuffer(static_cast<std::uint32_t>(program.TableBinding()), program.Table(), 0u, program.TableBytes());
        state.StorageBuffer(static_cast<std::uint32_t>(program.SlotBinding()), slot.arena->Handle(), slot.regionOffset,
                            window.regionBytes);
        state.DrawIndexedIndirect(slot.arena->Handle(), slot.commandOffsets[at], run.draws,
                                  sizeof(VkDrawIndexedIndirectCommand));
    }
    state.RecordInto(nullptr);
    // (One logged draw per run, in order.)
    if (slot.log.failed || slot.log.draws.size() != window.runs.size() || slot.arena->Full()) {
        if (TraceGameWindows())
            std::fprintf(stderr, "game-window log failed: %zu draws for %zu runs%s\n", slot.log.draws.size(),
                         window.runs.size(), slot.arena->Full() ? " (arena full)" : "");
        return false;
    }
    slot.arena->Flush();
    slot.recorded = true;
    RetireGameWindowCommands(slot.kept, slot.keptEpoch);
    slot.kept = VK_NULL_HANDLE;
    slot.keptKey = 0u;
    slot.linked = gpu_->Vulkan().GetPipelines().Generation();
    return true;
}

bool Renderer::DrawGameWindow(ResidentWindowRun &win) {
    const auto refuse = [&](const char *why) {
        if (TraceGameWindows()) {
            static std::mutex mutex;
            static std::map<std::string, std::uint64_t> seen;
            std::lock_guard<std::mutex> lock(mutex);
            if (seen[why]++ % 200u == 0u)
                std::fprintf(stderr, "game-window refused (%zu instances): %s\n", win.master.size(), why);
        }
        return false;
    };
    if (win.order != nullptr) return refuse("ordered");
    const FrameContext &frame = win.context;
    if (frame.diagnostics.instanceIds || frame.diagnostics.instanceInfo != nullptr ||
            frame.diagnostics.materialDebug != nullptr || frame.diagnostics.materialFilter != nullptr ||
            frame.diagnostics.instanceExclude != nullptr || frame.diagnostics.instanceInclude != nullptr)
        return refuse("diagnostics");
    // (DrawGameInstanceFast's passes.)
    const bool prepass = deferred_.prepassActive && deferred_.stdGpuMode != 0u;
    const bool capture = frame.pass.water.capture != nullptr && frame.pass.water.viewProjection != nullptr;
    if (!(frame.pass.mainSceneColor || capture || frame.pass.vdepCapture) || (deferred_.prepassActive && !prepass) ||
            frame.pass.water.fogPass || headlightPassActive_ || (capture && prepass) ||
            (frame.pass.vdepCapture && (prepass || capture)) || frame.pass.sceneBackground ||
            (!capture && (frame.pass.water.capture != nullptr || frame.pass.water.viewProjection != nullptr)) ||
            frame.pass.water.stencilMask) {
        if (TraceGameWindows()) {
            char why[160];
            std::snprintf(why, sizeof why, "pass main %d capture %d prepassActive %d std %u fog %d headlight %d vdep %d "
                          "background %d stencil %d", frame.pass.mainSceneColor, capture, deferred_.prepassActive,
                          deferred_.stdGpuMode, frame.pass.water.fogPass, headlightPassActive_, frame.pass.vdepCapture,
                          frame.pass.sceneBackground, frame.pass.water.stencilMask);
            return refuse(why);
        }
        return false;
    }
    // (FOREVERVIEWER_TRACE_GAME_WINDOW_TIMES: its steps' times per frame,
    // per window.)
    struct Phases {
        bool on = false;
        std::size_t size = 0u;
        std::uint64_t frame = 0u;
        std::chrono::steady_clock::time_point last;
        void operator()(int at) {
            if (!on) return;
            const auto now = std::chrono::steady_clock::now();
            Totals()[size][at] += std::chrono::duration<double, std::milli>(now - last).count();
            last = now;
        }
        static std::map<std::size_t, std::array<double, 9>> &Totals() {
            static std::map<std::size_t, std::array<double, 9>> totals;
            return totals;
        }
        void Report() {
            static std::uint64_t first = 0u, lastFrame = 0u;
            if (!on) return;
            if (first == 0u) first = frame;
            if (frame != lastFrame && frame - first >= 100u) {
                for (const auto &[instances, t] : Totals())
                    std::fprintf(stderr, "game-window ms per frame (%zu instances): start %.3f visible %.3f packed %.3f choose %.3f "
                                 "values %.3f commands %.3f replay %.3f others+uv %.3f (tests %.3f)\n", instances, t[0] / 100, t[1] / 100,
                                 t[2] / 100, t[3] / 100, t[4] / 100, t[5] / 100, t[6] / 100, t[7] / 100, t[8] / 100);
                Totals().clear();
                first = frame;
            }
            lastFrame = frame;
        }
    } phase;
    phase.on = std::getenv("FOREVERVIEWER_TRACE_GAME_WINDOW_TIMES") != nullptr;
    phase.size = win.master.size();
    phase.frame = gpu_->Vulkan().Current() != nullptr ? gpu_->Vulkan().Current()->Number() : 0u;
    phase.last = std::chrono::steady_clock::now();
    if (phase.on) Phases::Totals()[phase.size][8] += std::chrono::duration<double, std::milli>(win.dt1 - win.dt0).count();
    const vk::DrawState::Saved start = win.main.Save();
    // The window's start (its pass and base state): the key its kept draws
    // are found by (see GamePassKey, without an instance's part).
    std::uint64_t startKey = 0u;
    {
        gameKeyState_ = &start;
        startKey = GamePassKey(win.main, frame, prepass, ~std::size_t(0));
        gameKeyState_ = nullptr;
        // The log holds resolved pipelines and scissors. Replacing just
        // the secondary on a change of attachment formats would replay
        // the old log. Key by formats, samples and extent, never by image:
        // the next image of the same swap chain keeps the same window.
        const auto &target = gpu_->CurrentTarget();
        const auto mix = [&](std::uint64_t word) { startKey = (startKey ^ word) * 0x100000001b3ull; };
        const auto attachment = [&](const vk::Image *image, VkFormat external) {
            mix(image != nullptr ? image->Desc().format : external);
            mix(image != nullptr ? image->Desc().samples : VK_SAMPLE_COUNT_1_BIT);
        };
        // Texture targets usually leave their extent implicit. Match
        // Frame::BeginPass: use the first internal color, then depth, at
        // the attached mip, even when the host's viewport is unchanged.
        std::uint32_t width = target.width, height = target.height;
        const auto extent = [&](const vk::Image *image, std::uint32_t level) {
            if (width == 0u && image != nullptr) {
                width = image->Width(level);
                height = image->Height(level);
            }
        };
        mix(target.colorCount);
        for (std::uint32_t i = 0u; i < target.colorCount; ++i) {
            attachment(target.colors[i], target.externalFormats[i]);
            extent(target.colors[i], target.colorLevels[i]);
        }
        attachment(target.depth, VK_FORMAT_UNDEFINED);
        extent(target.depth, target.depthLevel);
        mix(width);
        mix(height);
    }
    // A game window per start the window begins from (a few: some alternate
    // from frame to frame), the least recently used one made again.
    auto &games = win.resident.games;
    std::shared_ptr<GameWindow> *chosen = nullptr;
    for (auto &[key, held] : games)
        if (key == startKey) chosen = &held;
    if (chosen == nullptr) {
        if (games.size() < 4u) {
            games.push_back({startKey, nullptr});
            chosen = &games.back().second;
        } else {
            auto oldest = games.begin();
            for (auto at = games.begin(); at != games.end(); ++at)
                if (at->second->usedFrame < oldest->second->usedFrame) oldest = at;
            oldest->first = startKey;
            // The kept draws read their arena. The earlier compute dispatch
            // also reads tasks and poses via device addresses. Retire them
            // together; keeping only the draw arena leaves dangling pointers.
            auto retired = std::move(oldest->second);
            for (const auto &slot : retired->slots) RetireGameWindowCommands(slot.kept, slot.keptEpoch);
            gpu_->Vulkan().Retire([retired] {});
            chosen = &oldest->second;
        }
        *chosen = std::make_shared<GameWindow>();
    }
    GameWindow &window = **chosen;
    if (window.failed) return refuse("failed");
    ++window.frame;
    window.usedFrame = ++gameWindowUses_;
    // Built again for a new master list, new resources, another start, or
    // to take instances kept since.
    const bool unkept = window.valid && window.missing;
    if (!window.valid && window.builtFrame != 0u && window.frame - window.builtFrame < RebuildFrames &&
            window.masterVersion == win.masterVersion)
        return refuse("not built");
    if (!window.valid || window.masterVersion != win.masterVersion || window.generation != gpu_->ResourceGeneration() ||
            window.startKey != startKey || (unkept && window.frame - window.builtFrame >= window.rebuildFrames)) {
        // (Built again for the missing ones less often while that keeps no more.)
        const std::size_t before = window.draws.size();
        const bool retry = window.valid && unkept && window.masterVersion == win.masterVersion &&
                window.generation == gpu_->ResourceGeneration() && window.startKey == startKey;
        if (TraceGameWindows())
            std::fprintf(stderr, "game-window rebuild (%zu instances, prepass %d capture %d): valid %d master %d generation %d start %d unkept %d (frame %llu built %llu)\n",
                         win.master.size(), prepass, capture, window.valid, window.masterVersion != win.masterVersion,
                         window.generation != gpu_->ResourceGeneration(), window.startKey != startKey, unkept,
                         static_cast<unsigned long long>(window.frame), static_cast<unsigned long long>(window.builtFrame));
        window.startKey = startKey;
        const auto buildStart = std::chrono::steady_clock::now();
        const bool built = BuildGameWindow(win, window, start, prepass, prepass, retry);
        if (TraceGameWindows())
            std::fprintf(stderr, "game-window build (%zu instances%s): %.2f ms\n", win.master.size(), retry ? ", extend" : "",
                         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - buildStart).count());
        if (!built) {
            window.valid = false;
            window.builtFrame = window.frame;
            return refuse("build");
        }
        window.rebuildFrames = retry && window.draws.size() <= before ? std::min<std::uint64_t>(window.rebuildFrames * 2u, 1024u)
                                                                       : RebuildFrames;
    }
    const vk::Frame *current = gpu_->Vulkan().Current();
    const auto slotIndex = static_cast<std::uint32_t>((current != nullptr ? current->Number() : 0u) % vk::FramesInFlight);
    GameWindow::FrameSlot &slot = window.slots[slotIndex];
    // (Once a frame: its slot's words are the GPU's until the frame is done.)
    const std::uint64_t frameNumber = current != nullptr ? current->Number() : 0u;
    if (slot.drawnFrame == frameNumber) return refuse("twice");
    if (!slot.recorded || slot.linked != gpu_->Vulkan().GetPipelines().Generation()) {
        if (!RecordGameWindowLog(win, window, slotIndex)) {
            window.failed = true;
            return refuse("log");
        }
    }
    phase(0);
    // The list's visible instances (tested in slices on the workers, each
    // slice's in order: the exact tests of a window whose GPU tests came
    // first touch only their instance's entry), and its packed objects'
    // choice from them.
    window.visible.clear();
    window.visibleIndex.clear();
    std::fill(window.drawing.begin(), window.drawing.end(), 0u);
    const std::size_t testSlices = (win.master.size() + VisibleChunk - 1u) / VisibleChunk;
    if (window.sliceIndices.size() < testSlices) window.sliceIndices.resize(testSlices);
    frame.scheduler.Chunks(win.master.size(), VisibleChunk, [&](std::size_t chunk, std::size_t first, std::size_t last) {
        std::vector<std::uint32_t> &into = window.sliceIndices[chunk];
        into.clear();
        for (std::size_t index = first; index < last; ++index) {
            if (ResidentExactKept(win, index) == 0u) continue;
            window.drawing[index] = 2u;  // (drawn the usual way unless made below)
            into.push_back(static_cast<std::uint32_t>(index));
        }
    });
    for (std::size_t chunk = 0u; chunk < testSlices; ++chunk)
        for (const std::uint32_t index : window.sliceIndices[chunk]) {
            window.visibleIndex.push_back(index);
            window.visible.push_back(win.master[index]);
        }
    phase(1);
    ChooseWindowPackedDraws(frame, win, window);
    phase(2);
    // Which the window draws: eligible, kept (alone, or as the member that
    // draws its object whole), not reached by the headlight (in slices on
    // the workers, each slice's in order).
    std::vector<std::uint32_t> &drawn = window.drawn;
    drawn.clear();
    window.variant.clear();
    static std::array<std::atomic<std::uint64_t>, 8> why{};
    static std::atomic<std::uint64_t> whyFrames{0};
    constexpr std::size_t ChooseChunk = 1024u;
    const std::size_t chooseSlices = (window.visibleIndex.size() + ChooseChunk - 1u) / ChooseChunk;
    if (window.sliceDrawn.size() < chooseSlices) {
        window.sliceDrawn.resize(chooseSlices);
        window.sliceVariant.resize(chooseSlices);
        window.sliceWanted.resize(chooseSlices);
    }
    window.sliceMissing.assign(chooseSlices, 0u);
    frame.scheduler.Chunks(window.visibleIndex.size(), ChooseChunk, [&](std::size_t chunk, std::size_t first, std::size_t last) {
        std::vector<std::uint32_t> &sliceDrawn = window.sliceDrawn[chunk];
        std::vector<std::uint8_t> &sliceVariant = window.sliceVariant[chunk];
        std::vector<std::uint32_t> &sliceWanted = window.sliceWanted[chunk];
        sliceDrawn.clear();
        sliceVariant.clear();
        sliceWanted.clear();
        for (std::size_t at = first; at < last; ++at) {
            const std::uint32_t index = window.visibleIndex[at];
            const auto &instance = *win.master[index];
            const auto instanceIndex = static_cast<std::size_t>(&instance - scene_->instances.data());
            std::uint32_t variant = 0u;
            if (instanceIndex < packedDraws_.instanceGroup.size() && packedDraws_.instanceGroup[instanceIndex] >= 0) {
                const auto group = static_cast<std::size_t>(packedDraws_.instanceGroup[instanceIndex]);
                if (packedDraws_.whole[group] == packedDraws_.list) {
                    // (Another member draws it.)
                    if (packedDraws_.leader[group] != instanceIndex) {
                        window.drawing[index] = 0u;
                        continue;
                    }
                    variant = 1u;
                }
            }
            // (Not eligible: the usual way draws nothing of it.)
            if (ResidentExactKept(win, index) != 2u) {
                ++why[0];
                window.drawing[index] = 0u;
                continue;
            }
            GameWindow::Variant &held = window.instances[index].variants[variant];
            if (held.state != GameWindow::Kept) {
                if (held.state == GameWindow::Missing && instanceIndex < gameStaticValues_.size()) {
                    window.sliceMissing[chunk] = 1u;
                    if (!held.wanted) {
                        held.wanted = true;
                        sliceWanted.push_back(static_cast<std::uint32_t>(index * 2u + variant));
                    }
                }
                ++why[held.state == GameWindow::Missing ? 1 + variant : 3];
                if (TraceGameWindows() && held.state == GameWindow::Missing) {
                    static std::atomic<std::uint64_t> seen{0};
                    if (++seen % 4000u == 0u) {
                        const GameStaticValues *kept = instanceIndex < gameStaticValues_.size()
                                ? &gameStaticValues_[instanceIndex] : nullptr;
                        std::fprintf(stderr, "game-window missing instance %zu material %u shader %s variant %u "
                                     "entries %zu packed %d wanted %d\n", instanceIndex, instance.materialIndex,
                                     scene_->materials[instance.materialIndex].shaderPath.c_str(), variant,
                                     kept != nullptr && kept->slots ? kept->slots->entries.size() : 0u,
                                     instanceIndex < packedDraws_.instanceGroup.size()
                                             ? packedDraws_.instanceGroup[instanceIndex] : -1,
                                     held.wanted ? 1 : 0);
                    }
                }
                continue;
            }
            if (!prepass && frameHeadlight_ && HeadlightReceiversDraw(frame.pass) &&
                    instance.materialIndex < materials_.authoredWorldProjector.size() &&
                    materials_.authoredWorldProjector[instance.materialIndex][0] && HeadlightReachesDraw(*frameHeadlight_, instance)) {
                ++why[4];
                continue;
            }
            sliceDrawn.push_back(index);
            sliceVariant.push_back(static_cast<std::uint8_t>(variant));
        }
    });
    for (std::size_t chunk = 0u; chunk < chooseSlices; ++chunk) {
        drawn.insert(drawn.end(), window.sliceDrawn[chunk].begin(), window.sliceDrawn[chunk].end());
        window.variant.insert(window.variant.end(), window.sliceVariant[chunk].begin(), window.sliceVariant[chunk].end());
        window.wanted.insert(window.wanted.end(), window.sliceWanted[chunk].begin(), window.sliceWanted[chunk].end());
        if (window.sliceMissing[chunk] != 0u) window.missing = true;
    }
    if (TraceGameWindows() && ++whyFrames % 40u == 0u)
        std::fprintf(stderr, "game-window others: not eligible %llu missing alone %llu missing whole %llu never %llu "
                     "headlight %llu\n", static_cast<unsigned long long>(why[0].exchange(0)),
                     static_cast<unsigned long long>(why[1].exchange(0)), static_cast<unsigned long long>(why[2].exchange(0)),
                     static_cast<unsigned long long>(why[3].exchange(0)), static_cast<unsigned long long>(why[4].exchange(0)));
    phase(3);
    // Their per-frame values, into this slot's words (in slices on the
    // workers); those whose values could not be made, the usual way.
    // (Once each here: the values' slices then find them current.)
    window.timedChanged = false;
    for (std::size_t at = 0u; at < window.timed.size(); ++at) {
        AuthoredWorldPass *pass = window.timed[at];
        const bool current = pass->UpdateUvFunctions(shaderFunctionAdapterTimeMs_, nullptr);
        if (!current || at >= window.timedVersions.size() || pass->LayersVersion() != window.timedVersions[at])
            window.timedChanged = true;
    }
    phase(7);
    std::byte *const data = slot.arena->Data();
    // The camera's values made by the GPU: this frame's view and projection
    // of each requirement (as ComputeKeptValues makes its inputs).
    GameValuesEmit emitBase;
    bool staticValues = false;
    // (A dispatch reserved here when none is live: it ends the pass begun.)
    bool gpuValues = false;
    if (gameValues_ && window.posesAddress != 0u && slot.address != 0u) {
        const bool live = gameValues_->Live();
        if (!live && TraceGameWindows() && gpu_->CurrentPass() != nullptr && gpu_->Vulkan().Current()->OnSlotLane() == false)
            std::fprintf(stderr, "game-values: reserved inside a pass (ended)\n");
        gpuValues = live || gameValues_->Reserve();
    }
    if (gpuValues) {
        window.frameViews.assign(window.requirements.size(), ~0u);
        window.frameProjections.assign(window.requirements.size(), ~0u);
        window.frameConstants.assign(window.requirements.size(), ~0u);
        window.frameMasks.assign(window.requirements.size() * window.maskSizes.size(), ~0u);
        const glm::mat4 &view = capture ? *frame.pass.water.view : frame.camera.view;
        const auto viewPose = NativeVisualViewPose(view);
        static const std::vector<LightCandidate> noLights;
        for (std::size_t at = 0u; at < window.requirements.size(); ++at) {
            const auto &instance = *win.master[window.requirementInstance[at]];
            GameDrawSetup setup;
            setup.instance = &instance;
            setup.instanceIndex = static_cast<std::size_t>(&instance - scene_->instances.data());
            setup.material = &scene_->materials[instance.materialIndex];
            setup.sourceMesh = &scene_->meshes[instance.meshIndex];
            setup.mesh = &geometry_.meshes[instance.meshIndex];
            setup.corpusLights = &noLights;
            setup.projectionRequirements = window.requirements[at];
            setup.instanceNativeProjection = capture ? &frame.pass.water.capture->nativeProjection
                    : frame.pass.vdepCapture ? &frame.nativeVdepProjection : &frame.camera.nativeProjection;
            const NativeWorldShaderInputs inputs = GameDrawInputs(setup, frame, false);
            if (inputs.fog.enabled && inputs.fog.mode != 3u) continue;
            GameValuesGpu::View made;
            made.pose = viewPose;
            made.eye = inputs.eye;
            made.fogMode = inputs.fog.enabled ? 2u : 0u;
            made.fogA = inputs.fog.inverseSpan;
            made.fogB = inputs.fog.end;
            window.frameViews[at] = gameValues_->AddView(made);
            std::array<float, 16> projection{};
            std::copy(inputs.projection.begin(), inputs.projection.end(), projection.begin());
            window.frameProjections[at] = gameValues_->AddMatrix(projection);
            // GbxZBufferScale (140): the same for each draw.
            {
                const NativeWorldShaderConstants producer(inputs);
                NativeAuthoredValueRequest request;
                request.bank = AuthoredConstantBank::Float;
                request.definition = 140u;
                request.name = NativeAuthoredBuiltinRegistry()[140u].name;
                std::array<NativeAuthoredWords, 1> value{};
                if (producer(request, value.data(), 1u)) {
                    std::array<float, 16> entry{};
                    std::memcpy(entry.data(), value.data(), sizeof value);
                    window.frameConstants[at] = gameValues_->AddMatrix(entry);
                }
            }
            // The masks: the projection the mask reads (the screen's, else
            // the camera's), then its rows' scales.
            for (std::size_t mask = 0u; mask < window.maskSizes.size(); ++mask) {
                const auto &size = window.maskSizes[mask];
                if (size[0] == 0u || size[1] == 0u) continue;
                std::array<float, 16> screen = projection;
                if (inputs.screenProjection) std::copy(inputs.screenProjection->begin(), inputs.screenProjection->end(),
                                                       screen.begin());
                std::array<float, 16> scales{};
                for (std::size_t row = 0; row < 2; ++row) {
                    const double count = size[row] <= 0x7fffffffu ? static_cast<double>(size[row])
                            : NativeFloat::Add(static_cast<double>(size[row]) - 4294967296.0, 4294967296.0);
                    scales[row] = static_cast<float>(NativeFloat::Add(NativeFloat::Divide(1.0, count), 1.0));
                }
                const std::uint32_t first = gameValues_->AddMatrix(screen);
                const std::uint32_t second = gameValues_->AddMatrix(scales);
                if (first != ~0u && second == first + 1u)
                    window.frameMasks[at * window.maskSizes.size() + mask] = first;
            }
        }
        // The clouds' UV transforms (by material).
        window.frameClouds.assign(window.cloudMaterials.size(), ~0u);
        for (std::size_t at = 0u; at < window.cloudMaterials.size(); ++at) {
            const auto &cloudUv = materials_.cloudUvCaches[window.cloudMaterials[at]].Value();
            if (!cloudUv) continue;
            std::array<float, 16> entry{};
            std::copy(cloudUv->begin(), cloudUv->end(), entry.begin());
            window.frameClouds[at] = gameValues_->AddMatrix(entry);
        }
        emitBase.gpu = gameValues_.get();
        emitBase.requirements = window.requirements.data();
        emitBase.views = window.frameViews.data();
        emitBase.projections = window.frameProjections.data();
        emitBase.count = window.requirements.size();
        emitBase.constants = window.frameConstants.data();
        emitBase.masks = window.frameMasks.data();
        emitBase.maskSizes = window.maskSizes.data();
        emitBase.maskCount = window.maskSizes.size();
        // The slots' kept tasks: this frame's table (per requirement its
        // view, projection, constant and masks; then the clouds).
        const std::size_t stride = 3u + window.maskSizes.size();
        std::vector<std::uint32_t> &table = window.frameTable;
        table.assign(2u + window.requirements.size() * stride + window.cloudMaterials.size(), ~0u);
        table[0] = static_cast<std::uint32_t>(stride);
        table[1] = static_cast<std::uint32_t>(window.requirements.size() * stride);
        window.frameReady.assign(window.requirements.size(), 0u);
        for (std::size_t at = 0u; at < window.requirements.size(); ++at) {
            std::uint32_t *entry = table.data() + 2u + at * stride;
            entry[0] = window.frameViews[at];
            entry[1] = window.frameProjections[at];
            entry[2] = window.frameConstants[at];
            bool ready = entry[0] != ~0u && entry[1] != ~0u && entry[2] != ~0u;
            for (std::size_t mask = 0u; mask < window.maskSizes.size(); ++mask) {
                entry[3u + mask] = window.frameMasks[at * window.maskSizes.size() + mask];
                const auto &size = window.maskSizes[mask];
                ready = ready && (entry[3u + mask] != ~0u || size[0] == 0u || size[1] == 0u);
            }
            window.frameReady[at] = ready ? 1u : 0u;
        }
        std::copy(window.frameClouds.begin(), window.frameClouds.end(),
                  table.begin() + 2 + static_cast<std::ptrdiff_t>(window.requirements.size() * stride));
        if (slot.taskCount != 0u) {
            const std::uint32_t word = gameValues_->AddWords(table.data(), static_cast<std::uint32_t>(table.size()));
            staticValues = word != ~0u && gameValues_->AddJob(slot.tasksAddress, slot.taskCount, word);
        }
        emitBase.arenaData = data;
        emitBase.arenaAddress = slot.address;
    }
    std::vector<std::uint8_t> &made = window.made;
    made.assign(drawn.size(), 0u);
    static std::atomic<std::uint64_t> valuesNs{0}, valuesCount{0};
    frame.scheduler.Chunks(drawn.size(), 64u, [&](std::size_t, std::size_t first, std::size_t last) {
        const auto chunkStart = phase.on ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        struct Tally {
            bool on;
            std::chrono::steady_clock::time_point start;
            std::size_t count;
            ~Tally() {
                if (!on) return;
                valuesNs += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now() - start).count());
                valuesCount += count;
            }
        } tally{phase.on, chunkStart, last - first};
        for (std::size_t at = first; at < last; ++at) {
            const std::uint32_t index = drawn[at];
            const auto &instance = *win.master[index];
            const auto instanceIndex = static_cast<std::size_t>(&instance - scene_->instances.data());
            const GameWindow::Variant &held = window.instances[index].variants[window.variant[at]];
            // (Its values all made from the slot's kept tasks.)
            if (staticValues && held.gpuValues && !(held.timed && window.timedChanged) &&
                    window.frameReady[held.requirement] != 0u &&
                    (held.cloudSlot == ~0u || window.frameClouds[held.cloudSlot] != ~0u)) {
                made[at] = 1u;
                continue;
            }
            const glm::mat4 model = frame.poses.Model(instance);
            GameValuesEmit emit = emitBase;
            bool emitting = gpuValues && held.posesOffset != ~0u;
            if (emitting && held.fromModel) {
                const auto world = NativeVisualWorldPose(model);
                emitting = std::memcmp(world.data(), window.posesHost.data() + held.posesOffset + 12u,
                                       sizeof world) == 0;
            }
            if (emitting) {
                emit.poses = window.posesAddress + static_cast<VkDeviceAddress>(held.posesOffset) * sizeof(float);
                emit.chain = held.chain;
                emit.cloud = held.cloudSlot != ~0u ? window.frameClouds[held.cloudSlot] : ~0u;
            }
            made[at] = ComputeKeptValues(*held.entry, instance, frame, instanceIndex, model, capture,
                                         [&](std::size_t add) -> std::uint32_t * {
                const GameWindow::Draw &draw = window.draws[held.firstDraw + add];
                const GameWindow::Run &run = window.runs[draw.run];
                return reinterpret_cast<std::uint32_t *>(data + slot.slotOffsets[draw.run] +
                        static_cast<std::size_t>(draw.index) * run.program->SlotUnits() * 16u);
            }, emitting ? &emit : nullptr) ? 1u : 0u;
        }
    });
    if (gpuValues) gameValues_->Publish();
    phase(4);
    if (phase.on && valuesCount.load() > 200000u) {
        std::fprintf(stderr, "game-window values: %.3f us per instance (CPU)\n",
                     static_cast<double>(valuesNs.exchange(0)) / 1000.0 / static_cast<double>(valuesCount.exchange(0)));
    }
    // The runs' commands: their visible draws, in their order.
    std::fill(window.counts.begin(), window.counts.end(), 0u);
    for (std::size_t at = 0u; at < drawn.size(); ++at) {
        if (made[at] == 0u) continue;
        const std::uint32_t index = drawn[at];
        window.drawing[index] = 1u;
        const GameWindow::Variant &held = window.instances[index].variants[window.variant[at]];
        if (held.entry->packedGroup >= 0 && window.variant[at] == 1u)
            packedDraws_.drawn[static_cast<std::size_t>(held.entry->packedGroup)].store(packedDraws_.list,
                                                                                     std::memory_order_relaxed);
        // (A tweened mesh's: its vertices this frame's.)
        const std::int32_t tweenShift = held.entry->tween ? TweenShift(*held.entry, *win.master[index], frame) : 0;
        for (std::uint32_t draw = 0u; draw < held.draws; ++draw) {
            const GameWindow::Draw &which = window.draws[held.firstDraw + draw];
            const GameWindow::Run &run = window.runs[which.run];
            auto *commands = reinterpret_cast<VkDrawIndexedIndirectCommand *>(data + slot.commandOffsets[which.run]);
            // (Built here, stored once: the mapped memory is never read.)
            VkDrawIndexedIndirectCommand command = run.commands[which.index];
            command.vertexOffset += tweenShift;
            commands[window.counts[which.run]++] = command;
        }
    }
    std::memcpy(data + slot.countsOffset, window.counts.data(), window.counts.size() * sizeof(std::uint32_t));
    slot.arena->Flush();
    // The others, in the master's order.
    lists_.drawFrameLists.visibleInstances.clear();
    std::vector<const sandbox::PhysicsSandboxRenderInstance *> &others = lists_.drawFrameLists.visibleInstances;
    for (const std::uint32_t index : window.visibleIndex)
        if (window.drawing[index] == 2u) others.push_back(win.master[index]);
    if (TraceGameWindows() && &win.resident == &resident_.mainAlphaTest && slot.drawnFrame == ~std::uint64_t(0))
        std::fprintf(stderr, "game-window cached alpha: slot %u, %zu instances, %zu runs\n",
                     slotIndex, drawn.size(), window.runs.size());
    slot.drawnFrame = frameNumber;
    phase(5);
    // The recording, into segments of its own (main goes on after them),
    // in slices on the workers: each of the log's states is whole, so a
    // segment may begin at any of its draws.
    win.main.RecordInto(nullptr);
    vk::Pass &pass = gpu_->EnsurePass();
    const std::size_t logDraws = slot.log.draws.size();
    // Its log's commands kept for this pass (formats, texture table): their
    // draws read the runs' counts, so they are recorded once.
    std::uint64_t keptKey = 0xcbf29ce484222325ull;
    {
        vk::PipelineDesc formats{};
        pass.Describe(&formats);
        for (const std::uint64_t word : {static_cast<std::uint64_t>(vk::PipelineDescHash{}(formats)),
                 reinterpret_cast<std::uint64_t>(gpu_->Vulkan().Textures().Set()),
                 reinterpret_cast<std::uint64_t>(slot.arena.get()), static_cast<std::uint64_t>(logDraws)})
            keptKey = (keptKey ^ word) * 0x100000001b3ull;
        keptKey |= 1u;
    }
    if (slot.kept == VK_NULL_HANDLE || slot.keptKey != keptKey) {
        RetireGameWindowCommands(slot.kept, slot.keptEpoch);
        slot.kept = VK_NULL_HANDLE;
        vk::Device &device = gpu_->GetDevice();
        if (gameWindowPool_ == VK_NULL_HANDLE) {
            VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            info.queueFamilyIndex = device.QueueFamily();
            vk::Check(vkCreateCommandPool(device.Handle(), &info, nullptr, &gameWindowPool_), "Create game window pool");
        }
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = gameWindowPool_;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
        allocate.commandBufferCount = 1u;
        vk::Check(vkAllocateCommandBuffers(device.Handle(), &allocate, &slot.kept), "Allocate game window commands");
        VkCommandBufferInheritanceRenderingInfoKHR rendering{};
        pass.Inheritance(&rendering);
        VkCommandBufferInheritanceInfo inheritance{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
        inheritance.pNext = &rendering;
        inheritance.occlusionQueryEnable = device.Capabilities().inheritedQueries;
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
        begin.pInheritanceInfo = &inheritance;
        vk::Check(vkBeginCommandBuffer(slot.kept, &begin), "Begin game window commands");
        vk::Recorder recorder;
        recorder.BeginPersistent(gpu_->Vulkan(), slot.kept);
        std::vector<std::uint32_t> most(logDraws);
        std::vector<VkDeviceSize> countOffsets(logDraws);
        for (std::size_t run = 0u; run < logDraws; ++run) {
            most[run] = std::max<std::uint32_t>(window.runs[run].draws, 1u);
            countOffsets[run] = slot.countsOffset + run * sizeof(std::uint32_t);
        }
        recorder.Replay(slot.log, 0u, logDraws, most.data(), slot.arena->Handle(), countOffsets.data());
        vk::Check(vkEndCommandBuffer(slot.kept), "End game window commands");
        slot.keptKey = keptKey;
        slot.keptEpoch = gameWindowPoolEpoch_;
    }
    pass.Execute(slot.kept);
    if (TraceGameWindows()) {
        static std::atomic<std::uint64_t> frames{0};
        if (++frames % 100u == 0u) {
            std::size_t commands = 0u, runs = 0u;
            for (const std::uint32_t count : window.counts) {
                commands += count;
                runs += count != 0u;
            }
            std::fprintf(stderr, "game-window: %zu draws in %zu of %zu runs, %zu others\n", commands, runs,
                         window.runs.size(), others.size());
        }
    }
    phase(6);
    // The others the usual way (their kept draws keyed by the window's start).
    if (!others.empty()) {
        gameKeyState_ = &start;
        packedChosen_ = true;
        DrawInstances(frame, others);
        packedChosen_ = false;
        gameKeyState_ = nullptr;
    }
    phase(7);
    phase.Report();
    return true;
}

struct Renderer::TimedUpdates {
    std::mutex mutex;
    std::condition_variable wake, done;
    // Every game window's timed passes (for the resources they were made
    // with), and what the thread brings to which time.
    std::uint64_t generation = ~std::uint64_t(0);
    std::unordered_set<const AuthoredWorldPass *> known;
    std::vector<std::shared_ptr<AuthoredWorldPass>> passes, work;
    std::uint32_t timeMs = 0u;
    bool pending = false, busy = false, stop = false;
    std::thread thread;

    TimedUpdates() {
        thread = std::thread([this] {
            std::unique_lock<std::mutex> lock(mutex);
            for (;;) {
                wake.wait(lock, [this] { return pending || stop; });
                if (stop) return;
                pending = false;
                busy = true;
                const std::uint32_t time = timeMs;
                lock.unlock();
                for (const auto &pass : work) (void)pass->UpdateUvFunctions(time, nullptr);
                lock.lock();
                work.clear();
                busy = false;
                done.notify_all();
            }
        });
    }
    ~TimedUpdates() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stop = true;
        }
        wake.notify_all();
        thread.join();
    }
    void Wait() {
        std::unique_lock<std::mutex> lock(mutex);
        done.wait(lock, [this] { return !pending && !busy; });
        work.clear();
    }
};

void Renderer::TimedUpdatesDeleter::operator()(TimedUpdates *updates) const {
    delete updates;
}

void Renderer::NoteTimedPasses(const GameWindow &window) {
    if (!timedUpdates_) timedUpdates_.reset(new TimedUpdates);
    TimedUpdates &updates = *timedUpdates_;
    std::lock_guard<std::mutex> lock(updates.mutex);
    if (updates.generation != gpu_->ResourceGeneration()) {
        updates.generation = gpu_->ResourceGeneration();
        updates.known.clear();
        updates.passes.clear();
    }
    for (const GameWindow::Instance &instance : window.instances)
        for (const GameWindow::Variant &held : instance.variants)
            if (held.state == GameWindow::Kept)
                for (const GameSlotTimed &timed : held.entry->timed)
                    if (updates.known.insert(timed.pass.get()).second) updates.passes.push_back(timed.pass);
}

void Renderer::StartTimedUpdates() {
    if (!timedUpdates_ || gpu_ == nullptr) return;
    TimedUpdates &updates = *timedUpdates_;
    updates.Wait();
    std::lock_guard<std::mutex> lock(updates.mutex);
    if (updates.generation != gpu_->ResourceGeneration() || updates.passes.empty()) return;
    updates.work = updates.passes;
    updates.timeMs = shaderFunctionAdapterTimeMs_;
    updates.pending = true;
    updates.wake.notify_all();
}

void Renderer::FinishTimedUpdates() {
    if (timedUpdates_) timedUpdates_->Wait();
}

void Renderer::RetireGameWindowCommands(VkCommandBuffer commands, std::uint64_t epoch) {
    // (One of a pool since destroyed: freed with it.)
    if (commands == VK_NULL_HANDLE || epoch != gameWindowPoolEpoch_ || gameWindowPool_ == VK_NULL_HANDLE) return;
    const VkDevice device = gpu_->GetDevice().Handle();
    const VkCommandPool pool = gameWindowPool_;
    gpu_->Vulkan().Retire([device, pool, commands] { vkFreeCommandBuffers(device, pool, 1u, &commands); });
}

}  // namespace foreverviewer
