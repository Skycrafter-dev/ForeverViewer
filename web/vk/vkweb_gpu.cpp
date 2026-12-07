// Vulkan on WebGPU: the WebGPU device, the GPU thread, and format tables.
#include "vk/vkweb.h"
#include "vk/vkweb_gpu.h"

#include <emscripten/emscripten.h>
#include <emscripten/proxying.h>
#include <emscripten/threading.h>

#include <cstdio>
#include <deque>
#include <functional>

namespace vkweb {
std::deque<std::function<void()>> &Deferred();
}

extern "C" {
// Runs the oldest deferred work (from vkweb_defer_run's microtask).
EMSCRIPTEN_KEEPALIVE void vkweb_run_deferred() {
    auto &deferred = vkweb::Deferred();
    if (deferred.empty()) return;
    std::function<void()> work = std::move(deferred.front());
    deferred.pop_front();
    work();
}
}

EM_JS(void, vkweb_defer_run, (), { queueMicrotask(() => _vkweb_run_deferred()); });

namespace vkweb {

namespace {

struct Gpu {
    wgpu::Instance instance;
    wgpu::Adapter adapter;
    wgpu::Device device;
    wgpu::Limits limits;
    std::vector<wgpu::FeatureName> features;
    std::mutex releaseMutex;
    std::vector<std::function<void()>> releases;
};

Gpu &State() {
    static Gpu gpu;
    return gpu;
}

void RunWork(void *argument) { (*static_cast<const std::function<void()> *>(argument))(); }

}  // namespace

bool IsGpuThread() { return emscripten_is_main_runtime_thread(); }

void OnGpuThread(const std::function<void()> &work) {
    if (IsGpuThread()) {
        work();
        return;
    }
    if (!emscripten_proxy_sync(emscripten_proxy_get_system_queue(), emscripten_main_runtime_thread_id(), RunWork,
                               const_cast<std::function<void()> *>(&work))) {
        std::fprintf(stderr, "vkweb: proxying to the GPU thread failed\n");
    }
}

// Work proxied to the GPU thread may arrive while that thread waits for a
// lock inside a WebGPU callback (Emscripten runs proxied work during such
// waits); run there, work that calls WebGPU would take the callback's lock
// again. So it is queued and runs from a microtask: once the thread is
// back at its event loop, in the order it came.
std::deque<std::function<void()>> &Deferred() {
    static std::deque<std::function<void()>> deferred;  // (GPU thread only)
    return deferred;
}

void OnGpuThreadLater(std::function<void()> work) {
    if (IsGpuThread()) {
        work();
        return;
    }
    auto *heap = new std::function<void()>(std::move(work));
    if (!emscripten_proxy_async(emscripten_proxy_get_system_queue(), emscripten_main_runtime_thread_id(),
                                [](void *argument) {
                                    auto *job = static_cast<std::function<void()> *>(argument);
                                    Deferred().push_back(std::move(*job));
                                    delete job;
                                    vkweb_defer_run();
                                },
                                heap)) {
        std::fprintf(stderr, "vkweb: proxying to the GPU thread failed\n");
        delete heap;
    }
}

wgpu::Device &GpuDevice() { return State().device; }
wgpu::Instance &GpuInstance() { return State().instance; }
const wgpu::Limits &GpuLimits() { return State().limits; }
bool GpuHasFeature(wgpu::FeatureName feature) {
    const auto &features = State().features;
    return std::find(features.begin(), features.end(), feature) != features.end();
}

void ReleaseOnGpuThread(std::function<void()> release) {
    if (IsGpuThread()) {
        release();
        return;
    }
    std::lock_guard<std::mutex> lock(State().releaseMutex);
    State().releases.push_back(std::move(release));
}

void RunPendingReleases() {
    std::vector<std::function<void()>> releases;
    {
        std::lock_guard<std::mutex> lock(State().releaseMutex);
        releases.swap(State().releases);
    }
    for (auto &release : releases) release();
}

void Start(std::function<void(bool ok, const std::string &message)> ready) {
    static std::function<void(bool, const std::string &)> callback;
    callback = std::move(ready);
    Gpu &gpu = State();
    wgpu::InstanceDescriptor instanceDesc;
    static const wgpu::InstanceFeatureName timedWait = wgpu::InstanceFeatureName::TimedWaitAny;
    instanceDesc.requiredFeatureCount = 1u;
    instanceDesc.requiredFeatures = &timedWait;
    gpu.instance = wgpu::CreateInstance(&instanceDesc);
    if (!gpu.instance) gpu.instance = wgpu::CreateInstance(nullptr);
    wgpu::RequestAdapterOptions options;
    options.powerPreference = wgpu::PowerPreference::HighPerformance;
    gpu.instance.RequestAdapter(&options, wgpu::CallbackMode::AllowSpontaneous,
                                [](wgpu::RequestAdapterStatus status, wgpu::Adapter adapter, wgpu::StringView message) {
        Gpu &gpu = State();
        if (status != wgpu::RequestAdapterStatus::Success) {
            callback(false, std::string("No WebGPU adapter: ") + std::string(message.data, message.length));
            return;
        }
        gpu.adapter = adapter;
        wgpu::Limits supported;
        adapter.GetLimits(&supported);
        // Every optional feature the renderer can use, when the adapter has it.
        const wgpu::FeatureName wanted[] = {
                wgpu::FeatureName::TextureCompressionBC, wgpu::FeatureName::DepthClipControl,
                wgpu::FeatureName::Depth32FloatStencil8, wgpu::FeatureName::Float32Filterable,
                wgpu::FeatureName::ClipDistances, wgpu::FeatureName::IndirectFirstInstance,
                wgpu::FeatureName::RG11B10UfloatRenderable, wgpu::FeatureName::BGRA8UnormStorage,
                wgpu::FeatureName::Float32Blendable, wgpu::FeatureName::DualSourceBlending,
        };
        for (const wgpu::FeatureName feature : wanted) {
            if (adapter.HasFeature(feature)) gpu.features.push_back(feature);
        }
        wgpu::Limits required;
        required.maxTextureDimension1D = supported.maxTextureDimension1D;
        required.maxTextureDimension2D = supported.maxTextureDimension2D;
        required.maxTextureDimension3D = supported.maxTextureDimension3D;
        required.maxTextureArrayLayers = supported.maxTextureArrayLayers;
        required.maxBindGroups = supported.maxBindGroups;
        required.maxBindingsPerBindGroup = supported.maxBindingsPerBindGroup;
        required.maxDynamicUniformBuffersPerPipelineLayout = supported.maxDynamicUniformBuffersPerPipelineLayout;
        required.maxDynamicStorageBuffersPerPipelineLayout = supported.maxDynamicStorageBuffersPerPipelineLayout;
        required.maxSampledTexturesPerShaderStage = supported.maxSampledTexturesPerShaderStage;
        required.maxSamplersPerShaderStage = supported.maxSamplersPerShaderStage;
        required.maxStorageBuffersPerShaderStage = supported.maxStorageBuffersPerShaderStage;
        required.maxStorageTexturesPerShaderStage = supported.maxStorageTexturesPerShaderStage;
        required.maxUniformBuffersPerShaderStage = supported.maxUniformBuffersPerShaderStage;
        required.maxUniformBufferBindingSize = supported.maxUniformBufferBindingSize;
        required.maxStorageBufferBindingSize = supported.maxStorageBufferBindingSize;
        required.maxVertexBuffers = supported.maxVertexBuffers;
        required.maxBufferSize = supported.maxBufferSize;
        required.maxVertexAttributes = supported.maxVertexAttributes;
        required.maxVertexBufferArrayStride = supported.maxVertexBufferArrayStride;
        required.maxInterStageShaderVariables = supported.maxInterStageShaderVariables;
        required.maxColorAttachments = supported.maxColorAttachments;
        required.maxColorAttachmentBytesPerSample = supported.maxColorAttachmentBytesPerSample;
        required.maxComputeWorkgroupStorageSize = supported.maxComputeWorkgroupStorageSize;
        required.maxComputeInvocationsPerWorkgroup = supported.maxComputeInvocationsPerWorkgroup;
        required.maxComputeWorkgroupSizeX = supported.maxComputeWorkgroupSizeX;
        required.maxComputeWorkgroupSizeY = supported.maxComputeWorkgroupSizeY;
        required.maxComputeWorkgroupSizeZ = supported.maxComputeWorkgroupSizeZ;
        required.maxComputeWorkgroupsPerDimension = supported.maxComputeWorkgroupsPerDimension;
        wgpu::DeviceDescriptor deviceDesc;
        deviceDesc.requiredFeatureCount = gpu.features.size();
        deviceDesc.requiredFeatures = gpu.features.data();
        deviceDesc.requiredLimits = &required;
        deviceDesc.SetUncapturedErrorCallback([](const wgpu::Device &, wgpu::ErrorType type, wgpu::StringView message) {
            std::fprintf(stderr, "WEBGPU ERROR %d: %.*s\n", static_cast<int>(type), static_cast<int>(message.length),
                         message.data);
        });
        deviceDesc.SetDeviceLostCallback(wgpu::CallbackMode::AllowSpontaneous,
                [](const wgpu::Device &, wgpu::DeviceLostReason reason, wgpu::StringView message) {
            std::fprintf(stderr, "WEBGPU DEVICE LOST %d: %.*s\n", static_cast<int>(reason),
                         static_cast<int>(message.length), message.data);
        });
        adapter.RequestDevice(&deviceDesc, wgpu::CallbackMode::AllowSpontaneous,
                              [](wgpu::RequestDeviceStatus status, wgpu::Device device, wgpu::StringView message) {
            Gpu &gpu = State();
            if (status != wgpu::RequestDeviceStatus::Success) {
                callback(false, std::string("No WebGPU device: ") + std::string(message.data, message.length));
                return;
            }
            gpu.device = device;
            device.GetLimits(&gpu.limits);
            callback(true, {});
        });
    });
}

// --- formats

FormatInfo Format(VkFormat format) {
    using T = wgpu::TextureFormat;
    using C = FormatInfo::Convert;
    FormatInfo info;
    auto plain = [&](T texture, std::uint32_t bytes, bool filterable = true) {
        info.format = texture;
        info.blockBytes = bytes;
        info.filterable = filterable;
        return info;
    };
    auto converted = [&](T texture, std::uint32_t bytes, std::uint32_t sourceBytes, C convert) {
        info.format = texture;
        info.blockBytes = bytes;
        info.sourceBytes = sourceBytes;
        info.convert = convert;
        return info;
    };
    auto block = [&](T texture, std::uint32_t bytes) {
        if (!GpuHasFeature(wgpu::FeatureName::TextureCompressionBC)) return info;
        info.format = texture;
        info.blockBytes = bytes;
        info.blockSize = 4u;
        return info;
    };
    const bool float32Filterable = GpuHasFeature(wgpu::FeatureName::Float32Filterable);
    switch (format) {
    case VK_FORMAT_R8_UNORM: return plain(T::R8Unorm, 1u);
    case VK_FORMAT_R8_SNORM: return plain(T::R8Snorm, 1u);
    case VK_FORMAT_R8_UINT: return plain(T::R8Uint, 1u, false);
    case VK_FORMAT_R8G8_UNORM: return plain(T::RG8Unorm, 2u);
    case VK_FORMAT_R8G8_SNORM: return plain(T::RG8Snorm, 2u);
    case VK_FORMAT_R8G8B8A8_UNORM: return plain(T::RGBA8Unorm, 4u);
    case VK_FORMAT_R8G8B8A8_SRGB: info.srgb = true; return plain(T::RGBA8UnormSrgb, 4u);
    case VK_FORMAT_R8G8B8A8_SNORM: return plain(T::RGBA8Snorm, 4u);
    case VK_FORMAT_R8G8B8A8_UINT: return plain(T::RGBA8Uint, 4u, false);
    case VK_FORMAT_R8G8B8A8_USCALED: return converted(T::RGBA16Float, 8u, 4u, C::R8G8B8A8Uscaled);
    case VK_FORMAT_B8G8R8A8_UNORM: return plain(T::BGRA8Unorm, 4u);
    case VK_FORMAT_B8G8R8A8_SRGB: info.srgb = true; return plain(T::BGRA8UnormSrgb, 4u);
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return plain(T::RGB10A2Unorm, 4u);
    case VK_FORMAT_A2B10G10R10_SNORM_PACK32: return converted(T::RGBA16Float, 8u, 4u, C::A2B10G10R10Snorm);
    case VK_FORMAT_R5G6B5_UNORM_PACK16: return converted(T::RGBA8Unorm, 4u, 2u, C::R5G6B5);
    case VK_FORMAT_A1R5G5B5_UNORM_PACK16: return converted(T::RGBA8Unorm, 4u, 2u, C::A1R5G5B5);
    case VK_FORMAT_B4G4R4A4_UNORM_PACK16: return converted(T::RGBA8Unorm, 4u, 2u, C::B4G4R4A4);
    case VK_FORMAT_R16_UNORM: return converted(T::R32Float, 4u, 2u, C::R16Unorm);
    case VK_FORMAT_R16G16_UNORM: return converted(T::RG16Float, 4u, 4u, C::R16G16Unorm);
    case VK_FORMAT_R16G16_SNORM: return converted(T::RG16Float, 4u, 4u, C::R16G16Snorm);
    case VK_FORMAT_R16_SFLOAT: return plain(T::R16Float, 2u);
    case VK_FORMAT_R16G16_SFLOAT: return plain(T::RG16Float, 4u);
    case VK_FORMAT_R16G16B16A16_SFLOAT: return plain(T::RGBA16Float, 8u);
    case VK_FORMAT_R32_SFLOAT: return plain(T::R32Float, 4u, float32Filterable);
    case VK_FORMAT_R32G32_SFLOAT: return plain(T::RG32Float, 8u, float32Filterable);
    case VK_FORMAT_R32G32B32A32_SFLOAT: return plain(T::RGBA32Float, 16u, float32Filterable);
    case VK_FORMAT_R32_UINT: return plain(T::R32Uint, 4u, false);
    case VK_FORMAT_R32_SINT: return plain(T::R32Sint, 4u, false);
    case VK_FORMAT_R32G32_UINT: return plain(T::RG32Uint, 8u, false);
    case VK_FORMAT_R32G32B32A32_UINT: return plain(T::RGBA32Uint, 16u, false);
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32: return plain(T::RG11B10Ufloat, 4u);
    case VK_FORMAT_BC1_RGB_UNORM_BLOCK: case VK_FORMAT_BC1_RGBA_UNORM_BLOCK: return block(T::BC1RGBAUnorm, 8u);
    case VK_FORMAT_BC1_RGB_SRGB_BLOCK: case VK_FORMAT_BC1_RGBA_SRGB_BLOCK: return block(T::BC1RGBAUnormSrgb, 8u);
    case VK_FORMAT_BC2_UNORM_BLOCK: return block(T::BC2RGBAUnorm, 16u);
    case VK_FORMAT_BC2_SRGB_BLOCK: return block(T::BC2RGBAUnormSrgb, 16u);
    case VK_FORMAT_BC3_UNORM_BLOCK: return block(T::BC3RGBAUnorm, 16u);
    case VK_FORMAT_BC3_SRGB_BLOCK: return block(T::BC3RGBAUnormSrgb, 16u);
    case VK_FORMAT_D16_UNORM: info.depth = true; return plain(T::Depth16Unorm, 2u, false);
    case VK_FORMAT_X8_D24_UNORM_PACK32: info.depth = true; return plain(T::Depth24Plus, 4u, false);
    case VK_FORMAT_D24_UNORM_S8_UINT: info.depth = info.stencil = true; return plain(T::Depth24PlusStencil8, 4u, false);
    case VK_FORMAT_D32_SFLOAT: info.depth = true; return plain(T::Depth32Float, 4u, false);
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
        info.depth = info.stencil = true;
        return GpuHasFeature(wgpu::FeatureName::Depth32FloatStencil8) ? plain(T::Depth32FloatStencil8, 8u, false)
                                                                      : plain(T::Depth24PlusStencil8, 4u, false);
    case VK_FORMAT_S8_UINT: info.stencil = true; return plain(T::Stencil8, 1u, false);
    default: return info;
    }
}

wgpu::VertexFormat VertexFormat(VkFormat format) {
    using V = wgpu::VertexFormat;
    switch (format) {
    case VK_FORMAT_R32_SFLOAT: return V::Float32;
    case VK_FORMAT_R32G32_SFLOAT: return V::Float32x2;
    case VK_FORMAT_R32G32B32_SFLOAT: return V::Float32x3;
    case VK_FORMAT_R32G32B32A32_SFLOAT: return V::Float32x4;
    case VK_FORMAT_R32_UINT: return V::Uint32;
    case VK_FORMAT_R32G32_UINT: return V::Uint32x2;
    case VK_FORMAT_R32G32B32_UINT: return V::Uint32x3;
    case VK_FORMAT_R32G32B32A32_UINT: return V::Uint32x4;
    case VK_FORMAT_R32_SINT: return V::Sint32;
    case VK_FORMAT_R32G32_SINT: return V::Sint32x2;
    case VK_FORMAT_R32G32B32_SINT: return V::Sint32x3;
    case VK_FORMAT_R32G32B32A32_SINT: return V::Sint32x4;
    case VK_FORMAT_R8G8B8A8_UNORM: return V::Unorm8x4;
    case VK_FORMAT_B8G8R8A8_UNORM: return V::Unorm8x4BGRA;
    case VK_FORMAT_R8G8B8A8_SNORM: return V::Snorm8x4;
    case VK_FORMAT_R8G8B8A8_UINT: return V::Uint8x4;
    case VK_FORMAT_R8G8B8A8_SINT: return V::Sint8x4;
    case VK_FORMAT_R8G8B8A8_USCALED: return V::Uint8x4;
    case VK_FORMAT_R8G8_UNORM: return V::Unorm8x2;
    case VK_FORMAT_R8G8_SNORM: return V::Snorm8x2;
    case VK_FORMAT_R16G16_SFLOAT: return V::Float16x2;
    case VK_FORMAT_R16G16B16A16_SFLOAT: return V::Float16x4;
    case VK_FORMAT_R16G16_UNORM: return V::Unorm16x2;
    case VK_FORMAT_R16G16_SNORM: return V::Snorm16x2;
    case VK_FORMAT_R16G16B16A16_UNORM: return V::Unorm16x4;
    case VK_FORMAT_R16G16B16A16_SNORM: return V::Snorm16x4;
    case VK_FORMAT_R16G16_SINT: return V::Sint16x2;
    case VK_FORMAT_R16G16B16A16_SINT: return V::Sint16x4;
    case VK_FORMAT_R16G16_UINT: return V::Uint16x2;
    case VK_FORMAT_R16G16B16A16_UINT: return V::Uint16x4;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return V::Unorm10_10_10_2;
    default: return V(0);
    }
}

}  // namespace vkweb
