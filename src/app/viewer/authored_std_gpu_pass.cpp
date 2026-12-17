#include "app/viewer/authored_shader_pipeline.h"
#include "app/viewer/authored_std_gpu_pass.h"
#include "app/viewer/crowd/crowd_capture.h"
#include "app/viewer/game_batch.h"
#include "app/viewer/native_world_resources.h"

#include <atomic>
#include <optional>
#include <cstdio>
#include <stdexcept>

namespace foreverviewer {

std::unique_ptr<AuthoredStdGpuPass> AuthoredStdGpuPass::Create(vk::Gpu &gpu, const NativeWorldResources &resources,
        std::uint32_t vertexIndex, std::uint32_t vertexFlags, std::uint32_t pixelIndex, std::string *error) {
    const auto *vertex = FindNativeStdGpuProgram(NativeStdGpuStage::Vertex, vertexIndex, vertexFlags);
    const auto *pixel = FindNativeStdGpuProgram(NativeStdGpuStage::Pixel, pixelIndex);
    if (!vertex || !pixel) {
        if (error) *error = "Unknown StdGpu program";
        return {};
    }
    return CreateFromText(gpu, resources, vertex->text, pixel->text, error);
}

std::unique_ptr<AuthoredStdGpuPass> AuthoredStdGpuPass::CreateStandard(vk::Gpu &gpu,
        const NativeWorldResources &resources, std::uint32_t shader, std::uint32_t pass, std::string *error) {
    const auto *vertex = FindNativeStdShaderProgram(shader, pass, NativeStdGpuStage::Vertex);
    const auto *pixel = FindNativeStdShaderProgram(shader, pass, NativeStdGpuStage::Pixel);
    if (!vertex || !pixel) {
        if (error) *error = "Standard shader " + std::to_string(shader) + " has no program pair";
        return {};
    }
    return CreateFromText(gpu, resources, vertex->text, pixel->text, error);
}

std::unique_ptr<AuthoredStdGpuPass> AuthoredStdGpuPass::CreateFromText(vk::Gpu &gpu,
        const NativeWorldResources &resources, const char *vertexText, const char *pixelText, std::string *error) {
    if (error) error->clear();
    try {
        auto result = std::unique_ptr<AuthoredStdGpuPass>(new AuthoredStdGpuPass);
        result->gpu_ = &gpu;
        result->resources_ = &resources;
        {
            auto scope = resources.Enter();
            result->vertex_ = resources.CreateGeneratedGpu(false, vertexText);
            result->pixel_ = resources.CreateGeneratedGpu(true, pixelText);
            if (!result->vertex_ || !result->pixel_) throw std::runtime_error("Generated program file unavailable");
            std::string diagnostic;
            if (!result->vertex_->Compile(1, &diagnostic) || !result->vertex_->CompiledProgram())
                throw std::runtime_error("Generated vertex program: " + diagnostic);
            if (!result->pixel_->Compile(1, &diagnostic) || !result->pixel_->CompiledProgram())
                throw std::runtime_error("Generated pixel program: " + diagnostic);
        }
        result->pipeline_ = AuthoredShaderPipeline::Create(gpu, result->vertex_->CompiledProgram()->stage,
                result->pixel_->CompiledProgram()->stage, error, true);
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
    // In a batch when draws batch (else the batch draws first; a crowd's
    // capture keeps the batched form of every draw).
    if ((draw.batchable || CrowdCapturing() != nullptr) && !pipeline_->Pulled()) {
        std::string batchError;
        if (pipeline_->AddBatched(vertex_->CompiledProgram()->bindings, vertex, pixel_->CompiledProgram()->bindings,
                                  pixel, draw.streams, draw.streamCount, draw.indices, draw.count,
                                  static_cast<std::uint32_t>(draw.indexByteOffset / sizeof(std::uint32_t)),
                                  draw.vertexOffset, &batchError))
            return true;
        static std::atomic<int> reported{0};
        if (!batchError.empty() && reported++ < 8) std::fprintf(stderr, "game-batch draw refused: %s\n", batchError.c_str());
        FlushGameBatch(AuthoredTarget(*gpu_));
    }
    // (A kept draw must be a batched one; a packet's record-form draws note
    // themselves in BindNative.)
    if (GameSlotRecorder *recorder = GameSlotRecording(); recorder != nullptr && !recorder->records) {
        recorder->uncacheable = true;
        recorder->reasons |= 32u;
    }
    auto program = pipeline_->BindNative(vertex_->CompiledProgram()->bindings, vertex,
            pixel_->CompiledProgram()->bindings, pixel, error);
    if (!program) return false;
    // (Pulled streams: the vertex input as it was is taken back after, as
    // the geometry scope does.)
    std::unique_ptr<AuthoredGeometryScope> geometry;
    std::optional<vk::VertexInputState> previousVertices;
    if (pipeline_->Pulled()) {
        previousVertices = AuthoredTarget(*gpu_).Vertices();
        if (!pipeline_->SetPulledStreams(draw.streams, draw.streamCount, draw.indices, error)) {
            AuthoredTarget(*gpu_).Vertices() = *previousVertices;
            return false;
        }
    } else {
        geometry = geometry_->Bind(draw.streams, draw.streamCount, draw.indices, error);
        if (!geometry) return false;
    }
    AuthoredTarget(*gpu_).Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    AuthoredTarget(*gpu_).DrawIndexed(draw.count, static_cast<std::uint32_t>(draw.indexByteOffset / sizeof(std::uint32_t)),
                             draw.vertexOffset);
    if (previousVertices) AuthoredTarget(*gpu_).Vertices() = *previousVertices;
    return true;
}

} // namespace foreverviewer
