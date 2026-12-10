#include "app/vk/program.h"
#include "app/vk/load_profile.h"
#include "app/vk/program_cache.h"
#include "app/vk/pipeline.h"
#include "app/vk/spirv_lint.h"

#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#if __has_include(<glslang/SPIRV/GlslangToSpv.h>)
#include <glslang/SPIRV/GlslangToSpv.h>
#else
#include <SPIRV/GlslangToSpv.h>
#endif

#include <algorithm>
#include <atomic>
#include <unordered_set>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <string_view>
#include <unordered_map>

namespace foreverviewer::vk {

namespace {

// ---------------------------------------------------------------- lexing

bool IsIdentStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool IsIdent(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

// Top-level statements of preprocessed GLSL (no comments). Directives
// (#version, #extension, #line, #pragma) are statements of their own.
struct Statement {
    std::string text;
    bool directive = false;
    bool function = false;
};

std::vector<Statement> SplitStatements(const std::string &source) {
    std::vector<Statement> statements;
    std::string current;
    std::size_t at = 0u;
    int braces = 0;
    int parens = 0;
    // Whether the text before the statement's first brace ends in ')': a
    // function body, not a block (whose layout may hold parentheses).
    bool functionHead = false;
    const auto flush = [&](bool function) {
        std::size_t first = current.find_first_not_of(" \t\r\n");
        if (first != std::string::npos) statements.push_back({current.substr(first), false, function});
        current.clear();
        functionHead = false;
    };
    while (at < source.size()) {
        const char c = source[at];
        if (c == '#' && braces == 0 && current.find_first_not_of(" \t\r\n") == std::string::npos) {
            const std::size_t end = source.find('\n', at);
            const std::string line = source.substr(at, end == std::string::npos ? std::string::npos : end - at);
            current.clear();
            statements.push_back({line, true, false});
            at = end == std::string::npos ? source.size() : end + 1u;
            continue;
        }
        current.push_back(c);
        ++at;
        if (c == '(') {
            ++parens;
        } else if (c == ')') {
            --parens;
        } else if (c == '{') {
            if (braces == 0) {
                const std::size_t last = current.find_last_not_of(" \t\r\n", current.size() - 2u);
                functionHead = last != std::string::npos && current[last] == ')';
            }
            ++braces;
        } else if (c == '}') {
            --braces;
            if (braces == 0 && functionHead) flush(true);
        } else if (c == ';' && braces == 0 && parens == 0) {
            flush(false);
        }
    }
    flush(false);
    return statements;
}

// Words and punctuation of a declaration.
std::vector<std::string> Tokens(const std::string &text) {
    std::vector<std::string> tokens;
    std::size_t at = 0u;
    while (at < text.size()) {
        const char c = text[at];
        if (std::isspace(static_cast<unsigned char>(c))) { ++at; continue; }
        if (IsIdent(c) || c == '.') {
            std::size_t end = at;
            while (end < text.size() && (IsIdent(text[end]) || text[end] == '.')) ++end;
            tokens.push_back(text.substr(at, end - at));
            at = end;
            continue;
        }
        tokens.emplace_back(1u, c);
        ++at;
    }
    return tokens;
}

const std::set<std::string> &Qualifiers() {
    static const std::set<std::string> words{
            "uniform", "in", "out", "inout", "buffer", "const", "flat", "smooth", "noperspective", "centroid",
            "sample", "invariant", "precise", "lowp", "mediump", "highp", "readonly", "writeonly", "coherent",
            "restrict", "volatile", "shared", "patch"};
    return words;
}

struct Declarator {
    std::string name;
    std::string arrayText;  // inside the brackets, empty for none
    bool array = false;
    std::string initializer;
};

struct Declaration {
    std::set<std::string> qualifiers;
    std::string layout;  // inside layout( ), empty for none
    std::string type;
    std::vector<Declarator> declarators;
};

// Parses `qualifiers type name[n] = init, name2;` (without the ';').
std::optional<Declaration> ParseDeclaration(const std::string &text) {
    auto tokens = Tokens(text);
    while (!tokens.empty() && tokens.back() == ";") tokens.pop_back();
    Declaration declaration;
    std::size_t at = 0u;
    while (at < tokens.size()) {
        if (tokens[at] == "layout") {
            if (at + 1u >= tokens.size() || tokens[at + 1u] != "(") return std::nullopt;
            int depth = 0;
            std::string inner;
            for (at += 1u; at < tokens.size(); ++at) {
                if (tokens[at] == "(") { if (depth++ > 0) inner += "("; continue; }
                if (tokens[at] == ")") { if (--depth == 0) break; inner += ")"; continue; }
                if (!inner.empty() && IsIdent(inner.back()) && IsIdent(tokens[at][0])) inner += ' ';
                inner += tokens[at];
            }
            declaration.layout += (declaration.layout.empty() ? "" : ",") + inner;
            ++at;
            continue;
        }
        if (Qualifiers().count(tokens[at]) != 0u) {
            declaration.qualifiers.insert(tokens[at]);
            ++at;
            continue;
        }
        break;
    }
    if (at >= tokens.size()) return std::nullopt;
    declaration.type = tokens[at++];
    while (at < tokens.size()) {
        if (!IsIdentStart(tokens[at][0])) return std::nullopt;
        Declarator declarator;
        declarator.name = tokens[at++];
        if (at < tokens.size() && tokens[at] == "[") {
            declarator.array = true;
            int depth = 0;
            for (; at < tokens.size(); ++at) {
                if (tokens[at] == "[") { if (depth++ > 0) declarator.arrayText += "["; continue; }
                if (tokens[at] == "]") { if (--depth == 0) { ++at; break; } declarator.arrayText += "]"; continue; }
                declarator.arrayText += tokens[at];
            }
        }
        if (at < tokens.size() && tokens[at] == "=") {
            int depth = 0;
            for (++at; at < tokens.size(); ++at) {
                if (tokens[at] == "(" || tokens[at] == "[" || tokens[at] == "{") ++depth;
                if (tokens[at] == ")" || tokens[at] == "]" || tokens[at] == "}") --depth;
                if (tokens[at] == "," && depth == 0) break;
                declarator.initializer += tokens[at] + " ";
            }
        }
        declaration.declarators.push_back(std::move(declarator));
        if (at < tokens.size() && tokens[at] == ",") { ++at; continue; }
        if (at < tokens.size()) return std::nullopt;
    }
    if (declaration.declarators.empty()) return std::nullopt;
    return declaration;
}

// ------------------------------------------------------------ type facts

struct TypeFacts {
    ConstantType type = ConstantType::None;
    std::uint32_t align = 4u;
    std::uint32_t size = 4u;       // of one element, std140
    std::uint32_t columns = 1u;    // locations / matrix columns
    std::uint32_t components = 1u;
    bool integer = false;
    int textureKind = -1;
};

TypeFacts Facts(const std::string &type) {
    static const std::map<std::string, TypeFacts> table{
            {"float", {ConstantType::Float, 4u, 4u, 1u, 1u, false}},
            {"vec2", {ConstantType::Vec2, 8u, 8u, 1u, 2u, false}},
            {"vec3", {ConstantType::Vec3, 16u, 12u, 1u, 3u, false}},
            {"vec4", {ConstantType::Vec4, 16u, 16u, 1u, 4u, false}},
            {"int", {ConstantType::Int, 4u, 4u, 1u, 1u, true}},
            {"ivec2", {ConstantType::IVec2, 8u, 8u, 1u, 2u, true}},
            {"ivec3", {ConstantType::IVec3, 16u, 12u, 1u, 3u, true}},
            {"ivec4", {ConstantType::IVec4, 16u, 16u, 1u, 4u, true}},
            {"uint", {ConstantType::UInt, 4u, 4u, 1u, 1u, true}},
            {"uvec2", {ConstantType::UVec2, 8u, 8u, 1u, 2u, true}},
            {"uvec3", {ConstantType::UVec3, 16u, 12u, 1u, 3u, true}},
            {"uvec4", {ConstantType::UVec4, 16u, 16u, 1u, 4u, true}},
            {"bool", {ConstantType::Bool, 4u, 4u, 1u, 1u, true}},
            {"bvec2", {ConstantType::IVec2, 8u, 8u, 1u, 2u, true}},
            {"bvec3", {ConstantType::IVec3, 16u, 12u, 1u, 3u, true}},
            {"bvec4", {ConstantType::IVec4, 16u, 16u, 1u, 4u, true}},
            {"mat2", {ConstantType::Mat2, 16u, 32u, 2u, 2u, false}},
            {"mat3", {ConstantType::Mat3, 16u, 48u, 3u, 3u, false}},
            {"mat4", {ConstantType::Mat4, 16u, 64u, 4u, 4u, false}},
            {"sampler2D", {ConstantType::Texture, 4u, 4u, 1u, 1u, true, Tex2D}},
            {"samplerCube", {ConstantType::Texture, 4u, 4u, 1u, 1u, true, TexCube}},
            {"sampler3D", {ConstantType::Texture, 4u, 4u, 1u, 1u, true, Tex3D}},
            {"sampler2DArray", {ConstantType::Texture, 4u, 4u, 1u, 1u, true, Tex2DArray}},
            {"sampler2DShadow", {ConstantType::Texture, 4u, 4u, 1u, 1u, true, Tex2DShadow}},
            {"samplerCubeShadow", {ConstantType::Texture, 4u, 4u, 1u, 1u, true, TexCubeShadow}},
            {"sampler2DMS", {ConstantType::Texture, 4u, 4u, 1u, 1u, true, Tex2DMS}},
    };
    const auto found = table.find(type);
    return found != table.end() ? found->second : TypeFacts{};
}

const char *KindAlias(int kind) {
    static const char *names[] = {"fvTex2D", "fvTexCube", "fvTex3D", "fvTex2DArray",
                                  "fvTex2DShadow", "fvTexCubeShadow", "fvTex2DMS"};
    return names[kind];
}

const char *KindType(int kind) {
    static const char *names[] = {"sampler2D", "samplerCube", "sampler3D", "sampler2DArray",
                                  "sampler2DShadow", "samplerCubeShadow", "sampler2DMS"};
    return names[kind];
}

constexpr int StorageImageFirst = 8;

bool IsImageType(const std::string &type) {
    return type.rfind("image", 0u) == 0u || type.rfind("uimage", 0u) == 0u || type.rfind("iimage", 0u) == 0u;
}

std::vector<std::string> SplitLayout(const std::string &layout) {
    std::vector<std::string> parts;
    std::string current;
    for (char c : layout) {
        if (c == ',') {
            if (!current.empty()) parts.push_back(current);
            current.clear();
        } else if (!std::isspace(static_cast<unsigned char>(c))) {
            current.push_back(c);
        }
    }
    if (!current.empty()) parts.push_back(current);
    return parts;
}

std::uint32_t AlignUp(std::uint32_t value, std::uint32_t alignment) {
    return (value + alignment - 1u) / alignment * alignment;
}

// --------------------------------------------------------- the rewrite

struct UniformMember {
    std::string name;
    std::string type;
    std::uint32_t count = 1u;
    bool array = false;
    bool push = false;  // in the push constant block
    TypeFacts facts;
    Constant slot;
};

struct StageText {
    std::string source;
    EShLanguage language = EShLangVertex;
    std::string preprocessed;
    std::vector<Statement> statements;
};

// FOREVERVIEWER_PUSH_CONSTANTS=0 keeps every uniform in the block.
bool PushConstantsEnabled() {
    static const bool push = [] {
        const char *value = std::getenv("FOREVERVIEWER_PUSH_CONSTANTS");
        return value == nullptr || std::strcmp(value, "0") != 0;
    }();
    return push;
}

class Rewriter {
public:
    // records: the record variant (see Program::Records): the constants
    // other than the large arrays are read from the draw's record.
    explicit Rewriter(const ProgramSources &sources, bool records = false, std::uint32_t pushLimit = 128u)
        : specialized_(sources.specialized.begin(), sources.specialized.end()),
          late_(sources.lateSpecialized.begin(), sources.lateSpecialized.end()),
          instanced_(sources.instanced.begin(), sources.instanced.end()),
          frame_(sources.frame.begin(), sources.frame.end()), records_(records),
          pushInBlock_(sources.pushInBlock), pushLimit_(pushLimit) {
        const auto add = [&](const std::string &text, EShLanguage language) {
            if (text.empty()) return;
            StageText stage;
            stage.source = text;
            stage.language = language;
            stages_.push_back(std::move(stage));
        };
        add(sources.vertex, EShLangVertex);
        add(sources.geometry, EShLangGeometry);
        add(sources.fragment, EShLangFragment);
        add(sources.compute, EShLangCompute);
        if (PushConstantsEnabled()) pushNames_.insert(sources.pushConstants.begin(), sources.pushConstants.end());
    }

    bool Run(std::string *error) {
        for (auto &stage : stages_) {
            if (!Preprocess(stage, error)) return false;
            stage.statements = SplitStatements(stage.preprocessed);
            CollectConstants(stage);
        }
        for (auto &stage : stages_) {
            if (!CollectUniforms(stage, error)) return false;
        }
        ChoosePush();
        LayOut();
        if (!CheckSpecialized(error)) return false;
        split_ = records_ && !instanced_.empty();
        for (const auto &member : members_) {
            if (Frame(member)) frameNames_.insert(member.name);
        }
        if (split_) {
            for (const auto &stage : stages_) {
                if (stage.language != EShLangVertex && stage.language != EShLangFragment) {
                    if (error != nullptr) *error = "records: only vertex and fragment stages";
                    return false;
                }
            }
            // The instanced uniforms, packed in the record in block order
            // (std140 rules, as LayOut places them in the block).
            std::vector<const UniformMember *> order;
            for (const auto &member : members_) {
                if (instanced_.count(member.name) == 0u || Large(member) || specialized_.count(member.name) != 0u) {
                    continue;
                }
                order.push_back(&member);
            }
            std::stable_sort(order.begin(), order.end(), [](const UniformMember *a, const UniformMember *b) {
                return a->slot.offset < b->slot.offset;
            });
            std::uint32_t offset = 0u;
            for (const UniformMember *pointer : order) {
                const UniformMember &member = *pointer;
                const std::uint32_t size = MemberBytes(member);
                offset = AlignUp(offset, MemberAlign(member));
                recordNames_.insert(member.name);
                recordOffsets_[member.name] = offset;
                if (!copies_.empty() && copies_.back().from + copies_.back().size == member.slot.offset &&
                    copies_.back().to + copies_.back().size == offset) {
                    copies_.back().size += size;
                } else {
                    copies_.push_back({member.slot.offset, offset, size});
                }
                offset += size;
            }
            if (recordNames_.empty()) {
                if (error != nullptr) *error = "records: no instanced constants";
                return false;
            }
            recordBytes_ = AlignUp(std::max(offset, 16u), 16u);
            // The large arrays (light sets...) differ between draws too: a
            // record of their own, which the draw's record names in its
            // last 16 bytes, as whole records do.
            splitEnd_ = offset;
            for (const auto &member : members_) {
                if (Large(member)) largeNames_.insert(member.name);
            }
            if (!largeNames_.empty()) recordBytes_ += 16u;
        } else if (records_) {
            bool any = false;
            for (const auto &stage : stages_) {
                if (stage.language != EShLangVertex && stage.language != EShLangFragment) {
                    if (error != nullptr) *error = "records: only vertex and fragment stages";
                    return false;
                }
            }
            for (const auto &member : members_) {
                if (Large(member)) {
                    largeNames_.insert(member.name);
                    continue;
                }
                any = true;
                // Specialized constants stay specialization constants.
                if (specialized_.count(member.name) == 0u) recordNames_.insert(member.name);
            }
            if (!any) {
                if (error != nullptr) *error = "records: no constants";
                return false;
            }
            // The large arrays are a record of their own, which the draw's
            // record names after its constants.
            if (!largeNames_.empty()) recordBytes_ += 16u;
        }
        for (auto &stage : stages_) {
            if (!Emit(stage, error)) return false;
        }
        if (records_) {
            for (const auto &block : blockBindings_) {
                if (block.second == static_cast<int>(RecordBinding) ||
                    block.second == static_cast<int>(LargeRecordBinding) ||
                    (split_ && !frame_.empty() && block.second == static_cast<int>(FrameBinding))) {
                    if (error != nullptr) *error = "records: binding " + std::to_string(block.second) + " in use";
                    return false;
                }
            }
            // The draw's index travels to the fragment stage in the first
            // location no varying took.
            if (nextVarying_ >= 32u) {
                if (error != nullptr) *error = "records: no free varying location";
                return false;
            }
            for (auto &stage : stages_) {
                const std::string mark = "FV_DRAW_LOCATION";
                for (std::size_t at = stage.preprocessed.find(mark); at != std::string::npos;
                     at = stage.preprocessed.find(mark, at)) {
                    stage.preprocessed.replace(at, mark.size(), std::to_string(nextVarying_));
                }
            }
        }
        return true;
    }
    std::uint32_t RecordBytes() const { return recordBytes_; }
    const std::vector<RecordCopy> &Copies() const { return copies_; }
    const std::map<std::string, std::uint32_t> &RecordOffsets() const { return recordOffsets_; }
    bool Split() const { return split_; }
    // The byte ranges of the instanced uniforms in the constant bytes.
    // A member read from the frame buffer: a frame uniform of a split
    // record variant (not instanced, specialized, a sampler or pushed).
    bool Frame(const UniformMember &member) const {
        return split_ && frame_.count(member.name) != 0u && instanced_.count(member.name) == 0u &&
               specialized_.count(member.name) == 0u && member.facts.type != ConstantType::Texture;
    }
    std::vector<RecordCopy> FrameRanges() const {
        std::vector<RecordCopy> ranges;
        for (const auto &member : members_) {
            if (Frame(member)) ranges.push_back({member.slot.offset, 0u, MemberBytes(member)});
        }
        std::sort(ranges.begin(), ranges.end(), [](const RecordCopy &a, const RecordCopy &b) { return a.from < b.from; });
        return ranges;
    }
    std::vector<RecordCopy> InstancedRanges() const {
        std::vector<RecordCopy> ranges;
        for (const auto &member : members_) {
            if (instanced_.count(member.name) == 0u || Large(member) || specialized_.count(member.name) != 0u) {
                continue;
            }
            ranges.push_back({member.slot.offset, 0u, MemberBytes(member)});
        }
        return ranges;
    }
    void SubgroupRecords(bool on) { subgroupRecords_ = on; }
    // A member's alignment and size in the block (as LayOut places it).
    static std::uint32_t MemberAlign(const UniformMember &member) {
        const bool texture = member.facts.type == ConstantType::Texture;
        if (member.array || member.facts.columns > 1u) return 16u;
        return texture ? 4u : member.facts.align;
    }
    static std::uint32_t MemberBytes(const UniformMember &member) {
        const bool texture = member.facts.type == ConstantType::Texture;
        std::uint32_t stride = texture ? 4u : member.facts.size;
        if (member.array || member.facts.columns > 1u) stride = AlignUp(stride, 16u);
        return member.array ? stride * member.count : stride;
    }

    // Specialized uniforms keep their place in the block (under another
    // name) so the CPU's bytes do not move; the body reads the constant.
    bool CheckSpecialized(std::string *error) {
        std::uint32_t id = FirstSpecializationId;
        std::uint32_t words = 0u;
        int boolWord = -1;
        std::uint32_t bits = 0u;
        for (const auto &member : members_) {
            if (specialized_.count(member.name) == 0u) continue;
            const ConstantType type = member.facts.type;
            if (member.array || (type != ConstantType::Int && type != ConstantType::UInt && type != ConstantType::Bool)) {
                if (error != nullptr) *error = "specialized uniform " + member.name + " is not an int, uint or bool";
                return false;
            }
            Specialization specialization;
            specialization.id = id++;
            specialization.offset = member.slot.offset;
            if (type == ConstantType::Bool) {
                if (boolWord < 0) boolWord = static_cast<int>(words++);
                specialization.word = static_cast<std::uint8_t>(boolWord);
                specialization.bit = static_cast<std::uint8_t>(bits++);
            } else {
                specialization.word = static_cast<std::uint8_t>(words++);
            }
            specializations_.push_back(specialization);
        }
        // Late bools: one bit each of the last word, ids after the others.
        std::uint32_t lateBits = 0u;
        for (const auto &member : members_) {
            if (late_.count(member.name) == 0u) continue;
            if (member.array || member.facts.type != ConstantType::Bool || specialized_.count(member.name) != 0u) {
                if (error != nullptr) *error = "late-specialized uniform " + member.name + " is not a plain bool";
                return false;
            }
            Specialization specialization;
            specialization.id = id++;
            specialization.offset = member.slot.offset;
            specialization.word = static_cast<std::uint8_t>(LateWord);
            specialization.bit = static_cast<std::uint8_t>(lateBits++);
            specializations_.push_back(specialization);
        }
        if (words > LateWord || bits > 32u || lateBits > 31u || specializations_.size() > MaxSpecializedUniforms) {
            if (error != nullptr) *error = "too many specialized uniforms";
            return false;
        }
        return true;
    }
    const std::vector<Specialization> &Specializations() const { return specializations_; }

    const std::vector<StageText> &Stages() const { return stages_; }
    const std::vector<UniformMember> &Members() const { return members_; }
    std::uint32_t Bytes() const { return bytes_; }
    std::uint32_t LargeOffset() const { return largeOffset_; }
    std::uint32_t PushOffset() const { return pushOffset_; }
    std::uint32_t PushBytes() const { return pushBytes_; }
    const std::map<std::string, int> &Blocks() const { return blockBindings_; }
    const std::map<std::string, int> &Images() const { return images_; }
    const std::vector<VertexInput> &Inputs() const { return vertexInputs_; }
    std::uint32_t FragmentOutputs() const { return fragmentOutputs_; }
    std::uint32_t ClipDistances() const { return clipDistances_; }
    std::string Text(EShLanguage language) const {
        for (const auto &stage : stages_) if (stage.language == language) return stage.preprocessed;
        return {};
    }

private:
    bool Preprocess(StageText &stage, std::string *error) {
        // GL-only extensions the preprocessor would reject in a Vulkan
        // environment; their features are core in 450 or replaced below.
        std::string text = stage.source;
        for (const char *dropped : {"GL_ARB_explicit_uniform_location", "GL_ARB_gpu_shader5",
                                    "GL_ARB_shader_storage_buffer_object", "GL_ARB_separate_shader_objects"}) {
            for (std::size_t at = text.find(dropped); at != std::string::npos; at = text.find(dropped, at)) {
                const std::size_t line = text.rfind('\n', at);
                const std::size_t start = line == std::string::npos ? 0u : line + 1u;
                if (text.compare(start, 10u, "#extension") == 0) {
                    const std::size_t end = text.find('\n', at);
                    text.replace(start, (end == std::string::npos ? text.size() : end) - start, "");
                    at = start;
                } else {
                    at += std::strlen(dropped);
                }
            }
        }
        // Preprocess as 450 so the GLSL's own #version need not be Vulkan's.
        const std::size_t version = text.find("#version");
        if (version != std::string::npos) {
            const std::size_t end = text.find('\n', version);
            text.replace(version, end - version, "#version 450");
        } else {
            text = "#version 450\n" + text;
        }
        glslang::TShader shader(stage.language);
        const char *strings[] = {text.c_str()};
        shader.setStrings(strings, 1);
        shader.setEnvInput(glslang::EShSourceGlsl, stage.language, glslang::EShClientVulkan, 100);
        shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_2);
        shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_5);
        glslang::TShader::ForbidIncluder includer;
        std::string output;
        if (!shader.preprocess(GetDefaultResources(), 450, ECoreProfile, false, false,
                               EShMsgDefault, &output, includer)) {
            if (error != nullptr) *error = std::string("preprocessing: ") + shader.getInfoLog();
            return false;
        }
        // Drop #line markers: they only renumber messages.
        std::string cleaned;
        std::istringstream lines(output);
        for (std::string line; std::getline(lines, line);) {
            if (line.rfind("#line", 0u) == 0u) continue;
            cleaned += line;
            cleaned += '\n';
        }
        stage.preprocessed = std::move(cleaned);
        return true;
    }

    void CollectConstants(const StageText &stage) {
        for (const auto &statement : stage.statements) {
            if (statement.directive || statement.function) continue;
            const auto declaration = ParseDeclaration(statement.text);
            if (!declaration || declaration->qualifiers.count("const") == 0u) continue;
            for (const auto &declarator : declaration->declarators) {
                try {
                    constants_[declarator.name] = std::stoi(declarator.initializer);
                } catch (...) {
                }
            }
        }
    }

    std::optional<std::uint32_t> ArraySize(const std::string &text) const {
        if (text.empty()) return std::nullopt;
        try {
            std::size_t used = 0u;
            const int value = std::stoi(text, &used, 0);
            if (used == text.size()) return static_cast<std::uint32_t>(value);
        } catch (...) {
        }
        const auto found = constants_.find(text);
        if (found != constants_.end()) return static_cast<std::uint32_t>(found->second);
        return std::nullopt;
    }

    bool CollectUniforms(const StageText &stage, std::string *error) {
        for (const auto &statement : stage.statements) {
            if (statement.directive || statement.function) continue;
            if (statement.text.find('{') != std::string::npos) continue;
            const auto declaration = ParseDeclaration(statement.text);
            if (!declaration || declaration->qualifiers.count("uniform") == 0u) continue;
            if (IsImageType(declaration->type)) {
                for (const auto &declarator : declaration->declarators) {
                    if (images_.count(declarator.name) == 0u) {
                        const int binding = static_cast<int>(images_.size());
                        images_.emplace(declarator.name, binding);
                    }
                }
                continue;
            }
            const TypeFacts facts = Facts(declaration->type);
            if (facts.type == ConstantType::None) {
                if (error != nullptr) *error = "unsupported uniform type " + declaration->type;
                return false;
            }
            for (const auto &declarator : declaration->declarators) {
                if (known_.count(declarator.name) != 0u) continue;
                UniformMember member;
                member.name = declarator.name;
                member.type = declaration->type;
                member.facts = facts;
                member.array = declarator.array;
                if (declarator.array) {
                    const auto size = ArraySize(declarator.arrayText);
                    if (!size) {
                        if (error != nullptr) *error = "uniform array size " + declarator.arrayText;
                        return false;
                    }
                    member.count = *size;
                }
                known_.insert(member.name);
                members_.push_back(std::move(member));
            }
        }
        return true;
    }

    // std140 offsets, written as explicit offsets so the CPU's view and the
    // shader's cannot differ.
    // Two blocks: arrays of LargeArrayBytes or more (light lists, shadow
    // matrices), which change less often than the rest, upload on their
    // own (binding 1, at LargeOffset in the CPU's bytes).
    static constexpr std::uint32_t LargeArrayBytes = 256u;
    bool Large(const UniformMember &member) const {
        if (!member.array || member.facts.type == ConstantType::Texture) return false;
        return AlignUp(member.facts.size, 16u) * member.count >= LargeArrayBytes;
    }
    // A member's std140 alignment, element stride and size (samplers are
    // uint indices).
    static std::uint32_t Align(const UniformMember &member) {
        if (member.array || member.facts.columns > 1u) return 16u;
        return member.facts.type == ConstantType::Texture ? 4u : member.facts.align;
    }
    static std::uint32_t Stride(const UniformMember &member) {
        const std::uint32_t size = member.facts.type == ConstantType::Texture ? 4u : member.facts.size;
        return member.array || member.facts.columns > 1u ? AlignUp(size, 16u) : size;
    }
    static std::uint32_t Size(const UniformMember &member) {
        return member.array ? Stride(member) * member.count : Stride(member);
    }
    // The members in their order in the bytes: the constants as declared,
    // then the push constants (largest alignment first, so their block
    // keeps every member's alignment from its own start), then the large
    // arrays. Push constants close the constants, so a record (which
    // mirrors the bytes before the large arrays) holds them too.
    std::vector<UniformMember *> LayoutOrder() {
        std::vector<UniformMember *> order;
        for (auto &member : members_) {
            if (!member.push && !Large(member)) order.push_back(&member);
        }
        std::vector<UniformMember *> push;
        for (auto &member : members_) {
            if (member.push) push.push_back(&member);
        }
        std::stable_sort(push.begin(), push.end(),
                         [](const UniformMember *a, const UniformMember *b) { return Align(*a) > Align(*b); });
        order.insert(order.end(), push.begin(), push.end());
        for (auto &member : members_) {
            if (Large(member)) order.push_back(&member);
        }
        return order;
    }
    void LayOut() {
        std::uint32_t offset = 0u;
        bool large = false, pushing = false;
        std::uint32_t pushEnd = 0u;
        for (UniformMember *member : LayoutOrder()) {
            if (Large(*member) && !large) {
                large = true;
                // A record holds the constants before the large arrays (std140:
                // the same offsets in a struct, its size a multiple of 16).
                recordEnd_ = offset;
                recordBytes_ = AlignUp(std::max(offset, 16u), 16u);
                largeOffset_ = AlignUp(std::max(offset, 16u), 256u);
                offset = largeOffset_;
            }
            const TypeFacts &facts = member->facts;
            const bool texture = facts.type == ConstantType::Texture;
            offset = AlignUp(offset, Align(*member));
            if (member->push && !pushing) {
                pushing = true;
                pushOffset_ = offset;
            }
            member->slot.offset = offset;
            member->slot.count = member->count;
            member->slot.arrayStride = member->array ? Stride(*member) : 0u;
            member->slot.matrixStride = facts.columns > 1u ? 16u : 0u;
            member->slot.type = facts.type;
            member->slot.textureKind = texture ? static_cast<std::uint8_t>(facts.textureKind) : 0u;
            offset += Size(*member);
            if (member->push) pushEnd = offset;
        }
        if (!large) {
            recordEnd_ = offset;
            recordBytes_ = AlignUp(std::max(offset, 16u), 16u);
            largeOffset_ = AlignUp(std::max(offset, 16u), 256u);
            offset = largeOffset_;
        }
        pushBytes_ = pushing ? pushEnd - pushOffset_ : 0u;
        if (!pushing) pushOffset_ = 0u;
        bytes_ = AlignUp(std::max(offset, 16u), 16u);
        if (bytes_ == largeOffset_) {
            // No large arrays: one block.
            bytes_ = AlignUp(std::max(largeOffset_, 16u), 16u);
            largeOffset_ = bytes_;
        }
    }

    // Marks the uniforms named for push constants (single values and
    // samplers, not arrays) while they fit the device's push constants, as
    // LayOut places them.
    void ChoosePush() {
        std::vector<UniformMember *> candidates;
        for (auto &member : members_) {
            if (member.array || pushNames_.count(member.name) == 0u || specialized_.count(member.name) != 0u) continue;
            candidates.push_back(&member);
        }
        std::stable_sort(candidates.begin(), candidates.end(),
                         [](const UniformMember *a, const UniformMember *b) { return Align(*a) > Align(*b); });
        std::uint32_t push = 0u;
        for (UniformMember *member : candidates) {
            const std::uint32_t end = AlignUp(push, Align(*member)) + Size(*member);
            if (end > pushLimit_) continue;
            member->push = true;
            push = end;
        }
    }

    std::string BlockText(EShLanguage language) const {
        if (members_.empty()) return {};
        std::string block;
        if (records_) {
            block += "struct FvRecord {\n";
            // In the bytes' order (std140 gives the same offsets).
            std::vector<const UniformMember *> order;
            for (const auto &member : members_) {
                if (Large(member) || (split_ && recordNames_.count(member.name) == 0u)) continue;
                order.push_back(&member);
            }
            std::stable_sort(order.begin(), order.end(), [](const UniformMember *a, const UniformMember *b) {
                return a->slot.offset < b->slot.offset;
            });
            for (const UniformMember *pointer : order) {
                const UniformMember &member = *pointer;
                const bool texture = member.facts.type == ConstantType::Texture;
                // Specialized uniforms keep their place under another name.
                const bool specialized = specialized_.count(member.name) != 0u;
                block += "    " + (texture ? std::string("uint") : member.type) + " " +
                         (texture ? "fvi_" + member.name : specialized ? "fvs_" + member.name : member.name);
                if (member.array) block += "[" + std::to_string(member.count) + "]";
                block += ";\n";
            }
            if (!largeNames_.empty()) {
                // The large record's index sits at the constants' size (a
                // multiple of 16), where DrawState writes it.
                const std::uint32_t constants = recordBytes_ - 16u;
                for (std::uint32_t at = split_ ? splitEnd_ : recordEnd_; at < constants; at += 4u) {
                    block += "    uint fvPad" + std::to_string(at) + ";\n";
                }
                block += "    uint fvLarge;\n";
            }
            block += "};\nlayout(set = 2, binding = " + std::to_string(RecordBinding) +
                     ", std140) readonly buffer FvRecords { FvRecord fvRecords[]; };\n";
            if (!largeNames_.empty()) {
                block += "struct FvLargeRecord {\n";
                for (const auto &member : members_) {
                    if (!Large(member)) continue;
                    // (A frame uniform keeps its place, unread.)
                    block += "    " + member.type + " " + (Frame(member) ? "fvf_" : "") + member.name + "[" +
                             std::to_string(member.count) + "];\n";
                }
                block += "};\nlayout(set = 2, binding = " + std::to_string(LargeRecordBinding) +
                         ", std140) readonly buffer FvLargeRecords { FvLargeRecord fvLargeRecords[]; };\n";
            }
            if (language == EShLangVertex) {
                block += "layout(location = FV_DRAW_LOCATION) flat out uint fvDrawOut;\n"
                         "uint fvDrawUniform;\n#define fvDraw fvDrawUniform\n";
            } else {
                block += "layout(location = FV_DRAW_LOCATION) flat in uint fvDrawIn;\n"
                         "uint fvDrawUniform;\n#define fvDraw fvDrawUniform\n";
            }
        }
        for (int large = 0; large < 2; ++large) {
            if (records_ && (!split_ || (large == 1 && !largeNames_.empty()))) continue;
            bool any = false;
            for (const auto &member : members_) {
                any = any || (!member.push && !Frame(member) && Large(member) == (large == 1));
            }
            if (!any) continue;
            block += large ? "layout(set = 1, binding = 1, std140) uniform FvConstantsLarge {\n"
                           : "layout(set = 1, binding = 0, std140) uniform FvConstants {\n";
            for (const auto &member : members_) {
                if ((member.push && (!pushInBlock_ || recordNames_.count(member.name) != 0u)) ||
                    Large(member) != (large == 1) || Frame(member)) {
                    continue;
                }
                const bool texture = member.facts.type == ConstantType::Texture;
                const std::uint32_t offset = member.slot.offset - (large ? largeOffset_ : 0u);
                const bool specialized = specialized_.count(member.name) != 0u;
                block += "    layout(offset = " + std::to_string(offset) + ") " +
                         (texture ? std::string("uint") : member.type) + " " +
                         (texture ? "fvi_" + member.name : specialized ? "fvs_" + member.name : member.name);
                if (member.array) block += "[" + std::to_string(member.count) + "]";
                block += ";\n";
            }
            block += "};\n";
        }
        // The frame uniforms, at their offsets in the constant bytes.
        if (std::any_of(members_.begin(), members_.end(), [&](const UniformMember &member) { return Frame(member); })) {
            block += "layout(set = 2, binding = " + std::to_string(FrameBinding) +
                     ", std140) readonly buffer FvFrame {\n";
            for (const auto &member : members_) {
                if (!Frame(member)) continue;
                block += "    layout(offset = " + std::to_string(member.slot.offset) + ") " + member.type + " " +
                         member.name;
                if (member.array) block += "[" + std::to_string(member.count) + "]";
                block += ";\n";
            }
            block += "};\n";
        }
        // A record variant reads them from the record.
        // A whole-record variant reads them from the record; an instance-
        // record variant reads the instanced ones from its record and the
        // others from the push constants, as the program does.
        const auto pushed = [&](const UniformMember &member) {
            return member.push && recordNames_.count(member.name) == 0u;
        };
        if (pushBytes_ != 0u && !pushInBlock_ && (!records_ || split_) &&
            std::any_of(members_.begin(), members_.end(), pushed)) {
            block += "layout(push_constant, std430) uniform FvPush {\n";
            for (const auto &member : members_) {
                if (!pushed(member)) continue;
                const bool texture = member.facts.type == ConstantType::Texture;
                block += "    layout(offset = " + std::to_string(member.slot.offset - pushOffset_) + ") " +
                         (texture ? std::string("uint") : member.type) + " " +
                         (texture ? "fvi_" + member.name : member.name) + ";\n";
            }
            block += "};\n";
        }
        std::uint32_t id = FirstSpecializationId;
        for (const auto &member : members_) {
            if (specialized_.count(member.name) == 0u) continue;
            block += "layout(constant_id = " + std::to_string(id++) + ") const " + member.type + " " + member.name +
                     (member.facts.type == ConstantType::Bool ? " = false;\n"
                      : member.facts.type == ConstantType::UInt ? " = 0u;\n" : " = 0;\n");
        }
        for (const auto &member : members_) {
            if (late_.count(member.name) == 0u) continue;
            block += "layout(constant_id = " + std::to_string(id++) + ") const uint fvl_" + member.name + " = 2u;\n";
        }
        std::set<int> kinds;
        for (const auto &member : members_) {
            if (member.facts.type == ConstantType::Texture) kinds.insert(member.facts.textureKind);
        }
        for (const int kind : kinds) {
            block += std::string("layout(set = 0, binding = 0) uniform ") + KindType(kind) + " " +
                     KindAlias(kind) + "[];\n";
        }
        return block;
    }

    // Rewrites identifiers in a function body or initializer: samplers to
    // table reads, GL's vertex/instance numbering to Vulkan's.
    std::string RewriteBody(const std::string &text, bool *usesDrawParameters) const {
        std::string out;
        out.reserve(text.size() + text.size() / 8u);
        std::size_t at = 0u;
        while (at < text.size()) {
            const char c = text[at];
            if (!IsIdentStart(c) || (at > 0u && (IsIdent(text[at - 1u]) || text[at - 1u] == '.'))) {
                out.push_back(c);
                ++at;
                continue;
            }
            std::size_t end = at;
            while (end < text.size() && IsIdent(text[end])) ++end;
            const std::string word = text.substr(at, end - at);
            at = end;
            if (word == "gl_VertexID") { out += "gl_VertexIndex"; continue; }
            if (records_ && (word == "gl_InstanceID" || word == "gl_BaseInstance" || word == "gl_BaseInstanceARB" ||
                             word == "gl_DrawID" || word == "gl_DrawIDARB")) {
                // A record stands for a draw of one instance at
                // firstInstance 0, the only draws batched.
                out += "0";
                continue;
            }
            if (word == "gl_InstanceID") {
                out += "(gl_InstanceIndex - gl_BaseInstanceARB)";
                *usesDrawParameters = true;
                continue;
            }
            if (word == "gl_BaseInstance" || word == "gl_BaseInstanceARB") {
                out += "gl_BaseInstanceARB";
                *usesDrawParameters = true;
                continue;
            }
            if (word == "gl_DrawID" || word == "gl_DrawIDARB") {
                out += "gl_DrawIDARB";
                *usesDrawParameters = true;
                continue;
            }
            if (word == "gl_BaseVertex" || word == "gl_BaseVertexARB") {
                out += "gl_BaseVertexARB";
                *usesDrawParameters = true;
                continue;
            }
            const auto sampler = samplers_.find(word);
            const bool record = records_ && recordNames_.count(word) != 0u;
            if (sampler == samplers_.end()) {
                // A late-specialized bool: its constant, or the uniform
                // while the constant is 2 (the pipeline for every value).
                const bool late = late_.count(word) != 0u;
                if (late) out += "(fvl_" + word + " == 2u ? ";
                if (record) out += "fvRecords[fvDraw].";
                if (records_ && largeNames_.count(word) != 0u && frameNames_.count(word) == 0u) {
                    out += "fvLargeRecords[fvRecords[fvDraw].fvLarge].";
                }
                out += word;
                if (late) out += " : fvl_" + word + " == 1u)";
                continue;
            }
            const UniformMember &member = *sampler->second;
            out += KindAlias(member.facts.textureKind);
            out += record ? "[fvRecords[fvDraw].fvi_" + member.name : "[fvi_" + member.name;
            if (member.array) {
                std::size_t open = at;
                while (open < text.size() && std::isspace(static_cast<unsigned char>(text[open]))) ++open;
                if (open < text.size() && text[open] == '[') {
                    int depth = 0;
                    std::size_t close = open;
                    for (; close < text.size(); ++close) {
                        if (text[close] == '[') ++depth;
                        if (text[close] == ']' && --depth == 0) break;
                    }
                    out += RewriteBody(text.substr(open, close - open + 1u), usesDrawParameters);
                    at = close + 1u;
                }
            }
            out += "]";
        }
        return out;
    }

    static std::string WithLocation(const Declaration &declaration, std::uint32_t location,
                                    std::uint32_t component = 0u) {
        std::string text = "layout(location = " + std::to_string(location);
        if (component != 0u) text += ", component = " + std::to_string(component);
        if (!declaration.layout.empty()) text += ", " + declaration.layout;
        text += ") ";
        for (const auto &qualifier : declaration.qualifiers) text += qualifier + " ";
        text += declaration.type;
        bool first = true;
        for (const auto &declarator : declaration.declarators) {
            text += first ? " " : ", ";
            first = false;
            text += declarator.name;
            if (declarator.array) text += "[" + declarator.arrayText + "]";
        }
        return text + ";";
    }

    std::uint32_t Locations(const Declaration &declaration, const Declarator &declarator) const {
        const TypeFacts facts = Facts(declaration.type);
        std::uint32_t count = facts.columns;
        if (declarator.array) count *= ArraySize(declarator.arrayText).value_or(1u);
        return std::max(count, 1u);
    }

    bool Emit(StageText &stage, std::string *error) {
        samplers_.clear();
        for (const auto &member : members_) {
            if (member.facts.type == ConstantType::Texture) samplers_[member.name] = &member;
        }
        bool drawParameters = false;
        std::string body;
        std::string header = "#version 450\n";
        std::uint32_t nextInput = 0u, nextOutput = 0u;
        for (const auto &statement : stage.statements) {
            if (statement.directive) {
                if (statement.text.rfind("#version", 0u) == 0u) continue;
                if (statement.text.find("GL_ARB_bindless_texture") != std::string::npos) {
                    if (error != nullptr) *error = "bindless GL textures are not Vulkan GLSL";
                    return false;
                }
                if (statement.text.find("GL_ARB_shader_draw_parameters") != std::string::npos) continue;
                header += statement.text + "\n";
                continue;
            }
            if (statement.function) {
                body += RewriteBody(statement.text, &drawParameters) + "\n";
                continue;
            }
            const bool hasBlock = statement.text.find('{') != std::string::npos;
            if (hasBlock) {
                body += RewriteBlock(statement.text) + "\n";
                continue;
            }
            const auto declaration = ParseDeclaration(statement.text.substr(0u, statement.text.size() - 1u));
            if (!declaration) {
                body += RewriteBody(statement.text, &drawParameters) + "\n";
                continue;
            }
            const auto &qualifiers = declaration->qualifiers;
            if (qualifiers.count("uniform") != 0u && IsImageType(declaration->type)) {
                for (const auto &declarator : declaration->declarators) {
                    std::string layout = "set = 2, binding = " +
                            std::to_string(StorageImageFirst + images_.at(declarator.name));
                    for (const auto &part : SplitLayout(declaration->layout)) {
                        if (part.find("binding") == std::string::npos) layout += ", " + part;
                    }
                    std::string text = "layout(" + layout + ") ";
                    for (const auto &qualifier : qualifiers) text += qualifier + " ";
                    body += text + declaration->type + " " + declarator.name + ";\n";
                }
                continue;
            }
            if (qualifiers.count("uniform") != 0u) continue;  // now in the block
            const bool input = qualifiers.count("in") != 0u;
            const bool output = qualifiers.count("out") != 0u;
            const bool builtin = !declaration->declarators.empty() &&
                    declaration->declarators.front().name.rfind("gl_", 0u) == 0u;
            if ((!input && !output) || builtin) {
                body += RewriteBody(statement.text, &drawParameters) + "\n";
                continue;
            }
            const bool explicitLocation = declaration->layout.find("location") != std::string::npos;
            for (const auto &declarator : declaration->declarators) {
                Declaration single = *declaration;
                single.declarators = {declarator};
                const std::uint32_t size = Locations(*declaration, declarator);
                std::uint32_t location = 0u;
                if (explicitLocation) {
                    body += statement.text + "\n";
                    if (input && stage.language == EShLangVertex) {
                        const std::string &layout = declaration->layout;
                        const std::size_t equals = layout.find('=', layout.find("location"));
                        const auto at = static_cast<std::uint32_t>(std::stoi(layout.substr(equals + 1u)));
                        const TypeFacts facts = Facts(declaration->type);
                        vertexInputs_.push_back({declarator.name, at, facts.components, facts.integer});
                    }
                    if (output && stage.language != EShLangFragment) {
                        const std::string &layout = declaration->layout;
                        const std::size_t equals = layout.find('=', layout.find("location"));
                        const auto at = static_cast<std::uint32_t>(std::stoi(layout.substr(equals + 1u)));
                        varyings_.emplace(declarator.name, VaryingSlot{at, 0u});
                        // (Later varyings and the draw's index go past it.)
                        nextVarying_ = std::max(nextVarying_, at + size);
                    }
                    if (stage.language == EShLangFragment && output) {
                        fragmentOutputs_ = std::max(fragmentOutputs_, nextOutput + 1u);
                        ++nextOutput;
                    }
                    break;
                }
                if (input && stage.language == EShLangVertex) {
                    location = nextInput;
                    nextInput += size;
                    const TypeFacts facts = Facts(declaration->type);
                    vertexInputs_.push_back({declarator.name, location, facts.components, facts.integer});
                } else if (stage.language == EShLangFragment && !input) {
                    location = nextOutput++;
                    fragmentOutputs_ = std::max(fragmentOutputs_, location + 1u);
                } else {
                    const VaryingSlot slot = Varying(*declaration, declarator, size);
                    body += WithLocation(single, slot.location, slot.component) + "\n";
                    continue;
                }
                body += WithLocation(single, location) + "\n";
            }
        }
        if (drawParameters) header += "#extension GL_ARB_shader_draw_parameters : require\n";
        header += "#extension GL_EXT_nonuniform_qualifier : require\n";
        if (body.find("gl_ClipDistance") != std::string::npos) {
            for (std::uint32_t plane = 0u; plane < 8u; ++plane) {
                if (body.find("gl_ClipDistance[" + std::to_string(plane) + "]") != std::string::npos) {
                    clipDistances_ = std::max(clipDistances_, plane + 1u);
                }
            }
        }
        if (records_) {
            // The vertex stage passes the record's index to the fragment
            // stage, whose main runs once per distinct record among the
            // subgroup's invocations with the index the same in all of them,
            // so that reading the records is uniform (scalar loads where
            // the GPU has them). Invocations of one primitive (a quad)
            // share their record.
            if (subgroupRecords_) {
                header += "#extension GL_KHR_shader_subgroup_basic : require\n"
                          "#extension GL_KHR_shader_subgroup_ballot : require\n";
            }
            static const std::regex mainHead(R"(\bvoid\s+main\s*\()");
            std::smatch match;
            if (!std::regex_search(body, match, mainHead)) {
                if (error != nullptr) *error = "records: no main";
                return false;
            }
            body.replace(static_cast<std::size_t>(match.position(0)), static_cast<std::size_t>(match.length(0)),
                         "void fvMain(");
            if (stage.language == EShLangVertex) {
                body += "void main() {\n"
                        "    fvDrawUniform = uint(gl_InstanceIndex);\n"
                        "    fvDrawOut = fvDrawUniform;\n"
                        "    fvMain();\n"
                        "}\n";
            } else if (subgroupRecords_) {
                // At most one pass per invocation of the subgroup: one that
                // never sees its record broadcast (a helper invocation left
                // out of group operations) runs with its own after them.
                body += "void main() {\n"
                        "    uint draw = fvDrawIn;\n"
                        "    for (uint pass = 0u;; ++pass) {\n"
                        "        uint first = subgroupBroadcastFirst(draw);\n"
                        "        if (first == draw) {\n"
                        "            fvDrawUniform = first;\n"
                        "            fvMain();\n"
                        "            break;\n"
                        "        }\n"
                        "        if (pass >= gl_SubgroupSize) {\n"
                        "            fvDrawUniform = draw;\n"
                        "            fvMain();\n"
                        "            break;\n"
                        "        }\n"
                        "    }\n"
                        "}\n";
            } else {
                body += "void main() {\n"
                        "    fvDrawUniform = fvDrawIn;\n"
                        "    fvMain();\n"
                        "}\n";
            }
        }
        stage.preprocessed = header + BlockText(stage.language) + body;
        return true;
    }

    // Uniform and storage blocks: set 2, keeping (or giving) a binding.
    std::string RewriteBlock(const std::string &text) {
        const std::size_t brace = text.find('{');
        const std::string head = text.substr(0u, brace);
        auto tokens = Tokens(head);
        const bool uniform = std::find(tokens.begin(), tokens.end(), "uniform") != tokens.end();
        const bool storage = std::find(tokens.begin(), tokens.end(), "buffer") != tokens.end();
        if (!uniform && !storage) return text;  // struct, or an interface block
        std::string name;
        for (auto token = tokens.rbegin(); token != tokens.rend(); ++token) {
            if (IsIdentStart((*token)[0])) { name = *token; break; }
        }
        // Existing layout qualifiers, without any set.
        std::string layout;
        const std::size_t layoutAt = head.find("layout");
        int binding = -1;
        std::string rest = head;
        if (layoutAt != std::string::npos) {
            const std::size_t open = head.find('(', layoutAt);
            const std::size_t close = head.find(')', open);
            layout = head.substr(open + 1u, close - open - 1u);
            rest = head.substr(0u, layoutAt) + head.substr(close + 1u);
            const std::size_t bindingAt = layout.find("binding");
            if (bindingAt != std::string::npos) {
                const std::size_t equals = layout.find('=', bindingAt);
                binding = std::stoi(layout.substr(equals + 1u));
                // Remove "binding = N" from the list.
                std::size_t end = layout.find(',', bindingAt);
                std::size_t start = bindingAt;
                if (end == std::string::npos) {
                    end = layout.size();
                    const std::size_t comma = layout.rfind(',', bindingAt);
                    if (comma != std::string::npos) start = comma;
                } else {
                    ++end;
                }
                layout.erase(start, end - start);
            }
        }
        const auto known = blockBindings_.find(name);
        if (known != blockBindings_.end()) {
            binding = known->second;
        } else if (binding < 0) {
            binding = nextBlockBinding_;
        }
        nextBlockBinding_ = std::max(nextBlockBinding_, binding + 1);
        blockBindings_[name] = binding;
        // Every set-2 binding is a storage buffer: a named uniform block
        // becomes a read-only buffer with its std140 layout.
        if (uniform) {
            const std::size_t word = rest.find("uniform");
            rest.replace(word, 7u, "readonly buffer");
        }
        std::string qualifiers = "set = 2, binding = " + std::to_string(binding);
        std::string trimmed = layout;
        trimmed.erase(std::remove_if(trimmed.begin(), trimmed.end(),
                                     [](char c) { return std::isspace(static_cast<unsigned char>(c)); }),
                      trimmed.end());
        if (!trimmed.empty()) qualifiers += ", " + layout;
        if (uniform && layout.find("std") == std::string::npos) qualifiers += ", std140";
        bool unused = false;
        return "layout(" + qualifiers + ") " + rest + RewriteBody(text.substr(brace), &unused);
    }

    // A varying's location, matched by name between stages. Scalars and
    // vectors of up to three components share locations, as GL packs them,
    // with others of the same base type and interpolation (Vulkan's 128
    // components would not hold them one location each).
    struct VaryingSlot {
        std::uint32_t location = 0u;
        std::uint32_t component = 0u;
    };
    VaryingSlot Varying(const Declaration &declaration, const Declarator &declarator, std::uint32_t size) {
        const auto found = varyings_.find(declarator.name);
        if (found != varyings_.end()) return found->second;
        const TypeFacts facts = Facts(declaration.type);
        VaryingSlot slot;
        if (!declarator.array && facts.columns == 1u && facts.components < 4u) {
            std::string key = facts.integer ? "i" : "f";
            for (const char *qualifier : {"flat", "noperspective", "centroid", "sample", "smooth"}) {
                if (declaration.qualifiers.count(qualifier) != 0u) key += std::string(" ") + qualifier;
            }
            auto &open = openVaryings_[key];
            if (open.second != 0u && open.second + facts.components <= 4u) {
                slot = {open.first, open.second};
                open.second += facts.components;
            } else {
                slot = {nextVarying_++, 0u};
                open = {slot.location, facts.components};
            }
        } else {
            slot = {nextVarying_, 0u};
            nextVarying_ += size;
        }
        varyings_.emplace(declarator.name, slot);
        return slot;
    }

    std::vector<StageText> stages_;
    std::map<std::string, int> constants_;
    std::set<std::string> known_;
    std::vector<UniformMember> members_;
    std::set<std::string> specialized_;
    // ProgramSources::lateSpecialized: bools read through a constant that
    // is 2 (read the uniform) or the value (see RewriteBody).
    std::set<std::string> late_;
    // ProgramSources::instanced; split_: a record variant reading only
    // those from its records (offsets in the record: recordOffsets_).
    std::set<std::string> instanced_;
    // ProgramSources::frame (the resident variant's): read from the frame
    // buffer (only in a split record variant; see Frame).
    std::set<std::string> frame_, frameNames_;
    bool split_ = false;
    std::map<std::string, std::uint32_t> recordOffsets_;
    std::vector<RecordCopy> copies_;
    std::vector<Specialization> specializations_;
    std::map<std::string, const UniformMember *> samplers_;
    std::uint32_t bytes_ = 0u;
    std::uint32_t largeOffset_ = 0u;
    std::set<std::string> pushNames_;
    std::uint32_t pushLimit_ = 128u;
    std::uint32_t pushOffset_ = 0u;
    std::uint32_t pushBytes_ = 0u;
    std::uint32_t recordBytes_ = 0u;
    // Where the constants before the large arrays end (std140, unaligned),
    // and where an instance record's uniforms end.
    std::uint32_t recordEnd_ = 0u;
    std::uint32_t splitEnd_ = 0u;
    bool records_ = false;
    // Push constants read from the constant block (ProgramSources::pushInBlock).
    bool pushInBlock_ = false;
    // Record variants: the fragment stage reads records uniformly per
    // subgroup (needs fragment ballot operations).
    bool subgroupRecords_ = false;
    std::set<std::string> recordNames_, largeNames_;
    std::map<std::string, int> blockBindings_;
    std::map<std::string, int> images_;
    int nextBlockBinding_ = 0;
    std::map<std::string, VaryingSlot> varyings_;
    // By base type and interpolation: the location being packed and its
    // components used.
    std::map<std::string, std::pair<std::uint32_t, std::uint32_t>> openVaryings_;
    std::uint32_t nextVarying_ = 0u;
    std::vector<VertexInput> vertexInputs_;
    std::uint32_t fragmentOutputs_ = 0u;
    std::uint32_t clipDistances_ = 0u;
};

std::once_flag glslangStarted;

bool CompileSpirv(EShLanguage language, const std::string &text, std::vector<std::uint32_t> *spirv,
                  std::string *error) {
    glslang::TShader shader(language);
    const char *strings[] = {text.c_str()};
    shader.setStrings(strings, 1);
    // FOREVERVIEWER_SPIRV_DEBUG (diagnostic): SPIR-V with its source and
    // lines (validation layers name the line), not cached.
    static const bool debugInfo = std::getenv("FOREVERVIEWER_SPIRV_DEBUG") != nullptr;
    if (debugInfo) shader.addSourceText(text.c_str(), text.size());
    shader.setEnvInput(glslang::EShSourceGlsl, language, glslang::EShClientVulkan, 100);
    shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_2);
    shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_5);
    const auto messages = static_cast<EShMessages>(EShMsgSpvRules | EShMsgVulkanRules);
    if (!shader.parse(GetDefaultResources(), 450, false, messages)) {
        if (error != nullptr) *error = shader.getInfoLog();
        return false;
    }
    glslang::TProgram program;
    program.addShader(&shader);
    if (!program.link(messages)) {
        if (error != nullptr) *error = program.getInfoLog();
        return false;
    }
    glslang::SpvOptions options;
    options.generateDebugInfo = debugInfo;
    options.disableOptimizer = true;  // keep the GLSL's arithmetic as written
    options.validate = false;
    glslang::GlslangToSpv(*program.getIntermediate(language), *spirv, &options);
    return true;
}

std::atomic<std::uint32_t> nextProgramId{1u};

// Ids of the programs that exist (Program::Alive).
std::mutex liveProgramsMutex;
std::unordered_set<std::uint32_t> livePrograms;
std::atomic<std::uint64_t> destroyedPrograms{0u};

void DumpStage(const char *directory, const Program &program, EShLanguage language, const std::string &glsl,
               const std::vector<std::uint32_t> &spirv) {
    const char *suffix = language == EShLangVertex ? "vert" : language == EShLangFragment ? "frag"
                       : language == EShLangCompute ? "comp" : "geom";
    std::string name = program.Name();
    for (char &c : name) {
        if (!IsIdent(c)) c = '_';
    }
    const std::string base = std::string(directory) + "/" + std::to_string(program.Id()) + "-" + name + "." + suffix;
    if (std::FILE *file = std::fopen((base + ".glsl").c_str(), "wb")) {
        std::fwrite(glsl.data(), 1u, glsl.size(), file);
        std::fclose(file);
    }
    if (std::FILE *file = std::fopen((base + ".spv").c_str(), "wb")) {
        std::fwrite(spirv.data(), sizeof(std::uint32_t), spirv.size(), file);
        std::fclose(file);
    }
}

}  // namespace

bool CompileComputeSpirv(const std::string &glsl, std::vector<std::uint32_t> *spirv, std::string *error) {
    std::call_once(glslangStarted, [] { glslang::InitializeProcess(); });
    return CompileSpirv(EShLangCompute, glsl, spirv, error);
}

RewrittenStages RewriteProgram(const ProgramSources &sources) {
    std::call_once(glslangStarted, [] { glslang::InitializeProcess(); });
    RewrittenStages result;
    Rewriter rewriter(sources);
    if (!rewriter.Run(&result.error)) return result;
    result.vertex = rewriter.Text(EShLangVertex);
    result.fragment = rewriter.Text(EShLangFragment);
    result.compute = rewriter.Text(EShLangCompute);
    result.geometry = rewriter.Text(EShLangGeometry);
    result.ok = true;
    return result;
}

std::unique_ptr<Program> Program::Build(Device &device, const ProgramSources &sources, std::string *error) {
    return BuildWith(device, sources, false, error);
}

void Program::SetCountBounded(const std::vector<std::string> &names) {
    for (const std::string &name : names) {
        const auto found = uniforms_.find(name);
        if (found == uniforms_.end() || found->second.count == 0u) continue;
        const Constant &slot = found->second;
        const std::uint32_t bytes = slot.count * std::max(slot.arrayStride, 4u);
        for (std::uint32_t at = slot.offset / 4u; at < (slot.offset + bytes) / 4u; ++at) {
            if (unreadWords_.size() <= at / 64u) unreadWords_.resize(at / 64u + 1u, 0u);
            unreadWords_[at / 64u] |= 1ull << (at % 64u);
        }
    }
}

std::uint32_t PushConstantBytes(const Device &device) {
    return std::min(PushConstantLimit, std::max(128u, device.Properties().limits.maxPushConstantsSize));
}

const Program *Program::Resident() const {
    if (recordsOf_ != nullptr || device_ == nullptr || sources_.residentInstanced.empty()) return nullptr;
    std::call_once(residentBuilt_, [&] {
        ProgramSources sources = sources_;
        sources.instanced = sources_.residentInstanced;
        sources.residentInstanced.clear();
        sources.frame = sources_.residentFrame;
        sources.residentFrame.clear();
        sources.pushInBlock = true;
        std::string error;
        resident_ = BuildWith(*device_, sources, true, &error);
        if (resident_) {
            resident_->recordsOf_ = this;
            resident_->pushInBlock_ = true;
            if (resident_->constantBytes_ != constantBytes_ || resident_->largeOffset_ != largeOffset_ ||
                resident_->pushOffset_ != pushOffset_) {
                resident_.reset();
                error = "layout differs";
            }
        }
        if (!resident_ && std::getenv("FOREVERVIEWER_RECORD_ERRORS") != nullptr) {
            std::fprintf(stderr, "no resident variant: %s: %s\n", name_.c_str(), error.substr(0u, 400u).c_str());
        }
    });
    return resident_.get();
}

const Program *Program::Records() const {
    if (recordsOf_ != nullptr || device_ == nullptr) return nullptr;
    std::call_once(recordsBuilt_, [&] {
        std::string error;
        records_ = BuildWith(*device_, sources_, true, &error);
        if (records_) {
            records_->recordsOf_ = this;
            if (records_->constantBytes_ != constantBytes_ || records_->largeOffset_ != largeOffset_) {
                records_.reset();
                error = "layout differs";
            }
        }
        if (!records_ && std::getenv("FOREVERVIEWER_RECORD_ERRORS") != nullptr) {
            std::fprintf(stderr, "no record variant: %s: %s\n", name_.c_str(), error.substr(0u, 400u).c_str());
        }
    });
    return records_.get();
}

namespace {

// Checks a record variant stage's SPIR-V against the offsets DrawState
// writes: every member of FvRecord and FvLargeRecord at its constant's
// offset (fvLarge after the constants), and the arrays' strides.
bool CheckRecordLayout(const std::vector<std::uint32_t> &spirv, const std::vector<UniformMember> &members,
                       std::uint32_t largeOffset, std::uint32_t recordBytes, std::uint32_t largeBytes,
                       const std::map<std::string, std::uint32_t> *recordOffsets, bool *found, std::string *error) {
    constexpr std::uint32_t OpName = 5u, OpMemberName = 6u, OpTypeRuntimeArray = 29u, OpDecorate = 71u,
                            OpMemberDecorate = 72u, DecorationArrayStride = 6u, DecorationOffset = 35u;
    std::map<std::uint32_t, std::string> names;
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::string> memberNames;
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> offsets;
    std::map<std::uint32_t, std::uint32_t> strides, runtimeArrays;  // array id -> stride; array id -> element
    const auto text = [&](std::size_t at, std::size_t end) {
        std::string out;
        for (std::size_t word = at; word < end; ++word) {
            for (int byte = 0; byte < 4; ++byte) {
                const char c = static_cast<char>((spirv[word] >> (8 * byte)) & 0xffu);
                if (c == 0) return out;
                out.push_back(c);
            }
        }
        return out;
    };
    for (std::size_t at = 5u; at < spirv.size();) {
        const std::uint32_t count = spirv[at] >> 16u, opcode = spirv[at] & 0xffffu;
        if (count == 0u || at + count > spirv.size()) break;
        if (opcode == OpName) names[spirv[at + 1]] = text(at + 2, at + count);
        if (opcode == OpMemberName) memberNames[{spirv[at + 1], spirv[at + 2]}] = text(at + 3, at + count);
        if (opcode == OpMemberDecorate && spirv[at + 3] == DecorationOffset) {
            offsets[{spirv[at + 1], spirv[at + 2]}] = spirv[at + 4];
        }
        if (opcode == OpDecorate && spirv[at + 2] == DecorationArrayStride) strides[spirv[at + 1]] = spirv[at + 3];
        if (opcode == OpTypeRuntimeArray) runtimeArrays[spirv[at + 1]] = spirv[at + 2];
        at += count;
    }
    std::map<std::string, std::uint32_t> expected;
    for (const auto &member : members) {
        if (recordOffsets != nullptr && member.slot.offset < largeOffset) {
            // Compact records: their own offsets.
            const auto offset = recordOffsets->find(member.name);
            if (offset == recordOffsets->end()) continue;
            expected[member.name] = offset->second;
            expected["fvi_" + member.name] = offset->second;
            continue;
        }
        // The large arrays' offsets count from their own record.
        const std::uint32_t offset =
                member.slot.offset >= largeOffset ? member.slot.offset - largeOffset : member.slot.offset;
        expected[member.name] = offset;
        expected["fvi_" + member.name] = offset;
        expected["fvs_" + member.name] = offset;
        expected["fvf_" + member.name] = offset;
    }
    // The frame buffer's members sit at their offsets in the constant bytes.
    std::map<std::string, std::uint32_t> frameExpected;
    for (const auto &member : members) frameExpected[member.name] = member.slot.offset;
    for (const auto &[id, name] : names) {
        if (name == "FvFrame") {
            for (const auto &[key, member] : memberNames) {
                if (key.first != id) continue;
                const auto found = offsets.find(key);
                const std::uint32_t want = frameExpected.count(member) != 0u ? frameExpected.at(member) : ~0u;
                if (found == offsets.end() || found->second != want) {
                    if (error != nullptr) *error = "records: FvFrame." + member + " not at " + std::to_string(want);
                    return false;
                }
            }
            continue;
        }
        const bool large = name == "FvLargeRecord";
        if (name != "FvRecord" && !large) continue;
        if (!large) *found = true;
        for (const auto &[key, member] : memberNames) {
            if (key.first != id || member.rfind("fvPad", 0u) == 0u) continue;
            const auto found = offsets.find(key);
            const std::uint32_t want = member == "fvLarge" ? recordBytes - 16u
                    : expected.count(member) != 0u ? expected.at(member) : ~0u;
            if (found == offsets.end() || found->second != want) {
                if (error != nullptr) {
                    *error = "records: " + name + "." + member + " at " +
                             std::to_string(found != offsets.end() ? found->second : ~0u) + ", not " +
                             std::to_string(want);
                }
                return false;
            }
        }
        for (const auto &[array, element] : runtimeArrays) {
            if (element != id) continue;
            const std::uint32_t want = large ? largeBytes : recordBytes;
            if (strides.count(array) == 0u || strides.at(array) != want) {
                if (error != nullptr) *error = "records: " + name + " stride differs from " + std::to_string(want);
                return false;
            }
        }
    }
    return true;
}

}  // namespace

namespace {

// Per word of GLSL sources (maximal runs of letters, digits and _): how
// often it appears, and how often as the name of a declaration
// `uniform <type> <name>` (the three words separated by white space only).
struct SourceWords {
    std::unordered_map<std::string_view, std::size_t> uses, declarations;
    void Add(std::string_view text) {
        const auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
        const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r'; };
        // The two words before, whether white space alone (some) came
        // between them, and so far after the last.
        std::string_view before, last;
        bool spacedBefore = false, gapSome = false, gapWhite = true;
        for (std::size_t at = 0u; at < text.size();) {
            if (!word(text[at])) {
                gapSome = true;
                gapWhite = gapWhite && space(text[at]);
                ++at;
                continue;
            }
            const std::size_t first = at;
            while (at < text.size() && word(text[at])) ++at;
            const std::string_view name = text.substr(first, at - first);
            const bool spaced = gapSome && gapWhite;
            ++uses[name];
            if (before == "uniform" && spacedBefore && spaced) ++declarations[name];
            before = last;
            spacedBefore = spaced;
            last = name;
            gapSome = false;
            gapWhite = true;
        }
    }
};

// A program as compiled: what Build makes from the sources, before any
// Vulkan object exists. It is what the program cache keeps.
struct CompiledProgram {
    std::vector<std::pair<std::uint32_t, std::vector<std::uint32_t>>> stages;  // EShLanguage, SPIR-V
    std::vector<std::pair<std::string, Constant>> uniforms;
    std::vector<std::pair<std::string, int>> blocks;
    std::vector<std::pair<std::string, int>> images;
    std::vector<VertexInput> vertexInputs;
    std::uint32_t constantBytes = 0u;
    std::uint32_t largeOffset = 0u;
    std::uint32_t fragmentOutputs = 0u;
    std::uint32_t clipDistances = 0u;
    std::vector<Specialization> specializations;
    std::uint32_t recordBytes = 0u;
    std::uint32_t pushOffset = 0u;
    std::uint32_t pushBytes = 0u;
    // Instance records (ProgramSources::instanced): a variant's copies
    // into its records; a program's instanced uniforms' byte ranges.
    std::vector<RecordCopy> recordCopies;
    std::vector<RecordCopy> instancedRanges;
    std::vector<RecordCopy> frameRanges;
};

class Writer {
public:
    void U32(std::uint32_t value) { Raw(&value, sizeof value); }
    void Text(const std::string &text) {
        U32(static_cast<std::uint32_t>(text.size()));
        Raw(text.data(), text.size());
    }
    void Raw(const void *data, std::size_t size) {
        const auto *bytes = static_cast<const std::uint8_t *>(data);
        bytes_.insert(bytes_.end(), bytes, bytes + size);
    }
    std::vector<std::uint8_t> Take() { return std::move(bytes_); }

private:
    std::vector<std::uint8_t> bytes_;
};

class Reader {
public:
    explicit Reader(const std::vector<std::uint8_t> &bytes) : bytes_(bytes) {}
    std::uint32_t U32() {
        std::uint32_t value = 0u;
        Raw(&value, sizeof value);
        return value;
    }
    std::string Text() {
        const std::uint32_t size = U32();
        if (!ok_ || bytes_.size() - at_ < size) return Fail(), std::string();
        std::string text(reinterpret_cast<const char *>(bytes_.data() + at_), size);
        at_ += size;
        return text;
    }
    void Raw(void *out, std::size_t size) {
        if (!ok_ || bytes_.size() - at_ < size) return Fail();
        std::memcpy(out, bytes_.data() + at_, size);
        at_ += size;
    }
    // A count of items at least `minimum` bytes each, bounded by what is left.
    std::uint32_t Count(std::size_t minimum) {
        const std::uint32_t count = U32();
        if (!ok_ || static_cast<std::uint64_t>(count) * minimum > bytes_.size() - at_) return Fail(), 0u;
        return count;
    }
    bool Ok() const { return ok_ && at_ == bytes_.size(); }

private:
    void Fail() { ok_ = false; }
    const std::vector<std::uint8_t> &bytes_;
    std::size_t at_ = 0u;
    bool ok_ = true;
};

void WriteConstant(Writer &out, const Constant &slot) {
    out.U32(slot.offset);
    out.U32(slot.count);
    out.U32(slot.arrayStride);
    out.U32(slot.matrixStride);
    out.U32(static_cast<std::uint32_t>(slot.type) | static_cast<std::uint32_t>(slot.textureKind) << 8u);
}

Constant ReadConstant(Reader &in) {
    Constant slot;
    slot.offset = in.U32();
    slot.count = in.U32();
    slot.arrayStride = in.U32();
    slot.matrixStride = in.U32();
    const std::uint32_t kinds = in.U32();
    slot.type = static_cast<ConstantType>(kinds & 0xffu);
    slot.textureKind = static_cast<std::uint8_t>(kinds >> 8u);
    return slot;
}

std::vector<std::uint8_t> Serialize(const CompiledProgram &compiled) {
    Writer out;
    out.U32(static_cast<std::uint32_t>(compiled.stages.size()));
    for (const auto &stage : compiled.stages) {
        out.U32(stage.first);
        out.U32(static_cast<std::uint32_t>(stage.second.size()));
        out.Raw(stage.second.data(), stage.second.size() * sizeof(std::uint32_t));
    }
    out.U32(static_cast<std::uint32_t>(compiled.uniforms.size()));
    for (const auto &uniform : compiled.uniforms) {
        out.Text(uniform.first);
        WriteConstant(out, uniform.second);
    }
    for (const auto *named : {&compiled.blocks, &compiled.images}) {
        out.U32(static_cast<std::uint32_t>(named->size()));
        for (const auto &entry : *named) {
            out.Text(entry.first);
            out.U32(static_cast<std::uint32_t>(entry.second));
        }
    }
    out.U32(static_cast<std::uint32_t>(compiled.vertexInputs.size()));
    for (const auto &input : compiled.vertexInputs) {
        out.Text(input.name);
        out.U32(input.location);
        out.U32(input.components);
        out.U32(input.integer ? 1u : 0u);
    }
    out.U32(compiled.constantBytes);
    out.U32(compiled.largeOffset);
    out.U32(compiled.fragmentOutputs);
    out.U32(compiled.clipDistances);
    out.U32(compiled.recordBytes);
    out.U32(compiled.pushOffset);
    out.U32(compiled.pushBytes);
    for (const auto *copies : {&compiled.recordCopies, &compiled.instancedRanges, &compiled.frameRanges}) {
        out.U32(static_cast<std::uint32_t>(copies->size()));
        for (const RecordCopy &copy : *copies) {
            out.U32(copy.from);
            out.U32(copy.to);
            out.U32(copy.size);
        }
    }
    out.U32(static_cast<std::uint32_t>(compiled.specializations.size()));
    for (const Specialization &specialization : compiled.specializations) {
        out.U32(specialization.id);
        out.U32(specialization.offset);
        out.U32(specialization.word | (static_cast<std::uint32_t>(specialization.bit) << 8u));
    }
    return out.Take();
}

std::optional<CompiledProgram> Deserialize(const std::vector<std::uint8_t> &bytes) {
    Reader in(bytes);
    CompiledProgram compiled;
    for (std::uint32_t count = in.Count(8u); count > 0u; --count) {
        const std::uint32_t language = in.U32();
        const std::uint32_t words = in.Count(4u);
        std::vector<std::uint32_t> spirv(words);
        in.Raw(spirv.data(), spirv.size() * sizeof(std::uint32_t));
        compiled.stages.emplace_back(language, std::move(spirv));
    }
    for (std::uint32_t count = in.Count(24u); count > 0u; --count) {
        std::string name = in.Text();
        compiled.uniforms.emplace_back(std::move(name), ReadConstant(in));
    }
    for (auto *named : {&compiled.blocks, &compiled.images}) {
        for (std::uint32_t count = in.Count(8u); count > 0u; --count) {
            std::string name = in.Text();
            named->emplace_back(std::move(name), static_cast<int>(in.U32()));
        }
    }
    for (std::uint32_t count = in.Count(16u); count > 0u; --count) {
        VertexInput input;
        input.name = in.Text();
        input.location = in.U32();
        input.components = in.U32();
        input.integer = in.U32() != 0u;
        compiled.vertexInputs.push_back(std::move(input));
    }
    compiled.constantBytes = in.U32();
    compiled.largeOffset = in.U32();
    compiled.fragmentOutputs = in.U32();
    compiled.clipDistances = in.U32();
    compiled.recordBytes = in.U32();
    compiled.pushOffset = in.U32();
    compiled.pushBytes = in.U32();
    for (auto *copies : {&compiled.recordCopies, &compiled.instancedRanges, &compiled.frameRanges}) {
        for (std::uint32_t count = in.Count(12u); count > 0u; --count) {
            RecordCopy copy;
            copy.from = in.U32();
            copy.to = in.U32();
            copy.size = in.U32();
            copies->push_back(copy);
        }
    }
    for (std::uint32_t count = in.Count(8u); count > 0u; --count) {
        Specialization specialization;
        specialization.id = in.U32();
        specialization.offset = in.U32();
        const std::uint32_t place = in.U32();
        specialization.word = static_cast<std::uint8_t>(place & 0xffu);
        specialization.bit = static_cast<std::uint8_t>(place >> 8u);
        compiled.specializations.push_back(specialization);
    }
    if (!in.Ok()) return std::nullopt;
    return compiled;
}

// The build of this file: the rewrite and the compile options it holds
// decide every compiled program (glslang is pinned by the build), so cached
// programs belong to it.
const char *const RewriterStamp = __DATE__ " " __TIME__;

// A field added to ProgramSources changes what a program compiles to: hash
// it below, then update this size.
static_assert(sizeof(ProgramSources) ==
                      5u * sizeof(std::string) + 7u * sizeof(std::vector<std::string>) + sizeof(std::size_t),
              "KeyOf must hash every ProgramSources field");

// The sources alone: the cache file is the rewriter build's own, and
// pipeline lists stay valid across builds.
ProgramKey KeyOf(const ProgramSources &sources, bool records, bool subgroupRecords, std::uint32_t pushLimit) {
    ProgramKeyHasher hasher;
    const std::uint32_t variant = (records ? 1u : 0u) | (subgroupRecords ? 2u : 0u);
    hasher.Bytes(&variant, sizeof variant);
    hasher.Bytes(&pushLimit, sizeof pushLimit);
    for (const std::string *text : {&sources.vertex, &sources.geometry, &sources.fragment, &sources.compute}) {
        hasher.Text(*text);
    }
    const std::uint64_t specialized = sources.specialized.size();
    hasher.Bytes(&specialized, sizeof specialized);
    for (const std::string &name : sources.specialized) hasher.Text(name);
    const std::uint64_t late = sources.lateSpecialized.size();
    hasher.Bytes(&late, sizeof late);
    for (const std::string &name : sources.lateSpecialized) hasher.Text(name);
    const std::vector<std::string> none;
    const std::vector<std::string> &pushed = PushConstantsEnabled() ? sources.pushConstants : none;
    const std::uint64_t pushes = pushed.size();
    hasher.Bytes(&pushes, sizeof pushes);
    for (const std::string &name : pushed) hasher.Text(name);
    const std::uint64_t instanced = sources.instanced.size();
    hasher.Bytes(&instanced, sizeof instanced);
    for (const std::string &name : sources.instanced) hasher.Text(name);
    const std::uint64_t residentInstanced = sources.residentInstanced.size();
    hasher.Bytes(&residentInstanced, sizeof residentInstanced);
    for (const std::string &name : sources.residentInstanced) hasher.Text(name);
    const std::uint32_t pushInBlock = sources.pushInBlock ? 1u : 0u;
    hasher.Bytes(&pushInBlock, sizeof pushInBlock);
    for (const auto *names : {&sources.residentFrame, &sources.frame}) {
        const std::uint64_t count = names->size();
        hasher.Bytes(&count, sizeof count);
        for (const std::string &name : *names) hasher.Text(name);
    }
    return hasher.Value();
}

// FOREVERVIEWER_SHADER_DUMP=dir writes each stage's rewritten GLSL and
// SPIR-V there (<id>-<name>.<stage>.glsl/.spv) and prints compile times
// (programs found in the program cache are not compiled, so not dumped).
bool Compile(const ProgramSources &sources, bool records, bool subgroupRecords, std::uint32_t pushLimit,
             const Program &program, CompiledProgram *compiled, std::string *error) {
    static const char *const dump = std::getenv("FOREVERVIEWER_SHADER_DUMP");
    const auto started = std::chrono::steady_clock::now();
    auto mark = LoadProfile::Clock::now();
    Rewriter rewriter(sources, records, pushLimit);
    rewriter.SubgroupRecords(subgroupRecords);
    std::string message;
    const bool rewritten = rewriter.Run(&message);
    LoadProfile::Add("programs/rewrite", LoadProfile::Since(mark));
    if (!rewritten) {
        if (error != nullptr) *error = sources.name + ": " + message;
        return false;
    }
    // A record variant's layout must have been seen to be checked.
    bool recordsChecked = false;
    for (const auto &stage : rewriter.Stages()) {
        std::vector<std::uint32_t> spirv;
        mark = LoadProfile::Clock::now();
        const bool ok = CompileSpirv(stage.language, stage.preprocessed, &spirv, &message);
        LoadProfile::Add("programs/glslang", LoadProfile::Since(mark));
        if (!ok) {
            if (error != nullptr) {
                *error = sources.name + ": " + message + "\n--- rewritten source ---\n" + stage.preprocessed;
            }
            return false;
        }
        if (dump != nullptr) DumpStage(dump, program, stage.language, stage.preprocessed, spirv);
        // Driver-dependent patterns; vkcheck counts these lines as errors.
        for (const std::string &issue : LintSpirv(spirv)) {
            std::fprintf(stderr, "vulkan: Shader lint error: [ FV-spirv-lint ] %s (%s): %s\n",
                         program.Name().c_str(), stage.language == EShLangVertex ? "vertex"
                         : stage.language == EShLangFragment ? "fragment"
                         : stage.language == EShLangCompute ? "compute" : "geometry", issue.c_str());
        }
        if (records && !CheckRecordLayout(spirv, rewriter.Members(), rewriter.LargeOffset(), rewriter.RecordBytes(),
                                          rewriter.Bytes() - rewriter.LargeOffset(),
                                          rewriter.Split() ? &rewriter.RecordOffsets() : nullptr, &recordsChecked,
                                          &message)) {
            if (error != nullptr) *error = sources.name + ": " + message;
            return false;
        }
        compiled->stages.emplace_back(static_cast<std::uint32_t>(stage.language), std::move(spirv));
    }
    if (records && !recordsChecked) {
        if (error != nullptr) *error = sources.name + ": records: no FvRecord in the SPIR-V to check";
        return false;
    }
    if (dump != nullptr) {
        std::fprintf(stderr, "shader %u %s: %.2f ms\n", program.Id(), program.Name().c_str(),
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
    }
    for (const auto &member : rewriter.Members()) {
        compiled->uniforms.emplace_back(member.name, member.slot);
        // GL names the first element of an array "name[0]" too.
        if (member.array) compiled->uniforms.emplace_back(member.name + "[0]", member.slot);
    }
    compiled->blocks.assign(rewriter.Blocks().begin(), rewriter.Blocks().end());
    compiled->images.assign(rewriter.Images().begin(), rewriter.Images().end());
    compiled->constantBytes = rewriter.Bytes();
    compiled->largeOffset = rewriter.LargeOffset();
    compiled->vertexInputs = rewriter.Inputs();
    compiled->fragmentOutputs = rewriter.FragmentOutputs();
    compiled->clipDistances = rewriter.ClipDistances();
    compiled->specializations = rewriter.Specializations();
    compiled->recordBytes = rewriter.RecordBytes();
    // A whole-record variant has its push constants in the record.
    compiled->pushOffset = rewriter.PushOffset();
    compiled->pushBytes = records && !rewriter.Split() ? 0u : rewriter.PushBytes();
    compiled->recordCopies = rewriter.Copies();
    compiled->instancedRanges = rewriter.InstancedRanges();
    compiled->frameRanges = rewriter.FrameRanges();
    return true;
}

}  // namespace

void SetProgramCacheDirectory(const std::string &directory) {
    program_cache::SetDirectory(directory, RewriterStamp);
}

void SaveProgramCache() { program_cache::Save(); }

std::uint64_t ProgramBuild() {
    ProgramKeyHasher hasher;
    hasher.Text(RewriterStamp);
    return hasher.Value()[0];
}

namespace {

struct AliveRegistry {
    std::mutex mutex;
    std::condition_variable released;
    std::multimap<ProgramKey, const Program *> programs;
};

AliveRegistry &Registry() {
    static AliveRegistry registry;
    return registry;
}

}  // namespace

void Program::WithAlive(const ProgramKey &key, const std::function<void(const Program &)> &use) {
    AliveRegistry &registry = Registry();
    std::vector<const Program *> alive;
    {
        std::lock_guard<std::mutex> lock(registry.mutex);
        const auto range = registry.programs.equal_range(key);
        for (auto entry = range.first; entry != range.second; ++entry) {
            ++entry->second->users_;
            alive.push_back(entry->second);
        }
    }
    const auto release = [&] {
        std::lock_guard<std::mutex> lock(registry.mutex);
        for (const Program *program : alive) --program->users_;
        registry.released.notify_all();
    };
    try {
        for (const Program *program : alive) use(*program);
    } catch (...) {
        release();
        throw;
    }
    release();
}

std::unique_ptr<Program> Program::BuildWith(Device &device, const ProgramSources &sources, bool records,
                                            std::string *error) {
    // Everything Compile's rewrite and glslang see beyond this file's code
    // (whose build stamps the cache file) must be in the key: the sources,
    // the variant and device capabilities the rewrite reads.
    // Fragment ballot operations, for record variants (a device capability).
    const bool subgroupRecords = records && device.Capabilities().uniformFragmentRecords;
    std::call_once(glslangStarted, [] { glslang::InitializeProcess(); });
    const auto start = LoadProfile::Clock::now();
    const std::uint32_t pushLimit = PushConstantBytes(device);
    const ProgramKey key = KeyOf(sources, records, subgroupRecords, pushLimit);
    std::optional<CompiledProgram> compiled;
    static const bool debugInfo = std::getenv("FOREVERVIEWER_SPIRV_DEBUG") != nullptr;
    if (!debugInfo)
        if (const auto cached = program_cache::Find(key)) compiled = Deserialize(*cached);
    LoadProfile::Add(compiled ? "programs/cached" : "programs/key", LoadProfile::Since(start));
    std::unique_ptr<Program> program(new Program());
    program->name_ = sources.name;
    if (!records) program->sources_ = sources;
    program->id_ = nextProgramId.fetch_add(1u);
    {
        std::lock_guard<std::mutex> lock(liveProgramsMutex);
        livePrograms.insert(program->id_);
    }
    if (!compiled) {
        compiled.emplace();
        if (!Compile(sources, records, subgroupRecords, pushLimit, *program, &*compiled, error)) return nullptr;
        if (!debugInfo) program_cache::Store(key, Serialize(*compiled));
    }
    program->device_ = &device;
    program->recordBytes_ = compiled->recordBytes;
    for (const auto &stage : compiled->stages) {
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize = stage.second.size() * sizeof(std::uint32_t);
        info.pCode = stage.second.data();
        VkShaderModule module = VK_NULL_HANDLE;
        const auto mark = LoadProfile::Clock::now();
        Check(vkCreateShaderModule(device.Handle(), &info, nullptr, &module), "Create shader module");
        LoadProfile::Add("programs/modules", LoadProfile::Since(mark));
        switch (static_cast<EShLanguage>(stage.first)) {
        case EShLangVertex: program->vertex_ = module; break;
        case EShLangFragment: program->fragment_ = module; break;
        case EShLangCompute: program->compute_ = module; break;
        case EShLangGeometry: program->geometry_ = module; break;
        default: vkDestroyShaderModule(device.Handle(), module, nullptr); break;
        }
    }
    for (auto &uniform : compiled->uniforms) program->uniforms_.emplace(std::move(uniform.first), uniform.second);
    // Uniforms named only where declared: their words are never read.
    SourceWords words;
    for (const std::string *text : {&sources.vertex, &sources.fragment, &sources.geometry}) words.Add(*text);
    for (const auto &[name, slot] : program->uniforms_) {
        if (slot.type == ConstantType::Texture || slot.type == ConstantType::None) continue;
        const auto used = words.uses.find(name);
        const auto declared = words.declarations.find(name);
        const std::size_t uses = used != words.uses.end() ? used->second : 0u;
        const std::size_t declarations = declared != words.declarations.end() ? declared->second : 0u;
        if (uses == 0u || uses != declarations) continue;
        std::uint32_t size = 4u;
        switch (slot.type) {
        case ConstantType::Vec2: case ConstantType::IVec2: case ConstantType::UVec2: size = 8u; break;
        case ConstantType::Vec3: case ConstantType::IVec3: case ConstantType::UVec3: size = 12u; break;
        case ConstantType::Vec4: case ConstantType::IVec4: case ConstantType::UVec4: size = 16u; break;
        case ConstantType::Mat2: size = 32u; break;
        case ConstantType::Mat3: size = 48u; break;
        case ConstantType::Mat4: size = 64u; break;
        default: break;
        }
        const std::uint32_t elements = std::max(slot.count, 1u);
        const std::uint32_t bytes = (elements - 1u) * std::max(slot.arrayStride, size) + size;
        for (std::uint32_t at = slot.offset / 4u; at < (slot.offset + bytes) / 4u; ++at) {
            if (program->unreadWords_.size() <= at / 64u) program->unreadWords_.resize(at / 64u + 1u, 0u);
            program->unreadWords_[at / 64u] |= 1ull << (at % 64u);
        }
    }
    for (auto &block : compiled->blocks) program->blocks_.emplace(std::move(block.first), block.second);
    for (auto &image : compiled->images) program->images_.emplace(std::move(image.first), image.second);
    program->constantBytes_ = compiled->constantBytes;
    program->largeOffset_ = compiled->largeOffset;
    program->pushOffset_ = compiled->pushOffset;
    program->pushBytes_ = compiled->pushBytes;
    program->recordCopies_ = std::move(compiled->recordCopies);
    program->frameRanges_ = std::move(compiled->frameRanges);
    for (const RecordCopy &range : program->frameRanges_) {
        for (std::uint32_t word = range.from / 4u; word < (range.from + range.size + 3u) / 4u; ++word) {
            if (program->frameWords_.size() <= word / 64u) program->frameWords_.resize(word / 64u + 1u, 0u);
            program->frameWords_[word / 64u] |= 1ull << (word % 64u);
        }
        program->frameBytes_ = std::max(program->frameBytes_, range.from + range.size);
    }
    // A bit per constant word of the instanced uniforms.
    for (const RecordCopy &range : compiled->instancedRanges) {
        for (std::uint32_t word = range.from / 4u; word < (range.from + range.size + 3u) / 4u; ++word) {
            if (program->instanceWords_.size() <= word / 64u) program->instanceWords_.resize(word / 64u + 1u, 0u);
            program->instanceWords_[word / 64u] |= 1ull << (word % 64u);
        }
    }
    program->defaults_.assign(program->constantBytes_, std::byte{0});
    program->vertexInputs_ = std::move(compiled->vertexInputs);
    program->fragmentOutputs_ = compiled->fragmentOutputs;
    program->clipDistances_ = compiled->clipDistances;
    program->specializations_ = std::move(compiled->specializations);
    program->key_ = key;
    {
        AliveRegistry &registry = Registry();
        std::lock_guard<std::mutex> lock(registry.mutex);
        registry.programs.emplace(key, program.get());
    }
    return program;
}

bool Program::Alive(std::uint32_t id) {
    std::lock_guard<std::mutex> lock(liveProgramsMutex);
    return livePrograms.count(id) != 0u;
}

std::uint64_t Program::Destroyed() { return destroyedPrograms.load(std::memory_order_acquire); }

Program::~Program() {
    {
        AliveRegistry &registry = Registry();
        std::unique_lock<std::mutex> lock(registry.mutex);
        const auto range = registry.programs.equal_range(key_);
        for (auto entry = range.first; entry != range.second; ++entry) {
            if (entry->second == this) {
                registry.programs.erase(entry);
                break;
            }
        }
        // A pipeline being made from this program in WithAlive finishes first.
        registry.released.wait(lock, [this] { return users_ == 0; });
    }
    if (id_ != 0u) {
        {
            std::lock_guard<std::mutex> lock(liveProgramsMutex);
            livePrograms.erase(id_);
        }
        destroyedPrograms.fetch_add(1u, std::memory_order_release);
    }
    if (device_ == nullptr) return;
    for (VkShaderModule module : {vertex_, fragment_, compute_, geometry_}) {
        if (module != VK_NULL_HANDLE) vkDestroyShaderModule(device_->Handle(), module, nullptr);
    }
}

const Constant &Program::Uniform(const std::string &name) const {
    static const Constant none;
    const auto found = uniforms_.find(name);
    return found != uniforms_.end() ? found->second : none;
}

void Program::SetDefault(const Constant &slot, std::int32_t value) {
    if (!slot.Valid() || slot.offset + 4u > defaults_.size()) return;
    if (slot.type == ConstantType::Bool) value = value != 0 ? 1 : 0;
    std::memcpy(defaults_.data() + slot.offset, &value, 4u);
}

void Program::SetDefault(const Constant &slot, float value) {
    if (!slot.Valid() || slot.offset + 4u > defaults_.size()) return;
    std::memcpy(defaults_.data() + slot.offset, &value, 4u);
}

void Program::Specialize(const std::byte *bytes, std::array<std::uint32_t, MaxSpecialized> *words) const {
    *words = {};
    for (const Specialization &specialization : specializations_) {
        std::uint32_t value = 0u;
        std::memcpy(&value, bytes + specialization.offset, 4u);
        if (specialization.bit == Specialization::WholeWord) {
            (*words)[specialization.word] = value;
        } else if (value != 0u) {
            (*words)[specialization.word] |= 1u << specialization.bit;
        }
    }
}

int Program::Attribute(const std::string &name) const {
    for (const auto &input : vertexInputs_) {
        if (input.name == name) return static_cast<int>(input.location);
    }
    return -1;
}

int Program::StorageImage(const std::string &name) const {
    const auto found = images_.find(name);
    return found != images_.end() ? found->second : -1;
}

bool CompileComputeGlsl(const std::string &text, std::vector<std::uint32_t> *spirv, std::string *error) {
    std::call_once(glslangStarted, [] { glslang::InitializeProcess(); });
    return CompileSpirv(EShLangCompute, text, spirv, error);
}

int Program::BlockBinding(const std::string &name) const {
    const auto found = blocks_.find(name);
    return found != blocks_.end() ? found->second : -1;
}

bool CompileGlsl(VkShaderStageFlagBits stage, const std::string &source, std::vector<std::uint32_t> *spirv,
                 std::string *error) {
    std::call_once(glslangStarted, [] { glslang::InitializeProcess(); });
    EShLanguage language = EShLangCompute;
    if (stage == VK_SHADER_STAGE_VERTEX_BIT) language = EShLangVertex;
    else if (stage == VK_SHADER_STAGE_GEOMETRY_BIT) language = EShLangGeometry;
    else if (stage == VK_SHADER_STAGE_FRAGMENT_BIT) language = EShLangFragment;
    return CompileSpirv(language, source, spirv, error);
}

}  // namespace foreverviewer::vk
