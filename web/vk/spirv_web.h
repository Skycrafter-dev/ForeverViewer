#pragma once

// SPIR-V written for ForeverViewer's Vulkan layer, made WGSL for WebGPU.
//
// The layer's shaders read every texture through one bindless table
// (descriptor arrays at set 0, indexed by a uint the draw writes into its
// constant block or push constants), take push constants, and specialize
// uniforms with constant ids. WebGPU has none of that, so each pipeline's
// stages are rewritten together before Tint makes them WGSL:
// - specialization constants take the pipeline's values, and the code they
//   rule out is removed (with it, the textures it read);
// - each texture read through the table becomes a binding of its own, fed at
//   draw time with the table entry the index names (BindingSource::Bindless);
// - push constants become a read-only storage buffer (group 3, binding 0);
// - Vulkan's y-down clip space becomes WebGPU's y-up (group 3, binding 1
//   holds the sign, which the draw's viewport decides), and GL's -1..1 clip
//   depth 0..1 where the pipeline asks for it;
// - descriptor set s, binding b becomes group s, binding 2b (2b + 1 for the
//   sampler of a combined image sampler).

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace vkweb {

enum class ShaderStage : std::uint8_t { Vertex, Fragment, Compute };

// Where a WebGPU binding's resource comes from when a draw or dispatch binds it.
struct BindingSource {
    enum class Kind : std::uint8_t {
        Descriptor,  // set/binding/element of the bound descriptor sets
        Bindless,    // the table at set/binding, at the index read from memory
        Push,        // the push constants (group 3, binding 0)
        Ndc,         // the clip-space transform (group 3, binding 1)
    } kind = Kind::Descriptor;
    std::uint32_t set = 0u, binding = 0u, element = 0u;
    // Bindless: where the index is: in the push constants, or in the
    // uniform buffer bound at indexSet/indexBinding, `indexOffset` bytes in.
    bool indexInPush = false;
    std::uint32_t indexSet = 0u, indexBinding = 0u, indexOffset = 0u;
    // Bindless reads folded into one array texture (over WebGPU's texture
    // limit): layer k is the table entry at layerOffsets[k] (indexOffset
    // unused). The textures must be alike (format, size).
    std::vector<std::uint32_t> layerOffsets;
};

struct WebBinding {
    std::uint32_t group = 0u, binding = 0u;
    enum class Type : std::uint8_t {
        Texture, Sampler, UniformBuffer, StorageBuffer, ReadOnlyStorageBuffer, StorageTexture,
    } type = Type::Texture;
    // Textures: SPIR-V image facts.
    enum class Dim : std::uint8_t { D1, D2, D2Array, Cube, CubeArray, D3 } dim = Dim::D2;
    enum class Sample : std::uint8_t { Float, Depth, Sint, Uint } sample = Sample::Float;
    bool multisampled = false;
    // Samplers: compare (the paired texture is a depth texture read with a
    // reference) or not; the texture binding it pairs with.
    bool comparison = false;
    std::uint32_t texture = 0u;
    // Storage textures: the SPIR-V image format (spv::ImageFormat), and
    // whether the shader reads and writes them (0 write, 1 read, 2 both).
    std::uint32_t storageFormat = 0u;
    std::uint8_t storageAccess = 0u;
    // The stages that read it: bit 0 vertex, 1 fragment, 2 compute.
    std::uint8_t stages = 0u;
    BindingSource source;
};

struct StageInput {
    ShaderStage stage = ShaderStage::Vertex;
    const std::uint32_t *words = nullptr;
    std::size_t wordCount = 0u;
    std::string entry = "main";
};

struct PipelineOptions {
    // constant_id -> value bits (VkSpecializationInfo).
    std::map<std::uint32_t, std::uint32_t> specialization;
    // GL's -1..1 clip depth (VK_EXT_depth_clip_control negativeOneToOne).
    bool negativeOneToOneDepth = false;
    // Which descriptor bindings are the bindless table (set << 16 | binding);
    // others are ordinary descriptors.
    std::vector<std::uint32_t> bindlessTables;
    // Vertex inputs fed in a format WebGPU lacks, read as a uint and
    // decoded in the shader: location -> format (VertexDecode).
    std::map<std::uint32_t, std::uint32_t> vertexDecode;
    // WebGPU's sampled textures per stage: bindless reads of an array of
    // indices fold into array textures to stay within it.
    std::uint32_t maxTexturesPerStage = 16u;
};

// Vertex input formats decoded in shaders.
enum VertexDecode : std::uint32_t { DecodeSnorm1010102 = 1u };

struct PipelineShaders {
    bool ok = false;
    std::string error;
    std::vector<std::string> wgsl;  // per stage input, in order
    std::vector<WebBinding> bindings;
    bool usesNdc = false;
    // Reads gl_BaseInstance, gl_BaseVertex or gl_DrawID (the draw block's
    // per-draw words): each draw writes its own.
    bool usesDrawParameters = false;
    // The vertex stage's inputs (locations) after dead code is gone.
    std::vector<std::uint32_t> vertexInputs;
    double milliseconds = 0.0;
};

PipelineShaders TranslatePipeline(const std::vector<StageInput> &stages, const PipelineOptions &options);

}  // namespace vkweb
