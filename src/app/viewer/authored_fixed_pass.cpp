#include "app/viewer/authored_shader_pipeline.h"
#include "app/viewer/authored_fixed_pass.h"
#include "app/viewer/crowd/crowd_capture.h"
#include "app/viewer/game_batch.h"
#include "app/vk/load_profile.h"
#include "app/viewer/native_shader_uv.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_shader.h"
#include "engine/rendering/plug_shader_fixed_vertex.h"
#include "engine/resources/plug_file_img.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace foreverviewer {
namespace {
bool TimeDrivenUv(const CFuncShader *function) {
    if (!function) return true;
    if (!function->InputId().IsInvalid()) return false;
    if (const auto *group = dynamic_cast<const CFuncShaders *>(function)) {
        for (u32 i = 0; i < group->Count(); ++i)
            if (!group->At(i) || !TimeDrivenUv(group->At(i))) return false;
        return true;
    }
    const auto *uv = dynamic_cast<const CFuncShaderLayerUV *>(function);
    return uv && (uv->SignalFlags() & 255u) <= 4u;
}
void Require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}
} // namespace

std::unique_ptr<AuthoredFixedPass> AuthoredFixedPass::Create(vk::Gpu &gpu, const NativeWorldResources &resources,
        NativeWorldResources::Material material, ProgramCache *cache, std::string *error) {
    const LoadPhase loadPhase("materials/authored fixed pass");
    if (error) error->clear();
    try {
        Require(bool(material), "Missing retained fixed-function material");
        auto scope = material.Enter();
        auto *generic = dynamic_cast<CPlugShaderGeneric *>(material.Shader());
        Require(generic != nullptr, "Not a fixed-function shader");
        // (Or one pass of a vertex program over the fixed-function pixel
        // stages: that program draws, with the generated pixel program.)
        const AuthoredShaderGpu *passVertex = nullptr;
        if (generic->GetPassToRenderCount() != 0u) {
            const auto *pass = generic->GetPassToRenderCount() == 1u ? generic->GetPassToRender(0u) : nullptr;
            passVertex = pass != nullptr && pass->FileGpu(1u) == nullptr
                    ? dynamic_cast<const AuthoredShaderGpu *>(pass->FileGpu(0u)) : nullptr;
            Require(passVertex != nullptr && passVertex->IsReady() && passVertex->CompiledProgram(),
                    "Not a fixed-function shader");
        }
        auto result = std::unique_ptr<AuthoredFixedPass>(new AuthoredFixedPass);
        result->gpu_ = &gpu;
        result->material_ = std::move(material);
        result->shader_ = generic;
        result->generic_ = generic;
        std::string diagnostic;
        const auto stages = PlugShaderFixedPixel::Record(*generic, true, &diagnostic);
        if (!stages) throw std::runtime_error("Fixed-function stages: " + diagnostic);
        result->stages_ = *stages;
        const auto vertexInput = PlugShaderFixedVertexInput::FromShader(*generic, true);
        Require(vertexInput.has_value(), "Fixed-function vertex input");
        result->vertexText_ = PlugShaderFixedVHlsl(*vertexInput);
        result->pixelText_ = PlugShaderFixedPHlsl(result->stages_, &diagnostic);
        if (result->pixelText_.empty()) throw std::runtime_error("Fixed-function pixel stages: " + diagnostic);
        // FOREVERVIEWER_FIXED_FUNCTION_SOLID (diagnostic): opaque red output.
        if (std::getenv("FOREVERVIEWER_FIXED_FUNCTION_SOLID") != nullptr) {
            const auto at = result->pixelText_.find("\treturn Current;");
            if (at != std::string::npos) result->pixelText_.replace(at, 16, "\treturn float4(1, 0, 0, 1);");
        }
        const std::string key = std::to_string(result->vertexText_.size()) + ":" + result->vertexText_ + result->pixelText_;
        if (cache != nullptr && passVertex == nullptr) {
            if (const auto found = cache->find(key); found != cache->end()) result->programs_ = found->second;
        }
        if (!result->programs_) {
            auto programs = std::make_shared<Programs>();
            programs->passVertex = passVertex;
            if (passVertex == nullptr) programs->vertex = resources.CreateGeneratedGpu(false, result->vertexText_);
            programs->pixel = resources.CreateGeneratedGpu(true, result->pixelText_);
            Require((programs->vertex || passVertex) && programs->pixel, "Generated program resources");
            std::string compile;
            if (passVertex == nullptr && !programs->vertex->Compile(1, &compile))
                throw std::runtime_error("Fixed vertex program: " + compile);
            if (!programs->pixel->Compile(1, &compile)) throw std::runtime_error("Fixed pixel program: " + compile);
            Require(programs->Vertex().CompiledProgram()->bindings.samplers.empty(), "Fixed vertex program samples");
            programs->pipeline = AuthoredShaderPipeline::Create(gpu, programs->Vertex().CompiledProgram()->stage,
                    programs->pixel->CompiledProgram()->stage, error);
            if (!programs->pipeline) return {};
            programs->geometry = AuthoredShaderGeometry::Create(gpu, programs->pipeline->Shaders().vertex, error);
            if (!programs->geometry) return {};
            result->programs_ = programs;
            if (cache != nullptr && passVertex == nullptr) cache->emplace(key, std::move(programs));
        }
        // Pixel samplers: FixedStageN reads stage N's layer.
        for (const auto &sampler : result->programs_->pixel->CompiledProgram()->bindings.samplers) {
            Require(sampler.name.rfind("FixedStage", 0) == 0, "Unexpected fixed-function sampler");
            const u32 stage = static_cast<u32>(std::stoul(sampler.name.substr(10)));
            Require(stage < result->stages_.stages.size() && result->stages_.stages[stage].layer.has_value(),
                    "Fixed-function sampler without a layer");
            result->samplers_.push_back({sampler, stage, *result->stages_.stages[stage].layer});
        }
        return result;
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return {};
    }
}

AuthoredFixedPass::~AuthoredFixedPass() = default;

bool AuthoredFixedPass::TimeDriven() const {
    auto owner = material_.Enter();
    return shader_->GetFuncShader() != nullptr;
}

bool AuthoredFixedPass::UpdateUvFunctions(std::uint32_t timeMs, std::string *error) {
    if (error) error->clear();
    if (uvCurrent_.load(std::memory_order_acquire) == static_cast<std::uint64_t>(timeMs) + 1u) return true;
    auto owner = material_.Enter();
    std::lock_guard<std::mutex> lock(AuthoredUvMutex());
    auto *function = shader_->GetFuncShader();
    if (function != nullptr && function == function_ && timeMs == uvTime_) return true;
    if (!TimeDrivenUv(function)) {
        if (error) *error = "Fixed pass requires an unavailable shader-function producer";
        return false;
    }
    if (function != function_) {
        functionCache_.reset();
        function_ = function;
    }
    if (!function) {
        uvCurrent_.store(static_cast<std::uint64_t>(timeMs) + 1u, std::memory_order_release);
        return true;
    }
    auto *cache = functionCache_.release();
    try {
        function->ComputeFromTime(timeMs, *shader_, cache);
        functionCache_.reset(cache);
        uvTime_ = timeMs;
        uvCurrent_.store(static_cast<std::uint64_t>(timeMs) + 1u, std::memory_order_release);
        return true;
    } catch (const std::exception &failure) {
        functionCache_.reset(cache);
        if (error) *error = failure.what();
        return false;
    }
}

bool AuthoredFixedPass::Load(const NativeAuthoredValueRequest &request, const Draw &draw,
        NativeAuthoredWords *destination, std::size_t count) const {
    if (draw.value && draw.value(request, destination, count)) return true;
    if (request.parameter != nullptr) {
        if (request.name.rfind("FixedRows", 0) == 0 && count == 1u) {
            const u32 stage = static_cast<u32>(std::stoul(std::string(request.name.substr(9))));
            if (stage >= stages_.stages.size() || !stages_.stages[stage].layer) return false;
            const bool flipped = draw.flippedRows && draw.flippedRows(*stages_.stages[stage].layer);
            const std::array<float, 4> value{flipped ? 1.0f : 0.0f, flipped ? -1.0f : 1.0f, 0.0f, 0.0f};
            std::memcpy(destination->data(), value.data(), sizeof value);
            return true;
        }
        // The recorded D3DRS_TEXTUREFACTOR (ARGB), as D3D presents it.
        if (request.name != "FixedTextureFactor" || count != 1u) return false;
        const u32 factor = stages_.textureFactor.value_or(0xffffffffu);
        const std::array<float, 4> value{((factor >> 16u) & 255u) / 255.0f, ((factor >> 8u) & 255u) / 255.0f,
                                         (factor & 255u) / 255.0f, (factor >> 24u) / 255.0f};
        std::memcpy(destination->data(), value.data(), sizeof value);
        return true;
    }
    if (draw.inputs == nullptr) return false;
    // Generation 12 projects world positions onto the clouds plane (the
    // world draws' NativeProjectedCloudUvRows).
    if (request.definition == 152u && count == 2u && request.usage < generic_->GetBitmapAdrToRenderCount()) {
        const auto *address = generic_->GetBitmapAdrToRenderFromId(request.usage);
        if (address && (address->UvState() & 0xffu) == 12u) {
            if (!draw.cloudXy) return false;
            const auto rows = NativeProjectedCloudUvRows(draw.inputs->world, *draw.cloudXy);
            std::memcpy(destination, rows.data(), sizeof rows);
            return true;
        }
    }
    NativeWorldShaderInputs inputs = *draw.inputs;
    inputs.precedingSamplers = 0u;
    inputs.samplers.clear();
    for (u32 index = 0; index < generic_->GetBitmapAdrToRenderCount(); ++index) {
        const auto *address = generic_->GetBitmapAdrToRenderFromId(index);
        if (!address) return false;
        NativeWorldShaderSampler sampler;
        sampler.uvState = address->UvState(); sampler.flags = address->SamplerFlags();
        sampler.xy = address->TexCoordTransfo(); sampler.matrix = address->TexCoordMatrix();
        if (const auto *bitmap = address->Bitmap()) {
            const auto flags = bitmap->NativeFlags();
            sampler.bitmapFlags = flags[0]; sampler.bitmapFlags54 = flags[2];
            if (const auto *image = bitmap->Image()) {
                const auto &layout = image->NativeLayout();
                sampler.image = NativeWorldShaderSampler::Image{layout.Type(), layout.width, layout.height};
            }
        }
        inputs.samplers.push_back(std::move(sampler));
    }
    // GbxMaterial*: the shader's material colours and sources.
    const auto &material = generic_->Material();
    NativeWorldShaderInputs::Material colours;
    colours.flags = generic_->MaterialFlags();
    colours.diffuse = {material.diffuseColor.x, material.diffuseColor.y, material.diffuseColor.z, material.diffuseColor.w};
    colours.emissive = {material.emissiveColor.x, material.emissiveColor.y, material.emissiveColor.z};
    colours.ambient = {material.classicLighting.x, material.classicLighting.y, material.classicLighting.z};
    inputs.material = colours;
    const bool loaded = NativeWorldShaderConstants(inputs)(request, destination, count);
    // FOREVERVIEWER_TRACE_FIXED_CONSTANTS (diagnostic): the loaded values.
    if (loaded && std::getenv("FOREVERVIEWER_TRACE_FIXED_CONSTANTS") != nullptr) {
        std::fprintf(stderr, "fixed-constant shader=%p name=%.*s usage=%u", static_cast<void *>(generic_),
                static_cast<int>(request.name.size()), request.name.data(), request.usage);
        for (std::size_t i = 0; i < count; ++i)
            for (std::size_t c = 0; c < 4; ++c) {
                float value;
                std::memcpy(&value, &destination[i][c], sizeof value);
                std::fprintf(stderr, " %g", value);
            }
        std::fputc('\n', stderr);
    }
    return loaded;
}

bool AuthoredFixedPass::LoadKept(const NativeAuthoredValueRequest &request, const NativeWorldShaderInputs &inputs,
                                 const std::optional<std::array<float, 6>> &cloudXy, NativeAuthoredWords *destination,
                                 std::size_t count) const {
    Draw draw;
    draw.inputs = &inputs;
    draw.cloudXy = cloudXy;
    auto owner = material_.Enter();
    return Load(request, draw, destination, count);
}

bool AuthoredFixedPass::DrawElements(const Draw &draw, std::string *error) {
    if (error) error->clear();
    if (!draw.indices || draw.count == 0 || draw.indexByteOffset % sizeof(std::uint32_t)) {
        if (error) *error = "Invalid fixed-function index range";
        return false;
    }
    auto owner = material_.Enter();
    NativeAuthoredStageResources vertex, pixel;
    vertex.value = pixel.value = [&](const NativeAuthoredValueRequest &request, NativeAuthoredWords *words,
                                     std::size_t count) { return Load(request, draw, words, count); };
    pixel.alphaTest = draw.alphaTest;
    pixel.texture = [&](const NativeAuthoredSampler &sampler) -> std::optional<AuthoredShaderTextureBinding> {
        for (const auto &binding : samplers_) {
            if (binding.reflected.name != sampler.name || binding.reflected.slot != sampler.slot ||
                    binding.reflected.dimension != sampler.dimension) continue;
            auto *address = generic_->GetBitmapAdrToRenderFromId(binding.layer);
            return address && draw.texture ? draw.texture(sampler, binding.layer, *address) : std::nullopt;
        }
        return {};
    };
    // (A crowd's capture keeps the batched form of every draw.)
    if (draw.batchable || CrowdCapturing() != nullptr) {
        std::string batchError;
        if (programs_->pipeline->AddBatched(programs_->Vertex().CompiledProgram()->bindings, vertex,
                                            programs_->pixel->CompiledProgram()->bindings, pixel, draw.streams,
                                            draw.streamCount, draw.indices, draw.count,
                                            static_cast<std::uint32_t>(draw.indexByteOffset / sizeof(std::uint32_t)), 0,
                                            &batchError))
            return true;
        FlushGameBatch(AuthoredTarget(*gpu_));
    }
    // (A kept draw must be a batched one.)
    if (GameSlotRecorder *recorder = GameSlotRecording(); recorder != nullptr) {
        recorder->uncacheable = true;
        recorder->reasons |= 32u;
    }
    auto program = programs_->pipeline->BindNative(programs_->Vertex().CompiledProgram()->bindings, vertex,
            programs_->pixel->CompiledProgram()->bindings, pixel, error);
    if (!program) return false;
    auto geometry = programs_->geometry->Bind(draw.streams, draw.streamCount, draw.indices, error);
    if (!geometry) return false;
    AuthoredTarget(*gpu_).Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    AuthoredTarget(*gpu_).DrawIndexed(draw.count, static_cast<std::uint32_t>(draw.indexByteOffset / sizeof(std::uint32_t)));
    return true;
}

} // namespace foreverviewer
