#include "app/vk/device.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace foreverviewer::vk {

void Check(VkResult result, const char *operation) {
    if (result == VK_SUCCESS) return;
    if (result == VK_ERROR_DEVICE_LOST) throw DeviceLost(std::string(operation) + ": the Vulkan device was lost");
    throw std::runtime_error(std::string(operation) + " failed (VkResult " +
                             std::to_string(static_cast<int>(result)) + ")");
}

namespace {

bool HasExtension(const std::vector<VkExtensionProperties> &list, const char *name) {
    return std::any_of(list.begin(), list.end(), [&](const VkExtensionProperties &entry) {
        return std::strcmp(entry.extensionName, name) == 0;
    });
}

std::vector<VkExtensionProperties> DeviceExtensions(VkPhysicalDevice physical) {
    std::uint32_t count = 0u;
    Check(vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr), "Count device extensions");
    std::vector<VkExtensionProperties> list(count);
    Check(vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, list.data()), "Read device extensions");
    return list;
}

// Appends `next` to the end of a pNext chain.
template <typename Root, typename Next>
void Chain(Root &root, Next &next) {
    auto *tail = reinterpret_cast<VkBaseOutStructure *>(&root);
    while (tail->pNext != nullptr) tail = tail->pNext;
    tail->pNext = reinterpret_cast<VkBaseOutStructure *>(&next);
}

}  // namespace

VKAPI_ATTR VkBool32 VKAPI_CALL Device::Debug(
        VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT,
        const VkDebugUtilsMessengerCallbackDataEXT *data, void *user) {
    const bool error = (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0;
    if (error) {
        static_cast<Device *>(user)->validationErrors_.fetch_add(1u);
    }
    // Keep an error prefix independent of the validation-layer version.
    // The test runner must not miss an error when the layer changes its text.
    std::fprintf(stderr, "vulkan: %s%s\n", error ? "Validation Error: " : "",
                 data != nullptr && data->pMessage != nullptr ? data->pMessage : "");
    return VK_FALSE;
}

bool DeviceRequirements::HasExtension(const char *name) const {
    return std::any_of(deviceExtensions.begin(), deviceExtensions.end(),
                       [&](const char *entry) { return std::strcmp(entry, name) == 0; });
}

std::unique_ptr<DeviceRequirements> Requirements(VkPhysicalDevice physical, std::uint32_t instanceApiVersion,
                                                 bool swapchain) {
    auto required = std::make_unique<DeviceRequirements>();
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical, &properties);
    if (properties.apiVersion < VK_API_VERSION_1_2 || instanceApiVersion < VK_API_VERSION_1_2) {
        throw std::runtime_error("The renderer needs Vulkan 1.2");
    }
    const bool core13 = properties.apiVersion >= VK_API_VERSION_1_3 && instanceApiVersion >= VK_API_VERSION_1_3;
    required->apiVersion = core13 ? VK_API_VERSION_1_3 : VK_API_VERSION_1_2;
    const auto extensions = DeviceExtensions(physical);
    const auto has = [&](const char *name) { return HasExtension(extensions, name); };
    const auto need = [&](const char *name) {
        if (!has(name)) throw std::runtime_error(std::string("The device lacks ") + name);
        required->deviceExtensions.push_back(name);
    };
    if (swapchain) need(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    if (!core13) need(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
    need(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);
    for (const char *optional : {VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME,
                                 "VK_KHR_external_memory_win32", "VK_KHR_external_semaphore_win32"}) {
        if (has(optional)) required->deviceExtensions.push_back(optional);
    }
    const bool hasClipControl = has(VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME);
    const bool hasProvoking = has(VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME);
    const bool hasBorder = has(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME);
    const bool hasNonSeamless = has(VK_EXT_NON_SEAMLESS_CUBE_MAP_EXTENSION_NAME);
    const bool hasFault = has(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
    const bool hasInterlock = has(VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME);

    VkPhysicalDeviceVulkan12Features supported12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceVulkan11Features supported11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    VkPhysicalDeviceDynamicRenderingFeaturesKHR supportedRendering{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR};
    VkPhysicalDeviceDepthClipControlFeaturesEXT supportedClip{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_CONTROL_FEATURES_EXT};
    VkPhysicalDeviceProvokingVertexFeaturesEXT supportedProvoking{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT};
    VkPhysicalDeviceCustomBorderColorFeaturesEXT supportedBorder{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT};
    VkPhysicalDeviceNonSeamlessCubeMapFeaturesEXT supportedNonSeamless{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_NON_SEAMLESS_CUBE_MAP_FEATURES_EXT};
    VkPhysicalDeviceFeatures2 supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    Chain(supported, supported11);
    Chain(supported, supported12);
    Chain(supported, supportedRendering);
    if (hasClipControl) Chain(supported, supportedClip);
    if (hasProvoking) Chain(supported, supportedProvoking);
    if (hasBorder) Chain(supported, supportedBorder);
    if (hasNonSeamless) Chain(supported, supportedNonSeamless);
    VkPhysicalDeviceFaultFeaturesEXT supportedFault{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT};
    if (hasFault) Chain(supported, supportedFault);
    VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT supportedInterlock{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT};
    if (hasInterlock) Chain(supported, supportedInterlock);
    vkGetPhysicalDeviceFeatures2(physical, &supported);
    if (!supportedRendering.dynamicRendering) throw std::runtime_error("Vulkan dynamic rendering is unavailable");
    if (!supported12.descriptorIndexing || !supported12.runtimeDescriptorArray ||
        !supported12.descriptorBindingPartiallyBound ||
        !supported12.descriptorBindingSampledImageUpdateAfterBind ||
        !supported12.shaderSampledImageArrayNonUniformIndexing) {
        throw std::runtime_error("Vulkan descriptor indexing (bindless textures) is unavailable");
    }
    // World draws and shadow casters and receivers are multi-draws whose
    // records firstInstance names, read by the shaders as draw parameters.
    if (!supported.features.multiDrawIndirect || !supported.features.drawIndirectFirstInstance ||
        !supported11.shaderDrawParameters) {
        throw std::runtime_error("Vulkan multi-draw indirect with firstInstance and draw parameters is unavailable");
    }

    VkPhysicalDeviceFeatures &features = required->features2.features;
    const VkPhysicalDeviceFeatures &can = supported.features;
    features.samplerAnisotropy = can.samplerAnisotropy;
    features.fillModeNonSolid = can.fillModeNonSolid;
    features.depthBiasClamp = can.depthBiasClamp;
    features.depthClamp = can.depthClamp;
    features.multiDrawIndirect = VK_TRUE;
    features.drawIndirectFirstInstance = VK_TRUE;
    // FOREVERVIEWER_ROBUST_BUFFERS (diagnostic): reads past a bound buffer
    // range stay inside the buffer (no device faults while one is chased).
    if (std::getenv("FOREVERVIEWER_ROBUST_BUFFERS") != nullptr) {
        features.robustBufferAccess = can.robustBufferAccess;
        std::fprintf(stderr, "robust buffer access: %s\n", can.robustBufferAccess ? "on" : "unsupported");
    }
    features.independentBlend = can.independentBlend;
    features.shaderClipDistance = can.shaderClipDistance;
    features.textureCompressionBC = can.textureCompressionBC;
    features.imageCubeArray = can.imageCubeArray;
    features.occlusionQueryPrecise = can.occlusionQueryPrecise;
    features.shaderFloat64 = can.shaderFloat64;
    features.shaderInt16 = can.shaderInt16;
    features.shaderImageGatherExtended = can.shaderImageGatherExtended;
    features.shaderStorageImageWriteWithoutFormat = can.shaderStorageImageWriteWithoutFormat;
    features.vertexPipelineStoresAndAtomics = can.vertexPipelineStoresAndAtomics;
    features.fragmentStoresAndAtomics = can.fragmentStoresAndAtomics;
    features.sampleRateShading = can.sampleRateShading;
    features.alphaToOne = can.alphaToOne;
    features.logicOp = can.logicOp;
    features.wideLines = can.wideLines;
    features.largePoints = can.largePoints;
    features.geometryShader = can.geometryShader;
    features.inheritedQueries = can.inheritedQueries;
    features.pipelineStatisticsQuery = can.pipelineStatisticsQuery;

    required->features11.shaderDrawParameters = VK_TRUE;
    VkPhysicalDeviceVulkan12Features &enabled12 = required->features12;
    enabled12.descriptorIndexing = VK_TRUE;
    enabled12.runtimeDescriptorArray = VK_TRUE;
    enabled12.descriptorBindingPartiallyBound = VK_TRUE;
    enabled12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
    enabled12.descriptorBindingUpdateUnusedWhilePending = supported12.descriptorBindingUpdateUnusedWhilePending;
    enabled12.descriptorBindingVariableDescriptorCount = supported12.descriptorBindingVariableDescriptorCount;
    enabled12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    enabled12.drawIndirectCount = supported12.drawIndirectCount;
    enabled12.bufferDeviceAddress = supported12.bufferDeviceAddress;
    enabled12.hostQueryReset = supported12.hostQueryReset;
    enabled12.timelineSemaphore = supported12.timelineSemaphore;
    enabled12.scalarBlockLayout = supported12.scalarBlockLayout;
    enabled12.uniformBufferStandardLayout = supported12.uniformBufferStandardLayout;
    enabled12.separateDepthStencilLayouts = supported12.separateDepthStencilLayouts;
    // Texture kernels address bytes of storage buffers.
    if (!supported12.storageBuffer8BitAccess || !supported12.shaderInt8) {
        throw std::runtime_error("Vulkan 8-bit storage buffers (texture kernels) are unavailable");
    }
    enabled12.storageBuffer8BitAccess = VK_TRUE;
    enabled12.shaderInt8 = VK_TRUE;
    required->features11.storageBuffer16BitAccess = supported11.storageBuffer16BitAccess;
    enabled12.imagelessFramebuffer = VK_FALSE;
    required->rendering.dynamicRendering = VK_TRUE;
    Chain(required->features2, required->features11);
    Chain(required->features2, required->features12);
    Chain(required->features2, required->rendering);
    if (hasClipControl && supportedClip.depthClipControl) {
        required->clipControl.depthClipControl = VK_TRUE;
        Chain(required->features2, required->clipControl);
        required->deviceExtensions.push_back(VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME);
    }
    if (hasProvoking && supportedProvoking.provokingVertexLast) {
        required->provokingVertex.provokingVertexLast = VK_TRUE;
        Chain(required->features2, required->provokingVertex);
        required->deviceExtensions.push_back(VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME);
    }
    if (hasBorder && supportedBorder.customBorderColors) {
        required->borderColor.customBorderColors = VK_TRUE;
        required->borderColor.customBorderColorWithoutFormat = supportedBorder.customBorderColorWithoutFormat;
        Chain(required->features2, required->borderColor);
        required->deviceExtensions.push_back(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME);
    }
    if (hasNonSeamless && supportedNonSeamless.nonSeamlessCubeMap) {
        required->nonSeamlessCube.nonSeamlessCubeMap = VK_TRUE;
        Chain(required->features2, required->nonSeamlessCube);
        required->deviceExtensions.push_back(VK_EXT_NON_SEAMLESS_CUBE_MAP_EXTENSION_NAME);
    }
    if (std::getenv("FOREVERVIEWER_PIPELINE_STATS") != nullptr &&
        has(VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME)) {
        required->executableProperties.pipelineExecutableInfo = VK_TRUE;
        Chain(required->features2, required->executableProperties);
        required->deviceExtensions.push_back(VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME);
    }
    // The light-map bake's spot shadows test depth in primitive order.
    if (hasInterlock && supportedInterlock.fragmentShaderPixelInterlock) {
        required->interlock.fragmentShaderPixelInterlock = VK_TRUE;
        Chain(required->features2, required->interlock);
        required->deviceExtensions.push_back(VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME);
    }
    // Pipelines linked from parts compiled once each (vertex input,
    // pre-rasterization, fragment shader, fragment output), when the
    // driver links them fast.
    if (has(VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME) && has(VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME)) {
        VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT supportedLibrary{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT};
        VkPhysicalDeviceFeatures2 libraryFeatures{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        libraryFeatures.pNext = &supportedLibrary;
        vkGetPhysicalDeviceFeatures2(physical, &libraryFeatures);
        VkPhysicalDeviceGraphicsPipelineLibraryPropertiesEXT libraryProperties{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_PROPERTIES_EXT};
        VkPhysicalDeviceProperties2 properties2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        properties2.pNext = &libraryProperties;
        vkGetPhysicalDeviceProperties2(physical, &properties2);
        if (supportedLibrary.graphicsPipelineLibrary && libraryProperties.graphicsPipelineLibraryFastLinking) {
            required->pipelineLibrary.graphicsPipelineLibrary = VK_TRUE;
            Chain(required->features2, required->pipelineLibrary);
            required->deviceExtensions.push_back(VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME);
            required->deviceExtensions.push_back(VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME);
        }
    }
    // Ray queries against acceleration structures (the crowd's visibility), when the device has them.
    if (has(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && has(VK_KHR_RAY_QUERY_EXTENSION_NAME) &&
        has(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME) && supported12.bufferDeviceAddress) {
        VkPhysicalDeviceAccelerationStructureFeaturesKHR supportedStructure{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
        VkPhysicalDeviceRayQueryFeaturesKHR supportedQuery{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
        VkPhysicalDeviceFeatures2 rayFeatures{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        rayFeatures.pNext = &supportedStructure;
        supportedStructure.pNext = &supportedQuery;
        vkGetPhysicalDeviceFeatures2(physical, &rayFeatures);
        if (supportedStructure.accelerationStructure && supportedQuery.rayQuery) {
            required->accelerationStructure.accelerationStructure = VK_TRUE;
            required->rayQuery.rayQuery = VK_TRUE;
            Chain(required->features2, required->accelerationStructure);
            Chain(required->features2, required->rayQuery);
            required->deviceExtensions.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
            required->deviceExtensions.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
            required->deviceExtensions.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
        }
    }
    // Heap budgets and usage as the driver counts them (memory reports).
    if (has(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME)) required->deviceExtensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    // Lets a device loss say what faulted (the address, the vendor's codes).
    if (hasFault && supportedFault.deviceFault) {
        required->fault.deviceFault = VK_TRUE;
        Chain(required->features2, required->fault);
        required->deviceExtensions.push_back(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
    }
    return required;
}

// Makes the instance (and surface) and picks the physical device and its
// queue family; returns whether validation is on.
bool Device::CreateInstance(const DeviceOptions &options) {
    std::vector<const char *> instanceExtensions = options.instanceExtensions;
    const char *validationLayer = "VK_LAYER_KHRONOS_validation";
    // Both spellings are in use (the tools read the second one too).
    const bool validation = options.validation || std::getenv("FOREVERVIEWER_VULKAN_VALIDATION") != nullptr ||
            std::getenv("FOREVERVIEWER_VK_VALIDATION") != nullptr;
    VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    if (validation) {
        instanceExtensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        debug.pfnUserCallback = &Device::Debug;
        debug.pUserData = this;
    }
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "ForeverViewer";
    app.pEngineName = "ForeverViewer";
    // 1.3 where the loader has it (core dynamic rendering), else 1.2 with
    // the extension.
    std::uint32_t loaderVersion = VK_API_VERSION_1_0;
    vkEnumerateInstanceVersion(&loaderVersion);
    app.apiVersion = loaderVersion >= VK_API_VERSION_1_3 ? VK_API_VERSION_1_3 : VK_API_VERSION_1_2;
    apiVersion_ = app.apiVersion;
    VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instanceInfo.pApplicationInfo = &app;
    instanceInfo.enabledExtensionCount = static_cast<std::uint32_t>(instanceExtensions.size());
    instanceInfo.ppEnabledExtensionNames = instanceExtensions.data();
    if (validation) {
        instanceInfo.enabledLayerCount = 1u;
        instanceInfo.ppEnabledLayerNames = &validationLayer;
        instanceInfo.pNext = &debug;
    }
    Check(vkCreateInstance(&instanceInfo, nullptr, &instance_), "Create Vulkan instance");
    if (validation) {
        const auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance_, "vkCreateDebugUtilsMessengerEXT"));
        if (create != nullptr) create(instance_, &debug, nullptr, &messenger_);
    }
    if (options.createSurface) {
        surface_ = options.createSurface(instance_);
        if (surface_ == VK_NULL_HANDLE) throw std::runtime_error("Creating the window's Vulkan surface failed");
    }

    std::uint32_t deviceCount = 0u;
    Check(vkEnumeratePhysicalDevices(instance_, &deviceCount, nullptr), "Enumerate Vulkan devices");
    std::vector<VkPhysicalDevice> devices(deviceCount);
    Check(vkEnumeratePhysicalDevices(instance_, &deviceCount, devices.data()), "Enumerate Vulkan devices");
    std::optional<std::uint32_t> wanted = options.physicalDeviceIndex;
    if (const char *value = std::getenv("FOREVERVIEWER_VULKAN_DEVICE")) {
        wanted = static_cast<std::uint32_t>(std::atoi(value));
    }
    int bestScore = -1;
    for (std::uint32_t index = 0u; index < devices.size(); ++index) {
        if (wanted && index != *wanted) continue;
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(devices[index], &properties);
        if (properties.apiVersion < VK_API_VERSION_1_2) continue;
        const auto extensions = DeviceExtensions(devices[index]);
        if (!HasExtension(extensions, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME) &&
            (properties.apiVersion < VK_API_VERSION_1_3 || apiVersion_ < VK_API_VERSION_1_3)) continue;
        if (surface_ != VK_NULL_HANDLE && !HasExtension(extensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) continue;
        if (!HasExtension(extensions, VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME)) continue;
        std::uint32_t familyCount = 0u;
        vkGetPhysicalDeviceQueueFamilyProperties(devices[index], &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(devices[index], &familyCount, families.data());
        std::optional<std::uint32_t> family;
        for (std::uint32_t candidate = 0u; candidate < familyCount; ++candidate) {
            if (!(families[candidate].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
            if (!(families[candidate].queueFlags & VK_QUEUE_COMPUTE_BIT)) continue;
            VkBool32 presents = VK_TRUE;
            if (surface_ != VK_NULL_HANDLE) {
                Check(vkGetPhysicalDeviceSurfaceSupportKHR(devices[index], candidate, surface_, &presents),
                      "Query surface support");
            }
            if (presents) { family = candidate; break; }
        }
        if (!family) continue;
        const int score = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3
                : properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
        if (score <= bestScore) continue;
        bestScore = score;
        physical_ = devices[index];
        properties_ = properties;
        family_ = *family;
        capabilities_.timestampBits = families[*family].timestampValidBits;
    }
    if (physical_ == VK_NULL_HANDLE) {
        throw std::runtime_error("No Vulkan 1.2 device with dynamic rendering, push descriptors and a graphics queue");
    }
    // Drawing on the CPU though not asked to: said, with what the GPUs lack.
    if (properties_.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU && !wanted) {
        std::fprintf(stderr, "vulkan: no usable GPU, drawing on the CPU (%s): much slower\n", properties_.deviceName);
        for (std::uint32_t index = 0u; index < devices.size(); ++index) {
            VkPhysicalDeviceProperties properties{};
            vkGetPhysicalDeviceProperties(devices[index], &properties);
            if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) continue;
            std::fprintf(stderr, "vulkan:   %s (Vulkan %u.%u) lacks Vulkan 1.2, dynamic rendering, push "
                                 "descriptors, a swap chain or a graphics and compute queue\n",
                         properties.deviceName, VK_API_VERSION_MAJOR(properties.apiVersion),
                         VK_API_VERSION_MINOR(properties.apiVersion));
        }
    }
    return validation;
}

namespace {

// The queue family that encodes AV1, with what it needs added to `required`
// (the video extensions, synchronization2, the AV1 encode feature), or ~0u
// when the GPU or driver has none.
std::uint32_t VideoEncodeAv1Family(VkPhysicalDevice physical, bool core13, DeviceRequirements *required) {
    const auto extensions = DeviceExtensions(physical);
    for (const char *name : {VK_KHR_VIDEO_QUEUE_EXTENSION_NAME, VK_KHR_VIDEO_ENCODE_QUEUE_EXTENSION_NAME,
                             VK_KHR_VIDEO_ENCODE_AV1_EXTENSION_NAME}) {
        if (!HasExtension(extensions, name)) return ~0u;
    }
    if (!core13 && !HasExtension(extensions, VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME)) return ~0u;
    VkPhysicalDeviceVideoEncodeAV1FeaturesKHR av1{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_ENCODE_AV1_FEATURES_KHR};
    VkPhysicalDeviceSynchronization2FeaturesKHR sync2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES_KHR};
    av1.pNext = &sync2;
    VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    features.pNext = &av1;
    vkGetPhysicalDeviceFeatures2(physical, &features);
    if (!av1.videoEncodeAV1 || !sync2.synchronization2) return ~0u;
    std::uint32_t count = 0u;
    vkGetPhysicalDeviceQueueFamilyProperties2(physical, &count, nullptr);
    std::vector<VkQueueFamilyProperties2> families(count, {VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2});
    std::vector<VkQueueFamilyVideoPropertiesKHR> video(count, {VK_STRUCTURE_TYPE_QUEUE_FAMILY_VIDEO_PROPERTIES_KHR});
    for (std::uint32_t i = 0u; i < count; ++i) families[i].pNext = &video[i];
    vkGetPhysicalDeviceQueueFamilyProperties2(physical, &count, families.data());
    for (std::uint32_t i = 0u; i < count; ++i) {
        if ((families[i].queueFamilyProperties.queueFlags & VK_QUEUE_VIDEO_ENCODE_BIT_KHR) == 0u ||
            families[i].queueFamilyProperties.queueCount == 0u ||
            (video[i].videoCodecOperations & VK_VIDEO_CODEC_OPERATION_ENCODE_AV1_BIT_KHR) == 0u) {
            continue;
        }
        for (const char *name : {VK_KHR_VIDEO_QUEUE_EXTENSION_NAME, VK_KHR_VIDEO_ENCODE_QUEUE_EXTENSION_NAME,
                                 VK_KHR_VIDEO_ENCODE_AV1_EXTENSION_NAME}) {
            required->deviceExtensions.push_back(name);
        }
        if (!core13) required->deviceExtensions.push_back(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);
        required->synchronization2.synchronization2 = VK_TRUE;
        Chain(required->features2, required->synchronization2);
        required->videoEncodeAv1.videoEncodeAV1 = VK_TRUE;
        Chain(required->features2, required->videoEncodeAv1);
        return i;
    }
    return ~0u;
}

}  // namespace

Device::Device(const DeviceOptions &options) : host_(options.host) {
    bool validation = false;
    if (host_) {
        instance_ = host_->instance;
        physical_ = host_->physical;
        device_ = host_->device;
        family_ = host_->queueFamily;
        apiVersion_ = host_->apiVersion >= VK_API_VERSION_1_3 ? VK_API_VERSION_1_3 : VK_API_VERSION_1_2;
        vkGetPhysicalDeviceProperties(physical_, &properties_);
        std::uint32_t familyCount = 0u;
        vkGetPhysicalDeviceQueueFamilyProperties(physical_, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(physical_, &familyCount, families.data());
        if (family_ >= familyCount || !(families[family_].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
            throw std::runtime_error("The host's queue family has no graphics");
        }
        capabilities_.timestampBits = families[family_].timestampValidBits;
    } else {
        validation = CreateInstance(options);
    }
    vkGetPhysicalDeviceMemoryProperties(physical_, &memory_);
    capabilities_.timestampPeriodNs = properties_.limits.timestampPeriod;

    const std::unique_ptr<DeviceRequirements> required =
            Requirements(physical_, apiVersion_, surface_ != VK_NULL_HANDLE);
    const bool core13 = properties_.apiVersion >= VK_API_VERSION_1_3 && apiVersion_ >= VK_API_VERSION_1_3;
    // On a device made here: a dedicated compute family (no graphics) and
    // transfer family (neither) when there are such
    // (FOREVERVIEWER_VK_ASYNC_QUEUES=0: none), and calibrated timestamps,
    // which relate GPU timestamps to the CPU's monotonic clock (SubmitStats'
    // submit-to-done latency).
    std::uint32_t computeFamily = family_, transferFamily = family_;
    bool calibrated = false, background = false;
    if (!host_) {
        const char *async = std::getenv("FOREVERVIEWER_VK_ASYNC_QUEUES");
        if (async == nullptr || std::strcmp(async, "0") != 0) {
            std::uint32_t familyCount = 0u;
            vkGetPhysicalDeviceQueueFamilyProperties(physical_, &familyCount, nullptr);
            std::vector<VkQueueFamilyProperties> families(familyCount);
            vkGetPhysicalDeviceQueueFamilyProperties(physical_, &familyCount, families.data());
            background = families[family_].queueCount > 1u;
            for (std::uint32_t candidate = 0u; candidate < familyCount; ++candidate) {
                const VkQueueFlags flags = families[candidate].queueFlags;
                if (families[candidate].queueCount == 0u || families[candidate].timestampValidBits == 0u) continue;
                if ((flags & VK_QUEUE_COMPUTE_BIT) && !(flags & VK_QUEUE_GRAPHICS_BIT) &&
                    computeFamily == family_) {
                    computeFamily = candidate;
                }
                if ((flags & VK_QUEUE_TRANSFER_BIT) && !(flags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) &&
                    transferFamily == family_) {
                    transferFamily = candidate;
                }
            }
        }
        if (HasExtension(DeviceExtensions(physical_), VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME)) {
            const auto domainsOf = reinterpret_cast<PFN_vkGetPhysicalDeviceCalibrateableTimeDomainsEXT>(
                    vkGetInstanceProcAddr(instance_, "vkGetPhysicalDeviceCalibrateableTimeDomainsEXT"));
            std::uint32_t count = 0u;
            if (domainsOf != nullptr && domainsOf(physical_, &count, nullptr) == VK_SUCCESS) {
                std::vector<VkTimeDomainEXT> domains(count);
                domainsOf(physical_, &count, domains.data());
                calibrated = std::find(domains.begin(), domains.end(), VK_TIME_DOMAIN_DEVICE_EXT) != domains.end() &&
                        std::find(domains.begin(), domains.end(), VK_TIME_DOMAIN_CLOCK_MONOTONIC_EXT) !=
                                domains.end();
            }
            if (calibrated) required->deviceExtensions.push_back(VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME);
        }
        if (options.videoEncode) videoEncodeFamily_ = VideoEncodeAv1Family(physical_, core13, required.get());
        VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        deviceInfo.pNext = &required->features2;
        // The frames' queue first; the background queue below it.
        const std::array<float, 2> priorities{1.0f, 0.25f};
        std::array<VkDeviceQueueCreateInfo, 4> queueInfos{};
        std::uint32_t queueInfoCount = 0u;
        for (const std::uint32_t queueFamily : {family_, computeFamily, transferFamily, videoEncodeFamily_}) {
            if (queueInfoCount != 0u && queueFamily == family_) continue;
            if (queueFamily == ~0u) continue;
            bool listed = false;
            for (std::uint32_t i = 0u; i < queueInfoCount; ++i) listed |= queueInfos[i].queueFamilyIndex == queueFamily;
            if (listed) continue;
            VkDeviceQueueCreateInfo &queueInfo = queueInfos[queueInfoCount++];
            queueInfo = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
            queueInfo.queueFamilyIndex = queueFamily;
            queueInfo.queueCount = queueFamily == family_ && background ? 2u : 1u;
            queueInfo.pQueuePriorities = priorities.data();
        }
        deviceInfo.queueCreateInfoCount = queueInfoCount;
        deviceInfo.pQueueCreateInfos = queueInfos.data();
        deviceInfo.enabledExtensionCount = static_cast<std::uint32_t>(required->deviceExtensions.size());
        deviceInfo.ppEnabledExtensionNames = required->deviceExtensions.data();
        Check(vkCreateDevice(physical_, &deviceInfo, nullptr, &device_), "Create Vulkan device");
    }
    vkGetDeviceQueue(device_, family_, host_ ? host_->queueIndex : 0u, &queue_);
    for (KindQueue &kind : queues_) kind = {queue_, family_, nullptr};
    if (computeFamily != family_) {
        queues_[1] = {VK_NULL_HANDLE, computeFamily, &computeMutex_};
        vkGetDeviceQueue(device_, computeFamily, 0u, &queues_[1].queue);
    }
    if (transferFamily != family_) {
        queues_[2] = {VK_NULL_HANDLE, transferFamily, &transferMutex_};
        vkGetDeviceQueue(device_, transferFamily, 0u, &queues_[2].queue);
    }
    if (background) {
        queues_[3] = {VK_NULL_HANDLE, family_, &backgroundMutex_};
        vkGetDeviceQueue(device_, family_, 1u, &queues_[3].queue);
    }
    if (videoEncodeFamily_ != ~0u) vkGetDeviceQueue(device_, videoEncodeFamily_, 0u, &videoEncodeQueue_);
    capabilities_.timelineSemaphores = required->features12.timelineSemaphore == VK_TRUE;
    if (calibrated) {
        getCalibratedTimestamps = reinterpret_cast<PFN_vkGetCalibratedTimestampsEXT>(
                vkGetDeviceProcAddr(device_, "vkGetCalibratedTimestampsEXT"));
        capabilities_.calibratedTimestamps = getCalibratedTimestamps != nullptr;
    }

    const VkPhysicalDeviceFeatures &features = required->features2.features;
    capabilities_.depthClipControl = required->clipControl.depthClipControl == VK_TRUE;
    capabilities_.provokingVertexLast = required->provokingVertex.provokingVertexLast == VK_TRUE;
    capabilities_.customBorderColors = required->borderColor.customBorderColors == VK_TRUE;
    capabilities_.nonSeamlessCubeMaps = required->nonSeamlessCube.nonSeamlessCubeMap == VK_TRUE;
    deviceFault_ = required->fault.deviceFault == VK_TRUE;
    capabilities_.fragmentShaderPixelInterlock = required->interlock.fragmentShaderPixelInterlock == VK_TRUE;
    capabilities_.pipelineLibrary = required->pipelineLibrary.graphicsPipelineLibrary == VK_TRUE;
    capabilities_.inheritedQueries = features.inheritedQueries == VK_TRUE;
    capabilities_.pipelineStatisticsQuery = features.pipelineStatisticsQuery == VK_TRUE;
    capabilities_.byteStorage = required->features12.storageBuffer8BitAccess && required->features12.shaderInt8;
    capabilities_.memoryBudget = required->HasExtension(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    capabilities_.samplerAnisotropy = features.samplerAnisotropy == VK_TRUE;
    capabilities_.maxAnisotropy = properties_.limits.maxSamplerAnisotropy;
    capabilities_.maxStorageBufferRange = properties_.limits.maxStorageBufferRange;
    capabilities_.maxImageDimension2D = properties_.limits.maxImageDimension2D;
    capabilities_.fillModeNonSolid = features.fillModeNonSolid == VK_TRUE;
    capabilities_.depthBiasClamp = features.depthBiasClamp == VK_TRUE;
    capabilities_.multiDrawIndirect = features.multiDrawIndirect == VK_TRUE;
    {
        VkPhysicalDeviceSubgroupProperties subgroup{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
        VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        properties.pNext = &subgroup;
        vkGetPhysicalDeviceProperties2(physical_, &properties);
        capabilities_.fragmentSubgroupBallot = (subgroup.supportedStages & VK_SHADER_STAGE_FRAGMENT_BIT) != 0u &&
                (subgroup.supportedOperations & VK_SUBGROUP_FEATURE_BASIC_BIT) != 0u &&
                (subgroup.supportedOperations & VK_SUBGROUP_FEATURE_BALLOT_BIT) != 0u;
        constexpr std::uint32_t VendorAmd = 0x1002u;
        capabilities_.uniformFragmentRecords =
                capabilities_.fragmentSubgroupBallot && properties.properties.vendorID == VendorAmd;
        capabilities_.costlyEmptyIndirectDraws = properties.properties.vendorID == VendorAmd;
    }
    capabilities_.drawIndirectCount = required->features12.drawIndirectCount == VK_TRUE;
    capabilities_.residentCountedDraws = capabilities_.drawIndirectCount &&
            properties_.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU;
    capabilities_.pipelineExecutableInfo = required->executableProperties.pipelineExecutableInfo == VK_TRUE;
    // (FOREVERVIEWER_NO_DEVICE_ADDRESS=1: as a device without them, e.g. the
    // web's, for comparisons.)
    capabilities_.bufferDeviceAddress = required->features12.bufferDeviceAddress == VK_TRUE &&
            std::getenv("FOREVERVIEWER_NO_DEVICE_ADDRESS") == nullptr;
    capabilities_.rayQuery = capabilities_.bufferDeviceAddress && required->rayQuery.rayQuery == VK_TRUE &&
            required->accelerationStructure.accelerationStructure == VK_TRUE;
    capabilities_.textureCompressionBC = features.textureCompressionBC == VK_TRUE;
    capabilities_.shaderFloat64 = features.shaderFloat64 == VK_TRUE && !options.noFloat64 &&
            std::getenv("FOREVERVIEWER_NO_FLOAT64") == nullptr;
    capabilities_.externalMemoryFd = required->HasExtension(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
    capabilities_.externalSemaphoreFd = required->HasExtension(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
    capabilities_.externalMemoryWin32 = required->HasExtension("VK_KHR_external_memory_win32");
    capabilities_.externalSemaphoreWin32 = required->HasExtension("VK_KHR_external_semaphore_win32");
    VkPhysicalDeviceDescriptorIndexingProperties indexing{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES};
    VkPhysicalDeviceIDProperties ids{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    indexing.pNext = &ids;
    VkPhysicalDeviceProperties2 properties2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    properties2.pNext = &indexing;
    vkGetPhysicalDeviceProperties2(physical_, &properties2);
    capabilities_.maxTextureTableSize = std::min<std::uint32_t>(
            {indexing.maxDescriptorSetUpdateAfterBindSampledImages,
             indexing.maxPerStageDescriptorUpdateAfterBindSampledImages,
             indexing.maxDescriptorSetUpdateAfterBindSamplers, 65536u});
    std::copy(std::begin(ids.deviceUUID), std::end(ids.deviceUUID), capabilities_.deviceUuid.begin());
    std::copy(std::begin(ids.driverUUID), std::end(ids.driverUUID), capabilities_.driverUuid.begin());
    std::copy(std::begin(ids.deviceLUID), std::end(ids.deviceLUID), capabilities_.deviceLuid.begin());
    capabilities_.deviceLuidValid = ids.deviceLUIDValid == VK_TRUE;

    const char *rendering = core13 ? "vkCmdBeginRendering" : "vkCmdBeginRenderingKHR";
    const char *renderingEnd = core13 ? "vkCmdEndRendering" : "vkCmdEndRenderingKHR";
    cmdBeginRendering = reinterpret_cast<PFN_vkCmdBeginRenderingKHR>(vkGetDeviceProcAddr(device_, rendering));
    cmdEndRendering = reinterpret_cast<PFN_vkCmdEndRenderingKHR>(vkGetDeviceProcAddr(device_, renderingEnd));
    cmdPushDescriptorSet = reinterpret_cast<PFN_vkCmdPushDescriptorSetKHR>(
            vkGetDeviceProcAddr(device_, "vkCmdPushDescriptorSetKHR"));
    if (validation) {
        setObjectName = reinterpret_cast<PFN_vkSetDebugUtilsObjectNameEXT>(
                vkGetInstanceProcAddr(instance_, "vkSetDebugUtilsObjectNameEXT"));
    }

    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool.queueFamilyIndex = family_;
    Check(vkCreateCommandPool(device_, &pool, nullptr, &immediatePool_), "Create immediate command pool");
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    Check(vkCreateFence(device_, &fence, nullptr, &immediateFence_), "Create immediate fence");
    if (const char *value = std::getenv("FOREVERVIEWER_VULKAN_LOSE_DEVICE")) {
        loseAtSubmit_ = std::strtoull(value, nullptr, 10);
    }
}

Device::~Device() {
    if (host_) {
        // The host's device and instance stay; only what was made here goes.
        LockQueue();
        vkQueueWaitIdle(queue_);
        UnlockQueue();
        vkDestroyFence(device_, immediateFence_, nullptr);
        vkDestroyCommandPool(device_, immediatePool_, nullptr);
        return;
    }
    if (device_ != VK_NULL_HANDLE) {
        FlushBatch();
        vkDeviceWaitIdle(device_);
        vkDestroyFence(device_, immediateFence_, nullptr);
        vkDestroyCommandPool(device_, immediatePool_, nullptr);
        vkDestroyDevice(device_, nullptr);
    }
    if (surface_ != VK_NULL_HANDLE) vkDestroySurfaceKHR(instance_, surface_, nullptr);
    if (messenger_ != VK_NULL_HANDLE) {
        const auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT"));
        if (destroy != nullptr) destroy(instance_, messenger_, nullptr);
    }
    if (instance_ != VK_NULL_HANDLE) vkDestroyInstance(instance_, nullptr);
}

std::uint32_t Device::MemoryType(std::uint32_t allowed, VkMemoryPropertyFlags required,
                                 VkMemoryPropertyFlags preferred) const {
    std::optional<std::uint32_t> fallback;
    for (std::uint32_t index = 0u; index < memory_.memoryTypeCount; ++index) {
        if (!(allowed & (1u << index))) continue;
        const VkMemoryPropertyFlags flags = memory_.memoryTypes[index].propertyFlags;
        if ((flags & required) != required) continue;
        if ((flags & preferred) == preferred) return index;
        if (!fallback) fallback = index;
    }
    if (!fallback) throw std::runtime_error("No Vulkan memory type fits");
    return *fallback;
}

bool Device::FormatSupports(VkFormat format, VkFormatFeatureFlags wanted) const {
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(physical_, format, &properties);
    return (properties.optimalTilingFeatures & wanted) == wanted;
}

void Device::LockQueue() {
    queueMutex_.lock();
    if (host_ && host_->lockQueue) host_->lockQueue();
}

void Device::UnlockQueue() {
    if (host_ && host_->unlockQueue) host_->unlockQueue();
    queueMutex_.unlock();
}

bool Device::InjectLoss() {
    if (loseAtSubmit_ == 0u || submits_.fetch_add(1u) + 1u < loseAtSubmit_) return false;
    // FOREVERVIEWER_VULKAN_LOSE_DEVICE_ONCE: only the first device to get
    // there in the process is lost (the one made again keeps working).
    static std::atomic<bool> lostOnce{false};
    static const bool once = std::getenv("FOREVERVIEWER_VULKAN_LOSE_DEVICE_ONCE") != nullptr;
    if (once && lostOnce.exchange(true)) {
        loseAtSubmit_ = 0u;
        return false;
    }
    // A simulated loss: the device keeps working, so let the work in flight
    // finish before everything after this is skipped.
    WaitIdle();
    deviceFault_ = false;  // the driver has no fault to report
    Observe(VK_ERROR_DEVICE_LOST);
    return true;
}

VkResult Device::Submit(const VkSubmitInfo &submit, VkFence fence) {
    if (lost_.load() || InjectLoss()) return VK_ERROR_DEVICE_LOST;
    // Work recorded into the load batch runs first.
    if (BatchOpen()) FlushBatch();
    LockQueue();
    const VkResult result = vkQueueSubmit(queue_, 1u, &submit, fence);
    UnlockQueue();
    return Observe(result);
}

VkResult Device::SubmitVideoEncode(const VkSubmitInfo &submit, VkFence fence) {
    if (videoEncodeQueue_ == VK_NULL_HANDLE) return VK_ERROR_FEATURE_NOT_PRESENT;
    if (lost_.load()) return VK_ERROR_DEVICE_LOST;
    std::unique_lock<std::mutex> lock(videoEncodeMutex_);
    const VkResult result = vkQueueSubmit(videoEncodeQueue_, 1u, &submit, fence);
    lock.unlock();
    return Observe(result);
}

VkResult Device::Submit(QueueKind kind, const VkSubmitInfo &submit, VkFence fence) {
    const KindQueue &queue = queues_[static_cast<std::size_t>(kind)];
    if (queue.mutex == nullptr) return Submit(submit, fence);
    if (lost_.load() || InjectLoss()) return VK_ERROR_DEVICE_LOST;
    // Load-batch work has run before other queues use what it made.
    if (BatchOpen()) FlushBatch();
    std::unique_lock<std::mutex> lock(*queue.mutex);
    const VkResult result = vkQueueSubmit(queue.queue, 1u, &submit, fence);
    lock.unlock();
    return Observe(result);
}

VkResult Device::Submit(QueueKind kind, VkCommandBuffer commands, VkSemaphore signal, std::uint64_t value,
                        VkFence fence) {
    VkTimelineSemaphoreSubmitInfo values{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    values.signalSemaphoreValueCount = 1u;
    values.pSignalSemaphoreValues = &value;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.pNext = &values;
    submit.commandBufferCount = 1u;
    submit.pCommandBuffers = &commands;
    submit.signalSemaphoreCount = signal != VK_NULL_HANDLE ? 1u : 0u;
    submit.pSignalSemaphores = &signal;
    if (signal == VK_NULL_HANDLE) submit.pNext = nullptr;
    return Submit(kind, submit, fence);
}

VkSemaphore Device::CreateTimeline(std::uint64_t initial) {
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    type.initialValue = initial;
    VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    info.pNext = &type;
    VkSemaphore semaphore = VK_NULL_HANDLE;
    Check(vkCreateSemaphore(device_, &info, nullptr, &semaphore), "Create timeline semaphore");
    return semaphore;
}

void Device::WaitTimeline(VkSemaphore semaphore, std::uint64_t value) {
    VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wait.semaphoreCount = 1u;
    wait.pSemaphores = &semaphore;
    wait.pValues = &value;
    Check(Observe(vkWaitSemaphores(device_, &wait, UINT64_MAX)), "Wait for timeline semaphore");
}

VkResult Device::Present(const VkPresentInfoKHR &present) {
    if (lost_.load()) return VK_ERROR_DEVICE_LOST;
    LockQueue();
    const VkResult result = vkQueuePresentKHR(queue_, &present);
    UnlockQueue();
    return Observe(result);
}

void Device::WaitIdle() {
    FlushBatch();
    LockQueue();
    std::lock_guard<std::mutex> computeLock(computeMutex_);
    std::lock_guard<std::mutex> transferLock(transferMutex_);
    std::lock_guard<std::mutex> backgroundLock(backgroundMutex_);
    // A host's device runs the host's work too: wait for this queue only.
    const VkResult result = host_ ? vkQueueWaitIdle(queue_) : vkDeviceWaitIdle(device_);
    UnlockQueue();
    Observe(result);
}

VkResult Device::Observe(VkResult result) {
    if (result != VK_ERROR_DEVICE_LOST || lost_.exchange(true)) return result;
    std::fprintf(stderr, "vulkan: the device was lost (%s)\n", properties_.deviceName);
    const auto getFault = deviceFault_ ? reinterpret_cast<PFN_vkGetDeviceFaultInfoEXT>(
            vkGetDeviceProcAddr(device_, "vkGetDeviceFaultInfoEXT")) : nullptr;
    if (getFault == nullptr) return result;
    VkDeviceFaultCountsEXT counts{VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
    if (getFault(device_, &counts, nullptr) != VK_SUCCESS) return result;
    std::vector<VkDeviceFaultAddressInfoEXT> addresses(counts.addressInfoCount);
    std::vector<VkDeviceFaultVendorInfoEXT> vendor(counts.vendorInfoCount);
    VkDeviceFaultInfoEXT info{VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT};
    info.pAddressInfos = addresses.data();
    info.pVendorInfos = vendor.data();
    counts.vendorBinarySize = 0u;
    const VkResult got = getFault(device_, &counts, &info);
    if (got != VK_SUCCESS && got != VK_INCOMPLETE) return result;
    std::fprintf(stderr, "vulkan: device fault: %s\n", info.description);
    for (std::uint32_t i = 0u; i < counts.addressInfoCount; ++i) {
        std::fprintf(stderr, "vulkan:   address type %d at 0x%llx (precision 0x%llx)\n",
                     static_cast<int>(addresses[i].addressType),
                     static_cast<unsigned long long>(addresses[i].reportedAddress),
                     static_cast<unsigned long long>(addresses[i].addressPrecision));
    }
    for (std::uint32_t i = 0u; i < counts.vendorInfoCount; ++i) {
        std::fprintf(stderr, "vulkan:   vendor fault %s: code 0x%llx data 0x%llx\n", vendor[i].description,
                     static_cast<unsigned long long>(vendor[i].vendorFaultCode),
                     static_cast<unsigned long long>(vendor[i].vendorFaultData));
    }
    return result;
}

void Device::OpenBatchLocked() {
    if (batch_.load() != VK_NULL_HANDLE) return;
    VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocate.commandPool = immediatePool_;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1u;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    Check(vkAllocateCommandBuffers(device_, &allocate, &commands), "Allocate immediate commands");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    Check(vkBeginCommandBuffer(commands, &begin), "Begin immediate commands");
    batch_.store(commands);
}

bool Device::SubmitBatchLocked(VkCommandBuffer commands, bool throwOnLoss) {
    const auto start = std::chrono::steady_clock::now();
    // Buffer copies in the batch become visible to everything after it.
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0u, 1u,
                         &barrier, 0u, nullptr, 0u, nullptr);
    VkResult submitted = vkEndCommandBuffer(commands);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1u;
    submit.pCommandBuffers = &commands;
    if (submitted == VK_SUCCESS) submitted = lost_.load() ? VK_ERROR_DEVICE_LOST : vkResetFences(device_, 1u, &immediateFence_);
    if (submitted == VK_SUCCESS) {
        // The queue directly: Submit would flush this batch again.
        LockQueue();
        submitted = vkQueueSubmit(queue_, 1u, &submit, immediateFence_);
        UnlockQueue();
        submitted = Observe(submitted);
    }
    const VkResult waited = submitted == VK_SUCCESS
            ? Observe(vkWaitForFences(device_, 1u, &immediateFence_, VK_TRUE, UINT64_MAX)) : submitted;
    vkFreeCommandBuffers(device_, immediatePool_, 1u, &commands);
    batchKeep_.clear();
    immediateSubmits_.fetch_add(1u);
    immediateNs_.fetch_add(static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - start).count()));
    if (waited == VK_SUCCESS) return true;
    // A lost device drops the batch: flushes on teardown must not throw.
    if (lost_.load()) {
        if (!throwOnLoss) return false;
        throw DeviceLost("Immediate commands: the Vulkan device was lost");
    }
    Check(waited, "Run immediate commands");
    return false;
}

void Device::Batch(const std::function<void(VkCommandBuffer)> &record, std::shared_ptr<void> keep) {
    std::lock_guard<std::mutex> lock(immediateMutex_);
    OpenBatchLocked();
    record(batch_.load());
    if (keep && (batchKeep_.empty() || batchKeep_.back() != keep)) batchKeep_.push_back(std::move(keep));
}

void Device::Keep(std::shared_ptr<void> keep) {
    std::lock_guard<std::mutex> lock(immediateMutex_);
    if (batch_.load() != VK_NULL_HANDLE && keep) batchKeep_.push_back(std::move(keep));
}

void Device::FlushBatch() {
    std::lock_guard<std::mutex> lock(immediateMutex_);
    const VkCommandBuffer commands = batch_.exchange(VK_NULL_HANDLE);
    if (commands != VK_NULL_HANDLE) SubmitBatchLocked(commands, false);
}

void Device::Immediate(const std::function<void(VkCommandBuffer)> &record) {
    // Recorded after the open batch's commands, in the same submission.
    std::lock_guard<std::mutex> lock(immediateMutex_);
    if (lost_.load()) throw DeviceLost("Immediate commands: the Vulkan device was lost");
    OpenBatchLocked();
    const VkCommandBuffer commands = batch_.exchange(VK_NULL_HANDLE);
    record(commands);
    SubmitBatchLocked(commands, true);
}

}  // namespace foreverviewer::vk
