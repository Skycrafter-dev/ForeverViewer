#pragma once

// GPU memory objects: buffers, images and samplers, and the bindless table
// through which every shader samples textures.

#include "app/vk/device.h"

#include <vk_mem_alloc.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace foreverviewer::vk {

class Allocator {
public:
    explicit Allocator(Device &device);
    ~Allocator();
    Allocator(const Allocator &) = delete;
    Allocator &operator=(const Allocator &) = delete;
    VmaAllocator Handle() const { return allocator_; }
    Device &Owner() const { return device_; }
    // One line per memory heap in use: VkDeviceMemory blocks, allocations
    // and bytes (VMA's statistics), and the heap's budget and usage.
    std::string Report() const;

private:
    Device &device_;
    VmaAllocator allocator_ = VK_NULL_HANDLE;
};

enum class MemoryUse {
    Device,       // GPU only; filled by transfers
    Upload,       // CPU writes, GPU reads (persistently mapped)
    Readback,     // GPU writes, CPU reads (persistently mapped, cached)
    Staging,      // CPU writes once, GPU copies it (host memory, persistently mapped)
};

class Buffer {
public:
    Buffer() = default;
    // `sharedQueues`: usable on every queue of the device (graphics, and
    // the dedicated compute and transfer queues) without ownership
    // transfers (CONCURRENT sharing); order work across queues with a
    // semaphore (Device::Submit with a timeline, Context::WaitOnNextSubmit).
    Buffer(Allocator &allocator, VkDeviceSize size, VkBufferUsageFlags usage, MemoryUse use,
           bool sharedQueues = false);
    ~Buffer();
    Buffer(Buffer &&other) noexcept { *this = std::move(other); }
    Buffer &operator=(Buffer &&other) noexcept;
    Buffer(const Buffer &) = delete;
    Buffer &operator=(const Buffer &) = delete;

    explicit operator bool() const { return buffer_ != VK_NULL_HANDLE; }
    VkBuffer Handle() const { return buffer_; }
    VkDeviceSize Size() const { return size_; }
    // Mapped bytes of Upload and Readback buffers; null for Device buffers.
    std::byte *Mapped() const { return mapped_; }
    // After CPU writes / before CPU reads on memory that is not coherent.
    void Flush(VkDeviceSize offset = 0u, VkDeviceSize size = VK_WHOLE_SIZE) const;
    void Invalidate(VkDeviceSize offset = 0u, VkDeviceSize size = VK_WHOLE_SIZE) const;

private:
    void Release();
    VmaAllocator allocator_ = VK_NULL_HANDLE;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VmaAllocation allocation_ = VK_NULL_HANDLE;
    VkDeviceSize size_ = 0u;
    std::byte *mapped_ = nullptr;
};

enum class ImageKind { Tex2D, Tex2DArray, Cube, Tex3D };

struct ImageDesc {
    ImageKind kind = ImageKind::Tex2D;
    VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    std::uint32_t width = 1u, height = 1u, depth = 1u;
    std::uint32_t mipLevels = 1u;
    std::uint32_t layers = 1u;  // array layers (6 for cubes)
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    // How shaders see the channels (L8 as rrr1, LA8 as rrrg, A8 as 000r...).
    VkComponentMapping swizzle{VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                               VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
    // Also make a view whose channels are stored as sRGB (GL's sRGB decode).
    VkFormat srgbViewFormat = VK_FORMAT_UNDEFINED;
};

// An image with one view of all its levels and layers, plus per-level and
// per-layer views made on demand for render targets. It tracks the layout
// the whole image is in; renderer code transitions it between passes.
class Image {
public:
    Image() = default;
    Image(Allocator &allocator, const ImageDesc &desc, const char *name = nullptr);
    // An image someone else made (a host's, or one on imported memory): the
    // views are made here, the image and its memory stay the owner's.
    // `desc.usage` must be what it was created with; `layout` is its layout now.
    Image(Device &device, VkImage image, const ImageDesc &desc, VkImageLayout layout, const char *name = nullptr);
    ~Image();
    Image(const Image &) = delete;
    Image &operator=(const Image &) = delete;

    VkImage Handle() const { return image_; }
    VkImageView View() const { return view_; }
    VkImageView SrgbView() const { return srgbView_; }
    // A 2D view of one level of one layer (cube face, array layer), for
    // attachments and copies.
    VkImageView SubView(std::uint32_t level, std::uint32_t layer);
    // A view of every layer from mip `base` on (GL's TEXTURE_BASE_LEVEL).
    VkImageView LevelsView(std::uint32_t base);
    const ImageDesc &Desc() const { return desc_; }
    const std::string &Name() const { return name_; }
    // Bytes of device memory the image holds (0 for images it does not own).
    VkDeviceSize MemoryBytes() const;
    VkImageAspectFlags Aspect() const { return aspect_; }
    bool IsDepth() const { return (aspect_ & VK_IMAGE_ASPECT_DEPTH_BIT) != 0u; }
    std::uint32_t Width(std::uint32_t level = 0u) const;
    std::uint32_t Height(std::uint32_t level = 0u) const;

    VkImageLayout Layout() const { return layout_; }
    // Records a barrier moving the whole image to `layout`, waiting for the
    // accesses its current layout implies. No-op when already there.
    void Transition(VkCommandBuffer commands, VkImageLayout layout);
    // For images whose layout changes inside a pass recorded elsewhere.
    void AssumeLayout(VkImageLayout layout) { layout_ = layout; }

private:
    void CreateViews(std::uint32_t layers, const char *name);
    Device *device_ = nullptr;
    VmaAllocator allocator_ = VK_NULL_HANDLE;
    VkImage image_ = VK_NULL_HANDLE;
    VmaAllocation allocation_ = VK_NULL_HANDLE;
    VkImageView view_ = VK_NULL_HANDLE;
    VkImageView srgbView_ = VK_NULL_HANDLE;
    std::mutex subViewMutex_;
    std::unordered_map<std::uint32_t, VkImageView> subViews_;
    std::unordered_map<std::uint32_t, VkImageView> levelViews_;
    ImageDesc desc_;
    std::string name_;
    VkImageAspectFlags aspect_ = VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageLayout layout_ = VK_IMAGE_LAYOUT_UNDEFINED;
};

// The stages and accesses an image in `layout` is used with.
void LayoutUse(VkImageLayout layout, VkPipelineStageFlags *stages, VkAccessFlags *access);
VkImageAspectFlags FormatAspect(VkFormat format);
std::uint32_t FormatBlockBytes(VkFormat format);   // bytes per texel, or per 4x4 block
bool FormatIsBlockCompressed(VkFormat format);

// Sampling state, as a value: equal descs share one VkSampler.
struct SamplerDesc {
    VkFilter magFilter = VK_FILTER_LINEAR;
    VkFilter minFilter = VK_FILTER_LINEAR;
    VkSamplerMipmapMode mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    bool mipmaps = true;  // false: sample level 0 only (GL's non-mip min filters)
    VkSamplerAddressMode addressU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    VkSamplerAddressMode addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    VkSamplerAddressMode addressW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    float lodBias = 0.0f;
    float minLod = -1000.0f;
    float maxLod = 1000.0f;
    float anisotropy = 1.0f;
    bool compare = false;
    VkCompareOp compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    std::array<float, 4> border{0.0f, 0.0f, 0.0f, 0.0f};
    bool seamlessCube = true;

    bool operator==(const SamplerDesc &other) const;
};

struct SamplerDescHash {
    std::size_t operator()(const SamplerDesc &desc) const;
};

class SamplerCache {
public:
    explicit SamplerCache(Device &device) : device_(device) {}
    ~SamplerCache();
    VkSampler Get(const SamplerDesc &desc);

private:
    Device &device_;
    std::mutex mutex_;
    std::unordered_map<SamplerDesc, VkSampler, SamplerDescHash> samplers_;
};

// The bindless table: one descriptor set of combined image samplers that
// every pipeline binds at set 0. A view+sampler pair gets a stable index;
// shaders sample fvTex2D[index] (or the cube/3D/array/shadow aliases of the
// same binding). Indices are released when the frame that last used them
// retires (the renderer's deletion queue calls Release).
class TextureTable {
public:
    TextureTable(Device &device, std::uint32_t capacity);
    ~TextureTable();
    TextureTable(const TextureTable &) = delete;
    TextureTable &operator=(const TextureTable &) = delete;

    VkDescriptorSetLayout Layout() const { return layout_; }
    VkDescriptorSet Set() const { return set_; }
    // The index of view+sampler, written into the table on first use.
    std::uint32_t Index(VkImageView view, VkSampler sampler);
    // Forgets every index that names `view` (when its image dies).
    void ReleaseView(VkImageView view);

    // Index 0 is a 1x1 opaque black texture: what an unbound 2D sampler
    // reads (Context::UnboundIndex).
    static constexpr std::uint32_t Unbound = 0u;

private:
    struct PairHash {
        std::size_t operator()(const std::pair<VkImageView, VkSampler> &pair) const {
            return std::hash<const void *>()(reinterpret_cast<const void *>(pair.first)) * 31u ^
                   std::hash<const void *>()(reinterpret_cast<const void *>(pair.second));
        }
    };
    Device &device_;
    std::uint32_t capacity_ = 0u;
    VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet set_ = VK_NULL_HANDLE;
    std::mutex mutex_;
    std::unordered_map<std::pair<VkImageView, VkSampler>, std::uint32_t, PairHash> indices_;
    std::unordered_map<VkImageView, std::vector<std::uint32_t>> byView_;
    std::vector<std::uint32_t> free_;
    std::uint32_t next_ = 1u;
};

}  // namespace foreverviewer::vk
