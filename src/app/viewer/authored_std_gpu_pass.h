#pragma once

#include "app/viewer/authored_shader_geometry.h"
#include "app/viewer/authored_shader_gpu.h"
#include "app/viewer/authored_shader_pipeline.h"
#include "app/viewer/native_std_gpu_programs.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace foreverviewer {

class NativeWorldResources;

// A pair of the game's generated StdGpu programs (native_std_gpu_programs.h),
// compiled as its viewport compiles them and drawn with the caller's
// constants and textures. The caller owns raster, depth and blend state.
class AuthoredStdGpuPass {
public:
    static std::unique_ptr<AuthoredStdGpuPass> Create(vk::Gpu &gpu, const NativeWorldResources &resources,
            std::uint32_t vertexIndex, std::uint32_t vertexFlags, std::uint32_t pixelIndex, std::string *error);
    // A standard shader's pass (both its programs generated).
    static std::unique_ptr<AuthoredStdGpuPass> CreateStandard(vk::Gpu &gpu, const NativeWorldResources &resources,
            std::uint32_t shader, std::uint32_t pass, std::string *error);
    static std::unique_ptr<AuthoredStdGpuPass> CreateFromText(vk::Gpu &gpu, const NativeWorldResources &resources,
            const char *vertexText, const char *pixelText, std::string *error);
    ~AuthoredStdGpuPass();
    AuthoredStdGpuPass(const AuthoredStdGpuPass &) = delete;
    AuthoredStdGpuPass &operator=(const AuthoredStdGpuPass &) = delete;

    struct Draw {
        const AuthoredVertexStream *streams = nullptr;
        std::size_t streamCount = 0;
        VkBuffer indices = VK_NULL_HANDLE;
        std::uint32_t count = 0;
        std::size_t indexByteOffset = 0;
        // Added to each index (an animated mesh's current frame).
        std::int32_t vertexOffset = 0;
        // Constants by registry definition (both stages) and the pixel samplers.
        NativeAuthoredValueProvider value;
        std::function<std::optional<AuthoredShaderTextureBinding>(const NativeAuthoredSampler &)> texture;
        AuthoredShaderAlphaTest alphaTest;
        // May go in its draw state's batch (see GameBatch): its list
        // flushes the batch before anything else draws.
        bool batchable = false;
    };
    bool DrawElements(const Draw &draw, std::string *error);
    const CompiledAuthoredShaderPair &Shaders() const { return pipeline_->Shaders(); }

private:
    AuthoredStdGpuPass() = default;
    vk::Gpu *gpu_ = nullptr;
    const NativeWorldResources *resources_ = nullptr;
    std::unique_ptr<AuthoredShaderGpu> vertex_, pixel_;
    std::unique_ptr<AuthoredShaderPipeline> pipeline_;
    std::unique_ptr<AuthoredShaderGeometry> geometry_;
};

} // namespace foreverviewer
