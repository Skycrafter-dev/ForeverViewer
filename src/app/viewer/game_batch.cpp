#include "app/viewer/game_batch.h"

#include "app/viewer/authored_stream_pull.h"
#include "engine/resources/plug_gpu_geometry.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

namespace foreverviewer {

namespace {

void Require(bool condition, const std::string &message) {
    if (!condition) throw std::runtime_error(message);
}

// As AuthoredShaderGeometry routes a vertex input (its semantic to a
// declaration).
std::optional<EPlugVDcl> Declaration(const AuthoredShaderSemantic &input) {
    std::string name = input.name;
    for (auto &c : name) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - ('a' - 'A'));
    const auto packed = ReflectPlugGpuGeometry(true, {{PlugGpuSemanticUsage(name), input.index}}, {}).inputs;
    for (unsigned index = 0; index < 22; ++index) {
        const auto declaration = static_cast<EPlugVDcl>(index);
        if (packed == PlugVDclDefaultMask(declaration)) return declaration;
    }
    return {};
}

struct BankText {
    std::string name, instance, member;
    std::uint32_t registers = 0;
};

// The stage's constant banks, removed from `text` (their reads renamed to
// the slot's at `first` + their offset), in their order.
std::vector<BankText> TakeBanks(std::string &text, std::uint32_t &next, std::vector<std::uint32_t> &firsts) {
    static const std::regex bank(
            R"(layout\s*\(\s*std140\s*\)\s*uniform\s+(\w+)\s*\{\s*(\w+)\s+(\w+)\s*\[\s*(\d+)\s*\]\s*;\s*\}\s*(\w+)\s*;)");
    std::vector<BankText> banks;
    std::smatch match;
    std::string out;
    auto begin = text.cbegin();
    while (std::regex_search(begin, text.cend(), match, bank)) {
        Require(match[2].str() == "vec4", "Constant bank of type " + match[2].str());
        out.append(begin, match[0].first);
        banks.push_back({match[1].str(), match[5].str(), match[3].str(),
                         static_cast<std::uint32_t>(std::stoul(match[4].str()))});
        begin = match[0].second;
    }
    out.append(begin, text.cend());
    for (const auto &found : banks) {
        firsts.push_back(next);
        const std::string from = found.instance + "." + found.member + "[";
        const std::string to = "fvGameSlot[fvSlotBase + " + std::to_string(next) + "u + ";
        for (std::size_t at = out.find(from); at != std::string::npos; at = out.find(from, at + to.size()))
            out.replace(at, from.size(), to);
        next += found.registers;
    }
    text = std::move(out);
    return banks;
}

// Removes `uniform TYPE NAME;` for the epilogue's values (the wrapper sets
// them from the slot instead); returns whether it was there.
bool TakeUniform(std::string &text, const std::string &type, const std::string &name) {
    const std::regex declaration("uniform\\s+" + type + "\\s+" + name + "\\s*;");
    std::smatch match;
    if (!std::regex_search(text, match, declaration)) return false;
    text.replace(static_cast<std::size_t>(match.position(0)), static_cast<std::size_t>(match.length(0)),
                 type + " " + name + ";");
    return true;
}

std::string RenameMain(const std::string &text) {
    static const std::regex entry(R"(void\s+main\s*\(\s*\))");
    Require(std::regex_search(text, entry), "Program without main");
    return std::regex_replace(text, entry, "void fvGameMain()");
}

// After the #version and #extension lines.
std::string Insert(const std::string &text, const std::string &declarations) {
    std::size_t at = 0u;
    std::istringstream lines(text);
    std::string line;
    std::size_t offset = 0u;
    while (std::getline(lines, line)) {
        const std::size_t next = offset + line.size() + 1u;
        if (line.rfind("#version", 0) == 0 || line.rfind("#extension", 0) == 0) at = next;
        else if (!line.empty()) break;
        offset = next;
    }
    return text.substr(0, at) + declarations + text.substr(at);
}

const char *SlotDeclarations =
        "#extension GL_ARB_shader_draw_parameters : require\n"
        "#extension GL_EXT_buffer_reference : require\n"
        "#extension GL_EXT_buffer_reference_uvec2 : require\n"
        "#extension GL_EXT_nonuniform_qualifier : require\n"
        "layout(std430, binding = 0) readonly buffer FvGameSlots { vec4 fvGameSlot[]; };\n"
        "uint fvSlotBase;\n";

}  // namespace

GameBatchProgram::~GameBatchProgram() = default;

std::unique_ptr<GameBatchProgram> GameBatchProgram::Create(vk::Gpu &gpu, const CompiledAuthoredShaderPair &shaders,
                                                           std::string *error) {
    if (error) error->clear();
    try {
        Require(gpu.GetDevice().Capabilities().bufferDeviceAddress, "No buffer device address");
        auto result = std::unique_ptr<GameBatchProgram>(new GameBatchProgram);
        std::string vertex = shaders.vertex.glsl, pixel = shaders.pixel.glsl;
        std::uint32_t next = 0u;
        std::vector<std::uint32_t> firsts;
        const auto vertexBanks = TakeBanks(vertex, next, firsts);
        const auto pixelBanks = TakeBanks(pixel, next, firsts);
        const auto bankOf = [&](const CompiledAuthoredShader &stage, const std::string &name) {
            for (const auto &block : stage.uniformBlocks)
                if (block.name == name) return block.bank;
            throw std::runtime_error("Unreflected constant bank " + name);
        };
        for (std::size_t i = 0; i < vertexBanks.size(); ++i)
            result->banks_.push_back({0u, bankOf(shaders.vertex, vertexBanks[i].name), firsts[i], vertexBanks[i].registers});
        for (std::size_t i = 0; i < pixelBanks.size(); ++i)
            result->banks_.push_back({1u, bankOf(shaders.pixel, pixelBanks[i].name), firsts[vertexBanks.size() + i],
                                      pixelBanks[i].registers});
        // The samplers' indices, four words a unit.
        const std::uint32_t samplerFirst = next;
        std::uint32_t samplerWords = 0u;
        for (unsigned stage = 0; stage < 2; ++stage) {
            const auto &reflection = stage ? shaders.pixel : shaders.vertex;
            std::string &text = stage ? pixel : vertex;
            for (const auto &sampler : reflection.samplers) {
                static const std::regex declaration(R"(uniform\s+(sampler2D|samplerCube|sampler3D)\s+(\w+)\s*;)");
                std::smatch match;
                std::uint8_t kind = 0u;
                std::string alias = "fvTex2D";
                for (auto begin = text.cbegin(); std::regex_search(begin, text.cend(), match, declaration);
                     begin = match[0].second) {
                    if (match[2].str() != sampler.name) continue;
                    kind = match[1].str() == "samplerCube" ? 1u : match[1].str() == "sampler3D" ? 2u : 0u;
                    alias = kind == 1u ? "fvTexCube" : kind == 2u ? "fvTex3D" : "fvTex2D";
                    break;
                }
                const std::uint32_t word = samplerFirst * 4u + samplerWords++;
                result->samplers_.push_back({stage, sampler.slot, word, kind});
                // Its uses (not its declaration) read the table at the
                // draw's index.
                const std::string read = alias + "[nonuniformEXT(floatBitsToUint(fvGameSlot[fvSlotBase + " +
                        std::to_string(word / 4u) + "u][" + std::to_string(word % 4u) + "]))]";
                const std::regex use("\\b" + sampler.name + "\\b");
                std::string out;
                std::size_t last = 0u;
                for (std::sregex_iterator it(text.begin(), text.end(), use), end; it != end; ++it) {
                    const std::size_t at = static_cast<std::size_t>(it->position(0));
                    const std::size_t lineStart = text.rfind('\n', at) == std::string::npos ? 0u : text.rfind('\n', at) + 1u;
                    const bool inDeclaration = text.compare(lineStart, 8u, "uniform ") == 0;
                    out.append(text, last, at - last);
                    out += inDeclaration ? sampler.name : read;
                    last = at + sampler.name.size();
                }
                out.append(text, last, std::string::npos);
                text = std::move(out);
            }
        }
        next = samplerFirst + (samplerWords + 3u) / 4u;
        result->alphaUnit_ = next++;
        result->fogUnit_ = next++;
        result->clipUnit_ = next++;
        // The vertex program's inputs, pulled from their streams.
        static const std::regex input(R"(layout\s*\(\s*location\s*=\s*(\d+)\s*\)\s*in\s+vec4\s+(\w+)\s*;)");
        std::string fetches;
        {
            std::smatch match;
            std::string out;
            auto begin = vertex.cbegin();
            while (std::regex_search(begin, vertex.cend(), match, input)) {
                out.append(begin, match[0].first);
                const auto location = static_cast<std::uint32_t>(std::stoul(match[1].str()));
                out += "vec4 " + match[2].str() + ";";
                const AuthoredShaderSemantic *semantic = nullptr;
                for (const auto &candidate : shaders.vertex.inputs)
                    if (candidate.location == location) semantic = &candidate;
                Require(semantic != nullptr, "Unreflected vertex input");
                const auto declaration = Declaration(*semantic);
                Require(declaration.has_value(), "Unsupported vertex semantic");
                result->attributes_.push_back({location, *declaration, next, semantic->usedMask});
                fetches += "    " + match[2].str() + " = fvFetch(floatBitsToUint(fvGameSlot[fvSlotBase + " +
                        std::to_string(next) + "u]), uint(gl_VertexID));\n";
                ++next;
                begin = match[0].second;
            }
            out.append(begin, vertex.cend());
            vertex = std::move(out);
        }
        result->slotUnits_ = next;
        const std::string units = std::to_string(next) + "u";
        // The vertex program: the slot of its instance, the clip plane and
        // the inputs, then its own main.
        const bool vertexClip = TakeUniform(vertex, "vec4", "fv_clip_plane");
        vertex = RenameMain(vertex);
        vertex = Insert(vertex, std::string(SlotDeclarations) + VertexFetchFunction() +
                                "layout(location = 31) flat out uint fvSlotVarying;\n");
        vertex += "void main() {\n"
                  "    fvSlotBase = uint(gl_BaseInstanceARB + gl_InstanceID) * " + units + ";\n"
                  "    fvSlotVarying = fvSlotBase;\n";
        if (vertexClip) vertex += "    fv_clip_plane = fvGameSlot[fvSlotBase + " + std::to_string(result->clipUnit_) + "u];\n";
        vertex += fetches + "    fvGameMain();\n}\n";
        // The pixel program: the slot from the vertex's, the epilogue's values.
        std::string setPixel = "    fvSlotBase = fvSlotVarying;\n";
        const std::string alpha = "floatBitsToUint(fvGameSlot[fvSlotBase + " + std::to_string(result->alphaUnit_) + "u])";
        const std::string fog = "fvGameSlot[fvSlotBase + " + std::to_string(result->fogUnit_) + "u]";
        if (TakeUniform(pixel, "uint", "fv_alpha_compare")) setPixel += "    fv_alpha_compare = " + alpha + ".x;\n";
        if (TakeUniform(pixel, "uint", "fv_alpha_reference")) setPixel += "    fv_alpha_reference = " + alpha + ".y;\n";
        if (TakeUniform(pixel, "uint", "fv_alpha_precision")) setPixel += "    fv_alpha_precision = " + alpha + ".z;\n";
        if (TakeUniform(pixel, "uint", "fv_zero_alpha")) setPixel += "    fv_zero_alpha = " + alpha + ".w;\n";
        if (TakeUniform(pixel, "uint", "fv_fog_enabled")) setPixel += "    fv_fog_enabled = floatBitsToUint(" + fog + ".x);\n";
        if (TakeUniform(pixel, "vec3", "fv_fog_color")) setPixel += "    fv_fog_color = " + fog + ".yzw;\n";
        pixel = RenameMain(pixel);
        pixel = Insert(pixel, std::string(SlotDeclarations) + "layout(location = 31) flat in uint fvSlotVarying;\n");
        pixel += "void main() {\n" + setPixel + "    fvGameMain();\n}\n";

        vk::ProgramSources sources;
        sources.name = "game batch";
        sources.vertex = GuardLoops(vertex);
        sources.fragment = GuardLoops(pixel);
        std::string message;
        result->program_ = vk::Program::Build(gpu.GetDevice(), sources, &message);
        Require(result->program_ != nullptr, "Batched program: " + message);
        result->slotBinding_ = result->program_->BlockBinding("FvGameSlots");
        Require(result->slotBinding_ >= 0, "Batched program without its slots");
        result->dsySign_ = result->program_->Uniform("fv_dsy_sign");
        result->tableBinding_ = result->program_->BlockBinding(VertexFetchTableBlock);
        result->table_ = gpu.BufferTable();
        result->tableBytes_ = gpu.BufferTableBytes();
        Require(result->attributes_.empty() || (result->tableBinding_ >= 0 && gpu.BufferTable() != VK_NULL_HANDLE),
                "Batched program without its buffer table");
        if (std::getenv("FOREVERVIEWER_GAME_BATCH_DUMP") != nullptr)
            std::fprintf(stderr, "game-batch vertex:\n%s\ngame-batch pixel:\n%s\n", vertex.c_str(), pixel.c_str());
        return result;
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return {};
    }
}

GameBatch &GameBatch::For(vk::DrawState &ds) {
    thread_local std::unordered_map<const vk::DrawState *, GameBatch> batches;
    return batches[&ds];
}

namespace {
// The parts of a draw state a run's draws share.
bool SameRun(const vk::DrawState::Saved &a, const vk::DrawState::Saved &b) {
    vk::PipelineDesc first = a.desc, second = b.desc;
    first.source = second.source = nullptr;
    first.program = second.program = 0u;
    first.vertexBindingCount = second.vertexBindingCount = 0u;
    first.vertexAttributeCount = second.vertexAttributeCount = 0u;
    return std::memcmp(&first, &second, sizeof first) == 0 && a.viewport == b.viewport &&
            a.depthRange == b.depthRange && a.scissorEnabled == b.scissorEnabled && a.scissor == b.scissor &&
            a.depthBias == b.depthBias && a.stencil == b.stencil && a.blendConstants == b.blendConstants &&
            a.topOrigin == b.topOrigin && a.cullEnabled == b.cullEnabled && a.cullFace == b.cullFace;
}
}  // namespace

void GameBatch::Add(vk::DrawState &ds, const vk::DrawState::Saved &state, bool interned,
                    const GameBatchProgram &program, VkBuffer indices, const std::uint32_t *slotWords,
                    std::uint32_t indexCount, std::uint32_t firstIndex, std::int32_t vertexOffset) {
    const std::size_t words = static_cast<std::size_t>(program.SlotUnits()) * 4u;
    std::uint32_t *slot = Append(ds, state, interned, program, indices, indexCount, firstIndex, vertexOffset);
    std::memcpy(slot, slotWords, words * sizeof(std::uint32_t));
}

std::uint32_t *GameBatch::Append(vk::DrawState &ds, const vk::DrawState::Saved &state, bool interned,
                                 const GameBatchProgram &program, VkBuffer indices, std::uint32_t indexCount,
                                 std::uint32_t firstIndex, std::int32_t vertexOffset) {
    if (!commands_.empty() && (program_ != &program || indices_ != indices ||
                               (state_ != &state && !SameRun(*state_, state))))
        Flush(ds);
    if (commands_.empty()) {
        program_ = &program;
        indices_ = indices;
        if (interned) {
            state_ = &state;
        } else {
            owned_ = state;
            state_ = &owned_;
        }
    }
    const std::size_t words = static_cast<std::size_t>(program.SlotUnits()) * 4u;
    VkDrawIndexedIndirectCommand command{};
    command.indexCount = indexCount;
    command.instanceCount = 1u;
    command.firstIndex = firstIndex;
    command.vertexOffset = vertexOffset;
    command.firstInstance = static_cast<std::uint32_t>(commands_.size());
    commands_.push_back(command);
    const std::size_t at = slots_.size();
    slots_.resize(at + words);
    return slots_.data() + at;
}

void GameBatch::DropLast() {
    if (commands_.empty()) return;
    commands_.pop_back();
    slots_.resize(static_cast<std::size_t>(program_->SlotUnits()) * 4u * commands_.size());
    if (commands_.empty()) program_ = nullptr;
}

void GameBatch::Flush(vk::DrawState &ds) {
    if (commands_.empty()) return;
    // FOREVERVIEWER_TRACE_GAME_BATCH: draws per run, per 2000 runs.
    static const bool trace = std::getenv("FOREVERVIEWER_TRACE_GAME_BATCH") != nullptr;
    if (trace) {
        static std::atomic<std::uint64_t> runs{0}, draws{0};
        draws += commands_.size();
        if (++runs % 2000u == 0u)
            std::fprintf(stderr, "game-batch runs 2000, draws %llu\n", static_cast<unsigned long long>(draws.exchange(0)));
    }
    const vk::DrawState::Saved current = ds.Save();
    const bool batching = ds.Batching();
    ds.Batch(false);
    ds.Restore(*state_);
    ds.UseProgram(program_->Program());
    vk::VertexInputState &vertices = ds.Vertices();
    vertices.Clear();
    vertices.indexBuffer = indices_;
    vertices.indexType = VK_INDEX_TYPE_UINT32;
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    if (program_->DsySign().Valid()) {
        const float sign = ds.IsTopOrigin() ? 1.0f : -1.0f;
        ds.SetFloats(program_->DsySign(), &sign, 1u, 1);
    }
    if (program_->TableBinding() >= 0)
        ds.StorageBuffer(static_cast<std::uint32_t>(program_->TableBinding()), program_->Table(), 0u,
                         program_->TableBytes());
    const vk::RingSpan slots = ds.Stream(slots_.data(), slots_.size() * sizeof(std::uint32_t));
    ds.StorageBuffer(static_cast<std::uint32_t>(program_->SlotBinding()), slots.buffer, slots.offset,
                     slots_.size() * sizeof(std::uint32_t));
    const vk::RingSpan commands = ds.Stream(commands_.data(), commands_.size() * sizeof(VkDrawIndexedIndirectCommand));
    ds.DrawIndexedIndirect(commands.buffer, commands.offset, static_cast<std::uint32_t>(commands_.size()),
                           sizeof(VkDrawIndexedIndirectCommand));
    ds.Restore(current);
    ds.Batch(batching);
    commands_.clear();
    slots_.clear();
    program_ = nullptr;
}

bool GameBuiltinPerFrame(std::uint32_t definition) {
    switch (definition) {
    case 0: case 4: case 7: case 9: case 35: case 36: case 112: case 118: case 119: case 137: case 140: case 164:
    case 165: case 173: case 174: case 175: case 176: case 177: case 200:
        return true;
    default:
        return false;
    }
}

bool GameBuiltinReadsLayers(std::uint32_t definition) {
    switch (definition) {
    case 149: case 150: case 152: case 153: case 154: case 155: case 156:
        return true;
    default:
        return false;
    }
}

bool GameBuiltinUnkept(std::uint32_t definition) {
    switch (definition) {
    case 179:
        return true;
    default:
        return false;
    }
}

GameSlotRecorder *&GameSlotRecording() {
    thread_local GameSlotRecorder *recorder = nullptr;
    return recorder;
}

const vk::DrawState::Saved *InternGameState(const vk::DrawState::Saved &state) {
    static std::mutex mutex;
    static std::deque<vk::DrawState::Saved> states;
    std::lock_guard<std::mutex> lock(mutex);
    for (const auto &known : states)
        if (SameRun(known, state)) return &known;
    // (Without the frame's buffers: a run binds its own.)
    states.push_back(state);
    auto &kept = states.back();
    kept.program = nullptr;
    kept.vertices = {};
    kept.storage = {};
    kept.storageBuffers = {};
    return &kept;
}

void FlushGameBatch(vk::DrawState &ds) {
    GameBatch &batch = GameBatch::For(ds);
    if (!batch.Empty()) batch.Flush(ds);
}

namespace {
thread_local const vk::DrawState *batchScope = nullptr;
}

GameBatchScope::GameBatchScope(vk::DrawState &ds) : ds_(ds), previous_(batchScope) { batchScope = &ds; }

GameBatchScope::~GameBatchScope() {
    FlushGameBatch(ds_);
    batchScope = previous_;
}

bool GameBatchScope::Active(const vk::DrawState &ds) { return batchScope == &ds; }

bool GameBatching() {
    static const bool enabled = std::getenv("FOREVERVIEWER_GAME_NO_BATCH") == nullptr;
    return enabled;
}

}  // namespace foreverviewer
