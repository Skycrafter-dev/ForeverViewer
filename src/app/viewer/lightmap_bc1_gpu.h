#pragma once

// D3DX9's DXT1 encoder (format/materials/dxt1_compressor.cpp) as compute
// shaders: the same bits as DdsFormat::CompressDxt1D3dx9Chain, on the GPU.
// The encoder's round-toward-zero arithmetic and its divisions are derived
// exactly from round-to-nearest operations (error-free sums and products),
// so any Vulkan device gives the CPU's bytes. Use from one thread at a time; it
// owns its command pool, buffers and pipelines and waits on its own fence.

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <vulkan/vulkan.h>

#include "app/vk/device.h"

namespace foreverviewer {


// Encoded levels left on the device in the renderer's texture row order
// (NativeDxtFlipVertical applied), in one buffer usable by the graphics
// queue. Done() reaches DoneValue() when they are written. Destroy only
// after the GPU work reading them has completed.
class GpuBc1Levels {
public:
    ~GpuBc1Levels();
    GpuBc1Levels(const GpuBc1Levels &) = delete;
    GpuBc1Levels &operator=(const GpuBc1Levels &) = delete;

    VkSemaphore Done() const { return done_; }
    std::uint64_t DoneValue() const { return 1u; }
    std::uint32_t LevelCount() const { return static_cast<std::uint32_t>(offsets_.size()); }
    VkBuffer Buffer() const { return buffer_; }
    VkDeviceSize Offset(std::uint32_t level) const { return offsets_[level]; }
    // Records copies of every level into `image` (BC1, levels from 0, in
    // TRANSFER_DST_OPTIMAL layout).
    void RecordCopy(VkCommandBuffer commands, VkImage image) const;

private:
    friend class GpuBc1Encoder;
    explicit GpuBc1Levels(vk::Device &device) : device_(device) {}
    vk::Device &device_;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
    VkSemaphore done_ = VK_NULL_HANDLE;
    std::uint32_t size_ = 0u;
    std::vector<VkDeviceSize> offsets_;
};

class GpuBc1Encoder {
public:
    // Submits on the device's `queue` kind (the compute queue when the
    // device has one of its own, else the graphics queue).
    static std::unique_ptr<GpuBc1Encoder> Create(vk::Device &device, std::string *error,
                                                 vk::QueueKind queue = vk::QueueKind::Compute);
    ~GpuBc1Encoder();
    GpuBc1Encoder(const GpuBc1Encoder &) = delete;
    GpuBc1Encoder &operator=(const GpuBc1Encoder &) = delete;

    // `levelCount` DXT1 levels of a square RGBA8 image (rows as given),
    // equal to CompressDxt1D3dx9Chain's.
    // With `textureLevels`, the levels also stay on the device for a copy
    // into the renderer's texture.
    bool EncodeChain(const std::uint8_t *rgba, std::uint32_t size, std::uint32_t levelCount,
                     std::vector<std::vector<std::uint8_t>> *levels, std::string *error,
                     std::shared_ptr<GpuBc1Levels> *textureLevels = nullptr);

    // The same from a device buffer of `rgba` (uint32 RGBA8 per texel)
    // whose writes are complete and visible to compute shaders.
    bool EncodeChain(VkBuffer rgba, std::uint32_t size, std::uint32_t levelCount,
                     std::vector<std::vector<std::uint8_t>> *levels, std::string *error,
                     std::shared_ptr<GpuBc1Levels> *textureLevels = nullptr);

    // Test: for each (a, b), a*b, a+b and a/b rounded toward zero, and a/b
    // rounded to nearest, as the shaders compute them.
    bool Arithmetic(const std::vector<std::array<float, 2u>> &pairs,
                    std::vector<std::array<float, 4u>> *results, std::string *error);

    // GPU time of the last EncodeChain's dispatches, in milliseconds.
    double LastGpuMs() const { return lastGpuMs_; }

private:
    struct Impl;
    bool Encode(const std::uint8_t *hostRgba, VkBuffer deviceRgba, std::uint32_t size, std::uint32_t levelCount,
                std::vector<std::vector<std::uint8_t>> *levels, std::string *error,
                std::shared_ptr<GpuBc1Levels> *textureLevels);
    explicit GpuBc1Encoder(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
    double lastGpuMs_ = 0.0;
};

}  // namespace foreverviewer
