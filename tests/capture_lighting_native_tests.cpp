#include "app/viewer/native_capture_lighting.h"

#include <array>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
template <std::size_t N, class Check>
unsigned Read(const char *path, Check check) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("Missing native capture-lighting fixture");
    std::string line;
    unsigned cases = 0;
    while (std::getline(input, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::array<std::uint32_t, N> words{};
        std::istringstream row(line);
        for (auto &word : words) row >> std::hex >> word;
        if (!row) throw std::runtime_error("Invalid native capture-lighting fixture");
        row >> std::ws;
        if (!row.eof()) throw std::runtime_error("Extra capture-lighting fixture fields");
        if (!check(words)) throw std::runtime_error("Native capture-lighting mismatch at " + std::to_string(cases));
        ++cases;
    }
    return cases;
}
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    try {
        using namespace foreverviewer;
        const auto targets = Read<9>(argv[1], [](const auto &word) {
            const auto state = NativeTextureCaptureLighting(word[0], word[1], word[2]);
            const auto noisy = NativeTextureCaptureLighting(word[0] | 0x01fffffeu, word[1], word[2]);
            return state.shadows == word[3] && state.projectors == word[4] &&
                    noisy.shadows == state.shadows && noisy.projectors == state.projectors &&
                    word[7] == (word[1] != 0u) && word[8] == (word[2] != 0u);
        });
        const auto planes = Read<7>(argv[2], [](const auto &word) {
            const auto state = NativePlanarCaptureLighting(word[4], {word[2], word[3]});
            const auto noisy = NativePlanarCaptureLighting(word[4] ^ 0xf7ffffffu, {word[2], word[3]});
            return state.shadows == word[5] && state.projectors == word[6] &&
                    noisy.shadows == state.shadows && noisy.projectors == state.projectors;
        });
        if (targets != 2048u || planes != 864u) throw std::runtime_error("Incomplete native lighting corpus");
        std::cout << targets << " target and " << planes << " planar native lighting records agree\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
