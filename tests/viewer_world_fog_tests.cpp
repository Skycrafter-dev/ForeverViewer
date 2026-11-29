#include "app/viewer/world_fog.h"

#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <regex>
#include <string>

#include "fixtures/native_world_fog_fixtures.h"

namespace {

float Float(std::uint32_t word) {
    float value;
    std::memcpy(&value, &word, sizeof value);
    return value;
}

std::uint32_t Word(float value) {
    std::uint32_t word;
    std::memcpy(&word, &value, sizeof word);
    return word;
}

bool CheckConstants(const std::array<std::uint32_t, 16> &row) {
    const std::array<float, 3> color{Float(row[7]), Float(row[8]), Float(row[9])};
    const auto packed = foreverviewer::NativeWorldFogPackedColor(color);
    if (packed != row[10]) return false;
    const auto normalized = foreverviewer::NativeWorldFogColor(color);
    for (std::size_t i = 0; i < 3; ++i) {
        const float expected = static_cast<float>((packed >> (16u - 8u*i)) & 0xffu) / 255.0f;
        if (Word(normalized[i]) != Word(expected)) return false;
    }
    const auto plane = foreverviewer::NativeWorldFogPlane(
            {Float(row[1]), Float(row[2]), Float(row[3]), Float(row[4])},
            Float(row[5]), Float(row[6]));
    for (std::size_t i = 0; i < plane.size(); ++i)
        if (Word(plane[i]) != row[12+i]) return false;
    return true;
}

} // namespace

int main(int argc, char **argv) {
    for (const auto &row : NativeWorldFogFixtures) {
        if (!CheckConstants(row)) {
            std::cerr << "fog constants differ from original executable\n";
            return 1;
        }
    }
    using foreverviewer::NativeWorldUsesVertexFog;
    if (NativeWorldUsesVertexFog(0u) || NativeWorldUsesVertexFog(2u) ||
        NativeWorldUsesVertexFog(4u) || !NativeWorldUsesVertexFog(6u) ||
        !NativeWorldUsesVertexFog(14u)) {
        std::cerr << "linear world fog must precede the material store\n";
        return 1;
    }
    using foreverviewer::NativeWorldShaderFogEnabled;
    if (!NativeWorldShaderFogEnabled(0xfff3u) ||
        !NativeWorldShaderFogEnabled(0xfff1u) ||
        NativeWorldShaderFogEnabled(0u) ||
        NativeWorldShaderFogEnabled(2u) ||
        NativeWorldShaderFogEnabled(0xdff3u)) {
        std::cerr << "native shader fog-enable bit changed\n";
        return 1;
    }
    // The bit helper was correct while its renderer caller read +0x20.
    // Guard that transport separately from the native bit-extraction tests.
    if (argc >= 2) {
        std::ifstream input(argv[1]);
        const std::string source((std::istreambuf_iterator<char>(input)), {});
        const std::regex call(R"(NativeWorldShaderFogEnabled\(\s*projectionRequirements\s*\))");
        if (!input || !std::regex_search(source, call)) {
            std::cerr << "world fog must use the selected native requirement word\n";
            return 1;
        }
        for (const char *name : {"nativeFogColorLocation_", "fogColorLocation_"}) {
            const std::regex upload(std::string("glUniform3fv\\(\\s*") + name +
                    R"(\s*,\s*1\s*,\s*packedFogColor\.data\(\)\s*\))");
            if (!std::regex_search(source, upload)) {
                std::cerr << "fog upload bypasses native colour packing\n";
                return 1;
            }
        }
    }
    if (argc >= 3) {
        std::ifstream input(argv[2], std::ios::binary);
        std::array<std::uint32_t, 5> row{};
        std::size_t words = 0u, wrongField = 0u;
        while (input.read(reinterpret_cast<char *>(row.data()), sizeof row)) {
            if (NativeWorldShaderFogEnabled(row[0]) != static_cast<bool>(row[2]) ||
                NativeWorldShaderFogEnabled(row[3]) != static_cast<bool>(row[4])) {
                std::cerr << "fog requirement differs from original Undirty\n";
                return 1;
            }
            wrongField += NativeWorldShaderFogEnabled(row[1]) != static_cast<bool>(row[2]);
            wrongField += NativeWorldShaderFogEnabled(row[1]) != static_cast<bool>(row[4]);
            words += 2u;
        }
        if (!input.eof() || input.gcount() != 0 || words == 0u || wrongField == 0u) {
            std::cerr << "invalid original fog corpus\n";
            return 1;
        }
        std::cout << words << " exact native fog-enable words; " << wrongField
                  << " prior wrong-field differences\n";
    }
    if (argc == 4) {
        std::ifstream input(argv[3], std::ios::binary);
        std::array<std::uint32_t, 16> row{};
        std::size_t count = 0u;
        while (input.read(reinterpret_cast<char *>(row.data()), sizeof row)) {
            if (!CheckConstants(row)) {
                std::cerr << "native fog constant corpus mismatch at " << count << '\n';
                return 1;
            }
            ++count;
        }
        if (!input.eof() || input.gcount() != 0 || count == 0u) return 1;
        std::cout << count << " exact native packed fog colours and planes\n";
    }
    // A01 native draw 2227: the local-view depth row and cF10 fog plane.
    const auto plane = foreverviewer::NativeWorldFogPlane(
            {0.96377385f, -0.1942293f, 0.1827972f, -161.42365f},
            100.0f, 4000.0f);
    const std::array<float, 4> expected{
            -0.0002471215f, 4.9802384e-5f, -4.6871075e-5f, 1.0670317f};
    for (std::size_t i = 0; i < plane.size(); ++i) {
        if (std::abs(plane[i] - expected[i]) > 2e-7f) {
            std::cerr << "native local-space fog plane changed\n";
            return 1;
        }
    }
    const auto identity = foreverviewer::NativeWorldFogPlane(
            {0.0f, 0.0f, 1.0f, 0.0f}, 100.0f, 4000.0f);
    for (const auto &sample : std::array<std::array<float, 2>, 5>{
                 {{0.0f, 1.0f}, {100.0f, 1.0f}, {2050.0f, 0.5f},
                  {4000.0f, 0.0f}, {5000.0f, 0.0f}}}) {
        const float factor = std::clamp(
                identity[2] * sample[0] + identity[3], 0.0f, 1.0f);
        if (std::abs(factor - sample[1]) > 2e-7f) {
            std::cerr << "native vertex fog endpoint saturation changed\n";
            return 1;
        }
    }
    return 0;
}
