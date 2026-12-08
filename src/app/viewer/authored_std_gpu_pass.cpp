#include "app/viewer/authored_std_gpu_pass.h"
#include "app/viewer/native_world_resources.h"

#include <stdexcept>

namespace foreverviewer {

std::unique_ptr<AuthoredStdGpuPass> AuthoredStdGpuPass::Create(vk::Gpu &gpu, const NativeWorldResources &resources,
        std::uint32_t vertexIndex, std::uint32_t vertexFlags, std::uint32_t pixelIndex, std::string *error) {
    if (error) error->clear();
    try {
        const auto *vertexProgram = FindNativeStdGpuProgram(NativeStdGpuStage::Vertex, vertexIndex, vertexFlags);
        const auto *pixelProgram = FindNativeStdGpuProgram(NativeStdGpuStage::Pixel, pixelIndex);
        if (!vertexProgram || !pixelProgram) throw std::runtime_error("Unknown StdGpu program");
        auto result = std::unique_ptr<AuthoredStdGpuPass>(new AuthoredStdGpuPass);
        result->gpu_ = &gpu;
        result->resources_ = &resources;
        {
            auto scope = resources.Enter();
            result->vertex_ = resources.CreateGeneratedGpu(false, vertexProgram->text);
            result->pixel_ = resources.CreateGeneratedGpu(true, pixelProgram->text);
            if (!result->vertex_ || !result->pixel_) throw std::runtime_error("StdGpu program file unavailable");
            std::string diagnostic;
            if (!result->vertex_->Compile(1, &diagnostic) || !result->vertex_->CompiledProgram())
                throw std::runtime_error("StdGpu vertex program " + std::to_string(vertexIndex) + ": " + diagnostic);
            if (!result->pixel_->Compile(1, &diagnostic) || !result->pixel_->CompiledProgram())
                throw std::runtime_error(std::string("StdGpu pixel program ") + pixelProgram->name + ": " + diagnostic);
        }
        result->pipeline_ = AuthoredShaderPipeline::Create(gpu, result->vertex_->CompiledProgram()->stage,
                result->pixel_->CompiledProgram()->stage, error);
        if (!result->pipeline_) return {};
        result->geometry_ = AuthoredShaderGeometry::Create(gpu, result->pipeline_->Shaders().vertex, error);
        if (!result->geometry_) return {};
        return result;
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return {};
    }
}

AuthoredStdGpuPass::~AuthoredStdGpuPass() {
    // The GPU files are engine nodes: released inside the resources' scope.
    if (!resources_) return;
    auto scope = resources_->Enter();
    vertex_.reset();
    pixel_.reset();
}

bool AuthoredStdGpuPass::DrawElements(const Draw &draw, std::string *error) {
    if (!draw.streams || !draw.streamCount || !draw.indices || draw.count == 0 ||
            draw.indexByteOffset % sizeof(std::uint32_t)) {
        if (error) *error = "StdGpu geometry is incomplete";
        return false;
    }
    NativeAuthoredStageResources vertex, pixel;
    vertex.value = pixel.value = draw.value;
    pixel.alphaTest = draw.alphaTest;
    pixel.texture = draw.texture;
    auto program = pipeline_->BindNative(vertex_->CompiledProgram()->bindings, vertex,
            pixel_->CompiledProgram()->bindings, pixel, error);
    if (!program) return false;
    auto geometry = geometry_->Bind(draw.streams, draw.streamCount, draw.indices, error);
    if (!geometry) return false;
    gpu_->Main().Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    gpu_->Main().DrawIndexed(draw.count, static_cast<std::uint32_t>(draw.indexByteOffset / sizeof(std::uint32_t)));
    return true;
}

} // namespace foreverviewer
