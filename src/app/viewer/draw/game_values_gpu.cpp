#include "app/viewer/draw/game_values_gpu.h"

#include "app/vk/gpu.h"
#include "app/vk/kernels.h"

#include <algorithm>
#include <cstring>

namespace foreverviewer {

namespace {

// Room per frame: tasks, views and matrices.
constexpr std::uint32_t MaxTasks = 1u << 17u;
constexpr std::uint32_t TaskWords = 8u;
// The dispatches' headers (first task, count), before the tasks.
constexpr std::uint32_t MaxReservations = 32u;
constexpr std::uint32_t HeaderWords = MaxReservations * 2u;
constexpr std::uint32_t MaxViews = 1024u;
constexpr std::uint32_t ViewWords = 20u;
constexpr std::uint32_t MaxMatrices = 16384u;
constexpr std::uint32_t MatricesWord = MaxViews * ViewWords;

// The native arithmetic (NativeVisualTransform::Compose and Project,
// NativeShaderTransform::Transform): binary32, in its order, no fused
// operations (precise).
const char *const Source = R"glsl(#version 460
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
layout(local_size_x = 64) in;
layout(set = 0, binding = 0, std430) readonly buffer Tasks { uint words[]; } tasks;
layout(set = 0, binding = 2, std430) readonly buffer Table { uint words[]; } table;
layout(push_constant) uniform Push { uint matrices; uint reservation; } push;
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

void main() {
    const uint id = gl_GlobalInvocationID.x + gl_GlobalInvocationID.y * gl_NumWorkGroups.x * 64u;
    if (id >= tasks.words[push.reservation * 2u + 1u]) return;
    const uint at = 64u + (tasks.words[push.reservation * 2u] + id) * 8u;
    if (tasks.words[at + 4u] > 6u) return;
    Words destination = Words(uvec2(tasks.words[at], tasks.words[at + 1u]));
    Poses poses = Poses(uvec2(tasks.words[at + 2u], tasks.words[at + 3u]));
    const uint kind = tasks.words[at + 4u], chain = tasks.words[at + 5u];
    const uint view = tasks.words[at + 6u] * 20u, matrix = push.matrices + tasks.words[at + 7u] * 16u;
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
    if (pipeline_ == VK_NULL_HANDLE) pipeline_ = gpu_.GetKernels().GetSource("game-values", Source);
    const std::uint32_t reservation = reservations_++;
    first_ = taskCount_.load(std::memory_order_relaxed);
    auto *header = reinterpret_cast<std::uint32_t *>(slots_[slot_].tasks->Data()) + reservation * 2u;
    header[0] = first_;
    header[1] = 0u;
    VkCommandBuffer commands = gpu_.Outside();
    VkMemoryBarrier before{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    before.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
    before.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 1u, &before, 0u, nullptr, 0u, nullptr);
    const std::uint32_t push[2] = {MatricesWord, reservation};
    gpu_.GetKernels().Run(commands, pipeline_, {slots_[slot_].tasks->Handle(), VK_NULL_HANDLE, slots_[slot_].table->Handle()},
                          push, sizeof push, MaxTasks / 64u);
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
    if (first + count > MaxTasks) {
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

void GameValuesGpu::Publish() {
    if (!live_ || reservations_ == 0u) return;
    // (Stores only: the mapped memory is written, never read back.)
    const std::uint32_t count = std::min(taskCount_.load(std::memory_order_acquire), MaxTasks) - first_;
    reinterpret_cast<std::uint32_t *>(slots_[slot_].tasks->Data())[(reservations_ - 1u) * 2u + 1u] = count;
}

void GameValuesGpu::Finish() {
    const vk::Frame *current = gpu_.Vulkan().Current();
    if (current == nullptr || reservedFrame_ != current->Number()) return;
    slots_[slot_].tasks->Flush();
    slots_[slot_].table->Flush();
}

}  // namespace foreverviewer
