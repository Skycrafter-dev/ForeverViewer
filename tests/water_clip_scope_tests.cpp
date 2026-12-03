#include "app/viewer/native_water_plane.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
unsigned cases = 0, checks = 0, failures = 0;
void Check(bool value, const char *message) {
    ++checks;
    if (!value && ++failures <= 8) std::cerr << message << " at case " << cases << '\n';
}
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    try {
        std::ifstream input(argv[1]);
        if (!input) throw std::runtime_error("missing fixture");
        std::string line;
        while (std::getline(input, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line);
            std::uint32_t flags, count, background, fog, after, final;
            row >> std::hex >> flags >> count >> background >> fog >> after >> final;
            if (!row) throw std::runtime_error("invalid fixture");
            row >> std::ws;
            if (!row.eof()) throw std::runtime_error("extra fixture words");
            ++cases;
            const auto active = foreverviewer::NativeWaterBackgroundClips(flags) ? count : 0u;
            Check(active == background, "background plane count");
            Check(active == fog, "background fog plane count");
            Check(count == after && count == final, "world plane count restoration");
        }
        Check(cases == 56u, "native corpus extent");
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 2;
    }
    std::cout << cases << " native clip-scope cases, " << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
