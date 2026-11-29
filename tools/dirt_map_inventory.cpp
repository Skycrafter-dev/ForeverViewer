#include "format/replay/replay_file.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <set>

int main(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        std::ifstream input(argv[i], std::ios::binary);
        const std::vector<std::uint8_t> bytes(
                (std::istreambuf_iterator<char>(input)), {});
        ReplayFile replay;
        if (ReadReplayBytes(bytes.data(), bytes.size(), &replay) !=
                ReplayFileReadError::Success) return 1;
        std::set<std::string> dirt;
        for (const auto &block : replay.MapInput().Blocks()) {
            const std::string name = block.Identifier().Name();
            if (name.find("Dirt") != std::string::npos) dirt.insert(name);
        }
        std::cout << replay.ChallengeMetadata().mapName << ':';
        for (const auto &name : dirt) std::cout << ' ' << name;
        std::cout << '\n';
    }
}
