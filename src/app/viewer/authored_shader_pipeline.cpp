#include "app/viewer/authored_shader_pipeline.h"
#include "app/vk/load_profile.h"
#include "app/viewer/authored_shader_gpu.h"
#include "engine/rendering/plug_shader.h"

#include <algorithm>
#include <cstdio>
#include <chrono>
#include <atomic>
#include <cstdlib>
#include <regex>
#include <string>
#include <vector>
#include <cstring>
#include <stdexcept>

namespace foreverviewer {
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
    vk::Constant fogEnabled{}, fogColor{}, zeroAlpha{}, clipPlane{}, dsySign{};
    bool bound = false;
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
        std::string *error) {
    auto linked = LinkAuthoredShaderStages(vertex, pixel, error);
    return linked ? Create(gpu, std::move(*linked), error) : nullptr;
}

std::unique_ptr<AuthoredShaderPipeline> AuthoredShaderPipeline::Create(vk::Gpu &gpu,
        const CPlugShaderPass &pass, std::string *error) {
    if (error) error->clear();
    try {
        const auto translateStart = LoadProfile::Clock::now();
        const auto vertex = ProgramFromPass(pass, 0), pixel = ProgramFromPass(pass, 1);
        LoadProfile::Add("authored/translate", LoadProfile::Since(translateStart));
        auto result = Create(gpu, vertex->stage, pixel->stage, error);
        if (result) result->state_->sources = {vertex, pixel};
        return result;
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return nullptr;
    }
}

std::unique_ptr<AuthoredShaderPipeline> AuthoredShaderPipeline::Create(vk::Gpu &gpu,
        CompiledAuthoredShaderPair shaders, std::string *error) {
    if (error) error->clear();
    try {
        Require(shaders.vertex.stage == AuthoredShaderStage::Vertex && shaders.pixel.stage == AuthoredShaderStage::Pixel,
                "Invalid authored shader stages");
        auto state = std::make_shared<State>();
        state->gpu = &gpu;
        state->shaders = std::move(shaders);
        vk::ProgramSources sources;
        sources.name = "authored shader";
        // FOREVERVIEWER_GAME_BANK_UNIFORMS=1 (experimental): the banks as
        // constant-block uniforms (see BankUniforms); else storage blocks
        // streamed per draw (cheaper while each draw writes its own).
        static const bool bankUniforms = std::getenv("FOREVERVIEWER_GAME_BANK_UNIFORMS") != nullptr;
        sources.vertex = bankUniforms ? BankUniforms(state->shaders.vertex.glsl, nullptr) : state->shaders.vertex.glsl;
        sources.fragment = bankUniforms ? BankUniforms(state->shaders.pixel.glsl, nullptr) : state->shaders.pixel.glsl;
        std::string message;
        state->program = vk::Program::Build(gpu.GetDevice(), sources, &message);
        if (!state->program) throw std::runtime_error(message);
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
        return BindNativeResolved(layouts, resources, [&](unsigned stage) {
            auto *gpu = static_cast<AuthoredShaderGpu *>(pass.FileGpu(stage));
            return gpu->ResolveRegisters(pass, stage, resources[stage]->value, error);
        }, error);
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
        std::string *error) {
    if (error) error->clear();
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
        return Bind(bindings[0], bindings[1], error);
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return {};
    }
}

} // namespace foreverviewer
