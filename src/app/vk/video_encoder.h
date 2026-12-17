#pragma once

// Encodes the frames the device draws as AV1 with the GPU's video encoder
// (VK_KHR_video_encode_av1), without copying them to memory: each frame is
// converted to 4:2:0 on the GPU (BT.709, limited range) and encoded on the
// device's video encode queue. Key frames every keyInterval frames; the
// others predict from the frame before. Constant quality (one quantizer
// index), the encoder choosing the rest (tiles, loop filter, CDEF).
//
// Output: AV1 temporal units without temporal delimiters, the sequence
// header in front of each key frame's, as an MP4 sample holds them.

#include <vulkan/vulkan.h>

#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace foreverviewer::vk {

class Device;
class Gpu;
class Image;

class VideoEncoder {
public:
    struct Settings {
        std::uint32_t width = 0u;   // even
        std::uint32_t height = 0u;  // even
        std::uint32_t framesPerSecond = 60u;
        std::uint32_t keyInterval = 300u;
        // AV1 quantizer index, 0 (finest) to 255.
        std::uint32_t qIndex = 120u;
    };
    struct Packet {
        std::vector<std::uint8_t> bytes;
        bool key = false;
        std::uint64_t frame = 0u;
    };

    // Why `device` cannot encode these settings ("" when it can).
    static std::string Unsupported(Device &device, const Settings &settings);

    // Throws std::runtime_error when the device cannot (Unsupported first).
    VideoEncoder(Device &device, Gpu &gpu, const Settings &settings);
    ~VideoEncoder();
    VideoEncoder(const VideoEncoder &) = delete;
    VideoEncoder &operator=(const VideoEncoder &) = delete;

    // The AV1 sequence header OBU (as in an MP4's av1C).
    const std::vector<std::uint8_t> &SequenceHeader() const { return sequenceHeader_; }
    // Queues `frame` (an RGBA8 or BGRA8 image the device drew, rows bottom
    // up, in `layoutAfter` when this returns) for encoding. Encoded frames
    // come out of Take, in order, a few frames later.
    void Encode(Image &frame, VkImageLayout layoutAfter);
    // Waits for every queued frame.
    void Finish();
    // The frames encoded so far, oldest first.
    std::vector<Packet> Take();

private:
    struct Functions;
    struct Slot;
    void Collect(Slot &slot);
    void Create(Gpu &gpu);
    void Destroy() noexcept;

    Device &device_;
    Settings settings_;
    std::unique_ptr<Functions> fn_;
    std::vector<std::uint8_t> sequenceHeader_;
    std::vector<std::unique_ptr<Slot>> slots_;
    std::deque<Packet> done_;
    std::uint64_t frame_ = 0u;
    std::uint64_t collected_ = 0u;

    // Vulkan objects (raw: the video objects need profiles on their pNext)
    VkVideoSessionKHR session_ = VK_NULL_HANDLE;
    VkVideoSessionParametersKHR parameters_ = VK_NULL_HANDLE;
    std::vector<VkDeviceMemory> sessionMemory_;
    VkImage dpb_ = VK_NULL_HANDLE;
    VkDeviceMemory dpbMemory_ = VK_NULL_HANDLE;
    VkImageView dpbView_ = VK_NULL_HANDLE;
    VkQueryPool queries_ = VK_NULL_HANDLE;
    VkCommandPool graphicsPool_ = VK_NULL_HANDLE;
    VkCommandPool encodePool_ = VK_NULL_HANDLE;
    VkBuffer rgba_ = VK_NULL_HANDLE;
    VkDeviceMemory rgbaMemory_ = VK_NULL_HANDLE;
    VkBuffer nv12_ = VK_NULL_HANDLE;
    VkDeviceMemory nv12Memory_ = VK_NULL_HANDLE;
    VkPipeline convert_ = VK_NULL_HANDLE;
    Gpu *gpu_ = nullptr;
    VkFormat pictureFormat_ = VK_FORMAT_UNDEFINED;
    VkFormat dpbFormat_ = VK_FORMAT_UNDEFINED;
    VkExtent2D coded_{};
    VkDeviceSize bitstreamSize_ = 0u;
    std::uint32_t qualityLevel_ = 0u;
    bool controlled_ = false;   // rate control and quality level set
    bool dpbReady_ = false;     // the DPB image is in its video layout
    // The frame in each DPB slot (its order hint), -1: none.
    int dpbSlotOfLast_ = -1;
    std::uint8_t lastOrderHint_ = 0u;
    std::uint8_t keyOrderHint_ = 0u;
    bool lastWasKey_ = false;
};

}  // namespace foreverviewer::vk
