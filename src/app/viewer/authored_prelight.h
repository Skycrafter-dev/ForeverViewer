#pragma once

#include "app/viewer/authored_shader_pipeline.h"
#include "app/viewer/authored_shader_geometry.h"
#include <forevervalidator/experimental/physics_sandbox_types.h>

namespace foreverviewer {

// The base PreLight pass has no projector specialization. ProjectorInShaderCreate
// (009c07f0) loads a different shader in context | 0x10, not this base program.
class AuthoredPreLight {
public:
    using Material = forevervalidator::experimental::PhysicsSandboxRenderMaterial;
    static bool Supports(const Material &material);
    static std::unique_ptr<AuthoredPreLight> Create(vk::Gpu &gpu, const Material &material,
            const std::string &vertexCommon, const std::string &pixelCommon,
            std::string *error);
    ~AuthoredPreLight();
    AuthoredPreLight(const AuthoredPreLight &) = delete;
    AuthoredPreLight &operator=(const AuthoredPreLight &) = delete;

    struct Stream {
        VkBuffer buffer = VK_NULL_HANDLE;
        std::uint32_t stride = 0;
        std::size_t offset = 0;
    };
    struct Draw {
        std::array<std::array<float, 4>, 4> cameraRows{};
        Stream position, color, uv;
        bool packedColor = false;
        VkBuffer indices = VK_NULL_HANDLE;
        vk::TextureId diffuse = 0;
        std::optional<vk::SamplerDesc> sampler;
        std::uint32_t count = 0;
        AuthoredShaderAlphaTest alphaTest;
    };
    // The caller owns raster/depth/blend state and native-oriented Diffuse.
    // POSITION is float3 (implicit w=1), COLOR0 is float4 or normalized BGRA8,
    // TEXCOORD0 is float2. Attribute locations come from compiled semantics.
    bool DrawElements(const Draw &draw, std::string *error);
    const CompiledAuthoredShaderPair &Shaders() const { return pipeline_->Shaders(); }

private:
    AuthoredPreLight() = default;
    vk::Gpu *gpu_ = nullptr;
    std::unique_ptr<AuthoredShaderPipeline> pipeline_;
    std::unique_ptr<AuthoredShaderGeometry> geometry_;
    std::array<NativeAuthoredBindings, 2> bindings_;
};

} // namespace foreverviewer
