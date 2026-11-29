#include "app/viewer/native_texture_blur.h"

#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <cstring>

namespace {
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
std::uint32_t Word(float value) { std::uint32_t word; std::memcpy(&word, &value, 4); return word; }
float Float(std::uint32_t word) { float value; std::memcpy(&value, &word, 4); return value; }
template <unsigned N, class Test> unsigned Read(const char *path, Test test) {
    std::ifstream input(path); Check(bool(input), "missing native texture-blur fixture");
    std::string line; unsigned count = 0;
    while (std::getline(input, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::array<std::uint32_t, N> words{}; std::istringstream row(line);
        for (auto &word : words) row >> std::hex >> word;
        Check(bool(row), "invalid native texture-blur fixture"); row >> std::ws;
        Check(row.eof(), "extra native texture-blur fields"); test(words); ++count;
    }
    return count;
}
}

int main(int argc, char **argv) {
    if (argc != 5) return 2;
    try {
        using namespace foreverviewer;
        Check(NativeTextureBlurTaps(0).empty() && NativeTextureBlurTaps(1).empty(), "blur bypass counts");
        const auto taps = Read<4>(argv[1], [](const auto &w) {
            const auto values = NativeTextureBlurTaps(w[0]);
            Check(values.size() == (w[0] + 1u) / 2u && w[1] < values.size(), "native blur tap count");
            Check(Word(values[w[1]].bias) == w[2] && Word(values[w[1]].weight) == w[3], "native paired blur value");
            if (w[0] > 2u) {
                const auto even = NativeTextureBlurTaps(w[0] + 1u);
                Check(even.size() == values.size() && Word(even[w[1]].bias) == w[2] &&
                        Word(even[w[1]].weight) == w[3], "even blur count must round down");
            }
        });
        const auto matrices = Read<9>(argv[2], [](const auto &w) {
            const auto values = NativeTextureBlurUv(w[0], w[1], w[2] != 0u, Float(w[3]), Float(w[4]));
            for (unsigned i = 0; i < 4; ++i) Check(Word(values[i]) == w[5+i], "native generated-source-13 UV matrix");
        });
        const auto origins = Read<4>(argv[3], [](const auto &w) {
            Check(NativePlanarTextureOriginFlags(w[2], w[0], w[1]) == w[3], "native planar target origin update");
        });
        const auto vertices = Read<20>(argv[4], [](const auto &w) {
            const auto taps = NativeTextureBlurTaps(31u);
            std::array<float, 4> biases{};
            if (!w[0]) for (unsigned i = 0; i < 4; ++i) biases[i] = taps.at(w[4] * 4u + i).bias;
            const auto quad = NativeTexturePostQuad(256u, 256u, w[0] != 0u, w[1] != 0u, w[2] != 0u, biases, w[3] != 0u);
            const auto &vertex = quad.at(w[5]);
            for (unsigned i = 0; i < 4; ++i) Check(Word(vertex.position[i]) == w[6+i], "captured native postprocess vertex position");
            for (unsigned i = 0; i < (w[0] ? 5u : 4u); ++i) for (unsigned axis = 0; axis < 2; ++axis)
                Check(Word(vertex.coordinates[i][axis]) == w[10+i*2+axis], "captured native postprocess vertex UV");
        });
        Check(taps == 8256u && matrices == 8192u && origins == 1024u && vertices == 40u, "native texture-blur corpus extent");
        std::cout << taps << " exact paired taps and " << matrices << " original UV matrices\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
