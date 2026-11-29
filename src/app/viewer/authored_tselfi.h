#pragma once

#include "app/viewer/authored_shader_pipeline.h"
#include "app/viewer/authored_shader_geometry.h"
#include <forevervalidator/experimental/physics_sandbox_types.h>

namespace foreverviewer {

// Base TSelfI PX2. Projectors are separate context-|0x10 passes, not a
// specialization selected by this main-camera consumer.
class AuthoredTSelfI {
public:
    using Material = forevervalidator::experimental::PhysicsSandboxRenderMaterial;
    static bool Supports(const Material &material);
    static std::unique_ptr<AuthoredTSelfI> Create(vk::Gpu &gpu, const Material &material,
            const std::string &vertexCommon, const std::string &pixelCommon,
            std::string *error);
    ~AuthoredTSelfI();
    AuthoredTSelfI(const AuthoredTSelfI &) = delete;
    AuthoredTSelfI &operator=(const AuthoredTSelfI &) = delete;

    struct Stream {
        VkBuffer buffer = VK_NULL_HANDLE;
        std::uint32_t stride = 0;
        std::size_t offset = 0;
    };
    struct Draw {
        std::array<std::array<float, 4>, 4> cameraRows{};
        std::array<std::array<float, 4>, 2> cloudRows{};
        Stream position, normal, uv;
        VkBuffer indices = VK_NULL_HANDLE;
        vk::TextureId diffuse = 0, clouds = 0;
        std::optional<vk::SamplerDesc> diffuseSampler, cloudSampler;
        std::uint32_t count = 0;
        AuthoredShaderAlphaTest alphaTest;
        bool packedNormal = false;
    };
    // POSITION float3, NORMAL float3 or native DEC3N, TEXCOORD0 float2. Both textures use
    // native DDS row orientation; the caller owns raster/depth/blend state.
    bool DrawElements(const Draw &draw, std::string *error);
    const CompiledAuthoredShaderPair &Shaders() const { return pipeline_->Shaders(); }

private:
    AuthoredTSelfI() = default;
    vk::Gpu *gpu_ = nullptr;
    std::unique_ptr<AuthoredShaderPipeline> pipeline_;
    std::unique_ptr<AuthoredShaderGeometry> geometry_;
    std::array<NativeAuthoredBindings, 2> bindings_;
};

} // namespace foreverviewer
