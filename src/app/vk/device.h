#pragma once

// The Vulkan device the renderer draws with: one instance, one physical
// device, one graphics queue (which also presents), and the features the
// renderer relies on. Everything above it speaks Vulkan; nothing emulates GL.

#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <memory>
#include <vector>

namespace foreverviewer::vk {

// What a queue is for. Compute and transfer use a dedicated queue family
// when the device has one (async compute, DMA copies), else the graphics
// queue. Resources used on two families need CONCURRENT sharing or an
// ownership transfer (FamilyFor gives the indices).
// Background is a second queue of the graphics family at a lower priority,
// for long graphics work beside the frames (a light-map bake): the same
// family, so no ownership transfers, only a semaphore between them.
enum class QueueKind : std::uint8_t { Graphics, Compute, Transfer, Background };

// Throws with the operation's name when a call fails (DeviceLost for
// VK_ERROR_DEVICE_LOST).
void Check(VkResult result, const char *operation);

// The device was lost: nothing more runs on it. The host destroys the
// renderer and its Gpu/Context/Device (none of that throws or waits after a
// loss) and makes new ones to recover.
class DeviceLost : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// A device a host made and shares with the renderer. The host enabled at
// least what Requirements() lists for its physical device, and keeps the
// instance and device alive while the renderer uses them.
struct HostDevice {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    // The Vulkan version the host's instance was made for.
    std::uint32_t apiVersion = VK_API_VERSION_1_2;
    std::uint32_t queueFamily = 0u;
    std::uint32_t queueIndex = 0u;
    // When the host submits to the same queue from other threads, the
    // renderer holds this lock around its submissions and presents.
    std::function<void()> lockQueue;
    std::function<void()> unlockQueue;
};

// What a device must enable for the renderer: extensions and a features
// chain (features2 heads it; VkDeviceCreateInfo::pNext takes &features2 with
// pEnabledFeatures null). Optional extensions (depth clip control, provoking
// vertex, external memory and semaphores) are listed when the device has
// them. Not copyable: the chain points into the object.
struct DeviceRequirements {
    DeviceRequirements() = default;
    DeviceRequirements(const DeviceRequirements &) = delete;
    DeviceRequirements &operator=(const DeviceRequirements &) = delete;

    std::uint32_t apiVersion = VK_API_VERSION_1_2;
    std::vector<const char *> instanceExtensions;
    std::vector<const char *> deviceExtensions;
    VkPhysicalDeviceFeatures2 features2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    VkPhysicalDeviceVulkan11Features features11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    VkPhysicalDeviceVulkan12Features features12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceDynamicRenderingFeaturesKHR rendering{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR};
    VkPhysicalDeviceDepthClipControlFeaturesEXT clipControl{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_CONTROL_FEATURES_EXT};
    VkPhysicalDeviceProvokingVertexFeaturesEXT provokingVertex{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT};
    VkPhysicalDeviceCustomBorderColorFeaturesEXT borderColor{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT};
    VkPhysicalDeviceNonSeamlessCubeMapFeaturesEXT nonSeamlessCube{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_NON_SEAMLESS_CUBE_MAP_FEATURES_EXT};
    VkPhysicalDeviceFaultFeaturesEXT fault{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT};
    VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT interlock{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT};
    VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT pipelineLibrary{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT};
    VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR executableProperties{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR accelerationStructure{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
    VkPhysicalDeviceRayQueryFeaturesKHR rayQuery{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    // DeviceOptions::videoEncode: what a video queue needs
    VkPhysicalDeviceSynchronization2FeaturesKHR synchronization2{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES_KHR};
    VkPhysicalDeviceVideoEncodeAV1FeaturesKHR videoEncodeAv1{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_ENCODE_AV1_FEATURES_KHR};
    bool HasExtension(const char *name) const;
};

// The requirements on `physical` for an instance of `instanceApiVersion`;
// `swapchain` adds what presenting needs. Throws when the device cannot
// run the renderer.
std::unique_ptr<DeviceRequirements> Requirements(VkPhysicalDevice physical, std::uint32_t instanceApiVersion,
                                                 bool swapchain = false);

struct DeviceOptions {
    // Draw with a host's device instead of making one (instanceExtensions,
    // createSurface, validation and physicalDeviceIndex are then unused).
    std::optional<HostDevice> host;
    std::vector<const char *> instanceExtensions;
    // Creates the window surface once the instance exists (SDL, GLFW).
    std::function<VkSurfaceKHR(VkInstance)> createSurface;
    bool validation = false;
    // FOREVERVIEWER_VULKAN_DEVICE picks a physical device by index too.
    std::optional<std::uint32_t> physicalDeviceIndex;
    // A video encode queue (AV1) when the GPU and driver have one: the
    // device then encodes the frames it draws (VideoEncoder). Without one,
    // the device is as if nothing was asked. Not for host devices.
    bool videoEncode = false;
    // Shaders never compute in binary64, even where the GPU can (some
    // drivers' shader compilers crash on such code): those values are then
    // computed on the CPU, with the same pictures. FOREVERVIEWER_NO_FLOAT64
    // sets it too.
    bool noFloat64 = false;
};

// What the renderer may use beyond Vulkan 1.2's core.
struct DeviceCapabilities {
    bool depthClipControl = false;      // GL's -1..1 clip depth natively
    bool provokingVertexLast = false;   // GL's flat-shading vertex
    bool customBorderColors = false;
    bool nonSeamlessCubeMaps = false;   // GL without TEXTURE_CUBE_MAP_SEAMLESS
    bool samplerAnisotropy = false;
    float maxAnisotropy = 1.0f;
    bool fillModeNonSolid = false;
    bool depthBiasClamp = false;
    bool multiDrawIndirect = false;
    // Fragment shaders have subgroup basic and ballot operations.
    bool fragmentSubgroupBallot = false;
    // Record variants read the fragment stage's records uniformly per
    // subgroup (see Program::Records): where that makes the reads scalar
    // and is faster (AMD); NVIDIA reads them faster as they come.
    bool uniformFragmentRecords = false;
    bool drawIndirectCount = false;
    // Each indirect draw packet costs the GPU's front end noticeably even
    // when it draws nothing (AMD: ~0.3 us per packet): resident windows then
    // send only the runs that may draw (see Renderer). NVIDIA walks empty
    // packets cheaply, and re-recording bundles costs more there.
    bool costlyEmptyIndirectDraws = false;
    // Resident windows may count their draws (drawIndirectCount), but on
    // CPU implementations: lavapipe draws the main window's counted
    // indexed draws otherwise than uncounted ones (with the same commands).
    bool residentCountedDraws = false;
    bool bufferDeviceAddress = false;   // shaders read buffers by address (GPU culling)
    // Acceleration structures and ray queries (the crowd's visibility).
    bool rayQuery = false;
    // The largest storage buffer range a shader can be given.
    std::uint64_t maxStorageBufferRange = 0u;
    // The largest 2D image's side.
    std::uint32_t maxImageDimension2D = 4096u;
    bool textureCompressionBC = false;
    bool shaderFloat64 = false;
    bool byteStorage = false;           // 8-bit storage buffer access (texture kernels)
    bool memoryBudget = false;          // VK_EXT_memory_budget
    bool inheritedQueries = false;      // secondaries run inside a query
    // FOREVERVIEWER_PIPELINE_STATS (diagnostic): the driver's statistics of
    // compiled pipelines (VK_KHR_pipeline_executable_properties).
    bool pipelineExecutableInfo = false;
    bool pipelineStatisticsQuery = false;
    bool timelineSemaphores = false;
    bool fragmentShaderPixelInterlock = false;  // ordered per-pixel critical sections (light-map bake)
    bool calibratedTimestamps = false;  // device and CLOCK_MONOTONIC
    // Graphics pipeline libraries with fast linking: pipelines are linked
    // from separately compiled parts (Pipelines).
    bool pipelineLibrary = false;
    std::uint32_t timestampBits = 0u;
    double timestampPeriodNs = 1.0;
    std::uint32_t maxTextureTableSize = 0u;
    // Sharing memory and semaphores with other APIs and processes.
    bool externalMemoryFd = false;
    bool externalSemaphoreFd = false;
    bool externalMemoryWin32 = false;
    bool externalSemaphoreWin32 = false;
    // Identify the device to OpenGL (GL_EXT_memory_object's UUIDs) and D3D (LUID).
    std::array<std::uint8_t, VK_UUID_SIZE> deviceUuid{};
    std::array<std::uint8_t, VK_UUID_SIZE> driverUuid{};
    std::array<std::uint8_t, VK_LUID_SIZE> deviceLuid{};
    bool deviceLuidValid = false;
};

class Device {
public:
    explicit Device(const DeviceOptions &options);
    ~Device();
    Device(const Device &) = delete;
    Device &operator=(const Device &) = delete;

    VkInstance Instance() const { return instance_; }
    VkPhysicalDevice Physical() const { return physical_; }
    VkDevice Handle() const { return device_; }
    VkSurfaceKHR Surface() const { return surface_; }
    VkQueue Queue() const { return queue_; }
    std::uint32_t QueueFamily() const { return family_; }
    VkQueue QueueFor(QueueKind kind) const { return queues_[static_cast<std::size_t>(kind)].queue; }
    std::uint32_t FamilyFor(QueueKind kind) const { return queues_[static_cast<std::size_t>(kind)].family; }
    // Whether `kind` has its own queue (else it shares the graphics queue).
    bool Dedicated(QueueKind kind) const {
        return kind == QueueKind::Background ? QueueFor(kind) != queue_ : FamilyFor(kind) != family_;
    }
    const VkPhysicalDeviceProperties &Properties() const { return properties_; }
    const DeviceCapabilities &Capabilities() const { return capabilities_; }
    std::string Name() const { return properties_.deviceName; }
    // A CPU implementation (llvmpipe, lavapipe, SwiftShader): far slower
    // than any GPU.
    bool Software() const { return properties_.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU; }
    std::uint32_t VendorId() const { return properties_.vendorID; }
    // The Vulkan version the instance and device use (1.2 or 1.3).
    std::uint32_t ApiVersion() const {
        return std::min(apiVersion_, properties_.apiVersion) >= VK_API_VERSION_1_3 ? VK_API_VERSION_1_3
                                                                                   : VK_API_VERSION_1_2;
    }

    // A memory type allowed by `allowed` with `required`, preferring one that
    // also has `preferred`; throws when none fits.
    std::uint32_t MemoryType(std::uint32_t allowed, VkMemoryPropertyFlags required,
                             VkMemoryPropertyFlags preferred = 0u) const;
    bool FormatSupports(VkFormat format, VkFormatFeatureFlags features) const;

    // The queue is shared by the frame thread, background loading and the
    // host's UI; submissions and presents are serialized here.
    VkResult Submit(const VkSubmitInfo &submit, VkFence fence);
    VkResult Submit(QueueKind kind, const VkSubmitInfo &submit, VkFence fence);
    // Submits `commands` on the queue for `kind`, signalling the timeline
    // `signal` to `value` when they are done (and `fence`, when given).
    // Another queue's work waits for it with that value, e.g. a frame
    // through Context::WaitOnNextSubmit(signal, stage, value).
    VkResult Submit(QueueKind kind, VkCommandBuffer commands, VkSemaphore signal, std::uint64_t value,
                    VkFence fence = VK_NULL_HANDLE);
    // A timeline semaphore starting at `initial`; the caller destroys it.
    VkSemaphore CreateTimeline(std::uint64_t initial = 0u);
    // Waits on the host until `semaphore` reaches `value`.
    void WaitTimeline(VkSemaphore semaphore, std::uint64_t value);
    VkResult Present(const VkPresentInfoKHR &present);
    void WaitIdle();
    // Records `record` into a one-time command buffer, submits it and waits.
    // For loading and readback outside frames.
    void Immediate(const std::function<void(VkCommandBuffer)> &record);
    // The load batch: commands recorded outside frames that need not have
    // run when the call returns (uploads, layout changes, mip blits). They
    // go into one open command buffer, submitted (and waited for) before
    // any other submission and by Immediate, so order is kept. `keep`
    // lives until the batch has executed (staging memory, images).
    void Batch(const std::function<void(VkCommandBuffer)> &record, std::shared_ptr<void> keep = nullptr);
    void Keep(std::shared_ptr<void> keep);  // only while a batch is open
    void FlushBatch();
    bool BatchOpen() const { return batch_.load() != VK_NULL_HANDLE; }
    // Immediate submissions so far and the time spent in them (recording,
    // submitting and waiting), for load profiles.
    std::uint64_t ImmediateSubmits() const { return immediateSubmits_.load(); }
    double ImmediateMs() const { return static_cast<double>(immediateNs_.load()) / 1.0e6; }

    std::uint32_t ValidationErrors() const { return validationErrors_.load(); }

    // True once a call returned VK_ERROR_DEVICE_LOST. Observe() notes a
    // result (the first loss prints VK_EXT_device_fault's report) and
    // returns it. FOREVERVIEWER_VULKAN_LOSE_DEVICE=N makes the Nth queue
    // submission report a loss (the work before it finishes), to test the
    // paths that handle one.
    bool Lost() const { return lost_.load(); }
    VkResult Observe(VkResult result);
    // The instance and device are a host's (DeviceOptions::host).
    bool HostOwned() const { return host_.has_value(); }
    // The video encode queue (DeviceOptions::videoEncode), when there is one.
    bool HasVideoEncodeAv1() const { return videoEncodeQueue_ != VK_NULL_HANDLE; }
    std::uint32_t VideoEncodeFamily() const { return videoEncodeFamily_; }
    VkResult SubmitVideoEncode(const VkSubmitInfo &submit, VkFence fence);

    // Extension entry points (null when the extension is absent).
    PFN_vkCmdBeginRenderingKHR cmdBeginRendering = nullptr;
    PFN_vkCmdEndRenderingKHR cmdEndRendering = nullptr;
    PFN_vkCmdPushDescriptorSetKHR cmdPushDescriptorSet = nullptr;
    PFN_vkSetDebugUtilsObjectNameEXT setObjectName = nullptr;
    PFN_vkGetCalibratedTimestampsEXT getCalibratedTimestamps = nullptr;

private:
    static VKAPI_ATTR VkBool32 VKAPI_CALL Debug(
            VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT,
            const VkDebugUtilsMessengerCallbackDataEXT *data, void *user);

    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    std::uint32_t family_ = 0u;
    std::uint32_t apiVersion_ = VK_API_VERSION_1_2;
    VkPhysicalDeviceProperties properties_{};
    VkPhysicalDeviceMemoryProperties memory_{};
    DeviceCapabilities capabilities_;
    bool CreateInstance(const DeviceOptions &options);
    // FOREVERVIEWER_VULKAN_LOSE_DEVICE: true when this submission is the
    // one that reports a loss (counted over every queue).
    bool InjectLoss();
    void LockQueue();
    void UnlockQueue();
    std::optional<HostDevice> host_;
    std::mutex queueMutex_;
    struct KindQueue {
        VkQueue queue = VK_NULL_HANDLE;
        std::uint32_t family = 0u;
        std::mutex *mutex = nullptr;
    };
    std::array<KindQueue, 4> queues_{};
    std::mutex computeMutex_;
    std::mutex transferMutex_;
    std::mutex backgroundMutex_;
    VkQueue videoEncodeQueue_ = VK_NULL_HANDLE;
    std::uint32_t videoEncodeFamily_ = ~0u;
    std::mutex videoEncodeMutex_;
    std::mutex immediateMutex_;
    VkCommandPool immediatePool_ = VK_NULL_HANDLE;
    VkFence immediateFence_ = VK_NULL_HANDLE;
    std::atomic<std::uint32_t> validationErrors_{0u};
    // Under immediateMutex_.
    void OpenBatchLocked();
    // False when the device is lost (the batch is dropped); throws then
    // only when `throwOnLoss`.
    bool SubmitBatchLocked(VkCommandBuffer commands, bool throwOnLoss);
    std::atomic<VkCommandBuffer> batch_{VK_NULL_HANDLE};
    std::vector<std::shared_ptr<void>> batchKeep_;
    std::atomic<std::uint64_t> immediateSubmits_{0u};
    std::atomic<std::uint64_t> immediateNs_{0u};
    std::atomic<bool> lost_{false};
    bool deviceFault_ = false;
    std::uint64_t loseAtSubmit_ = 0u;
    std::atomic<std::uint64_t> submits_{0u};
};

}  // namespace foreverviewer::vk
