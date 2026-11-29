#include "app/viewer/native_water_multisample.h"

#include <array>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    try {
        const std::array<std::vector<unsigned>, 9> caps{{{}, {0}, {0,2,4,8}, {0,4,8},
                {2,4}, {4,8}, {2}, {0,1,2}, {0,2,4,8,16}}};
        std::ifstream input(argv[1]);
        if (!input) throw std::runtime_error("missing native sample fixture");
        unsigned cases = 0, mismatches = 0;
        std::string line;
        while (std::getline(input, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::array<unsigned, 13> words{};
            std::istringstream row(line);
            for (auto &word : words) row >> word;
            if (!row || words[0] >= caps.size()) throw std::runtime_error("invalid native sample fixture");
            row >> std::ws;
            if (!row.eof()) throw std::runtime_error("extra native sample fixture fields");
            const auto selected = foreverviewer::NativeWaterSampleCount(words[1] << 4u, words[2], caps[words[0]]);
            const bool admitted = words[4] != 0u;
            const bool resolve = admitted && foreverviewer::NativeWaterNeedsResolve(words[1] << 4u, selected);
            const bool allocationFails = selected != 0u && (words[3] & 1u) != 0u;
            mismatches += words[6] != (selected != 0u ? 1u : 0u);
            mismatches += words[7] != (selected != 0u && !allocationFails ? 1u : 0u);
            mismatches += words[8] != (selected == 0u ? 1u : 0u);
            mismatches += admitted != (!allocationFails && (words[3] & 2u) == 0u);
            mismatches += selected != words[5];
            mismatches += resolve != (words[10] != 0u);
            mismatches += words[9] != words[10] || words[10] != words[11];
            const unsigned finalState = resolve && (words[3] & 4u) != 0u ? 2u : words[2];
            mismatches += finalState != words[12];
            // Bits outside the sample nibble do not participate in selection.
            mismatches += selected != foreverviewer::NativeWaterSampleCount(
                    (words[1] << 4u) | 0xffffff0fu, words[2], caps[words[0]]);
            ++cases;
        }
        if (cases != 3456u || mismatches != 0u) throw std::runtime_error(
                std::to_string(cases) + " cases, " + std::to_string(mismatches) + " native mismatches");
        std::cout << cases << " original sample-selection/failure/resolve records agree\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
