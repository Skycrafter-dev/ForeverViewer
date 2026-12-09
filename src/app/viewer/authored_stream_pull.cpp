#include "app/viewer/authored_stream_pull.h"

#include "engine/resources/plug_gpu_geometry.h"

#include <regex>
#include <sstream>
#include <stdexcept>

namespace foreverviewer {

std::optional<EPlugVDcl> VertexInputDeclaration(const AuthoredShaderSemantic &input) {
    std::string name = input.name;
    for (auto &c : name) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - ('a' - 'A'));
    const auto packed = ReflectPlugGpuGeometry(true, {{PlugGpuSemanticUsage(name), input.index}}, {}).inputs;
    for (unsigned index = 0; index < 22; ++index) {
        const auto declaration = static_cast<EPlugVDcl>(index);
        if (packed == PlugVDclDefaultMask(declaration)) return declaration;
    }
    return {};
}

std::optional<std::array<std::uint32_t, 4>> PulledStream(std::uint32_t tableIndex, VkDeviceSize offset,
                                                         std::uint32_t stride, EPlugVDclType type,
                                                         std::uint32_t usedMask) {
    if (!PullableVertexType(type, usedMask) || tableIndex == 0u || (offset & 3u) != 0u || offset > 0xffffffffu ||
            (stride & 3u) != 0u || stride == 0u || stride > 0xffffu)
        return {};
    return std::array<std::uint32_t, 4>{tableIndex, static_cast<std::uint32_t>(offset),
                                        stride | static_cast<std::uint32_t>(type) << 16u, 0u};
}

bool PullableVertexType(EPlugVDclType type, std::uint32_t usedMask) {
    return type <= EPlugVDclType_UByte4 || type == EPlugVDclType_Short4N ||
            (type == EPlugVDclType_Dec3N && (usedMask & 8u) == 0u);
}

std::string GuardLoops(const std::string &glsl) {
    static const std::regex loop(R"(for\s*\(\s*;\s*;\s*\)|while\s*\(\s*true\s*\))");
    std::string out;
    std::size_t last = 0u, guard = 0u;
    for (std::sregex_iterator it(glsl.begin(), glsl.end(), loop), end; it != end; ++it) {
        const std::string name = "fvLoopGuard" + std::to_string(guard++);
        out.append(glsl, last, static_cast<std::size_t>(it->position(0)) - last);
        out += "for (int " + name + " = 0; " + name + " < 256; ++" + name + ")";
        last = static_cast<std::size_t>(it->position(0) + it->length(0));
    }
    out.append(glsl, last, std::string::npos);
    return out;
}

std::string InsertAfterVersion(const std::string &text, const std::string &declarations) {
    std::size_t at = 0u, offset = 0u;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        const std::size_t next = offset + line.size() + 1u;
        if (line.rfind("#version", 0) == 0 || line.rfind("#extension", 0) == 0) at = next;
        else if (!line.empty()) break;
        offset = next;
    }
    return text.substr(0, at) + declarations + text.substr(at);
}

const char *VertexFetchExtensions() {
    return "#extension GL_EXT_buffer_reference : require\n"
           "#extension GL_EXT_buffer_reference_uvec2 : require\n";
}

// As the formats AuthoredShaderGeometry binds them read (missing components
// 0, w 1; SNORM clamped at -1; ColorD3D's bytes B, G, R, A). The stream:
// its buffer's index in the buffer table (vk::Gpu::BufferTableIndex), its
// offset there, stride | type << 16. Every read is checked against the
// table's entry (index clamped to the table, the element inside the
// buffer's size): an element outside, a stream unset or of a buffer gone
// reads (0, 0, 0, 1), so that no value of the stream reads outside a live
// buffer.
const char *VertexFetchFunction() {
    return "layout(std430) readonly buffer FvBuffers { uvec4 fvBuffers[]; };\n"
           "layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer FvWords { uint fvWords[]; };\n"
           "vec4 fvFetch(uvec4 stream, uint vertex) {\n"
           "    uint type = stream.z >> 16u;\n"
           "    uint bytes = type == 3u ? 16u : type == 2u ? 12u : (type == 1u || type == 10u) ? 8u : 4u;\n"
           "    uvec4 entry = fvBuffers[min(stream.x, uint(fvBuffers.length()) - 1u)];\n"
           "    uint offset = stream.y + vertex * (stream.z & 0xffffu);\n"
           "    if (entry.w != 0u || entry.z < bytes || offset > entry.z - bytes || (offset & 3u) != 0u)\n"
           "        return vec4(0.0, 0.0, 0.0, 1.0);\n"
           "    uint low = entry.x + offset;\n"
           "    FvWords words = FvWords(uvec2(low, entry.y + (low < entry.x ? 1u : 0u)));\n"
           "    switch (type) {\n"
           "    case 0u: return vec4(uintBitsToFloat(words.fvWords[0]), 0.0, 0.0, 1.0);\n"
           "    case 1u: return vec4(uintBitsToFloat(words.fvWords[0]), uintBitsToFloat(words.fvWords[1]), 0.0, 1.0);\n"
           "    case 2u: return vec4(uintBitsToFloat(words.fvWords[0]), uintBitsToFloat(words.fvWords[1]),\n"
           "                         uintBitsToFloat(words.fvWords[2]), 1.0);\n"
           "    case 3u: return uintBitsToFloat(uvec4(words.fvWords[0], words.fvWords[1], words.fvWords[2], words.fvWords[3]));\n"
           "    case 4u: { uint c = words.fvWords[0];\n"
           "        return vec4(float((c >> 16u) & 255u), float((c >> 8u) & 255u), float(c & 255u), float(c >> 24u)) / 255.0; }\n"
           "    case 5u: { uint c = words.fvWords[0];\n"
           "        return vec4(float(c & 255u), float((c >> 8u) & 255u), float((c >> 16u) & 255u), float(c >> 24u)); }\n"
           "    case 10u: { uint a = words.fvWords[0], b = words.fvWords[1];\n"
           "        ivec4 s = ivec4(int(a << 16u) >> 16, int(a) >> 16, int(b << 16u) >> 16, int(b) >> 16);\n"
           "        return max(vec4(s) / 32767.0, vec4(-1.0)); }\n"
           "    case 14u: { uint c = words.fvWords[0];\n"
           "        ivec3 s = ivec3(int(c << 22u) >> 22, int(c << 12u) >> 22, int(c << 2u) >> 22);\n"
           "        return vec4(max(vec3(s) / 511.0, vec3(-1.0)), 1.0); }\n"
           "    }\n"
           "    return vec4(0.0, 0.0, 0.0, 1.0);\n"
           "}\n";
}

std::string PullVertexInputs(const std::string &glsl, const CompiledAuthoredShader &vertex,
                             std::vector<PulledVertexInput> *inputs) {
    static const std::regex input(R"(layout\s*\(\s*location\s*=\s*(\d+)\s*\)\s*in\s+vec4\s+(\w+)\s*;)");
    static const std::regex entry(R"(void\s+main\s*\(\s*\))");
    std::string text, fetches, uniforms;
    std::smatch match;
    auto begin = glsl.cbegin();
    while (std::regex_search(begin, glsl.cend(), match, input)) {
        text.append(begin, match[0].first);
        const auto location = static_cast<std::uint32_t>(std::stoul(match[1].str()));
        const AuthoredShaderSemantic *semantic = nullptr;
        for (const auto &candidate : vertex.inputs)
            if (candidate.location == location) semantic = &candidate;
        if (semantic == nullptr) throw std::runtime_error("Unreflected vertex input");
        const auto declaration = VertexInputDeclaration(*semantic);
        if (!declaration) throw std::runtime_error("Unsupported vertex semantic");
        const std::string uniform = "fv_stream_" + std::to_string(location);
        text += "vec4 " + match[2].str() + ";";
        uniforms += "uniform uvec4 " + uniform + ";\n";
        fetches += "    " + match[2].str() + " = fvFetch(" + uniform + ", uint(gl_VertexID));\n";
        if (inputs) inputs->push_back({location, *declaration, semantic->usedMask, uniform});
        begin = match[0].second;
    }
    text.append(begin, glsl.cend());
    if (!std::regex_search(text, entry)) throw std::runtime_error("Program without main");
    text = std::regex_replace(text, entry, "void fvPulledMain()");
    text = InsertAfterVersion(text, std::string(VertexFetchExtensions()) + VertexFetchFunction() + uniforms);
    return text + "void main() {\n" + fetches + "    fvPulledMain();\n}\n";
}

}  // namespace foreverviewer
