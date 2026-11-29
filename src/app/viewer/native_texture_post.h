#pragma once

#include "app/viewer/native_main_raster.h"
#include "app/viewer/native_texture_blur.h"
#include "app/viewer/native_texture_post_shader.h"
#include "app/vk/gpu.h"

#include <cstddef>
#include <stdexcept>

namespace foreverviewer {

// GPU-resident TexRender_Gutter / TexRender_BlurHV. Caller-owned RGBA8 source
// storage keeps its identity; scratch is shared serially between captures.
// Apply restores the draw state and target it changes.
class NativeTexturePost {
public:
    explicit NativeTexturePost(vk::Gpu &gpu) : gpu_(gpu) {}
    NativeTexturePost(const NativeTexturePost &) = delete;
    NativeTexturePost &operator=(const NativeTexturePost &) = delete;
    ~NativeTexturePost() {
        if (scratch_) gpu_.DestroyTexture(scratch_);
        if (indices_) gpu_.DestroyBuffer(indices_);
    }
    void Apply(vk::TextureId source, unsigned width, unsigned height,
            const std::array<std::uint32_t, 2> &flags, bool sourceFlipped) {
        const unsigned gutter = std::min(flags[1] & 0xffu, 2u);
        const unsigned blur = (flags[0] >> 14u) & 0xffu;
        if (!gutter && blur <= 1u) return;
        if (!source || !width || !height)
            throw std::runtime_error("Native texture post-processing requires a valid target");
        Prepare(width, height);
        vk::DrawState &state = gpu_.Main();
        const auto saved = state.Save();
        const vk::PassTarget target = gpu_.CurrentTarget();
        state.TopOrigin(false);
        state.ZeroToOneDepth(true);
        state.Viewport(0.5f, 0.5f, static_cast<float>(width), static_cast<float>(height));
        state.Depth(false, false);
        state.Stencil(false);
        state.Cull(VK_CULL_MODE_NONE);
        state.Scissor(false);
        state.ClipPlanes(0u);
        state.ColorMask(true, true, true, true);
        state.Blend(false, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE);
        vk::TextureId current = source, other = scratch_;
        for (unsigned pass = 0; pass < gutter; ++pass) {
            Draw(current, other, NativeTexturePostQuad(width, height, true, false, false), true, {});
            std::swap(current, other);
        }
        if (blur > 1u) {
            const auto taps = NativeTextureBlurTaps(blur);
            const unsigned mask = (flags[1] >> 11u) & 15u;
            for (unsigned axis = 0; axis < 2; ++axis) {
                state.ColorMask(axis == 0 || (mask & 1u), axis == 0 || (mask & 2u),
                        axis == 0 || (mask & 4u), axis == 0 || (mask & 8u));
                for (std::size_t first = 0; first < taps.size(); first += 4u) {
                    std::array<float, 4> weights{}, biases{{0.5f, 0.5f, 0.5f, 0.5f}};
                    for (unsigned index = 0; index < 4u && first + index < taps.size(); ++index) {
                        weights[index] = taps[first + index].weight;
                        biases[index] = taps[first + index].bias;
                    }
                    state.Blend(first != 0u, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE);
                    Draw(axis == 0 ? current : other, axis == 0 ? other : current,
                            NativeTexturePostQuad(width, height, false, axis == 0 && sourceFlipped,
                                    axis != 0 && sourceFlipped, biases, axis != 0), false, weights);
                }
            }
        }
        if (current != source) {
            // A single gutter pass leaves the result in scratch. Copy without
            // filtering or changing the source's identity.
            gpu_.CopyImage(gpu_.ImageOf(current), 0u, 0u, 0, 0, gpu_.ImageOf(source), 0u, 0u, 0, 0, width, height);
        }
        state.Restore(saved);
        gpu_.SetTarget(target);
    }

private:
    vk::Gpu &gpu_;
    vk::TextureId scratch_ = 0;
    vk::BufferId indices_ = 0;
    std::array<std::unique_ptr<vk::Program>, 2> programs_{};
    std::array<vk::Constant, 2> weights_{}, textures_{};
    std::array<vk::SamplerDesc, 2> samplers_{};
    unsigned width_ = 0, height_ = 0;

    void Prepare(unsigned width, unsigned height) {
        if (!programs_[0]) {
            for (unsigned index = 0; index < 2; ++index) {
                vk::ProgramSources sources;
                sources.name = "native texture post";
                sources.vertex = NativeTexturePostVertexShader();
                sources.fragment = NativeTexturePostFragmentShader(index == 0);
                std::string error;
                programs_[index] = vk::Program::Build(gpu_.GetDevice(), sources, &error);
                if (!programs_[index]) throw std::runtime_error("Native texture post shader: " + error);
                weights_[index] = programs_[index]->Uniform("uWeights");
                textures_[index] = programs_[index]->Sampler("uSource");
                vk::SamplerDesc &sampler = samplers_[index];
                sampler.minFilter = sampler.magFilter = index == 0 ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
                sampler.addressU = sampler.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                sampler.mipmaps = false;
            }
            constexpr std::array<unsigned short, 6> indices{{0, 1, 2, 1, 3, 2}};
            indices_ = gpu_.CreateBuffer(sizeof indices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, vk::MemoryUse::Device,
                                         indices.data());
        }
        if (width != width_ || height != height_) {
            if (scratch_) gpu_.DestroyTexture(scratch_);
            vk::ImageDesc desc;
            desc.format = VK_FORMAT_R8G8B8A8_UNORM;
            desc.width = width;
            desc.height = height;
            desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            scratch_ = gpu_.CreateTexture(desc, "texture post scratch");
            width_ = width; height_ = height;
        }
    }

    void Draw(vk::TextureId source, vk::TextureId destination,
            const std::array<NativeTexturePostVertex, 4> &vertices, bool gutter, const std::array<float, 4> &weights) {
        const unsigned index = gutter ? 0u : 1u;
        vk::PassTarget target;
        target.colors[0] = &gpu_.ImageOf(destination);
        target.colorCount = 1u;
        gpu_.SetTarget(target);
        vk::DrawState &state = gpu_.Main();
        state.UseProgram(programs_[index].get());
        state.SetTexture(textures_[index], source, samplers_[index]);
        state.SetFloats(weights_[index], weights.data(), 4u);
        const vk::RingSpan stream = state.Stream(vertices.data(), sizeof vertices);
        vk::VertexInputState &input = state.Vertices();
        input.Clear();
        input.Binding(0u, stream.buffer, stream.offset, sizeof(NativeTexturePostVertex));
        for (unsigned attribute = 0; attribute < 6; ++attribute) {
            const auto offset = attribute == 0 ? 0u
                    : offsetof(NativeTexturePostVertex, coordinates) + (attribute - 1u) * sizeof(std::array<float, 2>);
            input.Attribute(attribute, 0u, attribute == 0 ? VK_FORMAT_R32G32B32A32_SFLOAT : VK_FORMAT_R32G32_SFLOAT,
                            static_cast<std::uint32_t>(offset));
        }
        input.indexBuffer = gpu_.Handle(indices_);
        input.indexType = VK_INDEX_TYPE_UINT16;
        state.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        state.DrawIndexed(6u);
    }
};

}  // namespace foreverviewer
