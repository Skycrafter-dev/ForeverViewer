// Vulkan on WebGPU: submissions. vkQueueSubmit runs the recorded commands on
// the GPU thread: they become WebGPU passes, copies and dispatches; memory the
// CPU wrote is uploaded where commands read it, memory the CPU reads is read
// back once the work is done, and the fence signals then.
#include "vk/vkweb_commands.h"

#include <emscripten/emscripten.h>
#include "vk/vkweb_pipeline.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>

using namespace vkweb;

namespace vkweb {
namespace {

// --- completion of a submission

struct Completion {
    std::atomic<int> pending{1};
    VkFence_T *fence = nullptr;
    std::vector<std::pair<VkSemaphore_T *, std::uint64_t>> signals;
    std::vector<std::function<void()>> onDone;
    void Release() {
        if (pending.fetch_sub(1) != 1) return;
        for (auto &done : onDone) done();
        for (auto &signal : signals) {
            std::uint64_t current = signal.first->value.load();
            while (current < signal.second && !signal.first->value.compare_exchange_weak(current, signal.second)) {}
        }
        if (fence != nullptr) {
            std::lock_guard<std::mutex> lock(fence->mutex);
            fence->signaled = true;
            --fence->pending;
            fence->done.notify_all();
        }
        delete this;
    }
};

std::mutex idleMutex;
std::condition_variable idleDone;
int inFlight = 0;

// --- caches of WebGPU objects

struct BindGroupCache {
    std::unordered_map<std::string, wgpu::BindGroup> groups;
    std::mutex deadMutex;
    std::set<std::uint64_t> dead;
};
BindGroupCache &Groups() {
    static BindGroupCache cache;
    return cache;
}

// Default textures for unbound samplers: GL's incomplete textures read
// opaque black.
struct Defaults {
    std::map<int, wgpu::TextureView> views;
    wgpu::Sampler sampler, nearest, comparison;
    wgpu::Buffer zeroVertex;
};
Defaults &Fallbacks() {
    static Defaults defaults;
    return defaults;
}

// Array copies of textures a shader reads as one array (folded bindless
// reads, see spirv_web): kept in step by copying each member after the
// passes that draw into it.
struct Mirror {
    std::vector<VkImage_T *> images;
    std::vector<std::uint64_t> serials;
    wgpu::Texture texture;
    wgpu::TextureView view;
    bool stale = true;
};
std::map<std::vector<std::uint64_t>, std::unique_ptr<Mirror>> &Mirrors() {
    static std::map<std::vector<std::uint64_t>, std::unique_ptr<Mirror>> mirrors;
    return mirrors;
}

void CopyIntoMirror(wgpu::CommandEncoder &encoder, Mirror &mirror, std::size_t layer) {
    if (mirror.images[layer] == nullptr) {
        // A member unlike the others: cleared (depth 1: nothing shadowed).
        wgpu::TextureViewDescriptor viewDesc;
        viewDesc.dimension = wgpu::TextureViewDimension::e2D;
        viewDesc.baseArrayLayer = static_cast<std::uint32_t>(layer);
        viewDesc.arrayLayerCount = 1u;
        wgpu::RenderPassDescriptor pass;
        wgpu::RenderPassColorAttachment color;
        wgpu::RenderPassDepthStencilAttachment depth;
        const wgpu::TextureFormat format = mirror.texture.GetFormat();
        const bool isDepth = format == wgpu::TextureFormat::Depth16Unorm || format == wgpu::TextureFormat::Depth32Float ||
                format == wgpu::TextureFormat::Depth24Plus || format == wgpu::TextureFormat::Depth24PlusStencil8 ||
                format == wgpu::TextureFormat::Depth32FloatStencil8;
        if (isDepth) {
            depth.view = mirror.texture.CreateView(&viewDesc);
            depth.depthClearValue = 1.0f;
            depth.depthLoadOp = wgpu::LoadOp::Clear;
            depth.depthStoreOp = wgpu::StoreOp::Store;
            if (format == wgpu::TextureFormat::Depth24PlusStencil8 || format == wgpu::TextureFormat::Depth32FloatStencil8) {
                depth.stencilLoadOp = wgpu::LoadOp::Clear;
                depth.stencilStoreOp = wgpu::StoreOp::Store;
            }
            pass.depthStencilAttachment = &depth;
        } else {
            color.view = mirror.texture.CreateView(&viewDesc);
            color.loadOp = wgpu::LoadOp::Clear;
            color.storeOp = wgpu::StoreOp::Store;
            color.clearValue = {0.0, 0.0, 0.0, 1.0};
            pass.colorAttachmentCount = 1u;
            pass.colorAttachments = &color;
        }
        encoder.BeginRenderPass(&pass).End();
        return;
    }
    VkImage_T &image = *mirror.images[layer];
    wgpu::TexelCopyTextureInfo from, to;
    from.texture = image.Gpu();
    to.texture = mirror.texture;
    to.origin = {0u, 0u, static_cast<std::uint32_t>(layer)};
    const wgpu::Extent3D extent{image.info.extent.width, image.info.extent.height, 1u};
    encoder.CopyTextureToTexture(&from, &to, &extent);
}

wgpu::TextureView DefaultView(WebBinding::Dim dim, WebBinding::Sample sample, bool multisampled) {
    const int key = static_cast<int>(dim) * 16 + static_cast<int>(sample) * 2 + (multisampled ? 1 : 0);
    auto &views = Fallbacks().views;
    const auto found = views.find(key);
    if (found != views.end()) return found->second;
    wgpu::TextureDescriptor desc;
    desc.size = {1u, 1u, dim == WebBinding::Dim::Cube ? 6u : dim == WebBinding::Dim::CubeArray ? 6u : 1u};
    desc.dimension = dim == WebBinding::Dim::D3 ? wgpu::TextureDimension::e3D
            : dim == WebBinding::Dim::D1        ? wgpu::TextureDimension::e1D
                                                : wgpu::TextureDimension::e2D;
    desc.format = sample == WebBinding::Sample::Depth ? wgpu::TextureFormat::Depth32Float
            : sample == WebBinding::Sample::Uint      ? wgpu::TextureFormat::RGBA8Uint
            : sample == WebBinding::Sample::Sint      ? wgpu::TextureFormat::RGBA8Sint
                                                      : wgpu::TextureFormat::RGBA8Unorm;
    desc.sampleCount = multisampled ? 4u : 1u;
    desc.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst |
            (multisampled || sample == WebBinding::Sample::Depth ? wgpu::TextureUsage::RenderAttachment
                                                                 : wgpu::TextureUsage::None);
    wgpu::Texture texture = GpuDevice().CreateTexture(&desc);
    if (!multisampled && sample != WebBinding::Sample::Depth) {
        const std::uint8_t black[4] = {0u, 0u, 0u, static_cast<std::uint8_t>(sample == WebBinding::Sample::Float ? 255u : 0u)};
        for (std::uint32_t layer = 0; layer < desc.size.depthOrArrayLayers; ++layer) {
            wgpu::TexelCopyTextureInfo destination;
            destination.texture = texture;
            destination.origin = {0u, 0u, layer};
            wgpu::TexelCopyBufferLayout layout;
            layout.bytesPerRow = 4u;
            const wgpu::Extent3D extent{1u, 1u, 1u};
            GpuDevice().GetQueue().WriteTexture(&destination, black, 4u, &layout, &extent);
        }
    }
    wgpu::TextureViewDescriptor view;
    switch (dim) {
    case WebBinding::Dim::D1: view.dimension = wgpu::TextureViewDimension::e1D; break;
    case WebBinding::Dim::D2Array: view.dimension = wgpu::TextureViewDimension::e2DArray; break;
    case WebBinding::Dim::Cube: view.dimension = wgpu::TextureViewDimension::Cube; break;
    case WebBinding::Dim::CubeArray: view.dimension = wgpu::TextureViewDimension::CubeArray; break;
    case WebBinding::Dim::D3: view.dimension = wgpu::TextureViewDimension::e3D; break;
    default: view.dimension = wgpu::TextureViewDimension::e2D; break;
    }
    return views[key] = texture.CreateView(&view);
}

wgpu::Sampler DefaultSampler(bool filtering, bool comparison) {
    Defaults &defaults = Fallbacks();
    if (!defaults.sampler) {
        wgpu::SamplerDescriptor desc;
        desc.magFilter = desc.minFilter = wgpu::FilterMode::Linear;
        defaults.sampler = GpuDevice().CreateSampler(&desc);
        wgpu::SamplerDescriptor nearest;
        defaults.nearest = GpuDevice().CreateSampler(&nearest);
        wgpu::SamplerDescriptor compare;
        compare.compare = wgpu::CompareFunction::LessEqual;
        defaults.comparison = GpuDevice().CreateSampler(&compare);
    }
    return comparison ? defaults.comparison : filtering ? defaults.sampler : defaults.nearest;
}

struct Hash128 {
    std::uint64_t a = 1469598103934665603ull, b = 0x9e3779b97f4a7c15ull;
    void Add(std::uint64_t value) {
        a = (a ^ value) * 1099511628211ull;
        b = (b ^ (value + 0x632be59bd9b4e019ull)) * 0xff51afd7ed558ccdull;
        b ^= b >> 29u;
    }
    bool operator==(const Hash128 &other) const { return a == other.a && b == other.b; }
};
struct Hash128Hasher {
    std::size_t operator()(const Hash128 &hash) const { return static_cast<std::size_t>(hash.a ^ (hash.b * 31u)); }
};

using Hash128Pair = Hash128;

struct CachedGroup {
    wgpu::BindGroup group;
    std::vector<std::uint64_t> serials;  // what it names, to drop it when one dies
};
std::unordered_map<Hash128, CachedGroup, Hash128Hasher> &GroupCache() {
    static std::unordered_map<Hash128, CachedGroup, Hash128Hasher> cache;
    return cache;
}



// --- the state commands set, as a Vulkan command buffer holds it

struct BoundSets {
    VkPipelineLayout_T *layout = nullptr;
    std::array<VkDescriptorSet_T *, 4> sets{};
    std::array<std::vector<std::uint32_t>, 4> dynamic;
    // The dynamic offsets by binding (descriptor arrays: their first element's).
    std::array<std::vector<std::pair<std::uint32_t, std::uint32_t>>, 4> dynamicByBinding;
    std::array<std::vector<PushedDescriptor>, 4> pushed;
};

struct State {
    VkPipeline_T *pipeline[2]{};  // graphics, compute
    BoundSets sets[2];
    std::array<std::byte, 256> push{};
    struct Vertex {
        VkBuffer_T *buffer = nullptr;
        VkDeviceSize offset = 0u;
    };
    std::array<Vertex, 32> vertex{};
    VkBuffer_T *indexBuffer = nullptr;
    VkDeviceSize indexOffset = 0u;
    VkIndexType indexType = VK_INDEX_TYPE_UINT32;
    float viewport[6]{0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    std::int32_t scissor[4]{0, 0, 1 << 14, 1 << 14};
    float depthBias[3]{};
    std::uint32_t stencilReference = 0u, compareMask = 0xffu, writeMask = 0xffu;
    float blend[4]{};
};

std::size_t PointIndex(VkPipelineBindPoint point) { return point == VK_PIPELINE_BIND_POINT_COMPUTE ? 1u : 0u; }

Descriptor DescriptorAt(const BoundSets &bound, std::uint32_t set, std::uint32_t binding, std::uint32_t element) {
    if (set >= 4u) return {};
    if (bound.layout != nullptr && set < bound.layout->sets.size() && bound.layout->sets[set] != nullptr &&
        bound.layout->sets[set]->push) {
        for (const PushedDescriptor &pushed : bound.pushed[set]) {
            if (pushed.binding == binding && pushed.element == element) return pushed.descriptor;
        }
        return {};
    }
    return bound.sets[set] != nullptr ? bound.sets[set]->Get(binding, element) : Descriptor{};
}

std::uint32_t DynamicOffset(const BoundSets &bound, std::uint32_t set, std::uint32_t binding) {
    if (set >= 4u) return 0u;
    for (const auto &entry : bound.dynamicByBinding[set]) {
        if (entry.first == binding) return entry.second;
    }
    return 0u;
}

// A run of CPU-written draw commands (VkDrawIndirectCommand words, `stride`
// words apart) issued on the render pass in one call into JavaScript: a
// light-map bake sends millions, and the crossing per draw cost more than
// the draw.
EM_JS(void, fvw_draw_run, (void *pass, const std::uint32_t *commands, int count, int strideWords), {
    var encoder = WebGPU.getJsObject(pass);
    var at = commands >>> 2;
    for (var k = 0; k < count; k++, at += strideWords) {
        var vertices = HEAPU32[at], instances = HEAPU32[at + 1];
        if (vertices === 0 || instances === 0) continue;
        encoder.draw(vertices, instances, HEAPU32[at + 2], HEAPU32[at + 3]);
    }
});

// --- one submission's encoding

class Encoder {
public:
    Encoder() { Begin(); }

    // Ends the WebGPU commands so far and submits them (with the uploads
    // they read first), so queue writes that follow land after them.
    void Flush() {
        const auto flushStarted = std::chrono::steady_clock::now();
        struct Timer {
            std::chrono::steady_clock::time_point started;
            ~Timer() { Stats().flushMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(); }
        } timer{flushStarted};
        EndPasses();
        std::sort(uploads_.begin(), uploads_.end(), [](const UploadRange &a, const UploadRange &b) {
            return a.buffer != b.buffer ? a.buffer < b.buffer : a.first < b.first;
        });
        for (std::size_t i = 0; i < uploads_.size();) {
            VkBuffer_T *buffer = uploads_[i].buffer;
            VkDeviceSize first = uploads_[i].first, end = uploads_[i].end;
            std::size_t k = i + 1u;
            for (; k < uploads_.size() && uploads_[k].buffer == buffer && uploads_[k].first <= end; ++k) {
                end = std::max(end, uploads_[k].end);
            }
            i = k;
            UploadChanged(*buffer, first, end);
        }
        uploads_.clear();
        // Each filled segment of draw data into its buffer, then the open one.
        for (auto &[segment, bytes] : drawSegments_) {
            GpuDevice().GetQueue().WriteBuffer(DrawPool(segment), 0u, bytes.data(), bytes.size());
        }
        drawSegments_.clear();
        if (!drawData_.empty()) {
            GpuDevice().GetQueue().WriteBuffer(drawBuffer_, 0u, drawData_.data(), drawData_.size());
            drawData_.clear();
        }
        segment_ = 0u;
        drawBuffer_ = DrawPool(0u);
        wgpu::CommandBuffer commands = encoder_.Finish();
        GpuDevice().GetQueue().Submit(1u, &commands);
        Begin();
    }

    void Finish(Completion *completion);
    // Sends the pages of [first, end) that changed since last sent.
    // Sends the pages of [first, end) whose hash differs from the last sent.
    static void ComparePages(VkBuffer_T &buffer, VkDeviceSize first, VkDeviceSize end, VkDeviceSize Page) {
        const VkDeviceSize size = buffer.Gpu().GetSize();
        if (end <= first) return;
        const std::size_t pages = static_cast<std::size_t>((size + Page - 1u) / Page);
        if (buffer.pageHashes.size() != pages) buffer.pageHashes.assign(pages, 0u);
        const std::byte *host = buffer.Host();
        std::size_t runStart = ~std::size_t(0);
        const auto send = [&](std::size_t from, std::size_t to) {
            const VkDeviceSize a = from * Page, b = std::min<VkDeviceSize>(to * Page, size);
            GpuDevice().GetQueue().WriteBuffer(buffer.Gpu(), a, host + a, b - a);
            Stats().uploadBytes += b - a;
            ++Stats().uploads;
            auto &entry = Stats().uploadsByBuffer[buffer.serial];
            entry[0] += b - a;
            entry[1] = buffer.size;
            entry[2] = buffer.usage;
        };
        const auto hashStarted = std::chrono::steady_clock::now();
        for (std::size_t page = static_cast<std::size_t>(first / Page); page * Page < end; ++page) {
            const VkDeviceSize a = page * Page, b = std::min<VkDeviceSize>(a + Page, size);
            Stats().hashedBytes += b - a;
            std::uint64_t h[4] = {0x9e3779b97f4a7c15ull, 0xc2b2ae3d27d4eb4full, 0x165667b19e3779f9ull, 0x27d4eb2f165667c5ull};
            const std::byte *at = host + a;
            const std::size_t words = static_cast<std::size_t>((b - a) / 8u);
            std::size_t w = 0;
            for (; w + 4u <= words; w += 4u) {
                for (int lane = 0; lane < 4; ++lane) {
                    std::uint64_t value;
                    std::memcpy(&value, at + (w + lane) * 8u, 8u);
                    h[lane] = (h[lane] ^ value) * 0x100000001b3ull;
                }
            }
            for (; w < words; ++w) {
                std::uint64_t value;
                std::memcpy(&value, at + w * 8u, 8u);
                h[0] = (h[0] ^ value) * 0x100000001b3ull;
            }
            const std::uint64_t hash = (h[0] ^ (h[1] >> 7u) ^ (h[2] << 11u) ^ (h[3] >> 3u)) | 1u;
            const bool changed = buffer.pageHashes[page] != hash;
            buffer.pageHashes[page] = hash;
            if (changed && runStart == ~std::size_t(0)) runStart = page;
            if (!changed && runStart != ~std::size_t(0)) {
                send(runStart, page);
                runStart = ~std::size_t(0);
            }
        }
        if (runStart != ~std::size_t(0)) send(runStart, static_cast<std::size_t>((end + Page - 1u) / Page));
        Stats().hashMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - hashStarted).count();
    }
    static void UploadChanged(VkBuffer_T &buffer, VkDeviceSize first, VkDeviceSize end) {
        constexpr VkDeviceSize Page = 16384u;
        const VkDeviceSize size = buffer.Gpu().GetSize();
        // Flushed (non-coherent) memory: the ranges flushed since the last
        // upload, whatever this submission reads (FVW_FLUSH_CHECK also
        // compares the pages it reads, and says what changed unflushed).
        static const bool flushCheck = std::getenv("FVW_FLUSH_CHECK") != nullptr;
        std::vector<std::pair<VkDeviceSize, VkDeviceSize>> flushedRanges;
        static const bool forceHash = std::getenv("FVW_FLUSH_HASH") != nullptr;
        const bool tracked = !forceHash && buffer.memory != nullptr && buffer.memory->flushed.load();
        if (tracked) {
            {
                std::lock_guard<std::mutex> lock(buffer.memory->mutex);
                flushedRanges.swap(buffer.dirty);
            }
            std::sort(flushedRanges.begin(), flushedRanges.end());
            const std::byte *host = buffer.Host();
            VkDeviceSize runFirst = 0u, runEnd = 0u;
            const auto sendRun = [&] {
                const VkDeviceSize a = runFirst & ~VkDeviceSize(3u), b = std::min<VkDeviceSize>((runEnd + 3u) & ~VkDeviceSize(3u), size);
                if (b <= a) return;
                GpuDevice().GetQueue().WriteBuffer(buffer.Gpu(), a, host + a, b - a);
                Stats().uploadBytes += b - a;
                ++Stats().uploads;
                auto &entry = Stats().uploadsByBuffer[buffer.serial];
                entry[0] += b - a;
                entry[1] = buffer.size;
                entry[2] = buffer.usage;
            };
            // Flushed is "may have changed": renderers re-flush what they
            // keep from frame to frame (resident recordings). The flushed
            // pages are compared with what was sent, and the changed ones go.
            std::vector<std::pair<VkDeviceSize, VkDeviceSize>> merged;
            for (const auto &range : flushedRanges) {
                if (!merged.empty() && range.first <= merged.back().second) {
                    merged.back().second = std::max(merged.back().second, range.second);
                } else {
                    merged.push_back(range);
                }
            }
            if (!flushCheck) {
                for (const auto &range : merged) ComparePages(buffer, range.first, std::min(range.second, size), Page);
                return;
            }
            for (const auto &range : merged) {
                runFirst = range.first;
                runEnd = range.second;
                sendRun();
            }
        }
        end = std::min(end, size);
        if (end <= first) return;
        const std::size_t pages = static_cast<std::size_t>((size + Page - 1u) / Page);
        if (buffer.pageHashes.size() != pages) buffer.pageHashes.assign(pages, 0u);
        const std::byte *host = buffer.Host();
        std::size_t runStart = ~std::size_t(0);
        auto send = [&](std::size_t from, std::size_t to) {
            const VkDeviceSize a = from * Page, b = std::min<VkDeviceSize>(to * Page, size);
            GpuDevice().GetQueue().WriteBuffer(buffer.Gpu(), a, host + a, b - a);
            Stats().uploadBytes += b - a;
            ++Stats().uploads;
            auto &entry = Stats().uploadsByBuffer[buffer.serial];
            entry[0] += b - a;
            entry[1] = buffer.size;
            entry[2] = buffer.usage;
        };
        const auto hashStarted = std::chrono::steady_clock::now();
        double sendMs = 0.0;
        struct HashTimer {
            std::chrono::steady_clock::time_point started;
            double *sendMs;
            ~HashTimer() {
                Stats().hashMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count() - *sendMs;
            }
        } hashTimer{hashStarted, &sendMs};
        const auto timedSend = [&](std::size_t from, std::size_t to) {
            const auto sendStarted = std::chrono::steady_clock::now();
            send(from, to);
            sendMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - sendStarted).count();
        };
        for (std::size_t page = static_cast<std::size_t>(first / Page); page * Page < end; ++page) {
            const VkDeviceSize a = page * Page, b = std::min<VkDeviceSize>(a + Page, size);
            Stats().hashedBytes += b - a;
            // Four lanes of FNV-like mixing over 8-byte words.
            std::uint64_t h[4] = {0x9e3779b97f4a7c15ull, 0xc2b2ae3d27d4eb4full, 0x165667b19e3779f9ull, 0x27d4eb2f165667c5ull};
            const std::byte *at = host + a;
            const std::size_t words = static_cast<std::size_t>((b - a) / 8u);
            std::size_t w = 0;
            for (; w + 4u <= words; w += 4u) {
                for (int lane = 0; lane < 4; ++lane) {
                    std::uint64_t value;
                    std::memcpy(&value, at + (w + lane) * 8u, 8u);
                    h[lane] = (h[lane] ^ value) * 0x100000001b3ull;
                }
            }
            for (; w < words; ++w) {
                std::uint64_t value;
                std::memcpy(&value, at + w * 8u, 8u);
                h[0] = (h[0] ^ value) * 0x100000001b3ull;
            }
            std::uint64_t hash = (h[0] ^ (h[1] >> 7u) ^ (h[2] << 11u) ^ (h[3] >> 3u)) | 1u;
            const bool seenBefore = buffer.pageHashes[page] != 0u;
            const bool changed = buffer.pageHashes[page] != hash;
            buffer.pageHashes[page] = hash;
            if (tracked && changed && seenBefore) {
                bool covered = false;
                for (const auto &range : flushedRanges) covered = covered || (range.first < b && range.second > a);
                static std::uint64_t reported = 0u;
                if (!covered) ++Stats().unflushedPages;
                if (!covered && reported++ < 10u) {
                    std::fprintf(stderr, "FLUSHCHECK buffer %llu (size %llu, usage 0x%x) page at %llu changed unflushed\n",
                                 (unsigned long long)buffer.serial, (unsigned long long)buffer.size, buffer.usage,
                                 (unsigned long long)a);
                }
            }
            if (changed && runStart == ~std::size_t(0)) runStart = page;
            if (!changed && runStart != ~std::size_t(0)) {
                timedSend(runStart, page);
                runStart = ~std::size_t(0);
            }
        }
        if (runStart != ~std::size_t(0)) timedSend(runStart, static_cast<std::size_t>((end + Page - 1u) / Page));
    }
    void Run(VkCommandBuffer_T &buffer, State &state);
    // Array copies made since the last submission: filled now.
    void RefreshMirrors() {
        for (auto &[key, mirror] : Mirrors()) {
            if (!mirror->stale) continue;
            for (std::size_t layer = 0; layer < mirror->images.size(); ++layer) CopyIntoMirror(encoder_, *mirror, layer);
            mirror->stale = false;
        }
    }

private:
    void Begin() {
        encoder_ = GpuDevice().CreateCommandEncoder();
        pass_ = nullptr;
        compute_ = nullptr;
    }
    void EndPasses() {
        if (pass_) {
            pass_.End();
            pass_ = nullptr;
            AfterPass();
        }
        EndCompute();
    }
    void EndCompute() {
        if (compute_) {
            compute_.End();
            compute_ = nullptr;
        }
    }
    void AfterPass();
    wgpu::TextureView MirrorView(const std::vector<VkImageView_T *> &views);
    void BeginRendering(const Rendering &rendering, VkCommandBuffer_T &buffer, std::size_t at);
    void Draw(State &state, const Command &command, VkCommandBuffer_T &buffer);
    bool PrepareDraw(State &state, std::uint32_t firstInstance, std::int32_t vertexOffset, bool indexed);
    void Resolve(VkPipeline_T &pipeline, State &state, std::uint32_t firstInstance, std::int32_t vertexOffset,
                 bool compute);
    bool MakeGroups(VkPipeline_T &pipeline, const std::vector<wgpu::BindGroupLayout> &layouts,
                    std::vector<std::vector<std::uint32_t>> *offsets, std::vector<wgpu::BindGroup> *groups);
    bool BindGroups(VkPipeline_T &pipeline, State &state, const std::vector<wgpu::BindGroupLayout> &layouts,
                    std::uint32_t firstInstance, std::int32_t vertexOffset, bool compute,
                    std::vector<std::vector<std::uint32_t>> *offsets, std::vector<wgpu::BindGroup> *groups);
    wgpu::TextureView ViewFor(const WebBinding &binding, const Descriptor &descriptor, bool *unfilterable);
    std::uint32_t DrawData(const void *bytes, std::size_t size);
    // Room for `bytes` more draw data in the open segment (else the next
    // one): taken before data and the bind groups naming it are made.
    void DrawRoom(std::size_t bytes = 16384u);
    void Upload(VkBuffer_T *buffer, VkDeviceSize first, VkDeviceSize end) {
        if (buffer == nullptr || !buffer->Upload() || end <= first) return;
        uploads_.push_back({buffer, first, std::min(end, buffer->size)});
    }
    void Readback(VkBuffer_T *buffer) {
        if (buffer != nullptr && buffer->Readback()) readbacks_.insert(buffer);
    }
    void ClearInPass(const Command &command, const VkClearValue &value, State &state);
    void CopyBufferToImage(const Command &command, VkCommandBuffer_T &buffer);
    void CopyImageToBuffer(const Command &command, VkCommandBuffer_T &buffer);
    void Blit(const Command &command, VkCommandBuffer_T &buffer);
    void Resolve(const Command &command, VkCommandBuffer_T &buffer);
    void Dispatch(State &state, const Command &command);

    wgpu::CommandEncoder encoder_;
    wgpu::RenderPassEncoder pass_;
    wgpu::ComputePassEncoder compute_;
    // The pass in progress: its size and attachments' formats, what is set
    // on it.
    std::uint32_t passWidth_ = 0u, passHeight_ = 0u;
    std::array<VkImageView_T *, 8> passColors_{};
    std::uint32_t passColorCount_ = 0u;
    VkImageView_T *passDepth_ = nullptr;
    std::uint32_t passSamples_ = 1u;
    VkQueryPool_T *passQueries_ = nullptr;
    wgpu::RenderPipeline setPipeline_;
    std::string setPipelineKey_;
    std::array<wgpu::BindGroup, 4> setGroups_{};
    std::array<std::vector<std::uint32_t>, 4> setOffsets_{};
    std::array<std::pair<wgpu::Buffer, std::uint64_t>, 32> setVertex_{};
    std::pair<wgpu::Buffer, std::uint64_t> setIndex_{};
    float setViewport_[6]{-1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f};
    std::int32_t setScissor_[4]{-1, -1, -1, -1};
    std::uint32_t setStencilReference_ = ~0u;
    float setBlend_[4]{-1.0f, -1.0f, -1.0f, -1.0f};

    struct UploadRange {
        VkBuffer_T *buffer;
        VkDeviceSize first, end;
    };
    std::vector<UploadRange> uploads_;
    std::set<VkBuffer_T *> readbacks_;
    // Draw data (push constants, viewport transforms, clear values) in
    // segments of kDrawSegment bytes, one pooled buffer each: bind groups
    // name a segment's buffer, so a full segment is closed, never grown.
    static constexpr std::size_t kDrawSegment = 4u << 20u;
    static wgpu::Buffer DrawPool(std::size_t segment);
    std::vector<std::byte> drawData_;
    std::vector<std::pair<std::size_t, std::vector<std::byte>>> drawSegments_;
    std::size_t segment_ = 0u;
    static wgpu::Buffer drawBuffer_;
    // Occlusion queries ended in this submission, by pool.
    std::map<VkQueryPool_T *, std::set<std::uint32_t>> queries_;
    // Per-draw work kept between draws.
    struct ResolvedBinding {
        Descriptor descriptor;
        wgpu::TextureView view;
        std::uint32_t dynamicOffset = 0u;
        bool unfilterable = false;
    };
    std::vector<ResolvedBinding> resolved_;
    std::vector<std::vector<std::uint32_t>> drawOffsets_;
    std::vector<wgpu::BindGroup> drawGroups_;
    std::array<Hash128Pair, 4> setGroupHash_{};
    VkPipeline_T *lastDrawPipeline_ = nullptr;
    std::uint64_t lastUnfilterable_ = 0u;
    VkPipeline_T *lastKeyPipeline_ = nullptr;
    RenderKey lastKey_;
    wgpu::RenderPipeline lastMade_;
    // A dispatch's storage bindings read from copies (set << 16 | binding ->
    // buffer, size): WebGPU forbids a writable binding aliasing another.
    std::map<std::uint32_t, std::pair<wgpu::Buffer, std::uint64_t>> substitutes_;
};

wgpu::Buffer Encoder::drawBuffer_;

wgpu::Buffer Encoder::DrawPool(std::size_t segment) {
    static std::vector<wgpu::Buffer> pool;
    while (pool.size() <= segment) {
        wgpu::BufferDescriptor desc;
        desc.size = kDrawSegment;
        desc.usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst;
        pool.push_back(GpuDevice().CreateBuffer(&desc));
    }
    return pool[segment];
}

void Encoder::DrawRoom(std::size_t bytes) {
    if (!drawBuffer_) drawBuffer_ = DrawPool(segment_);
    if (drawData_.size() + 256u + bytes <= kDrawSegment) return;
    drawSegments_.emplace_back(segment_, std::move(drawData_));
    drawData_ = {};
    drawBuffer_ = DrawPool(++segment_);
}

std::uint32_t Encoder::DrawData(const void *bytes, std::size_t size) {
    DrawRoom(size + 16u);
    const std::size_t at = (drawData_.size() + 255u) & ~std::size_t(255u);
    drawData_.resize(at + std::max<std::size_t>((size + 15u) & ~std::size_t(15u), 16u), std::byte{0});
    std::memcpy(drawData_.data() + at, bytes, size);
    return static_cast<std::uint32_t>(at);
}

// The viewport WebGPU gets (inside the target) and the clip-space
// transform (sx, ox, sy, oy) that puts what the asked viewport would have
// drawn where it would have: Vulkan's y-down clip space included.
void Viewport(const State &state, std::uint32_t width, std::uint32_t height, float *webViewport, float *transform) {
    const float x = state.viewport[0], w = state.viewport[2];
    float y = state.viewport[1], h = state.viewport[3];
    // Framebuffer y = y + h/2 + ny * h/2 (Vulkan); a negative height flips.
    const float yTop = std::min(y, y + h), yHeight = std::fabs(h);
    const float vx = std::clamp(x, 0.0f, static_cast<float>(width));
    const float vy = std::clamp(yTop, 0.0f, static_cast<float>(height));
    const float vw = std::max(1.0f, std::min(x + w, static_cast<float>(width)) - vx);
    const float vh = std::max(1.0f, std::min(yTop + yHeight, static_cast<float>(height)) - vy);
    if (webViewport != nullptr) {
        webViewport[0] = vx;
        webViewport[1] = vy;
        webViewport[2] = vw;
        webViewport[3] = vh;
        webViewport[4] = std::clamp(std::min(state.viewport[4], state.viewport[5]), 0.0f, 1.0f);
        webViewport[5] = std::clamp(std::max(state.viewport[4], state.viewport[5]), 0.0f, 1.0f);
    }
    if (transform != nullptr) {
        // x: WebGPU fx = vx + (n' + 1)/2 vw must equal x + (n + 1)/2 w.
        transform[0] = w / vw;
        transform[1] = (2.0f * (x - vx) + w) / vw - 1.0f;
        // y: WebGPU fy = vy + (1 - n')/2 vh must equal y + h/2 + n h/2.
        //   n' = 1 - 2 (y + h/2 - vy)/vh - n h/vh
        transform[2] = -h / vh;
        transform[3] = 1.0f - 2.0f * (y + 0.5f * h - vy) / vh;
    }
}

// --- passes

wgpu::LoadOp Load(VkAttachmentLoadOp op) {
    return op == VK_ATTACHMENT_LOAD_OP_LOAD ? wgpu::LoadOp::Load : wgpu::LoadOp::Clear;
}
wgpu::StoreOp Store(VkAttachmentStoreOp op) {
    return op == VK_ATTACHMENT_STORE_OP_STORE ? wgpu::StoreOp::Store : wgpu::StoreOp::Discard;
}

void Encoder::BeginRendering(const Rendering &rendering, VkCommandBuffer_T &buffer, std::size_t at) {
    EndCompute();
    // The occlusion queries the pass's draws use (a pass names one set).
    passQueries_ = nullptr;
    std::function<void(VkCommandBuffer_T &, std::size_t)> scan = [&](VkCommandBuffer_T &cb, std::size_t from) {
        for (std::size_t i = from; i < cb.commands.size(); ++i) {
            const Command &c = cb.commands[i];
            if (c.kind == Cmd::EndRendering) return;
            if (c.kind == Cmd::BeginQuery && static_cast<VkQueryPool_T *>(c.p[0])->type == VK_QUERY_TYPE_OCCLUSION) {
                passQueries_ = static_cast<VkQueryPool_T *>(c.p[0]);
                return;
            }
            if (c.kind == Cmd::Execute) {
                const auto *words = cb.Items<std::uint64_t>(c);
                for (std::uint32_t k = 0; k < c.count && passQueries_ == nullptr; ++k) {
                    scan(*reinterpret_cast<VkCommandBuffer_T *>(static_cast<std::uintptr_t>(words[k])), 0u);
                }
            }
        }
    };
    scan(buffer, at + 1u);
    if (passQueries_ != nullptr && !passQueries_->gpu) {
        wgpu::QuerySetDescriptor desc;
        desc.type = wgpu::QueryType::Occlusion;
        desc.count = passQueries_->count;
        passQueries_->gpu = GpuDevice().CreateQuerySet(&desc);
    }
    std::array<wgpu::RenderPassColorAttachment, 8> colors{};
    passColorCount_ = rendering.colorCount;
    passColors_ = {};
    passWidth_ = passHeight_ = 0u;
    passSamples_ = 1u;
    for (std::uint32_t i = 0; i < rendering.colorCount; ++i) {
        const Attachment &attachment = rendering.colors[i];
        passColors_[i] = attachment.view;
        if (attachment.view == nullptr) continue;
        colors[i].view = attachment.view->Gpu();
        colors[i].loadOp = Load(attachment.load);
        colors[i].storeOp = Store(attachment.store);
        const VkClearColorValue &clear = attachment.clear.color;
        colors[i].clearValue = {clear.float32[0], clear.float32[1], clear.float32[2], clear.float32[3]};
        if (attachment.resolve != nullptr) colors[i].resolveTarget = attachment.resolve->Gpu();
        const VkImage_T &image = *attachment.view->image;
        passWidth_ = image.Width(attachment.view->range.baseMipLevel);
        passHeight_ = image.Height(attachment.view->range.baseMipLevel);
        passSamples_ = image.info.samples;
    }
    wgpu::RenderPassDepthStencilAttachment depth;
    depth.depthClearValue = 1.0f;
    const Attachment &depthAttachment = rendering.depth.view != nullptr ? rendering.depth : rendering.stencil;
    passDepth_ = depthAttachment.view;
    wgpu::RenderPassDescriptor desc;
    desc.colorAttachmentCount = rendering.colorCount;
    desc.colorAttachments = colors.data();
    if (depthAttachment.view != nullptr) {
        const FormatInfo &format = depthAttachment.view->image->format;
        depth.view = depthAttachment.view->Gpu();
        if (format.depth) {
            const Attachment &d = rendering.depth.view != nullptr ? rendering.depth : depthAttachment;
            depth.depthClearValue = d.clear.depthStencil.depth;
            // Loaded and not stored: tested only (the pass also samples it).
            if (d.load == VK_ATTACHMENT_LOAD_OP_LOAD && d.store == VK_ATTACHMENT_STORE_OP_NONE) {
                depth.depthReadOnly = true;
            } else {
                depth.depthLoadOp = Load(d.load);
                depth.depthStoreOp = Store(d.store);
            }
        }
        if (format.stencil) {
            const Attachment &s = rendering.stencil.view != nullptr ? rendering.stencil : depthAttachment;
            depth.stencilClearValue = s.clear.depthStencil.stencil;
            if (depth.depthReadOnly) {
                depth.stencilReadOnly = true;
            } else {
                depth.stencilLoadOp = Load(s.load);
                depth.stencilStoreOp = Store(s.store);
            }
        }
        desc.depthStencilAttachment = &depth;
        const VkImage_T &image = *depthAttachment.view->image;
        passWidth_ = image.Width(depthAttachment.view->range.baseMipLevel);
        passHeight_ = image.Height(depthAttachment.view->range.baseMipLevel);
        passSamples_ = image.info.samples;
    }
    if (passQueries_ != nullptr) desc.occlusionQuerySet = passQueries_->gpu;
    pass_ = encoder_.BeginRenderPass(&desc);
    setPipeline_ = nullptr;
    setPipelineKey_.clear();
    setGroups_ = {};
    setOffsets_ = {};
    setVertex_ = {};
    setIndex_ = {};
    std::fill(std::begin(setViewport_), std::end(setViewport_), -1.0f);
    std::fill(std::begin(setScissor_), std::end(setScissor_), -1);
    setStencilReference_ = ~0u;
    std::fill(std::begin(setBlend_), std::end(setBlend_), -1.0f);
}

void Encoder::AfterPass() {
    // Members of array copies drawn into: copied again.
    std::vector<VkImage_T *> drawn;
    for (std::uint32_t i = 0; i < passColorCount_; ++i) {
        if (passColors_[i] != nullptr) drawn.push_back(passColors_[i]->image);
    }
    if (passDepth_ != nullptr) drawn.push_back(passDepth_->image);
    for (auto &[key, mirror] : Mirrors()) {
        for (std::size_t layer = 0; layer < mirror->images.size(); ++layer) {
            if (mirror->images[layer] != nullptr &&
                std::find(drawn.begin(), drawn.end(), mirror->images[layer]) != drawn.end()) {
                CopyIntoMirror(encoder_, *mirror, layer);
            }
        }
    }
}

wgpu::TextureView Encoder::MirrorView(const std::vector<VkImageView_T *> &views) {
    std::vector<std::uint64_t> key;
    for (VkImageView_T *view : views) key.push_back(view != nullptr && view->image != nullptr ? view->image->serial : 0u);
    auto &mirrors = Mirrors();
    auto found = mirrors.find(key);
    if (found != mirrors.end()) return found->second->view;
    // The array takes the largest member's size and format; members unlike
    // it (an unbound slot's 1x1 stand-in) read as cleared: depth 1, black.
    VkImage_T *first = nullptr;
    for (VkImageView_T *view : views) {
        if (view == nullptr || view->image == nullptr) continue;
        if (first == nullptr || view->image->info.extent.width > first->info.extent.width) first = view->image;
    }
    if (first == nullptr) return nullptr;
    auto mirror = std::make_unique<Mirror>();
    for (VkImageView_T *view : views) {
        VkImage_T *image = view != nullptr ? view->image : nullptr;
        const bool alike = image != nullptr && image->info.extent.width == first->info.extent.width &&
                image->info.extent.height == first->info.extent.height && image->format.format == first->format.format;
        mirror->images.push_back(alike ? image : nullptr);
    }
    mirror->serials = key;
    wgpu::TextureDescriptor desc;
    desc.size = {first->info.extent.width, first->info.extent.height, static_cast<std::uint32_t>(views.size())};
    desc.format = first->format.format;
    desc.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst | wgpu::TextureUsage::RenderAttachment;
    mirror->texture = GpuDevice().CreateTexture(&desc);
    wgpu::TextureViewDescriptor viewDesc;
    viewDesc.dimension = wgpu::TextureViewDimension::e2DArray;
    if (first->format.depth && first->format.stencil) viewDesc.aspect = wgpu::TextureAspect::DepthOnly;
    mirror->view = mirror->texture.CreateView(&viewDesc);
    // Filled at the start of the next submission (no copies inside a pass).
    mirror->stale = true;
    wgpu::TextureView view = mirror->view;
    mirrors.emplace(key, std::move(mirror));
    return view;
}

// --- draws
//
// A draw resolves each of its pipeline's bindings to a resource, hashes each
// group's resources (not the dynamic offsets) and sets a group only when it
// changed; bind groups are cached by that hash.

wgpu::TextureView Encoder::ViewFor(const WebBinding &binding, const Descriptor &descriptor, bool *unfilterable) {
    *unfilterable = false;
    if (descriptor.view == nullptr || descriptor.view->image == nullptr) {
        return DefaultView(binding.dim, binding.sample, binding.multisampled);
    }
    const FormatInfo &format = descriptor.view->image->format;
    *unfilterable = binding.sample == WebBinding::Sample::Float && (!format.filterable || format.depth);
    return descriptor.view->Sampled(binding.dim, format.depth);
}

namespace {

// What a pipeline's bindings are, worked out once.
struct BindingPlan {
    std::uint32_t groups = 0u;
    std::vector<std::vector<std::uint32_t>> byGroup;  // binding indices by binding number
    std::vector<std::uint8_t> dynamic;
    std::vector<std::uint8_t> promoted;  // dynamic by the driver's choice: the offset is the descriptor's
    std::vector<std::int32_t> pairedTexture;  // samplers: their texture's index, else -1
};

BindingPlan &PlanOf(VkPipeline_T &pipeline) {
    if (pipeline.bindingPlan) return *static_cast<BindingPlan *>(pipeline.bindingPlan.get());
    auto plan = std::make_shared<BindingPlan>();
    const auto &bindings = pipeline.shaders.bindings;
    for (const WebBinding &binding : bindings) plan->groups = std::max(plan->groups, binding.group + 1u);
    plan->byGroup.resize(plan->groups);
    for (std::uint32_t i = 0; i < bindings.size(); ++i) plan->byGroup[bindings[i].group].push_back(i);
    for (auto &group : plan->byGroup) {
        std::sort(group.begin(), group.end(), [&](std::uint32_t a, std::uint32_t b) {
            return bindings[a].binding < bindings[b].binding;
        });
    }
    plan->dynamic.resize(bindings.size());
    plan->promoted.resize(bindings.size());
    plan->pairedTexture.assign(bindings.size(), -1);
    for (std::uint32_t i = 0; i < bindings.size(); ++i) {
        plan->dynamic[i] = DynamicBinding(pipeline, bindings[i]) ? 1u : 0u;
        plan->promoted[i] = PromotedBinding(pipeline, bindings[i]) ? 1u : 0u;
        if (bindings[i].type != WebBinding::Type::Sampler) continue;
        for (std::uint32_t k = 0; k < bindings.size(); ++k) {
            if (bindings[k].group == bindings[i].group && bindings[k].binding == bindings[i].texture &&
                bindings[k].type == WebBinding::Type::Texture) {
                plan->pairedTexture[i] = static_cast<std::int32_t>(k);
            }
        }
    }
    pipeline.bindingPlan = plan;
    return *plan;
}

}  // namespace

bool Encoder::BindGroups(VkPipeline_T &pipeline, State &state, const std::vector<wgpu::BindGroupLayout> &layouts,
                         std::uint32_t firstInstance, std::int32_t vertexOffset, bool compute,
                         std::vector<std::vector<std::uint32_t>> *offsets, std::vector<wgpu::BindGroup> *groups) {
    Resolve(pipeline, state, firstInstance, vertexOffset, compute);
    return MakeGroups(pipeline, layouts, offsets, groups);
}

void Encoder::Resolve(VkPipeline_T &pipeline, State &state, std::uint32_t firstInstance, std::int32_t vertexOffset,
                      bool compute) {
    DrawRoom();
    const BoundSets &bound = state.sets[compute ? 1 : 0];
    const auto &bindings = pipeline.shaders.bindings;
    const BindingPlan &plan = PlanOf(pipeline);
    // Resolve every binding.
    resolved_.resize(bindings.size());
    // The block bindless indices are read from (most read one block).
    const std::byte *lastBlock = nullptr;
    std::uint32_t lastSet = ~0u, lastBinding = ~0u;
    auto block = [&](std::uint32_t set, std::uint32_t binding) -> const std::byte * {
        if (set == lastSet && binding == lastBinding) return lastBlock;
        lastSet = set;
        lastBinding = binding;
        const Descriptor d = DescriptorAt(bound, set, binding, 0u);
        lastBlock = d.buffer != nullptr && d.buffer->Host() != nullptr
                ? d.buffer->Host() + d.offset + DynamicOffset(bound, set, binding) : nullptr;
        return lastBlock;
    };
    std::uint32_t pushOffset = ~0u, ndcOffset = ~0u;
    for (std::size_t i = 0; i < bindings.size(); ++i) {
        const WebBinding &binding = bindings[i];
        ResolvedBinding &r = resolved_[i];
        r = {};
        if (binding.source.kind == BindingSource::Kind::Descriptor) {
            r.descriptor = DescriptorAt(bound, binding.source.set, binding.source.binding, binding.source.element);
        } else if (binding.source.kind == BindingSource::Kind::Bindless) {
            auto indexAt = [&](std::uint32_t offset) {
                std::uint32_t index = 0u;
                if (binding.source.indexInPush) {
                    std::memcpy(&index, state.push.data() + offset, 4u);
                } else if (const std::byte *at = block(binding.source.indexSet, binding.source.indexBinding)) {
                    std::memcpy(&index, at + offset, 4u);
                }
                return index;
            };
            if (!binding.source.layerOffsets.empty()) {
                std::vector<VkImageView_T *> views;
                for (std::uint32_t offset : binding.source.layerOffsets) {
                    const Descriptor member = DescriptorAt(bound, binding.source.set, binding.source.binding, indexAt(offset));
                    views.push_back(member.view);
                    if (r.descriptor.sampler == nullptr) r.descriptor.sampler = member.sampler;
                }
                if (binding.type == WebBinding::Type::Texture) {
                    r.view = MirrorView(views);
                    if (!r.view) r.view = DefaultView(binding.dim, binding.sample, false);
                }
            } else {
                r.descriptor = DescriptorAt(bound, binding.source.set, binding.source.binding,
                                            indexAt(binding.source.indexOffset));
            }
        } else if (binding.source.kind == BindingSource::Kind::Push) {
            if (pushOffset == ~0u) {
                const std::uint32_t bytes = std::max(16u, pipeline.layout != nullptr ? pipeline.layout->pushBytes : 16u);
                pushOffset = DrawData(state.push.data(), std::min<std::uint32_t>(bytes, 256u));
            }
            r.dynamicOffset = pushOffset;
        } else if (binding.source.kind == BindingSource::Kind::Ndc) {
            if (ndcOffset == ~0u) {
                struct {
                    float transform[4];
                    std::int32_t draw[4];
                } ndc{};
                Viewport(state, passWidth_, passHeight_, nullptr, ndc.transform);
                ndc.draw[0] = static_cast<std::int32_t>(firstInstance);
                ndc.draw[1] = vertexOffset;
                ndcOffset = DrawData(&ndc, sizeof ndc);
            }
            r.dynamicOffset = ndcOffset;
        }
        if (binding.type == WebBinding::Type::Texture && !r.view && r.descriptor.view != nullptr) {
            const FormatInfo &format = r.descriptor.view->image->format;
            r.unfilterable = binding.sample == WebBinding::Sample::Float && (!format.filterable || format.depth);
        }
        if (plan.promoted[i]) {
            // (A substitute buffer, a mirror, is bound from its start.)
            const bool substituted = substitutes_.count(binding.source.set << 16u | binding.source.binding) != 0u;
            r.dynamicOffset = substituted ? 0u : static_cast<std::uint32_t>(r.descriptor.offset);
        } else if (plan.dynamic[i] && binding.source.kind == BindingSource::Kind::Descriptor) {
            r.dynamicOffset = DynamicOffset(bound, binding.source.set, binding.source.binding);
        }
    }
}

// The size a promoted buffer binding is given: its range rounded up to a
// power of two (so that one bind group serves the offsets and ranges a
// moving window gives), within the binding limits and the buffer; 0 when it
// cannot be (the exact range, at this offset alone).
static VkDeviceSize PromotedSize(const WebBinding &binding, const Descriptor &descriptor) {
    if (descriptor.buffer == nullptr) return 0u;
    const VkDeviceSize range = std::max<VkDeviceSize>((descriptor.range + 3u) & ~VkDeviceSize(3u), 16u);
    VkDeviceSize size = 16u;
    while (size < range) size <<= 1u;
    const VkDeviceSize limit = binding.type == WebBinding::Type::UniformBuffer
            ? GpuLimits().maxUniformBufferBindingSize : GpuLimits().maxStorageBufferBindingSize;
    if (size > limit) size = range;
    if (size > limit || descriptor.offset + size > descriptor.buffer->Gpu().GetSize()) return 0u;
    return size;
}

bool Encoder::MakeGroups(VkPipeline_T &pipeline, const std::vector<wgpu::BindGroupLayout> &layouts,
                         std::vector<std::vector<std::uint32_t>> *offsets, std::vector<wgpu::BindGroup> *groups) {
    const auto &bindings = pipeline.shaders.bindings;
    const BindingPlan &plan = PlanOf(pipeline);
    DrawRoom(0u);
    groups->resize(layouts.size());
    offsets->resize(layouts.size());
    for (std::size_t group = 0; group < layouts.size(); ++group) {
        (*offsets)[group].clear();
        Hash128 hash;
        hash.Add(reinterpret_cast<std::uintptr_t>(layouts[group].Get()));
        for (std::uint32_t i : plan.byGroup[group]) {
            const WebBinding &binding = bindings[i];
            const ResolvedBinding &r = resolved_[i];
            switch (binding.type) {
            case WebBinding::Type::Texture: case WebBinding::Type::StorageTexture:
                hash.Add(r.view ? reinterpret_cast<std::uintptr_t>(r.view.Get())
                                : (r.descriptor.view != nullptr ? r.descriptor.view->serial : 0u) << 1u | 1u);
                break;
            case WebBinding::Type::Sampler: {
                const std::int32_t texture = plan.pairedTexture[i];
                const bool filtering = !binding.comparison && (texture < 0 ||
                        (!resolved_[texture].unfilterable && bindings[texture].sample == WebBinding::Sample::Float));
                hash.Add((r.descriptor.sampler != nullptr ? r.descriptor.sampler->serial : 0u) << 2u |
                         (filtering ? 1u : 0u) | (binding.comparison ? 2u : 0u));
                break;
            }
            default:
                if (binding.source.kind == BindingSource::Kind::Push || binding.source.kind == BindingSource::Kind::Ndc) {
                    hash.Add(reinterpret_cast<std::uintptr_t>(drawBuffer_.Get()));
                    hash.Add(pipeline.layout != nullptr ? pipeline.layout->pushBytes : 0u);
                } else {
                    const auto substitute = substitutes_.find(binding.source.set << 16u | binding.source.binding);
                    if (substitute != substitutes_.end()) {
                        hash.Add(reinterpret_cast<std::uintptr_t>(substitute->second.first.Get()));
                    } else {
                        hash.Add(r.descriptor.buffer != nullptr ? r.descriptor.buffer->serial : 0u);
                        // A promoted binding's group serves every offset (its size
                        // a power of two), but where that size does not fit.
                        const VkDeviceSize promotedSize = plan.promoted[i] ? PromotedSize(binding, r.descriptor) : 0u;
                        hash.Add(promotedSize != 0u ? VkDeviceSize(0u) : r.descriptor.offset);
                        hash.Add(promotedSize != 0u ? promotedSize : r.descriptor.range);
                    }
                }
                break;
            }
            if (plan.dynamic[i] || binding.source.kind == BindingSource::Kind::Push ||
                binding.source.kind == BindingSource::Kind::Ndc) {
                (*offsets)[group].push_back(r.dynamicOffset);
            }
        }
        // Uploads of host-written buffers the draw reads.
        for (std::uint32_t i : plan.byGroup[group]) {
            const WebBinding &binding = bindings[i];
            const ResolvedBinding &r = resolved_[i];
            if (binding.source.kind != BindingSource::Kind::Descriptor || r.descriptor.buffer == nullptr) continue;
            const VkDeviceSize first = r.descriptor.offset + (plan.promoted[i] ? 0u : r.dynamicOffset);
            Upload(r.descriptor.buffer, first, first + r.descriptor.range);
            if (binding.type == WebBinding::Type::StorageBuffer) Readback(r.descriptor.buffer);
        }
        if (setGroupHash_[group] == hash && (*groups)[group]) continue;
        auto &cache = GroupCache();
        auto found = cache.find(hash);
        if (found == cache.end()) {
            static const bool missLog = std::getenv("FVW_GROUP_MISS") != nullptr;
            static std::uint64_t misses = 0u;
            if (missLog && ++misses > 3000u && misses < 3040u) {
                std::string what;
                for (std::uint32_t i : plan.byGroup[group]) {
                    const WebBinding &binding = bindings[i];
                    const ResolvedBinding &r = resolved_[i];
                    char item[160];
                    std::snprintf(item, sizeof item, " [t%d k%d buf%llu off%llu rng%llu view%llu smp%llu dyn%u pro%u]",
                                  static_cast<int>(binding.type), static_cast<int>(binding.source.kind),
                                  (unsigned long long)(r.descriptor.buffer ? r.descriptor.buffer->serial : 0u),
                                  (unsigned long long)r.descriptor.offset, (unsigned long long)r.descriptor.range,
                                  (unsigned long long)(r.view ? 1u : (r.descriptor.view ? r.descriptor.view->serial : 0u)),
                                  (unsigned long long)(r.descriptor.sampler ? r.descriptor.sampler->serial : 0u),
                                  plan.dynamic[i], plan.promoted[i]);
                    what += item;
                }
                std::fprintf(stderr, "GROUPMISS p%llu g%u%s\n", (unsigned long long)pipeline.serial, group, what.c_str());
            }
            std::vector<wgpu::BindGroupEntry> entries;
            CachedGroup made;
            for (std::uint32_t i : plan.byGroup[group]) {
                const WebBinding &binding = bindings[i];
                const ResolvedBinding &r = resolved_[i];
                wgpu::BindGroupEntry entry;
                entry.binding = binding.binding;
                switch (binding.type) {
                case WebBinding::Type::Texture: case WebBinding::Type::StorageTexture: {
                    if (r.view) {
                        entry.textureView = r.view;
                    } else {
                        bool unfilterable = false;
                        entry.textureView = ViewFor(binding, r.descriptor, &unfilterable);
                        if (r.descriptor.view != nullptr) {
                            made.serials.push_back(r.descriptor.view->serial);
                            made.serials.push_back(r.descriptor.view->image->serial);
                        }
                    }
                    break;
                }
                case WebBinding::Type::Sampler: {
                    const std::int32_t texture = plan.pairedTexture[i];
                    const bool filtering = !binding.comparison && (texture < 0 ||
                            (!resolved_[texture].unfilterable && bindings[texture].sample == WebBinding::Sample::Float));
                    entry.sampler = r.descriptor.sampler != nullptr ? r.descriptor.sampler->Gpu(filtering, binding.comparison)
                                                                    : DefaultSampler(filtering, binding.comparison);
                    if (r.descriptor.sampler != nullptr) made.serials.push_back(r.descriptor.sampler->serial);
                    break;
                }
                default:
                    if (binding.source.kind == BindingSource::Kind::Push) {
                        entry.buffer = drawBuffer_;
                        entry.size = (std::max(16u, pipeline.layout != nullptr ? pipeline.layout->pushBytes : 16u) + 15u) & ~15u;
                    } else if (binding.source.kind == BindingSource::Kind::Ndc) {
                        entry.buffer = drawBuffer_;
                        entry.size = 32u;
                    } else {
                        const auto substitute = substitutes_.find(binding.source.set << 16u | binding.source.binding);
                        if (substitute != substitutes_.end()) {
                            entry.buffer = substitute->second.first;
                            entry.size = substitute->second.second;
                        } else {
                            VkBuffer_T *buffer = r.descriptor.buffer;
                            if (buffer == nullptr) {
                                std::fprintf(stderr, "vkweb: draw without buffer for set %u binding %u\n",
                                             binding.source.set, binding.source.binding);
                                return false;
                            }
                            entry.buffer = buffer->Gpu();
                            const VkDeviceSize promotedSize = plan.promoted[i] ? PromotedSize(binding, r.descriptor) : 0u;
                            entry.offset = plan.promoted[i] ? 0u : r.descriptor.offset;
                            entry.size = promotedSize != 0u ? promotedSize : (r.descriptor.range + 3u) & ~VkDeviceSize(3u);
                            const VkDeviceSize end = r.descriptor.offset + entry.size;
                            if (end > buffer->Gpu().GetSize()) entry.size = buffer->Gpu().GetSize() - r.descriptor.offset;
                            made.serials.push_back(buffer->serial);
                        }
                    }
                    break;
                }
                entries.push_back(entry);
            }
            wgpu::BindGroupDescriptor desc;
            desc.layout = layouts[group];
            desc.entryCount = entries.size();
            desc.entries = entries.data();
            if (cache.size() > 50000u) cache.clear();
            made.group = GpuDevice().CreateBindGroup(&desc);
            ++Stats().createBindGroups;
            found = cache.emplace(hash, std::move(made)).first;
        }
        (*groups)[group] = found->second.group;
        setGroupHash_[group] = hash;
    }
    return true;
}

bool Encoder::PrepareDraw(State &state, std::uint32_t firstInstance, std::int32_t vertexOffset, bool indexed) {
    VkPipeline_T *pipeline = state.pipeline[0];
    if (pipeline == nullptr || pipeline->failed || !pass_) return false;
    std::vector<std::vector<std::uint32_t>> &offsets = drawOffsets_;
    std::vector<wgpu::BindGroup> &groups = drawGroups_;
    // Resolve first (the unfilterable textures pick the pipeline's layout).
    if (pipeline != lastDrawPipeline_) {
        setGroupHash_ = {};
        groups.clear();
    }
    // Layouts depend on which textures are unfilterable: resolve with the
    // last layouts, then again if that changes.
    RenderKey key;
    key.indexType = indexed ? (state.indexType == VK_INDEX_TYPE_UINT16 ? 1u : 2u) : 0u;
    std::copy(state.depthBias, state.depthBias + 3, key.depthBias);
    key.stencilCompareMask = state.compareMask;
    key.stencilWriteMask = state.writeMask;
    Resolve(*pipeline, state, firstInstance, vertexOffset, false);
    std::uint64_t unfilterable = 0u;
    for (std::size_t i = 0; i < resolved_.size() && i < 64u; ++i) {
        if (resolved_[i].unfilterable) unfilterable |= 1ull << i;
    }
    if (pipeline == lastDrawPipeline_ && unfilterable != lastUnfilterable_) {
        setGroupHash_ = {};
        groups.clear();
    }
    {
        const auto &layouts = Layouts(*pipeline, unfilterable);
        if (pipeline->failed) return false;
        if (!MakeGroups(*pipeline, layouts, &offsets, &groups)) return false;
    }
    key.unfilterable = unfilterable;
    lastUnfilterable_ = unfilterable;
    lastDrawPipeline_ = pipeline;
    {
        wgpu::RenderPipeline made;
        if (pipeline == lastKeyPipeline_ && key == lastKey_) {
            made = lastMade_;
        } else {
            made = RenderPipeline(*pipeline, key);
            lastKeyPipeline_ = pipeline;
            lastKey_ = key;
            lastMade_ = made;
        }
        if (!made) return false;
        if (made.Get() != setPipeline_.Get()) {
            pass_.SetPipeline(made);
            ++Stats().setPipelines;
            setPipeline_ = made;
            setGroups_ = {};
            setOffsets_ = {};
        }
    }
    for (std::size_t group = 0; group < groups.size(); ++group) {
        if (groups[group].Get() == setGroups_[group].Get() && offsets[group] == setOffsets_[group]) continue;
        pass_.SetBindGroup(static_cast<std::uint32_t>(group), groups[group], offsets[group].size(),
                           offsets[group].data());
        ++Stats().setBindGroups;
        setGroups_[group] = groups[group];
        setOffsets_[group] = offsets[group];
    }
    // Vertex buffers by the pipeline's slots.
    const std::vector<std::uint32_t> &slots = VertexSlots(*pipeline);
    for (std::size_t slot = 0; slot < slots.size(); ++slot) {
        const std::uint32_t binding = slots[slot];
        const State::Vertex &vertex = binding < state.vertex.size() ? state.vertex[binding] : State::Vertex{};
        wgpu::Buffer buffer;
        std::uint64_t offset = vertex.offset;
        if (vertex.buffer != nullptr) {
            buffer = vertex.buffer->Gpu();
        } else {
            Defaults &defaults = Fallbacks();
            if (!defaults.zeroVertex) {
                wgpu::BufferDescriptor desc;
                desc.size = 1024u;
                desc.usage = wgpu::BufferUsage::Vertex;
                defaults.zeroVertex = GpuDevice().CreateBuffer(&desc);
            }
            buffer = defaults.zeroVertex;
            offset = 0u;
        }
        if (setVertex_[slot].first.Get() != buffer.Get() || setVertex_[slot].second != offset) {
            pass_.SetVertexBuffer(static_cast<std::uint32_t>(slot), buffer, offset);
            ++Stats().otherCalls;
            setVertex_[slot] = {buffer, offset};
        }
    }
    if (indexed && state.indexBuffer != nullptr) {
        wgpu::Buffer &buffer = state.indexBuffer->Gpu();
        if (setIndex_.first.Get() != buffer.Get() || setIndex_.second != state.indexOffset) {
            pass_.SetIndexBuffer(buffer, state.indexType == VK_INDEX_TYPE_UINT16 ? wgpu::IndexFormat::Uint16
                                                                                : wgpu::IndexFormat::Uint32,
                                 state.indexOffset, buffer.GetSize() - state.indexOffset);
            setIndex_ = {buffer, state.indexOffset};
        }
    }
    // Viewport: the part of the asked one inside the target (the shader's
    // clip-space transform maps the rest, see Viewport()).
    float viewport[6];
    Viewport(state, passWidth_, passHeight_, viewport, nullptr);
    if (!std::equal(viewport, viewport + 6, setViewport_)) {
        pass_.SetViewport(viewport[0], viewport[1], viewport[2], viewport[3], viewport[4], viewport[5]);
        ++Stats().otherCalls;
        std::copy(viewport, viewport + 6, setViewport_);
    }
    std::int32_t x0 = std::clamp(state.scissor[0], 0, static_cast<std::int32_t>(passWidth_));
    std::int32_t y0 = std::clamp(state.scissor[1], 0, static_cast<std::int32_t>(passHeight_));
    std::int32_t x1 = std::clamp(state.scissor[0] + state.scissor[2], 0, static_cast<std::int32_t>(passWidth_));
    std::int32_t y1 = std::clamp(state.scissor[1] + state.scissor[3], 0, static_cast<std::int32_t>(passHeight_));
    const std::int32_t scissor[4] = {x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
    if (!std::equal(scissor, scissor + 4, setScissor_)) {
        pass_.SetScissorRect(scissor[0], scissor[1], scissor[2], scissor[3]);
        ++Stats().otherCalls;
        std::copy(scissor, scissor + 4, setScissor_);
    }
    if (pipeline->stencilTest && state.stencilReference != setStencilReference_) {
        pass_.SetStencilReference(state.stencilReference);
        setStencilReference_ = state.stencilReference;
    }
    if (!std::equal(state.blend, state.blend + 4, setBlend_)) {
        const wgpu::Color color{state.blend[0], state.blend[1], state.blend[2], state.blend[3]};
        pass_.SetBlendConstant(&color);
        std::copy(state.blend, state.blend + 4, setBlend_);
    }
    return true;
}

// The bytes a draw reads of host-written vertex and index buffers.
void UploadDrawInputs(Encoder &encoder, State &state, std::uint32_t firstVertex, std::uint32_t vertexCount,
                      std::uint32_t firstInstance, std::uint32_t instanceCount,
                      const std::function<void(VkBuffer_T *, VkDeviceSize, VkDeviceSize)> &upload) {
    VkPipeline_T *pipeline = state.pipeline[0];
    for (const auto &binding : pipeline->vertexBindings) {
        if (binding.binding >= state.vertex.size()) continue;
        const State::Vertex &vertex = state.vertex[binding.binding];
        if (vertex.buffer == nullptr || !vertex.buffer->Upload()) continue;
        std::uint32_t extent = 0u;
        for (const auto &attribute : pipeline->vertexAttributes) {
            if (attribute.binding == binding.binding) extent = std::max(extent, attribute.offset + 16u);
        }
        const bool instanced = binding.inputRate == VK_VERTEX_INPUT_RATE_INSTANCE;
        const std::uint64_t first = instanced ? firstInstance : firstVertex;
        const std::uint64_t count = instanced ? instanceCount : vertexCount;
        const VkDeviceSize begin = vertex.offset + first * binding.stride;
        const VkDeviceSize end = vertex.offset + (first + std::max<std::uint64_t>(count, 1u) - 1u) * binding.stride + extent;
        upload(vertex.buffer, begin, end);
    }
    (void)encoder;
}

void Encoder::Draw(State &state, const Command &c, VkCommandBuffer_T &) {
    ++Stats().draws;
    const auto started = std::chrono::steady_clock::now();
    struct Timer {
        std::chrono::steady_clock::time_point started;
        ~Timer() { Stats().prepareMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(); }
    } timer{started};
    const auto upload = [&](VkBuffer_T *buffer, VkDeviceSize first, VkDeviceSize end) { Upload(buffer, first, end); };
    switch (c.kind) {
    case Cmd::Draw:
        if (!PrepareDraw(state, c.u[3], 0, false)) return;
        UploadDrawInputs(*this, state, c.u[2], c.u[0], c.u[3], c.u[1], upload);
        pass_.Draw(c.u[0], c.u[1], c.u[2], c.u[3]);
        break;
    case Cmd::DrawIndexed: {
        if (!PrepareDraw(state, c.u[3], c.i, true) || state.indexBuffer == nullptr) return;
        const std::uint32_t indexBytes = state.indexType == VK_INDEX_TYPE_UINT16 ? 2u : 4u;
        const VkDeviceSize first = state.indexOffset + VkDeviceSize(c.u[2]) * indexBytes;
        Upload(state.indexBuffer, first, first + VkDeviceSize(c.u[0]) * indexBytes);
        // Vertices of host-written buffers: the range the indices reach.
        bool hostVertices = false;
        for (const auto &binding : state.pipeline[0]->vertexBindings) {
            if (binding.binding < state.vertex.size() && state.vertex[binding.binding].buffer != nullptr &&
                state.vertex[binding.binding].buffer->Upload()) {
                hostVertices = true;
            }
        }
        if (hostVertices) {
            std::uint32_t lowest = 0u, highest = 0u;
            if (state.indexBuffer->Host() != nullptr) {
                const auto scanStarted = std::chrono::steady_clock::now();
                struct ScanTimer {
                    std::chrono::steady_clock::time_point started;
                    ~ScanTimer() { Stats().indexScanMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(); }
                } scanTimer{scanStarted};
                ++Stats().indexScans;
                Stats().indexScanned += c.u[0];
                lowest = ~0u;
                const std::byte *indices = state.indexBuffer->Host() + first;
                for (std::uint32_t k = 0; k < c.u[0]; ++k) {
                    std::uint32_t index = 0u;
                    std::memcpy(&index, indices + k * indexBytes, indexBytes);
                    lowest = std::min(lowest, index);
                    highest = std::max(highest, index);
                }
                if (lowest == ~0u) lowest = 0u;
            } else {
                highest = 1u << 20u;
            }
            UploadDrawInputs(*this, state, static_cast<std::uint32_t>(std::max<std::int64_t>(0, std::int64_t(lowest) + c.i)),
                             highest - lowest + 1u, c.u[3], c.u[1], upload);
        }
        pass_.DrawIndexed(c.u[0], c.u[1], c.u[2], c.i, c.u[3]);
        break;
    }
    case Cmd::DrawIndirect: case Cmd::DrawIndexedIndirect: {
        const bool indexed = c.kind == Cmd::DrawIndexedIndirect;
        auto *buffer = static_cast<VkBuffer_T *>(c.p[0]);
        const std::uint32_t size = indexed ? 20u : 16u;
        if (buffer->Host() != nullptr && buffer->Upload()) {
            // Commands the CPU wrote: drawn directly (each its own first
            // instance and vertex offset, which shaders may read as draw
            // parameters). Shaders that read none take one preparation for
            // all (the instance index carries the first instance).
            const bool once = state.pipeline[0] != nullptr && !state.pipeline[0]->shaders.usesDrawParameters;
            bool prepared = false;
            for (std::uint32_t k = 0; k < c.u[0]; ++k) {
                std::uint32_t command[5]{};
                std::memcpy(command, buffer->Host() + c.d[0] + VkDeviceSize(k) * c.u[1], size);
                if (indexed) {
                    const std::int32_t vertexOffset = static_cast<std::int32_t>(command[3]);
                    if (command[0] == 0u || command[1] == 0u) continue;
                    if (!(once && prepared)) {
                        if (!PrepareDraw(state, command[4], vertexOffset, true) || state.indexBuffer == nullptr) return;
                        prepared = true;
                    }
                    const std::uint32_t indexBytes = state.indexType == VK_INDEX_TYPE_UINT16 ? 2u : 4u;
                    const VkDeviceSize first = state.indexOffset + VkDeviceSize(command[2]) * indexBytes;
                    Upload(state.indexBuffer, first, first + VkDeviceSize(command[0]) * indexBytes);
                    pass_.DrawIndexed(command[0], command[1], command[2], vertexOffset, command[4]);
                } else {
                    if (command[0] == 0u || command[1] == 0u) continue;
                    if (!(once && prepared)) {
                        if (!PrepareDraw(state, command[3], 0, false)) return;
                        prepared = true;
                    } else if (state.pipeline[0]->vertexBindings.empty() && c.u[1] % 4u == 0u) {
                        // The rest of the run: no vertex inputs to upload, one crossing.
                        const auto *words = reinterpret_cast<const std::uint32_t *>(
                                buffer->Host() + c.d[0] + VkDeviceSize(k) * c.u[1]);
                        Stats().draws += c.u[0] - k;
                        fvw_draw_run(pass_.Get(), words, static_cast<int>(c.u[0] - k), static_cast<int>(c.u[1] / 4u));
                        break;
                    }
                    ++Stats().draws;
                    UploadDrawInputs(*this, state, command[2], command[0], command[3], command[1],
                                     [&](VkBuffer_T *b, VkDeviceSize from, VkDeviceSize to) { Upload(b, from, to); });
                    pass_.Draw(command[0], command[1], command[2], command[3]);
                }
            }
            break;
        }
        if (!PrepareDraw(state, 0u, 0, indexed)) return;
        for (std::uint32_t k = 0; k < c.u[0]; ++k) {
            const VkDeviceSize offset = c.d[0] + VkDeviceSize(k) * c.u[1];
            if (indexed) pass_.DrawIndexedIndirect(buffer->Gpu(), offset);
            else pass_.DrawIndirect(buffer->Gpu(), offset);
        }
        break;
    }
    default:
        break;
    }
}

// --- clears inside a pass: a draw over the rectangle

struct ClearPipelines {
    std::unordered_map<std::string, wgpu::RenderPipeline> pipelines;
    wgpu::BindGroupLayout layout;
    wgpu::ShaderModule module;
};
ClearPipelines &Clears() {
    static ClearPipelines clears;
    return clears;
}

void Encoder::ClearInPass(const Command &c, const VkClearValue &value, State &state) {
    ClearPipelines &clears = Clears();
    if (!clears.module) {
        const char *code = R"(
struct Clear { color : vec4f, depth : vec4f }
@group(0) @binding(0) var<uniform> clear : Clear;
@vertex fn vs(@builtin(vertex_index) i : u32) -> @builtin(position) vec4f {
    let p = vec2f(f32((i << 1u) & 2u), f32(i & 2u));
    return vec4f(p * 2.0 - 1.0, clear.depth.x, 1.0);
}
struct Out { @location(0) c0 : vec4f, @location(1) c1 : vec4f, @location(2) c2 : vec4f, @location(3) c3 : vec4f,
             @location(4) c4 : vec4f, @location(5) c5 : vec4f, @location(6) c6 : vec4f, @location(7) c7 : vec4f }
@fragment fn fs() -> Out {
    let c = clear.color;
    return Out(c, c, c, c, c, c, c, c);
}
)";
        wgpu::ShaderSourceWGSL source;
        source.code = code;
        wgpu::ShaderModuleDescriptor desc;
        desc.nextInChain = &source;
        clears.module = GpuDevice().CreateShaderModule(&desc);
        wgpu::BindGroupLayoutEntry entry;
        entry.binding = 0u;
        entry.visibility = wgpu::ShaderStage::Vertex | wgpu::ShaderStage::Fragment;
        entry.buffer.type = wgpu::BufferBindingType::Uniform;
        entry.buffer.hasDynamicOffset = true;
        wgpu::BindGroupLayoutDescriptor layoutDesc;
        layoutDesc.entryCount = 1u;
        layoutDesc.entries = &entry;
        clears.layout = GpuDevice().CreateBindGroupLayout(&layoutDesc);
    }
    const std::uint32_t aspect = c.u[0], attachment = c.u[1];
    std::string key = std::to_string(aspect) + "/" + std::to_string(attachment) + "/" + std::to_string(passSamples_);
    for (std::uint32_t i = 0; i < passColorCount_; ++i) {
        key += "/" + std::to_string(passColors_[i] != nullptr ? static_cast<int>(passColors_[i]->image->format.format) : 0);
    }
    key += "/" + std::to_string(passDepth_ != nullptr ? static_cast<int>(passDepth_->image->format.format) : 0);
    auto found = clears.pipelines.find(key);
    if (found == clears.pipelines.end()) {
        wgpu::PipelineLayoutDescriptor layoutDesc;
        layoutDesc.bindGroupLayoutCount = 1u;
        layoutDesc.bindGroupLayouts = &clears.layout;
        wgpu::RenderPipelineDescriptor desc;
        desc.layout = GpuDevice().CreatePipelineLayout(&layoutDesc);
        desc.vertex.module = clears.module;
        desc.vertex.entryPoint = "vs";
        desc.multisample.count = passSamples_;
        std::vector<wgpu::ColorTargetState> targets(passColorCount_);
        for (std::uint32_t i = 0; i < passColorCount_; ++i) {
            targets[i].format = passColors_[i] != nullptr ? passColors_[i]->image->format.format : wgpu::TextureFormat::Undefined;
            targets[i].writeMask = (aspect & VK_IMAGE_ASPECT_COLOR_BIT) && i == attachment ? wgpu::ColorWriteMask::All
                                                                                           : wgpu::ColorWriteMask::None;
        }
        wgpu::FragmentState fragment;
        fragment.module = clears.module;
        fragment.entryPoint = "fs";
        fragment.targetCount = targets.size();
        fragment.targets = targets.data();
        desc.fragment = &fragment;
        wgpu::DepthStencilState depth;
        if (passDepth_ != nullptr) {
            const FormatInfo &format = passDepth_->image->format;
            depth.format = format.format;
            const bool writeDepth = (aspect & VK_IMAGE_ASPECT_DEPTH_BIT) && format.depth;
            depth.depthWriteEnabled = writeDepth ? wgpu::OptionalBool::True : wgpu::OptionalBool::False;
            depth.depthCompare = wgpu::CompareFunction::Always;
            if ((aspect & VK_IMAGE_ASPECT_STENCIL_BIT) && format.stencil) {
                depth.stencilFront.compare = depth.stencilBack.compare = wgpu::CompareFunction::Always;
                depth.stencilFront.passOp = depth.stencilBack.passOp = wgpu::StencilOperation::Replace;
                depth.stencilWriteMask = 0xffu;
            } else {
                depth.stencilWriteMask = 0u;
            }
            desc.depthStencil = &depth;
        }
        found = clears.pipelines.emplace(key, GpuDevice().CreateRenderPipeline(&desc)).first;
    }
    struct {
        float color[4];
        float depth[4];
    } data{};
    std::copy(value.color.float32, value.color.float32 + 4, data.color);
    data.depth[0] = value.depthStencil.depth;
    DrawRoom();
    const std::uint32_t offset = DrawData(&data, sizeof data);
    wgpu::BindGroupEntry entry;
    entry.binding = 0u;
    entry.buffer = drawBuffer_;
    entry.size = sizeof data;
    wgpu::BindGroupDescriptor groupDesc;
    groupDesc.layout = clears.layout;
    groupDesc.entryCount = 1u;
    groupDesc.entries = &entry;
    wgpu::BindGroup group = GpuDevice().CreateBindGroup(&groupDesc);
    pass_.SetPipeline(found->second);
    pass_.SetBindGroup(0u, group, 1u, &offset);
    pass_.SetViewport(0.0f, 0.0f, static_cast<float>(passWidth_), static_cast<float>(passHeight_), 0.0f, 1.0f);
    const std::int32_t x0 = std::clamp(c.i, 0, static_cast<std::int32_t>(passWidth_));
    const std::int32_t y0 = std::clamp(static_cast<std::int32_t>(c.u[2]), 0, static_cast<std::int32_t>(passHeight_));
    const std::int32_t x1 = std::clamp(c.i + static_cast<std::int32_t>(c.u[3]), 0, static_cast<std::int32_t>(passWidth_));
    const std::int32_t y1 = std::clamp(static_cast<std::int32_t>(c.u[2] + c.u[4]), 0, static_cast<std::int32_t>(passHeight_));
    pass_.SetScissorRect(x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0));
    if (aspect & VK_IMAGE_ASPECT_STENCIL_BIT) pass_.SetStencilReference(value.depthStencil.stencil);
    pass_.Draw(3u);
    // What draws set is to be set again.
    setPipeline_ = nullptr;
    setPipelineKey_.clear();
    setGroups_ = {};
    setOffsets_ = {};
    std::fill(std::begin(setViewport_), std::end(setViewport_), -1.0f);
    std::fill(std::begin(setScissor_), std::end(setScissor_), -1);
    setStencilReference_ = ~0u;
    (void)state;
}

// --- copies

std::vector<std::byte> Convert(const FormatInfo &format, const std::byte *source, std::uint32_t texels) {
    std::vector<std::byte> out(static_cast<std::size_t>(texels) * format.blockBytes);
    auto *bytes = reinterpret_cast<std::uint8_t *>(out.data());
    auto half = [](float value) {
        // float to IEEE half (round to nearest even), for converted formats.
        std::uint32_t bits = 0u;
        std::memcpy(&bits, &value, 4u);
        const std::uint32_t sign = (bits >> 16u) & 0x8000u;
        std::int32_t exponent = static_cast<std::int32_t>((bits >> 23u) & 0xffu) - 127 + 15;
        std::uint32_t mantissa = bits & 0x7fffffu;
        if (exponent <= 0) return static_cast<std::uint16_t>(sign);
        if (exponent >= 31) return static_cast<std::uint16_t>(sign | 0x7c00u);
        const std::uint32_t rounded = mantissa + 0xfffu + ((mantissa >> 13u) & 1u);
        if (rounded & 0x800000u) {
            ++exponent;
            mantissa = 0u;
        } else {
            mantissa = rounded;
        }
        if (exponent >= 31) return static_cast<std::uint16_t>(sign | 0x7c00u);
        return static_cast<std::uint16_t>(sign | (static_cast<std::uint32_t>(exponent) << 10u) | (mantissa >> 13u));
    };
    for (std::uint32_t t = 0; t < texels; ++t) {
        std::uint32_t v = 0u;
        std::memcpy(&v, source + static_cast<std::size_t>(t) * format.sourceBytes, format.sourceBytes);
        std::uint8_t *o = bytes + static_cast<std::size_t>(t) * format.blockBytes;
        auto put16 = [&](int index, float value) {
            const std::uint16_t h = half(value);
            std::memcpy(o + index * 2, &h, 2u);
        };
        switch (format.convert) {
        case FormatInfo::Convert::R5G6B5:
            o[0] = static_cast<std::uint8_t>(((v >> 11u) & 31u) * 255u / 31u);
            o[1] = static_cast<std::uint8_t>(((v >> 5u) & 63u) * 255u / 63u);
            o[2] = static_cast<std::uint8_t>((v & 31u) * 255u / 31u);
            o[3] = 255u;
            break;
        case FormatInfo::Convert::A1R5G5B5:
            o[0] = static_cast<std::uint8_t>(((v >> 10u) & 31u) * 255u / 31u);
            o[1] = static_cast<std::uint8_t>(((v >> 5u) & 31u) * 255u / 31u);
            o[2] = static_cast<std::uint8_t>((v & 31u) * 255u / 31u);
            o[3] = (v & 0x8000u) ? 255u : 0u;
            break;
        case FormatInfo::Convert::B4G4R4A4:
            // VK_FORMAT_B4G4R4A4_UNORM_PACK16: B in bits 12-15, G 8-11, R 4-7, A 0-3.
            o[0] = static_cast<std::uint8_t>(((v >> 4u) & 15u) * 17u);
            o[1] = static_cast<std::uint8_t>(((v >> 8u) & 15u) * 17u);
            o[2] = static_cast<std::uint8_t>(((v >> 12u) & 15u) * 17u);
            o[3] = static_cast<std::uint8_t>((v & 15u) * 17u);
            break;
        case FormatInfo::Convert::R16Unorm: {
            const float value = static_cast<float>(v & 0xffffu) / 65535.0f;
            std::memcpy(o, &value, 4u);
            break;
        }
        case FormatInfo::Convert::R16G16Unorm:
            put16(0, static_cast<float>(v & 0xffffu) / 65535.0f);
            put16(1, static_cast<float>(v >> 16u) / 65535.0f);
            break;
        case FormatInfo::Convert::R16G16Snorm:
            put16(0, std::max(-1.0f, static_cast<float>(static_cast<std::int16_t>(v & 0xffffu)) / 32767.0f));
            put16(1, std::max(-1.0f, static_cast<float>(static_cast<std::int16_t>(v >> 16u)) / 32767.0f));
            break;
        case FormatInfo::Convert::A2B10G10R10Snorm: {
            auto field = [&](std::uint32_t shift, std::uint32_t bits) {
                std::int32_t value = static_cast<std::int32_t>((v >> shift) & ((1u << bits) - 1u));
                if (value & (1 << (bits - 1u))) value -= 1 << bits;
                return std::max(-1.0f, static_cast<float>(value) / static_cast<float>((1 << (bits - 1u)) - 1));
            };
            put16(0, field(0u, 10u));
            put16(1, field(10u, 10u));
            put16(2, field(20u, 10u));
            put16(3, field(30u, 2u));
            break;
        }
        case FormatInfo::Convert::R8G8B8A8Uscaled:
            for (int k = 0; k < 4; ++k) put16(k, static_cast<float>((v >> (8u * k)) & 255u));
            break;
        default:
            break;
        }
    }
    return out;
}

void Encoder::CopyBufferToImage(const Command &c, VkCommandBuffer_T &cb) {
    auto *source = static_cast<VkBuffer_T *>(c.p[0]);
    auto *image = static_cast<VkImage_T *>(c.p[1]);
    const FormatInfo &format = image->format;
    const auto *regions = cb.Items<VkBufferImageCopy>(c);
    bool flushed = false;
    for (std::uint32_t r = 0; r < c.count; ++r) {
        const VkBufferImageCopy &region = regions[r];
        // Block-compressed extents are whole blocks (WebGPU's mips are padded to them).
        const std::uint32_t block = format.blockSize;
        const std::uint32_t width = (region.imageExtent.width + block - 1u) / block * block;
        const std::uint32_t height = (region.imageExtent.height + block - 1u) / block * block;
        const std::uint32_t rowTexels = region.bufferRowLength != 0u ? region.bufferRowLength : region.imageExtent.width;
        const std::uint32_t imageRows = region.bufferImageHeight != 0u ? region.bufferImageHeight : region.imageExtent.height;
        const std::uint32_t blocksWide = (rowTexels + format.blockSize - 1u) / format.blockSize;
        const std::uint32_t blockRows = (height + format.blockSize - 1u) / format.blockSize;
        const std::uint32_t copyBlocksWide = (width + format.blockSize - 1u) / format.blockSize;
        const std::uint32_t sourceTexelBytes = format.sourceBytes != 0u ? format.sourceBytes : format.blockBytes;
        const std::uint32_t sourceRowBytes = blocksWide * sourceTexelBytes;
        const std::uint32_t layerBytes = sourceRowBytes * ((imageRows + format.blockSize - 1u) / format.blockSize);
        const std::uint32_t depth = std::max(region.imageExtent.depth, 1u);
        const std::uint32_t layers = std::max(region.imageSubresource.layerCount, 1u);
        wgpu::TexelCopyTextureInfo destination;
        destination.texture = image->Gpu();
        destination.mipLevel = region.imageSubresource.mipLevel;
        destination.aspect = format.depth && format.stencil
                ? ((region.imageSubresource.aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT) ? wgpu::TextureAspect::StencilOnly
                                                                                     : wgpu::TextureAspect::DepthOnly)
                : wgpu::TextureAspect::All;
        if (source->Host() != nullptr && source->Upload()) {
            // From host memory: written through the queue (in order: what
            // was recorded before is submitted first).
            if (!flushed) {
                Flush();
                flushed = true;
            }
            for (std::uint32_t slice = 0; slice < depth * layers; ++slice) {
                const std::byte *bytes = source->Host() + region.bufferOffset + static_cast<std::size_t>(slice) * layerBytes;
                std::vector<std::byte> converted;
                std::uint32_t rowBytes = sourceRowBytes;
                if (format.convert != FormatInfo::Convert::None) {
                    const auto convertStarted = std::chrono::steady_clock::now();
                    converted = Convert(format, bytes, rowTexels * height);
                    bytes = converted.data();
                    rowBytes = rowTexels * format.blockBytes;
                    Stats().convertMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - convertStarted).count();
                    Stats().convertedBytes += converted.size();
                }
                ++Stats().textureWrites;
                Stats().textureBytes += static_cast<std::size_t>(rowBytes) * blockRows;
                destination.origin = {static_cast<std::uint32_t>(region.imageOffset.x),
                                      static_cast<std::uint32_t>(region.imageOffset.y),
                                      layers > 1u ? region.imageSubresource.baseArrayLayer + slice
                                                  : static_cast<std::uint32_t>(region.imageOffset.z) + slice +
                                                            region.imageSubresource.baseArrayLayer};
                wgpu::TexelCopyBufferLayout layout;
                layout.bytesPerRow = rowBytes;
                layout.rowsPerImage = blockRows;
                const wgpu::Extent3D extent{width, height, 1u};
                GpuDevice().GetQueue().WriteTexture(&destination, bytes, static_cast<std::size_t>(rowBytes) * blockRows,
                                                    &layout, &extent);
            }
            continue;
        }
        // From GPU memory: row by row unless rows are 256-byte multiples.
        if (format.convert != FormatInfo::Convert::None) {
            std::fprintf(stderr, "vkweb: converted format copied from GPU memory\n");
            continue;
        }
        EndPasses();
        for (std::uint32_t slice = 0; slice < depth * layers; ++slice) {
            const VkDeviceSize sliceOffset = region.bufferOffset + VkDeviceSize(slice) * layerBytes;
            const std::uint32_t z = layers > 1u ? region.imageSubresource.baseArrayLayer + slice
                                                : static_cast<std::uint32_t>(region.imageOffset.z) + slice +
                                                          region.imageSubresource.baseArrayLayer;
            if (sourceRowBytes % 256u == 0u) {
                wgpu::TexelCopyBufferInfo from;
                from.buffer = source->Gpu();
                from.layout.offset = sliceOffset;
                from.layout.bytesPerRow = sourceRowBytes;
                from.layout.rowsPerImage = blockRows;
                destination.origin = {static_cast<std::uint32_t>(region.imageOffset.x),
                                      static_cast<std::uint32_t>(region.imageOffset.y), z};
                const wgpu::Extent3D extent{width, height, 1u};
                encoder_.CopyBufferToTexture(&from, &destination, &extent);
                continue;
            }
            for (std::uint32_t row = 0; row < blockRows; ++row) {
                wgpu::TexelCopyBufferInfo from;
                from.buffer = source->Gpu();
                from.layout.offset = sliceOffset + VkDeviceSize(row) * sourceRowBytes;
                from.layout.bytesPerRow = wgpu::kCopyStrideUndefined;
                destination.origin = {static_cast<std::uint32_t>(region.imageOffset.x),
                                      static_cast<std::uint32_t>(region.imageOffset.y) + row * format.blockSize, z};
                const wgpu::Extent3D extent{width, std::min(format.blockSize, height - row * format.blockSize), 1u};
                encoder_.CopyBufferToTexture(&from, &destination, &extent);
            }
        }
    }
}

void Encoder::CopyImageToBuffer(const Command &c, VkCommandBuffer_T &cb) {
    auto *image = static_cast<VkImage_T *>(c.p[0]);
    auto *destination = static_cast<VkBuffer_T *>(c.p[1]);
    const FormatInfo &format = image->format;
    const auto *regions = cb.Items<VkBufferImageCopy>(c);
    EndPasses();
    for (std::uint32_t r = 0; r < c.count; ++r) {
        const VkBufferImageCopy &region = regions[r];
        const std::uint32_t width = (region.imageExtent.width + format.blockSize - 1u) / format.blockSize * format.blockSize;
        const std::uint32_t height = (region.imageExtent.height + format.blockSize - 1u) / format.blockSize * format.blockSize;
        const std::uint32_t rowTexels = region.bufferRowLength != 0u ? region.bufferRowLength : region.imageExtent.width;
        const std::uint32_t rowBytes = (rowTexels + format.blockSize - 1u) / format.blockSize * format.blockBytes;
        const std::uint32_t copyRowBytes = (width + format.blockSize - 1u) / format.blockSize * format.blockBytes;
        const std::uint32_t blockRows = (height + format.blockSize - 1u) / format.blockSize;
        wgpu::TexelCopyTextureInfo from;
        from.texture = image->Gpu();
        from.mipLevel = region.imageSubresource.mipLevel;
        from.aspect = format.depth && format.stencil
                ? ((region.imageSubresource.aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT) ? wgpu::TextureAspect::StencilOnly
                                                                                     : wgpu::TextureAspect::DepthOnly)
                : wgpu::TextureAspect::All;
        for (std::uint32_t row = 0; row < blockRows; ++row) {
            from.origin = {static_cast<std::uint32_t>(region.imageOffset.x),
                           static_cast<std::uint32_t>(region.imageOffset.y) + row * format.blockSize,
                           region.imageSubresource.baseArrayLayer + static_cast<std::uint32_t>(region.imageOffset.z)};
            wgpu::TexelCopyBufferInfo to;
            to.buffer = destination->Gpu();
            to.layout.offset = region.bufferOffset + VkDeviceSize(row) * rowBytes;
            to.layout.bytesPerRow = wgpu::kCopyStrideUndefined;
            (void)copyRowBytes;
            const wgpu::Extent3D extent{width, std::min(format.blockSize, height - row * format.blockSize), 1u};
            encoder_.CopyTextureToBuffer(&from, &to, &extent);
        }
    }
    Readback(destination);
}

// Scaled copies by drawing (WebGPU has no blit).
struct BlitPipelines {
    wgpu::ShaderModule module;
    wgpu::BindGroupLayout layout;
    std::unordered_map<int, wgpu::RenderPipeline> pipelines;
    wgpu::Sampler linear, nearest;
    // Depth: texels loaded, written as fragment depth.
    wgpu::ShaderModule depthModule;
    wgpu::BindGroupLayout depthLayout;
};
BlitPipelines &Blits() {
    static BlitPipelines blits;
    return blits;
}

void BlitRect(wgpu::CommandEncoder &encoder, VkImage_T &source, std::uint32_t sourceLevel, std::uint32_t sourceLayer,
              const VkOffset3D *from, VkImage_T &destination, std::uint32_t destinationLevel,
              std::uint32_t destinationLayer, const VkOffset3D *to, bool linear,
              const std::function<std::uint32_t(const void *, std::size_t)> &data, wgpu::Buffer &drawBuffer) {
    BlitPipelines &blits = Blits();
    if (!blits.module) {
        const char *code = R"(
struct Blit { rect : vec4f, level : vec4f }
@group(0) @binding(0) var<uniform> blit : Blit;
@group(0) @binding(1) var source : texture_2d<f32>;
@group(0) @binding(2) var sampling : sampler;
struct Out { @builtin(position) position : vec4f, @location(0) uv : vec2f }
@vertex fn vs(@builtin(vertex_index) i : u32) -> Out {
    let p = vec2f(f32((i << 1u) & 2u), f32(i & 2u));
    var out : Out;
    out.position = vec4f(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
    out.uv = blit.rect.xy + p * blit.rect.zw;
    return out;
}
@fragment fn fs(in : Out) -> @location(0) vec4f {
    return textureSampleLevel(source, sampling, in.uv, blit.level.x);
}
)";
        wgpu::ShaderSourceWGSL wgsl;
        wgsl.code = code;
        wgpu::ShaderModuleDescriptor desc;
        desc.nextInChain = &wgsl;
        blits.module = GpuDevice().CreateShaderModule(&desc);
        std::array<wgpu::BindGroupLayoutEntry, 3> entries{};
        entries[0].binding = 0u;
        entries[0].visibility = wgpu::ShaderStage::Vertex | wgpu::ShaderStage::Fragment;
        entries[0].buffer.type = wgpu::BufferBindingType::Uniform;
        entries[0].buffer.hasDynamicOffset = true;
        entries[1].binding = 1u;
        entries[1].visibility = wgpu::ShaderStage::Fragment;
        entries[1].texture.sampleType = wgpu::TextureSampleType::Float;
        entries[2].binding = 2u;
        entries[2].visibility = wgpu::ShaderStage::Fragment;
        entries[2].sampler.type = wgpu::SamplerBindingType::Filtering;
        wgpu::BindGroupLayoutDescriptor layoutDesc;
        layoutDesc.entryCount = entries.size();
        layoutDesc.entries = entries.data();
        blits.layout = GpuDevice().CreateBindGroupLayout(&layoutDesc);
        wgpu::SamplerDescriptor sampler;
        sampler.magFilter = sampler.minFilter = wgpu::FilterMode::Linear;
        blits.linear = GpuDevice().CreateSampler(&sampler);
        wgpu::SamplerDescriptor nearest;
        blits.nearest = GpuDevice().CreateSampler(&nearest);
    }
    const wgpu::TextureFormat format = destination.format.format;
    const bool depth = destination.format.depth;
    if (depth && !blits.depthModule) {
        const char *code = R"(
struct Blit { rect : vec4f, level : vec4f }
@group(0) @binding(0) var<uniform> blit : Blit;
@group(0) @binding(1) var source : texture_depth_2d;
struct Out { @builtin(position) position : vec4f, @location(0) uv : vec2f }
@vertex fn vs(@builtin(vertex_index) i : u32) -> Out {
    let p = vec2f(f32((i << 1u) & 2u), f32(i & 2u));
    var out : Out;
    out.position = vec4f(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
    out.uv = blit.rect.xy + p * blit.rect.zw;
    return out;
}
@fragment fn fs(in : Out) -> @builtin(frag_depth) f32 {
    let size = vec2f(textureDimensions(source, 0));
    let texel = clamp(vec2i(floor(in.uv * size)), vec2i(0), vec2i(size) - 1);
    return textureLoad(source, texel, 0);
}
)";
        wgpu::ShaderSourceWGSL wgsl;
        wgsl.code = code;
        wgpu::ShaderModuleDescriptor moduleDesc;
        moduleDesc.nextInChain = &wgsl;
        blits.depthModule = GpuDevice().CreateShaderModule(&moduleDesc);
        std::array<wgpu::BindGroupLayoutEntry, 2> entries{};
        entries[0].binding = 0u;
        entries[0].visibility = wgpu::ShaderStage::Vertex | wgpu::ShaderStage::Fragment;
        entries[0].buffer.type = wgpu::BufferBindingType::Uniform;
        entries[0].buffer.hasDynamicOffset = true;
        entries[1].binding = 1u;
        entries[1].visibility = wgpu::ShaderStage::Fragment;
        entries[1].texture.sampleType = wgpu::TextureSampleType::Depth;
        wgpu::BindGroupLayoutDescriptor layoutDesc;
        layoutDesc.entryCount = entries.size();
        layoutDesc.entries = entries.data();
        blits.depthLayout = GpuDevice().CreateBindGroupLayout(&layoutDesc);
    }
    auto found = blits.pipelines.find(static_cast<int>(format));
    if (found == blits.pipelines.end() && depth) {
        wgpu::PipelineLayoutDescriptor layoutDesc;
        layoutDesc.bindGroupLayoutCount = 1u;
        layoutDesc.bindGroupLayouts = &blits.depthLayout;
        wgpu::RenderPipelineDescriptor desc;
        desc.layout = GpuDevice().CreatePipelineLayout(&layoutDesc);
        desc.vertex.module = blits.depthModule;
        desc.vertex.entryPoint = "vs";
        wgpu::FragmentState fragment;
        fragment.module = blits.depthModule;
        fragment.entryPoint = "fs";
        desc.fragment = &fragment;
        wgpu::DepthStencilState depthState;
        depthState.format = format;
        depthState.depthWriteEnabled = wgpu::OptionalBool::True;
        depthState.depthCompare = wgpu::CompareFunction::Always;
        desc.depthStencil = &depthState;
        found = blits.pipelines.emplace(static_cast<int>(format), GpuDevice().CreateRenderPipeline(&desc)).first;
    }
    if (found == blits.pipelines.end()) {
        wgpu::PipelineLayoutDescriptor layoutDesc;
        layoutDesc.bindGroupLayoutCount = 1u;
        layoutDesc.bindGroupLayouts = &blits.layout;
        wgpu::RenderPipelineDescriptor desc;
        desc.layout = GpuDevice().CreatePipelineLayout(&layoutDesc);
        desc.vertex.module = blits.module;
        desc.vertex.entryPoint = "vs";
        wgpu::ColorTargetState target;
        target.format = format;
        wgpu::FragmentState fragment;
        fragment.module = blits.module;
        fragment.entryPoint = "fs";
        fragment.targetCount = 1u;
        fragment.targets = &target;
        desc.fragment = &fragment;
        found = blits.pipelines.emplace(static_cast<int>(format), GpuDevice().CreateRenderPipeline(&desc)).first;
    }
    const float sw = static_cast<float>(source.Width(sourceLevel)), sh = static_cast<float>(source.Height(sourceLevel));
    struct {
        float rect[4];
        float level[4];
    } blit{};
    // A mirrored destination is drawn as a mirrored source over the plain rectangle.
    VkOffset3D sourceRect[2] = {from[0], from[1]};
    if (to[1].x < to[0].x) std::swap(sourceRect[0].x, sourceRect[1].x);
    if (to[1].y < to[0].y) std::swap(sourceRect[0].y, sourceRect[1].y);
    blit.rect[0] = static_cast<float>(sourceRect[0].x) / sw;
    blit.rect[1] = static_cast<float>(sourceRect[0].y) / sh;
    blit.rect[2] = static_cast<float>(sourceRect[1].x - sourceRect[0].x) / sw;
    blit.rect[3] = static_cast<float>(sourceRect[1].y - sourceRect[0].y) / sh;
    // The view holds one level: sample its level 0.
    const std::uint32_t offset = data(&blit, sizeof blit);
    wgpu::TextureViewDescriptor sourceView;
    sourceView.dimension = wgpu::TextureViewDimension::e2D;
    sourceView.baseMipLevel = sourceLevel;
    sourceView.mipLevelCount = 1u;
    sourceView.baseArrayLayer = sourceLayer;
    sourceView.arrayLayerCount = 1u;
    if (depth && source.format.stencil) {
        sourceView.aspect = wgpu::TextureAspect::DepthOnly;
        sourceView.format = source.format.format == wgpu::TextureFormat::Depth32FloatStencil8
                ? wgpu::TextureFormat::Depth32Float : wgpu::TextureFormat::Depth24Plus;
    }
    std::array<wgpu::BindGroupEntry, 3> entries{};
    entries[0].binding = 0u;
    entries[0].buffer = drawBuffer;
    entries[0].size = sizeof blit;
    entries[1].binding = 1u;
    entries[1].textureView = source.Gpu().CreateView(&sourceView);
    entries[2].binding = 2u;
    entries[2].sampler = linear ? blits.linear : blits.nearest;
    wgpu::BindGroupDescriptor groupDesc;
    groupDesc.layout = depth ? blits.depthLayout : blits.layout;
    groupDesc.entryCount = depth ? 2u : entries.size();
    groupDesc.entries = entries.data();
    wgpu::BindGroup group = GpuDevice().CreateBindGroup(&groupDesc);
    wgpu::TextureViewDescriptor targetView;
    targetView.dimension = wgpu::TextureViewDimension::e2D;
    targetView.baseMipLevel = destinationLevel;
    targetView.mipLevelCount = 1u;
    targetView.baseArrayLayer = destinationLayer;
    targetView.arrayLayerCount = 1u;
    wgpu::RenderPassColorAttachment color;
    wgpu::RenderPassDepthStencilAttachment depthTarget;
    wgpu::RenderPassDescriptor passDesc;
    if (depth) {
        depthTarget.view = destination.Gpu().CreateView(&targetView);
        depthTarget.depthClearValue = 0.0f;
        depthTarget.depthLoadOp = wgpu::LoadOp::Load;
        depthTarget.depthStoreOp = wgpu::StoreOp::Store;
        if (destination.format.stencil) {
            depthTarget.stencilLoadOp = wgpu::LoadOp::Load;
            depthTarget.stencilStoreOp = wgpu::StoreOp::Store;
        }
        passDesc.depthStencilAttachment = &depthTarget;
    } else {
        color.view = destination.Gpu().CreateView(&targetView);
        color.loadOp = wgpu::LoadOp::Load;
        color.storeOp = wgpu::StoreOp::Store;
        passDesc.colorAttachmentCount = 1u;
        passDesc.colorAttachments = &color;
    }
    wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&passDesc);
    pass.SetPipeline(found->second);
    pass.SetBindGroup(0u, group, 1u, &offset);
    const float x0 = static_cast<float>(std::min(to[0].x, to[1].x)), y0 = static_cast<float>(std::min(to[0].y, to[1].y));
    const float w = static_cast<float>(std::abs(to[1].x - to[0].x)), h = static_cast<float>(std::abs(to[1].y - to[0].y));
    pass.SetViewport(x0, y0, std::max(w, 1.0f), std::max(h, 1.0f), 0.0f, 1.0f);
    pass.Draw(3u);
    pass.End();
}

void Encoder::Blit(const Command &c, VkCommandBuffer_T &cb) {
    auto *source = static_cast<VkImage_T *>(c.p[0]);
    auto *destination = static_cast<VkImage_T *>(c.p[1]);
    const auto *regions = cb.Items<VkImageBlit>(c);
    EndPasses();
    if (destination->format.depth != source->format.depth || destination->format.blockSize != 1u) {
        std::fprintf(stderr, "vkweb: blits of depth or compressed images are not available (%d -> %d)\n",
                     static_cast<int>(source->info.format), static_cast<int>(destination->info.format));
        return;
    }
    const bool linear = c.u[0] == VK_FILTER_LINEAR;
    for (std::uint32_t r = 0; r < c.count; ++r) {
        const VkImageBlit &region = regions[r];
        // The draw data is written before this submission's commands run:
        // flush first so the blit reads what it was given.
        for (std::uint32_t layer = 0; layer < std::max(region.srcSubresource.layerCount, 1u); ++layer) {
            DrawRoom();
            BlitRect(encoder_, *source, region.srcSubresource.mipLevel, region.srcSubresource.baseArrayLayer + layer,
                     region.srcOffsets, *destination, region.dstSubresource.mipLevel,
                     region.dstSubresource.baseArrayLayer + layer, region.dstOffsets, linear,
                     [&](const void *bytes, std::size_t size) {
                         return DrawData(bytes, size);
                     },
                     drawBuffer_);
        }
    }
}

void Encoder::Resolve(const Command &c, VkCommandBuffer_T &cb) {
    auto *source = static_cast<VkImage_T *>(c.p[0]);
    auto *destination = static_cast<VkImage_T *>(c.p[1]);
    const auto *regions = cb.Items<VkImageResolve>(c);
    EndPasses();
    for (std::uint32_t r = 0; r < c.count; ++r) {
        const VkImageResolve &region = regions[r];
        wgpu::TextureViewDescriptor view;
        view.dimension = wgpu::TextureViewDimension::e2D;
        view.baseMipLevel = region.srcSubresource.mipLevel;
        view.mipLevelCount = 1u;
        view.baseArrayLayer = region.srcSubresource.baseArrayLayer;
        view.arrayLayerCount = 1u;
        wgpu::RenderPassColorAttachment color;
        color.view = source->Gpu().CreateView(&view);
        view.baseMipLevel = region.dstSubresource.mipLevel;
        view.baseArrayLayer = region.dstSubresource.baseArrayLayer;
        color.resolveTarget = destination->Gpu().CreateView(&view);
        color.loadOp = wgpu::LoadOp::Load;
        color.storeOp = wgpu::StoreOp::Store;
        wgpu::RenderPassDescriptor desc;
        desc.colorAttachmentCount = 1u;
        desc.colorAttachments = &color;
        encoder_.BeginRenderPass(&desc).End();
    }
}

// --- compute

void Encoder::Dispatch(State &state, const Command &c) {
    VkPipeline_T *pipeline = state.pipeline[1];
    if (pipeline == nullptr || pipeline->failed) return;
    if (pass_) {
        pass_.End();
        pass_ = nullptr;
    }
    wgpu::ComputePipeline made = ComputePipeline(*pipeline);
    // Storage bindings sharing a buffer: WebGPU refuses one bound writable
    // and any other way in a dispatch, so then all but one writable binding
    // read a copy. Read-only bindings alone share it.
    substitutes_.clear();
    std::map<VkBuffer_T *, std::vector<const WebBinding *>> byBuffer;
    for (const WebBinding &binding : pipeline->shaders.bindings) {
        if (binding.source.kind != BindingSource::Kind::Descriptor) continue;
        if (binding.type != WebBinding::Type::StorageBuffer && binding.type != WebBinding::Type::ReadOnlyStorageBuffer) {
            continue;
        }
        const Descriptor descriptor =
                DescriptorAt(state.sets[1], binding.source.set, binding.source.binding, binding.source.element);
        if (descriptor.buffer != nullptr) byBuffer[descriptor.buffer].push_back(&binding);
    }
    for (auto &[buffer, bindings] : byBuffer) {
        if (bindings.size() < 2u) continue;
        const auto writable = [](const WebBinding *binding) {
            return binding->type == WebBinding::Type::StorageBuffer;
        };
        if (std::none_of(bindings.begin(), bindings.end(), writable)) continue;
        const WebBinding *kept = nullptr;
        for (const WebBinding *binding : bindings) {
            if (!writable(binding)) continue;
            if (kept == nullptr || binding->source.binding == 1u) kept = binding;  // the kernels' destination
        }
        for (const WebBinding *binding : bindings) {
            if (binding == kept) continue;
            const Descriptor descriptor =
                    DescriptorAt(state.sets[1], binding->source.set, binding->source.binding, binding->source.element);
            const std::uint64_t size = (std::min<std::uint64_t>(descriptor.range, buffer->size - descriptor.offset) + 3u) & ~3ull;
            wgpu::BufferDescriptor desc;
            desc.size = std::max<std::uint64_t>(size, 4u);
            desc.usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst;
            wgpu::Buffer copy = GpuDevice().CreateBuffer(&desc);
            EndCompute();
            Upload(buffer, descriptor.offset, descriptor.offset + size);
            encoder_.CopyBufferToBuffer(buffer->Gpu(), descriptor.offset, copy, 0u,
                                        std::min<std::uint64_t>(size, buffer->Gpu().GetSize() - descriptor.offset) & ~3ull);
            substitutes_[binding->source.set << 16u | binding->source.binding] = {copy, desc.size};
        }
    }
    if (!compute_) compute_ = encoder_.BeginComputePass();
    compute_.SetPipeline(made);
    std::vector<std::vector<std::uint32_t>> offsets;
    std::vector<wgpu::BindGroup> groups;
    const bool bound = BindGroups(*pipeline, state, Layouts(*pipeline, 0u), 0u, 0, true, &offsets, &groups);
    substitutes_.clear();
    if (!bound) return;
    for (std::size_t group = 0; group < groups.size(); ++group) {
        compute_.SetBindGroup(static_cast<std::uint32_t>(group), groups[group], offsets[group].size(),
                              offsets[group].data());
    }
    if (c.kind == Cmd::Dispatch) {
        compute_.DispatchWorkgroups(c.u[0], c.u[1], c.u[2]);
    } else {
        auto *buffer = static_cast<VkBuffer_T *>(c.p[0]);
        Upload(buffer, c.d[0], c.d[0] + 12u);
        compute_.DispatchWorkgroupsIndirect(buffer->Gpu(), c.d[0]);
    }
}

// --- running a command buffer

void Encoder::Run(VkCommandBuffer_T &cb, State &state) {
    for (std::size_t at = 0; at < cb.commands.size(); ++at) {
        const Command &c = cb.commands[at];
        switch (c.kind) {
        case Cmd::BindPipeline:
            state.pipeline[PointIndex(static_cast<VkPipelineBindPoint>(c.u[0]))] = static_cast<VkPipeline_T *>(c.p[0]);
            break;
        case Cmd::BindSets: {
            BoundSets &bound = state.sets[PointIndex(static_cast<VkPipelineBindPoint>(c.u[0]))];
            bound.layout = static_cast<VkPipelineLayout_T *>(c.p[0]);
            const auto *words = cb.Items<std::uint64_t>(c);
            std::uint32_t dynamicAt = c.u[2];
            for (std::uint32_t k = 0; k < c.u[2]; ++k) {
                const std::uint32_t set = c.u[1] + k;
                if (set >= 4u) continue;
                auto *descriptorSet = reinterpret_cast<VkDescriptorSet_T *>(static_cast<std::uintptr_t>(words[k]));
                bound.sets[set] = descriptorSet;
                bound.dynamic[set].clear();
                std::uint32_t dynamicCount = 0u;
                if (descriptorSet != nullptr && descriptorSet->layout != nullptr) {
                    for (const auto &binding : descriptorSet->layout->bindings) {
                        if (binding.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC ||
                            binding.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC) {
                            dynamicCount += binding.descriptorCount;
                        }
                    }
                }
                for (std::uint32_t d = 0; d < dynamicCount && dynamicAt < c.u[2] + c.u[3]; ++d) {
                    bound.dynamic[set].push_back(static_cast<std::uint32_t>(words[dynamicAt++]));
                }
                // By binding, in binding order (Vulkan's order of dynamic offsets).
                bound.dynamicByBinding[set].clear();
                if (descriptorSet != nullptr && descriptorSet->layout != nullptr) {
                    std::vector<VkDescriptorSetLayoutBinding> sorted = descriptorSet->layout->bindings;
                    std::sort(sorted.begin(), sorted.end(),
                              [](const auto &a, const auto &b) { return a.binding < b.binding; });
                    std::uint32_t index = 0u;
                    for (const auto &entry : sorted) {
                        if (entry.descriptorType != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC &&
                            entry.descriptorType != VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC) {
                            continue;
                        }
                        bound.dynamicByBinding[set].push_back(
                                {entry.binding, index < bound.dynamic[set].size() ? bound.dynamic[set][index] : 0u});
                        index += entry.descriptorCount;
                    }
                }
            }
            break;
        }
        case Cmd::PushSet: {
            BoundSets &bound = state.sets[PointIndex(static_cast<VkPipelineBindPoint>(c.u[0]))];
            bound.layout = static_cast<VkPipelineLayout_T *>(c.p[0]);
            if (c.u[1] < 4u) {
                const auto *pushed = cb.Items<PushedDescriptor>(c);
                auto &list = bound.pushed[c.u[1]];
                for (std::uint32_t k = 0; k < c.count; ++k) {
                    const auto same = std::find_if(list.begin(), list.end(), [&](const PushedDescriptor &entry) {
                        return entry.binding == pushed[k].binding && entry.element == pushed[k].element;
                    });
                    if (same != list.end()) *same = pushed[k];
                    else list.push_back(pushed[k]);
                }
            }
            break;
        }
        case Cmd::PushConstants:
            std::memcpy(state.push.data() + c.u[0], cb.payload.data() + c.data,
                        std::min<std::size_t>(c.count, state.push.size() - c.u[0]));
            break;
        case Cmd::VertexBuffers: {
            const auto *words = cb.Items<std::uint64_t>(c);
            for (std::uint32_t k = 0; k < c.count / 2u; ++k) {
                if (c.u[0] + k >= state.vertex.size()) break;
                state.vertex[c.u[0] + k] = {reinterpret_cast<VkBuffer_T *>(static_cast<std::uintptr_t>(words[2u * k])),
                                            words[2u * k + 1u]};
            }
            break;
        }
        case Cmd::IndexBuffer:
            state.indexBuffer = static_cast<VkBuffer_T *>(c.p[0]);
            state.indexOffset = c.d[0];
            state.indexType = static_cast<VkIndexType>(c.u[0]);
            break;
        case Cmd::Viewport:
            std::copy(c.f, c.f + 4, state.viewport);
            state.viewport[4] = static_cast<float>(c.d[0]) / 1e6f;
            state.viewport[5] = static_cast<float>(c.d[1]) / 1e6f;
            break;
        case Cmd::Scissor:
            state.scissor[0] = c.i;
            state.scissor[1] = static_cast<std::int32_t>(c.u[0]);
            state.scissor[2] = static_cast<std::int32_t>(std::min<std::uint32_t>(c.u[1], 1u << 15u));
            state.scissor[3] = static_cast<std::int32_t>(std::min<std::uint32_t>(c.u[2], 1u << 15u));
            break;
        case Cmd::DepthBias: std::copy(c.f, c.f + 3, state.depthBias); break;
        case Cmd::StencilReference: state.stencilReference = c.u[0]; break;
        case Cmd::StencilCompareMask: state.compareMask = c.u[0]; break;
        case Cmd::StencilWriteMask: state.writeMask = c.u[0]; break;
        case Cmd::BlendConstants: std::copy(c.f, c.f + 4, state.blend); break;
        case Cmd::Draw: case Cmd::DrawIndexed: case Cmd::DrawIndirect: case Cmd::DrawIndexedIndirect:
            Draw(state, c, cb);
            break;
        case Cmd::BeginRendering: {
            EndPasses();
            const Rendering &rendering = *cb.Items<Rendering>(c);
            BeginRendering(rendering, cb, at);
            state.viewport[0] = state.viewport[1] = 0.0f;
            state.viewport[2] = static_cast<float>(passWidth_);
            state.viewport[3] = static_cast<float>(passHeight_);
            state.scissor[0] = rendering.area.offset.x;
            state.scissor[1] = rendering.area.offset.y;
            state.scissor[2] = static_cast<std::int32_t>(rendering.area.extent.width);
            state.scissor[3] = static_cast<std::int32_t>(rendering.area.extent.height);
            break;
        }
        case Cmd::EndRendering:
            if (pass_) {
                pass_.End();
                pass_ = nullptr;
                AfterPass();
            }
            break;
        case Cmd::Execute: {
            const auto *words = cb.Items<std::uint64_t>(c);
            for (std::uint32_t k = 0; k < c.count; ++k) {
                auto *secondary = reinterpret_cast<VkCommandBuffer_T *>(static_cast<std::uintptr_t>(words[k]));
                State fresh;
                fresh.viewport[2] = static_cast<float>(passWidth_);
                fresh.viewport[3] = static_cast<float>(passHeight_);
                fresh.scissor[2] = static_cast<std::int32_t>(passWidth_);
                fresh.scissor[3] = static_cast<std::int32_t>(passHeight_);
                Run(*secondary, fresh);
            }
            break;
        }
        case Cmd::ClearAttachments:
            if (pass_) ClearInPass(c, *cb.Items<VkClearValue>(c), state);
            break;
        case Cmd::BeginQuery: {
            auto *pool = static_cast<VkQueryPool_T *>(c.p[0]);
            if (pass_ && pool == passQueries_) pass_.BeginOcclusionQuery(c.u[0]);
            break;
        }
        case Cmd::EndQuery: {
            auto *pool = static_cast<VkQueryPool_T *>(c.p[0]);
            if (pass_ && pool == passQueries_) {
                pass_.EndOcclusionQuery();
                queries_[pool].insert(c.u[0]);
            }
            break;
        }
        case Cmd::ResetQueries: {
            auto *pool = static_cast<VkQueryPool_T *>(c.p[0]);
            std::lock_guard<std::mutex> lock(pool->mutex);
            for (std::uint32_t q = c.u[0]; q < c.u[0] + c.u[1] && q < pool->count; ++q) {
                pool->available[q] = 0u;
                pool->results[q] = 0u;
            }
            break;
        }
        case Cmd::Timestamp:
            break;
        case Cmd::CopyBuffer: {
            auto *source = static_cast<VkBuffer_T *>(c.p[0]);
            auto *destination = static_cast<VkBuffer_T *>(c.p[1]);
            EndPasses();
            const auto *regions = cb.Items<VkBufferCopy>(c);
            for (std::uint32_t r = 0; r < c.count; ++r) {
                const VkBufferCopy &region = regions[r];
                if ((region.srcOffset | region.dstOffset | region.size) % 4u != 0u) {
                    std::fprintf(stderr, "vkweb: buffer copy not in 4-byte units\n");
                    continue;
                }
                Upload(source, region.srcOffset, region.srcOffset + region.size);
                encoder_.CopyBufferToBuffer(source->Gpu(), region.srcOffset, destination->Gpu(), region.dstOffset,
                                            region.size);
            }
            Readback(destination);
            break;
        }
        case Cmd::CopyBufferToImage: CopyBufferToImage(c, cb); break;
        case Cmd::CopyImageToBuffer: CopyImageToBuffer(c, cb); break;
        case Cmd::CopyImage: {
            auto *source = static_cast<VkImage_T *>(c.p[0]);
            auto *destination = static_cast<VkImage_T *>(c.p[1]);
            EndPasses();
            const auto *regions = cb.Items<VkImageCopy>(c);
            for (std::uint32_t r = 0; r < c.count; ++r) {
                const VkImageCopy &region = regions[r];
                wgpu::TexelCopyTextureInfo from, to;
                from.texture = source->Gpu();
                from.mipLevel = region.srcSubresource.mipLevel;
                from.origin = {static_cast<std::uint32_t>(region.srcOffset.x), static_cast<std::uint32_t>(region.srcOffset.y),
                               region.srcSubresource.baseArrayLayer + static_cast<std::uint32_t>(region.srcOffset.z)};
                to.texture = destination->Gpu();
                to.mipLevel = region.dstSubresource.mipLevel;
                to.origin = {static_cast<std::uint32_t>(region.dstOffset.x), static_cast<std::uint32_t>(region.dstOffset.y),
                             region.dstSubresource.baseArrayLayer + static_cast<std::uint32_t>(region.dstOffset.z)};
                const std::uint32_t block = source->format.blockSize;
                const wgpu::Extent3D extent{(region.extent.width + block - 1u) / block * block,
                                            (region.extent.height + block - 1u) / block * block,
                                            std::max(region.extent.depth, std::max(region.srcSubresource.layerCount, 1u))};
                encoder_.CopyTextureToTexture(&from, &to, &extent);
            }
            break;
        }
        case Cmd::Blit: Blit(c, cb); break;
        case Cmd::Resolve: Resolve(c, cb); break;
        case Cmd::FillBuffer: {
            auto *buffer = static_cast<VkBuffer_T *>(c.p[0]);
            EndPasses();
            if (c.u[0] == 0u) {
                encoder_.ClearBuffer(buffer->Gpu(), c.d[0], c.d[1] & ~std::uint64_t(3u));
            } else {
                Flush();
                std::vector<std::uint32_t> words(static_cast<std::size_t>(c.d[1] / 4u), c.u[0]);
                GpuDevice().GetQueue().WriteBuffer(buffer->Gpu(), c.d[0], words.data(), words.size() * 4u);
            }
            if (buffer->Host() != nullptr) {
                for (VkDeviceSize k = 0; k + 4u <= c.d[1]; k += 4u) std::memcpy(buffer->Host() + c.d[0] + k, &c.u[0], 4u);
            }
            std::fill(buffer->pageHashes.begin(), buffer->pageHashes.end(), 0u);
            break;
        }
        case Cmd::UpdateBuffer: {
            auto *buffer = static_cast<VkBuffer_T *>(c.p[0]);
            EndPasses();
            Flush();
            GpuDevice().GetQueue().WriteBuffer(buffer->Gpu(), c.d[0], cb.payload.data() + c.data, c.count & ~3u);
            if (buffer->Host() != nullptr) std::memcpy(buffer->Host() + c.d[0], cb.payload.data() + c.data, c.count);
            std::fill(buffer->pageHashes.begin(), buffer->pageHashes.end(), 0u);
            break;
        }
        case Cmd::Dispatch: case Cmd::DispatchIndirect: Dispatch(state, c); break;
        }
    }
}

void Encoder::Finish(Completion *completion) {
    EndPasses();
    // Occlusion query results: resolved into a buffer and read back.
    struct QueryRead {
        VkQueryPool_T *pool;
        std::uint32_t first, count;
        std::set<std::uint32_t> queries;
        wgpu::Buffer resolve, read;
    };
    std::vector<std::shared_ptr<QueryRead>> queryReads;
    for (auto &[pool, queries] : queries_) {
        auto read = std::make_shared<QueryRead>();
        read->pool = pool;
        read->first = *queries.begin();
        read->count = *queries.rbegin() - read->first + 1u;
        read->queries = queries;
        wgpu::BufferDescriptor desc;
        desc.size = ((read->count * 8u) + 255u) & ~255u;
        desc.usage = wgpu::BufferUsage::QueryResolve | wgpu::BufferUsage::CopySrc;
        read->resolve = GpuDevice().CreateBuffer(&desc);
        desc.usage = wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst;
        read->read = GpuDevice().CreateBuffer(&desc);
        encoder_.ResolveQuerySet(pool->gpu, read->first, read->count, read->resolve, 0u);
        encoder_.CopyBufferToBuffer(read->resolve, 0u, read->read, 0u, desc.size);
        queryReads.push_back(read);
    }
    // Host-read memory the submission wrote: copied out and read back.
    struct BufferRead {
        VkBuffer_T *buffer;
        wgpu::Buffer read;
        std::uint64_t offset;
        std::uint64_t size;
    };
    std::vector<std::shared_ptr<BufferRead>> bufferReads;
    Stats().readbacks += readbacks_.size();
    // In pieces of at most 32 MB: a mapping as large as the biggest buffers
    // can fail to be allocated.
    constexpr std::uint64_t ReadPiece = 32ull << 20u;
    for (VkBuffer_T *buffer : readbacks_) {
        const std::uint64_t total = buffer->Gpu().GetSize();
        Stats().readbackBytes += total;
        for (std::uint64_t offset = 0u; offset < total; offset += ReadPiece) {
            auto read = std::make_shared<BufferRead>();
            read->buffer = buffer;
            read->offset = offset;
            read->size = std::min(ReadPiece, total - offset);
            wgpu::BufferDescriptor desc;
            desc.size = read->size;
            desc.usage = wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst;
            read->read = GpuDevice().CreateBuffer(&desc);
            encoder_.CopyBufferToBuffer(buffer->Gpu(), offset, read->read, 0u, read->size);
            bufferReads.push_back(read);
        }
    }
    Flush();
    for (auto &read : queryReads) {
        completion->pending.fetch_add(1);
        read->read.MapAsync(wgpu::MapMode::Read, 0u, read->read.GetSize(), wgpu::CallbackMode::AllowSpontaneous,
                            [read, completion](wgpu::MapAsyncStatus status, wgpu::StringView) {
            if (status == wgpu::MapAsyncStatus::Success) {
                const auto *values = static_cast<const std::uint64_t *>(read->read.GetConstMappedRange());
                std::lock_guard<std::mutex> lock(read->pool->mutex);
                for (std::uint32_t query : read->queries) {
                    read->pool->results[query] = values[query - read->first];
                    read->pool->available[query] = 1u;
                }
                read->read.Unmap();
            }
            completion->Release();
        });
    }
    for (auto &read : bufferReads) {
        completion->pending.fetch_add(1);
        read->read.MapAsync(wgpu::MapMode::Read, 0u, read->size, wgpu::CallbackMode::AllowSpontaneous,
                            [read, completion](wgpu::MapAsyncStatus status, wgpu::StringView) {
            if (status == wgpu::MapAsyncStatus::Success && read->buffer->Host() != nullptr && read->offset < read->buffer->size) {
                std::memcpy(read->buffer->Host() + read->offset, read->read.GetConstMappedRange(),
                            static_cast<std::size_t>(std::min<std::uint64_t>(read->size, read->buffer->size - read->offset)));
                read->read.Unmap();
            }
            completion->Release();
        });
    }
    completion->pending.fetch_add(1);
    const auto sent = std::chrono::steady_clock::now();
    GpuDevice().GetQueue().OnSubmittedWorkDone(wgpu::CallbackMode::AllowSpontaneous,
                                               [completion, sent](wgpu::QueueWorkDoneStatus, wgpu::StringView) {
        Stats().gpuMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - sent).count();
        completion->Release();
    });
    completion->Release();  // the submission's own count
}

void PurgeDead() {
    std::set<std::uint64_t> dead;
    {
        std::lock_guard<std::mutex> lock(Groups().deadMutex);
        dead.swap(Groups().dead);
    }
    if (dead.empty()) return;
    auto &mirrors = Mirrors();
    for (auto it = mirrors.begin(); it != mirrors.end();) {
        bool stale = false;
        for (std::uint64_t serial : it->first) stale = stale || dead.count(serial) != 0u;
        it = stale ? mirrors.erase(it) : std::next(it);
    }
    auto &cached = GroupCache();
    for (auto it = cached.begin(); it != cached.end();) {
        bool stale = false;
        for (std::uint64_t serial : it->second.serials) stale = stale || dead.count(serial) != 0u;
        it = stale ? cached.erase(it) : std::next(it);
    }
    auto &groups = Groups().groups;
    for (auto it = groups.begin(); it != groups.end();) {
        bool stale = false;
        // Keys name objects by serial after a letter (t, s, b).
        const std::string &key = it->first;
        for (std::size_t at = key.find('|'); at != std::string::npos && !stale && at < key.size();) {
            const std::size_t next = key.find(',', at + 1u);
            if (next == std::string::npos) break;
            const char kind = key[at + 1u];
            if (kind == 't' || kind == 's' || kind == 'b') {
                const std::uint64_t serial = std::strtoull(key.c_str() + at + 2u, nullptr, 10);
                stale = dead.count(serial) != 0u;
            }
            at = next;
        }
        it = stale ? groups.erase(it) : std::next(it);
    }
}

}  // namespace

ExecuteStats &Stats() {
    static ExecuteStats stats;
    return stats;
}

void ForgetObject(std::uint64_t serial) {
    std::lock_guard<std::mutex> lock(Groups().deadMutex);
    Groups().dead.insert(serial);
}

bool WaitFence(VkFence_T *fence, std::uint64_t timeout) {
    std::unique_lock<std::mutex> lock(fence->mutex);
    if (timeout == 0u) return fence->signaled;
    if (IsGpuThread()) {
        if (!fence->signaled) std::fprintf(stderr, "vkweb: a fence waited for on the GPU thread\n");
        return fence->signaled;
    }
    const auto waited = std::chrono::steady_clock::now();
    static const bool trace = std::getenv("FVW_FENCE_TRACE") != nullptr;
    if (trace) {
        // Who waits (FVW_FENCE_TRACE): the C++ frames of the stack.
        char stack[4096];
        emscripten_get_callstack(EM_LOG_C_STACK | EM_LOG_NO_PATHS, stack, sizeof stack);
        std::string frames;
        int kept = 0;
        for (const char *line = stack; *line != '\0' && kept < 9;) {
            const char *end = std::strchr(line, '\n');
            const std::string text(line, end != nullptr ? end - line : std::strlen(line));
            if (text.find("WaitFence") == std::string::npos && text.find("vkWaitForFences") == std::string::npos &&
                text.find("emscripten_get_callstack") == std::string::npos && text.find("at ") != std::string::npos) {
                const std::size_t at = text.find("at ") + 3u;
                const std::size_t paren = text.rfind(" (");
                std::string name = text.substr(at, paren != std::string::npos && paren > at ? paren - at : std::string::npos);
                const std::size_t args = name.find('(');
                if (args != std::string::npos) name.resize(args);
                const std::size_t dot = name.find("wasm.");
                frames += " < " + (dot != std::string::npos ? name.substr(dot + 5u) : name);
                ++kept;
            }
            if (end == nullptr) break;
            line = end + 1;
        }
        std::fprintf(stderr, "FENCE%s\n", frames.c_str());
    }
    fence->done.wait(lock, [&] { return fence->signaled; });
    Stats().fenceWaitMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - waited).count();
    ++Stats().fenceWaits;
    return true;
}

void WaitQueueIdle() {
    if (IsGpuThread()) return;
    std::unique_lock<std::mutex> lock(idleMutex);
    idleDone.wait(lock, [] { return inFlight == 0; });
}

}  // namespace vkweb

// --- objects made on first use (GPU thread)

static wgpu::CompareFunction SamplerCompare(VkCompareOp op) {
    switch (op) {
    case VK_COMPARE_OP_NEVER: return wgpu::CompareFunction::Never;
    case VK_COMPARE_OP_LESS: return wgpu::CompareFunction::Less;
    case VK_COMPARE_OP_EQUAL: return wgpu::CompareFunction::Equal;
    case VK_COMPARE_OP_LESS_OR_EQUAL: return wgpu::CompareFunction::LessEqual;
    case VK_COMPARE_OP_GREATER: return wgpu::CompareFunction::Greater;
    case VK_COMPARE_OP_NOT_EQUAL: return wgpu::CompareFunction::NotEqual;
    case VK_COMPARE_OP_GREATER_OR_EQUAL: return wgpu::CompareFunction::GreaterEqual;
    default: return wgpu::CompareFunction::Always;
    }
}

wgpu::Buffer &VkBuffer_T::Gpu() {
    if (!gpu) {
        wgpu::BufferDescriptor desc;
        desc.size = std::max<VkDeviceSize>((size + 3u) & ~VkDeviceSize(3u), 4u);
        wgpu::BufferUsage use = wgpu::BufferUsage::CopySrc | wgpu::BufferUsage::CopyDst;
        if (usage & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) use = use | wgpu::BufferUsage::Vertex;
        if (usage & VK_BUFFER_USAGE_INDEX_BUFFER_BIT) use = use | wgpu::BufferUsage::Index;
        if (usage & (VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT)) {
            use = use | wgpu::BufferUsage::Uniform;
        }
        if (usage & (VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT)) {
            use = use | wgpu::BufferUsage::Storage;
        }
        if (usage & VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT) use = use | wgpu::BufferUsage::Indirect;
        desc.usage = use;
        gpu = GpuDevice().CreateBuffer(&desc);
        // Host-written memory starts as the host has it.
        if (Upload() && Host() != nullptr) {
            GpuDevice().GetQueue().WriteBuffer(gpu, 0u, Host(), static_cast<std::size_t>(desc.size));
        }
    }
    return gpu;
}

wgpu::Texture &VkImage_T::Gpu() {
    if (!gpu) {
        wgpu::TextureDescriptor desc;
        desc.dimension = info.imageType == VK_IMAGE_TYPE_3D ? wgpu::TextureDimension::e3D
                : info.imageType == VK_IMAGE_TYPE_1D        ? wgpu::TextureDimension::e1D
                                                            : wgpu::TextureDimension::e2D;
        desc.size = {info.extent.width, info.extent.height,
                     info.imageType == VK_IMAGE_TYPE_3D ? info.extent.depth : info.arrayLayers};
        desc.mipLevelCount = info.mipLevels;
        desc.sampleCount = info.samples;
        desc.format = format.format;
        wgpu::TextureUsage use = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst |
                wgpu::TextureUsage::CopySrc;
        const bool renderable = format.blockSize == 1u && format.convert == FormatInfo::Convert::None &&
                format.format != wgpu::TextureFormat::R8Snorm && format.format != wgpu::TextureFormat::RG8Snorm &&
                format.format != wgpu::TextureFormat::RGBA8Snorm && format.format != wgpu::TextureFormat::RGB9E5Ufloat &&
                (format.format != wgpu::TextureFormat::RG11B10Ufloat ||
                 vkweb::GpuHasFeature(wgpu::FeatureName::RG11B10UfloatRenderable));
        if (renderable && desc.dimension == wgpu::TextureDimension::e2D) use = use | wgpu::TextureUsage::RenderAttachment;
        if (info.usage & VK_IMAGE_USAGE_STORAGE_BIT) use = use | wgpu::TextureUsage::StorageBinding;
        if (info.samples > 1u) use = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding;
        desc.usage = use;
        std::vector<wgpu::TextureFormat> views = viewFormats;
        if (info.flags & VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT) {
            switch (format.format) {
            case wgpu::TextureFormat::RGBA8Unorm: views.push_back(wgpu::TextureFormat::RGBA8UnormSrgb); break;
            case wgpu::TextureFormat::BGRA8Unorm: views.push_back(wgpu::TextureFormat::BGRA8UnormSrgb); break;
            case wgpu::TextureFormat::BC1RGBAUnorm: views.push_back(wgpu::TextureFormat::BC1RGBAUnormSrgb); break;
            case wgpu::TextureFormat::BC2RGBAUnorm: views.push_back(wgpu::TextureFormat::BC2RGBAUnormSrgb); break;
            case wgpu::TextureFormat::BC3RGBAUnorm: views.push_back(wgpu::TextureFormat::BC3RGBAUnormSrgb); break;
            default: break;
            }
        }
        desc.viewFormatCount = views.size();
        desc.viewFormats = views.data();
        gpu = vkweb::GpuDevice().CreateTexture(&desc);
    }
    return gpu;
}

static wgpu::TextureViewDescriptor ViewDesc(const VkImageView_T &view) {
    wgpu::TextureViewDescriptor desc;
    switch (view.type) {
    case VK_IMAGE_VIEW_TYPE_1D: desc.dimension = wgpu::TextureViewDimension::e1D; break;
    case VK_IMAGE_VIEW_TYPE_2D_ARRAY: desc.dimension = wgpu::TextureViewDimension::e2DArray; break;
    case VK_IMAGE_VIEW_TYPE_CUBE: desc.dimension = wgpu::TextureViewDimension::Cube; break;
    case VK_IMAGE_VIEW_TYPE_CUBE_ARRAY: desc.dimension = wgpu::TextureViewDimension::CubeArray; break;
    case VK_IMAGE_VIEW_TYPE_3D: desc.dimension = wgpu::TextureViewDimension::e3D; break;
    default: desc.dimension = wgpu::TextureViewDimension::e2D; break;
    }
    const vkweb::FormatInfo format = vkweb::Format(view.format);
    desc.format = format.format != wgpu::TextureFormat::Undefined ? format.format : view.image->format.format;
    desc.baseMipLevel = view.range.baseMipLevel;
    desc.mipLevelCount = view.range.levelCount;
    desc.baseArrayLayer = view.range.baseArrayLayer;
    desc.arrayLayerCount = view.range.layerCount;
    const VkImageAspectFlags aspect = view.range.aspectMask;
    if (view.image->format.depth && view.image->format.stencil) {
        if (aspect == VK_IMAGE_ASPECT_DEPTH_BIT) desc.aspect = wgpu::TextureAspect::DepthOnly;
        else if (aspect == VK_IMAGE_ASPECT_STENCIL_BIT) desc.aspect = wgpu::TextureAspect::StencilOnly;
    }
    return desc;
}

// A view of one aspect of a depth-stencil texture has that aspect's format.
static void AspectFormat(wgpu::TextureViewDescriptor &desc) {
    if (desc.aspect == wgpu::TextureAspect::DepthOnly) {
        if (desc.format == wgpu::TextureFormat::Depth24PlusStencil8) desc.format = wgpu::TextureFormat::Depth24Plus;
        if (desc.format == wgpu::TextureFormat::Depth32FloatStencil8) desc.format = wgpu::TextureFormat::Depth32Float;
    } else if (desc.aspect == wgpu::TextureAspect::StencilOnly) {
        desc.format = wgpu::TextureFormat::Stencil8;
    }
}

wgpu::TextureView &VkImageView_T::Gpu() {
    if (!gpu) {
        wgpu::TextureViewDescriptor desc = ViewDesc(*this);
        // Attachments see both aspects of a depth-stencil image.
        desc.aspect = wgpu::TextureAspect::All;
        desc.format = image->format.format;
        gpu = image->Gpu().CreateView(&desc);
    }
    return gpu;
}

wgpu::TextureView VkImageView_T::Sampled(vkweb::WebBinding::Dim dimension, bool depthAspect) {
    const int key = static_cast<int>(dimension) * 2 + (depthAspect ? 1 : 0);
    const auto found = sampledViews.find(key);
    if (found != sampledViews.end()) return found->second;
    wgpu::TextureViewDescriptor desc = ViewDesc(*this);
    using D = vkweb::WebBinding::Dim;
    switch (dimension) {
    case D::D1: desc.dimension = wgpu::TextureViewDimension::e1D; break;
    case D::D2: desc.dimension = wgpu::TextureViewDimension::e2D; desc.arrayLayerCount = 1u; break;
    case D::D2Array: desc.dimension = wgpu::TextureViewDimension::e2DArray; break;
    case D::Cube: desc.dimension = wgpu::TextureViewDimension::Cube; break;
    case D::CubeArray: desc.dimension = wgpu::TextureViewDimension::CubeArray; break;
    case D::D3: desc.dimension = wgpu::TextureViewDimension::e3D; break;
    }
    if (depthAspect && image->format.stencil) desc.aspect = wgpu::TextureAspect::DepthOnly;
    AspectFormat(desc);
    wgpu::TextureView made = image->Gpu().CreateView(&desc);
    sampledViews[key] = made;
    return made;
}

wgpu::Sampler &VkSampler_T::Gpu(bool filtering, bool comparison) {
    wgpu::Sampler &slot = comparison ? compare : filtering ? gpu : nearest;
    if (!slot) {
        auto address = [](VkSamplerAddressMode mode) {
            switch (mode) {
            case VK_SAMPLER_ADDRESS_MODE_REPEAT: return wgpu::AddressMode::Repeat;
            case VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT: return wgpu::AddressMode::MirrorRepeat;
            default: return wgpu::AddressMode::ClampToEdge;  // border colours: the edge
            }
        };
        wgpu::SamplerDescriptor desc;
        desc.addressModeU = address(info.addressModeU);
        desc.addressModeV = address(info.addressModeV);
        desc.addressModeW = address(info.addressModeW);
        const bool linear = filtering || comparison;
        desc.magFilter = linear && info.magFilter == VK_FILTER_LINEAR ? wgpu::FilterMode::Linear : wgpu::FilterMode::Nearest;
        desc.minFilter = linear && info.minFilter == VK_FILTER_LINEAR ? wgpu::FilterMode::Linear : wgpu::FilterMode::Nearest;
        desc.mipmapFilter = linear && info.mipmapMode == VK_SAMPLER_MIPMAP_MODE_LINEAR ? wgpu::MipmapFilterMode::Linear
                                                                                     : wgpu::MipmapFilterMode::Nearest;
        desc.lodMinClamp = std::max(0.0f, info.minLod);
        desc.lodMaxClamp = std::max(desc.lodMinClamp, std::min(info.maxLod, 32.0f));
        if (comparison) {
            desc.compare = info.compareEnable ? SamplerCompare(info.compareOp) : wgpu::CompareFunction::LessEqual;
        }
        const bool allLinear = desc.magFilter == wgpu::FilterMode::Linear && desc.minFilter == wgpu::FilterMode::Linear &&
                desc.mipmapFilter == wgpu::MipmapFilterMode::Linear;
        desc.maxAnisotropy = info.anisotropyEnable && allLinear
                ? static_cast<std::uint16_t>(std::clamp(info.maxAnisotropy, 1.0f, 16.0f)) : 1u;
        slot = vkweb::GpuDevice().CreateSampler(&desc);
    }
    return slot;
}

// --- vkQueueSubmit

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit(VkQueue, std::uint32_t count, const VkSubmitInfo *submits,
                                                        VkFence fence) {
    auto *completion = new vkweb::Completion;
    completion->fence = fence;
    if (fence != nullptr) {
        std::lock_guard<std::mutex> lock(fence->mutex);
        fence->signaled = false;
        ++fence->pending;
    }
    std::vector<VkCommandBuffer_T *> buffers;
    for (std::uint32_t s = 0; s < count; ++s) {
        for (std::uint32_t k = 0; k < submits[s].commandBufferCount; ++k) buffers.push_back(submits[s].pCommandBuffers[k]);
        const auto *timeline = static_cast<const VkTimelineSemaphoreSubmitInfo *>(nullptr);
        for (auto *at = static_cast<const VkBaseInStructure *>(submits[s].pNext); at != nullptr; at = at->pNext) {
            if (at->sType == VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO) {
                timeline = reinterpret_cast<const VkTimelineSemaphoreSubmitInfo *>(at);
            }
        }
        for (std::uint32_t k = 0; k < submits[s].signalSemaphoreCount; ++k) {
            const std::uint64_t value = timeline != nullptr && k < timeline->signalSemaphoreValueCount
                    ? timeline->pSignalSemaphoreValues[k] : 0u;
            if (value != 0u) completion->signals.push_back({submits[s].pSignalSemaphores[k], value});
        }
    }
    {
        std::lock_guard<std::mutex> lock(vkweb::idleMutex);
        ++vkweb::inFlight;
    }
    completion->onDone.push_back([] {
        std::lock_guard<std::mutex> lock(vkweb::idleMutex);
        --vkweb::inFlight;
        vkweb::idleDone.notify_all();
    });
    const auto submitted = std::chrono::steady_clock::now();
    // Encoded later on the GPU thread: Vulkan lets the caller go on (it
    // reuses the command buffers and memory only after the fence).
    vkweb::OnGpuThreadLater([buffers, completion, submitted] {
        const auto started = std::chrono::steady_clock::now();
        vkweb::Stats().waitMs += std::chrono::duration<double, std::milli>(started - submitted).count();
        vkweb::RunPendingReleases();
        vkweb::PurgeDead();
        vkweb::Encoder encoder;
        encoder.RefreshMirrors();
        for (VkCommandBuffer_T *buffer : buffers) {
            vkweb::State state;
            encoder.Run(*buffer, state);
        }
        encoder.Finish(completion);
        vkweb::Stats().executeMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        ++vkweb::Stats().submits;
    });
    return VK_SUCCESS;
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(VkQueue, std::uint32_t, const VkSubmitInfo2 *, VkFence) {
    return VK_ERROR_FEATURE_NOT_PRESENT;
}
