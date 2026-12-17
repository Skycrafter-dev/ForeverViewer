#pragma once

// Frames shared with other graphics APIs without copies: color images whose
// memory OpenGL (GL_EXT_memory_object), Direct3D 11/12 or another Vulkan
// device also see, and semaphores ordering the two sides' work on them.
//
// Exported: the memory and semaphores are made here and handed out as POSIX
// fds (Linux) or NT handles (Windows); the host imports them. Imported: the
// host made a shareable texture (D3D11, D3D12) or fence and the renderer
// draws into it.
//
// Images keep the renderer's row order (row 0 at the bottom, as GL's
// textures): a GL host samples them upright, a D3D or Vulkan host flips v.

#include "app/vk/gpu.h"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace foreverviewer::vk {

enum class ExternalHandle : std::uint8_t {
    OpaqueFd,       // memory or semaphore, POSIX fd (GL_EXT_memory_object_fd)
    OpaqueWin32,    // memory or semaphore, NT handle (GL_EXT_memory_object_win32, D3D12 heaps)
    D3D11Texture,   // memory: an ID3D11Texture2D's shared NT handle
    D3D12Resource,  // memory: an ID3D12Resource's shared NT handle
    D3D12Fence,     // semaphore (timeline): an ID3D12Fence's or ID3D11Fence's shared NT handle
    OpaqueWin32Kmt, // memory or semaphore, global (KMT) handle (GL_HANDLE_TYPE_OPAQUE_WIN32_KMT_EXT):
                    // some NVIDIA drivers' OpenGL imports only these
};

// The handle type native to this platform for exporting memory and semaphores.
#ifdef _WIN32
constexpr ExternalHandle NativeExportHandle = ExternalHandle::OpaqueWin32;
#else
constexpr ExternalHandle NativeExportHandle = ExternalHandle::OpaqueFd;
#endif

// Whether the device can export or import `type` for color images of
// `format` (memory) and semaphores.
bool SupportsSharedImage(Device &device, VkFormat format, ExternalHandle type, bool import);
bool SupportsSharedSemaphore(Device &device, ExternalHandle type);

// A 2D color image on shared memory, usable as an embed Target.
class SharedImage {
public:
    // Memory made here, exportable as `type` (OpaqueFd or OpaqueWin32).
    SharedImage(Device &device, std::uint32_t width, std::uint32_t height, VkFormat format, ExternalHandle type);
    // Memory a host shares. An fd passes to Vulkan (the caller must not
    // close it); an NT handle stays the caller's. `size` is the allocation
    // size for opaque handles (0: the image's own requirement).
    SharedImage(Device &device, std::uint32_t width, std::uint32_t height, VkFormat format, ExternalHandle type,
                void *handle, int fd, VkDeviceSize size = 0u);
    ~SharedImage();
    SharedImage(const SharedImage &) = delete;
    SharedImage &operator=(const SharedImage &) = delete;

    Image &Get() { return *image_; }
    std::uint32_t Width() const { return image_->Width(); }
    std::uint32_t Height() const { return image_->Height(); }
    VkFormat Format() const { return image_->Desc().format; }
    // The memory's size, as GL's glImportMemory* takes it.
    VkDeviceSize Size() const { return size_; }
    // Always a dedicated allocation (GL_DEDICATED_MEMORY_OBJECT_EXT).
    bool Dedicated() const { return true; }
    // A new fd for the memory; the caller owns it (GL's import takes it).
    int ExportFd() const;
    // A new NT handle for the memory; the caller closes it.
    void *ExportWin32() const;

    // Takes the image back from the host at the start of a frame's commands:
    // the host left it in `hostLayout` (UNDEFINED: its contents may go).
    // The image is then a color attachment.
    void Acquire(VkCommandBuffer commands, VkImageLayout hostLayout);
    // Hands the image to the host after the frame's last use, in `hostLayout`.
    void Release(VkCommandBuffer commands, VkImageLayout hostLayout);

private:
    Device &device_;
    ExternalHandle type_;
    VkImage handle_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
    VkDeviceSize size_ = 0u;
    std::unique_ptr<Image> image_;
    bool external_ = false;  // the host owns it (queue family external)
};

// A semaphore shared with a host: binary for GL (GL_EXT_semaphore), timeline
// for D3D12/D3D11 fences.
class SharedSemaphore {
public:
    // Made here, exportable as `type` (OpaqueFd or OpaqueWin32).
    SharedSemaphore(Device &device, ExternalHandle type, bool timeline = false);
    // A host's: an fd passes to Vulkan; an NT handle stays the caller's.
    // D3D12Fence makes a timeline semaphore.
    SharedSemaphore(Device &device, ExternalHandle type, void *handle, int fd);
    ~SharedSemaphore();
    SharedSemaphore(const SharedSemaphore &) = delete;
    SharedSemaphore &operator=(const SharedSemaphore &) = delete;

    VkSemaphore Handle() const { return semaphore_; }
    bool Timeline() const { return timeline_; }
    int ExportFd() const;
    void *ExportWin32() const;

private:
    Device &device_;
    ExternalHandle type_;
    VkSemaphore semaphore_ = VK_NULL_HANDLE;
    bool timeline_ = false;
};

// A ring of exported frames a host shows while the renderer draws the next:
// each slot is an image, a semaphore the renderer signals when the frame is
// drawn (`ready`) and one the host signals when it no longer reads the
// image (`released`). Binary semaphores, as OpenGL takes them.
//
//   gpu.BeginFrame();
//   Image &target = ring.Begin();            // waits for the host's release
//   renderer->RenderRace(frame, {&target, w, h});
//   std::uint32_t slot = ring.End();         // hands it to the host
//   gpu.EndFrame();                          // signals slot's ready
//   host: wait ready[slot], draw with image[slot], signal released[slot],
//         flush, then ring.Released(slot).
class SharedFrames {
public:
    // `hostLayout`: the layout the host reads the image in (GL: shader read).
    SharedFrames(Gpu &gpu, std::uint32_t count, std::uint32_t width, std::uint32_t height,
                 VkFormat format = VK_FORMAT_R8G8B8A8_UNORM, ExternalHandle type = NativeExportHandle,
                 VkImageLayout hostLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    struct Slot {
        std::unique_ptr<SharedImage> image;
        std::unique_ptr<SharedSemaphore> ready;
        std::unique_ptr<SharedSemaphore> released;
        // The host signaled `released` since the renderer last drew it.
        bool releasePending = false;
        bool drawn = false;
    };
    std::uint32_t Count() const { return static_cast<std::uint32_t>(slots_.size()); }
    Slot &At(std::uint32_t slot) { return slots_[slot]; }
    VkImageLayout HostLayout() const { return hostLayout_; }

    // Inside a begun frame: the next slot's image, acquired after the host's
    // release (on the GPU; the CPU does not wait).
    Image &Begin();
    // Before EndFrame: releases the slot to the host and has the frame
    // signal its `ready`. Returns the slot.
    std::uint32_t End();
    // The host flushed its signal of `released` for `slot`.
    void Released(std::uint32_t slot);

private:
    Gpu &gpu_;
    std::vector<Slot> slots_;
    VkImageLayout hostLayout_;
    std::uint32_t next_ = 0u;
    std::uint32_t current_ = ~0u;
};

// Frames on images a host made (D3D11/D3D12 textures, imported), ordered by
// one timeline the host shares (a D3D12 or D3D11.4 fence). The host picks the
// slot and the values: the renderer waits until the fence reaches the value
// the host signals after its last read of the slot, and signals another when
// the frame is drawn.
//
//   gpu.BeginFrame();
//   Image &target = frames.Begin(slot, hostReleasedValue);
//   renderer->Render(..., {&target, w, h});
//   frames.End(readyValue);
//   gpu.EndFrame();
//   host: queue Wait(fence, readyValue), use texture[slot],
//         Signal(fence, next value) after its last use of it.
class TimelineFrames {
public:
    // `hostLayout`: the layout handed to the host (GENERAL for D3D).
    TimelineFrames(Gpu &gpu, std::unique_ptr<SharedSemaphore> timeline,
                   VkImageLayout hostLayout = VK_IMAGE_LAYOUT_GENERAL);
    // Adds a slot; returns its index.
    std::uint32_t Add(std::unique_ptr<SharedImage> image);
    SharedImage &At(std::uint32_t slot) { return *slots_[slot]; }
    SharedSemaphore &Timeline() { return *timeline_; }

    // Inside a begun frame: the slot's image once the timeline reaches
    // `waitValue` (0: no wait, as for a slot the host never used).
    Image &Begin(std::uint32_t slot, std::uint64_t waitValue);
    // Before EndFrame: hands the image to the host; EndFrame signals `signalValue`.
    void End(std::uint64_t signalValue);

private:
    Gpu &gpu_;
    std::unique_ptr<SharedSemaphore> timeline_;
    std::vector<std::unique_ptr<SharedImage>> slots_;
    std::vector<bool> used_;
    VkImageLayout hostLayout_;
    std::uint32_t current_ = ~0u;
};

}  // namespace foreverviewer::vk
