#include "app/vk/video_encoder.h"

#include "app/vk/device.h"
#include "app/vk/gpu.h"
#include "app/vk/kernels.h"
#include "app/vk/resources.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace foreverviewer::vk {
namespace {

constexpr std::uint32_t kSlots = 4u;      // frames in flight
constexpr std::uint32_t kDpbSlots = 2u;   // the frame encoded, the one it predicts from
constexpr std::uint32_t kOrderHintBits = 7u;

// RGBA (or BGRA) bytes, rows bottom up, to NV12 top down: BT.709, limited
// range, chroma the average of each 2x2 block (as the CPU path).
constexpr const char *kToNv12 = R"(
layout(local_size_x = 64) in;
layout(push_constant) uniform Push { uint width; uint height; uint bgra; } p;
uint Luma(uint r, uint g, uint b) { return (47u * r + 157u * g + 16u * b + 4096u + 128u) >> 8u; }
void main() {
    uint halfWidth = p.width >> 1u, halfHeight = p.height >> 1u;
    uint id = LinearId();
    if (id >= halfWidth * halfHeight) return;
    uint bx = id % halfWidth, by = id / halfWidth;
    uint sumR = 0u, sumG = 0u, sumB = 0u;
    for (uint dy = 0u; dy < 2u; ++dy) {
        for (uint dx = 0u; dx < 2u; ++dx) {
            uint x = bx * 2u + dx, y = by * 2u + dy;
            uint at = ((p.height - 1u - y) * p.width + x) * 4u;
            uint c0 = Src(at), c1 = Src(at + 1u), c2 = Src(at + 2u);
            uint r = p.bgra != 0u ? c2 : c0, g = c1, b = p.bgra != 0u ? c0 : c2;
            Dst(y * p.width + x, Luma(r, g, b));
            sumR += r; sumG += g; sumB += b;
        }
    }
    int r = int(sumR / 4u), g = int(sumG / 4u), b = int(sumB / 4u);
    uint u = uint((-26 * r - 87 * g + 112 * b + 32768 + 128) >> 8);
    uint v = uint((112 * r - 102 * g - 10 * b + 32768 + 128) >> 8);
    uint uv = p.width * p.height + (by * halfWidth + bx) * 2u;
    Dst(uv, u);
    Dst(uv + 1u, v);
}
)";

std::uint32_t AlignUp(std::uint32_t value, std::uint32_t alignment) {
    return alignment <= 1u ? value : (value + alignment - 1u) / alignment * alignment;
}

// The smallest AV1 level (seq_level_idx) for the picture size and rate.
StdVideoAV1Level LevelFor(std::uint32_t width, std::uint32_t height, std::uint32_t framesPerSecond) {
    struct Level { StdVideoAV1Level level; std::uint64_t pictureSize, sampleRate; std::uint32_t maxWidth, maxHeight; };
    static constexpr Level kLevels[] = {
            {STD_VIDEO_AV1_LEVEL_2_0, 147456u, 4423680u, 2048u, 1152u},
            {STD_VIDEO_AV1_LEVEL_2_1, 278784u, 8363520u, 2816u, 1584u},
            {STD_VIDEO_AV1_LEVEL_3_0, 665856u, 19975680u, 4352u, 2448u},
            {STD_VIDEO_AV1_LEVEL_3_1, 1065024u, 31950720u, 5504u, 3096u},
            {STD_VIDEO_AV1_LEVEL_4_0, 2359296u, 70778880u, 6144u, 3456u},
            {STD_VIDEO_AV1_LEVEL_4_1, 2359296u, 141557760u, 6144u, 3456u},
            {STD_VIDEO_AV1_LEVEL_5_0, 8912896u, 267386880u, 8192u, 4352u},
            {STD_VIDEO_AV1_LEVEL_5_1, 8912896u, 534773760u, 8192u, 4352u},
            {STD_VIDEO_AV1_LEVEL_5_2, 8912896u, 1069547520u, 8192u, 4352u},
            {STD_VIDEO_AV1_LEVEL_6_0, 35651584u, 1069547520u, 16384u, 8704u},
            {STD_VIDEO_AV1_LEVEL_6_1, 35651584u, 2139095040u, 16384u, 8704u},
            {STD_VIDEO_AV1_LEVEL_6_2, 35651584u, 4278190080u, 16384u, 8704u},
    };
    const std::uint64_t size = static_cast<std::uint64_t>(width) * height;
    for (const Level &level : kLevels) {
        if (size <= level.pictureSize && size * framesPerSecond <= level.sampleRate && width <= level.maxWidth &&
            height <= level.maxHeight) {
            return level.level;
        }
    }
    return STD_VIDEO_AV1_LEVEL_6_3;
}

std::uint8_t BitsFor(std::uint32_t valueMinus1) {
    std::uint8_t bits = 1u;
    while ((valueMinus1 >> bits) != 0u) ++bits;
    return bits;
}

}  // namespace

// The video functions (an extension's, so looked up) and the encode
// profile, whose structs everything video points at (kept at one address).
struct VideoEncoder::Functions {
    PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR capabilities = nullptr;
    PFN_vkGetPhysicalDeviceVideoFormatPropertiesKHR formats = nullptr;
    PFN_vkCreateVideoSessionKHR createSession = nullptr;
    PFN_vkDestroyVideoSessionKHR destroySession = nullptr;
    PFN_vkGetVideoSessionMemoryRequirementsKHR sessionMemory = nullptr;
    PFN_vkBindVideoSessionMemoryKHR bindSessionMemory = nullptr;
    PFN_vkCreateVideoSessionParametersKHR createParameters = nullptr;
    PFN_vkDestroyVideoSessionParametersKHR destroyParameters = nullptr;
    PFN_vkGetEncodedVideoSessionParametersKHR encodedParameters = nullptr;
    PFN_vkCmdBeginVideoCodingKHR beginCoding = nullptr;
    PFN_vkCmdEndVideoCodingKHR endCoding = nullptr;
    PFN_vkCmdControlVideoCodingKHR controlCoding = nullptr;
    PFN_vkCmdEncodeVideoKHR encode = nullptr;
    PFN_vkCmdPipelineBarrier2KHR barrier2 = nullptr;

    VkVideoEncodeAV1ProfileInfoKHR av1{VK_STRUCTURE_TYPE_VIDEO_ENCODE_AV1_PROFILE_INFO_KHR};
    VkVideoEncodeUsageInfoKHR usage{VK_STRUCTURE_TYPE_VIDEO_ENCODE_USAGE_INFO_KHR};
    VkVideoProfileInfoKHR profile{VK_STRUCTURE_TYPE_VIDEO_PROFILE_INFO_KHR};
    VkVideoProfileListInfoKHR profiles{VK_STRUCTURE_TYPE_VIDEO_PROFILE_LIST_INFO_KHR};

    VkVideoEncodeAV1CapabilitiesKHR av1Capabilities{VK_STRUCTURE_TYPE_VIDEO_ENCODE_AV1_CAPABILITIES_KHR};
    VkVideoEncodeCapabilitiesKHR encodeCapabilities{VK_STRUCTURE_TYPE_VIDEO_ENCODE_CAPABILITIES_KHR};
    VkVideoCapabilitiesKHR videoCapabilities{VK_STRUCTURE_TYPE_VIDEO_CAPABILITIES_KHR};

    explicit Functions(Device &device) {
        const VkInstance instance = device.Instance();
        const VkDevice handle = device.Handle();
        capabilities = reinterpret_cast<PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR>(
                vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceVideoCapabilitiesKHR"));
        formats = reinterpret_cast<PFN_vkGetPhysicalDeviceVideoFormatPropertiesKHR>(
                vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceVideoFormatPropertiesKHR"));
        const auto get = [handle](const char *name) { return vkGetDeviceProcAddr(handle, name); };
        createSession = reinterpret_cast<PFN_vkCreateVideoSessionKHR>(get("vkCreateVideoSessionKHR"));
        destroySession = reinterpret_cast<PFN_vkDestroyVideoSessionKHR>(get("vkDestroyVideoSessionKHR"));
        sessionMemory = reinterpret_cast<PFN_vkGetVideoSessionMemoryRequirementsKHR>(
                get("vkGetVideoSessionMemoryRequirementsKHR"));
        bindSessionMemory = reinterpret_cast<PFN_vkBindVideoSessionMemoryKHR>(get("vkBindVideoSessionMemoryKHR"));
        createParameters = reinterpret_cast<PFN_vkCreateVideoSessionParametersKHR>(
                get("vkCreateVideoSessionParametersKHR"));
        destroyParameters = reinterpret_cast<PFN_vkDestroyVideoSessionParametersKHR>(
                get("vkDestroyVideoSessionParametersKHR"));
        encodedParameters = reinterpret_cast<PFN_vkGetEncodedVideoSessionParametersKHR>(
                get("vkGetEncodedVideoSessionParametersKHR"));
        beginCoding = reinterpret_cast<PFN_vkCmdBeginVideoCodingKHR>(get("vkCmdBeginVideoCodingKHR"));
        endCoding = reinterpret_cast<PFN_vkCmdEndVideoCodingKHR>(get("vkCmdEndVideoCodingKHR"));
        controlCoding = reinterpret_cast<PFN_vkCmdControlVideoCodingKHR>(get("vkCmdControlVideoCodingKHR"));
        encode = reinterpret_cast<PFN_vkCmdEncodeVideoKHR>(get("vkCmdEncodeVideoKHR"));
        barrier2 = reinterpret_cast<PFN_vkCmdPipelineBarrier2KHR>(get("vkCmdPipelineBarrier2"));
        if (barrier2 == nullptr) barrier2 = reinterpret_cast<PFN_vkCmdPipelineBarrier2KHR>(get("vkCmdPipelineBarrier2KHR"));

        av1.stdProfile = STD_VIDEO_AV1_PROFILE_MAIN;
        usage.videoUsageHints = VK_VIDEO_ENCODE_USAGE_RECORDING_BIT_KHR;
        usage.videoContentHints = VK_VIDEO_ENCODE_CONTENT_RENDERED_BIT_KHR;
        usage.tuningMode = VK_VIDEO_ENCODE_TUNING_MODE_HIGH_QUALITY_KHR;
        usage.pNext = &av1;
        profile.pNext = &usage;
        profile.videoCodecOperation = VK_VIDEO_CODEC_OPERATION_ENCODE_AV1_BIT_KHR;
        profile.chromaSubsampling = VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR;
        profile.lumaBitDepth = VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR;
        profile.chromaBitDepth = VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR;
        profiles.profileCount = 1u;
        profiles.pProfiles = &profile;
        encodeCapabilities.pNext = &av1Capabilities;
        videoCapabilities.pNext = &encodeCapabilities;
    }

    bool Complete() const {
        return capabilities && formats && createSession && destroySession && sessionMemory && bindSessionMemory &&
               createParameters && destroyParameters && encodedParameters && beginCoding && endCoding &&
               controlCoding && encode && barrier2;
    }

    VkResult QueryCapabilities(VkPhysicalDevice physical) {
        return capabilities(physical, &profile, &videoCapabilities);
    }

    // The first format the encoder takes for `usage` (2-plane 4:2:0 first).
    bool Format(VkPhysicalDevice physical, VkImageUsageFlags usageFlags, VkVideoFormatPropertiesKHR *out) {
        VkPhysicalDeviceVideoFormatInfoKHR info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_FORMAT_INFO_KHR};
        info.pNext = &profiles;
        info.imageUsage = usageFlags;
        std::uint32_t count = 0u;
        if (formats(physical, &info, &count, nullptr) != VK_SUCCESS || count == 0u) return false;
        std::vector<VkVideoFormatPropertiesKHR> list(count, {VK_STRUCTURE_TYPE_VIDEO_FORMAT_PROPERTIES_KHR});
        if (formats(physical, &info, &count, list.data()) != VK_SUCCESS) return false;
        for (const VkVideoFormatPropertiesKHR &format : list) {
            if (format.format == VK_FORMAT_G8_B8R8_2PLANE_420_UNORM) {
                *out = format;
                return true;
            }
        }
        return false;
    }
};

struct VideoEncoder::Slot {
    VkImage picture = VK_NULL_HANDLE;
    VkDeviceMemory pictureMemory = VK_NULL_HANDLE;
    VkImageView pictureView = VK_NULL_HANDLE;
    VkBuffer bitstream = VK_NULL_HANDLE;
    VkDeviceMemory bitstreamMemory = VK_NULL_HANDLE;
    const std::uint8_t *mapped = nullptr;
    bool coherent = false;
    VkCommandBuffer convert = VK_NULL_HANDLE;
    VkCommandBuffer encode = VK_NULL_HANDLE;
    VkSemaphore converted = VK_NULL_HANDLE;
    VkFence encoded = VK_NULL_HANDLE;
    std::uint32_t index = 0u;
    bool busy = false;
    bool key = false;
    std::uint64_t frame = 0u;
};

std::string VideoEncoder::Unsupported(Device &device, const Settings &settings) {
    if (!device.HasVideoEncodeAv1()) return "the GPU or its driver has no AV1 video encoder";
    if (settings.width == 0u || settings.height == 0u || settings.width % 2u != 0u || settings.height % 2u != 0u) {
        return "the video size must be even";
    }
    Functions fn(device);
    if (!fn.Complete()) return "the driver lacks video encode functions";
    if (fn.QueryCapabilities(device.Physical()) != VK_SUCCESS) return "the GPU does not encode this AV1 profile";
    const VkVideoCapabilitiesKHR &video = fn.videoCapabilities;
    const VkVideoEncodeCapabilitiesKHR &encode = fn.encodeCapabilities;
    const VkVideoEncodeAV1CapabilitiesKHR &av1 = fn.av1Capabilities;
    if (settings.width < video.minCodedExtent.width || settings.height < video.minCodedExtent.height ||
        settings.width > video.maxCodedExtent.width || settings.height > video.maxCodedExtent.height) {
        return "the GPU does not encode this video size";
    }
    const VkExtent2D alignment = av1.codedPictureAlignment;
    if ((alignment.width > 1u && settings.width % alignment.width != 0u) ||
        (alignment.height > 1u && settings.height % alignment.height != 0u)) {
        return "the GPU encodes only sizes in multiples of " + std::to_string(alignment.width) + "x" +
               std::to_string(alignment.height);
    }
    if (video.maxDpbSlots < kDpbSlots || video.maxActiveReferencePictures < 1u || av1.maxSingleReferenceCount < 1u ||
        (av1.singleReferenceNameMask & 1u) == 0u) {
        return "the GPU's AV1 encoder cannot predict from the frame before";
    }
    if ((encode.rateControlModes & VK_VIDEO_ENCODE_RATE_CONTROL_MODE_DISABLED_BIT_KHR) == 0u) {
        return "the GPU's AV1 encoder has no constant quality mode";
    }
    const VkVideoEncodeFeedbackFlagsKHR feedback = VK_VIDEO_ENCODE_FEEDBACK_BITSTREAM_BUFFER_OFFSET_BIT_KHR |
                                                   VK_VIDEO_ENCODE_FEEDBACK_BITSTREAM_BYTES_WRITTEN_BIT_KHR;
    if ((encode.supportedEncodeFeedbackFlags & feedback) != feedback) return "the GPU's encoder reports no sizes";
    VkVideoFormatPropertiesKHR format{VK_STRUCTURE_TYPE_VIDEO_FORMAT_PROPERTIES_KHR};
    if (!fn.Format(device.Physical(), VK_IMAGE_USAGE_VIDEO_ENCODE_SRC_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                   &format)) {
        return "the GPU's encoder takes no 4:2:0 picture it can be given";
    }
    if (!fn.Format(device.Physical(), VK_IMAGE_USAGE_VIDEO_ENCODE_DPB_BIT_KHR, &format)) {
        return "the GPU's encoder has no 4:2:0 reference pictures";
    }
    return {};
}

VideoEncoder::VideoEncoder(Device &device, Gpu &gpu, const Settings &settings)
    : device_(device), settings_(settings) {
    const std::string why = Unsupported(device, settings);
    if (!why.empty()) throw std::runtime_error(why);
    try {
        Create(gpu);
    } catch (...) {
        Destroy();
        throw;
    }
}

VideoEncoder::~VideoEncoder() {
    try {
        Finish();
    } catch (...) {
    }
    Destroy();
}

void VideoEncoder::Create(Gpu &gpu) {
    gpu_ = &gpu;
    const VkDevice device = device_.Handle();
    fn_ = std::make_unique<Functions>(device_);
    Check(fn_->QueryCapabilities(device_.Physical()), "Read the AV1 encoder's capabilities");
    const VkVideoCapabilitiesKHR &video = fn_->videoCapabilities;
    const VkVideoEncodeCapabilitiesKHR &encodeCaps = fn_->encodeCapabilities;
    coded_ = {settings_.width, settings_.height};
    // (images cover whole access units; the picture is the coded extent)
    const VkExtent2D imageExtent = {AlignUp(coded_.width, video.pictureAccessGranularity.width),
                                    AlignUp(coded_.height, video.pictureAccessGranularity.height)};
    // The best quality level the encoder has (higher levels spend more time).
    qualityLevel_ = encodeCaps.maxQualityLevels > 0u ? encodeCaps.maxQualityLevels - 1u : 0u;
    if (const char *level = std::getenv("FOREVERVIEWER_VIDEO_QUALITY_LEVEL")) {
        qualityLevel_ = std::min<std::uint32_t>(static_cast<std::uint32_t>(std::atoi(level)), qualityLevel_);
    }
    settings_.qIndex = std::clamp(settings_.qIndex, fn_->av1Capabilities.minQIndex, fn_->av1Capabilities.maxQIndex);

    VkVideoFormatPropertiesKHR pictureFormat{VK_STRUCTURE_TYPE_VIDEO_FORMAT_PROPERTIES_KHR};
    VkVideoFormatPropertiesKHR dpbFormat{VK_STRUCTURE_TYPE_VIDEO_FORMAT_PROPERTIES_KHR};
    fn_->Format(device_.Physical(), VK_IMAGE_USAGE_VIDEO_ENCODE_SRC_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                &pictureFormat);
    fn_->Format(device_.Physical(), VK_IMAGE_USAGE_VIDEO_ENCODE_DPB_BIT_KHR, &dpbFormat);
    pictureFormat_ = pictureFormat.format;
    dpbFormat_ = dpbFormat.format;

    // the session and its memory
    VkVideoSessionCreateInfoKHR sessionInfo{VK_STRUCTURE_TYPE_VIDEO_SESSION_CREATE_INFO_KHR};
    sessionInfo.queueFamilyIndex = device_.VideoEncodeFamily();
    sessionInfo.pVideoProfile = &fn_->profile;
    sessionInfo.pictureFormat = pictureFormat_;
    sessionInfo.maxCodedExtent = coded_;
    sessionInfo.referencePictureFormat = dpbFormat_;
    sessionInfo.maxDpbSlots = kDpbSlots;
    sessionInfo.maxActiveReferencePictures = 1u;
    sessionInfo.pStdHeaderVersion = &video.stdHeaderVersion;
    Check(fn_->createSession(device, &sessionInfo, nullptr, &session_), "Create the AV1 encode session");
    std::uint32_t requirementCount = 0u;
    fn_->sessionMemory(device, session_, &requirementCount, nullptr);
    std::vector<VkVideoSessionMemoryRequirementsKHR> requirements(
            requirementCount, {VK_STRUCTURE_TYPE_VIDEO_SESSION_MEMORY_REQUIREMENTS_KHR});
    fn_->sessionMemory(device, session_, &requirementCount, requirements.data());
    std::vector<VkBindVideoSessionMemoryInfoKHR> binds;
    for (const VkVideoSessionMemoryRequirementsKHR &requirement : requirements) {
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = requirement.memoryRequirements.size;
        allocate.memoryTypeIndex = device_.MemoryType(requirement.memoryRequirements.memoryTypeBits, 0u,
                                                      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VkDeviceMemory memory = VK_NULL_HANDLE;
        Check(vkAllocateMemory(device, &allocate, nullptr, &memory), "Allocate the encode session's memory");
        sessionMemory_.push_back(memory);
        VkBindVideoSessionMemoryInfoKHR bind{VK_STRUCTURE_TYPE_BIND_VIDEO_SESSION_MEMORY_INFO_KHR};
        bind.memoryBindIndex = requirement.memoryBindIndex;
        bind.memory = memory;
        bind.memorySize = requirement.memoryRequirements.size;
        binds.push_back(bind);
    }
    if (!binds.empty()) {
        Check(fn_->bindSessionMemory(device, session_, static_cast<std::uint32_t>(binds.size()), binds.data()),
              "Bind the encode session's memory");
    }

    // the sequence (BT.709, limited range, 8-bit 4:2:0) and its header
    StdVideoAV1ColorConfig color{};
    color.flags.color_description_present_flag = 1u;
    color.BitDepth = 8u;
    color.subsampling_x = 1u;
    color.subsampling_y = 1u;
    color.color_primaries = STD_VIDEO_AV1_COLOR_PRIMARIES_BT_709;
    color.transfer_characteristics = STD_VIDEO_AV1_TRANSFER_CHARACTERISTICS_BT_709;
    color.matrix_coefficients = STD_VIDEO_AV1_MATRIX_COEFFICIENTS_BT_709;
    color.chroma_sample_position = STD_VIDEO_AV1_CHROMA_SAMPLE_POSITION_UNKNOWN;
    StdVideoAV1SequenceHeader sequence{};
    sequence.seq_profile = STD_VIDEO_AV1_PROFILE_MAIN;
    sequence.frame_width_bits_minus_1 = static_cast<std::uint8_t>(BitsFor(coded_.width - 1u) - 1u);
    sequence.frame_height_bits_minus_1 = static_cast<std::uint8_t>(BitsFor(coded_.height - 1u) - 1u);
    sequence.max_frame_width_minus_1 = static_cast<std::uint16_t>(coded_.width - 1u);
    sequence.max_frame_height_minus_1 = static_cast<std::uint16_t>(coded_.height - 1u);
    sequence.order_hint_bits_minus_1 = kOrderHintBits - 1u;
    sequence.flags.enable_order_hint = 1u;
    sequence.flags.enable_cdef = 1u;
    sequence.pColorConfig = &color;
    StdVideoEncodeAV1OperatingPointInfo operatingPoint{};
    operatingPoint.seq_level_idx = static_cast<std::uint8_t>(std::min(
            LevelFor(coded_.width, coded_.height, settings_.framesPerSecond), fn_->av1Capabilities.maxLevel));
    operatingPoint.seq_tier = 0u;
    VkVideoEncodeQualityLevelInfoKHR quality{VK_STRUCTURE_TYPE_VIDEO_ENCODE_QUALITY_LEVEL_INFO_KHR};
    quality.qualityLevel = qualityLevel_;
    VkVideoEncodeAV1SessionParametersCreateInfoKHR av1Parameters{
            VK_STRUCTURE_TYPE_VIDEO_ENCODE_AV1_SESSION_PARAMETERS_CREATE_INFO_KHR};
    av1Parameters.pNext = &quality;
    av1Parameters.pStdSequenceHeader = &sequence;
    av1Parameters.stdOperatingPointCount = 1u;
    av1Parameters.pStdOperatingPoints = &operatingPoint;
    VkVideoSessionParametersCreateInfoKHR parametersInfo{VK_STRUCTURE_TYPE_VIDEO_SESSION_PARAMETERS_CREATE_INFO_KHR};
    parametersInfo.pNext = &av1Parameters;
    parametersInfo.videoSession = session_;
    Check(fn_->createParameters(device, &parametersInfo, nullptr, &parameters_),
          "Create the AV1 sequence parameters");
    VkVideoEncodeSessionParametersGetInfoKHR getInfo{VK_STRUCTURE_TYPE_VIDEO_ENCODE_SESSION_PARAMETERS_GET_INFO_KHR};
    getInfo.videoSessionParameters = parameters_;
    VkVideoEncodeSessionParametersFeedbackInfoKHR feedback{
            VK_STRUCTURE_TYPE_VIDEO_ENCODE_SESSION_PARAMETERS_FEEDBACK_INFO_KHR};
    std::size_t headerSize = 0u;
    Check(fn_->encodedParameters(device, &getInfo, &feedback, &headerSize, nullptr), "Read the AV1 sequence header");
    sequenceHeader_.resize(headerSize);
    Check(fn_->encodedParameters(device, &getInfo, &feedback, &headerSize, sequenceHeader_.data()),
          "Read the AV1 sequence header");
    sequenceHeader_.resize(headerSize);
    if (sequenceHeader_.empty()) throw std::runtime_error("The AV1 encoder gave no sequence header");

    // the reference pictures: one image, a layer per DPB slot
    VkImageCreateInfo dpbInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    dpbInfo.pNext = &fn_->profiles;
    dpbInfo.flags = dpbFormat.imageCreateFlags;
    dpbInfo.imageType = dpbFormat.imageType;
    dpbInfo.format = dpbFormat_;
    dpbInfo.extent = {imageExtent.width, imageExtent.height, 1u};
    dpbInfo.mipLevels = 1u;
    dpbInfo.arrayLayers = kDpbSlots;
    dpbInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    dpbInfo.tiling = dpbFormat.imageTiling;
    dpbInfo.usage = VK_IMAGE_USAGE_VIDEO_ENCODE_DPB_BIT_KHR;
    dpbInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    dpbInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    Check(vkCreateImage(device, &dpbInfo, nullptr, &dpb_), "Create the reference pictures");
    const auto bindImage = [&](VkImage image, VkDeviceMemory *memory) {
        VkMemoryRequirements need{};
        vkGetImageMemoryRequirements(device, image, &need);
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = need.size;
        allocate.memoryTypeIndex = device_.MemoryType(need.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        Check(vkAllocateMemory(device, &allocate, nullptr, memory), "Allocate video picture memory");
        Check(vkBindImageMemory(device, image, *memory, 0u), "Bind video picture memory");
    };
    bindImage(dpb_, &dpbMemory_);
    VkImageViewCreateInfo dpbViewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    dpbViewInfo.image = dpb_;
    dpbViewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    dpbViewInfo.format = dpbFormat_;
    dpbViewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, kDpbSlots};
    Check(vkCreateImageView(device, &dpbViewInfo, nullptr, &dpbView_), "Create the reference pictures' view");

    // what each encode reports: where its bytes are, how many
    VkQueryPoolVideoEncodeFeedbackCreateInfoKHR feedbackInfo{
            VK_STRUCTURE_TYPE_QUERY_POOL_VIDEO_ENCODE_FEEDBACK_CREATE_INFO_KHR};
    feedbackInfo.pNext = &fn_->profile;
    feedbackInfo.encodeFeedbackFlags = VK_VIDEO_ENCODE_FEEDBACK_BITSTREAM_BUFFER_OFFSET_BIT_KHR |
                                       VK_VIDEO_ENCODE_FEEDBACK_BITSTREAM_BYTES_WRITTEN_BIT_KHR;
    VkQueryPoolCreateInfo queryInfo{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    queryInfo.pNext = &feedbackInfo;
    queryInfo.queryType = VK_QUERY_TYPE_VIDEO_ENCODE_FEEDBACK_KHR;
    queryInfo.queryCount = kSlots;
    Check(vkCreateQueryPool(device, &queryInfo, nullptr, &queries_), "Create the encode feedback queries");

    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = device_.QueueFamily();
    Check(vkCreateCommandPool(device, &poolInfo, nullptr, &graphicsPool_), "Create a command pool");
    poolInfo.queueFamilyIndex = device_.VideoEncodeFamily();
    Check(vkCreateCommandPool(device, &poolInfo, nullptr, &encodePool_), "Create a command pool");

    // the frame's bytes and their 4:2:0 conversion (on the GPU)
    const auto makeBuffer = [&](VkDeviceSize size, VkBufferUsageFlags usage, VkBuffer *buffer, VkDeviceMemory *memory) {
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = size;
        info.usage = usage;
        Check(vkCreateBuffer(device, &info, nullptr, buffer), "Create a video buffer");
        VkMemoryRequirements need{};
        vkGetBufferMemoryRequirements(device, *buffer, &need);
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = need.size;
        allocate.memoryTypeIndex = device_.MemoryType(need.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        Check(vkAllocateMemory(device, &allocate, nullptr, memory), "Allocate a video buffer");
        Check(vkBindBufferMemory(device, *buffer, *memory, 0u), "Bind a video buffer");
    };
    const VkDeviceSize pixels = static_cast<VkDeviceSize>(coded_.width) * coded_.height;
    makeBuffer(pixels * 4u, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &rgba_,
               &rgbaMemory_);
    makeBuffer((pixels * 3u / 2u + 3u) / 4u * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
               &nv12_, &nv12Memory_);
    convert_ = gpu.GetKernels().Get("video-rgba-to-nv12", kToNv12);

    // per frame in flight: its picture, bitstream, commands, sync
    const std::uint32_t graphicsFamily = device_.QueueFamily();
    const std::uint32_t encodeFamily = device_.VideoEncodeFamily();
    const std::array<std::uint32_t, 2> families{graphicsFamily, encodeFamily};
    bitstreamSize_ = std::max<VkDeviceSize>(pixels * 3u / 2u + 65536u, 1u << 20);
    const VkDeviceSize sizeAlignment = std::max<VkDeviceSize>(video.minBitstreamBufferSizeAlignment, 1u);
    bitstreamSize_ = (bitstreamSize_ + sizeAlignment - 1u) / sizeAlignment * sizeAlignment;
    for (std::uint32_t i = 0u; i < kSlots; ++i) {
        auto slot = std::make_unique<Slot>();
        slot->index = i;
        VkImageCreateInfo pictureInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        pictureInfo.pNext = &fn_->profiles;
        pictureInfo.flags = pictureFormat.imageCreateFlags;
        pictureInfo.imageType = pictureFormat.imageType;
        pictureInfo.format = pictureFormat_;
        pictureInfo.extent = {imageExtent.width, imageExtent.height, 1u};
        pictureInfo.mipLevels = 1u;
        pictureInfo.arrayLayers = 1u;
        pictureInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        pictureInfo.tiling = pictureFormat.imageTiling;
        pictureInfo.usage = VK_IMAGE_USAGE_VIDEO_ENCODE_SRC_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (graphicsFamily != encodeFamily) {
            pictureInfo.sharingMode = VK_SHARING_MODE_CONCURRENT;
            pictureInfo.queueFamilyIndexCount = 2u;
            pictureInfo.pQueueFamilyIndices = families.data();
        }
        pictureInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        Check(vkCreateImage(device, &pictureInfo, nullptr, &slot->picture), "Create a video picture");
        bindImage(slot->picture, &slot->pictureMemory);
        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = slot->picture;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = pictureFormat_;
        viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
        Check(vkCreateImageView(device, &viewInfo, nullptr, &slot->pictureView), "Create a video picture's view");

        VkBufferCreateInfo bitstreamInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bitstreamInfo.pNext = &fn_->profiles;
        bitstreamInfo.size = bitstreamSize_;
        bitstreamInfo.usage = VK_BUFFER_USAGE_VIDEO_ENCODE_DST_BIT_KHR;
        Check(vkCreateBuffer(device, &bitstreamInfo, nullptr, &slot->bitstream), "Create a bitstream buffer");
        VkMemoryRequirements need{};
        vkGetBufferMemoryRequirements(device, slot->bitstream, &need);
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = need.size;
        allocate.memoryTypeIndex = device_.MemoryType(need.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                                                      VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        Check(vkAllocateMemory(device, &allocate, nullptr, &slot->bitstreamMemory), "Allocate a bitstream buffer");
        Check(vkBindBufferMemory(device, slot->bitstream, slot->bitstreamMemory, 0u), "Bind a bitstream buffer");
        void *mapped = nullptr;
        Check(vkMapMemory(device, slot->bitstreamMemory, 0u, VK_WHOLE_SIZE, 0u, &mapped), "Map a bitstream buffer");
        slot->mapped = static_cast<const std::uint8_t *>(mapped);
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(device_.Physical(), &memory);
        slot->coherent = (memory.memoryTypes[allocate.memoryTypeIndex].propertyFlags &
                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0u;

        VkCommandBufferAllocateInfo commands{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        commands.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        commands.commandBufferCount = 1u;
        commands.commandPool = graphicsPool_;
        Check(vkAllocateCommandBuffers(device, &commands, &slot->convert), "Allocate commands");
        commands.commandPool = encodePool_;
        Check(vkAllocateCommandBuffers(device, &commands, &slot->encode), "Allocate commands");
        VkSemaphoreCreateInfo semaphoreInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        Check(vkCreateSemaphore(device, &semaphoreInfo, nullptr, &slot->converted), "Create a semaphore");
        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        Check(vkCreateFence(device, &fenceInfo, nullptr, &slot->encoded), "Create a fence");
        slots_.push_back(std::move(slot));
    }
}

void VideoEncoder::Encode(Image &frame, VkImageLayout layoutAfter) {
    Slot &slot = *slots_[frame_ % kSlots];
    if (slot.busy) Collect(slot);
    const bool key = frame_ % std::max(settings_.keyInterval, 1u) == 0u;
    const std::uint32_t width = coded_.width, height = coded_.height;

    // On the frames' queue: the frame's bytes, converted, into the picture.
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    Check(vkResetCommandBuffer(slot.convert, 0u), "Reset commands");
    Check(vkBeginCommandBuffer(slot.convert, &begin), "Record commands");
    VkMemoryBarrier before{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    before.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
    before.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(slot.convert, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 1u, &before, 0u,
                         nullptr, 0u, nullptr);
    frame.Transition(slot.convert, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy read{};
    read.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
    read.imageExtent = {width, height, 1u};
    vkCmdCopyImageToBuffer(slot.convert, frame.Handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rgba_, 1u, &read);
    frame.Transition(slot.convert, layoutAfter);
    VkMemoryBarrier copied{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    copied.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    copied.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(slot.convert, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 1u,
                         &copied, 0u, nullptr, 0u, nullptr);
    struct Push {
        std::uint32_t width, height, bgra;
    } push{width, height, frame.Desc().format == VK_FORMAT_B8G8R8A8_UNORM ? 1u : 0u};
    const std::uint32_t blocks = (width / 2u) * (height / 2u);
    gpu_->GetKernels().Run(slot.convert, convert_, {rgba_, nv12_}, &push, sizeof push, (blocks + 63u) / 64u);
    VkImageMemoryBarrier toCopy{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    toCopy.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toCopy.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    toCopy.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toCopy.srcQueueFamilyIndex = toCopy.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toCopy.image = slot.picture;
    toCopy.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
    vkCmdPipelineBarrier(slot.convert, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u,
                         nullptr, 0u, nullptr, 1u, &toCopy);
    std::array<VkBufferImageCopy, 2> planes{};
    planes[0].bufferRowLength = width;
    planes[0].imageSubresource = {VK_IMAGE_ASPECT_PLANE_0_BIT, 0u, 0u, 1u};
    planes[0].imageExtent = {width, height, 1u};
    planes[1].bufferOffset = static_cast<VkDeviceSize>(width) * height;
    planes[1].bufferRowLength = width / 2u;
    planes[1].imageSubresource = {VK_IMAGE_ASPECT_PLANE_1_BIT, 0u, 0u, 1u};
    planes[1].imageExtent = {width / 2u, height / 2u, 1u};
    vkCmdCopyBufferToImage(slot.convert, nv12_, slot.picture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2u,
                           planes.data());
    Check(vkEndCommandBuffer(slot.convert), "Record commands");
    VkSubmitInfo convertSubmit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    convertSubmit.commandBufferCount = 1u;
    convertSubmit.pCommandBuffers = &slot.convert;
    convertSubmit.signalSemaphoreCount = 1u;
    convertSubmit.pSignalSemaphores = &slot.converted;
    Check(device_.Submit(QueueKind::Graphics, convertSubmit, VK_NULL_HANDLE), "Submit the frame's conversion");

    // On the video queue: the picture, encoded.
    const int setupSlot = key ? 0 : (dpbSlotOfLast_ == 0 ? 1 : 0);
    const int referenceSlot = key ? -1 : dpbSlotOfLast_;
    const std::uint8_t orderHint = static_cast<std::uint8_t>(frame_ % (1u << kOrderHintBits));
    Check(vkResetCommandBuffer(slot.encode, 0u), "Reset commands");
    Check(vkBeginCommandBuffer(slot.encode, &begin), "Record commands");
    vkCmdResetQueryPool(slot.encode, queries_, slot.index, 1u);
    std::array<VkImageMemoryBarrier2, 2> barriers{};
    std::uint32_t barrierCount = 0u;
    VkImageMemoryBarrier2 &toEncode = barriers[barrierCount++];
    toEncode = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    toEncode.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
    toEncode.dstStageMask = VK_PIPELINE_STAGE_2_VIDEO_ENCODE_BIT_KHR;
    toEncode.dstAccessMask = VK_ACCESS_2_VIDEO_ENCODE_READ_BIT_KHR;
    toEncode.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toEncode.newLayout = VK_IMAGE_LAYOUT_VIDEO_ENCODE_SRC_KHR;
    toEncode.srcQueueFamilyIndex = toEncode.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toEncode.image = slot.picture;
    toEncode.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
    if (!dpbReady_) {
        VkImageMemoryBarrier2 &toDpb = barriers[barrierCount++];
        toDpb = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        toDpb.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
        toDpb.dstStageMask = VK_PIPELINE_STAGE_2_VIDEO_ENCODE_BIT_KHR;
        toDpb.dstAccessMask = VK_ACCESS_2_VIDEO_ENCODE_READ_BIT_KHR | VK_ACCESS_2_VIDEO_ENCODE_WRITE_BIT_KHR;
        toDpb.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        toDpb.newLayout = VK_IMAGE_LAYOUT_VIDEO_ENCODE_DPB_KHR;
        toDpb.srcQueueFamilyIndex = toDpb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toDpb.image = dpb_;
        toDpb.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, kDpbSlots};
        dpbReady_ = true;
    }
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = barrierCount;
    dependency.pImageMemoryBarriers = barriers.data();
    fn_->barrier2(slot.encode, &dependency);

    std::array<VkVideoPictureResourceInfoKHR, kDpbSlots> dpbPictures{};
    for (std::uint32_t i = 0u; i < kDpbSlots; ++i) {
        dpbPictures[i] = {VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR};
        dpbPictures[i].codedExtent = coded_;
        dpbPictures[i].baseArrayLayer = i;
        dpbPictures[i].imageViewBinding = dpbView_;
    }
    StdVideoEncodeAV1ReferenceInfo setupStd{};
    setupStd.frame_type = key ? STD_VIDEO_AV1_FRAME_TYPE_KEY : STD_VIDEO_AV1_FRAME_TYPE_INTER;
    setupStd.OrderHint = orderHint;
    VkVideoEncodeAV1DpbSlotInfoKHR setupDpb{VK_STRUCTURE_TYPE_VIDEO_ENCODE_AV1_DPB_SLOT_INFO_KHR};
    setupDpb.pStdReferenceInfo = &setupStd;
    VkVideoReferenceSlotInfoKHR setup{VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR};
    setup.pNext = &setupDpb;
    setup.slotIndex = setupSlot;
    setup.pPictureResource = &dpbPictures[static_cast<std::size_t>(setupSlot)];
    StdVideoEncodeAV1ReferenceInfo referenceStd{};
    referenceStd.frame_type = lastWasKey_ ? STD_VIDEO_AV1_FRAME_TYPE_KEY : STD_VIDEO_AV1_FRAME_TYPE_INTER;
    referenceStd.OrderHint = lastOrderHint_;
    VkVideoEncodeAV1DpbSlotInfoKHR referenceDpb{VK_STRUCTURE_TYPE_VIDEO_ENCODE_AV1_DPB_SLOT_INFO_KHR};
    referenceDpb.pStdReferenceInfo = &referenceStd;
    VkVideoReferenceSlotInfoKHR reference{VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR};
    reference.pNext = &referenceDpb;
    reference.slotIndex = referenceSlot;
    if (referenceSlot >= 0) reference.pPictureResource = &dpbPictures[static_cast<std::size_t>(referenceSlot)];

    // bound for the coding scope: the reference, and the picture the
    // encode sets up (not yet a reference: slot -1)
    std::array<VkVideoReferenceSlotInfoKHR, 2> bound{};
    std::uint32_t boundCount = 0u;
    if (referenceSlot >= 0) bound[boundCount++] = reference;
    bound[boundCount] = setup;
    bound[boundCount].slotIndex = -1;
    ++boundCount;
    VkVideoEncodeRateControlInfoKHR rateControl{VK_STRUCTURE_TYPE_VIDEO_ENCODE_RATE_CONTROL_INFO_KHR};
    rateControl.rateControlMode = VK_VIDEO_ENCODE_RATE_CONTROL_MODE_DISABLED_BIT_KHR;
    VkVideoBeginCodingInfoKHR beginCoding{VK_STRUCTURE_TYPE_VIDEO_BEGIN_CODING_INFO_KHR};
    if (controlled_) beginCoding.pNext = &rateControl;
    beginCoding.videoSession = session_;
    beginCoding.videoSessionParameters = parameters_;
    beginCoding.referenceSlotCount = boundCount;
    beginCoding.pReferenceSlots = bound.data();
    fn_->beginCoding(slot.encode, &beginCoding);
    if (!controlled_) {
        VkVideoEncodeQualityLevelInfoKHR quality{VK_STRUCTURE_TYPE_VIDEO_ENCODE_QUALITY_LEVEL_INFO_KHR};
        quality.qualityLevel = qualityLevel_;
        rateControl.pNext = &quality;
        VkVideoCodingControlInfoKHR control{VK_STRUCTURE_TYPE_VIDEO_CODING_CONTROL_INFO_KHR};
        control.pNext = &rateControl;
        control.flags = VK_VIDEO_CODING_CONTROL_RESET_BIT_KHR | VK_VIDEO_CODING_CONTROL_ENCODE_RATE_CONTROL_BIT_KHR |
                        VK_VIDEO_CODING_CONTROL_ENCODE_QUALITY_LEVEL_BIT_KHR;
        fn_->controlCoding(slot.encode, &control);
        rateControl.pNext = nullptr;
        controlled_ = true;
    }

    StdVideoEncodeAV1PictureInfo picture{};
    picture.flags.show_frame = 1u;
    picture.flags.showable_frame = key ? 0u : 1u;
    picture.flags.error_resilient_mode = key ? 1u : 0u;
    picture.frame_type = key ? STD_VIDEO_AV1_FRAME_TYPE_KEY : STD_VIDEO_AV1_FRAME_TYPE_INTER;
    picture.order_hint = orderHint;
    // AV1's reference buffers: a key frame fills all 8; each later frame
    // replaces buffer 0, the one every reference name points at.
    picture.primary_ref_frame = key ? STD_VIDEO_AV1_PRIMARY_REF_NONE : 0u;
    picture.refresh_frame_flags = key ? 0xFFu : 0x01u;
    picture.render_width_minus_1 = static_cast<std::uint16_t>(width - 1u);
    picture.render_height_minus_1 = static_cast<std::uint16_t>(height - 1u);
    picture.interpolation_filter = STD_VIDEO_AV1_INTERPOLATION_FILTER_EIGHTTAP;
    picture.TxMode = STD_VIDEO_AV1_TX_MODE_SELECT;
    if (!key) {
        picture.ref_order_hint[0] = lastOrderHint_;
        for (std::uint32_t i = 1u; i < STD_VIDEO_AV1_NUM_REF_FRAMES; ++i) picture.ref_order_hint[i] = keyOrderHint_;
        for (std::uint32_t i = 0u; i < STD_VIDEO_AV1_REFS_PER_FRAME; ++i) picture.ref_frame_idx[i] = 0;
    }
    // The quantizer, and the strengths CDEF picks from per superblock (luma,
    // damping 5): AMD's encoder takes them from here, others decide alone
    // when left out, and some drivers read them unconditionally.
    StdVideoAV1Quantization quantization{};
    quantization.base_q_idx = static_cast<std::uint8_t>(settings_.qIndex);
    StdVideoAV1CDEF cdef{};
    cdef.cdef_damping_minus_3 = 2u;
    cdef.cdef_bits = 2u;
    cdef.cdef_y_pri_strength[1] = 2u;
    cdef.cdef_y_pri_strength[2] = 4u;
    cdef.cdef_y_pri_strength[3] = 9u;
    picture.pQuantization = &quantization;
    picture.pCDEF = &cdef;
    VkVideoEncodeAV1PictureInfoKHR av1Picture{VK_STRUCTURE_TYPE_VIDEO_ENCODE_AV1_PICTURE_INFO_KHR};
    av1Picture.predictionMode = key ? VK_VIDEO_ENCODE_AV1_PREDICTION_MODE_INTRA_ONLY_KHR
                                    : VK_VIDEO_ENCODE_AV1_PREDICTION_MODE_SINGLE_REFERENCE_KHR;
    av1Picture.rateControlGroup = key ? VK_VIDEO_ENCODE_AV1_RATE_CONTROL_GROUP_INTRA_KHR
                                      : VK_VIDEO_ENCODE_AV1_RATE_CONTROL_GROUP_PREDICTIVE_KHR;
    av1Picture.constantQIndex = settings_.qIndex;
    av1Picture.pStdPictureInfo = &picture;
    for (int &index : av1Picture.referenceNameSlotIndices) index = -1;
    if (!key) av1Picture.referenceNameSlotIndices[0] = referenceSlot;   // LAST_FRAME

    VkVideoEncodeInfoKHR encode{VK_STRUCTURE_TYPE_VIDEO_ENCODE_INFO_KHR};
    encode.pNext = &av1Picture;
    encode.dstBuffer = slot.bitstream;
    encode.dstBufferOffset = 0u;
    encode.dstBufferRange = bitstreamSize_;
    encode.srcPictureResource = {VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR};
    encode.srcPictureResource.codedExtent = coded_;
    encode.srcPictureResource.imageViewBinding = slot.pictureView;
    encode.pSetupReferenceSlot = &setup;
    encode.referenceSlotCount = key ? 0u : 1u;
    encode.pReferenceSlots = key ? nullptr : &reference;
    vkCmdBeginQuery(slot.encode, queries_, slot.index, 0u);
    fn_->encode(slot.encode, &encode);
    vkCmdEndQuery(slot.encode, queries_, slot.index);
    VkVideoEndCodingInfoKHR endCoding{VK_STRUCTURE_TYPE_VIDEO_END_CODING_INFO_KHR};
    fn_->endCoding(slot.encode, &endCoding);
    Check(vkEndCommandBuffer(slot.encode), "Record commands");

    Check(vkResetFences(device_.Handle(), 1u, &slot.encoded), "Reset a fence");
    const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo encodeSubmit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    encodeSubmit.waitSemaphoreCount = 1u;
    encodeSubmit.pWaitSemaphores = &slot.converted;
    encodeSubmit.pWaitDstStageMask = &waitStage;
    encodeSubmit.commandBufferCount = 1u;
    encodeSubmit.pCommandBuffers = &slot.encode;
    Check(device_.SubmitVideoEncode(encodeSubmit, slot.encoded), "Submit the frame's encode");

    slot.busy = true;
    slot.key = key;
    slot.frame = frame_;
    dpbSlotOfLast_ = setupSlot;
    lastOrderHint_ = orderHint;
    if (key) keyOrderHint_ = orderHint;
    lastWasKey_ = key;
    ++frame_;
}

void VideoEncoder::Collect(Slot &slot) {
    Check(vkWaitForFences(device_.Handle(), 1u, &slot.encoded, VK_TRUE, UINT64_MAX), "Wait for an encode");
    slot.busy = false;
    // offset, bytes, status (32-bit results: a driver packed 64-bit ones
    // as 32-bit pairs)
    std::array<std::uint32_t, 3> result{};
    Check(vkGetQueryPoolResults(device_.Handle(), queries_, slot.index, 1u, sizeof result, result.data(),
                                sizeof result, VK_QUERY_RESULT_WITH_STATUS_BIT_KHR),
          "Read an encode's feedback");
    const auto status = static_cast<std::int32_t>(result[2]);
    if (status <= 0) {
        throw std::runtime_error(status == VK_QUERY_RESULT_STATUS_INSUFFICIENT_BITSTREAM_BUFFER_RANGE_KHR
                                         ? "A frame did not fit in its bitstream buffer"
                                         : "The GPU failed to encode a frame (status " + std::to_string(status) + ")");
    }
    if (static_cast<VkDeviceSize>(result[0]) + result[1] > bitstreamSize_) {
        throw std::runtime_error("The encoder reported bytes out of range (offset " + std::to_string(result[0]) +
                                 ", " + std::to_string(result[1]) + " bytes, status " + std::to_string(status) +
                                 ", buffer " + std::to_string(bitstreamSize_) + ")");
    }
    if (!slot.coherent) {
        VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
        range.memory = slot.bitstreamMemory;
        range.size = VK_WHOLE_SIZE;
        vkInvalidateMappedMemoryRanges(device_.Handle(), 1u, &range);
    }
    Packet packet;
    packet.key = slot.key;
    packet.frame = slot.frame;
    if (slot.key) packet.bytes = sequenceHeader_;
    const std::uint8_t *bytes = slot.mapped + result[0];
    packet.bytes.insert(packet.bytes.end(), bytes, bytes + result[1]);
    done_.push_back(std::move(packet));
    ++collected_;
}

void VideoEncoder::Finish() {
    // in the order they were queued
    for (std::uint64_t frame = collected_; frame < frame_; ++frame) {
        Slot &slot = *slots_[frame % kSlots];
        if (slot.busy && slot.frame == frame) Collect(slot);
    }
}

std::vector<VideoEncoder::Packet> VideoEncoder::Take() {
    std::vector<Packet> packets(std::make_move_iterator(done_.begin()), std::make_move_iterator(done_.end()));
    done_.clear();
    return packets;
}

void VideoEncoder::Destroy() noexcept {
    const VkDevice device = device_.Handle();
    for (auto &slot : slots_) {
        if (slot->busy) vkWaitForFences(device, 1u, &slot->encoded, VK_TRUE, UINT64_MAX);
    }
    // the conversions may still run on the frames' queue
    if (!slots_.empty()) vkDeviceWaitIdle(device);
    for (auto &slot : slots_) {
        if (slot->encoded != VK_NULL_HANDLE) vkDestroyFence(device, slot->encoded, nullptr);
        if (slot->converted != VK_NULL_HANDLE) vkDestroySemaphore(device, slot->converted, nullptr);
        if (slot->mapped != nullptr) vkUnmapMemory(device, slot->bitstreamMemory);
        if (slot->bitstream != VK_NULL_HANDLE) vkDestroyBuffer(device, slot->bitstream, nullptr);
        if (slot->bitstreamMemory != VK_NULL_HANDLE) vkFreeMemory(device, slot->bitstreamMemory, nullptr);
        if (slot->pictureView != VK_NULL_HANDLE) vkDestroyImageView(device, slot->pictureView, nullptr);
        if (slot->picture != VK_NULL_HANDLE) vkDestroyImage(device, slot->picture, nullptr);
        if (slot->pictureMemory != VK_NULL_HANDLE) vkFreeMemory(device, slot->pictureMemory, nullptr);
    }
    slots_.clear();
    if (encodePool_ != VK_NULL_HANDLE) vkDestroyCommandPool(device, encodePool_, nullptr);
    if (graphicsPool_ != VK_NULL_HANDLE) vkDestroyCommandPool(device, graphicsPool_, nullptr);
    encodePool_ = graphicsPool_ = VK_NULL_HANDLE;
    if (queries_ != VK_NULL_HANDLE) vkDestroyQueryPool(device, queries_, nullptr);
    queries_ = VK_NULL_HANDLE;
    if (dpbView_ != VK_NULL_HANDLE) vkDestroyImageView(device, dpbView_, nullptr);
    if (dpb_ != VK_NULL_HANDLE) vkDestroyImage(device, dpb_, nullptr);
    if (dpbMemory_ != VK_NULL_HANDLE) vkFreeMemory(device, dpbMemory_, nullptr);
    dpbView_ = VK_NULL_HANDLE;
    dpb_ = VK_NULL_HANDLE;
    dpbMemory_ = VK_NULL_HANDLE;
    for (VkBuffer buffer : {rgba_, nv12_}) {
        if (buffer != VK_NULL_HANDLE) vkDestroyBuffer(device, buffer, nullptr);
    }
    for (VkDeviceMemory memory : {rgbaMemory_, nv12Memory_}) {
        if (memory != VK_NULL_HANDLE) vkFreeMemory(device, memory, nullptr);
    }
    rgba_ = nv12_ = VK_NULL_HANDLE;
    rgbaMemory_ = nv12Memory_ = VK_NULL_HANDLE;
    if (fn_ && parameters_ != VK_NULL_HANDLE) fn_->destroyParameters(device, parameters_, nullptr);
    if (fn_ && session_ != VK_NULL_HANDLE) fn_->destroySession(device, session_, nullptr);
    parameters_ = VK_NULL_HANDLE;
    session_ = VK_NULL_HANDLE;
    for (VkDeviceMemory memory : sessionMemory_) vkFreeMemory(device, memory, nullptr);
    sessionMemory_.clear();
}

}  // namespace foreverviewer::vk
