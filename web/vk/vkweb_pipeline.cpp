// Vulkan on WebGPU: pipelines. Creation translates the stages (spirv_web)
// on the calling thread; WebGPU pipelines are made per variant on the GPU
// thread when draws use them (vkweb_execute.cpp, MakeRenderPipeline).
#include "vk/vkweb_commands.h"
#include "vk/vkweb_pipeline.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <functional>

using namespace vkweb;

namespace {

// Counts additions to the translations and variant records: the cache
// data are serialized again only when it moved.
std::atomic<std::uint64_t> cacheGeneration{1u};

struct TranslationCache {
    std::mutex mutex;
    std::unordered_map<std::string, std::shared_ptr<const PipelineShaders>> entries;
};
TranslationCache &Translations() {
    static TranslationCache cache;
    return cache;
}

// WebGPU variants draws made, by pipeline identity (kept with the
// translations), and the pipelines alive, by serial (GPU thread), for
// variants made in the background.
struct VariantRecords {
    std::mutex mutex;
    std::unordered_map<std::string, std::vector<RenderKey>> byIdentity;
    std::unordered_map<std::uint64_t, VkPipeline_T *> alive;
};
VariantRecords &Variants() {
    static VariantRecords records;
    return records;
}

// FNV-1a over plain values (Vulkan structs of 32-bit members: no padding).
struct StateHash {
    std::uint64_t value = 1469598103934665603ull;
    template <typename T> void Add(const T &plain) {
        const auto *bytes = reinterpret_cast<const unsigned char *>(&plain);
        for (std::size_t i = 0; i < sizeof(T); ++i) value = (value ^ bytes[i]) * 1099511628211ull;
    }
    template <typename T> void AddAll(const std::vector<T> &plain) {
        Add(plain.size());
        for (const T &item : plain) Add(item);
    }
};

std::string Identity(const VkPipeline_T &p, const std::string &translation) {
    StateHash h;
    h.Add(p.topology);
    h.Add(p.primitiveRestart);
    h.AddAll(p.vertexBindings);
    h.AddAll(p.vertexAttributes);
    h.Add(p.cull);
    h.Add(p.frontFace);
    h.Add(p.depthClamp);
    h.Add(p.depthBiasEnable);
    h.Add(p.depthBias);
    h.Add(p.samples);
    h.Add(p.alphaToCoverage);
    h.Add(p.sampleMask);
    h.Add(p.depthTest);
    h.Add(p.depthWrite);
    h.Add(p.depthCompare);
    h.Add(p.stencilTest);
    h.Add(p.front);
    h.Add(p.back);
    h.Add(p.colorCount);
    h.Add(p.blend);
    h.Add(p.colorFormats);
    h.Add(p.depthFormat);
    h.Add(p.stencilFormat);
    h.Add(p.dynamicDepthBias);
    h.Add(p.dynamicStencilMasks);
    h.Add(p.dynamicStencilReference);
    h.Add(p.dynamicBlendConstants);
    h.Add(p.blendConstants);
    h.Add(p.negativeOneToOne);
    return translation + "#" + std::to_string(h.value);
}

std::string Key(const std::vector<StageInput> &stages, const PipelineOptions &options) {
    std::string key;
    std::uint64_t hash = 1469598103934665603ull;
    for (const StageInput &stage : stages) {
        const auto *bytes = reinterpret_cast<const unsigned char *>(stage.words);
        for (std::size_t i = 0; i < stage.wordCount * 4u; ++i) hash = (hash ^ bytes[i]) * 1099511628211ull;
        key += std::to_string(static_cast<int>(stage.stage)) + ":" + std::to_string(stage.wordCount) + ";";
    }
    key += std::to_string(hash);
    for (const auto &entry : options.specialization) key += "," + std::to_string(entry.first) + "=" + std::to_string(entry.second);
    key += options.negativeOneToOneDepth ? "|gl" : "|vk";
    for (std::uint32_t table : options.bindlessTables) key += "|t" + std::to_string(table);
    for (const auto &decode : options.vertexDecode) key += "|d" + std::to_string(decode.first);
    key += "|m" + std::to_string(options.maxTexturesPerStage);
    return key;
}

std::shared_ptr<const PipelineShaders> Translate(const std::vector<StageInput> &stages,
                                                 const PipelineOptions &options, std::string *keyOut = nullptr) {
    const std::string key = Key(stages, options);
    if (keyOut != nullptr) *keyOut = key;
    {
        std::lock_guard<std::mutex> lock(Translations().mutex);
        const auto found = Translations().entries.find(key);
        if (found != Translations().entries.end()) return found->second;
    }
    ++Stats().translations;
    static const bool logKeys = std::getenv("FVW_TRANSLATION_LOG") != nullptr;
    if (logKeys) std::fprintf(stderr, "TRANSLATE %s\n", key.substr(0, 300).c_str());
    auto shaders = std::make_shared<PipelineShaders>(TranslatePipeline(stages, options));
    if (!shaders->ok) {
        std::string what;
        for (const StageInput &stage : stages) what += " stage words " + std::to_string(stage.wordCount);
        for (const auto &entry : options.specialization) {
            what += " --spec " + std::to_string(entry.first) + "=" + std::to_string(entry.second);
        }
        std::fprintf(stderr, "vkweb: a pipeline does not translate: %s (%s)\n", shaders->error.c_str(), what.c_str());
    }
    std::lock_guard<std::mutex> lock(Translations().mutex);
    Translations().entries.emplace(key, shaders);
    ++cacheGeneration;
    return shaders;
}

// --- kept translations: little-endian words and length-prefixed strings

constexpr std::uint32_t kTranslationsMagic = 0x55575646u;  // "FVWU" (draw parameters flag)
constexpr std::uint32_t kVariantsMagic = 0x56575646u;      // "FVWV"

struct Writer {
    std::vector<std::uint8_t> *out;
    void U32(std::uint32_t value) {
        for (int i = 0; i < 4; ++i) out->push_back(static_cast<std::uint8_t>(value >> (8 * i)));
    }
    void Text(const std::string &text) {
        U32(static_cast<std::uint32_t>(text.size()));
        out->insert(out->end(), text.begin(), text.end());
    }
    void Words(const std::vector<std::uint32_t> &words) {
        U32(static_cast<std::uint32_t>(words.size()));
        for (std::uint32_t word : words) U32(word);
    }
};

struct Reader {
    const std::uint8_t *at, *end;
    bool ok = true;
    std::uint32_t U32() {
        if (end - at < 4) {
            ok = false;
            return 0u;
        }
        const std::uint32_t value = at[0] | at[1] << 8u | at[2] << 16u | std::uint32_t(at[3]) << 24u;
        at += 4;
        return value;
    }
    std::string Text() {
        const std::uint32_t size = U32();
        if (!ok || static_cast<std::size_t>(end - at) < size) {
            ok = false;
            return {};
        }
        std::string text(reinterpret_cast<const char *>(at), size);
        at += size;
        return text;
    }
    std::vector<std::uint32_t> Words() {
        const std::uint32_t count = U32();
        std::vector<std::uint32_t> words;
        for (std::uint32_t i = 0; ok && i < count; ++i) words.push_back(U32());
        return words;
    }
};

void Write(Writer &w, const PipelineShaders &shaders) {
    w.U32(static_cast<std::uint32_t>(shaders.wgsl.size()));
    for (const std::string &text : shaders.wgsl) w.Text(text);
    w.U32(static_cast<std::uint32_t>(shaders.bindings.size()));
    for (const WebBinding &b : shaders.bindings) {
        w.Words({b.group, b.binding, static_cast<std::uint32_t>(b.type), static_cast<std::uint32_t>(b.dim),
                 static_cast<std::uint32_t>(b.sample), b.multisampled, b.comparison, b.texture, b.storageFormat,
                 b.storageAccess, b.stages, static_cast<std::uint32_t>(b.source.kind), b.source.set, b.source.binding,
                 b.source.element, b.source.indexInPush, b.source.indexSet, b.source.indexBinding,
                 b.source.indexOffset});
        w.Words(b.source.layerOffsets);
    }
    w.U32(shaders.usesNdc);
    w.U32(shaders.usesDrawParameters);
    w.Words(shaders.vertexInputs);
}

bool Read(Reader &r, PipelineShaders *shaders) {
    const std::uint32_t stages = r.U32();
    for (std::uint32_t i = 0; r.ok && i < stages; ++i) shaders->wgsl.push_back(r.Text());
    const std::uint32_t bindings = r.U32();
    for (std::uint32_t i = 0; r.ok && i < bindings; ++i) {
        const std::vector<std::uint32_t> v = r.Words();
        if (v.size() != 19u) return false;
        WebBinding b;
        b.group = v[0];
        b.binding = v[1];
        b.type = static_cast<WebBinding::Type>(v[2]);
        b.dim = static_cast<WebBinding::Dim>(v[3]);
        b.sample = static_cast<WebBinding::Sample>(v[4]);
        b.multisampled = v[5] != 0u;
        b.comparison = v[6] != 0u;
        b.texture = v[7];
        b.storageFormat = v[8];
        b.storageAccess = static_cast<std::uint8_t>(v[9]);
        b.stages = static_cast<std::uint8_t>(v[10]);
        b.source.kind = static_cast<BindingSource::Kind>(v[11]);
        b.source.set = v[12];
        b.source.binding = v[13];
        b.source.element = v[14];
        b.source.indexInPush = v[15] != 0u;
        b.source.indexSet = v[16];
        b.source.indexBinding = v[17];
        b.source.indexOffset = v[18];
        b.source.layerOffsets = r.Words();
        shaders->bindings.push_back(std::move(b));
    }
    shaders->usesNdc = r.U32() != 0u;
    shaders->usesDrawParameters = r.U32() != 0u;
    shaders->vertexInputs = r.Words();
    shaders->ok = r.ok;
    return r.ok;
}

void ReadSpecialization(const VkSpecializationInfo *info, std::map<std::uint32_t, std::uint32_t> *out) {
    if (info == nullptr) return;
    for (std::uint32_t i = 0; i < info->mapEntryCount; ++i) {
        const VkSpecializationMapEntry &entry = info->pMapEntries[i];
        std::uint64_t value = 0u;
        std::memcpy(&value, static_cast<const std::byte *>(info->pData) + entry.offset,
                    std::min<std::size_t>(entry.size, sizeof value));
        (*out)[entry.constantID] = static_cast<std::uint32_t>(value);
    }
}

std::vector<std::uint32_t> BindlessTables(const VkPipelineLayout_T *layout) {
    std::vector<std::uint32_t> tables;
    for (std::uint32_t set = 0; set < layout->sets.size(); ++set) {
        if (layout->sets[set] == nullptr) continue;
        for (const VkDescriptorSetLayoutBinding &binding : layout->sets[set]->bindings) {
            const bool image = binding.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER ||
                    binding.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            if (image && binding.descriptorCount > 1u) tables.push_back(set << 16u | binding.binding);
        }
    }
    return tables;
}

template <typename T> const T *FindIn(const void *chain, VkStructureType type) {
    for (auto *at = static_cast<const VkBaseInStructure *>(chain); at != nullptr; at = at->pNext) {
        if (at->sType == type) return reinterpret_cast<const T *>(at);
    }
    return nullptr;
}

ShaderStage StageOf(VkShaderStageFlagBits stage) {
    switch (stage) {
    case VK_SHADER_STAGE_VERTEX_BIT: return ShaderStage::Vertex;
    case VK_SHADER_STAGE_FRAGMENT_BIT: return ShaderStage::Fragment;
    default: return ShaderStage::Compute;
    }
}

}  // namespace

extern "C" {

VKAPI_ATTR VkResult VKAPI_CALL vkCreateGraphicsPipelines(VkDevice, VkPipelineCache, std::uint32_t count,
                                                         const VkGraphicsPipelineCreateInfo *infos,
                                                         const VkAllocationCallbacks *, VkPipeline *pipelines) {
    for (std::uint32_t n = 0; n < count; ++n) {
        const VkGraphicsPipelineCreateInfo &info = infos[n];
        auto *pipeline = new VkPipeline_T;
        pipeline->layout = info.layout;
        PipelineOptions options;
        options.bindlessTables = BindlessTables(info.layout);
        std::vector<StageInput> stages;
        for (std::uint32_t s = 0; s < info.stageCount; ++s) {
            const VkPipelineShaderStageCreateInfo &stage = info.pStages[s];
            StageInput input;
            input.stage = StageOf(stage.stage);
            input.words = stage.module->words.data();
            input.wordCount = stage.module->words.size();
            input.entry = stage.pName;
            stages.push_back(input);
            ReadSpecialization(stage.pSpecializationInfo, &options.specialization);
        }
        if (info.pViewportState != nullptr) {
            if (const auto *clip = FindIn<VkPipelineViewportDepthClipControlCreateInfoEXT>(
                        info.pViewportState->pNext,
                        VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT)) {
                pipeline->negativeOneToOne = clip->negativeOneToOne == VK_TRUE;
            }
        }
        options.negativeOneToOneDepth = pipeline->negativeOneToOne;
        options.maxTexturesPerStage = GpuLimits().maxSampledTexturesPerShaderStage;
        if (info.pVertexInputState != nullptr) {
            const auto &vertex = *info.pVertexInputState;
            for (std::uint32_t a = 0; a < vertex.vertexAttributeDescriptionCount; ++a) {
                if (vertex.pVertexAttributeDescriptions[a].format == VK_FORMAT_A2B10G10R10_SNORM_PACK32) {
                    options.vertexDecode[vertex.pVertexAttributeDescriptions[a].location] = DecodeSnorm1010102;
                }
            }
        }
        std::string translation;
        pipeline->shaders = *Translate(stages, options, &translation);
        pipeline->failed = !pipeline->shaders.ok;

        if (info.pInputAssemblyState != nullptr) {
            pipeline->topology = info.pInputAssemblyState->topology;
            pipeline->primitiveRestart = info.pInputAssemblyState->primitiveRestartEnable == VK_TRUE;
        }
        if (info.pVertexInputState != nullptr) {
            const auto &vertex = *info.pVertexInputState;
            pipeline->vertexBindings.assign(vertex.pVertexBindingDescriptions,
                                            vertex.pVertexBindingDescriptions + vertex.vertexBindingDescriptionCount);
            pipeline->vertexAttributes.assign(vertex.pVertexAttributeDescriptions,
                                              vertex.pVertexAttributeDescriptions +
                                                      vertex.vertexAttributeDescriptionCount);
        }
        if (info.pRasterizationState != nullptr) {
            const auto &raster = *info.pRasterizationState;
            pipeline->cull = raster.cullMode;
            pipeline->frontFace = raster.frontFace;
            pipeline->depthClamp = raster.depthClampEnable == VK_TRUE;
            pipeline->depthBiasEnable = raster.depthBiasEnable == VK_TRUE;
            pipeline->depthBias[0] = raster.depthBiasConstantFactor;
            pipeline->depthBias[1] = raster.depthBiasClamp;
            pipeline->depthBias[2] = raster.depthBiasSlopeFactor;
        }
        if (info.pMultisampleState != nullptr) {
            pipeline->samples = info.pMultisampleState->rasterizationSamples;
            pipeline->alphaToCoverage = info.pMultisampleState->alphaToCoverageEnable == VK_TRUE;
            if (info.pMultisampleState->pSampleMask != nullptr) pipeline->sampleMask = *info.pMultisampleState->pSampleMask;
        }
        if (info.pDepthStencilState != nullptr) {
            const auto &depth = *info.pDepthStencilState;
            pipeline->depthTest = depth.depthTestEnable == VK_TRUE;
            pipeline->depthWrite = depth.depthWriteEnable == VK_TRUE;
            pipeline->depthCompare = depth.depthCompareOp;
            pipeline->stencilTest = depth.stencilTestEnable == VK_TRUE;
            pipeline->front = depth.front;
            pipeline->back = depth.back;
        }
        if (const auto *rendering = FindIn<VkPipelineRenderingCreateInfo>(info.pNext,
                                                                          VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO)) {
            pipeline->colorCount = std::min(rendering->colorAttachmentCount, 8u);
            for (std::uint32_t i = 0; i < pipeline->colorCount; ++i) pipeline->colorFormats[i] = rendering->pColorAttachmentFormats[i];
            pipeline->depthFormat = rendering->depthAttachmentFormat;
            pipeline->stencilFormat = rendering->stencilAttachmentFormat;
        }
        if (info.pColorBlendState != nullptr) {
            const auto &blend = *info.pColorBlendState;
            for (std::uint32_t i = 0; i < std::min(blend.attachmentCount, 8u); ++i) pipeline->blend[i] = blend.pAttachments[i];
            std::copy(blend.blendConstants, blend.blendConstants + 4, pipeline->blendConstants);
        }
        if (info.pDynamicState != nullptr) {
            for (std::uint32_t i = 0; i < info.pDynamicState->dynamicStateCount; ++i) {
                switch (info.pDynamicState->pDynamicStates[i]) {
                case VK_DYNAMIC_STATE_DEPTH_BIAS: pipeline->dynamicDepthBias = true; break;
                case VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK: case VK_DYNAMIC_STATE_STENCIL_WRITE_MASK:
                    pipeline->dynamicStencilMasks = true;
                    break;
                case VK_DYNAMIC_STATE_STENCIL_REFERENCE: pipeline->dynamicStencilReference = true; break;
                case VK_DYNAMIC_STATE_BLEND_CONSTANTS: pipeline->dynamicBlendConstants = true; break;
                default: break;
                }
            }
        }
        pipelines[n] = pipeline;
        pipeline->identity = Identity(*pipeline, translation);
        std::vector<RenderKey> ahead;
        {
            std::lock_guard<std::mutex> lock(Variants().mutex);
            Variants().alive[pipeline->serial] = pipeline;
            if (!pipeline->failed) {
                const auto found = Variants().byIdentity.find(pipeline->identity);
                if (found != Variants().byIdentity.end()) ahead = found->second;
            }
        }
        // The variants draws made of it before: made now, in the background.
        if (!ahead.empty()) {
            const std::uint64_t serial = pipeline->serial;
            OnGpuThreadLater([serial, ahead = std::move(ahead)] {
                VkPipeline_T *alive = nullptr;
                {
                    std::lock_guard<std::mutex> lock(Variants().mutex);
                    const auto found = Variants().alive.find(serial);
                    if (found != Variants().alive.end()) alive = found->second;
                }
                if (alive == nullptr) return;
                for (const RenderKey &key : ahead) RenderPipeline(*alive, key, true);
            });
        }
    }
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateComputePipelines(VkDevice, VkPipelineCache, std::uint32_t count,
                                                        const VkComputePipelineCreateInfo *infos,
                                                        const VkAllocationCallbacks *, VkPipeline *pipelines) {
    for (std::uint32_t n = 0; n < count; ++n) {
        const VkComputePipelineCreateInfo &info = infos[n];
        auto *pipeline = new VkPipeline_T;
        pipeline->compute = true;
        pipeline->layout = info.layout;
        PipelineOptions options;
        options.bindlessTables = BindlessTables(info.layout);
        StageInput input;
        input.stage = ShaderStage::Compute;
        input.words = info.stage.module->words.data();
        input.wordCount = info.stage.module->words.size();
        input.entry = info.stage.pName;
        ReadSpecialization(info.stage.pSpecializationInfo, &options.specialization);
        pipeline->shaders = *Translate({input}, options);
        pipeline->failed = !pipeline->shaders.ok;
        pipelines[n] = pipeline;
    }
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyPipeline(VkDevice, VkPipeline pipeline, const VkAllocationCallbacks *) {
    if (pipeline == nullptr) return;
    ForgetObject(pipeline->serial);
    ReleaseOnGpuThread([pipeline] {
        {
            std::lock_guard<std::mutex> lock(Variants().mutex);
            Variants().alive.erase(pipeline->serial);
        }
        delete pipeline;
    });
}

}  // extern "C"

// --- WebGPU pipelines (GPU thread)

namespace vkweb {

namespace {

wgpu::CompareFunction Compare(VkCompareOp op) {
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

wgpu::StencilOperation StencilOp(VkStencilOp op) {
    switch (op) {
    case VK_STENCIL_OP_ZERO: return wgpu::StencilOperation::Zero;
    case VK_STENCIL_OP_REPLACE: return wgpu::StencilOperation::Replace;
    case VK_STENCIL_OP_INCREMENT_AND_CLAMP: return wgpu::StencilOperation::IncrementClamp;
    case VK_STENCIL_OP_DECREMENT_AND_CLAMP: return wgpu::StencilOperation::DecrementClamp;
    case VK_STENCIL_OP_INVERT: return wgpu::StencilOperation::Invert;
    case VK_STENCIL_OP_INCREMENT_AND_WRAP: return wgpu::StencilOperation::IncrementWrap;
    case VK_STENCIL_OP_DECREMENT_AND_WRAP: return wgpu::StencilOperation::DecrementWrap;
    default: return wgpu::StencilOperation::Keep;
    }
}

wgpu::BlendFactor Factor(VkBlendFactor factor) {
    using F = wgpu::BlendFactor;
    switch (factor) {
    case VK_BLEND_FACTOR_ZERO: return F::Zero;
    case VK_BLEND_FACTOR_ONE: return F::One;
    case VK_BLEND_FACTOR_SRC_COLOR: return F::Src;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR: return F::OneMinusSrc;
    case VK_BLEND_FACTOR_DST_COLOR: return F::Dst;
    case VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR: return F::OneMinusDst;
    case VK_BLEND_FACTOR_SRC_ALPHA: return F::SrcAlpha;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA: return F::OneMinusSrcAlpha;
    case VK_BLEND_FACTOR_DST_ALPHA: return F::DstAlpha;
    case VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA: return F::OneMinusDstAlpha;
    case VK_BLEND_FACTOR_CONSTANT_COLOR: case VK_BLEND_FACTOR_CONSTANT_ALPHA: return F::Constant;
    case VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR: case VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA:
        return F::OneMinusConstant;
    case VK_BLEND_FACTOR_SRC_ALPHA_SATURATE: return F::SrcAlphaSaturated;
    case VK_BLEND_FACTOR_SRC1_COLOR: return F::Src1;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR: return F::OneMinusSrc1;
    case VK_BLEND_FACTOR_SRC1_ALPHA: return F::Src1Alpha;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA: return F::OneMinusSrc1Alpha;
    default: return F::One;
    }
}

wgpu::BlendOperation BlendOp(VkBlendOp op) {
    switch (op) {
    case VK_BLEND_OP_SUBTRACT: return wgpu::BlendOperation::Subtract;
    case VK_BLEND_OP_REVERSE_SUBTRACT: return wgpu::BlendOperation::ReverseSubtract;
    case VK_BLEND_OP_MIN: return wgpu::BlendOperation::Min;
    case VK_BLEND_OP_MAX: return wgpu::BlendOperation::Max;
    default: return wgpu::BlendOperation::Add;
    }
}

wgpu::TextureViewDimension ViewDimension(WebBinding::Dim dim) {
    switch (dim) {
    case WebBinding::Dim::D1: return wgpu::TextureViewDimension::e1D;
    case WebBinding::Dim::D2Array: return wgpu::TextureViewDimension::e2DArray;
    case WebBinding::Dim::Cube: return wgpu::TextureViewDimension::Cube;
    case WebBinding::Dim::CubeArray: return wgpu::TextureViewDimension::CubeArray;
    case WebBinding::Dim::D3: return wgpu::TextureViewDimension::e3D;
    default: return wgpu::TextureViewDimension::e2D;
    }
}

wgpu::TextureFormat StorageFormat(std::uint32_t spirvFormat) {
    switch (spirvFormat) {
    case 1u: return wgpu::TextureFormat::RGBA32Float;   // Rgba32f
    case 2u: return wgpu::TextureFormat::RGBA16Float;   // Rgba16f
    case 3u: return wgpu::TextureFormat::R32Float;      // R32f
    case 4u: return wgpu::TextureFormat::RGBA8Unorm;    // Rgba8
    case 6u: return wgpu::TextureFormat::RG32Float;     // Rg32f
    case 33u: return wgpu::TextureFormat::R32Uint;      // R32ui
    case 24u: return wgpu::TextureFormat::R32Sint;      // R32i
    default: return wgpu::TextureFormat::RGBA8Unorm;
    }
}

wgpu::ShaderModule Module(const std::string &wgsl, const char *label) {
    wgpu::ShaderSourceWGSL source;
    source.code = wgsl.c_str();
    wgpu::ShaderModuleDescriptor desc;
    desc.nextInChain = &source;
    desc.label = label;
    return GpuDevice().CreateShaderModule(&desc);
}

}  // namespace

namespace {

bool VulkanDynamic(const VkPipeline_T &pipeline, const WebBinding &binding) {
    if (binding.source.kind == BindingSource::Kind::Push || binding.source.kind == BindingSource::Kind::Ndc) {
        return true;
    }
    if (binding.source.kind != BindingSource::Kind::Descriptor) return false;
    if (binding.source.set >= pipeline.layout->sets.size() || pipeline.layout->sets[binding.source.set] == nullptr) {
        return false;
    }
    const VkDescriptorSetLayoutBinding *layout = pipeline.layout->sets[binding.source.set]->Find(binding.source.binding);
    return layout != nullptr && (layout->descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC ||
                                 layout->descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC);
}

bool BufferBinding(const WebBinding &binding) {
    return binding.type == WebBinding::Type::UniformBuffer || binding.type == WebBinding::Type::StorageBuffer ||
           binding.type == WebBinding::Type::ReadOnlyStorageBuffer;
}

// Which plain buffer descriptors the pipeline binds with a dynamic offset
// (their offset then is the dynamic one): the renderer writes per-frame data
// at new offsets each frame, and a bind group that names an offset would be
// made again every frame. As many as the limits leave after Vulkan's own
// dynamic buffers.
const std::vector<std::uint8_t> &Promotions(const VkPipeline_T &pipeline) {
    std::lock_guard<std::mutex> lock(pipeline.promotedMutex);
    if (pipeline.promotedMade) return pipeline.promoted;
    const auto &bindings = pipeline.shaders.bindings;
    std::uint32_t uniforms = 0u, storages = 0u;
    for (const WebBinding &binding : bindings) {
        if (!BufferBinding(binding) || !VulkanDynamic(pipeline, binding)) continue;
        ++(binding.type == WebBinding::Type::UniformBuffer ? uniforms : storages);
    }
    pipeline.promoted.assign(bindings.size(), 0u);
    for (std::size_t i = 0; i < bindings.size(); ++i) {
        const WebBinding &binding = bindings[i];
        if (!BufferBinding(binding) || binding.source.kind != BindingSource::Kind::Descriptor ||
            VulkanDynamic(pipeline, binding)) {
            continue;
        }
        const bool uniform = binding.type == WebBinding::Type::UniformBuffer;
        std::uint32_t &count = uniform ? uniforms : storages;
        const std::uint32_t limit = uniform ? GpuLimits().maxDynamicUniformBuffersPerPipelineLayout
                                            : GpuLimits().maxDynamicStorageBuffersPerPipelineLayout;
        if (count >= limit) continue;
        ++count;
        pipeline.promoted[i] = 1u;
    }
    pipeline.promotedMade = true;
    return pipeline.promoted;
}

}  // namespace

bool PromotedBinding(const VkPipeline_T &pipeline, const WebBinding &binding) {
    static const bool off = std::getenv("FVW_NO_PROMOTE") != nullptr;
    if (off) return false;
    const auto &bindings = pipeline.shaders.bindings;
    if (bindings.empty() || &binding < bindings.data() || &binding >= bindings.data() + bindings.size()) return false;
    return Promotions(pipeline)[static_cast<std::size_t>(&binding - bindings.data())] != 0u;
}

bool DynamicBinding(const VkPipeline_T &pipeline, const WebBinding &binding) {
    return VulkanDynamic(pipeline, binding) || PromotedBinding(pipeline, binding);
}

const std::vector<wgpu::BindGroupLayout> &Layouts(VkPipeline_T &pipeline, std::uint64_t unfilterable) {
    const std::string key = std::to_string(unfilterable);
    auto found = pipeline.layouts.find(key);
    if (found != pipeline.layouts.end()) return found->second;
    const wgpu::ShaderStage visibility = pipeline.compute ? wgpu::ShaderStage::Compute
                                                          : wgpu::ShaderStage::Vertex | wgpu::ShaderStage::Fragment;
    std::uint32_t groups = 0u;
    for (const WebBinding &binding : pipeline.shaders.bindings) groups = std::max(groups, binding.group + 1u);
    std::vector<std::vector<wgpu::BindGroupLayoutEntry>> entries(groups);
    for (std::size_t i = 0; i < pipeline.shaders.bindings.size(); ++i) {
        const WebBinding &binding = pipeline.shaders.bindings[i];
        wgpu::BindGroupLayoutEntry entry;
        entry.binding = binding.binding;
        entry.visibility = visibility;
        if (!pipeline.compute && binding.stages != 0u) {
            entry.visibility = wgpu::ShaderStage::None;
            if (binding.stages & 1u) entry.visibility = entry.visibility | wgpu::ShaderStage::Vertex;
            if (binding.stages & 2u) entry.visibility = entry.visibility | wgpu::ShaderStage::Fragment;
        }
        // Storage written from fragment and vertex stages: WebGPU allows
        // writable storage in fragment (and compute) only.
        switch (binding.type) {
        case WebBinding::Type::Texture: {
            const bool unfilterableBinding = i < 64u && ((unfilterable >> i) & 1u) != 0u;
            entry.texture.viewDimension = ViewDimension(binding.dim);
            entry.texture.multisampled = binding.multisampled;
            switch (binding.sample) {
            case WebBinding::Sample::Depth: entry.texture.sampleType = wgpu::TextureSampleType::Depth; break;
            case WebBinding::Sample::Sint: entry.texture.sampleType = wgpu::TextureSampleType::Sint; break;
            case WebBinding::Sample::Uint: entry.texture.sampleType = wgpu::TextureSampleType::Uint; break;
            default:
                entry.texture.sampleType = unfilterableBinding || binding.multisampled
                        ? wgpu::TextureSampleType::UnfilterableFloat
                        : wgpu::TextureSampleType::Float;
            }
            break;
        }
        case WebBinding::Type::Sampler: {
            const WebBinding *texture = nullptr;
            std::size_t textureIndex = 0u;
            for (std::size_t k = 0; k < pipeline.shaders.bindings.size(); ++k) {
                const WebBinding &other = pipeline.shaders.bindings[k];
                if (other.group == binding.group && other.binding == binding.texture &&
                    other.type == WebBinding::Type::Texture) {
                    texture = &other;
                    textureIndex = k;
                }
            }
            const bool unfilterableTexture = texture != nullptr &&
                    (texture->sample != WebBinding::Sample::Float ||
                     (textureIndex < 64u && ((unfilterable >> textureIndex) & 1u) != 0u));
            entry.sampler.type = binding.comparison ? wgpu::SamplerBindingType::Comparison
                    : unfilterableTexture           ? wgpu::SamplerBindingType::NonFiltering
                                                    : wgpu::SamplerBindingType::Filtering;
            break;
        }
        case WebBinding::Type::UniformBuffer:
            entry.buffer.type = wgpu::BufferBindingType::Uniform;
            entry.buffer.hasDynamicOffset = DynamicBinding(pipeline, binding);
            break;
        case WebBinding::Type::StorageBuffer:
            entry.buffer.type = wgpu::BufferBindingType::Storage;
            entry.buffer.hasDynamicOffset = DynamicBinding(pipeline, binding);
            break;
        case WebBinding::Type::ReadOnlyStorageBuffer:
            entry.buffer.type = wgpu::BufferBindingType::ReadOnlyStorage;
            entry.buffer.hasDynamicOffset = DynamicBinding(pipeline, binding);
            break;
        case WebBinding::Type::StorageTexture:
            entry.storageTexture.access = binding.storageAccess == 2u ? wgpu::StorageTextureAccess::ReadWrite
                    : binding.storageAccess == 1u                    ? wgpu::StorageTextureAccess::ReadOnly
                                                                     : wgpu::StorageTextureAccess::WriteOnly;
            entry.storageTexture.format = StorageFormat(binding.storageFormat);
            entry.storageTexture.viewDimension = ViewDimension(binding.dim);
            break;
        }
        entries[binding.group].push_back(entry);
    }
    // Over WebGPU's per-stage texture limit: say which (bindless index offsets).
    for (std::uint8_t stage : {std::uint8_t(1u), std::uint8_t(2u)}) {
        std::uint32_t textures = 0u;
        for (const WebBinding &binding : pipeline.shaders.bindings) {
            if (binding.type == WebBinding::Type::Texture && (binding.stages & stage)) ++textures;
        }
        if (textures > GpuLimits().maxSampledTexturesPerShaderStage) {
            std::string list;
            for (const WebBinding &binding : pipeline.shaders.bindings) {
                if (binding.type != WebBinding::Type::Texture || !(binding.stages & stage)) continue;
                list += " " + std::string(binding.source.indexInPush ? "p" : "u") + std::to_string(binding.source.indexOffset) +
                        "/" + std::to_string(static_cast<int>(binding.dim)) + std::to_string(static_cast<int>(binding.sample));
            }
            std::fprintf(stderr, "vkweb: %u textures in stage %u:%s\n", textures, stage, list.c_str());
            // Drawn with, it would spoil the whole submission: its draws are left out.
            pipeline.failed = true;
        }
    }
    std::vector<wgpu::BindGroupLayout> layouts;
    for (std::uint32_t group = 0; group < groups; ++group) {
        wgpu::BindGroupLayoutDescriptor desc;
        desc.entryCount = entries[group].size();
        desc.entries = entries[group].data();
        layouts.push_back(GpuDevice().CreateBindGroupLayout(&desc));
    }
    return pipeline.layouts.emplace(key, std::move(layouts)).first->second;
}

wgpu::RenderPipeline RenderPipeline(VkPipeline_T &pipeline, const RenderKey &key, bool ahead) {
    const std::string name = key.String();
    const auto found = pipeline.variants.find(name);
    if (found != pipeline.variants.end()) return found->second;
    if (ahead && !pipeline.ahead.insert(name).second) return nullptr;
    if (!pipeline.vertex) {
        pipeline.vertex = Module(pipeline.shaders.wgsl[0], "vertex");
        if (pipeline.shaders.wgsl.size() > 1u) pipeline.fragment = Module(pipeline.shaders.wgsl[1], "fragment");
    }
    const std::vector<wgpu::BindGroupLayout> &layouts = Layouts(pipeline, key.unfilterable);
    if (pipeline.failed) return nullptr;
    wgpu::PipelineLayoutDescriptor layoutDesc;
    layoutDesc.bindGroupLayoutCount = layouts.size();
    layoutDesc.bindGroupLayouts = layouts.data();
    const wgpu::PipelineLayout layout = GpuDevice().CreatePipelineLayout(&layoutDesc);

    wgpu::RenderPipelineDescriptor desc;
    desc.layout = layout;
    // Vertex buffers: the Vulkan bindings the shader's live inputs read, in
    // order, become WebGPU slots (VertexSlots).
    const std::vector<std::uint32_t> &slots = VertexSlots(pipeline);
    std::vector<wgpu::VertexBufferLayout> buffers;
    std::vector<std::vector<wgpu::VertexAttribute>> attributes(slots.size());
    const auto &live = pipeline.shaders.vertexInputs;
    for (std::size_t slot = 0; slot < slots.size(); ++slot) {
        const VkVertexInputBindingDescription *binding = nullptr;
        for (const auto &candidate : pipeline.vertexBindings) {
            if (candidate.binding == slots[slot]) binding = &candidate;
        }
        for (const auto &attribute : pipeline.vertexAttributes) {
            if (attribute.binding != slots[slot]) continue;
            if (std::find(live.begin(), live.end(), attribute.location) == live.end()) continue;
            wgpu::VertexAttribute out;
            out.format = attribute.format == VK_FORMAT_A2B10G10R10_SNORM_PACK32 ? wgpu::VertexFormat::Uint32
                                                                              : VertexFormat(attribute.format);
            out.offset = attribute.offset;
            out.shaderLocation = attribute.location;
            if (out.format == wgpu::VertexFormat(0)) {
                std::fprintf(stderr, "vkweb: vertex format %d has no WebGPU form\n", static_cast<int>(attribute.format));
                continue;
            }
            attributes[slot].push_back(out);
        }
        wgpu::VertexBufferLayout layoutOut;
        layoutOut.arrayStride = binding->stride;
        layoutOut.stepMode = binding->inputRate == VK_VERTEX_INPUT_RATE_INSTANCE ? wgpu::VertexStepMode::Instance
                                                                                : wgpu::VertexStepMode::Vertex;
        layoutOut.attributeCount = attributes[slot].size();
        layoutOut.attributes = attributes[slot].data();
        buffers.push_back(layoutOut);
    }
    desc.vertex.module = pipeline.vertex;
    desc.vertex.entryPoint = "main";
    desc.vertex.bufferCount = buffers.size();
    desc.vertex.buffers = buffers.data();
    switch (pipeline.topology) {
    case VK_PRIMITIVE_TOPOLOGY_POINT_LIST: desc.primitive.topology = wgpu::PrimitiveTopology::PointList; break;
    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST: desc.primitive.topology = wgpu::PrimitiveTopology::LineList; break;
    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP: desc.primitive.topology = wgpu::PrimitiveTopology::LineStrip; break;
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP: desc.primitive.topology = wgpu::PrimitiveTopology::TriangleStrip; break;
    default: desc.primitive.topology = wgpu::PrimitiveTopology::TriangleList; break;
    }
    const bool strip = desc.primitive.topology == wgpu::PrimitiveTopology::LineStrip ||
            desc.primitive.topology == wgpu::PrimitiveTopology::TriangleStrip;
    if (strip && key.indexType != 0u) {
        desc.primitive.stripIndexFormat = key.indexType == 1u ? wgpu::IndexFormat::Uint16 : wgpu::IndexFormat::Uint32;
    }
    // Clip-space y is flipped in the shader when the viewport is not: the
    // winding flips with it.
    const bool ccw = (pipeline.frontFace == VK_FRONT_FACE_COUNTER_CLOCKWISE) != key.flipped;
    desc.primitive.frontFace = ccw ? wgpu::FrontFace::CCW : wgpu::FrontFace::CW;
    desc.primitive.cullMode = pipeline.cull == VK_CULL_MODE_FRONT_BIT ? wgpu::CullMode::Front
            : pipeline.cull == VK_CULL_MODE_BACK_BIT                   ? wgpu::CullMode::Back
                                                                        : wgpu::CullMode::None;
    if (pipeline.cull == VK_CULL_MODE_FRONT_AND_BACK) desc.primitive.cullMode = wgpu::CullMode::None;
    desc.primitive.unclippedDepth = pipeline.depthClamp && GpuHasFeature(wgpu::FeatureName::DepthClipControl);

    wgpu::DepthStencilState depthStencil;
    const VkFormat depthFormat = pipeline.depthFormat != VK_FORMAT_UNDEFINED ? pipeline.depthFormat : pipeline.stencilFormat;
    if (depthFormat != VK_FORMAT_UNDEFINED) {
        const FormatInfo format = Format(depthFormat);
        depthStencil.format = format.format;
        depthStencil.depthWriteEnabled = pipeline.depthTest && pipeline.depthWrite && format.depth
                ? wgpu::OptionalBool::True : wgpu::OptionalBool::False;
        depthStencil.depthCompare = pipeline.depthTest && format.depth ? Compare(pipeline.depthCompare)
                                                                       : wgpu::CompareFunction::Always;
        if (pipeline.stencilTest && format.stencil) {
            auto face = [](const VkStencilOpState &state) {
                wgpu::StencilFaceState out;
                out.compare = Compare(state.compareOp);
                out.failOp = StencilOp(state.failOp);
                out.depthFailOp = StencilOp(state.depthFailOp);
                out.passOp = StencilOp(state.passOp);
                return out;
            };
            depthStencil.stencilFront = face(pipeline.front);
            depthStencil.stencilBack = face(pipeline.back);
            depthStencil.stencilReadMask = pipeline.dynamicStencilMasks ? key.stencilCompareMask : pipeline.front.compareMask;
            depthStencil.stencilWriteMask = pipeline.dynamicStencilMasks ? key.stencilWriteMask : pipeline.front.writeMask;
        }
        if (pipeline.depthBiasEnable && format.depth) {
            const float *bias = pipeline.dynamicDepthBias ? key.depthBias : pipeline.depthBias;
            depthStencil.depthBias = static_cast<std::int32_t>(std::lround(bias[0]));
            depthStencil.depthBiasClamp = bias[1];
            depthStencil.depthBiasSlopeScale = bias[2];
        }
        desc.depthStencil = &depthStencil;
    }
    desc.multisample.count = pipeline.samples;
    desc.multisample.mask = pipeline.sampleMask;
    desc.multisample.alphaToCoverageEnabled = pipeline.alphaToCoverage;

    wgpu::FragmentState fragment;
    std::vector<wgpu::ColorTargetState> targets(pipeline.colorCount);
    std::vector<wgpu::BlendState> blends(pipeline.colorCount);
    std::vector<wgpu::ConstantEntry> constants;
    for (const auto &constant : key.constants) {
        wgpu::ConstantEntry entry;
        entry.key = constant.first.c_str();
        entry.value = constant.second;
        constants.push_back(entry);
    }
    if (pipeline.fragment) {
        for (std::uint32_t i = 0; i < pipeline.colorCount; ++i) {
            const VkPipelineColorBlendAttachmentState &blend = pipeline.blend[i];
            targets[i].format = pipeline.colorFormats[i] == VK_FORMAT_UNDEFINED
                    ? wgpu::TextureFormat::Undefined : Format(pipeline.colorFormats[i]).format;
            wgpu::ColorWriteMask mask = wgpu::ColorWriteMask::None;
            if (blend.colorWriteMask & VK_COLOR_COMPONENT_R_BIT) mask = mask | wgpu::ColorWriteMask::Red;
            if (blend.colorWriteMask & VK_COLOR_COMPONENT_G_BIT) mask = mask | wgpu::ColorWriteMask::Green;
            if (blend.colorWriteMask & VK_COLOR_COMPONENT_B_BIT) mask = mask | wgpu::ColorWriteMask::Blue;
            if (blend.colorWriteMask & VK_COLOR_COMPONENT_A_BIT) mask = mask | wgpu::ColorWriteMask::Alpha;
            targets[i].writeMask = mask;
            if (blend.blendEnable) {
                auto component = [](VkBlendFactor source, VkBlendFactor destination, VkBlendOp op) {
                    wgpu::BlendComponent out;
                    out.operation = BlendOp(op);
                    out.srcFactor = out.operation == wgpu::BlendOperation::Min || out.operation == wgpu::BlendOperation::Max
                            ? wgpu::BlendFactor::One : Factor(source);
                    out.dstFactor = out.operation == wgpu::BlendOperation::Min || out.operation == wgpu::BlendOperation::Max
                            ? wgpu::BlendFactor::One : Factor(destination);
                    return out;
                };
                blends[i].color = component(blend.srcColorBlendFactor, blend.dstColorBlendFactor, blend.colorBlendOp);
                blends[i].alpha = component(blend.srcAlphaBlendFactor, blend.dstAlphaBlendFactor, blend.alphaBlendOp);
                targets[i].blend = &blends[i];
            }
        }
        fragment.module = pipeline.fragment;
        fragment.entryPoint = "main";
        fragment.targetCount = targets.size();
        fragment.targets = targets.data();
        fragment.constantCount = constants.size();
        fragment.constants = constants.data();
        desc.fragment = &fragment;
    }
    desc.vertex.constantCount = constants.size();
    desc.vertex.constants = constants.data();
    if (ahead) {
        const std::uint64_t serial = pipeline.serial;
        GpuDevice().CreateRenderPipelineAsync(
                &desc, wgpu::CallbackMode::AllowSpontaneous,
                [serial, name](wgpu::CreatePipelineAsyncStatus status, wgpu::RenderPipeline made, wgpu::StringView) {
            if (status != wgpu::CreatePipelineAsyncStatus::Success) return;
            VkPipeline_T *alive = nullptr;
            {
                std::lock_guard<std::mutex> lock(Variants().mutex);
                const auto found = Variants().alive.find(serial);
                if (found != Variants().alive.end()) alive = found->second;
            }
            if (alive != nullptr) alive->variants.emplace(name, std::move(made));
        });
        return nullptr;
    }
    if (!pipeline.identity.empty()) {
        std::lock_guard<std::mutex> lock(Variants().mutex);
        auto &kept = Variants().byIdentity[pipeline.identity];
        if (std::find(kept.begin(), kept.end(), key) == kept.end()) {
            kept.push_back(key);
            ++cacheGeneration;
        }
    }
    GpuDevice().PushErrorScope(wgpu::ErrorFilter::Validation);
    wgpu::RenderPipeline made = GpuDevice().CreateRenderPipeline(&desc);
    GpuDevice().PopErrorScope(wgpu::CallbackMode::AllowSpontaneous,
                              [](wgpu::PopErrorScopeStatus, wgpu::ErrorType type, wgpu::StringView message) {
        if (type != wgpu::ErrorType::NoError) {
            std::fprintf(stderr, "vkweb: render pipeline: %.*s\n", static_cast<int>(message.length), message.data);
        }
    });
    pipeline.variants.emplace(name, made);
    return made;
}

wgpu::ComputePipeline ComputePipeline(VkPipeline_T &pipeline) {
    const auto found = pipeline.computeVariants.find("");
    if (found != pipeline.computeVariants.end()) return found->second;
    if (!pipeline.computeModule) pipeline.computeModule = Module(pipeline.shaders.wgsl[0], "compute");
    const std::vector<wgpu::BindGroupLayout> &layouts = Layouts(pipeline, 0u);
    wgpu::PipelineLayoutDescriptor layoutDesc;
    layoutDesc.bindGroupLayoutCount = layouts.size();
    layoutDesc.bindGroupLayouts = layouts.data();
    wgpu::ComputePipelineDescriptor desc;
    desc.layout = GpuDevice().CreatePipelineLayout(&layoutDesc);
    desc.compute.module = pipeline.computeModule;
    desc.compute.entryPoint = "main";
    wgpu::ComputePipeline made = GpuDevice().CreateComputePipeline(&desc);
    pipeline.computeVariants.emplace("", made);
    return made;
}

const std::vector<std::uint32_t> &VertexSlots(VkPipeline_T &pipeline) {
    if (pipeline.slotsMade) return pipeline.slots;
    const auto &live = pipeline.shaders.vertexInputs;
    for (const auto &binding : pipeline.vertexBindings) {
        bool used = false;
        for (const auto &attribute : pipeline.vertexAttributes) {
            used = used || (attribute.binding == binding.binding &&
                            std::find(live.begin(), live.end(), attribute.location) != live.end());
        }
        if (used) pipeline.slots.push_back(binding.binding);
    }
    pipeline.slotsMade = true;
    return pipeline.slots;
}

std::string RenderKey::String() const {
    std::string out = std::to_string(flipped) + "/" + std::to_string(indexType) + "/" + std::to_string(unfilterable) +
            "/" + std::to_string(stencilCompareMask) + "/" + std::to_string(stencilWriteMask);
    for (float bias : depthBias) out += "/" + std::to_string(bias);
    for (const auto &constant : constants) out += "|" + constant.first + "=" + std::to_string(constant.second);
    return out;
}

}  // namespace vkweb

namespace vkweb {

void LoadTranslations(const std::uint8_t *bytes, std::size_t size) {
    Reader r{bytes, bytes + size};
    if (r.U32() != kTranslationsMagic) return;
    const std::uint32_t count = r.U32();
    {
        std::lock_guard<std::mutex> lock(Translations().mutex);
        for (std::uint32_t i = 0; r.ok && i < count; ++i) {
            std::string key = r.Text();
            auto shaders = std::make_shared<PipelineShaders>();
            if (!Read(r, shaders.get())) return;
            Translations().entries.emplace(std::move(key), std::move(shaders));
        }
    }
    if (r.U32() != kVariantsMagic || !r.ok) return;
    const std::uint32_t records = r.U32();
    std::lock_guard<std::mutex> lock(Variants().mutex);
    for (std::uint32_t i = 0; r.ok && i < records; ++i) {
        std::string identity = r.Text();
        const std::uint32_t keys = r.U32();
        std::vector<RenderKey> read;
        for (std::uint32_t k = 0; r.ok && k < keys; ++k) {
            RenderKey key;
            key.flipped = r.U32() != 0u;
            key.indexType = r.U32();
            key.unfilterable = r.U32();
            key.unfilterable |= std::uint64_t(r.U32()) << 32u;
            key.stencilCompareMask = r.U32();
            key.stencilWriteMask = r.U32();
            for (float &bias : key.depthBias) {
                const std::uint32_t raw = r.U32();
                std::memcpy(&bias, &raw, 4u);
            }
            const std::uint32_t constants = r.U32();
            for (std::uint32_t c = 0; r.ok && c < constants; ++c) {
                std::string name = r.Text();
                std::uint64_t raw = r.U32();
                raw |= std::uint64_t(r.U32()) << 32u;
                double value;
                std::memcpy(&value, &raw, 8u);
                key.constants.emplace_back(std::move(name), value);
            }
            read.push_back(std::move(key));
        }
        if (!r.ok) break;
        auto &kept = Variants().byIdentity[identity];
        for (RenderKey &key : read) {
            if (std::find(kept.begin(), kept.end(), key) == kept.end()) kept.push_back(std::move(key));
        }
    }
}

std::uint64_t TranslationsGeneration() { return cacheGeneration.load(); }

void SaveTranslations(std::vector<std::uint8_t> *out) {
    std::lock_guard<std::mutex> lock(Translations().mutex);
    std::vector<const std::pair<const std::string, std::shared_ptr<const PipelineShaders>> *> kept;
    for (const auto &entry : Translations().entries) {
        if (entry.second->ok) kept.push_back(&entry);
    }
    std::sort(kept.begin(), kept.end(), [](const auto *a, const auto *b) { return a->first < b->first; });
    out->clear();
    Writer w{out};
    w.U32(kTranslationsMagic);
    w.U32(static_cast<std::uint32_t>(kept.size()));
    for (const auto *entry : kept) {
        w.Text(entry->first);
        Write(w, *entry->second);
    }
    // Then the variants draws made.
    std::lock_guard<std::mutex> variantsLock(Variants().mutex);
    std::vector<const std::pair<const std::string, std::vector<RenderKey>> *> records;
    for (const auto &entry : Variants().byIdentity) records.push_back(&entry);
    std::sort(records.begin(), records.end(), [](const auto *a, const auto *b) { return a->first < b->first; });
    w.U32(kVariantsMagic);
    w.U32(static_cast<std::uint32_t>(records.size()));
    const auto bits = [](float value) {
        std::uint32_t out;
        std::memcpy(&out, &value, 4u);
        return out;
    };
    for (const auto *record : records) {
        w.Text(record->first);
        w.U32(static_cast<std::uint32_t>(record->second.size()));
        for (const RenderKey &key : record->second) {
            w.U32(key.flipped);
            w.U32(key.indexType);
            w.U32(static_cast<std::uint32_t>(key.unfilterable));
            w.U32(static_cast<std::uint32_t>(key.unfilterable >> 32u));
            w.U32(key.stencilCompareMask);
            w.U32(key.stencilWriteMask);
            for (float bias : key.depthBias) w.U32(bits(bias));
            w.U32(static_cast<std::uint32_t>(key.constants.size()));
            for (const auto &[name, value] : key.constants) {
                w.Text(name);
                std::uint64_t raw;
                std::memcpy(&raw, &value, 8u);
                w.U32(static_cast<std::uint32_t>(raw));
                w.U32(static_cast<std::uint32_t>(raw >> 32u));
            }
        }
    }
}

}  // namespace vkweb
