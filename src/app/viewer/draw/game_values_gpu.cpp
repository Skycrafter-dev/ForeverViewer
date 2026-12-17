#include "app/viewer/draw/game_values_gpu.h"

#include "app/vk/gpu.h"
#include "app/vk/kernels.h"

#include <algorithm>
#include <cstring>
#include <numeric>
#include <string>

namespace foreverviewer {

namespace {

// Room per frame: tasks, views and matrices.
constexpr std::uint32_t MaxTasks = 1u << 17u;
constexpr std::uint32_t TaskWords = 8u;
// EndPass may submit several times in one frame. A new dispatch cannot
// share a flush atom with one the device may already be reading: not the
// dispatch header, nor a task, view or matrix. Vulkan's nonCoherentAtomSize
// is a power of two, at most 256 bytes.
constexpr std::uint32_t AtomWords = 256u / 4u;
constexpr std::uint32_t NextAtom(std::uint32_t count, std::uint32_t words) {
    const auto period = AtomWords / std::gcd(AtomWords, words);
    return (count + period - 1u) / period * period;
}
// Each dispatch: first task and count, indirect x/y/z, then each job's
// tasks address, count and table word. The tasks follow all the headers.
constexpr std::uint32_t MaxReservations = 32u;
constexpr std::uint32_t MaxJobs = 16u;
constexpr std::uint32_t JobsWord = 4u;
constexpr std::uint32_t JobStride = NextAtom(JobsWord + 4u + MaxJobs * 4u, 1u);
constexpr std::uint32_t HeaderWords = MaxReservations * JobStride;
constexpr std::uint32_t MaxViews = 1024u;
constexpr std::uint32_t ViewWords = 20u;
constexpr std::uint32_t MaxMatrices = 16384u;
constexpr std::uint32_t MatricesWord = MaxViews * ViewWords;
static_assert(NextAtom(MaxTasks, TaskWords) == MaxTasks);
static_assert(NextAtom(MaxViews, ViewWords) == MaxViews);
static_assert(NextAtom(MaxMatrices, 16u) == MaxMatrices);
static_assert(HeaderWords % AtomWords == 0u && MatricesWord % AtomWords == 0u);

// The native arithmetic (NativeVisualTransform::Compose and Project,
// NativeShaderTransform::Transform): binary32, in its order, no fused
// operations (precise).
const char *const Source = R"glsl(#version 460
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
layout(local_size_x = 64) in;
layout(set = 0, binding = 0, std430) readonly buffer Tasks { uint words[]; } tasks;
layout(set = 0, binding = 2, std430) readonly buffer Table { uint words[]; } table;
layout(push_constant) uniform Push { uint matrices; uint reservation; uint mode; } push;
layout(buffer_reference, std430, buffer_reference_align = 4) buffer Words { float v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer Poses { float v[]; };

float T(uint at) { return uintBitsToFloat(table.words[at]); }

// Compose(local, parent): parent * local (GmIso4::SetMult).
void Compose(in float l[12], inout float p[12]) {
    float r[12];
    for (uint row = 0u; row < 3u; ++row) {
        for (uint column = 0u; column < 3u; ++column) {
            precise float value = (p[row * 3u] * l[column] + p[row * 3u + 1u] * l[3u + column]) +
                    p[row * 3u + 2u] * l[6u + column];
            r[row * 3u + column] = value;
        }
        precise float translation = ((p[row * 3u + 1u] * l[10] + p[row * 3u] * l[9]) + p[row * 3u + 2u] * l[11]) +
                p[9u + row];
        r[9u + row] = translation;
    }
    p = r;
}

// A task: `view` and `matrix` the table words of its view and entry.
void Run(Words destination, Poses poses, uint kind, uint chain, uint view, uint matrix) {
    if (kind == 1u) {
        // The eye through the inverse world pose (Transform, translated).
        const float e0 = T(view + 12u), e1 = T(view + 13u), e2 = T(view + 14u);
        for (uint row = 0u; row < 3u; ++row) {
            precise float value = ((poses.v[row * 3u] * e0 + poses.v[row * 3u + 1u] * e1) + poses.v[row * 3u + 2u] * e2) +
                    poses.v[9u + row];
            destination.v[row] = value;
        }
        destination.v[3] = 1.0;
        return;
    }
    if (kind == 4u) {
        for (uint i = 0u; i < chain * 4u; ++i) destination.v[i] = T(matrix + i);
        return;
    }
    if (kind == 6u) {
        // NativeShaderUvCompose(generated, transform), its rows' entries.
        const uint g = 12u + chain * 12u;
        float a[12];
        for (uint i = 0u; i < 12u; ++i) a[i] = poses.v[g + i];
        const float b0 = T(matrix), b1 = T(matrix + 1u), b3 = T(matrix + 2u), b4 = T(matrix + 3u);
        const float b9 = T(matrix + 4u), b10 = T(matrix + 5u);
        const float b2 = 0.0, b5 = 0.0;
        precise float r0 = (b0 * a[0] + a[3] * b1) + a[6] * b2;
        precise float r1 = (b0 * a[1] + a[4] * b1) + a[7] * b2;
        precise float r2 = (b0 * a[2] + a[5] * b1) + a[8] * b2;
        precise float r3 = (b4 * a[3] + b3 * a[0]) + b5 * a[6];
        precise float r4 = (b4 * a[4] + a[1] * b3) + b5 * a[7];
        precise float r5 = (b4 * a[5] + b3 * a[2]) + b5 * a[8];
        precise float r9 = ((a[10] * b1 + a[9] * b0) + a[11] * b2) + b9;
        precise float r10 = ((b4 * a[10] + b3 * a[9]) + b5 * a[11]) + b10;
        destination.v[0] = r0; destination.v[1] = r1; destination.v[2] = r2; destination.v[3] = r9;
        destination.v[4] = r3; destination.v[5] = r4; destination.v[6] = r5; destination.v[7] = r10;
        return;
    }
    // The model-view: the view composed with the chain, innermost last.
    float m[12];
    for (uint i = 0u; i < 12u; ++i) m[i] = T(view + i);
    for (uint link = 0u; link < chain; ++link) {
        float l[12];
        for (uint i = 0u; i < 12u; ++i) l[i] = poses.v[12u + link * 12u + i];
        Compose(l, m);
    }
    if (kind == 2u) {
        const uint mode = table.words[view + 15u];
        const float a = T(view + 16u), b = T(view + 17u);
        if (mode == 0u) {
            destination.v[0] = 0.0; destination.v[1] = 0.0; destination.v[2] = 0.0; destination.v[3] = 1.0;
        } else if (mode == 1u) {
            for (uint axis = 0u; axis < 3u; ++axis) {
                precise float value = a * m[6u + axis];
                destination.v[axis] = value;
            }
            precise float w = a * m[11];
            destination.v[3] = w;
        } else {
            for (uint axis = 0u; axis < 3u; ++axis) {
                precise float value = (-a) * m[6u + axis];
                destination.v[axis] = value;
            }
            precise float w = a * (b + (-m[11]));
            destination.v[3] = w;
        }
        return;
    }
    if (kind == 3u) {
        destination.v[0] = m[6]; destination.v[1] = m[7]; destination.v[2] = m[8]; destination.v[3] = m[11];
        return;
    }
    // Project(model-view, matrix): the matrix times the expanded pose.
    const float visual[16] = float[16](m[0], m[1], m[2], m[9], m[3], m[4], m[5], m[10], m[6], m[7], m[8], m[11],
                                       0.0, 0.0, 0.0, 1.0);
    float projected[16];
    for (uint row = 0u; row < 4u; ++row) {
        const float p0 = T(matrix + row * 4u), p1 = T(matrix + row * 4u + 1u);
        const float p2 = T(matrix + row * 4u + 2u), p3 = T(matrix + row * 4u + 3u);
        for (uint column = 0u; column < 4u; ++column) {
            precise float value = ((p0 * visual[column] + p1 * visual[4u + column]) + p2 * visual[8u + column]) +
                    p3 * visual[12u + column];
            projected[row * 4u + column] = value;
        }
    }
    if (kind == 0u) {
        for (uint i = 0u; i < 16u; ++i) destination.v[i] = projected[i];
        return;
    }
    // The mask's rows (NativeWorldShaderConstants case 118, a mask receiver).
    for (uint row = 0u; row < 2u; ++row) {
        const float scale = T(matrix + 16u + row);
        for (uint column = 0u; column < 4u; ++column) {
            precise float w = scale * projected[12u + column];
            precise float shifted = w + (row == 1u ? -projected[4u + column] : projected[column]);
            precise float value = shifted * 0.5;
            destination.v[row * 4u + column] = value;
        }
    }
    for (uint column = 0u; column < 4u; ++column) {
        destination.v[8u + column] = 0.0;
        destination.v[12u + column] = projected[12u + column];
    }
}

const uint TaskBase = HEADER_WORDS;
const uint JobsWord = JOBS_WORD;
const uint JobStride = JOB_STRIDE;
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer StaticWords { uint w[]; };

void main() {
    if (push.mode == 0u) {
        const uint id = gl_GlobalInvocationID.x + gl_GlobalInvocationID.y * gl_NumWorkGroups.x * 64u;
        if (id >= tasks.words[push.reservation * JobStride + 1u]) return;
        const uint at = TaskBase + (tasks.words[push.reservation * JobStride] + id) * 8u;
        if (tasks.words[at + 4u] > 6u) return;
        Run(Words(uvec2(tasks.words[at], tasks.words[at + 1u])), Poses(uvec2(tasks.words[at + 2u], tasks.words[at + 3u])),
            tasks.words[at + 4u], tasks.words[at + 5u], tasks.words[at + 6u] * 20u,
            push.matrices + tasks.words[at + 7u] * 16u);
        return;
    }
    // A window's kept tasks through its table.
    const uint job = JobsWord + push.reservation * JobStride + 4u + gl_WorkGroupID.y * 4u;
    const uint id = gl_GlobalInvocationID.x;
    if (id >= tasks.words[job + 2u]) return;
    StaticWords list = StaticWords(uvec2(tasks.words[job], tasks.words[job + 1u]));
    const uint tw = tasks.words[job + 3u];
    const uint at = id * 8u;
    const uint kind = list.w[at + 4u], chain = list.w[at + 5u];
    const uint requirement = list.w[at + 6u], selector = list.w[at + 7u];
    const uint stride = table.words[tw];
    const uint entry = tw + 2u + requirement * stride;
    const uint view = table.words[entry];
    uint matrix = ~0u;
    if (kind == 0u) matrix = table.words[entry + 1u];
    else if (kind == 4u) matrix = table.words[entry + 2u];
    else if (kind == 5u) matrix = table.words[entry + 3u + selector];
    else if (kind == 6u) matrix = table.words[tw + 2u + table.words[tw + 1u] + selector];
    if (view == ~0u || ((kind == 0u || kind >= 4u) && matrix == ~0u)) return;
    Run(Words(uvec2(list.w[at], list.w[at + 1u])), Poses(uvec2(list.w[at + 2u], list.w[at + 3u])), kind,
        kind == 4u ? 1u : chain, view * 20u, push.matrices + (matrix == ~0u ? 0u : matrix) * 16u);
}
)glsl";

}  // namespace

GameValuesGpu::GameValuesGpu(vk::Gpu &gpu) : gpu_(gpu) {}

GameValuesGpu::~GameValuesGpu() = default;

bool GameValuesGpu::Reserve() {
    vk::Frame *current = gpu_.Vulkan().Current();
    if (current == nullptr || !gpu_.GetDevice().Capabilities().bufferDeviceAddress) return false;
    if (current->OnSlotLane()) return false;
    if (Live()) return true;
    if (reservedFrame_ != current->Number()) {
        reservedFrame_ = current->Number();
        slot_ = static_cast<std::uint32_t>(reservedFrame_ % vk::FramesInFlight);
        Slot &slot = slots_[slot_];
        if (!slot.tasks) {
            slot.tasks = std::make_unique<vk::Arena>(gpu_.Vulkan(), (HeaderWords + MaxTasks * TaskWords) * 4u);
            slot.table = std::make_unique<vk::Arena>(gpu_.Vulkan(), (MatricesWord + MaxMatrices * 16u) * 4u);
        }
        taskCount_.store(0u, std::memory_order_relaxed);
        viewCount_ = matrixCount_ = 0u;
        reservations_ = 0u;
    }
    live_ = false;
    if (reservations_ >= MaxReservations) return false;
    if (pipeline_ == VK_NULL_HANDLE) {
        std::string source = Source;
        const auto put = [&](const char *name, std::uint32_t value) {
            const std::size_t at = source.find(name);
            source.replace(at, std::strlen(name), std::to_string(value) + "u");
        };
        put("HEADER_WORDS", HeaderWords);
        put("JOBS_WORD", JobsWord);
        put("JOB_STRIDE", JobStride);
        pipeline_ = gpu_.GetKernels().GetSource("game-values", source);
    }
    const std::uint32_t reservation = reservations_++;
    // A previous AddTasks that ran out of room may have advanced the
    // counter past MaxTasks. A later reservation must still publish zero,
    // never an unsigned underflow interpreted as a full dispatch.
    first_ = NextAtom(std::min(taskCount_.load(std::memory_order_relaxed), MaxTasks), TaskWords);
    taskCount_.store(first_, std::memory_order_relaxed);
    firstView_ = viewCount_ = NextAtom(viewCount_, ViewWords);
    firstMatrix_ = matrixCount_ = NextAtom(matrixCount_, 16u);
    auto *header = reinterpret_cast<std::uint32_t *>(slots_[slot_].tasks->Data()) + reservation * JobStride;
    header[0] = first_;
    header[1] = 0u;
    VkCommandBuffer commands = gpu_.Outside();
    VkMemoryBarrier before{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    before.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
    before.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                         0u, 1u, &before, 0u, nullptr, 0u, nullptr);
    const std::uint32_t push[3] = {MatricesWord, reservation, 0u};
    gpu_.GetKernels().Run(commands, pipeline_, {slots_[slot_].tasks->Handle(), VK_NULL_HANDLE, slots_[slot_].table->Handle()},
                          push, sizeof push, MaxTasks / 64u);
    // The windows' kept tasks (AddJob): as many groups as their longest
    // list, a row per job, written before the commands are submitted.
    auto *jobs = header + JobsWord;
    jobs[0] = 0u;
    jobs[1] = 0u;
    jobs[2] = 1u;
    jobs_ = jobGroups_ = 0u;
    // A speculative reservation may be submitted without any window.
    // Even in that case publish an empty header, not last frame's counts.
    slots_[slot_].tasks->Flush(reservation * JobStride * 4u, (JobsWord + 4u) * 4u);
    const std::uint32_t jobPush[3] = {MatricesWord, reservation, 1u};
    gpu_.GetKernels().RunIndirect(commands, pipeline_,
                                  {slots_[slot_].tasks->Handle(), VK_NULL_HANDLE, slots_[slot_].table->Handle()}, jobPush,
                                  sizeof jobPush, slots_[slot_].tasks->Handle(),
                                  static_cast<VkDeviceSize>(JobsWord + reservation * JobStride) * 4u);
    // The draws read what it wrote (slot words: storage, both stages).
    VkMemoryBarrier after{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    after.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    after.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0u, 1u, &after,
                         0u, nullptr, 0u, nullptr);
    reservedSubmissions_ = current->Submissions();
    live_ = true;
    return true;
}

bool GameValuesGpu::Live() const {
    const vk::Frame *current = gpu_.Vulkan().Current();
    return live_ && current != nullptr && reservedFrame_ == current->Number() &&
           current->Submissions() == reservedSubmissions_ && current->OnSlotLane() == false;
}

std::uint32_t GameValuesGpu::AddView(const View &view) {
    if (viewCount_ >= MaxViews) return ~0u;
    auto *words = reinterpret_cast<std::uint32_t *>(slots_[slot_].table->Data()) + viewCount_ * ViewWords;
    std::memcpy(words, view.pose.data(), 12u * 4u);
    std::memcpy(words + 12u, view.eye.data(), 3u * 4u);
    words[15] = view.fogMode;
    std::memcpy(words + 16u, &view.fogA, 4u);
    std::memcpy(words + 17u, &view.fogB, 4u);
    return viewCount_++;
}

std::uint32_t GameValuesGpu::AddMatrix(const std::array<float, 16> &matrix) {
    if (matrixCount_ >= MaxMatrices) return ~0u;
    auto *words = reinterpret_cast<std::uint32_t *>(slots_[slot_].table->Data()) + MatricesWord + matrixCount_ * 16u;
    std::memcpy(words, matrix.data(), 16u * 4u);
    return matrixCount_++;
}

bool GameValuesGpu::AddTasks(const Task *tasks, std::uint32_t count) {
    if (count == 0u) return true;
    const std::uint32_t first = taskCount_.fetch_add(count, std::memory_order_relaxed);
    if (first >= MaxTasks || count > MaxTasks - first) {
        // (Those of them before the end: nothing.)
        auto *words = reinterpret_cast<std::uint32_t *>(slots_[slot_].tasks->Data()) + HeaderWords;
        for (std::uint32_t at = first; at < MaxTasks; ++at) words[static_cast<std::size_t>(at) * TaskWords + 4u] = None;
        return false;
    }
    std::uint32_t staged[16u * TaskWords];
    auto *base = reinterpret_cast<std::uint32_t *>(slots_[slot_].tasks->Data()) + HeaderWords;
    for (std::uint32_t done = 0u; done < count;) {
        const std::uint32_t batch = std::min(count - done, 16u);
        for (std::uint32_t at = 0u; at < batch; ++at) {
            const Task &task = tasks[done + at];
            std::uint32_t *words = staged + at * TaskWords;
            std::memcpy(words, &task.destination, 8u);
            std::memcpy(words + 2u, &task.poses, 8u);
            words[4] = task.kind;
            words[5] = task.chain;
            words[6] = task.view;
            words[7] = task.matrix;
        }
        std::memcpy(base + static_cast<std::size_t>(first + done) * TaskWords, staged, batch * TaskWords * 4u);
        done += batch;
    }
    return true;
}

bool GameValuesGpu::AddJob(VkDeviceAddress tasks, std::uint32_t count, std::uint32_t tableWord) {
    if (!Live() || jobs_ >= MaxJobs || count == 0u) return false;
    auto *jobs = reinterpret_cast<std::uint32_t *>(slots_[slot_].tasks->Data()) + JobsWord +
            (reservations_ - 1u) * JobStride;
    std::uint32_t *job = jobs + 4u + jobs_ * 4u;
    std::memcpy(job, &tasks, 8u);
    job[2] = count;
    job[3] = tableWord;
    ++jobs_;
    jobGroups_ = std::max(jobGroups_, (count + 63u) / 64u);
    // (Stores only: the mapped memory is written, never read back.)
    jobs[0] = jobGroups_;
    jobs[1] = jobs_;
    return true;
}

std::uint32_t GameValuesGpu::AddWords(const std::uint32_t *words, std::uint32_t count) {
    const std::uint32_t entries = (count + 15u) / 16u;
    if (entries == 0u || matrixCount_ + entries > MaxMatrices) return ~0u;
    const std::uint32_t word = MatricesWord + matrixCount_ * 16u;
    std::memcpy(reinterpret_cast<std::uint32_t *>(slots_[slot_].table->Data()) + word, words, count * 4u);
    matrixCount_ += entries;
    return word;
}

void GameValuesGpu::Publish() {
    if (!live_ || reservations_ == 0u) return;
    // (Stores only: the mapped memory is written, never read back.)
    const std::uint32_t count = std::min(taskCount_.load(std::memory_order_acquire), MaxTasks) - first_;
    const std::uint32_t base = (reservations_ - 1u) * JobStride;
    const auto &slot = slots_[slot_];
    reinterpret_cast<std::uint32_t *>(slot.tasks->Data())[base + 1u] = count;
    // This is the last point known to precede a possible mid-frame kick.
    // Flush this reservation only: earlier ones can be executing already.
    slot.table->Flush(firstView_ * ViewWords * 4u, (viewCount_ - firstView_) * ViewWords * 4u);
    slot.table->Flush((MatricesWord + firstMatrix_ * 16u) * 4u, (matrixCount_ - firstMatrix_) * 16u * 4u);
    slot.tasks->Flush((HeaderWords + first_ * TaskWords) * 4u, count * TaskWords * 4u);
    slot.tasks->Flush(base * 4u, (JobsWord + 4u + jobs_ * 4u) * 4u);
}

}  // namespace foreverviewer
