#include "app/viewer/authored_shader_pipeline.h"
#include "app/viewer/authored_world_pass.h"
#include "app/viewer/crowd/crowd_capture.h"
#include "app/viewer/game_batch.h"
#include "app/vk/load_profile.h"
#include "app/viewer/native_shader_pass_samplers.h"
#include "app/viewer/native_world_shader_constants.h"
#include "engine/resources/plug_file_gpu.h"

#include <atomic>
#include <optional>
#include <chrono>
#include <cstring>
#include <unordered_map>
#include <stdexcept>
#include <cstdio>
#include <cstdlib>
#include <set>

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
} // namespace

std::unique_ptr<AuthoredWorldPass> AuthoredWorldPass::Create(vk::Gpu &gpu,
        NativeWorldResources::Material material, std::uint32_t passIndex, std::string *error) {
    const LoadPhase loadPhase("materials/authored world pass");
    if (error) error->clear();
    try {
        if (!material) throw std::runtime_error("Missing retained world material");
        auto scope = material.Enter();
        auto *shader = material.Shader();
        if (!shader || passIndex >= shader->GetPassToRenderCount())
            throw std::runtime_error("Missing retained world shader pass");
        auto result = std::unique_ptr<AuthoredWorldPass>(new AuthoredWorldPass);
        result->material_ = std::move(material);
        result->shader_ = shader;
        result->pass_ = shader->GetPassToRender(passIndex);
        result->passIndex_ = passIndex;
        result->gpu_ = &gpu;
        // A shader model 1.0-1.3 pixel program samples a projected layer's
        // stage with its coordinates divided by W (the layer's UV state bit
        // 8 sets D3DTTFF_PROJECTED on the stage, 009706b0): recompile it so.
        if (auto *pixel = dynamic_cast<AuthoredShaderGpu *>(result->pass_->FileGpu(1u)); pixel && pixel->CompiledProgram()) {
            // (Assembled programs carry their version in the text: empty profile.)
            const auto profile = pixel->CompiledProgram()->stage.Profile();
            if (profile.empty() || profile.rfind("ps_1_", 0) == 0) {
                const auto offset = NativeShaderPassSamplerOffset(*shader, result->pass_, {}, error);
                if (!offset) return {};
                std::uint32_t mask = 0;
                for (const auto &sampler : pixel->CompiledProgram()->bindings.samplers) {
                    const auto declaration = pixel->FindSamplerIndex(CMwId::CreateFromLocalName(sampler.name.c_str()));
                    if (declaration == UINT32_MAX) continue;
                    const auto *address = shader->GetBitmapAdrToRenderFromId(*offset + declaration);
                    if (address && (address->UvState() & 0x100u) != 0u && sampler.slot < 32u) mask |= 1u << sampler.slot;
                }
                if (mask != pixel->ProjectedTextureMask()) {
                    pixel->SetProjectedTextureMask(mask);
                    if (!pixel->Compile(1, error)) return {};
                }
            }
        }
        const auto pipelineStart = LoadProfile::Clock::now();
        result->pipeline_ = AuthoredShaderPipeline::Create(gpu, *result->pass_, error, true);
        LoadProfile::Add("authored/pipeline", LoadProfile::Since(pipelineStart));
        if (!result->pipeline_) return {};
        const auto offset = NativeShaderPassSamplerOffset(*shader, result->pass_, {}, error);
        if (!offset) return {};
        result->contract_.precedingSamplers = *offset;
        for (unsigned stage = 0; stage < 2; ++stage) {
            const auto *gpu = dynamic_cast<const AuthoredShaderGpu *>(result->pass_->FileGpu(stage));
            if (!gpu || !gpu->CompiledProgram())
                throw std::runtime_error("World contract requires a compiled native stage");
            result->publications_[stage] = gpu->CompiledProgram();
            auto &contract = result->contract_.stages[stage];
            contract.compilation = gpu->Compilation();
            contract.macros = gpu->CompiledProgram()->stage.Macros();
            contract.profile = gpu->CompiledProgram()->stage.Profile();
            contract.bindings = gpu->CompiledProgram()->bindings;
            contract.inputs = gpu->CompiledProgram()->stage.Reflection().inputs;
            if (stage == 0 && !contract.bindings.samplers.empty())
                throw std::runtime_error("World vertex texture producer is unavailable");
            if (stage == 1) for (const auto &sampler : contract.bindings.samplers) {
                const auto declaration = gpu->FindSamplerIndex(CMwId::CreateFromLocalName(sampler.name.c_str()));
                if (declaration == UINT32_MAX || !NativeShaderBitmapAtPass(*shader, result->pass_, declaration))
                    throw std::runtime_error("World sampler has no declaration-ordered bitmap");
                result->contract_.samplers.push_back({sampler, declaration, *offset + declaration});
            }
        }
        result->geometry_ = AuthoredShaderGeometry::Create(gpu, result->pipeline_->Shaders().vertex, error);
        if (!result->geometry_) return {};
        if (std::getenv("FOREVERVIEWER_TRACE_AUTHORED_SHADERS")) {
            for (unsigned stage = 0; stage < 2; ++stage) {
                const auto &contract = result->contract_.stages[stage];
                std::fprintf(stderr, "authored-contract shader=%p pass=%u stage=%u profile=%s\n",
                        static_cast<void *>(shader), passIndex, stage, contract.profile.c_str());
                for (const auto &macro : contract.macros)
                    std::fprintf(stderr, "authored-contract-macro stage=%u name=%s bytes=%zu value={%s}\n",
                            stage, macro.first.c_str(), macro.second.size(), macro.second.c_str());
                for (const auto &input : contract.inputs)
                    std::fprintf(stderr, "authored-contract-input stage=%u name=%s index=%u location=%u used=%x\n",
                            stage, input.name.c_str(), input.index, input.location, input.usedMask);
                for (const auto &bank : contract.bindings.loads) for (const auto &load : bank)
                    std::fprintf(stderr, "authored-contract-load stage=%u builtin=%u definition=%u usage=%u slot=%u late=%u\n",
                            stage, load.builtin, load.definition, load.usage, load.slot, load.lateSampler);
            }
            for (const auto &sampler : result->contract_.samplers) {
                const auto *address = shader->GetBitmapAdrToRenderFromId(sampler.bitmapIndex);
                const auto flags = address->Bitmap() ? address->Bitmap()->NativeFlags() : std::array<u32, 3>{};
                std::fprintf(stderr, "authored-contract-sampler name=%s slot=%u declaration=%u bitmap=%u flags=%08x uv=%08x bitmapFlags=%08x,%08x,%08x\n",
                        sampler.reflected.name.c_str(), sampler.reflected.slot, sampler.declaration,
                        sampler.bitmapIndex, address->SamplerFlags(), address->UvState(), flags[0], flags[1], flags[2]);
            }
        }
        return result;
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return {};
    }
}

AuthoredWorldPass::~AuthoredWorldPass() = default;
bool AuthoredWorldPass::HasCurrentPass() const {
    if (passIndex_ >= shader_->GetPassToRenderCount() || shader_->GetPassToRender(passIndex_) != pass_)
        return false;
    for (unsigned stage = 0; stage < 2; ++stage) {
        const auto *gpu = dynamic_cast<const AuthoredShaderGpu *>(pass_->FileGpu(stage));
        if (!gpu || gpu->CompiledProgram() != publications_[stage]) return false;
    }
    const auto offset = NativeShaderPassSamplerOffset(*shader_, pass_);
    return offset && *offset == contract_.precedingSamplers;
}

namespace {
bool AddLayers(CPlugShader &shader, const CPlugShaderPass *pass, NativeWorldShaderInputs &inputs);
}  // namespace

bool AuthoredWorldPass::TimeDriven() const {
    return shader_.Get() != nullptr && shader_->GetFuncShader() != nullptr;
}

namespace {
double &UvTraceMs() {
    static double ms = 0.0;
    return ms;
}
}  // namespace

bool AuthoredWorldPass::UpdateUvFunctions(std::uint32_t timeMs, std::string *error) {
    if (error) error->clear();
    // (Already at this time: the layers are current.)
    if (uvCurrent_.load(std::memory_order_acquire) == static_cast<std::uint64_t>(timeMs) + 1u) return true;
    if (!HasCurrentPass()) {
        if (error) *error = "Retained world pass has been removed or replaced";
        return false;
    }
    auto owner = material_.Enter();
    std::lock_guard<std::mutex> lock(AuthoredUvMutex());
    {
        static const bool trace = std::getenv("FOREVERVIEWER_TRACE_UV_UPDATES") != nullptr;
        static std::uint64_t count = 0u, functions = 0u, distinct = 0u;
        static std::uint32_t lastTime = 0u;
        static std::set<const void *> seen;
        if (trace) {
            if (timeMs != lastTime) {
                std::fprintf(stderr, "uv updates at %u: %llu (%llu with functions, %llu passes) %.3f ms\n", lastTime,
                             static_cast<unsigned long long>(count), static_cast<unsigned long long>(functions),
                             static_cast<unsigned long long>(distinct), UvTraceMs());
                UvTraceMs() = 0.0;
                count = functions = distinct = 0u;
                seen.clear();
                lastTime = timeMs;
            }
            ++count;
            functions += shader_->GetFuncShader() != nullptr;
            distinct += seen.insert(this).second;
        }
    }
    static const bool traceUv = std::getenv("FOREVERVIEWER_TRACE_UV_UPDATES") != nullptr;
    struct Timed {
        bool on = traceUv;
        std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        ~Timed() {
            if (on) UvTraceMs() += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        }
    } timed;
    auto *function = shader_->GetFuncShader();
    if (function != nullptr && function == function_ && timeMs == uvTime_) return true;
    if (!TimeDrivenUv(function)) {
        if (error) *error = "World pass requires an unavailable shader-function producer";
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
        // (The layers' values: a new version when they changed; AddLayers
        // fills the samplers again, the vector's room kept.)
        thread_local NativeWorldShaderInputs made;
        std::uint64_t hash = 0xcbf29ce484222325ull;
        const auto mix = [&](const void *bytes, std::size_t size) {
            for (std::size_t i = 0; i < size; ++i)
                hash = (hash ^ static_cast<const unsigned char *>(bytes)[i]) * 0x100000001b3ull;
        };
        if (AddLayers(*shader_, pass_, made)) {
            for (const auto &sampler : made.samplers) {
                mix(&sampler.uvState, sizeof sampler.uvState);
                mix(&sampler.flags, sizeof sampler.flags);
                // (Not the transforms: the layer built-ins kept draws make
                // again each frame read them, see GameBuiltinReadsLayers.)
                mix(&sampler.bitmapFlags, sizeof sampler.bitmapFlags);
                if (sampler.plane) {
                    mix(&sampler.plane->kind, sizeof sampler.plane->kind);
                    mix(&sampler.plane->flags, sizeof sampler.plane->flags);
                }
            }
        } else {
            // (No layers: LoadConstants makes none either.)
            hash = layersHash_;
        }
        if (hash != layersHash_) {
            layersHash_ = hash;
            layersVersion_.fetch_add(1u, std::memory_order_acq_rel);
        }
        uvCurrent_.store(static_cast<std::uint64_t>(timeMs) + 1u, std::memory_order_release);
        return true;
    } catch (const std::exception &failure) {
        functionCache_.reset(cache);
        if (error) *error = failure.what();
        return false;
    }
}

namespace {
// This thread's current draw (DrawElements starts one), and the inputs with
// the pass's layers and material and their constant producer, built at the
// draw's first request.
struct DrawConstants {
    const AuthoredWorldPass *pass = nullptr;
    std::uint64_t draw = 0;
    bool valid = false;
    std::optional<NativeWorldShaderConstants> producer;
};
// Per pass, the layers AddLayers made at a UV time (this thread's).
struct PassLayers {
    std::uint64_t uvTime = 0u;
    std::uint32_t precedingSamplers = 0u;
    std::vector<NativeWorldShaderSampler> samplers;
};
thread_local std::unordered_map<const AuthoredWorldPass *, PassLayers> passLayers;
thread_local std::uint64_t drawSerial = 0;
thread_local DrawConstants currentDrawConstants;
} // namespace

namespace {
// The pass's layers as the constant producer reads them.
bool AddLayers(CPlugShader &shader, const CPlugShaderPass *pass, NativeWorldShaderInputs &inputs) {
    const auto offset = NativeShaderPassSamplerOffset(shader, pass);
    if (!offset) return false;
    inputs.precedingSamplers = *offset;
    inputs.samplers.clear();
    for (u32 index = 0; index < shader.GetBitmapAdrToRenderCount(); ++index) {
        const auto *address = shader.GetBitmapAdrToRenderFromId(index);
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
    return true;
}
} // namespace

bool AuthoredWorldPass::LoadUvConstants(const NativeAuthoredValueRequest &request,
        NativeAuthoredWords *destination, std::size_t count) const {
    if (!HasCurrentPass() || request.parameter || (request.definition != 149u && request.definition != 150u &&
            request.definition != 154u && request.definition != 155u)) return false;
    NativeWorldShaderInputs inputs;
    inputs.world = inputs.modelView = {1,0,0,0,1,0,0,0,1,0,0,0};
    if (!AddLayers(*shader_, pass_, inputs)) return false;
    return NativeWorldShaderConstants(inputs)(request, destination, count);
}

bool AuthoredWorldPass::ProjectsClouds(std::uint32_t usage) const {
    return UvGeneration(usage) == 12u;
}

bool AuthoredWorldPass::UvHalfTransform(std::uint32_t usage) const {
    if (!HasCurrentPass()) return false;
    const auto offset = NativeShaderPassSamplerOffset(*shader_, pass_);
    if (!offset) return false;
    const auto layer = static_cast<u32>(usage + *offset);
    if (layer >= shader_->GetBitmapAdrToRenderCount()) return false;
    const auto *address = shader_->GetBitmapAdrToRenderFromId(layer);
    if (address == nullptr) return false;
    const auto *bitmap = address->Bitmap();
    const std::uint32_t flags = bitmap != nullptr ? bitmap->NativeFlags()[0] : 0u;
    const auto *image = bitmap != nullptr ? bitmap->Image() : nullptr;
    return !(flags & 0x80000u) || (image != nullptr && image->NativeLayout().Type() != 5u);
}

std::optional<std::uint32_t> AuthoredWorldPass::UvGeneration(std::uint32_t usage) const {
    if (!HasCurrentPass()) return std::nullopt;
    const auto offset = NativeShaderPassSamplerOffset(*shader_, pass_);
    if (!offset) return std::nullopt;
    const auto layer = static_cast<u32>(usage + *offset);
    if (layer >= shader_->GetBitmapAdrToRenderCount()) return std::nullopt;
    const auto *address = shader_->GetBitmapAdrToRenderFromId(layer);
    if (address == nullptr) return std::nullopt;
    return address->UvState() & 0xffu;
}

void AuthoredWorldPass::NewDrawValues() { ++drawSerial; }

bool AuthoredWorldPass::LoadConstants(const NativeAuthoredValueRequest &request, NativeWorldShaderInputs &draw,
        NativeAuthoredWords *destination, std::size_t count) const {
    if (request.parameter) return false;
    DrawConstants &cached = currentDrawConstants;
    if (cached.pass != this || cached.draw != drawSerial || drawSerial == 0u) {
        cached.pass = this;
        cached.draw = drawSerial;
        cached.producer.reset();
        // The layers at this UV time (made once per time on this thread).
        const std::uint64_t uvTime = uvCurrent_.load(std::memory_order_acquire);
        PassLayers &layers = passLayers[this];
        cached.valid = HasCurrentPass();
        if (cached.valid && (layers.uvTime != uvTime || uvTime == 0u)) {
            NativeWorldShaderInputs made;
            cached.valid = AddLayers(*shader_, pass_, made);
            layers.uvTime = uvTime;
            layers.precedingSamplers = made.precedingSamplers;
            layers.samplers = std::move(made.samplers);
            if (!cached.valid) layers.uvTime = 0u;
        }
        if (cached.valid) {
            draw.precedingSamplers = layers.precedingSamplers;
            draw.samplers = layers.samplers;
        }
        draw.material.reset();
        auto &inputs = draw;
        if (cached.valid) {
            if (const auto *generic = dynamic_cast<const CPlugShaderGeneric *>(shader_.Get())) {
                const auto &material = generic->Material();
                NativeWorldShaderInputs::Material colours;
                colours.flags = generic->MaterialFlags();
                colours.diffuse = {material.diffuseColor.x, material.diffuseColor.y, material.diffuseColor.z,
                                   material.diffuseColor.w};
                colours.emissive = {material.emissiveColor.x, material.emissiveColor.y, material.emissiveColor.z};
                colours.ambient = {material.classicLighting.x, material.classicLighting.y,
                                   material.classicLighting.z};
                inputs.material = colours;
            }
            cached.producer.emplace(inputs);
        }
    }
    if (!cached.valid) return false;
    const bool loaded = (*cached.producer)(request, destination, count);
    // FOREVERVIEWER_TRACE_FIXED_CONSTANTS (diagnostic): the loaded values.
    static const bool traceConstants = std::getenv("FOREVERVIEWER_TRACE_FIXED_CONSTANTS") != nullptr;
    if (loaded && traceConstants) {
        std::fprintf(stderr, "world-constant shader=%p name=%.*s usage=%u", static_cast<void *>(shader_.Get()),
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

bool AuthoredWorldPass::DrawElements(const Draw &draw, std::string *error) {
    if (error) error->clear();
    if (!HasCurrentPass() || !draw.indices || draw.count == 0 || draw.indexByteOffset % sizeof(std::uint32_t)) {
        if (error) *error = "Invalid retained world index range";
        return false;
    }
    auto owner = material_.Enter();
    // A new draw: its constants are built afresh.
    ++drawSerial;
    static const bool traceShaders = std::getenv("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr;
    if (traceShaders && draw.streams)
        for (std::size_t index = 0; index < draw.streamCount; ++index) {
            const auto &stream = draw.streams[index];
            std::fprintf(stderr, "authored-contract-stream shader=%p pass=%u declaration=%u type=%u buffer=%p stride=%u offset=%zu\n",
                    static_cast<void *>(shader_.Get()), passIndex_, stream.declaration, stream.type,
                    static_cast<void *>(stream.buffer), stream.stride, stream.offset);
        }
    NativeAuthoredStageResources vertex, pixel;
    vertex.value = pixel.value = draw.value;
    pixel.alphaTest = draw.alphaTest;
    pixel.texture = [&](const NativeAuthoredSampler &sampler)
            -> std::optional<AuthoredShaderTextureBinding> {
        // GetShaderBitmapAdrAtPass (009b89d0) adds the preceding passes'
        // declaration counts, not reflected hardware slots. Identical names
        // in two passes must not resolve to the first pass's bitmap.
        for (const auto &binding : contract_.samplers) {
            if (binding.reflected.name != sampler.name || binding.reflected.slot != sampler.slot ||
                    binding.reflected.dimension != sampler.dimension) continue;
            if (binding.bitmapIndex >= shader_->GetBitmapAdrToRenderCount()) return {};
            auto *address = shader_->GetBitmapAdrToRenderFromId(binding.bitmapIndex);
            return address && draw.texture ? draw.texture(sampler, *address) : std::nullopt;
        }
        return {};
    };
    // FOREVERVIEWER_TRACE_GAME_TIMES (diagnostic): this draw's time in its
    // constants and binding, its streams, and the draw, summed over threads.
    static const bool traceTimes = std::getenv("FOREVERVIEWER_TRACE_GAME_TIMES") != nullptr;
    static std::atomic<std::uint64_t> bindNs{0}, geometryNs{0}, drawNs{0}, draws{0};
    const auto now = [] { return static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()); };
    const std::uint64_t t0 = traceTimes ? now() : 0u;
    // (A crowd's capture keeps the batched form of every draw.)
    if ((draw.batchable || CrowdCapturing() != nullptr) && !pipeline_->Pulled()) {
        std::string batchError;
        if (pipeline_->AddBatched(*pass_, vertex, pixel, draw.streams, draw.streamCount, draw.indices, draw.count,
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
    auto program = pipeline_->BindNative(*pass_, vertex, pixel, error);
    if (!program) return false;
    const std::uint64_t t1 = traceTimes ? now() : 0u;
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
    const std::uint64_t t2 = traceTimes ? now() : 0u;
    AuthoredTarget(*gpu_).Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    AuthoredTarget(*gpu_).DrawIndexed(draw.count, static_cast<std::uint32_t>(draw.indexByteOffset / sizeof(std::uint32_t)),
                             draw.vertexOffset);
    if (previousVertices) AuthoredTarget(*gpu_).Vertices() = *previousVertices;
    if (traceTimes) {
        const std::uint64_t t3 = now();
        bindNs += t1 - t0; geometryNs += t2 - t1; drawNs += t3 - t2;
        if (++draws % 20000u == 0u)
            std::fprintf(stderr, "game-times per draw: bind+constants %.2f us, streams %.2f us, draw %.2f us\n",
                         bindNs.exchange(0) / 20000e3, geometryNs.exchange(0) / 20000e3, drawNs.exchange(0) / 20000e3);
    }
    return true;
}

} // namespace foreverviewer
