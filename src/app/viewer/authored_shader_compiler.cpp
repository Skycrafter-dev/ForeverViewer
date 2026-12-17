#include "app/viewer/authored_shader_compiler.h"
#include "app/vk/load_profile.h"
#include "app/vk/program_cache.h"

#include <vkd3d_shader.h>
#include <spirv_glsl.hpp>
#include <GLSL.std.450.h>
#include <mojoshader_assembler.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>

namespace foreverviewer {
namespace {

class CompileError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

void Require(bool condition, const std::string &message) {
    if (!condition) throw CompileError(message);
}

bool IdentifierStart(char value) {
    return (value >= 'A' && value <= 'Z') ||
            (value >= 'a' && value <= 'z') || value == '_';
}

bool IdentifierPart(char value) {
    return IdentifierStart(value) || (value >= '0' && value <= '9');
}

std::string FoldCase(std::string value) {
    for (char &letter : value)
        if (letter >= 'A' && letter <= 'Z') letter += 'a' - 'A';
    return value;
}

struct SourceToken {
    std::size_t start, end;
    std::string_view text;
};

std::vector<SourceToken> Tokens(std::string_view source) {
    std::vector<SourceToken> result;
    for (std::size_t position = 0; position < source.size();) {
        const std::size_t start = position;
        const char value = source[position++];
        if (value == ' ' || value == '\t' || value == '\r' || value == '\n' ||
                value == '\v' || value == '\f') continue;
        if (value == '/' && position < source.size()) {
            if (source[position] == '/') {
                while (position < source.size() && source[position] != '\r' &&
                        source[position] != '\n') ++position;
                continue;
            }
            if (source[position] == '*') {
                const auto end = source.find("*/", position + 1);
                Require(end != std::string_view::npos, "Unterminated shader comment");
                position = end + 2;
                continue;
            }
        }
        if (value == '"' || value == '\'') {
            bool closed = false;
            while (position < source.size()) {
                const char next = source[position++];
                if (next == '\\' && position < source.size()) ++position;
                else if (next == value) { closed = true; break; }
            }
            Require(closed, "Unterminated shader string");
        } else if (IdentifierStart(value)) {
            while (position < source.size() && IdentifierPart(source[position])) ++position;
        }
        result.push_back({start, position, source.substr(start, position - start)});
    }
    return result;
}

bool IsProfile(std::string_view token) {
    if (token == "vs_2_sw" || token == "ps_2_sw")
        return true;
    if (token == "arbfp1" || token == "arbvp1" || token == "glslf" || token == "glslv")
        return true;
    return token.size() == 6 && (token[0] == 'v' || token[0] == 'p') &&
            token.substr(1, 2) == "s_" && token[3] >= '1' && token[3] <= '3' &&
            token[4] == '_' && std::string_view("01234abx").find(token[5]) != std::string_view::npos;
}

std::string SelectProfile(const AuthoredShaderSource &source, bool allowMissing = false) {
    Require(!source.entryPoint.empty(), "Missing shader entry point");
    Require(IsProfile(source.profile) && !source.profile.empty() &&
                    source.profile[0] == (source.stage == AuthoredShaderStage::Vertex ? 'v' : 'p'),
            "Unsupported legacy shader profile: " + source.profile);
    const auto tokens = Tokens(source.text);
    std::string result = source.text;
    std::size_t selected = 0, qualified = 0;
    int nesting = 0;
    auto at = [&](std::size_t index) -> std::string_view {
        Require(index < tokens.size(), "Incomplete profile-qualified function");
        return tokens[index].text;
    };
    for (std::size_t index = 0; index < tokens.size();) {
        const auto token = at(index);
        if (token == "{") ++nesting;
        if (token == "}") --nesting;
        Require(nesting >= 0, "Unbalanced shader braces");
        if (!IsProfile(token)) { ++index; continue; }
        Require(nesting == 0 && at(index + 2) == source.entryPoint && at(index + 3) == "(",
                "Unsupported profile-qualified shader declaration");
        std::size_t cursor = index + 3;
        int parentheses = 0;
        do {
            if (at(cursor) == "(") ++parentheses;
            if (at(cursor) == ")") --parentheses;
            ++cursor;
        } while (parentheses > 0);
        if (at(cursor) == ":") cursor += 2;
        Require(at(cursor) == "{", "Missing qualified shader function body");
        int braces = 0;
        do {
            if (at(cursor) == "{") ++braces;
            if (at(cursor) == "}") --braces;
            ++cursor;
        } while (braces > 0);
        const bool keep = token == source.profile;
        ++qualified;
        selected += keep;
        const auto end = keep ? tokens[index].end : tokens[cursor - 1].end;
        for (auto offset = tokens[index].start; offset < end; ++offset)
            if (result[offset] != '\r' && result[offset] != '\n') result[offset] = ' ';
        index = cursor;
    }
    Require(nesting == 0, "Unbalanced shader braces");
    Require(!qualified || selected == 1 || (allowMissing && selected == 0),
            "Requested shader profile has no unique entry point");
    return result;
}

struct ShaderCode {
    vkd3d_shader_code value{};
    ShaderCode() = default;
    ShaderCode(const ShaderCode &) = delete;
    ShaderCode &operator=(const ShaderCode &) = delete;
    ~ShaderCode() { vkd3d_shader_free_shader_code(&value); }
};

struct Scan {
    vkd3d_shader_scan_signature_info signature{};
    vkd3d_shader_scan_combined_resource_sampler_info combined{};
    vkd3d_shader_scan_descriptor_info descriptors{};
    Scan() {
        signature.type = VKD3D_SHADER_STRUCTURE_TYPE_SCAN_SIGNATURE_INFO;
        combined.type = VKD3D_SHADER_STRUCTURE_TYPE_SCAN_COMBINED_RESOURCE_SAMPLER_INFO;
        combined.next = &signature;
        descriptors.type = VKD3D_SHADER_STRUCTURE_TYPE_SCAN_DESCRIPTOR_INFO;
        descriptors.next = &combined;
    }
    Scan(const Scan &) = delete;
    Scan &operator=(const Scan &) = delete;
    ~Scan() {
        vkd3d_shader_free_scan_signature_info(&signature);
        vkd3d_shader_free_scan_combined_resource_sampler_info(&combined);
        vkd3d_shader_free_scan_descriptor_info(&descriptors);
    }
};

struct Includes {
    const AuthoredShaderSource &source;
    std::map<const void *, std::unique_ptr<std::string>> open;
    std::string error;
    // Every include opened, in order (name, local, its parent: -1 the source, else an earlier one), with a hash
    // of its text: a compile taken from the cache is valid only while they read the same.
    struct Opened { std::string name; bool local = false; int parent = -1; vk::ProgramKey hash{}; };
    std::vector<Opened> opened;
    std::map<const void *, int> openedIndex;
};

int OpenInclude(const char *name, bool local, const char *parent, void *context,
        vkd3d_shader_code *output) noexcept {
    auto &includes = *static_cast<Includes *>(context);
    try {
        if (!includes.source.include) {
            includes.error = "No installed-asset include resolver for " + std::string(name);
            return VKD3D_ERROR_INVALID_ARGUMENT;
        }
        std::string_view parentText;
        if (parent) {
            const auto found = includes.open.find(parent);
            parentText = found == includes.open.end() ? std::string_view(includes.source.text) : *found->second;
        }
        auto text = includes.source.include(name, local, parentText);
        if (!text) {
            includes.error = "Missing shader include: " + std::string(name);
            return VKD3D_ERROR_INVALID_ARGUMENT;
        }
        auto storage = std::make_unique<std::string>(std::move(*text));
        *output = {storage->data(), storage->size()};
        Includes::Opened record;
        record.name = name;
        record.local = local;
        if (parent) {
            const auto at = includes.openedIndex.find(parent);
            record.parent = at == includes.openedIndex.end() ? -1 : at->second;
        }
        vk::ProgramKeyHasher hasher;
        hasher.Text(*storage);
        record.hash = hasher.Value();
        includes.openedIndex[output->code] = static_cast<int>(includes.opened.size());
        includes.opened.push_back(std::move(record));
        includes.open.emplace(output->code, std::move(storage));
        return VKD3D_OK;
    } catch (const std::exception &error) {
        try { includes.error = error.what(); } catch (...) {}
        return VKD3D_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return VKD3D_ERROR_OUT_OF_MEMORY;
    }
}

void CloseInclude(const vkd3d_shader_code *input, void *context) noexcept {
    static_cast<Includes *>(context)->open.erase(input->code);
}

void Compile(vkd3d_shader_compile_info &info, ShaderCode &output,
        PlugGpuCompileResponse *response = nullptr) {
    char *diagnostic = nullptr;
    const int status = vkd3d_shader_compile(&info, &output.value, &diagnostic);
    const std::unique_ptr<char, decltype(&vkd3d_shader_free_messages)> messages(
            diagnostic, vkd3d_shader_free_messages);
    if (response) {
        response->status = status;
        response->hasCode = status >= 0 && output.value.code;
        if (diagnostic) response->diagnostic = diagnostic;
    }
    if (status < 0) {
        // The qualified legacy translator frees partial SPIR-V on failure.
        // Its output pointer is not cleared; it is not an owned shader blob.
        output.value = {};
        throw CompileError(diagnostic ? diagnostic : "Shader compiler failed without a diagnostic");
    }
}

class ConstantTable {
public:
    explicit ConstantTable(const vkd3d_shader_code &code)
        : bytes_(static_cast<const unsigned char *>(code.code)), size_(code.size) {}

    std::vector<AuthoredShaderConstant> Read() {
        Require(size_ >= 8 && size_ % 4 == 0, "Invalid legacy shader length");
        const auto version = Word(0);
        Require((version >> 16) == 0xfffeu || (version >> 16) == 0xffffu,
                "Invalid legacy shader version");
        std::size_t offset = 4;
        while (offset < size_) {
            const auto token = Word(offset);
            const auto opcode = token & 0xffffu;
            if (opcode != 0xfffeu) break;
            if (opcode == 0xfffeu) {
                const auto count = (token >> 16) & 0x7fffu;
                Range(offset + 4, std::size_t(count) * 4);
                if (count && Word(offset + 4) == 0x42415443u) {
                    bytes_ += offset + 8;
                    size_ = (count - 1u) * 4u;
                    Require(Word(8) == version, "Constant table shader version mismatch");
                    return ReadConstants();
                }
                offset += (std::size_t(count) + 1) * 4;
            }
        }
        throw CompileError("Compiled shader has no constant table");
    }

private:
    void Range(std::size_t offset, std::size_t length) const {
        Require(offset <= size_ && length <= size_ - offset, "Truncated shader constant table");
    }
    std::uint32_t Word(std::size_t offset) const {
        Range(offset, 4);
        return std::uint32_t(bytes_[offset]) | (std::uint32_t(bytes_[offset + 1]) << 8) |
                (std::uint32_t(bytes_[offset + 2]) << 16) | (std::uint32_t(bytes_[offset + 3]) << 24);
    }
    std::uint32_t Half(std::size_t offset) const {
        Range(offset, 2);
        return std::uint32_t(bytes_[offset]) | (std::uint32_t(bytes_[offset + 1]) << 8);
    }
    std::string String(std::size_t offset) const {
        Range(offset, 1);
        const auto *end = static_cast<const unsigned char *>(std::memchr(bytes_ + offset, 0, size_ - offset));
        Require(end != nullptr, "Unterminated shader constant name");
        return {reinterpret_cast<const char *>(bytes_ + offset), std::size_t(end - bytes_ - offset)};
    }
    std::vector<AuthoredShaderConstant> ReadConstants() const {
        Range(0, 28);
        Require(Word(0) == 28, "Unsupported shader constant table header");
        const auto count = Word(12), entries = Word(16);
        Require(count <= size_ / 20, "Invalid shader constant count");
        Range(entries, std::size_t(count) * 20);
        std::vector<AuthoredShaderConstant> constants;
        constants.reserve(count);
        for (std::size_t index = 0; index < count; ++index) {
            const auto offset = entries + 20 * index;
            const auto bank = Half(offset + 4);
            Require(bank <= 3, "Unknown shader constant bank");
            const auto type = Word(offset + 12), defaults = Word(offset + 16);
            Range(type, 16);
            AuthoredShaderConstant constant;
            constant.name = String(Word(offset));
            constant.bank = static_cast<AuthoredConstantBank>(bank);
            constant.firstRegister = Half(offset + 6);
            constant.registerCount = Half(offset + 8);
            constant.parameterClass = Half(type);
            constant.parameterType = Half(type + 2);
            constant.rows = Half(type + 4);
            constant.columns = Half(type + 6);
            constant.elements = Half(type + 8);
            constant.structureMembers = Half(type + 10);
            Require(constant.structureMembers == 0 && constant.parameterClass <= 5,
                    "Unsupported structured shader constant");
            if (defaults) {
                const auto words = constant.registerCount * (bank == 0 ? 1u : bank == 3 ? 0u : 4u);
                Range(defaults, std::size_t(words) * 4);
                constant.defaultWords.reserve(words);
                for (std::size_t word = 0; word < words; ++word)
                    constant.defaultWords.push_back(Word(defaults + word * 4));
            }
            constants.push_back(std::move(constant));
        }
        return constants;
    }
    const unsigned char *bytes_;
    std::size_t size_;
};

std::vector<AuthoredShaderSemantic> Semantics(const vkd3d_shader_signature &signature) {
    std::vector<AuthoredShaderSemantic> result;
    result.reserve(signature.element_count);
    for (unsigned index = 0; index < signature.element_count; ++index) {
        const auto &element = signature.elements[index];
        Require(element.stream_index == 0, "Unexpected legacy shader stream");
        result.push_back({element.semantic_name, element.semantic_index, element.register_index,
                element.mask, element.used_mask, static_cast<std::uint32_t>(element.sysval_semantic)});
    }
    return result;
}

struct StageCompilation {
    std::uint32_t projectedTextureMask = 0;
    ShaderCode bytecode;
    ShaderCode spirv;
    Scan scan;
    CompiledAuthoredShader output;
    PlugGpuCompileMacros macros;
};

std::uint32_t BytecodeVersion(const ShaderCode &bytecode) {
    Require(bytecode.value.size >= sizeof(std::uint32_t), "Missing compiled bytecode version");
    const auto *bytes = static_cast<const std::uint8_t *>(bytecode.value.code);
    return std::uint32_t(bytes[0]) | (std::uint32_t(bytes[1]) << 8u) |
            (std::uint32_t(bytes[2]) << 16u) | (std::uint32_t(bytes[3]) << 24u);
}

int MOJOSHADERCALL RejectAssemblyInclude(MOJOSHADER_includeType, const char *, const char *,
        const char **, unsigned *, MOJOSHADER_malloc, MOJOSHADER_free, void *) { return 0; }
void MOJOSHADERCALL CloseAssemblyInclude(const char *, MOJOSHADER_malloc, MOJOSHADER_free, void *) {}

void AssembleStageBytecode(const AuthoredShaderSource &source, StageCompilation &compiled) {
    compiled.macros = source.definitions;
    Require(source.entryPoint.empty() && source.profile.empty(),
            "Assembly source owns its version and has no entry point");
    Require(source.text.size() <= std::numeric_limits<unsigned>::max() &&
                    source.definitions.size() <= std::numeric_limits<unsigned>::max(),
            "Assembly source or definitions exceed compiler limits");
    std::vector<MOJOSHADER_preprocessorDefine> macros;
    for (const auto &definition : source.definitions)
        macros.push_back({definition.first.c_str(), definition.second.c_str()});
    // Null handlers would enable MojoShader's host-filesystem resolver.
    const std::unique_ptr<const MOJOSHADER_parseData, decltype(&MOJOSHADER_freeParseData)> result(
            MOJOSHADER_assemble(source.name.c_str(), source.text.data(), static_cast<unsigned>(source.text.size()),
                    nullptr, 0, nullptr, 0, macros.data(), static_cast<unsigned>(macros.size()),
                    RejectAssemblyInclude, CloseAssemblyInclude, nullptr, nullptr, nullptr),
            MOJOSHADER_freeParseData);
    Require(result != nullptr, "Assembly compiler allocation failed");
    std::string diagnostic;
    for (int index = 0; index < result->error_count; ++index) {
        const auto &error = result->errors[index];
        diagnostic += (error.filename ? std::string(error.filename) : source.name) + ":" +
                std::to_string(error.error_position) + ": " + error.error + "\n";
    }
    Require(result->error_count == 0, diagnostic);
    Require(result->output_len >= 4 && result->output, "Assembly compiler produced no bytecode");
    void *memory = std::malloc(static_cast<std::size_t>(result->output_len));
    Require(memory != nullptr, "Assembly bytecode allocation failed");
    std::memcpy(memory, result->output, static_cast<std::size_t>(result->output_len));
    compiled.bytecode.value = {memory, static_cast<std::size_t>(result->output_len)};
    const auto version = BytecodeVersion(compiled.bytecode);
    Require((version >> 16u) == (source.stage == AuthoredShaderStage::Vertex ? 0xfffeu : 0xffffu),
            "Assembly version does not match the requested shader stage");
    compiled.output.stage = source.stage;
}

// FOREVERVIEWER_AUTHORED_SOURCE_DUMP=DIR (diagnostic): each compile's profile,
// entry point, definitions and source as DIR/NNNN.txt, in the layout the game
// probe writes for its own compiles, so the two sets compare line by line.
void DumpAuthoredSource(const AuthoredShaderSource &source) {
    static std::atomic<unsigned> counter{0};
    const char *directory = std::getenv("FOREVERVIEWER_AUTHORED_SOURCE_DUMP");
    if (directory == nullptr) return;
    char name[32];
    std::snprintf(name, sizeof name, "/%04u.txt", counter++);
    if (FILE *out = std::fopen((std::string(directory) + name).c_str(), "wb")) {
        std::fprintf(out, "// profile %s entry %s\n", source.profile.c_str(), source.entryPoint.c_str());
        for (const auto &[macro, value] : source.definitions)
            std::fprintf(out, "// define %s=%s\n", macro.c_str(), value.c_str());
        std::fprintf(out, "// source\n");
        std::fwrite(source.text.data(), 1, source.text.size(), out);
        std::fclose(out);
    }
}

// A cache entry: the includes opened (count; then each: name, local, parent, hash), the outcome (status, a
// diagnostic), the bytecode.
void PutText(std::vector<std::uint8_t> &out, const std::string &text) {
    const std::uint32_t size = static_cast<std::uint32_t>(text.size());
    out.insert(out.end(), reinterpret_cast<const std::uint8_t *>(&size), reinterpret_cast<const std::uint8_t *>(&size) + 4);
    out.insert(out.end(), text.begin(), text.end());
}
template <class T> void PutPlain(std::vector<std::uint8_t> &out, const T &value) {
    out.insert(out.end(), reinterpret_cast<const std::uint8_t *>(&value), reinterpret_cast<const std::uint8_t *>(&value) + sizeof value);
}

void StoreBytecode(const vk::ProgramKey &key, const Includes &includes, const vkd3d_shader_code *code,
        const std::string &diagnostic) {
    std::vector<std::uint8_t> out;
    PutPlain(out, static_cast<std::uint32_t>(includes.opened.size()));
    for (const auto &opened : includes.opened) {
        PutText(out, opened.name);
        PutPlain(out, static_cast<std::uint8_t>(opened.local));
        PutPlain(out, static_cast<std::int32_t>(opened.parent));
        PutPlain(out, opened.hash);
    }
    PutPlain(out, static_cast<std::uint8_t>(code != nullptr));
    PutText(out, diagnostic);
    const std::uint64_t size = code ? code->size : 0u;
    PutPlain(out, size);
    if (code && size) out.insert(out.end(), static_cast<const std::uint8_t *>(code->code), static_cast<const std::uint8_t *>(code->code) + size);
    vk::program_cache::Store(key, std::move(out));
}

bool UseCachedBytecode(const std::vector<std::uint8_t> &entry, const AuthoredShaderSource &source,
        StageCompilation &compiled, PlugGpuCompileResponse *response) {
    std::size_t at = 0;
    auto take = [&](void *to, std::size_t size) {
        if (at + size > entry.size()) return false;
        std::memcpy(to, entry.data() + at, size);
        at += size;
        return true;
    };
    auto text = [&](std::string &out) {
        std::uint32_t size = 0;
        if (!take(&size, 4) || at + size > entry.size()) return false;
        out.assign(reinterpret_cast<const char *>(entry.data() + at), size);
        at += size;
        return true;
    };
    std::uint32_t count = 0;
    if (!take(&count, 4)) return false;
    // The includes read again, in order: each must hash as it did.
    std::vector<std::string> read;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::string name;
        std::uint8_t local = 0;
        std::int32_t parent = -1;
        vk::ProgramKey hash{};
        if (!text(name) || !take(&local, 1) || !take(&parent, 4) || !take(&hash, sizeof hash)) return false;
        if (!source.include || parent >= static_cast<std::int32_t>(read.size())) return false;
        const std::string_view parentText = parent < 0 ? std::string_view(source.text) : std::string_view(read[static_cast<std::size_t>(parent)]);
        auto again = source.include(name.c_str(), local != 0, parentText);
        if (!again) return false;
        vk::ProgramKeyHasher hasher;
        hasher.Text(*again);
        if (hasher.Value() != hash) return false;
        read.push_back(std::move(*again));
    }
    std::uint8_t ok = 0;
    std::string diagnostic;
    std::uint64_t size = 0;
    if (!take(&ok, 1) || !text(diagnostic) || !take(&size, 8) || at + size != entry.size()) return false;
    if (response) {
        response->status = ok ? 0 : -1;
        response->hasCode = ok && size != 0;
        if (!diagnostic.empty()) response->diagnostic = diagnostic;
    }
    if (!ok) throw CompileError(diagnostic.empty() ? "Shader compiler failed without a diagnostic" : diagnostic);
    // (vkd3d frees shader code with free())
    void *code = std::malloc(size ? size : 1);
    if (!code) return false;
    std::memcpy(code, entry.data() + at, size);
    compiled.bytecode.value = {code, static_cast<size_t>(size)};
    return true;
}

void CompileStageBytecode(const AuthoredShaderSource &source, StageCompilation &compiled,
        PlugGpuCompileResponse *response = nullptr) {
    DumpAuthoredSource(source);
    compiled.macros = source.definitions;
    if (source.language == AuthoredShaderLanguage::Assembly) {
        Require(response == nullptr, "HLSL compile policy cannot assemble a legacy program");
        AssembleStageBytecode(source, compiled);
        return;
    }
    // Native policy needs the compiler's actual missing-entrypoint diagnostic.
    // Includes or preprocessing may still supply an unqualified entrypoint.
    const auto text = SelectProfile(source, response != nullptr);
    std::vector<vkd3d_shader_macro> macros;
    for (const auto &definition : source.definitions)
        macros.push_back({definition.first.c_str(), definition.second.c_str()});
    Require(macros.size() <= std::numeric_limits<unsigned>::max(), "Too many shader definitions");
    Includes includes{source, {}, {}};
    vkd3d_shader_hlsl_source_info hlsl{};
    hlsl.type = VKD3D_SHADER_STRUCTURE_TYPE_HLSL_SOURCE_INFO;
    hlsl.entry_point = source.entryPoint.c_str();
    hlsl.profile = source.profile.c_str();
    vkd3d_shader_preprocess_info pre{};
    pre.type = VKD3D_SHADER_STRUCTURE_TYPE_PREPROCESS_INFO;
    pre.next = &hlsl;
    pre.macros = macros.data();
    pre.macro_count = static_cast<unsigned>(macros.size());
    pre.pfn_open_include = OpenInclude;
    pre.pfn_close_include = CloseInclude;
    pre.include_context = &includes;
    vkd3d_shader_compile_info info{};
    info.type = VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO;
    info.next = &pre;
    info.source = {text.data(), text.size()};
    info.source_type = VKD3D_SHADER_SOURCE_HLSL;
    info.target_type = VKD3D_SHADER_TARGET_D3D_BYTECODE;
    info.log_level = VKD3D_SHADER_LOG_INFO;
    info.source_name = source.name.c_str();
    // The compile depends on the text, its entry point, profile and definitions, and on the includes it opens:
    // a result kept in the program cache (failures too: the native policy tries several targets) is used when
    // its includes still read the same.
    vk::ProgramKeyHasher keyHasher;
    keyHasher.Text("authored-hlsl-bytecode-1");
    keyHasher.Text(text);
    keyHasher.Text(source.name);
    keyHasher.Text(source.entryPoint);
    keyHasher.Text(source.profile);
    for (const auto &definition : source.definitions) {
        keyHasher.Text(definition.first);
        keyHasher.Text(definition.second);
    }
    const vk::ProgramKey key = keyHasher.Value();
    const auto lookup = LoadProfile::Clock::now();
    if (const auto cached = vk::program_cache::Find(key)) {
        const bool used = UseCachedBytecode(*cached, source, compiled, response);
        LoadProfile::Add(used ? "authored/hlsl cached" : "authored/hlsl stale", LoadProfile::Since(lookup));
        if (used) {
            compiled.output.stage = source.stage;
            compiled.output.constants = ConstantTable(compiled.bytecode.value).Read();
            if (response) response->hasConstants = true;
            return;
        }
    }
    const auto compileStart = LoadProfile::Clock::now();
    struct Timed {
        LoadProfile::Clock::time_point from;
        ~Timed() { LoadProfile::Add("authored/hlsl compiled", LoadProfile::Since(from)); }
    } timed{compileStart};
    try { Compile(info, compiled.bytecode, response); }
    catch (const CompileError &error) {
        if (includes.error.empty()) StoreBytecode(key, includes, nullptr, error.what());
        throw CompileError(includes.error.empty() ? error.what() : includes.error + "\n" + error.what());
    }
    Require(includes.open.empty(), "Unclosed shader include");
    StoreBytecode(key, includes, &compiled.bytecode.value, response && response->diagnostic ? *response->diagnostic : std::string());
    compiled.output.stage = source.stage;
    compiled.output.constants = ConstantTable(compiled.bytecode.value).Read();
    if (response) response->hasConstants = true;
}

void PrepareStage(StageCompilation &compiled, const std::string &sourceName) {
    vkd3d_shader_compile_info info{};
    info.type = VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO;
    info.log_level = VKD3D_SHADER_LOG_INFO;
    info.source_name = sourceName.c_str();
    info.next = &compiled.scan.descriptors;
    info.source = compiled.bytecode.value;
    info.source_type = VKD3D_SHADER_SOURCE_D3D_BYTECODE;
    info.target_type = VKD3D_SHADER_TARGET_SPIRV_BINARY;
    char *diagnostic = nullptr;
    const int status = vkd3d_shader_scan(&info, &diagnostic);
    const std::unique_ptr<char, decltype(&vkd3d_shader_free_messages)> messages(
            diagnostic, vkd3d_shader_free_messages);
    Require(status >= 0, diagnostic ? diagnostic : "Shader reflection failed");
    compiled.output.inputs = Semantics(compiled.scan.signature.input);
    compiled.output.outputs = Semantics(compiled.scan.signature.output);
    std::vector<vkd3d_shader_resource_binding> bindings;
    for (unsigned index = 0; index < compiled.scan.descriptors.descriptor_count; ++index) {
        const auto &descriptor = compiled.scan.descriptors.descriptors[index];
        Require(descriptor.register_space == 0 && descriptor.count == 1, "Unexpected legacy descriptor array");
        if (descriptor.type != VKD3D_SHADER_DESCRIPTOR_TYPE_CBV) continue;
        vkd3d_shader_resource_binding binding{};
        binding.type = descriptor.type;
        binding.register_index = descriptor.register_index;
        binding.shader_visibility = VKD3D_SHADER_VISIBILITY_ALL;
        binding.flags = VKD3D_SHADER_BINDING_FLAG_BUFFER;
        binding.binding = {0, descriptor.register_index, 1};
        bindings.push_back(binding);
    }
    std::vector<vkd3d_shader_combined_resource_sampler> combined;
    for (unsigned index = 0; index < compiled.scan.combined.combined_sampler_count; ++index) {
        const auto &pair = compiled.scan.combined.combined_samplers[index];
        Require(pair.resource_space == 0 && pair.sampler_space == 0 &&
                        pair.resource_index == pair.sampler_index, "Unexpected legacy sampler mapping");
        vkd3d_shader_combined_resource_sampler binding{};
        binding.resource_index = pair.resource_index;
        binding.sampler_index = pair.sampler_index;
        binding.shader_visibility = VKD3D_SHADER_VISIBILITY_ALL;
        binding.flags = VKD3D_SHADER_BINDING_FLAG_IMAGE;
        binding.binding = {0, pair.resource_index, 1};
        combined.push_back(binding);
    }
    vkd3d_shader_interface_info interface{};
    interface.type = VKD3D_SHADER_STRUCTURE_TYPE_INTERFACE_INFO;
    interface.bindings = bindings.data();
    interface.binding_count = static_cast<unsigned>(bindings.size());
    interface.combined_samplers = combined.data();
    interface.combined_sampler_count = static_cast<unsigned>(combined.size());
    vkd3d_shader_spirv_target_info target{};
    target.type = VKD3D_SHADER_STRUCTURE_TYPE_SPIRV_TARGET_INFO;
    target.next = &interface;
    target.environment = VKD3D_SHADER_SPIRV_ENVIRONMENT_OPENGL_4_5;
    vkd3d_shader_parameter1 projected{};
    projected.name = VKD3D_SHADER_PARAMETER_NAME_PROJECTED_TEXTURE_MASK;
    projected.type = VKD3D_SHADER_PARAMETER_TYPE_IMMEDIATE_CONSTANT;
    projected.data_type = VKD3D_SHADER_PARAMETER_DATA_TYPE_UINT32;
    projected.u.immediate_constant.u.u32 = compiled.projectedTextureMask;
    vkd3d_shader_parameter_info parameters{};
    parameters.type = VKD3D_SHADER_STRUCTURE_TYPE_PARAMETER_INFO;
    parameters.next = &interface;
    parameters.parameters = &projected;
    parameters.parameter_count = 1;
    if (compiled.projectedTextureMask != 0) target.next = &parameters;
    info.next = &target;
    Compile(info, compiled.spirv);
}

void CompileStage(const AuthoredShaderSource &source, StageCompilation &compiled) {
    compiled.projectedTextureMask = source.projectedTextureMask;
    CompileStageBytecode(source, compiled);
    const auto start = LoadProfile::Clock::now();
    PrepareStage(compiled, source.name);
    LoadProfile::Add("authored/spirv", LoadProfile::Since(start));
}

class DesktopCompiler : public spirv_cross::CompilerGLSL {
public:
    using CompilerGLSL::CompilerGLSL;
    void AlphaTest(std::uint32_t color) {
        add_header_line("uniform uint fv_alpha_compare;");
        add_header_line("uniform uint fv_alpha_reference;");
        add_header_line("uniform uint fv_alpha_precision;");
        get<spirv_cross::SPIRFunction>(get_entry_point().self).fixup_hooks_out.push_back([this, color] {
            // DXVK DoFixedFunctionAlphaTest, after the complete pixel body.
            // Its unbounded RoundEven and byte replication are deliberate.
            statement("if (fv_alpha_compare != 8u) {");
            statement("    precise float fv_alpha = ", to_expression(color), ".w;");
            statement("    float fv_reference = float((fv_alpha_reference << fv_alpha_precision) | (fv_alpha_reference >> (8u - fv_alpha_precision)));");
            statement("    fv_alpha = roundEven(fv_alpha * float((256u << fv_alpha_precision) - 1u));");
            // Preserve OpFOrd* versus OpFUnordNotEqual explicitly. GLSL
            // comparison negation alone is not a portable NaN predicate.
            statement("    if (isnan(fv_alpha)) {");
            statement("        if (fv_alpha_compare != 6u) discard;");
            statement("    } else {");
            statement("    bool fv_keep = false;");
            statement("    switch (fv_alpha_compare) {");
            statement("    case 2u: fv_keep = fv_alpha < fv_reference; break;");
            statement("    case 3u: fv_keep = fv_alpha == fv_reference; break;");
            statement("    case 4u: fv_keep = fv_alpha <= fv_reference; break;");
            statement("    case 5u: fv_keep = fv_alpha > fv_reference; break;");
            statement("    case 6u: fv_keep = fv_alpha != fv_reference; break;");
            statement("    case 7u: fv_keep = fv_alpha >= fv_reference; break;");
            statement("    }");
            statement("    if (!fv_keep) discard;");
            statement("    }");
            statement("}");
        });
    }
    // The D3D stages were compiled separately. E.g. a ps_2_0 input
    // register may be a float4 even though only .xy were written and
    // read, or a ps_3_0 may read three lanes of a four-lane output.
    // Vulkan must see matching actual widths (not the D3D use masks).
    // Link at the vertex width, and reconstruct the pixel register in
    // the prologue. Keep exactly the same interpolated components.
    void LinkInput(std::uint32_t id, unsigned location, unsigned produced, unsigned consumed) {
        Require(produced > 0 && produced <= 4 && consumed > 0 && consumed <= 4, "Invalid varying width");
        if (produced == consumed) return;
        const auto type = [](unsigned n) { return n == 1 ? std::string("float") : "vec" + std::to_string(n); };
        const std::string input = "fv_link_" + std::to_string(location);
        std::string qualifiers;
        if (has_decoration(id, spv::DecorationFlat)) qualifiers += "flat ";
        if (has_decoration(id, spv::DecorationNoPerspective)) qualifiers += "noperspective ";
        if (has_decoration(id, spv::DecorationCentroid)) qualifiers += "centroid ";
        if (has_decoration(id, spv::DecorationSample)) qualifiers += "sample ";
        set_remapped_variable_state(id, true);
        add_header_line("layout(location = " + std::to_string(location) + ") " + qualifiers + "in " +
                        type(produced) + " " + input + ";");
        const std::string reg = "fv_varying_" + std::to_string(location);
        add_header_line(type(consumed) + " " + reg + ";");
        std::string value = input;
        if (produced > consumed) {
            value += "." + std::string("xyzw", consumed);
        } else {
            for (unsigned lane = produced; lane < consumed; ++lane) value += lane == 3 ? ", 1.0" : ", 0.0";
            value = type(consumed) + "(" + value + ")";
        }
        get<spirv_cross::SPIRFunction>(get_entry_point().self).fixup_hooks_in.push_back([this, reg, value] {
            statement(reg, " = ", value, ";");
        });
    }

    // After the alpha test: D3D9 fog from the vertex program's FOG output
    // (location, components), then the night output-alpha rule.
    void PostShader(std::uint32_t color, std::optional<std::pair<unsigned, unsigned>> fog) {
        add_header_line("uniform uint fv_zero_alpha;");
        if (fog) {
            add_header_line("uniform uint fv_fog_enabled;");
            add_header_line("uniform vec3 fv_fog_color;");
            add_header_line("layout(location = " + std::to_string(fog->first) + ") in " +
                    (fog->second == 1u ? std::string("float") : "vec" + std::to_string(fog->second)) + " fv_fog;");
        }
        const bool scalar = fog && fog->second == 1u;
        get<spirv_cross::SPIRFunction>(get_entry_point().self).fixup_hooks_out.push_back([this, color, fog, scalar] {
            if (fog) {
                statement("if (fv_fog_enabled != 0u) ", to_expression(color), ".xyz = mix(fv_fog_color, ",
                          to_expression(color), ".xyz, clamp(fv_fog", scalar ? "" : ".x", ", 0.0, 1.0));");
            }
            statement("if (fv_zero_alpha != 0u) ", to_expression(color), ".w = 0.0;");
        });
    }
    // D3D9 user clip plane 0 with a vertex program bound, evaluated on the
    // input position with the plane carried into the visual's space (the
    // same plane through the program's affine position transform). The draw
    // state's clip mask enables it.
    void ClipPlane(std::optional<std::uint32_t> position) {
        add_header_line("uniform vec4 fv_clip_plane;");
        get<spirv_cross::SPIRFunction>(get_entry_point().self).fixup_hooks_out.push_back([this, position] {
            if (position) statement("gl_ClipDistance[0] = dot(vec4(fv_attribute_", *position, ".xyz, 1.0), fv_clip_plane);");
            else statement("gl_ClipDistance[0] = 1.0;");
        });
    }
private:
    void emit_instruction(const spirv_cross::Instruction &instruction) override {
        // D3D's dsy steps down the screen: scaled by fv_dsy_sign (-1 while
        // the target's rows run upward).
        if (instruction.op == spv::OpDPdy || instruction.op == spv::OpDPdyFine || instruction.op == spv::OpDPdyCoarse) {
            const auto *operands = stream(instruction);
            const char *function = instruction.op == spv::OpDPdy ? "dFdy"
                    : instruction.op == spv::OpDPdyFine ? "dFdyFine" : "dFdyCoarse";
            emit_op(operands[0], operands[1], std::string("(fv_dsy_sign * ") + function + "(" +
                    to_expression(operands[2]) + "))", should_forward(operands[2]));
            inherit_expression_dependencies(operands[1], operands[2]);
            return;
        }
        // Keep the compiled legacy instruction graph intact in the GL driver.
        // Explicit MAD remains fma; separate arithmetic must not reassociate.
        if (instruction.op == spv::OpFMul || instruction.op == spv::OpFAdd ||
                instruction.op == spv::OpFSub || instruction.op == spv::OpFDiv)
            set_decoration(stream(instruction)[1], spv::DecorationNoContraction);
        CompilerGLSL::emit_instruction(instruction);
    }
    void emit_header() override {
        require_extension("GL_ARB_gpu_shader5");
        backend.support_precise_qualifier = true;
        CompilerGLSL::emit_header();
    }
    void emit_glsl_op(std::uint32_t type, std::uint32_t id, std::uint32_t opcode,
            const std::uint32_t *arguments, std::uint32_t count) override {
        if (opcode == GLSLstd450Fma) {
            Require(count == 3, "Invalid fused shader operation");
            emit_trinary_func_op(type, id, arguments[0], arguments[1], arguments[2], "fma");
        } else CompilerGLSL::emit_glsl_op(type, id, opcode, arguments, count);
    }
};

void Translate(const StageCompilation &stage, CompiledAuthoredShader &output,
        const std::map<unsigned, unsigned> &inputLocations, std::map<unsigned, unsigned> &varyingWidths,
        std::optional<std::pair<unsigned, unsigned>> fog = std::nullopt) {
    const bool vertex = output.stage == AuthoredShaderStage::Vertex;
    const auto &spirv = stage.spirv.value;
    Require(spirv.size != 0 && spirv.size % 4 == 0, "Invalid compiled SPIR-V length");
    std::vector<std::uint32_t> words(spirv.size / 4);
    std::memcpy(words.data(), spirv.code, spirv.size);
    DesktopCompiler compiler(std::move(words));
    auto options = compiler.get_common_options();
    options.version = 330;
    options.enable_420pack_extension = false;
    options.separate_shader_objects = true;
    compiler.set_common_options(options);
    Require(compiler.get_execution_model() == (vertex ? spv::ExecutionModelVertex : spv::ExecutionModelFragment),
            "Unexpected compiled shader stage");
    const auto resources = compiler.get_shader_resources();
    Require(resources.storage_buffers.empty() && resources.storage_images.empty() &&
                    resources.separate_images.empty() && resources.separate_samplers.empty(),
            "Unsupported legacy shader resource");
    const std::string prefix = vertex ? "fv_vs_" : "fv_ps_";
    constexpr AuthoredConstantBank banks[]{AuthoredConstantBank::Float,
            AuthoredConstantBank::Integer, AuthoredConstantBank::Boolean};
    for (const auto &resource : resources.uniform_buffers) {
        const auto slot = compiler.get_decoration(resource.id, spv::DecorationBinding);
        Require(slot < 3, "Unknown legacy constant buffer");
        const auto name = prefix + "constants" + std::to_string(slot);
        compiler.set_name(resource.base_type_id, name);
        compiler.set_name(resource.id, name + "_instance");
        compiler.unset_decoration(resource.id, spv::DecorationBinding);
        compiler.unset_decoration(resource.id, spv::DecorationDescriptorSet);
        const auto size = compiler.get_declared_struct_size(compiler.get_type(resource.base_type_id));
        Require(size <= std::numeric_limits<std::uint32_t>::max(), "Oversized shader uniform block");
        output.uniformBlocks.push_back({name, banks[slot], slot + (vertex ? 0u : 3u),
                static_cast<std::uint32_t>(size)});
    }
    for (const auto &resource : resources.sampled_images) {
        const auto slot = compiler.get_decoration(resource.id, spv::DecorationBinding);
        Require(slot < (vertex ? 4u : 16u), "Legacy sampler register limit exceeded");
        const auto name = prefix + "sampler" + std::to_string(slot);
        compiler.set_name(resource.id, name);
        compiler.unset_decoration(resource.id, spv::DecorationBinding);
        compiler.unset_decoration(resource.id, spv::DecorationDescriptorSet);
        const auto &type = compiler.get_type(resource.type_id);
        const auto &image = type.image;
        Require(type.array.empty() && !image.arrayed && !image.ms && !image.depth,
                "Unsupported legacy sampler kind");
        const auto dimension = image.dim == spv::Dim1D ? 1u : image.dim == spv::Dim2D ? 2u : 3u;
        Require(image.dim == spv::Dim1D || image.dim == spv::Dim2D ||
                        image.dim == spv::Dim3D || image.dim == spv::DimCube, "Unsupported image dimension");
        output.samplers.push_back({name, slot, slot + (vertex ? 16u : 0u), dimension, image.dim == spv::DimCube});
    }
    for (const auto &resource : resources.stage_inputs) {
        Require(compiler.has_decoration(resource.id, spv::DecorationLocation), "Missing shader input location");
        auto location = compiler.get_decoration(resource.id, spv::DecorationLocation);
        if (!vertex) {
            const auto found = inputLocations.find(location);
            Require(found != inputLocations.end(), "Unmatched fragment input location");
            location = found->second;
            compiler.set_decoration(resource.id, spv::DecorationLocation, location);
            const auto width = varyingWidths.find(location);
            Require(width != varyingWidths.end(), "Missing vertex output for fragment input");
            compiler.LinkInput(resource.id, location, width->second, compiler.get_type(resource.type_id).vecsize);
        }
        compiler.set_name(resource.id, std::string(vertex ? "fv_attribute_" : "fv_varying_") + std::to_string(location));
    }
    if (!vertex) compiler.add_header_line("uniform float fv_dsy_sign;");
    if (vertex) {
        std::optional<std::uint32_t> position;
        for (const auto &input : stage.output.inputs)
            if (!input.systemValue && input.index == 0u && FoldCase(input.name) == FoldCase("POSITION"))
                position = input.location;
        compiler.ClipPlane(position);
    }
    for (const auto &resource : resources.stage_outputs) {
        Require(compiler.has_decoration(resource.id, spv::DecorationLocation), "Missing shader output location");
        const auto location = compiler.get_decoration(resource.id, spv::DecorationLocation);
        compiler.set_name(resource.id, std::string(vertex ? "fv_varying_" : "fv_color_") + std::to_string(location));
        const auto &type = compiler.get_type(resource.type_id);
        if (vertex) varyingWidths[location] = type.vecsize;
        if (!vertex && location == 0 && type.basetype == spirv_cross::SPIRType::Float &&
                type.width == 32 && type.vecsize == 4 && type.columns == 1 && type.array.empty()) {
            compiler.AlphaTest(resource.id);
            compiler.PostShader(resource.id, fog);
            output.alphaTest = true;
        }
    }
    output.glsl = compiler.compile();
    if (vertex) {
        // The output block lists the program's own built-ins; the clip
        // epilogue's distance joins it.
        const auto block = output.glsl.find("out gl_PerVertex");
        const auto position = block == std::string::npos ? block : output.glsl.find("vec4 gl_Position;", block);
        Require(position != std::string::npos, "Missing vertex output block");
        output.glsl.insert(position + std::strlen("vec4 gl_Position;"), "\n    float gl_ClipDistance[1];");
    }
}

CompiledAuthoredShaderPair LinkStages(const StageCompilation &vs, const StageCompilation &ps,
        std::string_view vertexProfile, std::string_view pixelProfile) {
    std::map<unsigned, unsigned> locations;
    for (const auto &input : ps.output.inputs) {
        if (input.systemValue) continue;
        const auto found = std::find_if(vs.output.outputs.begin(), vs.output.outputs.end(),
                [&](const auto &output) {
                    return !output.systemValue && output.index == input.index &&
                            FoldCase(output.name) == FoldCase(input.name);
                });
        Require(found != vs.output.outputs.end(), "Unmatched fragment semantic: " + input.name + std::to_string(input.index));
        if (vertexProfile[3] == '3' || pixelProfile[3] == '3')
            Require((input.mask & found->mask) == input.mask, "Unwritten SM3 varying components");
        const auto inserted = locations.emplace(input.location, found->location);
        Require(inserted.second || inserted.first->second == found->location, "Incompatible packed varying semantics");
    }
    std::map<unsigned, unsigned> reverse;
    for (const auto &location : locations)
        Require(reverse.emplace(location.second, location.first).second, "Aliased fragment input locations");
    // D3D9 applies fog after the pixel program from the vertex FOG output;
    // the pixel stage reads it at the vertex output's location.
    std::optional<std::pair<unsigned, unsigned>> fog;
    for (const auto &output : vs.output.outputs) {
        if (output.systemValue || FoldCase(output.name) != FoldCase("FOG") || reverse.count(output.location)) continue;
        unsigned components = 0;
        for (unsigned bit = 0; bit < 4; ++bit) if (output.mask & (1u << bit)) components = bit + 1u;
        if (components != 0u) fog = std::pair<unsigned, unsigned>{output.location, components};
    }
    CompiledAuthoredShaderPair linked{vs.output, ps.output};
    const auto start = LoadProfile::Clock::now();
    std::map<unsigned, unsigned> varyingWidths;
    Translate(vs, linked.vertex, {}, varyingWidths);
    if (fog && varyingWidths.count(fog->first)) fog->second = varyingWidths.at(fog->first);
    Translate(ps, linked.pixel, locations, varyingWidths, fog);
    LoadProfile::Add("authored/glsl", LoadProfile::Since(start));
    for (auto &input : linked.pixel.inputs)
        if (!input.systemValue) input.location = locations.at(input.location);
    return linked;
}

std::unique_ptr<StageCompilation> CompileNativeStage(const AuthoredShaderSource &source,
        PlugGpuCompileState &state, const PlugGpuCompileCapabilities &caps, std::string &profile) {
    Require(source.language == AuthoredShaderLanguage::Hlsl, "Native HLSL policy requires HLSL source");
    Require(source.profile.empty() && source.definitions.empty(),
            "Native compilation owns profile and definition selection");
    const bool vertex = source.stage == AuthoredShaderStage::Vertex;
    Require(source.entryPoint.empty() || source.entryPoint == (vertex ? "vsMain" : "psMain"),
            "Native compilation requires its stage entry point");
    std::unique_ptr<StageCompilation> compiled;
    std::string diagnostic;
    PlugGpuCompileCallbacks callbacks;
    callbacks.begin = [&](auto &macros, u32 &) { return BeginPlugGpuCompile(vertex, caps, macros); };
    callbacks.target = [&](u32 version) { return CanTargetPlugGpuCompile(caps, version); };
    callbacks.compile = [&](const PlugGpuCompileAttempt &attempt) {
        Require(attempt.flags == 0u, "Unsupported native compiler flags");
        if (source.beginAttempt) source.beginAttempt();
        compiled = std::make_unique<StageCompilation>();
        auto selected = source;
        selected.profile = profile = attempt.profile;
        selected.entryPoint = attempt.entryPoint;
        selected.definitions = attempt.macros;
        PlugGpuCompileResponse response;
        try { CompileStageBytecode(selected, *compiled, &response); }
        catch (const CompileError &failure) { diagnostic = failure.what(); }
        return response;
    };
    const bool success = CompilePlugGpu(vertex, source.text, state, callbacks);
    Require(success && compiled, diagnostic.empty() ? "No valid/supported native shader target" : diagnostic);
    const auto start = LoadProfile::Clock::now();
    PrepareStage(*compiled, source.name);
    LoadProfile::Add("authored/spirv", LoadProfile::Since(start));
    return compiled;
}
} // namespace

struct CompiledAuthoredShaderStage::State {
    std::unique_ptr<const StageCompilation> compiled;
    std::string profile;
};

CompiledAuthoredShaderStage::CompiledAuthoredShaderStage(std::shared_ptr<const State> state)
    : state_(std::move(state)) {}

const CompiledAuthoredShader &CompiledAuthoredShaderStage::Reflection() const {
    return state_->compiled->output;
}

std::string_view CompiledAuthoredShaderStage::Profile() const { return state_->profile; }
const PlugGpuCompileMacros &CompiledAuthoredShaderStage::Macros() const { return state_->compiled->macros; }

std::uint32_t CompiledAuthoredShaderStage::BytecodeVersion() const {
    return foreverviewer::BytecodeVersion(state_->compiled->bytecode);
}

namespace {
// FUN_009bf5a0's slots per D3D9 opcode: EXP and LOG 10; NRM, POW, SGN, FRC,
// M4x3, M3x3, LOOP, REP, IF, BREAKP, TEXLDL, TEXLDD and CALLNZ 3; M4x4 and
// M3x4 4; CRS, M3x2, BEM, DP2ADD, DSX, DSY, ENDLOOP and ENDREP 2; the
// declarations and definitions none; every other instruction 1.
std::uint32_t InstructionSlotCost(std::uint32_t opcode) {
    switch (opcode) {
    case 14: case 15: return 10;                            // EXP, LOG
    case 36: case 32: case 34: case 19: case 21: case 23:   // NRM, POW, SGN, FRC, M4x3, M3x3
    case 27: case 38: case 40: case 96: case 95: case 93:   // LOOP, REP, IF, BREAKP, TEXLDL, TEXLDD
    case 26: return 3;                                      // CALLNZ
    case 20: case 22: return 4;                             // M4x4, M3x4
    case 33: case 24: case 89: case 90: case 91: case 92:   // CRS, M3x2, BEM, DP2ADD, DSX, DSY
    case 29: case 39: return 2;                             // ENDLOOP, ENDREP
    case 31: case 81: case 48: case 47: return 0;           // DCL, DEF, DEFI, DEFB
    default: return 1;
    }
}
} // namespace

std::uint32_t CompiledAuthoredShaderStage::InstructionSlots() const {
    const auto &code = state_->compiled->bytecode.value;
    const auto *words = static_cast<const std::uint32_t *>(code.code);
    const std::size_t count = code.size / sizeof(std::uint32_t);
    if (count == 0) return 0;
    const std::uint32_t major = (words[0] >> 8u) & 0xffu;
    std::uint32_t slots = 0;
    for (std::size_t index = 1; index < count;) {
        const std::uint32_t token = words[index];
        const std::uint32_t opcode = token & 0xffffu;
        if (opcode == 0xffffu) break;                       // END
        if (opcode == 0xfffeu) {                            // COMMENT
            index += 1 + ((token >> 16u) & 0x7fffu);
            continue;
        }
        if (opcode == 0xfffdu) {                            // PHASE
            ++index;
            continue;
        }
        slots += InstructionSlotCost(opcode);
        // Shader model 2 and later state each instruction's length; before
        // that the parameters follow (bit 31 set), DEF's four literals aside.
        if (major >= 2u) {
            index += 1 + ((token >> 24u) & 0xfu);
        } else if (opcode == 81u) {
            index += 6;
        } else {
            ++index;
            while (index < count && (words[index] & 0x80000000u) != 0u) ++index;
        }
    }
    return slots;
}

std::optional<CompiledAuthoredShaderStage> CompileAuthoredShaderStage(
        const AuthoredShaderSource &source, std::string *error) {
    if (error) error->clear();
    try {
        auto compiled = std::make_unique<StageCompilation>();
        CompileStage(source, *compiled);
        auto profile = source.profile;
        if (source.language == AuthoredShaderLanguage::Assembly) {
            const auto version = BytecodeVersion(compiled->bytecode);
            profile = std::string(source.stage == AuthoredShaderStage::Vertex ? "vs_" : "ps_") +
                    std::to_string((version >> 8u) & 0xffu) + "_" + std::to_string(version & 0xffu);
        }
        return CompiledAuthoredShaderStage(std::make_shared<CompiledAuthoredShaderStage::State>(
                CompiledAuthoredShaderStage::State{std::move(compiled), std::move(profile)}));
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return std::nullopt;
    }
}

std::optional<CompiledAuthoredShaderStage> CompileNativeAuthoredShaderStage(
        const AuthoredShaderSource &source, PlugGpuCompileState &state,
        const PlugGpuCompileCapabilities &capabilities, std::string *error) {
    if (error) error->clear();
    try {
        std::string profile;
        auto compiled = CompileNativeStage(source, state, capabilities, profile);
        return CompiledAuthoredShaderStage(std::make_shared<CompiledAuthoredShaderStage::State>(
                CompiledAuthoredShaderStage::State{std::move(compiled), std::move(profile)}));
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return std::nullopt;
    }
}

std::optional<CompiledAuthoredShaderPair> LinkAuthoredShaderStages(
        const CompiledAuthoredShaderStage &vertex, const CompiledAuthoredShaderStage &pixel,
        std::string *error) {
    if (error) error->clear();
    try {
        Require(vertex.state_ && pixel.state_, "Missing compiled shader stage");
        Require(vertex.Reflection().stage == AuthoredShaderStage::Vertex &&
                pixel.Reflection().stage == AuthoredShaderStage::Pixel,
                "An authored draw requires a vertex stage and a pixel stage");
        // Many material passes share a pair of programs: each pair is linked (and translated) once per run.
        // (The pair's bytecode and SPIR-V decide everything the link reads.)
        const StageCompilation &vs = *vertex.state_->compiled, &ps = *pixel.state_->compiled;
        vk::ProgramKeyHasher hasher;
        for (const StageCompilation *stage : {&vs, &ps}) {
            hasher.Bytes(stage->bytecode.value.code, stage->bytecode.value.size);
            hasher.Bytes(stage->spirv.value.code, stage->spirv.value.size);
        }
        hasher.Text(std::string(vertex.Profile()));
        hasher.Text(std::string(pixel.Profile()));
        const vk::ProgramKey key = hasher.Value();
        static std::mutex linkedMutex;
        static std::map<vk::ProgramKey, CompiledAuthoredShaderPair> linkedPairs;
        {
            std::lock_guard<std::mutex> lock(linkedMutex);
            if (const auto found = linkedPairs.find(key); found != linkedPairs.end()) return found->second;
        }
        CompiledAuthoredShaderPair linked = LinkStages(vs, ps, vertex.Profile(), pixel.Profile());
        std::lock_guard<std::mutex> lock(linkedMutex);
        linkedPairs.emplace(key, linked);
        return linked;
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return std::nullopt;
    }
}

std::optional<std::string> SelectAuthoredShaderProfile(
        const AuthoredShaderSource &source, std::string *error) {
    if (error) error->clear();
    try {
        Require(source.language == AuthoredShaderLanguage::Hlsl, "Profile selection requires HLSL source");
        return SelectProfile(source);
    }
    catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return std::nullopt;
    }
}

std::optional<CompiledAuthoredShaderPair> CompileAuthoredShaderPair(
        const AuthoredShaderSource &vertex,
        const AuthoredShaderSource &pixel,
        std::string *error) {
    if (error) error->clear();
    try {
        Require(vertex.stage == AuthoredShaderStage::Vertex && pixel.stage == AuthoredShaderStage::Pixel,
                "An authored draw requires a vertex stage and a pixel stage");
        const auto vs = CompileAuthoredShaderStage(vertex, error);
        if (!vs) return std::nullopt;
        const auto ps = CompileAuthoredShaderStage(pixel, error);
        if (!ps) return std::nullopt;
        return LinkAuthoredShaderStages(*vs, *ps, error);
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return std::nullopt;
    }
}

std::optional<CompiledAuthoredShaderPair> CompileNativeAuthoredShaderPair(
        const AuthoredShaderSource &vertex, const AuthoredShaderSource &pixel,
        PlugGpuCompileState &vertexState, PlugGpuCompileState &pixelState,
        const PlugGpuCompileCapabilities &capabilities, std::string *error) {
    if (error) error->clear();
    try {
        Require(vertex.stage == AuthoredShaderStage::Vertex && pixel.stage == AuthoredShaderStage::Pixel,
                "An authored draw requires a vertex stage and a pixel stage");
        const auto vs = CompileNativeAuthoredShaderStage(vertex, vertexState, capabilities, error);
        if (!vs) return std::nullopt;
        const auto ps = CompileNativeAuthoredShaderStage(pixel, pixelState, capabilities, error);
        if (!ps) return std::nullopt;
        return LinkAuthoredShaderStages(*vs, *ps, error);
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return std::nullopt;
    }
}

} // namespace foreverviewer
