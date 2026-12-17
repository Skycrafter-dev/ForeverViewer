#include "app/viewer/authored_shader_pipeline.h"
#include "app/viewer/authored_world_pass.h"
#include "app/vk/load_profile.h"
#include <map>
#include "app/vk/program_cache.h"
#include "app/viewer/authored_shader_gpu.h"
#include "app/viewer/game_batch.h"
#include "app/viewer/authored_stream_pull.h"
#include "app/viewer/crowd/crowd_capture.h"
#include "engine/rendering/plug_shader.h"

#include <algorithm>
#include <mutex>
#include <cstdio>
#include <chrono>
#include <atomic>
#include <cstdlib>
#include <regex>
#include <set>
#include <string>
#include <vector>
#include <cstring>
#include <stdexcept>

namespace foreverviewer {

CrowdCapture *&CrowdCapturing() {
    thread_local CrowdCapture *capture = nullptr;
    return capture;
}

namespace {

void Require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

std::shared_ptr<const AuthoredShaderGpu::Program> ProgramFromPass(const CPlugShaderPass &pass, unsigned stage) {
    const auto *file = pass.FileGpu(stage);
    const auto *gpu = dynamic_cast<const AuthoredShaderGpu *>(file);
    if (!gpu || !gpu->IsReady() || !gpu->CompiledProgram())
        throw std::runtime_error(std::string("Unsupported or unready authored GPU file (") +
                (stage ? "pixel" : "vertex") + ", " + (!file ? std::string("none, source ") +
                        (pass.SourceFid(stage) ? "set" : "unset") + ", other stage " + (pass.FileGpu(1u - stage) ? "set" : "unset")
                : !gpu ? "class " + std::to_string(file->ClassId())
                : !gpu->IsReady() ? "not compiled" : "no program") + ")");
    return gpu->CompiledProgram();
}

std::size_t BankCapacity(AuthoredConstantBank bank) {
    switch (bank) {
    case AuthoredConstantBank::Float: return sizeof(AuthoredShaderConstantValues::floating);
    case AuthoredConstantBank::Integer: return sizeof(AuthoredShaderConstantValues::integer);
    case AuthoredConstantBank::Boolean: return sizeof(AuthoredShaderConstantValues::boolean);
    case AuthoredConstantBank::Sampler: break;
    }
    throw std::runtime_error("Sampler cannot be a constant bank");
}

const void *BankData(const AuthoredShaderConstantValues &values, AuthoredConstantBank bank) {
    switch (bank) {
    case AuthoredConstantBank::Float: return values.floating.data();
    case AuthoredConstantBank::Integer: return values.integer.data();
    case AuthoredConstantBank::Boolean: return values.boolean.data();
    case AuthoredConstantBank::Sampler: break;
    }
    throw std::runtime_error("Sampler cannot be a constant bank");
}

// A stage's constant banks (`uniform NAME { vec4 M[N]; } I;`, blocks) as
// array uniforms of the program's constant block (`uniform vec4 fvb_NAME[N];`),
// so that a draw's registers are constant words like any value (captured
// and replayed with the draw, batched in its record).
std::string BankUniforms(const std::string &glsl, bool *changed) {
    static const std::regex bank(
            R"(layout\s*\([^)]*\)\s*(?:readonly\s+buffer|uniform)\s+(\w+)\s*\{\s*(\w+)\s+(\w+)\s*\[\s*(\d+)\s*\]\s*;\s*\}\s*(\w+)\s*;)");
    std::string text = glsl;
    std::smatch match;
    std::string out;
    std::vector<std::pair<std::string, std::string>> renames;
    auto begin = text.cbegin();
    while (std::regex_search(begin, text.cend(), match, bank)) {
        const std::string name = match[1].str(), type = match[2].str(), member = match[3].str(), count = match[4].str(),
                instance = match[5].str();
        if (name == "FvRecords") {
            out.append(begin, match[0].second);
        } else {
            out.append(begin, match[0].first);
            out += "uniform " + type + " fvb_" + name + "[" + count + "];";
            renames.emplace_back(instance + "." + member + "[", "fvb_" + name + "[");
        }
        begin = match[0].second;
    }
    out.append(begin, text.cend());
    for (const auto &[from, to] : renames) {
        for (std::size_t at = out.find(from); at != std::string::npos; at = out.find(from, at + to.size()))
            out.replace(at, from.size(), to);
    }
    if (changed) *changed = !renames.empty();
    return out;
}

} // namespace

struct AuthoredShaderPipeline::State {
    struct Block {
        int binding = -1;
        AuthoredShaderUniformBlock layout;
        // The bank as the program's array uniform (see BankUniforms): its
        // slot and registers.
        vk::Constant slot{};
        std::uint32_t registers = 0u;
    };
    struct Sampler {
        AuthoredShaderSampler layout;
        vk::Constant slot;
    };
    vk::Gpu *gpu = nullptr;
    CompiledAuthoredShaderPair shaders;
    std::array<std::shared_ptr<const AuthoredShaderGpu::Program>, 2> sources;
    std::unique_ptr<vk::Program> program;
    std::array<std::vector<Block>, 2> blocks;
    std::array<std::vector<Sampler>, 2> samplers;
    std::array<vk::Constant, 3> alphaUniforms{};
    // The pair rewritten for batched draws (made at the first, once; shared by every pipeline of the same pair).
    std::shared_ptr<GameBatchProgram> batch;
    bool batchTried = false;
    std::mutex batchMutex;
    vk::Constant fogEnabled{}, fogColor{}, zeroAlpha{}, clipPlane{}, dsySign{};
    bool bound = false;
    // The record form (see GameRecordForm): banks as uniforms, the vertex
    // inputs pulled from their streams (whose uniforms these are).
    bool pulled = false;
    int tableBinding = -1;
    struct Stream {
        PulledVertexInput input;
        vk::Constant slot;
    };
    std::vector<Stream> streams;
};

namespace {
thread_local vk::DrawState *authoredTarget = nullptr;
}

std::mutex &AuthoredUvMutex() {
    static std::mutex mutex;
    return mutex;
}

vk::DrawState &AuthoredTarget(vk::Gpu &gpu) { return authoredTarget != nullptr ? *authoredTarget : gpu.Main(); }
AuthoredTargetScope::AuthoredTargetScope(vk::DrawState &state) : previous_(authoredTarget) { authoredTarget = &state; }
AuthoredTargetScope::~AuthoredTargetScope() { authoredTarget = previous_; }

struct AuthoredShaderDrawScope::State {
    vk::DrawState *target;
    vk::DrawState::Saved previous;
    std::shared_ptr<AuthoredShaderPipeline::State> owner;

    explicit State(std::shared_ptr<AuthoredShaderPipeline::State> pipelineState)
            : target(&AuthoredTarget(*pipelineState->gpu)), previous(target->Save()), owner(std::move(pipelineState)) {}
    ~State() {
        vk::DrawState &state = *target;
        // The renderer's fixed-function state is its own; only the program
        // and bank bindings go back.
        auto now = state.Save();
        now.program = previous.program;
        now.desc.source = previous.desc.source;
        now.desc.program = previous.desc.program;
        now.storage = previous.storage;
        now.storageBuffers = previous.storageBuffers;
        state.Restore(now);
    }
};

AuthoredShaderDrawScope::AuthoredShaderDrawScope(std::unique_ptr<State> state)
        : state_(std::move(state)) {}
AuthoredShaderDrawScope::~AuthoredShaderDrawScope() = default;
AuthoredShaderPipeline::AuthoredShaderPipeline(std::shared_ptr<State> state)
        : state_(std::move(state)) {}
AuthoredShaderPipeline::~AuthoredShaderPipeline() = default;

const CompiledAuthoredShaderPair &AuthoredShaderPipeline::Shaders() const {
    return state_->shaders;
}

std::unique_ptr<AuthoredShaderPipeline> AuthoredShaderPipeline::Create(vk::Gpu &gpu,
        const CompiledAuthoredShaderStage &vertex, const CompiledAuthoredShaderStage &pixel,
        std::string *error, bool recordForm) {
    auto linked = LinkAuthoredShaderStages(vertex, pixel, error);
    return linked ? Create(gpu, std::move(*linked), error, recordForm) : nullptr;
}

std::unique_ptr<AuthoredShaderPipeline> AuthoredShaderPipeline::Create(vk::Gpu &gpu,
        const CPlugShaderPass &pass, std::string *error, bool recordForm) {
    if (error) error->clear();
    try {
        const auto translateStart = LoadProfile::Clock::now();
        const auto vertex = ProgramFromPass(pass, 0), pixel = ProgramFromPass(pass, 1);
        LoadProfile::Add("authored/translate", LoadProfile::Since(translateStart));
        auto result = Create(gpu, vertex->stage, pixel->stage, error, recordForm);
        if (result) result->state_->sources = {vertex, pixel};
        return result;
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return nullptr;
    }
}

std::unique_ptr<AuthoredShaderPipeline> AuthoredShaderPipeline::Create(vk::Gpu &gpu,
        CompiledAuthoredShaderPair shaders, std::string *error, bool recordForm) {
    if (error) error->clear();
    try {
        Require(shaders.vertex.stage == AuthoredShaderStage::Vertex && shaders.pixel.stage == AuthoredShaderStage::Pixel,
                "Invalid authored shader stages");
        auto state = std::make_shared<State>();
        state->gpu = &gpu;
        state->shaders = std::move(shaders);
        vk::ProgramSources sources;
        sources.name = "authored shader";
        // The record form (GameRecordForm): the banks as constant-block
        // uniforms (see BankUniforms) and the vertex inputs pulled from their
        // streams, so that a draw's values are constant words like any (in its
        // record, batched, captured and replayed with the draw); else storage
        // blocks streamed per draw and vertex attributes.
        std::vector<PulledVertexInput> pulled;
        state->pulled = false;
        sources.vertex = state->pulled ? PullVertexInputs(BankUniforms(state->shaders.vertex.glsl, nullptr),
                                                          state->shaders.vertex, &pulled)
                                       : state->shaders.vertex.glsl;
        sources.fragment = state->pulled ? BankUniforms(state->shaders.pixel.glsl, nullptr) : state->shaders.pixel.glsl;
        sources.vertex = GuardLoops(sources.vertex);
        sources.fragment = GuardLoops(sources.fragment);
        // (Record form: every value is the draw's own, in its record, also in
        // windows recorded once: the resident variant's instanced uniforms.)
        if (state->pulled) {
            static const std::regex uniform(R"(\buniform\s+(?:(?:lowp|mediump|highp)\s+)?\w+\s+(\w+)\s*(?:\[[^\]]*\])?\s*;)");
            std::set<std::string> names;
            for (const std::string *text : {&sources.vertex, &sources.fragment})
                for (std::sregex_iterator it(text->begin(), text->end(), uniform), end; it != end; ++it)
                    names.insert((*it)[1].str());
            sources.residentInstanced.assign(names.begin(), names.end());
        }
        // FOREVERVIEWER_AUTHORED_GLSL_DUMP=DIR (diagnostic): each pair's text
        // before the Vulkan rewrite, as DIR/NNNN.vert / NNNN.frag.
        if (const char *directory = std::getenv("FOREVERVIEWER_AUTHORED_GLSL_DUMP")) {
            static std::atomic<unsigned> dumped{0};
            const unsigned index = dumped++;
            char name[32];
            for (int stage = 0; stage < 2; ++stage) {
                std::snprintf(name, sizeof name, "/%04u.%s", index, stage ? "frag" : "vert");
                if (FILE *out = std::fopen((std::string(directory) + name).c_str(), "wb")) {
                    const std::string &text = stage ? sources.fragment : sources.vertex;
                    std::fwrite(text.data(), 1, text.size(), out);
                    std::fclose(out);
                }
            }
        }
        std::string message;
        state->program = vk::Program::Build(gpu.GetDevice(), sources, &message);
        if (!state->program) throw std::runtime_error(message);
        for (auto &input : pulled) {
            const vk::Constant &slot = state->program->Uniform(input.uniform);
            if (slot.Valid()) state->streams.push_back({std::move(input), slot});
        }
        if (state->pulled) {
            state->tableBinding = state->program->BlockBinding(VertexFetchTableBlock);
            Require(state->streams.empty() || (state->tableBinding >= 0 && gpu.BufferTable() != VK_NULL_HANDLE),
                    "Pulled program without its buffer table");
        }
        for (unsigned index = 0; index < 2; ++index) {
            const auto &source = index ? state->shaders.pixel : state->shaders.vertex;
            state->blocks[index].reserve(source.uniformBlocks.size());
            for (const auto &layout : source.uniformBlocks) {
                const vk::Constant &slot = state->program->Uniform("fvb_" + layout.name);
                if (slot.Valid()) {
                    Require(layout.bytes > 0 && layout.bytes <= BankCapacity(layout.bank) && layout.bytes % 16u == 0u &&
                                    slot.count * 16u <= layout.bytes,
                            "Unexpected constant bank layout");
                    state->blocks[index].push_back({-1, layout, slot, slot.count});
                    continue;
                }
                // (A bank left a block: bound as one.)
                const int binding = state->program->BlockBinding(layout.name);
                if (binding < 0) continue;
                Require(layout.bytes > 0 && layout.bytes <= BankCapacity(layout.bank) &&
                                binding < static_cast<int>(vk::StorageBufferBindings),
                        "Unexpected constant bank layout");
                state->blocks[index].push_back({binding, layout, {}, 0u});
            }
            for (const auto &sampler : source.samplers) {
                const vk::Constant &slot = state->program->Sampler(sampler.name);
                if (!slot.Valid()) continue;
                state->samplers[index].push_back({sampler, slot});
            }
            if (index == 0) state->clipPlane = state->program->Uniform("fv_clip_plane");
            else state->dsySign = state->program->Uniform("fv_dsy_sign");
            if (index == 1 && source.alphaTest) {
                constexpr const char *names[]{"fv_alpha_compare", "fv_alpha_reference", "fv_alpha_precision"};
                for (unsigned field = 0; field < state->alphaUniforms.size(); ++field)
                    state->alphaUniforms[field] = state->program->Uniform(names[field]);
                state->fogEnabled = state->program->Uniform("fv_fog_enabled");
                state->fogColor = state->program->Uniform("fv_fog_color");
                state->zeroAlpha = state->program->Uniform("fv_zero_alpha");
            }
        }
        return std::unique_ptr<AuthoredShaderPipeline>(new AuthoredShaderPipeline(std::move(state)));
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return {};
    }
}

std::unique_ptr<AuthoredShaderDrawScope> AuthoredShaderPipeline::Bind(
        const AuthoredShaderStageBindings &vertex,
        const AuthoredShaderStageBindings &pixel,
        std::string *error) {
    if (error) error->clear();
    try {
        Require(vertex.alphaTest.compare == 8, "Alpha test belongs to the pixel stage");
        Require(pixel.alphaTest.compare >= 1 && pixel.alphaTest.compare <= 8 &&
                pixel.alphaTest.reference <= 255 &&
                pixel.alphaTest.precision <= 8, "Invalid or unqualified authored alpha-test state");
        Require(pixel.alphaTest.compare == 8 || state_->shaders.pixel.alphaTest,
                "Alpha test requires a float4 COLOR0 output");
        const std::array<const AuthoredShaderStageBindings *, 2> inputs{&vertex, &pixel};
        vk::Gpu &gpu = *state_->gpu;
        // Validate the entire resource set before changing any binding.
        for (unsigned index = 0; index < 2; ++index) {
            Require(state_->blocks[index].empty() || inputs[index]->constants, "Missing shader constants");
            for (const auto &sampler : state_->samplers[index]) {
                const auto &textures = inputs[index]->textures;
                const auto matches = std::count_if(textures.begin(), textures.end(),
                        [&](const auto &texture) { return texture.slot == sampler.layout.slot; });
                Require(matches == 1, "Missing or duplicate shader texture binding");
                const auto found = std::find_if(textures.begin(), textures.end(),
                        [&](const auto &texture) { return texture.slot == sampler.layout.slot; });
                Require(gpu.IsTexture(found->texture), "Uninitialized shader texture");
            }
        }
        auto previous = std::make_unique<AuthoredShaderDrawScope::State>(state_);
        vk::DrawState &state = *previous->target;
        state.UseProgram(state_->program.get());
        for (unsigned index = 0; index < 2; ++index) {
            for (const auto &block : state_->blocks[index]) {
                const void *data = BankData(*inputs[index]->constants, block.layout.bank);
                if (block.binding >= 0) {
                    const vk::RingSpan span = state.Stream(data, block.layout.bytes);
                    state.StorageBuffer(static_cast<std::uint32_t>(block.binding), span.buffer, span.offset,
                                        block.layout.bytes);
                    continue;
                }
                // (The words as they are: an integer or boolean bank's too.)
                state.SetFloats(block.slot, static_cast<const float *>(data), 4u, block.registers);
            }
            for (const auto &sampler : state_->samplers[index]) {
                const auto &textures = inputs[index]->textures;
                const auto input = std::find_if(textures.begin(), textures.end(),
                        [&](const auto &texture) { return texture.slot == sampler.layout.slot; });
                if (input->sampler) state.SetTexture(sampler.slot, input->texture, *input->sampler);
                else state.SetTexture(sampler.slot, input->texture);
            }
        }
        const std::array<std::uint32_t, 3> alpha{
                pixel.alphaTest.compare, pixel.alphaTest.reference, pixel.alphaTest.precision};
        for (unsigned field = 0; field < alpha.size(); ++field)
            state.SetUnsigned(state_->alphaUniforms[field], alpha[field]);
        if (state_->fogEnabled.Valid()) state.SetUnsigned(state_->fogEnabled, pixel.alphaTest.fog ? 1u : 0u);
        if (state_->fogColor.Valid()) state.SetFloats(state_->fogColor, pixel.alphaTest.fogColor.data(), 3u, 1);
        if (state_->zeroAlpha.Valid()) state.SetUnsigned(state_->zeroAlpha, pixel.alphaTest.zeroAlpha ? 1u : 0u);
        if (state_->clipPlane.Valid()) state.SetFloats(state_->clipPlane, pixel.alphaTest.clipPlane.data(), 4u, 1);
        if (state_->dsySign.Valid()) {
            const float sign = state.IsTopOrigin() ? 1.0f : -1.0f;
            state.SetFloats(state_->dsySign, &sign, 1u, 1);
        }
        return std::unique_ptr<AuthoredShaderDrawScope>(new AuthoredShaderDrawScope(std::move(previous)));
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return {};
    }
}

std::unique_ptr<AuthoredShaderDrawScope> AuthoredShaderPipeline::BindNative(
        const CPlugShaderPass &pass, const NativeAuthoredStageResources &vertex,
        const NativeAuthoredStageResources &pixel, std::string *error) {
    if (error) error->clear();
    try {
        Require(ProgramFromPass(pass, 0) == state_->sources[0] &&
                ProgramFromPass(pass, 1) == state_->sources[1], "Stale authored GPU program pair");
        const std::array<const NativeAuthoredBindings *, 2> layouts{
                &state_->sources[0]->bindings, &state_->sources[1]->bindings};
        const std::array<const NativeAuthoredStageResources *, 2> resources{&vertex, &pixel};
        const std::array<const NativeAuthoredBindings *, 2> resolvedLoads{
                &static_cast<AuthoredShaderGpu *>(pass.FileGpu(0))->BindingState(),
                &static_cast<AuthoredShaderGpu *>(pass.FileGpu(1))->BindingState()};
        return BindNativeResolved(layouts, resources, [&](unsigned stage) {
            auto *gpu = static_cast<AuthoredShaderGpu *>(pass.FileGpu(stage));
            return gpu->ResolveRegisters(pass, stage, resources[stage]->value, error);
        }, error, &resolvedLoads);
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return nullptr;
    }
}

std::unique_ptr<AuthoredShaderDrawScope> AuthoredShaderPipeline::BindNative(
        const NativeAuthoredBindings &vertexBindings, const NativeAuthoredStageResources &vertex,
        const NativeAuthoredBindings &pixelBindings, const NativeAuthoredStageResources &pixel,
        std::string *error) {
    const std::array<const NativeAuthoredBindings *, 2> layouts{&vertexBindings, &pixelBindings};
    const std::array<const NativeAuthoredStageResources *, 2> resources{&vertex, &pixel};
    return BindNativeResolved(layouts, resources, [&](unsigned stage) {
        const auto &resource = *resources[stage];
        return resource.passFx
            ? ResolveNativeAuthoredRegisters(*layouts[stage], *resource.passFx, resource.value, error)
            : ResolveNativeAuthoredRegisters(*layouts[stage], resource.value, error);
    }, error);
}

std::unique_ptr<AuthoredShaderDrawScope> AuthoredShaderPipeline::BindNativeResolved(
        const std::array<const NativeAuthoredBindings *, 2> &layouts,
        const std::array<const NativeAuthoredStageResources *, 2> &resources,
        const std::function<std::optional<NativeAuthoredRegisters>(unsigned)> &resolve,
        std::string *error, const std::array<const NativeAuthoredBindings *, 2> *resolvedLoads) {
    if (error) error->clear();
    // (A crowd's capture keeps batched draws only: this one is not drawn.)
    if (CrowdCapture *capture = CrowdCapturing()) {
        capture->Fail("a draw of the car's programs cannot be batched");
        if (error) *error = "crowd capture";
        return nullptr;
    }
    try {
        static const bool traceTimes = std::getenv("FOREVERVIEWER_TRACE_GAME_TIMES") != nullptr;
        static std::atomic<std::uint64_t> resolveNs{0}, bindNs{0}, binds{0};
        const auto now = [] { return static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()); };
        const std::uint64_t t0 = traceTimes ? now() : 0u;
        std::uint64_t resolved = 0u;
        struct Times {
            bool on; std::uint64_t start; std::uint64_t *resolved; std::uint64_t (*now)();
            ~Times() {
                if (!on || *resolved == 0u) return;
                const std::uint64_t end = now();
                resolveNs += *resolved - start; bindNs += end - *resolved;
                if (++binds % 20000u == 0u)
                    std::fprintf(stderr, "game-times per bind: resolve %.2f us, bind %.2f us\n",
                                 resolveNs.exchange(0) / 20000e3, bindNs.exchange(0) / 20000e3);
            }
        } times{traceTimes, t0, &resolved, +now};
        std::array<AuthoredShaderConstantValues, 2> constants;
        std::array<AuthoredShaderStageBindings, 2> bindings;
        for (unsigned stage = 0; stage < layouts.size(); ++stage) {
            const auto values = resolve(stage);
            if (!values) return {};
            static_assert(sizeof(constants[stage].floating) == sizeof(values->floating));
            static_assert(sizeof(constants[stage].integer) == sizeof(values->integer));
            std::memcpy(constants[stage].floating.data(), values->floating.data(), sizeof(values->floating));
            std::memcpy(constants[stage].integer.data(), values->integer.data(), sizeof(values->integer));
            constants[stage].boolean = values->boolean;
            bindings[stage].constants = &constants[stage];
            bindings[stage].alphaTest = resources[stage]->alphaTest;
            for (const auto &sampler : layouts[stage]->samplers) {
                auto texture = resources[stage]->texture ? resources[stage]->texture(sampler) : std::nullopt;
                if (!texture) throw std::runtime_error("Unresolved native sampler: " + sampler.name);
                texture->slot = sampler.slot;
                bindings[stage].textures.push_back(*texture);
            }
        }
        // Bind uploads immediately and owns no pointers to these CPU vectors.
        if (traceTimes) resolved = now();
        auto scope = Bind(bindings[0], bindings[1], error);
        if (scope) {
            if (GameSlotRecorder *recorder = GameSlotRecording(); recorder != nullptr && recorder->records) {
                if (state_->pulled) RecordDynamics(resolvedLoads ? *resolvedLoads : layouts, *recorder);
                else recorder->uncacheable = true;
            }
        }
        return scope;
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return {};
    }
}

void AuthoredShaderPipeline::RecordDynamics(const std::array<const NativeAuthoredBindings *, 2> &loads,
                                            GameSlotRecorder &recorder) {
    GameSlotAdd add;
    add.layers = recorder.pass;
    add.complete = recorder.complete;
    add.maskSize = recorder.maskSize;
    const auto &registry = NativeAuthoredBuiltinRegistry();
    std::uint32_t words = 0u;
    const auto dynamic = [&](unsigned stage, const NativeAuthoredLoad &load, AuthoredConstantBank bank) {
        if (!load.builtin) return;
        const bool layer = GameBuiltinReadsLayers(load.definition);
        if (GameBuiltinUnkept(load.definition) || (layer && (load.lateSampler || !recorder.pass))) {
            recorder.uncacheable = true;
            recorder.reasons |= GameBuiltinUnkept(load.definition) ? 128u : load.lateSampler ? 256u : 512u;
            return;
        }
        if (load.lateSampler || !(layer || GameBuiltinPerFrame(load.definition))) return;
        const std::uint32_t registers = registry[load.definition].registers;
        for (const auto &block : state_->blocks[stage]) {
            if (block.layout.bank != bank) continue;
            // (A bank left a storage block, or registers past the uniform:
            // not kept / not read.)
            if (block.binding >= 0) {
                recorder.uncacheable = true;
                recorder.reasons |= 1024u;
                return;
            }
            if (load.slot >= block.registers) return;
            const std::uint32_t taken = std::min(registers, block.registers - load.slot);
            if (taken != registers) {
                recorder.uncacheable = true;
                recorder.reasons |= 2048u;
            }
            GameSlotAdd::Dynamic value;
            value.unit = words;
            value.usage = load.usage;
            value.count = static_cast<std::uint16_t>(taken);
            value.definition = static_cast<std::uint16_t>(load.definition);
            value.bank = bank;
            value.layer = layer;
            value.clouds = layer && load.definition == 152u && recorder.pass != nullptr &&
                    recorder.pass->ProjectsClouds(load.usage);
            value.uniform = block.slot;
            value.element = load.slot;
            add.dynamics.push_back(value);
            words += 4u * taken;
            return;
        }
    };
    for (unsigned stage = 0; stage < 2; ++stage) {
        for (unsigned bank = 0; bank < loads[stage]->loads.size(); ++bank)
            for (const auto &load : loads[stage]->loads[bank]) dynamic(stage, load, static_cast<AuthoredConstantBank>(bank));
        for (const auto &load : loads[stage]->fixed)
            if (load.definition < registry.size()) dynamic(stage, load, registry[load.definition].bank);
    }
    recorder.adds.push_back(std::move(add));
}

bool AuthoredShaderPipeline::AddBatched(
        const NativeAuthoredBindings &vertexBindings, const NativeAuthoredStageResources &vertex,
        const NativeAuthoredBindings &pixelBindings, const NativeAuthoredStageResources &pixel,
        const AuthoredVertexStream *streams, std::size_t streamCount, VkBuffer indices,
        std::uint32_t count, std::uint32_t firstIndex, std::int32_t vertexOffset, std::string *error) {
    const std::array<const NativeAuthoredBindings *, 2> layouts{&vertexBindings, &pixelBindings};
    const std::array<const NativeAuthoredStageResources *, 2> resources{&vertex, &pixel};
    return AddBatchedResolved(layouts, resources, [&](unsigned stage) {
        const auto &resource = *resources[stage];
        return resource.passFx
                ? ResolveNativeAuthoredRegisters(*layouts[stage], *resource.passFx, resource.value, error)
                : ResolveNativeAuthoredRegisters(*layouts[stage], resource.value, error);
    }, streams, streamCount, indices, count, firstIndex, vertexOffset, error);
}

bool AuthoredShaderPipeline::AddBatched(
        const CPlugShaderPass &pass, const NativeAuthoredStageResources &vertex,
        const NativeAuthoredStageResources &pixel, const AuthoredVertexStream *streams, std::size_t streamCount,
        VkBuffer indices, std::uint32_t count, std::uint32_t firstIndex, std::int32_t vertexOffset,
        std::string *error) {
    if (ProgramFromPass(pass, 0) != state_->sources[0] || ProgramFromPass(pass, 1) != state_->sources[1]) {
        if (error) *error = "Stale authored GPU program pair";
        return false;
    }
    const std::array<const NativeAuthoredBindings *, 2> layouts{
            &state_->sources[0]->bindings, &state_->sources[1]->bindings};
    const std::array<const NativeAuthoredStageResources *, 2> resources{&vertex, &pixel};
    // (The loads as the pass's GPU stages resolve them: late samplers named.)
    const std::array<const NativeAuthoredBindings *, 2> resolvedLoads{
            &static_cast<AuthoredShaderGpu *>(pass.FileGpu(0))->BindingState(),
            &static_cast<AuthoredShaderGpu *>(pass.FileGpu(1))->BindingState()};
    return AddBatchedResolved(layouts, resources, [&](unsigned stage) {
        auto *gpu = static_cast<AuthoredShaderGpu *>(pass.FileGpu(stage));
        return gpu->ResolveRegisters(pass, stage, resources[stage]->value, error);
    }, streams, streamCount, indices, count, firstIndex, vertexOffset, error, &resolvedLoads);
}

namespace {
// Rewriting a pair for batched draws takes milliseconds, and many materials share a pair: one program per pair
// (and device), kept while any pipeline uses it.
std::shared_ptr<GameBatchProgram> SharedBatchProgram(vk::Gpu &gpu, const CompiledAuthoredShaderPair &shaders,
                                                     std::string *message) {
    vk::ProgramKeyHasher hasher;
    const void *device = &gpu;
    hasher.Bytes(&device, sizeof device);
    for (const CompiledAuthoredShader *stage : {&shaders.vertex, &shaders.pixel}) {
        hasher.Text(stage->glsl);
        for (const auto &block : stage->uniformBlocks) {
            hasher.Text(block.name);
            const auto bank = static_cast<std::uint64_t>(block.bank);
            hasher.Bytes(&bank, sizeof bank);
        }
        for (const auto &sampler : stage->samplers) {
            hasher.Text(sampler.name);
            hasher.Bytes(&sampler.slot, sizeof sampler.slot);
        }
        for (const auto &input : stage->inputs) {
            hasher.Text(input.name);
            hasher.Bytes(&input.index, sizeof input.index);
            hasher.Bytes(&input.location, sizeof input.location);
        }
    }
    const vk::ProgramKey key = hasher.Value();
    static std::mutex mutex;
    static std::map<vk::ProgramKey, std::weak_ptr<GameBatchProgram>> made;
    std::lock_guard<std::mutex> lock(mutex);
    if (auto found = made.find(key); found != made.end())
        if (auto alive = found->second.lock()) return alive;
    std::shared_ptr<GameBatchProgram> program = GameBatchProgram::Create(gpu, shaders, message);
    if (program) made[key] = program;
    return program;
}
}  // namespace

bool AuthoredShaderPipeline::AddBatchedResolved(
        const std::array<const NativeAuthoredBindings *, 2> &layouts,
        const std::array<const NativeAuthoredStageResources *, 2> &resources,
        const std::function<std::optional<NativeAuthoredRegisters>(unsigned)> &resolve,
        const AuthoredVertexStream *streams, std::size_t streamCount, VkBuffer indices,
        std::uint32_t count, std::uint32_t firstIndex, std::int32_t vertexOffset, std::string *error,
        const std::array<const NativeAuthoredBindings *, 2> *resolvedLoads) {
    if (error) error->clear();
    {
        std::lock_guard<std::mutex> lock(state_->batchMutex);
        if (!state_->batchTried) {
            state_->batchTried = true;
            std::string message;
            const auto start = LoadProfile::Clock::now();
            state_->batch = SharedBatchProgram(*state_->gpu, state_->shaders, &message);
            LoadProfile::Add("draw/game batch program", LoadProfile::Since(start));
            if (!state_->batch && std::getenv("FOREVERVIEWER_TRACE_GAME_BATCH") != nullptr)
                std::fprintf(stderr, "game-batch unavailable: %s\n", message.c_str());
        }
    }
    const GameBatchProgram *batch = state_->batch.get();
    if (batch == nullptr) return false;
    try {
        const NativeAuthoredStageResources &pixel = *resources[1];
        std::array<std::optional<NativeAuthoredRegisters>, 2> values;
        for (unsigned stage = 0; stage < 2; ++stage) {
            values[stage] = resolve(stage);
            if (!values[stage]) return false;
        }
        thread_local std::vector<std::uint32_t> words;
        words.assign(static_cast<std::size_t>(batch->SlotUnits()) * 4u, 0u);
        for (const auto &bank : batch->Banks()) {
            const auto &registers = *values[bank.stage];
            const NativeAuthoredWords *source = bank.bank == AuthoredConstantBank::Float ? registers.floating.data()
                    : bank.bank == AuthoredConstantBank::Integer ? registers.integer.data() : registers.boolean.data();
            const std::size_t available = bank.bank == AuthoredConstantBank::Float ? registers.floating.size()
                    : bank.bank == AuthoredConstantBank::Integer ? registers.integer.size() : registers.boolean.size();
            Require(bank.registers <= available, "Batched bank exceeds its registers");
            std::memcpy(words.data() + bank.first * 4u, source, bank.registers * sizeof(NativeAuthoredWords));
        }
        vk::DrawState &target = AuthoredTarget(*state_->gpu);
        for (const auto &sampler : batch->Samplers()) {
            const auto &reflected = layouts[sampler.stage]->samplers;
            const auto found = std::find_if(reflected.begin(), reflected.end(),
                    [&](const auto &candidate) { return candidate.slot == sampler.slot; });
            Require(found != reflected.end(), "Batched sampler without reflection");
            auto texture = resources[sampler.stage]->texture ? resources[sampler.stage]->texture(*found)
                                                             : std::optional<AuthoredShaderTextureBinding>{};
            if (!texture) throw std::runtime_error("Unresolved native sampler: " + found->name);
            Require(state_->gpu->IsTexture(texture->texture), "Uninitialized shader texture");
            words[sampler.word] = target.BindlessIndex(texture->texture, texture->sampler ? &*texture->sampler : nullptr,
                                                       sampler.kind);
        }
        const AuthoredShaderAlphaTest &alpha = pixel.alphaTest;
        std::uint32_t *unit = words.data() + batch->AlphaUnit() * 4u;
        unit[0] = alpha.compare;
        unit[1] = alpha.reference;
        unit[2] = alpha.precision;
        unit[3] = alpha.zeroAlpha ? 1u : 0u;
        unit = words.data() + batch->FogUnit() * 4u;
        unit[0] = alpha.fog ? 1u : 0u;
        std::memcpy(unit + 1, alpha.fogColor.data(), 3u * sizeof(float));
        std::memcpy(words.data() + batch->ClipUnit() * 4u, alpha.clipPlane.data(), 4u * sizeof(float));
        for (const auto &attribute : batch->Attributes()) {
            const AuthoredVertexStream *stream = nullptr;
            for (std::size_t i = 0; i < streamCount; ++i)
                if (streams[i].declaration == attribute.declaration) stream = streams + i;
            Require(stream != nullptr && stream->buffer != VK_NULL_HANDLE, "Missing batched vertex stream");
            Require(stream->type <= EPlugVDclType_UByte4 || stream->type == EPlugVDclType_Short4N ||
                            (stream->type == EPlugVDclType_Dec3N && (attribute.usedMask & 8u) == 0u),
                    "Unsupported batched vertex format");
            const auto pulled = PulledStream(state_->gpu->BufferTableIndex(stream->buffer), stream->offset,
                                             stream->stride, stream->type, attribute.usedMask);
            Require(pulled.has_value(), "Unpullable batched stream");
            std::memcpy(words.data() + attribute.unit * 4u, pulled->data(), sizeof *pulled);
        }
        const vk::DrawState::Saved state = target.Save();
        // A crowd's capture: the draw kept (not drawn), with every built-in
        // its program loads.
        if (CrowdCapture *capture = CrowdCapturing()) {
            CrowdCapturedDraw captured;
            captured.program = batch;
            captured.shaders = &state_->shaders;
            captured.state = InternGameState(state);
            captured.indices = indices;
            captured.count = count;
            captured.firstIndex = firstIndex;
            captured.vertexOffset = vertexOffset;
            captured.words = words;
            const auto &registry = NativeAuthoredBuiltinRegistry();
            const auto load = [&](unsigned stage, const NativeAuthoredBindings &bindings, const NativeAuthoredLoad &entry,
                                  AuthoredConstantBank bank) {
                std::uint32_t registers = 0u;
                std::string name;
                float programDefault = 0.0f;
                if (entry.builtin) {
                    if (entry.definition >= registry.size()) return;
                    registers = registry[entry.definition].registers;
                } else {
                    if (entry.definition >= bindings.parameters.size()) return;
                    const auto &parameter = bindings.parameters[entry.definition];
                    registers = parameter.vectors * parameter.elements;
                    name = parameter.name;
                    if (parameter.valueStart < bindings.defaults.size())
                        std::memcpy(&programDefault, &bindings.defaults[parameter.valueStart][0], sizeof programDefault);
                }
                for (const auto &kept : batch->Banks()) {
                    if (kept.stage != stage || kept.bank != bank || entry.slot >= kept.registers) continue;
                    captured.loads.push_back({kept.first + entry.slot, std::min(registers, kept.registers - entry.slot),
                                              entry.builtin ? entry.definition : UINT32_MAX, entry.usage,
                                              static_cast<std::uint8_t>(stage), std::move(name), programDefault});
                    return;
                }
            };
            for (unsigned stage = 0; stage < 2; ++stage) {
                const NativeAuthoredBindings &loads = resolvedLoads ? *(*resolvedLoads)[stage] : *layouts[stage];
                for (unsigned bank = 0; bank < loads.loads.size(); ++bank)
                    for (const auto &entry : loads.loads[bank])
                        load(stage, loads, entry, static_cast<AuthoredConstantBank>(bank));
                for (const auto &entry : loads.fixed)
                    if (entry.definition < registry.size()) load(stage, loads, entry, registry[entry.definition].bank);
            }
            if (!capture->pending) capture->Fail("a draw of the car's programs without its values");
            else captured.values = *capture->pending;
            captured.cloudUsages = capture->pendingClouds;
            captured.uvGenerations = capture->pendingGenerations;
            captured.uvHalves = capture->pendingHalves;
            if (capture->skinnable)
                for (const auto &sampler : batch->Samplers()) {
                    const auto &reflected = layouts[sampler.stage]->samplers;
                    const auto found = std::find_if(reflected.begin(), reflected.end(),
                            [&](const auto &candidate) { return candidate.slot == sampler.slot; });
                    if (found == reflected.end() || found->name != "Diffuse_Gloss") continue;
                    if (sampler.kind != 0u) capture->Fail("the car's skin is sampled as other than a 2D image");
                    captured.skinWords.push_back(sampler.word);
                }
            for (const auto &sampler : batch->Samplers()) {
                const auto &reflected = layouts[sampler.stage]->samplers;
                const auto found = std::find_if(reflected.begin(), reflected.end(),
                        [&](const auto &candidate) { return candidate.slot == sampler.slot; });
                if (found == reflected.end()) continue;
                if (found->name == "HemiSpec") {
                    if (sampler.kind != 0u) capture->Fail("the car's HemiSpec is sampled as other than a 2D image");
                    captured.hemiWords.push_back(sampler.word);
                    continue;
                }
                if (found->name != "LightFromMap") continue;
                if (sampler.kind != 0u) capture->Fail("the car's LightFromMap is sampled as other than a 2D image");
                captured.lightFromMapWords.push_back(sampler.word);
            }
            capture->draws.push_back(std::move(captured));
            return true;
        }
        GameBatch::For(target).Add(target, state, false, *batch, indices, words.data(), count, firstIndex, vertexOffset);
        if (GameSlotRecorder *recorder = GameSlotRecording()) {
            GameSlotAdd add;
            add.program = batch;
            add.state = InternGameState(state);
            add.indices = indices;
            add.count = count;
            add.firstIndex = firstIndex;
            add.vertexOffset = vertexOffset;
            add.words = words;
            add.complete = recorder->complete;
            add.maskSize = recorder->maskSize;
            const auto &registry = NativeAuthoredBuiltinRegistry();
            add.layers = recorder->pass;
            add.fixed = recorder->fixed;
            const auto dynamic = [&](unsigned stage, const NativeAuthoredLoad &load, AuthoredConstantBank bank) {
                if (!load.builtin) return;
                const bool layer = GameBuiltinReadsLayers(load.definition);
                // (A fixed-function pass's per-frame values of its fixed
                // state: not made again from the kept draws.)
                const bool fixedState = recorder->fixed != nullptr && load.definition < registry.size() &&
                        registry[load.definition].fixedRegister != UINT32_MAX && GameBuiltinPerFrame(load.definition);
                if (GameBuiltinUnkept(load.definition) || fixedState ||
                        (layer && (load.lateSampler || (!recorder->pass && !recorder->fixed)))) {
                    recorder->uncacheable = true;
                    recorder->reasons |= GameBuiltinUnkept(load.definition) ? 128u : load.lateSampler ? 256u : 512u;
                    return;
                }
                if (load.lateSampler || !(layer || GameBuiltinPerFrame(load.definition))) return;
                const std::uint32_t registers = registry[load.definition].registers;
                for (const auto &kept : batch->Banks()) {
                    if (kept.stage != stage || kept.bank != bank) continue;
                    // (Registers past the bank's end: the program reads none.)
                    if (load.slot >= kept.registers) return;
                    const std::uint32_t taken = std::min(registers, kept.registers - load.slot);
                    add.dynamics.push_back({kept.first + load.slot, load.usage, static_cast<std::uint16_t>(taken),
                                            static_cast<std::uint16_t>(load.definition), bank, layer});
                    add.dynamics.back().clouds = layer && load.definition == 152u && recorder->pass != nullptr &&
                            recorder->pass->ProjectsClouds(load.usage);
                    if (taken != registers) {
                        recorder->uncacheable = true;
                        recorder->reasons |= 64u;
                    }
                    return;
                }
            };
            for (unsigned stage = 0; stage < 2; ++stage) {
                const NativeAuthoredBindings &loads = resolvedLoads ? *(*resolvedLoads)[stage] : *layouts[stage];
                for (unsigned bank = 0; bank < loads.loads.size(); ++bank)
                    for (const auto &load : loads.loads[bank])
                        dynamic(stage, load, static_cast<AuthoredConstantBank>(bank));
                for (const auto &load : loads.fixed)
                    if (load.definition < registry.size()) dynamic(stage, load, registry[load.definition].bank);
            }
            recorder->adds.push_back(std::move(add));
        }
        return true;
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return false;
    }
}

bool AuthoredShaderPipeline::Pulled() const { return state_->pulled; }

bool AuthoredShaderPipeline::SetPulledStreams(const AuthoredVertexStream *streams, std::size_t streamCount,
                                              VkBuffer indices, std::string *error) {
    if (error) error->clear();
    vk::DrawState &target = AuthoredTarget(*state_->gpu);
    for (const auto &pulled : state_->streams) {
        const AuthoredVertexStream *stream = nullptr;
        for (std::size_t i = 0; i < streamCount; ++i)
            if (streams[i].declaration == pulled.input.declaration) stream = streams + i;
        if (stream == nullptr || stream->buffer == VK_NULL_HANDLE) {
            if (error) *error = "Missing vertex stream";
            return false;
        }
        // (By its buffer's table entry: reads stay inside it.)
        const auto words = PulledStream(state_->gpu->BufferTableIndex(stream->buffer), stream->offset,
                                        stream->stride, stream->type, pulled.input.usedMask);
        if (!words) {
            if (error) *error = "Unpullable vertex stream";
            return false;
        }
        target.Set(pulled.slot, static_cast<int>((*words)[0]), static_cast<int>((*words)[1]),
                   static_cast<int>((*words)[2]), static_cast<int>((*words)[3]));
    }
    if (state_->tableBinding >= 0)
        target.StorageBuffer(static_cast<std::uint32_t>(state_->tableBinding), state_->gpu->BufferTable(), 0u,
                             state_->gpu->BufferTableBytes());
    vk::VertexInputState &vertices = target.Vertices();
    vertices.Clear();
    vertices.indexBuffer = indices;
    vertices.indexType = VK_INDEX_TYPE_UINT32;
    return true;
}


} // namespace foreverviewer
