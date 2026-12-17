#include "app/vk/frame.h"

#include "app/vk/load_profile.h"
#include "app/vk/program.h"

#include <filesystem>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <cstring>

namespace foreverviewer::vk {

namespace {

// A frame's data ring grows by blocks of this size (more for larger
// allocations); FOREVERVIEWER_RING_MB=N: N MB.
VkDeviceSize RingBlockBytes() {
    static const VkDeviceSize bytes = [] {
        const char *value = std::getenv("FOREVERVIEWER_RING_MB");
        const long megabytes = value != nullptr ? std::atol(value) : 0;
        return static_cast<VkDeviceSize>(megabytes > 0 ? megabytes : 64) << 20u;
    }();
    return bytes;
}
// A recorder's chunks of the ring start small (a frame has many short
// segments) and double as it keeps drawing.
constexpr VkDeviceSize FirstRingChunk = 16u << 10u;
constexpr VkDeviceSize LastRingChunk = 1u << 20u;
constexpr std::uint32_t OcclusionQueries = 4096u;
constexpr std::uint32_t TimestampQueries = 4096u;
// FOREVERVIEWER_GPU_STATS (with the GPU profile): per pass, vertex shader
// invocations, primitives entering and leaving clipping, fragment shader
// invocations.
constexpr std::uint32_t StatisticsQueries = 1024u;
// FOREVERVIEWER_DRAW_VISIBILITY=N (diagnostic): an occlusion query around
// every draw; every N frames, per pass, how many draws passed no sample
// at the time they drew (a lower bound of what occlusion culling removes).
constexpr std::uint32_t DrawQueries = 1u << 17;
constexpr VkQueryPipelineStatisticFlags StatisticsFlags = VK_QUERY_PIPELINE_STATISTIC_VERTEX_SHADER_INVOCATIONS_BIT |
        VK_QUERY_PIPELINE_STATISTIC_CLIPPING_INVOCATIONS_BIT | VK_QUERY_PIPELINE_STATISTIC_CLIPPING_PRIMITIVES_BIT |
        VK_QUERY_PIPELINE_STATISTIC_FRAGMENT_SHADER_INVOCATIONS_BIT;

VkDeviceSize AlignUp(VkDeviceSize value, VkDeviceSize alignment) {
    return (value + alignment - 1u) / alignment * alignment;
}

}  // namespace

// ------------------------------------------------------------------ Ring

Ring::Ring(Context &context, VkDeviceSize blockBytes) : context_(context), blockBytes_(blockBytes) {
    blocks_.push_back(MakeBlock(blockBytes_));
    current_.store(blocks_.front().get(), std::memory_order_release);
}

Ring::~Ring() {
    for (const auto &block : blocks_) vkDestroyDescriptorPool(context_.GetDevice().Handle(), block->pool, nullptr);
}

std::unique_ptr<Ring::Block> Ring::MakeBlock(VkDeviceSize capacity) {
    Device &device = context_.GetDevice();
    auto block = std::make_unique<Block>();
    block->capacity = capacity;
    // A constant span's binding range (MaxConstantBytes) stays inside the
    // buffer wherever the span starts.
    block->buffer = std::make_unique<Buffer>(
            context_.Memory(), capacity + context_.MaxConstantBytes(),
            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                    VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                    VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                    (device.Capabilities().bufferDeviceAddress ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0u),
            MemoryUse::Upload);
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 2u};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = 1u;
    pool.poolSizeCount = 1u;
    pool.pPoolSizes = &size;
    Check(vkCreateDescriptorPool(device.Handle(), &pool, nullptr, &block->pool), "Create constants pool");
    const VkDescriptorSetLayout layout = context_.Layout().ConstantsLayout();
    VkDescriptorSetAllocateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    set.descriptorPool = block->pool;
    set.descriptorSetCount = 1u;
    set.pSetLayouts = &layout;
    Check(vkAllocateDescriptorSets(device.Handle(), &set, &block->constants), "Allocate constants set");
    VkDescriptorBufferInfo buffer{block->buffer->Handle(), 0u, context_.MaxConstantBytes()};
    std::array<VkWriteDescriptorSet, 2> writes{};
    for (std::uint32_t binding = 0u; binding < 2u; ++binding) {
        writes[binding] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[binding].dstSet = block->constants;
        writes[binding].dstBinding = binding;
        writes[binding].descriptorCount = 1u;
        writes[binding].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        writes[binding].pBufferInfo = &buffer;
    }
    vkUpdateDescriptorSets(device.Handle(), 2u, writes.data(), 0u, nullptr);
    return block;
}

Arena::Arena(Context &context, VkDeviceSize capacity, bool device, bool recordOnly)
    : context_(context), capacity_(capacity), device_(device), recordOnly_(recordOnly && !device) {
    Device &owner = context.GetDevice();
    buffer_ = std::make_unique<Buffer>(
            context.Memory(), capacity + context.MaxConstantBytes(),
            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                    VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                    VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | (device ? VK_BUFFER_USAGE_TRANSFER_DST_BIT : 0u) |
                    (owner.Capabilities().bufferDeviceAddress ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0u),
            device || recordOnly_ ? MemoryUse::Device : MemoryUse::Upload);
    if (device) {
        const std::size_t bytes = static_cast<std::size_t>(capacity + context.MaxConstantBytes());
        copy_ = std::make_unique<std::byte[]>(bytes);
        std::memset(copy_.get(), 0, bytes);
    }
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 2u};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = 1u;
    pool.poolSizeCount = 1u;
    pool.pPoolSizes = &size;
    Check(vkCreateDescriptorPool(owner.Handle(), &pool, nullptr, &pool_), "Create arena constants pool");
    const VkDescriptorSetLayout layout = context.Layout().ConstantsLayout();
    VkDescriptorSetAllocateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    set.descriptorPool = pool_;
    set.descriptorSetCount = 1u;
    set.pSetLayouts = &layout;
    Check(vkAllocateDescriptorSets(owner.Handle(), &set, &constants_), "Allocate arena constants set");
    VkDescriptorBufferInfo buffer{buffer_->Handle(), 0u, context.MaxConstantBytes()};
    std::array<VkWriteDescriptorSet, 2> writes{};
    for (std::uint32_t binding = 0u; binding < 2u; ++binding) {
        writes[binding] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[binding].dstSet = constants_;
        writes[binding].dstBinding = binding;
        writes[binding].descriptorCount = 1u;
        writes[binding].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        writes[binding].pBufferInfo = &buffer;
    }
    vkUpdateDescriptorSets(owner.Handle(), 2u, writes.data(), 0u, nullptr);
}

Arena::~Arena() {
    vkDestroyDescriptorPool(context_.GetDevice().Handle(), pool_, nullptr);
}

void Arena::BeginStaging() {
    // (A device arena's copy is host memory already.)
    if (device_) return;
    staging_.assign(static_cast<std::size_t>(capacity_), std::byte{0});
    staged_ = true;
}

void Arena::FinishStaging(Arena *copy) {
    if (device_) {
        if (copy == nullptr) return;
        if (used_ > copy->capacity_) throw std::logic_error("Arena::FinishStaging into a smaller arena");
        std::memcpy(copy->Data(), copy_.get(), static_cast<std::size_t>(used_));
        copy->used_ = used_;
        copy->full_ = full_;
        copy->Touch(0u, used_);
        return;
    }
    if (!staged_) return;
    if (recordOnly_) {
        // (Its bytes stay in the staging memory, which is its data.)
        if (copy != nullptr) copy->CopyFrom(*this);
        return;
    }
    std::memcpy(Data(), staging_.data(), static_cast<std::size_t>(used_));
    if (copy != nullptr) {
        if (used_ > copy->capacity_) throw std::logic_error("Arena::FinishStaging into a smaller arena");
        std::memcpy(copy->Data(), staging_.data(), static_cast<std::size_t>(used_));
        copy->used_ = used_;
        copy->full_ = full_;
    }
    staging_.clear();
    staging_.shrink_to_fit();
    staged_ = false;
}

void Arena::CopyFrom(const Arena &from) {
    if (from.used_ > capacity_) throw std::logic_error("Arena::CopyFrom into a smaller arena");
    const std::byte *source = from.staged_ ? from.staging_.data() : from.Data();
    std::memcpy(Data(), source, static_cast<std::size_t>(from.used_));
    used_ = from.used_;
    full_ = from.full_;
    Touch(0u, used_);
}

void Arena::TakeWritten(std::vector<std::pair<VkDeviceSize, VkDeviceSize>> &out) {
    out.clear();
    static const bool check = std::getenv("FOREVERVIEWER_ARENA_CHECK") != nullptr;
    if (check && device_) {
        // Host bytes that changed since the last upload outside the ranges
        // marked now: written but never marked (never uploaded).
        std::vector<std::uint8_t> marked(static_cast<std::size_t>(used_), 0u);
        for (const auto &range : written_) {
            const VkDeviceSize first = range.first & ~VkDeviceSize(15u);
            const VkDeviceSize end = std::min<VkDeviceSize>(AlignUp(range.first + range.second, 16u), used_);
            for (VkDeviceSize at = first; at < end; ++at) marked[static_cast<std::size_t>(at)] = 1u;
        }
        if (mirror_.size() == static_cast<std::size_t>(used_)) {
            std::size_t unmarked = 0u, firstAt = ~std::size_t(0), lastAt = 0u;
            for (std::size_t at = 0u; at < mirror_.size(); ++at) {
                if (marked[at] == 0u && mirror_[at] != copy_[at]) {
                    ++unmarked;
                    firstAt = std::min(firstAt, at);
                    lastAt = at;
                }
            }
            if (unmarked != 0u) {
                std::fprintf(stderr, "arena %p: %zu bytes written but not marked, %zu-%zu of %llu\n",
                             static_cast<void *>(this), unmarked, firstAt, lastAt, static_cast<unsigned long long>(used_));
            }
        } else {
            mirror_.assign(static_cast<std::size_t>(used_), std::byte{0});
            std::memcpy(mirror_.data(), copy_.get(), mirror_.size());
            std::fill(marked.begin(), marked.end(), 0u);
        }
        for (std::size_t at = 0u; at < mirror_.size(); ++at) {
            if (marked[at] != 0u) mirror_[at] = copy_[at];
        }
    }
    if (written_.empty()) return;
    for (auto &range : written_) {
        const VkDeviceSize end = AlignUp(range.first + range.second, 16u);
        range.first &= ~VkDeviceSize(15u);
        range.second = end - range.first;
    }
    std::sort(written_.begin(), written_.end());
    for (const auto &range : written_) {
        if (!out.empty() && range.first <= out.back().first + out.back().second) {
            out.back().second = std::max(out.back().second, range.first + range.second - out.back().first);
        } else {
            out.push_back(range);
        }
    }
    written_.clear();
}

RingSpan Arena::Allocate(VkDeviceSize size, VkDeviceSize alignment) {
    alignment = std::max(alignment, VkDeviceSize(16u));
    const VkDeviceSize offset = AlignUp(used_, alignment);
    if (offset + size > capacity_) {
        // Recording goes on into scratch memory; the caller sees Full() and
        // drops what it recorded.
        full_ = true;
        overflow_.emplace_back(static_cast<std::size_t>(size) + 256u);
        auto *data = reinterpret_cast<std::byte *>(
                (reinterpret_cast<std::uintptr_t>(overflow_.back().data()) + 255u) & ~std::uintptr_t(255u));
        return {buffer_->Handle(), 0u, data, constants_};
    }
    used_ = offset + size;
    // (What a device arena hands out is written next: uploaded.)
    Touch(offset, size);
    return {buffer_->Handle(), offset, (staged_ ? staging_.data() : Data()) + offset, constants_};
}

void Ring::Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto &block : blocks_) block->used.store(0u, std::memory_order_relaxed);
    currentIndex_ = 0u;
    current_.store(blocks_.front().get(), std::memory_order_release);
}

RingSpan Ring::Allocate(VkDeviceSize size, VkDeviceSize alignment) {
    alignment = std::max(alignment, VkDeviceSize(16u));
    for (;;) {
        Block *block = current_.load(std::memory_order_acquire);
        VkDeviceSize used = block->used.load(std::memory_order_relaxed);
        for (;;) {
            const VkDeviceSize offset = AlignUp(used, alignment);
            if (offset + size > block->capacity) break;
            if (block->used.compare_exchange_weak(used, offset + size, std::memory_order_relaxed)) {
                return {block->buffer->Handle(), offset, block->buffer->Mapped() + offset, block->constants};
            }
        }
        // Full: on to the next block, made when there is none or it is too
        // small for this allocation.
        std::lock_guard<std::mutex> lock(mutex_);
        if (current_.load(std::memory_order_relaxed) != block) continue;  // another thread moved on
        const std::size_t next = currentIndex_ + 1u;
        if (next == blocks_.size() || blocks_[next]->capacity < size) {
            blocks_.insert(blocks_.begin() + static_cast<std::ptrdiff_t>(next),
                           MakeBlock(std::max(blockBytes_, AlignUp(size, 256u))));
            VkDeviceSize total = 0u;
            for (const auto &each : blocks_) total += each->capacity;
            std::fprintf(stderr, "vk: a frame's data ring grew to %.0f MB\n", static_cast<double>(total) / 1048576.0);
        }
        currentIndex_ = next;
        current_.store(blocks_[next].get(), std::memory_order_release);
    }
}

VkDeviceSize Ring::Used() const {
    VkDeviceSize used = 0u;
    for (const auto &block : blocks_) used += block->used.load(std::memory_order_relaxed);
    return used;
}

VkDeviceSize Ring::Size() const {
    VkDeviceSize size = 0u;
    for (const auto &block : blocks_) size += block->capacity;
    return size;
}

void Ring::Flush() const {
    // (Blocks may be added meanwhile by another recording thread.)
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto &block : blocks_) {
        const VkDeviceSize used = block->used.load(std::memory_order_relaxed);
        if (used != 0u) block->buffer->Flush(0u, std::min(used, block->capacity));
    }
}

// -------------------------------------------------------------- Recorder

void Recorder::Begin(Context &context, Frame &frame, Pass &pass) {
    context_ = &context;
    frame_ = &frame;
    pass_ = &pass;
}

void Recorder::BeginLog(Context &context, CommandLog &log, Arena &arena) {
    context_ = &context;
    frame_ = nullptr;
    pass_ = nullptr;
    commands_ = VK_NULL_HANDLE;
    arena_ = &arena;
    log_ = &log;
    logChanged_ = true;
}

void Recorder::LogDraw(const CommandLog::Draw &draw) {
    if (logChanged_ || log_->states.empty()) {
        CommandLog::State state;
        state.pipeline = pipeline_;
        state.constantsSet = constantsSet_;
        state.constantsOffset = constantsOffset_;
        state.largeOffset = largeOffset_;
        state.pushed = logPushed_;
        state.pushedWords = logPushedWords_;
        state.storage = logStorage_;
        state.storageBindings = logStorageBindings_;
        state.vertexBuffers = vertexBuffers_;
        state.vertexOffsets = vertexOffsets_;
        state.indexBuffer = indexBuffer_;
        state.indexOffset = indexOffset_;
        state.indexType = indexType_;
        state.viewport = viewport_;
        state.scissor = scissor_;
        state.depthBias = depthBias_;
        state.stencilReference = stencilReference_;
        state.stencilMasks = stencilMasks_;
        state.blendConstants = blendConstants_;
        state.lineWidth = lineWidth_;
        log_->states.push_back(state);
        logChanged_ = false;
    }
    log_->draws.push_back(draw);
    log_->draws.back().state = static_cast<std::uint32_t>(log_->states.size() - 1u);
    ++draws_;
}

void Recorder::BeginPersistent(Context &context, VkCommandBuffer commands) {
    context_ = &context;
    frame_ = nullptr;
    pass_ = nullptr;
    arena_ = nullptr;
    log_ = nullptr;
    commands_ = commands;
}

void Recorder::Replay(const CommandLog &log, std::size_t first, std::size_t last, const std::uint32_t *counts) {
    Replay(log, first, last, counts, VK_NULL_HANDLE, nullptr);
}

void Recorder::Replay(const CommandLog &log, std::size_t first, std::size_t last, const std::uint32_t *counts,
                      VkBuffer countBuffer, const VkDeviceSize *countOffsets, const ArenaRemap *remap) {
    const ArenaRemap none;
    const ArenaRemap &map = remap != nullptr ? *remap : none;
    const CommandLog::State *applied = nullptr;
    for (std::size_t index = first; index < last; ++index) {
        const std::uint32_t count = counts[index - first];
        if (count == 0u) continue;
        const CommandLog::Draw &draw = log.draws[index];
        const CommandLog::State &state = log.states[draw.state];
        if (&state != applied) {
            applied = &state;
            if (state.pipeline != VK_NULL_HANDLE) BindPipeline(state.pipeline);
            if (state.constantsSet != VK_NULL_HANDLE) {
                const VkDescriptorSet set = map.Set(state.constantsSet);
                BindConstants({VK_NULL_HANDLE, state.constantsOffset, nullptr, set},
                              {VK_NULL_HANDLE, state.largeOffset, nullptr, set});
            }
            for (std::uint64_t words = state.pushedWords; words != 0u;) {
                const auto start = static_cast<std::uint32_t>(__builtin_ctzll(words));
                std::uint32_t end = start + 1u;
                while (end < 64u && (words >> end & 1u) != 0u) ++end;
                PushConstants(state.pushed.data() + 4u * start, 4u * (end - start), 4u * start);
                words &= end == 64u ? 0u : ~0ull << end;
            }
            // (The bindings whose buffers are not those pushed already.)
            if (state.storageBindings != 0u) {
                std::array<std::uint32_t, StorageBufferBindings> bindings{};
                std::array<VkDescriptorBufferInfo, StorageBufferBindings> infos{};
                std::uint32_t count = 0u;
                for (std::uint32_t binding = 0u; binding < StorageBufferBindings; ++binding) {
                    if ((state.storageBindings >> binding & 1u) == 0u) continue;
                    VkDescriptorBufferInfo info = state.storage[binding];
                    info.buffer = map.Buffer(info.buffer);
                    const VkDescriptorBufferInfo &pushed = pushedStorage_[binding];
                    if ((pushedStorageBindings_ >> binding & 1u) != 0u && pushed.buffer == info.buffer &&
                        pushed.offset == info.offset && pushed.range == info.range) {
                        continue;
                    }
                    bindings[count] = binding;
                    infos[count++] = info;
                }
                StorageBuffers(count, bindings.data(), infos.data());
            }
            if (remap != nullptr) {
                std::array<VkBuffer, MaxVertexBindings> buffers = state.vertexBuffers;
                for (VkBuffer &buffer : buffers) buffer = map.Buffer(buffer);
                VertexBuffers(MaxVertexBindings, buffers.data(), state.vertexOffsets.data());
            } else {
                VertexBuffers(MaxVertexBindings, state.vertexBuffers.data(), state.vertexOffsets.data());
            }
            if (state.indexBuffer != VK_NULL_HANDLE) IndexBuffer(map.Buffer(state.indexBuffer), state.indexOffset, state.indexType);
            if (state.viewport.width != 0.0f) {
                Viewport(state.viewport.x, state.viewport.y, state.viewport.width, state.viewport.height,
                         state.viewport.minDepth, state.viewport.maxDepth);
            }
            if (state.scissor.offset.x >= 0) {
                Scissor(state.scissor.offset.x, state.scissor.offset.y, state.scissor.extent.width,
                        state.scissor.extent.height);
            }
            if (state.depthBias != std::array<float, 3>{-1.0f, -1.0f, -1.0f}) {
                DepthBias(state.depthBias[0], state.depthBias[1], state.depthBias[2]);
            }
            if (state.stencilReference != ~0u) StencilReference(state.stencilReference);
            if (state.stencilMasks != std::array<std::uint32_t, 2>{~0u, ~0u}) {
                StencilMasks(state.stencilMasks[0], state.stencilMasks[1]);
            }
            if (state.blendConstants != std::array<float, 4>{-1.0f, -1.0f, -1.0f, -1.0f}) {
                BlendConstants(state.blendConstants.data());
            }
            if (state.lineWidth >= 0.0f) LineWidth(state.lineWidth);
        }
        switch (draw.kind) {
        case CommandLog::Kind::Draw: Draw(draw.a, draw.b, draw.c, draw.e); break;
        case CommandLog::Kind::DrawIndexed: DrawIndexed(draw.a, draw.b, draw.c, draw.d, draw.e); break;
        case CommandLog::Kind::Indirect:
            if (countBuffer != VK_NULL_HANDLE) {
                DrawIndirectCount(map.Buffer(draw.buffer), draw.offset, countBuffer, countOffsets[index - first], count,
                                  draw.b);
            } else {
                DrawIndirect(map.Buffer(draw.buffer), draw.offset, count, draw.b);
            }
            break;
        case CommandLog::Kind::IndexedIndirect:
            if (countBuffer != VK_NULL_HANDLE) {
                DrawIndexedIndirectCount(map.Buffer(draw.buffer), draw.offset, countBuffer, countOffsets[index - first],
                                         count, draw.b);
            } else {
                DrawIndexedIndirect(map.Buffer(draw.buffer), draw.offset, count, draw.b);
            }
            break;
        }
    }
}

RingSpan Recorder::Take(VkDeviceSize size, VkDeviceSize alignment) {
    return arena_ != nullptr ? arena_->Allocate(size, alignment) : frame_->Data().Allocate(size, alignment);
}

VkCommandBuffer Recorder::Cmd() {
    if (log_ != nullptr) throw std::runtime_error("A logging recorder has no command buffer");
    // Begun on the thread that records it, from that thread's pool.
    if (commands_ == VK_NULL_HANDLE) commands_ = frame_->SecondaryFor(Context::ThreadSlot(), *pass_);
    if (finished_) throw std::runtime_error("Recording into a finished pass segment");
    return commands_;
}

void Recorder::Finish() {
    if (commands_ == VK_NULL_HANDLE || finished_) return;
    Check(vkEndCommandBuffer(commands_), "End pass segment");
    finished_ = true;
}

void Recorder::Bind() {
    if (setsBound_) return;
    setsBound_ = true;
    if (log_ != nullptr) return;
    const VkDescriptorSet table = context_->Textures().Set();
    vkCmdBindDescriptorSets(Cmd(), VK_PIPELINE_BIND_POINT_GRAPHICS, context_->Layout().Handle(), 0u, 1u,
                            &table, 0u, nullptr);
}

void Recorder::BindPipeline(VkPipeline pipeline) {
    if (pipeline == pipeline_) return;
    Bind();
    if (log_ != nullptr) logChanged_ = true;
    else vkCmdBindPipeline(Cmd(), VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    pipeline_ = pipeline;
}

RingSpan Recorder::ConstantSpan(std::uint32_t size) {
    const VkDeviceSize alignment = context_->ConstantAlignment();
    VkDeviceSize offset = AlignUp(chunkStart_, alignment);
    if (arena_ != nullptr) return arena_->Allocate(size, alignment);
    if (chunk_.data == nullptr || offset + size > chunkEnd_) {
        chunkSize_ = chunkSize_ == 0u ? FirstRingChunk : std::min(chunkSize_ * 2u, LastRingChunk);
        const VkDeviceSize chunk = std::max<VkDeviceSize>(chunkSize_, AlignUp(size, alignment));
        chunk_ = frame_->Data().Allocate(chunk, alignment);
        chunkStart_ = chunk_.offset;
        chunkEnd_ = chunkStart_ + chunk;
        offset = chunkStart_;
    }
    chunkStart_ = offset + size;
    return {chunk_.buffer, offset, chunk_.data + (offset - chunk_.offset), chunk_.constants};
}

bool Recorder::BindConstants(const RingSpan &span, const RingSpan &large) {
    Bind();
    if (span.constants == constantsSet_ && span.offset == constantsOffset_ && large.offset == largeOffset_) {
        return false;
    }
    if (large.constants != span.constants) throw std::runtime_error("Constant spans in different ring blocks");
    const std::array<std::uint32_t, 2> offsets{static_cast<std::uint32_t>(span.offset),
                                               static_cast<std::uint32_t>(large.offset)};
    if (log_ != nullptr) {
        logChanged_ = true;
    } else {
        vkCmdBindDescriptorSets(Cmd(), VK_PIPELINE_BIND_POINT_GRAPHICS, context_->Layout().Handle(), 1u, 1u,
                                &span.constants, 2u, offsets.data());
    }
    constantsSet_ = span.constants;
    constantsOffset_ = span.offset;
    largeOffset_ = large.offset;
    return true;
}

void Recorder::SetConstants(const void *bytes, std::uint32_t size, std::uint32_t largeOffset) {
    const RingSpan span = ConstantSpan(size);
    std::memcpy(span.data, bytes, size);
    RingSpan large = span;
    large.offset += largeOffset;
    BindConstants(span, large);
}

void Recorder::PushConstants(const void *bytes, std::uint32_t size, std::uint32_t offset) {
    if (offset + size > context_->Layout().PushBytes()) throw std::runtime_error("Push constants past the layout's range");
    if (log_ != nullptr) {
        if (offset % 4u != 0u || size % 4u != 0u) {
            log_->failed = true;
            return;
        }
        if (std::memcmp(logPushed_.data() + offset, bytes, size) != 0) logChanged_ = true;
        std::memcpy(logPushed_.data() + offset, bytes, size);
        for (std::uint32_t word = offset / 4u; word < (offset + size) / 4u; ++word) {
            if ((logPushedWords_ >> word & 1u) == 0u) logChanged_ = true;
            logPushedWords_ |= 1ull << word;
        }
        return;
    }
    if (offset + size <= pushedBytes_ && std::memcmp(pushed_.data() + offset, bytes, size) == 0) return;
    vkCmdPushConstants(Cmd(), context_->Layout().Handle(), PushConstantStages(), offset, size, bytes);
    // Bytes before `offset` keep what was pushed only when they were.
    if (offset > pushedBytes_) pushedBytes_ = 0u;
    if (pushedBytes_ != 0u || offset == 0u) {
        std::memcpy(pushed_.data() + offset, bytes, size);
        pushedBytes_ = std::max(pushedBytes_, offset + size);
    }
}

void Recorder::StorageBuffer(std::uint32_t binding, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize range) {
    VkDescriptorBufferInfo info{buffer, offset, range};
    if (log_ != nullptr) {
        StorageBuffers(1u, &binding, &info);
        return;
    }
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstBinding = binding;
    write.descriptorCount = 1u;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &info;
    context_->GetDevice().cmdPushDescriptorSet(Cmd(), VK_PIPELINE_BIND_POINT_GRAPHICS,
                                               context_->Layout().Handle(), 2u, 1u, &write);
    if (binding < StorageBufferBindings) {
        pushedStorage_[binding] = info;
        pushedStorageBindings_ |= 1u << binding;
    }
}

void Recorder::StorageBuffers(std::uint32_t count, const std::uint32_t *bindings,
                              const VkDescriptorBufferInfo *infos) {
    if (count == 0u) return;
    if (log_ != nullptr) {
        for (std::uint32_t index = 0u; index < count; ++index) {
            const std::uint32_t binding = bindings[index];
            if (binding >= StorageBufferBindings) {
                log_->failed = true;
                return;
            }
            logStorage_[binding] = infos[index];
            logStorageBindings_ |= 1u << binding;
        }
        logChanged_ = true;
        return;
    }
    std::array<VkWriteDescriptorSet, StorageBufferBindings> writes{};
    count = std::min(count, StorageBufferBindings);
    for (std::uint32_t index = 0u; index < count; ++index) {
        VkWriteDescriptorSet &write = writes[index];
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstBinding = bindings[index];
        write.descriptorCount = 1u;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = &infos[index];
        if (bindings[index] < StorageBufferBindings) {
            pushedStorage_[bindings[index]] = infos[index];
            pushedStorageBindings_ |= 1u << bindings[index];
        }
    }
    context_->GetDevice().cmdPushDescriptorSet(Cmd(), VK_PIPELINE_BIND_POINT_GRAPHICS,
                                               context_->Layout().Handle(), 2u, count, writes.data());
}

void Recorder::StorageImage(std::uint32_t binding, VkImageView view) {
    if (log_ != nullptr) {
        log_->failed = true;
        return;
    }
    VkDescriptorImageInfo info{VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstBinding = StorageImageFirstBinding + binding;
    write.descriptorCount = 1u;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    write.pImageInfo = &info;
    context_->GetDevice().cmdPushDescriptorSet(Cmd(), VK_PIPELINE_BIND_POINT_GRAPHICS,
                                               context_->Layout().Handle(), 2u, 1u, &write);
}

void Recorder::VertexBuffer(std::uint32_t binding, VkBuffer buffer, VkDeviceSize offset) {
    if (vertexBuffers_[binding] == buffer && vertexOffsets_[binding] == offset) return;
    if (log_ != nullptr) logChanged_ = true;
    else vkCmdBindVertexBuffers(Cmd(), binding, 1u, &buffer, &offset);
    vertexBuffers_[binding] = buffer;
    vertexOffsets_[binding] = offset;
}

void Recorder::VertexBuffers(std::uint32_t count, const VkBuffer *buffers, const VkDeviceSize *offsets) {
    const auto pending = [&](std::uint32_t binding) {
        return buffers[binding] != VK_NULL_HANDLE &&
                (vertexBuffers_[binding] != buffers[binding] || vertexOffsets_[binding] != offsets[binding]);
    };
    for (std::uint32_t binding = 0u; binding < count;) {
        if (!pending(binding)) {
            ++binding;
            continue;
        }
        std::uint32_t end = binding + 1u;
        while (end < count && pending(end)) ++end;
        if (log_ != nullptr) logChanged_ = true;
        else vkCmdBindVertexBuffers(Cmd(), binding, end - binding, buffers + binding, offsets + binding);
        for (std::uint32_t index = binding; index < end; ++index) {
            vertexBuffers_[index] = buffers[index];
            vertexOffsets_[index] = offsets[index];
        }
        binding = end;
    }
}

void Recorder::IndexBuffer(VkBuffer buffer, VkDeviceSize offset, VkIndexType type) {
    if (indexBuffer_ == buffer && indexOffset_ == offset && indexType_ == type) return;
    if (log_ != nullptr) logChanged_ = true;
    else vkCmdBindIndexBuffer(Cmd(), buffer, offset, type);
    indexBuffer_ = buffer;
    indexOffset_ = offset;
    indexType_ = type;
}

void Recorder::Viewport(float x, float y, float width, float height, float minDepth, float maxDepth) {
    const VkViewport viewport{x, y, width, height, minDepth, maxDepth};
    if (std::memcmp(&viewport, &viewport_, sizeof(viewport)) == 0) return;
    if (log_ != nullptr) logChanged_ = true;
    else vkCmdSetViewport(Cmd(), 0u, 1u, &viewport);
    viewport_ = viewport;
}

void Recorder::Scissor(std::int32_t x, std::int32_t y, std::uint32_t width, std::uint32_t height) {
    const VkRect2D scissor{{std::max(x, 0), std::max(y, 0)}, {width, height}};
    if (std::memcmp(&scissor, &scissor_, sizeof(scissor)) == 0) return;
    if (log_ != nullptr) logChanged_ = true;
    else vkCmdSetScissor(Cmd(), 0u, 1u, &scissor);
    scissor_ = scissor;
}

void Recorder::DepthBias(float constant, float clamp, float slope) {
    const std::array<float, 3> bias{constant, clamp, slope};
    if (bias == depthBias_) return;
    if (log_ != nullptr) logChanged_ = true;
    else vkCmdSetDepthBias(Cmd(), constant, clamp, slope);
    depthBias_ = bias;
}

void Recorder::StencilReference(std::uint32_t reference) {
    if (reference == stencilReference_) return;
    if (log_ != nullptr) logChanged_ = true;
    else vkCmdSetStencilReference(Cmd(), VK_STENCIL_FACE_FRONT_AND_BACK, reference);
    stencilReference_ = reference;
}

void Recorder::StencilMasks(std::uint32_t compare, std::uint32_t write) {
    if (log_ != nullptr) {
        if (stencilMasks_ != std::array<std::uint32_t, 2>{compare, write}) logChanged_ = true;
        stencilMasks_ = {compare, write};
        return;
    }
    if (stencilMasks_[0] != compare) vkCmdSetStencilCompareMask(Cmd(), VK_STENCIL_FACE_FRONT_AND_BACK, compare);
    if (stencilMasks_[1] != write) vkCmdSetStencilWriteMask(Cmd(), VK_STENCIL_FACE_FRONT_AND_BACK, write);
    stencilMasks_ = {compare, write};
}

void Recorder::BlendConstants(const float constants[4]) {
    const std::array<float, 4> values{constants[0], constants[1], constants[2], constants[3]};
    if (values == blendConstants_) return;
    if (log_ != nullptr) logChanged_ = true;
    else vkCmdSetBlendConstants(Cmd(), constants);
    blendConstants_ = values;
}

void Recorder::LineWidth(float width) {
    if (width == lineWidth_) return;
    if (log_ != nullptr) logChanged_ = true;
    else vkCmdSetLineWidth(Cmd(), width);
    lineWidth_ = width;
}

std::uint32_t Recorder::BeginDrawQuery() {
    if (frame_ == nullptr || frame_->drawQueries_ == VK_NULL_HANDLE || pass_ == nullptr) return ~0u;
    const std::uint32_t query = frame_->drawQueriesUsed_.fetch_add(1u);
    if (query >= DrawQueries) return ~0u;
    frame_->drawQueryPass_[query] = pass_->index_;
    vkCmdBeginQuery(Cmd(), frame_->drawQueries_, query, VK_QUERY_CONTROL_PRECISE_BIT);
    return query;
}

void Recorder::EndDrawQuery(std::uint32_t query) {
    if (query != ~0u) vkCmdEndQuery(Cmd(), frame_->drawQueries_, query);
}

void Recorder::Draw(std::uint32_t vertices, std::uint32_t instances, std::uint32_t firstVertex,
                    std::uint32_t firstInstance) {
    if (log_ != nullptr) {
        CommandLog::Draw draw;
        draw.kind = CommandLog::Kind::Draw;
        draw.a = vertices;
        draw.b = instances;
        draw.c = firstVertex;
        draw.e = firstInstance;
        LogDraw(draw);
        return;
    }
    const std::uint32_t query = BeginDrawQuery();
    vkCmdDraw(Cmd(), vertices, instances, firstVertex, firstInstance);
    EndDrawQuery(query);
    ++draws_;
}

void Recorder::DrawIndexed(std::uint32_t indices, std::uint32_t instances, std::uint32_t firstIndex,
                           std::int32_t vertexOffset, std::uint32_t firstInstance) {
    if (log_ != nullptr) {
        CommandLog::Draw draw;
        draw.kind = CommandLog::Kind::DrawIndexed;
        draw.a = indices;
        draw.b = instances;
        draw.c = firstIndex;
        draw.d = vertexOffset;
        draw.e = firstInstance;
        LogDraw(draw);
        return;
    }
    const std::uint32_t query = BeginDrawQuery();
    vkCmdDrawIndexed(Cmd(), indices, instances, firstIndex, vertexOffset, firstInstance);
    EndDrawQuery(query);
    ++draws_;
}

void Recorder::DrawIndexedIndirect(VkBuffer buffer, VkDeviceSize offset, std::uint32_t count,
                                   std::uint32_t stride) {
    if (log_ != nullptr) {
        CommandLog::Draw draw;
        draw.kind = CommandLog::Kind::IndexedIndirect;
        draw.buffer = buffer;
        draw.offset = offset;
        draw.a = count;
        draw.b = stride;
        LogDraw(draw);
        return;
    }
    const std::uint32_t query = BeginDrawQuery();
    vkCmdDrawIndexedIndirect(Cmd(), buffer, offset, count, stride);
    EndDrawQuery(query);
    ++draws_;
}

void Recorder::DrawIndirect(VkBuffer buffer, VkDeviceSize offset, std::uint32_t count, std::uint32_t stride) {
    if (log_ != nullptr) {
        CommandLog::Draw draw;
        draw.kind = CommandLog::Kind::Indirect;
        draw.buffer = buffer;
        draw.offset = offset;
        draw.a = count;
        draw.b = stride;
        LogDraw(draw);
        return;
    }
    vkCmdDrawIndirect(Cmd(), buffer, offset, count, stride);
    ++draws_;
}

void Recorder::DrawIndexedIndirectCount(VkBuffer buffer, VkDeviceSize offset, VkBuffer countBuffer,
                                        VkDeviceSize countOffset, std::uint32_t maxCount, std::uint32_t stride) {
    if (log_ != nullptr) {
        log_->failed = true;
        return;
    }
    vkCmdDrawIndexedIndirectCount(Cmd(), buffer, offset, countBuffer, countOffset, maxCount, stride);
    ++draws_;
}

void Recorder::DrawIndirectCount(VkBuffer buffer, VkDeviceSize offset, VkBuffer countBuffer,
                                 VkDeviceSize countOffset, std::uint32_t maxCount, std::uint32_t stride) {
    if (log_ != nullptr) {
        log_->failed = true;
        return;
    }
    const std::uint32_t query = BeginDrawQuery();
    vkCmdDrawIndirectCount(Cmd(), buffer, offset, countBuffer, countOffset, maxCount, stride);
    EndDrawQuery(query);
    ++draws_;
}

void Recorder::ClearColor(std::uint32_t attachment, const std::array<float, 4> &color, VkRect2D rect) {
    if (log_ != nullptr) {
        log_->failed = true;
        return;
    }
    VkClearAttachment clear{};
    clear.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    clear.colorAttachment = attachment;
    std::memcpy(clear.clearValue.color.float32, color.data(), sizeof(float) * 4u);
    VkClearRect area{rect, 0u, 1u};
    vkCmdClearAttachments(Cmd(), 1u, &clear, 1u, &area);
}

void Recorder::ClearDepthStencil(bool depth, float depthValue, bool stencil, std::uint32_t stencilValue,
                                 VkRect2D rect) {
    if (log_ != nullptr) {
        log_->failed = true;
        return;
    }
    VkClearAttachment clear{};
    if (depth) clear.aspectMask |= VK_IMAGE_ASPECT_DEPTH_BIT;
    if (stencil) clear.aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;
    if (clear.aspectMask == 0u) return;
    clear.clearValue.depthStencil = {depthValue, stencilValue};
    VkClearRect area{rect, 0u, 1u};
    vkCmdClearAttachments(Cmd(), 1u, &clear, 1u, &area);
}

void Recorder::BeginQuery(std::uint32_t query, bool precise) {
    if (log_ != nullptr) {
        log_->failed = true;
        return;
    }
    vkCmdBeginQuery(Cmd(), frame_->occlusion_, query, precise ? VK_QUERY_CONTROL_PRECISE_BIT : 0u);
}

void Recorder::EndQuery(std::uint32_t query) {
    if (log_ != nullptr) return;
    vkCmdEndQuery(Cmd(), frame_->occlusion_, query);
}

RingSpan Recorder::Stream(const void *bytes, std::size_t size, VkDeviceSize alignment) {
    const RingSpan span = Take(size, alignment);
    if (bytes != nullptr && span.data != nullptr) std::memcpy(span.data, bytes, size);
    return span;
}

// ------------------------------------------------------------------ Pass

Recorder &Pass::Segment() { return *Segments(1u).front(); }

std::vector<Recorder *> Pass::Segments(std::uint32_t count) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Recorder *> segments;
    for (std::uint32_t index = 0u; index < count; ++index) {
        recorders_.emplace_back();
        recorders_.back().Begin(*context_, *frame_, *this);
        segments.push_back(&recorders_.back());
    }
    return segments;
}

void Pass::Execute(VkCommandBuffer commands) {
    std::lock_guard<std::mutex> lock(mutex_);
    recorders_.emplace_back();
    Recorder &recorder = recorders_.back();
    recorder.Begin(*context_, *frame_, *this);
    recorder.commands_ = commands;
    recorder.finished_ = true;
}

void Pass::Inheritance(VkCommandBufferInheritanceRenderingInfoKHR *rendering) const {
    rendering->sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO_KHR;
    rendering->colorAttachmentCount = target_.colorCount;
    rendering->pColorAttachmentFormats = colorFormats_.data();
    rendering->depthAttachmentFormat = depthFormat_;
    rendering->stencilAttachmentFormat = stencilFormat_;
    rendering->rasterizationSamples = samples_;
}

void Pass::Describe(PipelineDesc *desc) const {
    desc->colorCount = static_cast<std::uint8_t>(target_.colorCount);
    for (std::uint32_t index = 0u; index < MaxColorAttachments; ++index) {
        desc->colorFormats[index] = index < target_.colorCount ? colorFormats_[index] : VK_FORMAT_UNDEFINED;
    }
    desc->depthFormat = depthFormat_;
    desc->stencilFormat = stencilFormat_;
    desc->samples = static_cast<std::uint8_t>(samples_);
}

// ----------------------------------------------------------------- Frame

Frame::Frame(Context &context, std::uint32_t threads) : context_(context) {
    Device &device = context.GetDevice();
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    Check(vkCreateFence(device.Handle(), &fence, nullptr, &fence_), "Create frame fence");
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool.queueFamilyIndex = device.QueueFamily();
    Check(vkCreateCommandPool(device.Handle(), &pool, nullptr, &primaryPool_), "Create frame command pool");
    VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocate.commandPool = primaryPool_;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1u;
    Check(vkAllocateCommandBuffers(device.Handle(), &allocate, &primary_), "Allocate frame commands");
    primaries_.push_back(primary_);
    pools_.resize(threads);
    for (auto &threadPool : pools_) {
        Check(vkCreateCommandPool(device.Handle(), &pool, nullptr, &threadPool.pool), "Create recording pool");
    }
    ring_ = std::make_unique<Ring>(context, RingBlockBytes());

    VkQueryPoolCreateInfo queries{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    queries.queryType = VK_QUERY_TYPE_OCCLUSION;
    queries.queryCount = OcclusionQueries;
    Check(vkCreateQueryPool(device.Handle(), &queries, nullptr, &occlusion_), "Create occlusion queries");
    queries.queryType = VK_QUERY_TYPE_TIMESTAMP;
    queries.queryCount = TimestampQueries;
    Check(vkCreateQueryPool(device.Handle(), &queries, nullptr, &timestamps_), "Create timestamp queries");
    if (const char *value = std::getenv("FOREVERVIEWER_DRAW_VISIBILITY")) {
        queries.queryType = VK_QUERY_TYPE_OCCLUSION;
        queries.queryCount = DrawQueries;
        queries.pipelineStatistics = 0u;
        if (vkCreateQueryPool(device.Handle(), &queries, nullptr, &drawQueries_) != VK_SUCCESS) {
            drawQueries_ = VK_NULL_HANDLE;
        }
        drawQueryPass_.assign(DrawQueries, 0u);
        drawVisibilityEvery_ = std::max(1, std::atoi(value));
    }
    if (std::getenv("FOREVERVIEWER_GPU_STATS") != nullptr && device.Capabilities().pipelineStatisticsQuery &&
        device.Capabilities().inheritedQueries) {
        queries.queryType = VK_QUERY_TYPE_PIPELINE_STATISTICS;
        queries.queryCount = StatisticsQueries;
        queries.pipelineStatistics = StatisticsFlags;
        if (vkCreateQueryPool(device.Handle(), &queries, nullptr, &statistics_) != VK_SUCCESS) {
            statistics_ = VK_NULL_HANDLE;
        }
    }
}

Frame::~Frame() {
    VkDevice device = context_.GetDevice().Handle();
    // A fence reset by Start but never submitted would never signal.
    if (submitted_) vkWaitForFences(device, 1u, &fence_, VK_TRUE, UINT64_MAX);
    for (auto &release : deferred_) release();
    vkDestroyQueryPool(device, timestamps_, nullptr);
    vkDestroyQueryPool(device, occlusion_, nullptr);
    if (statistics_ != VK_NULL_HANDLE) vkDestroyQueryPool(device, statistics_, nullptr);
    if (drawQueries_ != VK_NULL_HANDLE) vkDestroyQueryPool(device, drawQueries_, nullptr);
    for (auto &threadPool : pools_) vkDestroyCommandPool(device, threadPool.pool, nullptr);
    for (auto &slot : slots_) {
        vkDestroyCommandPool(device, slot->pool_, nullptr);
        vkDestroyCommandPool(device, slot->secondaries_.pool, nullptr);
        if (slot->fence_ != VK_NULL_HANDLE) vkDestroyFence(device, slot->fence_, nullptr);
    }
    vkDestroyCommandPool(device, primaryPool_, nullptr);
    vkDestroyFence(device, fence_, nullptr);
}

void Frame::Retire() {
    // A frame begun but never submitted (its fence reset) has nothing in
    // flight; its deferred releases wait for its submission.
    if (!submitted_) {
        // Parts kicked before the frame's end have no fence to wait for.
        if (submissions_ != 0u) context_.GetDevice().WaitIdle();
        return;
    }
    VkDevice device = context_.GetDevice().Handle();
    // After a device loss the frame counts as finished (nothing runs any
    // more) so that teardown releases everything without throwing.
    bool lost = false;
    try {
        context_.WaitFence(fence_, GpuWait::BeginFrame, "Wait for frame");
    } catch (const DeviceLost &) {
        lost = true;
    }
    submitted_ = false;
    std::vector<std::function<void()>> deferred;
    {
        std::lock_guard<std::mutex> lock(deferredMutex_);
        deferred.swap(deferred_);
    }
    for (auto &release : deferred) release();
    if (lost) return;
    const std::uint32_t occlusion = occlusionUsed_.load();
    occlusionResults_.assign(occlusion, 0u);
    if (occlusion != 0u) {
        vkGetQueryPoolResults(device, occlusion_, 0u, occlusion, occlusion * sizeof(std::uint64_t),
                              occlusionResults_.data(), sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT);
    }
    if (drawQueries_ != VK_NULL_HANDLE) RetireDrawQueries();
    const std::uint32_t timestamps = timestampsUsed_.load();
    timestampResults_.assign(timestamps, 0u);
    if (timestamps != 0u) {
        vkGetQueryPoolResults(device, timestamps_, 0u, timestamps, timestamps * sizeof(std::uint64_t),
                              timestampResults_.data(), sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT);
    }
    const DeviceCapabilities &capabilities = context_.GetDevice().Capabilities();
    const std::uint64_t mask = capabilities.timestampBits >= 64u ? ~std::uint64_t(0)
            : (std::uint64_t(1) << capabilities.timestampBits) - 1u;
    gpuMs_ = 0.0;
    if (capabilities.timestampBits != 0u && frameQueries_[1] < timestamps) {
        gpuMs_ = static_cast<double>((timestampResults_[frameQueries_[1]] - timestampResults_[frameQueries_[0]]) &
                                     mask) * capabilities.timestampPeriodNs * 1.0e-6;
        if (GpuProfile *profile = GpuProfile::Get()) {
            statisticsResults_.assign(std::size_t(statisticsUsed_) * 4u, 0u);
            if (statisticsUsed_ != 0u &&
                vkGetQueryPoolResults(device, statistics_, 0u, statisticsUsed_,
                                      statisticsResults_.size() * sizeof(std::uint64_t), statisticsResults_.data(),
                                      4u * sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
                statisticsResults_.clear();
            }
            profile->FrameRetired(*this, timestampResults_, mask, capabilities.timestampPeriodNs);
        }
    }
    gpuBusyMs_ = 0.0;
    if (capabilities.timestampBits != 0u) {
        for (std::size_t index = 0u; index < submitBegins_.size() && index < submitEnds_.size(); ++index) {
            const std::uint32_t begin = submitBegins_[index], end = submitEnds_[index];
            if (begin >= timestamps || end >= timestamps) continue;
            gpuBusyMs_ += static_cast<double>((timestampResults_[end] - timestampResults_[begin]) & mask) *
                    capabilities.timestampPeriodNs * 1.0e-6;
        }
        for (std::size_t index = 0u; index < slotBegins_.size() && index < slotEnds_.size(); ++index) {
            const std::uint32_t begin = slotBegins_[index], end = slotEnds_[index];
            if (begin >= timestamps || end >= timestamps) continue;
            gpuBusyMs_ += static_cast<double>((timestampResults_[end] - timestampResults_[begin]) & mask) *
                    capabilities.timestampPeriodNs * 1.0e-6;
        }
    }
    if (SubmitStats::Interval() != 0u && capabilities.timestampBits != 0u) {
        // The submissions' begin and end timestamps (the same as gpuBusyMs_'s).
        std::vector<std::uint64_t> &times = submitTimeResults_;
        times.clear();
        for (std::size_t index = 0u; index < submitBegins_.size() && index < submitEnds_.size(); ++index) {
            const std::uint32_t begin = submitBegins_[index], end = submitEnds_[index];
            if (begin >= timestamps || end >= timestamps) continue;
            times.push_back(timestampResults_[begin]);
            times.push_back(timestampResults_[end]);
        }
        const Device &gpuDevice = context_.GetDevice();
        if (context_.stats_.NeedsCalibration() && capabilities.calibratedTimestamps) {
            std::array<VkCalibratedTimestampInfoEXT, 2> infos{};
            infos[0] = {VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_EXT, nullptr, VK_TIME_DOMAIN_DEVICE_EXT};
            infos[1] = {VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_EXT, nullptr,
                        VK_TIME_DOMAIN_CLOCK_MONOTONIC_EXT};
            std::array<std::uint64_t, 2> now{};
            std::uint64_t deviation = 0u;
            if (gpuDevice.getCalibratedTimestamps(device, 2u, infos.data(), now.data(), &deviation) ==
                VK_SUCCESS) {
                context_.stats_.Calibrate(static_cast<double>(now[1]) * 1.0e-6 -
                                          SubmitStats::TicksToMs(now[0], capabilities.timestampPeriodNs));
            }
        }
        std::uint32_t segments = 0u;
        for (const auto &threadPool : pools_) {
            if (threadPool.frame == number_) segments += static_cast<std::uint32_t>(threadPool.used);
        }
        context_.stats_.Retired(times, submissions_, capabilities.timestampBits, capabilities.timestampPeriodNs,
                                passes_, segments, submittedMs_);
    }
    submissions_ = 0u;
}

void Frame::Start(std::uint64_t number) {
    VkDevice device = context_.GetDevice().Handle();
    number_ = number;
    broken_ = false;
    Check(vkResetFences(device, 1u, &fence_), "Reset frame fence");
    Check(vkResetCommandPool(device, primaryPool_, 0u), "Reset frame commands");
    ring_->Reset();
    occlusionUsed_.store(0u);
    timestampsUsed_.store(0u);
    passes_ = 0u;
    submissions_ = 0u;
    primariesUsed_ = 0u;
    timestampsReset_ = false;
    for (std::size_t index = 0u; index < slotsUsed_; ++index) {
        Slot &slot = *slots_[index];
        if (slot.used_ != 0u) Check(vkResetCommandPool(device, slot.pool_, 0u), "Reset slot commands");
        slot.used_ = 0u;
    }
    slotsUsed_ = 0u;
    queued_.clear();
    slotBegins_.clear();
    slotEnds_.clear();
    BeginPrimary();
    vkCmdResetQueryPool(primary_, occlusion_, 0u, OcclusionQueries);
    vkCmdResetQueryPool(primary_, timestamps_, 0u, TimestampQueries);
    if (statistics_ != VK_NULL_HANDLE) vkCmdResetQueryPool(primary_, statistics_, 0u, StatisticsQueries);
    if (drawQueries_ != VK_NULL_HANDLE) vkCmdResetQueryPool(primary_, drawQueries_, 0u, DrawQueries);
    drawQueriesUsed_.store(0u);
    passLabels_.clear();
    statisticsUsed_ = 0u;
    timestampsReset_ = true;
    frameQueries_ = {TimestampQuery(), ~0u};
    WriteTimestamp(frameQueries_[0], VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    submitBegins_.assign(1u, frameQueries_[0]);
    submitEnds_.clear();
    profileOverflow_ = false;
    // Cleared even unprofiled: the profile may be turned on before this frame retires.
    profileEvents_.clear();
    if (GpuProfile *profile = GpuProfile::Get()) profile->FrameStarted(*this);
}

void Frame::BeginPrimary() {
    if (primariesUsed_ == primaries_.size()) {
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = primaryPool_;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1u;
        VkCommandBuffer commands = VK_NULL_HANDLE;
        Check(vkAllocateCommandBuffers(context_.GetDevice().Handle(), &allocate, &commands),
              "Allocate frame commands");
        primaries_.push_back(commands);
    }
    primary_ = primaries_[primariesUsed_++];
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    Check(vkBeginCommandBuffer(primary_, &begin), "Begin frame commands");
    lastSubmitMs_ = SubmitStats::NowMs();
    // The first submission's start is the frame's (written once the frame's
    // queries are reset).
    if (timestampsReset_) {
        const std::uint32_t query = SpareTimestamp();
        if (query != ~0u) {
            WriteTimestamp(query, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
            submitBegins_.push_back(query);
            if (GpuProfile *profile = GpuProfile::Get()) profile->Submission(*this, query, true);
        }
    }
}

void Frame::RetireDrawQueries() {
    const std::uint32_t used = std::min(drawQueriesUsed_.load(), DrawQueries);
    std::vector<std::uint64_t> samples(used, 0u);
    if (used != 0u && vkGetQueryPoolResults(context_.GetDevice().Handle(), drawQueries_, 0u, used,
                                            used * sizeof(std::uint64_t), samples.data(), sizeof(std::uint64_t),
                                            VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
        return;
    }
    struct Totals {
        double draws = 0.0, empty = 0.0, samples = 0.0;
    };
    static std::map<std::string, Totals> totals;
    static int frames = 0;
    for (std::uint32_t query = 0u; query < used; ++query) {
        const std::uint32_t pass = drawQueryPass_[query];
        Totals &t = totals[pass < passLabels_.size() ? passLabels_[pass] : std::string("?")];
        t.draws += 1.0;
        t.empty += samples[query] == 0u ? 1.0 : 0.0;
        t.samples += static_cast<double>(samples[query]);
    }
    if (++frames < drawVisibilityEvery_) return;
    std::fprintf(stderr, "draw visibility over %d frames (draws that passed no sample when drawn):\n", frames);
    std::vector<std::pair<std::string, Totals>> sorted(totals.begin(), totals.end());
    std::sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) { return a.second.draws > b.second.draws; });
    for (const auto &[label, t] : sorted) {
        if (t.draws / frames < 1.0) continue;
        std::fprintf(stderr, "  draws %8.0f  empty %8.0f (%4.1f%%)  samples %8.2fM  %s\n", t.draws / frames,
                     t.empty / frames, 100.0 * t.empty / t.draws, t.samples / frames * 1e-6, label.c_str());
    }
    totals.clear();
    frames = 0;
}

std::uint32_t Frame::SpareTimestamp() {
    // Optional timestamps (submissions, the profile) leave the last few
    // queries to the frame's end.
    if (timestampsUsed_.load() + 8u >= TimestampQueries) return ~0u;
    return TimestampQuery();
}

void Frame::EndPrimary() {
    if (timestampsReset_ && submitEnds_.size() < submitBegins_.size()) {
        const std::uint32_t query = SpareTimestamp();
        if (query != ~0u) {
            WriteTimestamp(query, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
            submitEnds_.push_back(query);
            if (GpuProfile *profile = GpuProfile::Get()) profile->Submission(*this, query, false);
        } else {
            submitBegins_.pop_back();
        }
    }
    Check(vkEndCommandBuffer(primary_), "End frame commands");
}

VkCommandBuffer Frame::SecondaryFor(std::uint32_t thread, const Pass &pass) {
    Slot *slot = RecordingSlot();
    ThreadPool &threadPool = slot != nullptr ? slot->secondaries_
                                             : pools_[std::min<std::size_t>(thread, pools_.size() - 1u)];
    if (threadPool.frame != number_) {
        // The frame's previous use has retired (BeginFrame waited for it).
        if (threadPool.used != 0u) {
            Check(vkResetCommandPool(context_.GetDevice().Handle(), threadPool.pool, 0u), "Reset recording pool");
        }
        threadPool.used = 0u;
        threadPool.frame = number_;
    }
    if (threadPool.used == threadPool.buffers.size()) {
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = threadPool.pool;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
        allocate.commandBufferCount = 1u;
        VkCommandBuffer commands = VK_NULL_HANDLE;
        Check(vkAllocateCommandBuffers(context_.GetDevice().Handle(), &allocate, &commands),
              "Allocate pass segment");
        threadPool.buffers.push_back(commands);
    }
    VkCommandBuffer commands = threadPool.buffers[threadPool.used++];
    VkCommandBufferInheritanceRenderingInfoKHR rendering{
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO_KHR};
    rendering.colorAttachmentCount = pass.target_.colorCount;
    rendering.pColorAttachmentFormats = pass.colorFormats_.data();
    rendering.depthAttachmentFormat = pass.depthFormat_;
    rendering.stencilAttachmentFormat = pass.stencilFormat_;
    rendering.rasterizationSamples = pass.samples_;
    VkCommandBufferInheritanceInfo inheritance{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
    inheritance.pNext = &rendering;
    inheritance.occlusionQueryEnable = context_.GetDevice().Capabilities().inheritedQueries;
    if (statistics_ != VK_NULL_HANDLE) inheritance.pipelineStatistics = StatisticsFlags;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
    begin.pInheritanceInfo = &inheritance;
    Check(vkBeginCommandBuffer(commands, &begin), "Begin pass segment");
    return commands;
}

Pass &Frame::BeginPass(const PassTarget &target, const PassClear &clear) {
    if (OpenPass()) throw std::runtime_error("A pass began inside another");
    OpenPass() = std::make_unique<Pass>();
    Pass &pass = *OpenPass();
    pass.context_ = &context_;
    pass.frame_ = this;
    pass.target_ = target;
    pass.clear_ = clear;
    pass.index_ = passes_++;
    if (drawQueries_ != VK_NULL_HANDLE) passLabels_.push_back(GpuProfile::PassLabel(pass));
    if (GpuProfile *profile = GpuProfile::Get()) {
        profile->PassBegan(*this, pass);
        if (statistics_ != VK_NULL_HANDLE && statisticsUsed_ < StatisticsQueries) {
            pass.statisticsQuery_ = statisticsUsed_++;
            vkCmdBeginQuery(Primary(), statistics_, pass.statisticsQuery_, 0u);
        }
    }
    std::array<VkRenderingAttachmentInfoKHR, MaxColorAttachments> colors{};
    std::uint32_t width = target.width, height = target.height;
    for (std::uint32_t index = 0u; index < target.colorCount; ++index) {
        VkRenderingAttachmentInfoKHR &attachment = colors[index];
        attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR;
        Image *image = target.colors[index];
        if (image != nullptr) {
            image->Transition(Primary(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            attachment.imageView = image->SubView(target.colorLevels[index], target.colorLayers[index]);
            pass.colorFormats_[index] = image->Desc().format;
            pass.samples_ = image->Desc().samples;
            if (width == 0u) {
                width = image->Width(target.colorLevels[index]);
                height = image->Height(target.colorLevels[index]);
            }
        } else {
            attachment.imageView = target.externalColors[index];
            pass.colorFormats_[index] = target.externalFormats[index];
        }
        attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachment.loadOp = (clear.clearColors >> index) & 1u ? VK_ATTACHMENT_LOAD_OP_CLEAR
                : (clear.discardColors >> index) & 1u ? VK_ATTACHMENT_LOAD_OP_DONT_CARE
                : VK_ATTACHMENT_LOAD_OP_LOAD;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        std::memcpy(attachment.clearValue.color.float32, clear.colors[index].data(), sizeof(float) * 4u);
        if (Image *resolve = target.resolves[index]) {
            resolve->Transition(Primary(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            attachment.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
            attachment.resolveImageView = resolve->SubView(0u, 0u);
            attachment.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        }
    }
    VkRenderingAttachmentInfoKHR depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR};
    VkRenderingAttachmentInfoKHR stencil{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR};
    bool hasDepth = false, hasStencil = false;
    if (Image *image = target.depth) {
        const VkImageLayout layout = target.depthReadOnly ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                                          : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        image->Transition(Primary(), layout);
        const VkImageView view = image->SubView(target.depthLevel, target.depthLayer);
        hasDepth = (image->Aspect() & VK_IMAGE_ASPECT_DEPTH_BIT) != 0u;
        hasStencil = (image->Aspect() & VK_IMAGE_ASPECT_STENCIL_BIT) != 0u;
        if (hasDepth) pass.depthFormat_ = image->Desc().format;
        if (hasStencil) pass.stencilFormat_ = image->Desc().format;
        if (target.colorCount == 0u) pass.samples_ = image->Desc().samples;
        if (width == 0u) {
            width = image->Width(target.depthLevel);
            height = image->Height(target.depthLevel);
        }
        depth.imageView = view;
        depth.imageLayout = layout;
        depth.loadOp = clear.clearDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR
                : clear.discardDepth ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD;
        depth.storeOp = target.depthReadOnly ? VK_ATTACHMENT_STORE_OP_NONE_KHR : VK_ATTACHMENT_STORE_OP_STORE;
        if (target.depthReadOnly) depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depth.clearValue.depthStencil = {clear.depth, clear.stencil};
        stencil = depth;
        stencil.loadOp = clear.clearStencil ? VK_ATTACHMENT_LOAD_OP_CLEAR
                : clear.discardDepth ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD;
    }
    pass.target_.width = width;
    pass.target_.height = height;
    VkRenderingInfoKHR rendering{VK_STRUCTURE_TYPE_RENDERING_INFO_KHR};
    rendering.flags = VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT_KHR;
    rendering.renderArea = {{0, 0}, {width, height}};
    rendering.layerCount = 1u;
    rendering.colorAttachmentCount = target.colorCount;
    rendering.pColorAttachments = colors.data();
    rendering.pDepthAttachment = hasDepth ? &depth : nullptr;
    rendering.pStencilAttachment = hasStencil ? &stencil : nullptr;
    context_.GetDevice().cmdBeginRendering(Primary(), &rendering);
    return pass;
}

void Frame::DiscardPass() {
    OpenPass().reset();
    broken_ = true;
}

void Frame::EndPass(Pass &pass) {
    std::vector<VkCommandBuffer> segments;
    for (Recorder &recorder : pass.recorders_) {
        if (recorder.commands_ == VK_NULL_HANDLE) continue;
        recorder.Finish();
        segments.push_back(recorder.commands_);
    }
    if (!segments.empty()) {
        vkCmdExecuteCommands(Primary(), static_cast<std::uint32_t>(segments.size()), segments.data());
    }
    context_.GetDevice().cmdEndRendering(Primary());
    if (pass.statisticsQuery_ != ~0u) vkCmdEndQuery(Primary(), statistics_, pass.statisticsQuery_);
    if (GpuProfile *profile = GpuProfile::Get()) profile->PassEnded(*this, pass);
    // Attachments become readable by shaders, the state every image not in
    // a pass is kept in.
    const PassTarget &target = pass.target_;
    for (std::uint32_t index = 0u; index < target.colorCount; ++index) {
        for (Image *image : {target.colors[index], target.resolves[index]}) {
            if (image != nullptr && (image->Desc().usage & VK_IMAGE_USAGE_SAMPLED_BIT)) {
                image->Transition(Primary(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            }
        }
    }
    if (target.depth != nullptr && (target.depth->Desc().usage & VK_IMAGE_USAGE_SAMPLED_BIT)) {
        target.depth->Transition(Primary(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    OpenPass().reset();
}

void Frame::UploadBuffer(VkBuffer buffer, VkDeviceSize offset, const void *bytes, VkDeviceSize size) {
    if (size == 0u) return;
    const RingSpan at = ring_->Allocate(size, 16u);
    std::memcpy(at.data, bytes, size);
    VkBufferCopy copy{at.offset, offset, size};
    vkCmdCopyBuffer(Primary(), at.buffer, buffer, 1u, &copy);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT |
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT |
            VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(Primary(), VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT |
                                 VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0u, 1u, &barrier, 0u, nullptr, 0u, nullptr);
}

void Frame::Defer(std::function<void()> release) {
    std::lock_guard<std::mutex> lock(deferredMutex_);
    deferred_.push_back(std::move(release));
}

std::uint32_t Frame::OcclusionQuery() {
    const std::uint32_t query = occlusionUsed_.fetch_add(1u);
    if (query >= OcclusionQueries) throw std::runtime_error("Too many occlusion queries in a frame");
    return query;
}

std::uint32_t Frame::TimestampQuery() {
    const std::uint32_t query = timestampsUsed_.fetch_add(1u);
    if (query >= TimestampQueries) throw std::runtime_error("Too many timestamp queries in a frame");
    return query;
}

void Frame::WriteTimestamp(std::uint32_t query, VkPipelineStageFlagBits stage) {
    // Queues without timestamps leave the queries unwritten (results are
    // read only where timestampBits is set).
    if (context_.GetDevice().Capabilities().timestampBits == 0u) return;
    vkCmdWriteTimestamp(Primary(), stage, timestamps_, query);
}

thread_local Frame::Slot *threadSlot = nullptr;

Frame::Slot *Frame::RecordingSlot() const {
    Slot *slot = threadSlot;
    return slot != nullptr && slot->frame_ == this ? slot : nullptr;
}

VkCommandBuffer &Frame::Primary() {
    Slot *slot = RecordingSlot();
    return slot != nullptr ? slot->primary_ : primary_;
}

std::unique_ptr<Pass> &Frame::OpenPass() {
    Slot *slot = RecordingSlot();
    return slot != nullptr ? slot->pass_ : pass_;
}

std::vector<GpuProfile::Event> &Frame::Events() {
    Slot *slot = RecordingSlot();
    return slot != nullptr ? slot->events_ : profileEvents_;
}

VkCommandBuffer Frame::Commands() { return Primary(); }

bool Frame::InPass() { return OpenPass() != nullptr; }

Frame::Slot &Frame::OpenSlot() {
    if (RecordingSlot() != nullptr || pass_) throw std::runtime_error("A slot opened inside a pass or a slot");
    if (slotsUsed_ == slots_.size()) {
        auto slot = std::make_unique<Slot>();
        slot->frame_ = this;
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pool.queueFamilyIndex = context_.GetDevice().QueueFamily();
        Check(vkCreateCommandPool(context_.GetDevice().Handle(), &pool, nullptr, &slot->pool_),
              "Create slot command pool");
        Check(vkCreateCommandPool(context_.GetDevice().Handle(), &pool, nullptr, &slot->secondaries_.pool),
              "Create slot recording pool");
        slots_.push_back(std::move(slot));
    }
    Slot &slot = *slots_[slotsUsed_++];
    // The frame's commands so far go before the slot's.
    ring_->Flush();
    EndPrimary();
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        queued_.push_back({primary_, nullptr});
        queued_.push_back({VK_NULL_HANDLE, &slot});
    }
    slot.closed_.store(false, std::memory_order_relaxed);
    slot.joined_ = false;
    slot.ended_.clear();
    slot.submitted_ = 0u;
    slot.events_.clear();
    slot.eventsAt_ = profileEvents_.size();
    if (slot.used_ == slot.buffers_.size()) {
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = slot.pool_;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1u;
        VkCommandBuffer commands = VK_NULL_HANDLE;
        Check(vkAllocateCommandBuffers(context_.GetDevice().Handle(), &allocate, &commands),
              "Allocate slot commands");
        slot.buffers_.push_back(commands);
    }
    slot.primary_ = slot.buffers_[slot.used_++];
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    Check(vkBeginCommandBuffer(slot.primary_, &begin), "Begin slot commands");
    slot.beginQuery_ = slot.endQuery_ = ~0u;
    if (timestampsReset_ && context_.GetDevice().Capabilities().timestampBits != 0u) {
        slot.beginQuery_ = SpareTimestamp();
        if (slot.beginQuery_ != ~0u) {
            vkCmdWriteTimestamp(slot.primary_, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timestamps_, slot.beginQuery_);
        }
    }
    BeginPrimary();
    return slot;
}

void Frame::EnterSlot(Slot *slot) { threadSlot = slot; }

void Frame::CloseSlot(Slot &slot) {
    if (slot.pass_) throw std::runtime_error("A slot closed inside a pass");
    if (slot.beginQuery_ != ~0u) {
        slot.endQuery_ = SpareTimestamp();
        if (slot.endQuery_ != ~0u) {
            vkCmdWriteTimestamp(slot.primary_, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timestamps_, slot.endQuery_);
        }
    }
    Check(vkEndCommandBuffer(slot.primary_), "End slot commands");
    slot.ended_.push_back(slot.primary_);
    slot.primary_ = VK_NULL_HANDLE;
    slot.closed_.store(true, std::memory_order_release);
}

void Frame::JoinSlot(Slot &slot) {
    std::lock_guard<std::mutex> lock(queueMutex_);
    JoinSlotLocked(slot);
}

void Frame::JoinSlotLocked(Slot &slot) {
    if (slot.joined_) return;
    if (!slot.closed_.load(std::memory_order_acquire)) throw std::runtime_error("A slot joined before it closed");
    for (std::size_t index = 0u; index < queued_.size(); ++index) {
        if (queued_[index].slot != &slot) continue;
        queued_.erase(queued_.begin() + static_cast<std::ptrdiff_t>(index));
        std::vector<Queued> commands;
        for (std::size_t at = slot.submitted_; at < slot.ended_.size(); ++at) commands.push_back({slot.ended_[at], nullptr});
        queued_.insert(queued_.begin() + static_cast<std::ptrdiff_t>(index), commands.begin(), commands.end());
        break;
    }
    if (slot.beginQuery_ != ~0u && slot.endQuery_ != ~0u) {
        slotBegins_.push_back(slot.beginQuery_);
        slotEnds_.push_back(slot.endQuery_);
    }
    profileEvents_.insert(profileEvents_.begin() + static_cast<std::ptrdiff_t>(
                                  std::min(slot.eventsAt_, profileEvents_.size())),
                          std::make_move_iterator(slot.events_.begin()), std::make_move_iterator(slot.events_.end()));
    slot.events_.clear();
    slot.joined_ = true;
}

// --------------------------------------------------------------- Context

Context::Context(Device &device, std::uint32_t recordingThreads)
    : device_(device), allocator_(device), samplers_(device),
      textures_(device, 65536u), layout_(device, textures_.Layout()), pipelines_(device, layout_),
      threads_(std::max(recordingThreads, 1u)) {
    constantAlignment_ = std::max<VkDeviceSize>(device.Properties().limits.minUniformBufferOffsetAlignment, 16u);
    maxConstantBytes_ = std::min<std::uint32_t>(device.Properties().limits.maxUniformBufferRange, 65536u);
    for (auto &frame : frames_) frame = std::make_unique<Frame>(*this, threads_);
    // What unbound samplers read: GL's incomplete texture, opaque black.
    ImageDesc unbound;
    unbound.format = VK_FORMAT_R8G8B8A8_UNORM;
    unbound2D_ = std::make_unique<Image>(allocator_, unbound, "unbound 2D");
    unbound.kind = ImageKind::Cube;
    unbound.layers = 6u;
    unboundCube_ = std::make_unique<Image>(allocator_, unbound, "unbound cube");
    const std::array<std::uint32_t, 6> pixels{0xff000000u, 0xff000000u, 0xff000000u,
                                              0xff000000u, 0xff000000u, 0xff000000u};
    Buffer staging(allocator_, sizeof pixels, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, MemoryUse::Upload);
    std::memcpy(staging.Mapped(), pixels.data(), sizeof pixels);
    staging.Flush();
    device.Immediate([&](VkCommandBuffer commands) {
        for (Image *image : {unbound2D_.get(), unboundCube_.get()}) {
            image->Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, image->Desc().layers};
            copy.imageExtent = {1u, 1u, 1u};
            vkCmdCopyBufferToImage(commands, staging.Handle(), image->Handle(),
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &copy);
            image->Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
    });
    // Index 0 of the table is the unbound 2D texture.
    const VkSampler sampler = samplers_.Get(SamplerDesc{});
    textures_.Index(unbound2D_->View(), sampler);
    unboundCubeIndex_ = textures_.Index(unboundCube_->View(), sampler);
}

std::uint32_t Context::UnboundIndex(std::uint8_t kind) const {
    return kind == TexCube ? unboundCubeIndex_ : TextureTable::Unbound;
}

Context::~Context() {
    Drain();
    SaveCaches();
    for (auto &frame : frames_) frame.reset();
    unbound2D_.reset();
    unboundCube_.reset();
}

void Context::SetCacheDirectory(const std::string &directory) {
    if (directory == cacheDirectory_) return;
    SaveCaches();
    cacheDirectory_ = directory;
    SetProgramCacheDirectory(directory);
    pipelineCacheFile_.clear();
    if (directory.empty()) return;
    // The driver checks the data's own header too; the name keeps devices
    // and drivers that share a directory apart, and the pipelines of the
    // programs of other builds (never made again) out.
    const VkPhysicalDeviceProperties &properties = device_.Properties();
    char name[96];
    std::snprintf(name, sizeof name, "pipelines-%04x-%04x-%08x-%016llx.bin", properties.vendorID,
                  properties.deviceID, properties.driverVersion, static_cast<unsigned long long>(ProgramBuild()));
    pipelineCacheFile_ = (std::filesystem::path(directory) / name).string();
    const auto start = LoadProfile::Clock::now();
    pipelines_.LoadCache(pipelineCacheFile_);
    LoadProfile::Add("caches/read pipeline cache", LoadProfile::Since(start));
}

void Context::SaveCaches() {
    const auto start = LoadProfile::Clock::now();
    SaveProgramCache();
    if (!pipelineCacheFile_.empty()) pipelines_.SaveCache(pipelineCacheFile_);
    LoadProfile::Add("caches/save", LoadProfile::Since(start));
}

std::uint32_t &Context::ThreadSlot() {
    thread_local std::uint32_t slot = 0u;
    return slot;
}

Frame &Context::BeginFrame() {
    Frame &frame = *frames_[number_ % FramesInFlight];
    frame.Retire();
    if (device_.Lost()) throw DeviceLost("Begin frame: the Vulkan device was lost");
    if (frame.number_ != 0u || retired_ != 0u) retired_ = frame.number_;
    if (frame.number_ != 0u) {
        lastGpuMs_ = frame.gpuBusyMs_;
        lastGpuSpanMs_ = frame.gpuMs_;
    }
    occlusionResults_ = frame.occlusionResults_;
    if (frame.number_ != 0u) {
        occlusionHistory_.emplace_back(frame.number_, frame.occlusionResults_);
        if (occlusionHistory_.size() > 8u) occlusionHistory_.pop_front();
        timestampHistory_.emplace_back(frame.number_, frame.timestampResults_);
        if (timestampHistory_.size() > 8u) timestampHistory_.pop_front();
    }
    frame.Start(++number_);
    current_ = &frame;
    return frame;
}

void Context::EndFrame(VkSemaphore wait, VkPipelineStageFlags waitStage, VkSemaphore signal) {
    Frame &frame = *current_;
    // FOREVERVIEWER_VK_RING_STATS prints each frame's data ring use.
    static const bool ringStats = std::getenv("FOREVERVIEWER_VK_RING_STATS") != nullptr;
    if (ringStats) {
        std::fprintf(stderr, "vk frame %llu: ring %.1f MB\n", static_cast<unsigned long long>(frame.number_),
                     static_cast<double>(frame.ring_->Used()) / 1048576.0);
    }
    if (frame.pass_) throw std::runtime_error("A frame ended inside a pass");
    frame.frameQueries_[1] = frame.TimestampQuery();
    frame.WriteTimestamp(frame.frameQueries_[1], VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    if (GpuProfile *profile = GpuProfile::Get()) profile->FrameEnding(frame);
    if (wait != VK_NULL_HANDLE) pendingWaits_.push_back({wait, waitStage, 0u});
    if (signal != VK_NULL_HANDLE) pendingSignals_.push_back({signal, 0u, 0u});
    // A failed submission (a lost device) leaves no frame open.
    current_ = nullptr;
    Submit(frame, true, frame.fence_, "Submit frame");
    frame.submitted_ = true;
}

void Context::AbandonFrame() noexcept {
    if (current_ == nullptr) {
        pendingWaits_.clear();
        pendingSignals_.clear();
        return;
    }
    Frame &frame = *current_;
    current_ = nullptr;
    if (frame.pass_ == nullptr && !frame.broken_) {
        try {
            Submit(frame, true, frame.fence_, "Submit abandoned frame");
            frame.submitted_ = true;
            return;
        } catch (...) {
            // Tried below without the commands.
        }
    }
    frame.pass_.reset();
    frame.broken_ = false;
    commandsLost_ = true;
    // Queries reset and written by unsubmitted commands have no results.
    frame.occlusionUsed_.store(0u);
    frame.timestampsUsed_.store(0u);
    try {
        Submit(frame, true, frame.fence_, "Submit abandoned frame's semaphores", false);
        frame.submitted_ = true;
    } catch (...) {
        // A lost device: nothing waits any more.
        pendingWaits_.clear();
        pendingSignals_.clear();
    }
}

void Context::WaitOnNextSubmit(VkSemaphore semaphore, VkPipelineStageFlags stage, std::uint64_t value) {
    pendingWaits_.push_back({semaphore, stage, value});
}

void Context::SignalAtFrameEnd(VkSemaphore semaphore, std::uint64_t value) {
    pendingSignals_.push_back({semaphore, 0u, value});
}

void Context::Submit(Frame &frame, bool withSignals, VkFence fence, const char *operation, bool withCommands) {
    const double start = SubmitStats::Interval() != 0u ? SubmitStats::NowMs() : 0.0;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    // The command buffers before the first slot not joined (see OpenSlot).
    std::array<VkCommandBuffer, 64> buffers{};
    std::size_t ready = 0u;
    // (Held until submitted: a slot's thread may submit too, FlushSlot.)
    std::unique_lock<std::mutex> queueLock(frame.queueMutex_, std::defer_lock);
    if (withCommands) {
        queueLock.lock();
        frame.ring_->Flush();
        frame.EndPrimary();
        if (frame.queued_.empty()) {
            buffers[0] = frame.primary_;
            ready = 1u;
        } else {
            frame.queued_.push_back({frame.primary_, nullptr});
            for (bool joined = true; joined;) {
                joined = false;
                for (const Frame::Queued &queued : frame.queued_) {
                    if (queued.slot == nullptr || !queued.slot->closed_.load(std::memory_order_acquire)) continue;
                    frame.JoinSlotLocked(*queued.slot);
                    joined = true;
                    break;
                }
            }
            while (ready < frame.queued_.size() && ready < buffers.size() && frame.queued_[ready].slot == nullptr) {
                buffers[ready] = frame.queued_[ready].commands;
                ++ready;
            }
            frame.queued_.erase(frame.queued_.begin(), frame.queued_.begin() + static_cast<std::ptrdiff_t>(ready));
            if (!frame.queued_.empty() && (withSignals || fence != VK_NULL_HANDLE)) {
                throw std::runtime_error("A frame part waited for with a slot not joined");
            }
            // Everything waits behind a slot: nothing to send yet.
            if (ready == 0u) return;
        }
        submit.commandBufferCount = static_cast<std::uint32_t>(ready);
        submit.pCommandBuffers = buffers.data();
    }
    std::array<VkSemaphore, 8> waits{}, signaled{};
    std::array<VkPipelineStageFlags, 8> stages{};
    std::array<std::uint64_t, 8> waitValues{}, signalValues{};
    bool timeline = false;
    if (pendingWaits_.size() > waits.size() || pendingSignals_.size() > signaled.size()) {
        throw std::runtime_error("Too many semaphores on one frame submission");
    }
    // Waits go on the frame's first submission after they were asked for,
    // signals on its last.
    for (const SubmitSemaphore &entry : pendingWaits_) {
        stages[submit.waitSemaphoreCount] = entry.stage;
        waitValues[submit.waitSemaphoreCount] = entry.value;
        waits[submit.waitSemaphoreCount++] = entry.semaphore;
        timeline |= entry.value != 0u;
    }
    pendingWaits_.clear();
    if (withSignals) {
        for (const SubmitSemaphore &entry : pendingSignals_) {
            signalValues[submit.signalSemaphoreCount] = entry.value;
            signaled[submit.signalSemaphoreCount++] = entry.semaphore;
            timeline |= entry.value != 0u;
        }
        pendingSignals_.clear();
    }
    submit.pWaitSemaphores = waits.data();
    submit.pWaitDstStageMask = stages.data();
    submit.pSignalSemaphores = signaled.data();
    VkTimelineSemaphoreSubmitInfo values{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    if (timeline) {
        values.waitSemaphoreValueCount = submit.waitSemaphoreCount;
        values.pWaitSemaphoreValues = waitValues.data();
        values.signalSemaphoreValueCount = submit.signalSemaphoreCount;
        values.pSignalSemaphoreValues = signalValues.data();
        submit.pNext = &values;
    }
    const VkResult result = device_.Submit(submit, fence);
    // A failed submission (a lost device) leaves no frame open: its
    // commands were ended, so nothing may record into them again.
    if (result != VK_SUCCESS) current_ = nullptr;
    Check(result, operation);
    ++frame.submissions_;
    if (SubmitStats::Interval() != 0u) {
        frame.submittedMs_ = SubmitStats::NowMs();
        stats_.Wait(GpuWait::Submit, frame.submittedMs_ - start);
    }
}

void Context::WaitFence(VkFence fence, GpuWait place, const char *operation) {
    if (SubmitStats::Interval() == 0u) {
        Check(device_.Observe(vkWaitForFences(device_.Handle(), 1u, &fence, VK_TRUE, UINT64_MAX)), operation);
        return;
    }
    const double start = SubmitStats::NowMs();
    Check(device_.Observe(vkWaitForFences(device_.Handle(), 1u, &fence, VK_TRUE, UINT64_MAX)), operation);
    stats_.Wait(place, SubmitStats::NowMs() - start);
}

void Context::Flush() {
    Frame &frame = *current_;
    if (Frame::Slot *slot = frame.RecordingSlot()) {
        FlushSlot(frame, *slot);
        return;
    }
    if (frame.pass_) throw std::runtime_error("A flush inside a pass");
    Submit(frame, false, frame.fence_, "Submit frame part");
    ++frame.partsSubmitted_;
    VkDevice device = device_.Handle();
    WaitFence(frame.fence_, GpuWait::Flush, "Wait for frame part");
    Check(vkResetFences(device, 1u, &frame.fence_), "Reset frame fence");
    Check(vkResetCommandPool(device, frame.primaryPool_, 0u), "Reset frame commands");
    frame.primariesUsed_ = 0u;
    frame.BeginPrimary();
}

void Context::FlushSlot(Frame &frame, Frame::Slot &slot) { SubmitSlotPart(frame, slot, true); }

// What comes before the slot (the frame thread's commands queued before it,
// not submitted yet), then the slot's so far, in GPU order; waited for when
// `wait` (on the slot's own fence). The slot continues in a new command
// buffer.
void Context::SubmitSlotPart(Frame &frame, Frame::Slot &slot, bool wait) {
    if (slot.pass_) throw std::runtime_error(wait ? "A flush inside a pass" : "A kick inside a pass");
    VkDevice device = device_.Handle();
    if (wait && slot.fence_ == VK_NULL_HANDLE) {
        VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        Check(vkCreateFence(device, &info, nullptr, &slot.fence_), "Create slot fence");
    }
    frame.ring_->Flush();
    Check(vkEndCommandBuffer(slot.primary_), "End slot commands");
    slot.ended_.push_back(slot.primary_);
    slot.primary_ = VK_NULL_HANDLE;
    {
        std::lock_guard<std::mutex> lock(frame.queueMutex_);
        std::vector<VkCommandBuffer> buffers;
        std::size_t before = 0u;
        for (; before < frame.queued_.size() && frame.queued_[before].slot != &slot; ++before) {
            if (frame.queued_[before].slot != nullptr) throw std::runtime_error("A slot submitted behind another slot");
            buffers.push_back(frame.queued_[before].commands);
        }
        if (before == frame.queued_.size()) throw std::runtime_error("A slot submitted after it was joined");
        for (std::size_t at = slot.submitted_; at < slot.ended_.size(); ++at) buffers.push_back(slot.ended_[at]);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = static_cast<std::uint32_t>(buffers.size());
        submit.pCommandBuffers = buffers.data();
        const VkResult result = device_.Submit(submit, wait ? slot.fence_ : VK_NULL_HANDLE);
        Check(result, "Submit slot part");
        frame.queued_.erase(frame.queued_.begin(), frame.queued_.begin() + static_cast<std::ptrdiff_t>(before));
        slot.submitted_ = slot.ended_.size();
    }
    if (wait) {
        // (Not WaitFence: its wait statistics are the frame thread's.)
        Check(device_.Observe(vkWaitForFences(device, 1u, &slot.fence_, VK_TRUE, UINT64_MAX)), "Wait for slot part");
        Check(vkResetFences(device, 1u, &slot.fence_), "Reset slot fence");
    }
    // The slot continues in a new command buffer.
    if (slot.used_ == slot.buffers_.size()) {
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = slot.pool_;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1u;
        VkCommandBuffer commands = VK_NULL_HANDLE;
        Check(vkAllocateCommandBuffers(device, &allocate, &commands), "Allocate slot commands");
        slot.buffers_.push_back(commands);
    }
    slot.primary_ = slot.buffers_[slot.used_++];
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    Check(vkBeginCommandBuffer(slot.primary_, &begin), "Begin slot commands");
}

void Context::Kick() {
    Frame &frame = *current_;
    if (Frame::Slot *slot = frame.RecordingSlot()) {
        SubmitSlotPart(frame, *slot, false);
        return;
    }
    if (frame.pass_) throw std::runtime_error("A kick inside a pass");
    Submit(frame, false, VK_NULL_HANDLE, "Submit frame part");
    frame.BeginPrimary();
}

void Context::KickIfDue() {
    // Kicking every millisecond or so lets the GPU start on a frame while
    // it is still recorded: a frame's GPU work ends about its last part's
    // time after its end instead of its whole time (same images).
    static const double thresholdMs = [] {
        const char *value = std::getenv("FOREVERVIEWER_VK_KICK_US");
        return value != nullptr ? std::atof(value) / 1000.0 : 1.0;
    }();
    if (thresholdMs <= 0.0 || current_ == nullptr || current_->RecordingSlot() != nullptr || current_->pass_) return;
    // Behind a slot still recording nothing goes: kick once it closed.
    {
        std::lock_guard<std::mutex> lock(current_->queueMutex_);
        for (const Frame::Queued &queued : current_->queued_) {
            if (queued.slot != nullptr && !queued.slot->closed_.load(std::memory_order_acquire)) return;
        }
    }
    if (SubmitStats::NowMs() - current_->lastSubmitMs_ >= thresholdMs) Kick();
}

std::optional<std::uint64_t> Context::OcclusionResult(std::uint64_t number, std::uint32_t query, bool wait) {
    return ReadOcclusion(number, query, wait, true);
}

std::vector<std::optional<std::uint64_t>> Context::OcclusionResults(std::uint64_t number,
                                                                    const std::vector<std::uint32_t> &queries,
                                                                    bool wait) {
    std::vector<std::optional<std::uint64_t>> out;
    out.reserve(queries.size());
    // The first read flushes the recording frame; the part that holds the
    // others ran with it.
    for (std::size_t index = 0u; index < queries.size(); ++index) {
        out.push_back(ReadOcclusion(number, queries[index], wait, index == 0u));
    }
    return out;
}

std::optional<std::uint64_t> Context::ReadOcclusion(std::uint64_t number, std::uint32_t query, bool wait,
                                                    bool flush) {
    for (const auto &[retired, results] : occlusionHistory_) {
        if (retired == number) return query < results.size() ? results[query] : 0u;
    }
    for (auto &frame : frames_) {
        if (!frame || frame->number_ != number) continue;
        if (frame.get() == current_) {
            if (!wait) return std::nullopt;
            if (flush) Flush();
        } else if (!frame->submitted_) {
            break;
        }
        std::uint64_t samples = 0u;
        const double start = wait && SubmitStats::Interval() != 0u ? SubmitStats::NowMs() : 0.0;
        const VkResult result = vkGetQueryPoolResults(
                device_.Handle(), frame->occlusion_, query, 1u, sizeof samples, &samples, sizeof samples,
                VK_QUERY_RESULT_64_BIT | (wait ? VK_QUERY_RESULT_WAIT_BIT : 0u));
        if (start != 0.0) stats_.Wait(GpuWait::Query, SubmitStats::NowMs() - start);
        if (result == VK_NOT_READY) return std::nullopt;
        Check(result, "Read occlusion query");
        return samples;
    }
    return 0u;
}

std::optional<std::uint64_t> Context::TimestampResult(std::uint64_t number, std::uint32_t query) const {
    for (const auto &[retired, results] : timestampHistory_) {
        if (retired == number && query < results.size()) return results[query];
    }
    return std::nullopt;
}

void Context::WaitFor(std::uint64_t number) {
    if (current_ != nullptr && current_->number_ == number) {
        Flush();
        return;
    }
    for (auto &frame : frames_) {
        if (frame && frame->number_ == number && frame->submitted_) {
            WaitFence(frame->fence_, GpuWait::WaitFor, "Wait for frame");
        }
    }
}

void Context::Drain() {
    device_.FlushBatch();
    for (auto &frame : frames_) {
        if (!frame) continue;
        const bool inFlight = frame->submitted_;
        frame->Retire();
        // Its queries' results stay readable (OcclusionResult), as those of
        // a frame BeginFrame retires.
        if (inFlight && frame->number_ != 0u) {
            occlusionHistory_.emplace_back(frame->number_, frame->occlusionResults_);
            if (occlusionHistory_.size() > 8u) occlusionHistory_.pop_front();
            timestampHistory_.emplace_back(frame->number_, frame->timestampResults_);
            if (timestampHistory_.size() > 8u) timestampHistory_.pop_front();
        }
    }
}

void Context::Retire(std::function<void()> release) {
    Frame *last = nullptr;
    for (auto &frame : frames_) {
        if (frame && frame->submitted_ && (last == nullptr || frame->number_ > last->number_)) last = frame.get();
    }
    if (current_ != nullptr) last = current_;
    if (last == nullptr) {
        release();
        return;
    }
    last->Defer(std::move(release));
}

}  // namespace foreverviewer::vk
