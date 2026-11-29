#include "engine/resources/plug_gpu_compile_policy.h"
#include "engine/core/fast_string.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
unsigned cases = 0, checks = 0, failures = 0;
void Check(bool condition, const char *message) {
    ++checks;
    if (!condition) {
        if (failures < 16u)
            std::cerr << "case " << cases << ": " << message << '\n';
        ++failures;
    }
}
template <std::size_t N> std::array<u32, N> Words(std::istream &input) {
    std::array<u32, N> result{};
    if (!input.read(reinterpret_cast<char *>(result.data()), sizeof result))
        throw std::runtime_error("truncated fixture words");
    return result;
}
std::string Text(std::istream &input) {
    const auto count = Words<1>(input)[0];
    if (count > 1000000u)
        throw std::runtime_error("oversized fixture string");
    std::string result(count, '\0');
    if (!input.read(result.data(), result.size()))
        throw std::runtime_error("truncated fixture string");
    return result;
}
PlugGpuCompileMacros Macros(std::istream &input, u32 count) {
    PlugGpuCompileMacros result;
    if (count > 128u)
        throw std::runtime_error("oversized macro list");
    for (u32 i = 0; i < count; ++i) {
        auto name = Text(input);
        result.emplace_back(std::move(name), Text(input));
    }
    return result;
}
void Capabilities(std::istream &input, std::istream &expected) {
    const auto header = Words<14>(input);
    PlugGpuCompileCapabilities caps;
    caps.supportedDevice = header[2];
    caps.deviceClass = header[3];
    caps.deviceType = header[4];
    caps.vertexShaderVersion = header[5];
    caps.pixelShaderVersion = header[6];
    caps.declarationTypes = header[7];
    caps.deviceCaps2 = header[8];
    caps.textureCaps = header[9];
    caps.disableDepthShadow = header[10];
    caps.forceShadowModel = header[11];
    caps.shaderQuality = header[12];
    caps.shadowQuality = header[13];
    for (auto &list : caps.formats) {
        const auto count = Words<1>(input)[0];
        if (count > 32u)
            throw std::runtime_error("oversized format list");
        for (u32 i = 0; i < count; ++i) {
            const auto row = Words<2>(input);
            list.push_back({row[0], row[1]});
        }
    }
    const auto result = Words<6>(expected);
    Check(result[0] == header[0], "capability native index");
    for (unsigned vertex = 0; vertex < 2; ++vertex) {
        PlugGpuCompileMacros macros;
        Check(BeginPlugGpuCompile(vertex != 0u, caps, macros) == (result[1 + vertex] != 0u),
              "CompileBegin admission");
        Check(macros == Macros(expected, Words<1>(expected)[0]), "ordered capability macros");
    }
    Check(PlugGpuCanRenderShadowFloat(caps) == (result[3] != 0u), "native float shadow gate");
    Check(PlugGpuCanRenderShadowDepth(caps) == (result[4] != 0u), "native depth shadow gate");
    Check(CanTargetPlugGpuCompile(caps, header[1]) == (result[5] != 0u), "native target gate");
}
void Policy(std::istream &input, std::istream &expected) {
    const auto header = Words<7>(input);
    const bool vertex = header[1] != 0u;
    const auto source = Text(input);
    PlugGpuCompileState state;
    state.version = header[4];
    for (const auto &row : Macros(input, header[5]))
        state.definitions.push_back({CMwId::CreateFromLocalName(row.first.c_str()), row.second});
    std::vector<PlugGpuCompileResponse> responses;
    for (u32 i = 0; i < header[6]; ++i) {
        const auto words = Words<2>(input);
        PlugGpuCompileResponse response;
        std::memcpy(&response.status, &words[0], sizeof response.status);
        response.hasCode = (words[1] & 1u) != 0u;
        response.hasConstants = (words[1] & 2u) != 0u;
        const auto diagnostic = Text(input);
        if (words[1] & 4u)
            response.diagnostic = diagnostic;
        responses.push_back(response);
    }
    if (responses.empty())
        throw std::runtime_error("empty response script");
    Check(Words<1>(expected)[0] == header[0], "policy native index");
    unsigned attempts = 0;
    PlugGpuCompileCallbacks callbacks;
    callbacks.begin = [&](auto &macros, u32 &flags) {
        Check(flags == 0 && macros.empty(), "native initial compile state");
        PlugGpuCompileCapabilities caps;
        caps.deviceType = caps.declarationTypes = caps.deviceCaps2 = 1;
        caps.pixelShaderVersion = 0xffff0300u;
        caps.textureCaps = 0x400u;
        return header[3] && BeginPlugGpuCompile(vertex, caps, macros);
    };
    callbacks.target = [&](u32 version) {
        Check(Words<1>(expected)[0] == 1u, "native target event order");
        const auto record = Words<2>(expected);
        Check(record[0] == version, "native target sequence");
        return record[1] != 0u;
    };
    callbacks.compile = [&](const PlugGpuCompileAttempt &attempt) {
        Check(Words<1>(expected)[0] == 2u, "native compile event order");
        Check(Text(expected) == attempt.profile, "native compile profile");
        Check(Text(expected) == attempt.entryPoint, "native compile entry point");
        Check(Words<1>(expected)[0] == attempt.flags, "native compile flags");
        Check(Macros(expected, Words<1>(expected)[0]) == attempt.macros, "native complete macro list");
        return responses[std::min<std::size_t>(attempts++, responses.size() - 1u)];
    };
    const bool success = CompilePlugGpu(vertex, source, state, callbacks);
    Check(Words<1>(expected)[0] == 0u, "native event termination");
    const auto result = Words<5>(expected);
    Check(success == (result[0] != 0u), "native compilation outcome");
    Check(state.version == result[1], "native retained version");
    Check(result[2] == result[0] && result[3] == result[0], "native publication boundary");
    const auto definitions = Macros(expected, result[4]);
    Check(state.definitions.size() == definitions.size(), "native retained definition count");
    for (std::size_t i = 0; i < definitions.size() && i < state.definitions.size(); ++i) {
        CFastString name;
        state.definitions[i].id.GetName(name);
        Check(name.String() == definitions[i].first && state.definitions[i].value == definitions[i].second,
              "native retained definition value/order");
    }
}
std::string Unhex(std::string_view text) {
    if (text.size() % 2u)
        throw std::runtime_error("invalid hex length");
    const auto digit = [](char c) -> unsigned {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10u;
        throw std::runtime_error("invalid fixture hex");
    };
    std::string result;
    for (std::size_t i = 0; i < text.size(); i += 2)
        result.push_back(static_cast<char>(digit(text[i]) * 16u + digit(text[i + 1])));
    return result;
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    try {
        const std::string mode = argv[1];
        if (mode != "--capabilities" && mode != "--policy") return 2;
        std::ifstream fixture(argv[2]);
        if (!fixture) return 2;
        std::string line;
        while (std::getline(fixture, line)) {
            const auto split = line.find('\t');
            if (split == std::string::npos) throw std::runtime_error("missing fixture column");
            std::istringstream input(Unhex(line.substr(0, split))), expected(Unhex(line.substr(split + 1)));
            if (mode == "--capabilities") Capabilities(input, expected);
            else Policy(input, expected);
            Check(input.peek() == std::char_traits<char>::eof() && expected.peek() == std::char_traits<char>::eof(),
                  "complete record consumption");
            ++cases;
        }
        Check(cases != 0u, "nonempty native fixture");
        std::cout << cases << " cases, " << checks << " checks, " << failures << " failures\n";
        return failures ? 1 : 0;
    } catch (const std::exception &error) {
        std::cerr << "case " << cases << ": " << error.what() << '\n';
        return 2;
    }
}
