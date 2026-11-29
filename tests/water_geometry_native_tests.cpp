#include "engine/rendering/native_water_geometry.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using namespace NativeWaterGeometry;
unsigned checks = 0, failures = 0;
std::array<unsigned, 5> records{};

void Check(bool condition, const char *message) {
    ++checks;
    if (!condition && ++failures <= 12u) std::cerr << message << '\n';
}

std::uint32_t Word(std::istringstream &row) {
    std::uint32_t word;
    if (!(row >> std::hex >> word)) throw std::runtime_error("truncated native record");
    return word;
}

template <std::size_t N> std::array<float, N> Floats(std::istringstream &row) {
    std::array<float, N> result{};
    for (auto &value : result) {
        const auto word = Word(row);
        std::memcpy(&value, &word, sizeof value);
    }
    return result;
}

template <std::size_t N> void Same(const std::array<float, N> &actual,
        const std::array<float, N> &expected, const char *message) {
    for (std::size_t i = 0; i < N; ++i) {
        std::uint32_t a, b;
        std::memcpy(&a, &actual[i], 4); std::memcpy(&b, &expected[i], 4);
        Check(a == b, message);
    }
}

void Dispatch(std::istringstream &row) {
    const auto stencil = Word(row), flags = Word(row);
    (void)Word(row); // Independent base-render flags do not control this gate.
    const bool special = Word(row), hasZone = Word(row), enabled = Word(row), geometry = Word(row);
    const auto count = Word(row);
    const auto camera = Floats<3>(row);
    const float zoneHeight = Floats<1>(row)[0];
    std::vector<Plane> planes;
    for (unsigned i = 0; i < 4; ++i) planes.push_back(Floats<4>(row));
    planes.resize(count);
    const auto expectedSkip = Word(row), expectedCount = Word(row);
    const auto actual = AdmitCapture(stencil, flags, special, hasZone, enabled,
            geometry, camera, zoneHeight, planes);
    Check(actual.skip == bool(expectedSkip), "native capture admission differs");
    Check(actual.belowPlanes.size() == expectedCount, "native below-plane buffer extent differs");
    for (unsigned i = 0; i < expectedCount; ++i) {
        const auto expected = Word(row);
        Check(i < actual.belowPlanes.size() && actual.belowPlanes[i] == expected,
                "native below-plane classification differs");
    }
    ++records[0];
}

void Math(std::istringstream &row) {
    const auto pose = Floats<12>(row);
    const auto plane = Floats<4>(row), other = Floats<4>(row);
    Same(TransformPlane(plane, pose), Floats<4>(row), "native plane transform differs");
    Same(VisualPlane(pose), Floats<4>(row), "native visual stencil plane differs");
    Check(SamePlane(plane, other) == bool(Word(row)), "native plane equality differs");
    ++records[1];
}

void Surface(std::istringstream &row) {
    const auto mode = Word(row);
    const bool shader = Word(row), bitmap = Word(row);
    const auto local = Floats<12>(row), root = Floats<12>(row), corpus = Floats<12>(row);
    const float centerY = Floats<1>(row)[0];
    const bool found = Word(row);
    const auto expected = Floats<4>(row);
    Check(found == (shader && bitmap), "native surface fixture selection differs");
    if (found) {
        const Pose identity{1,0,0,0,1,0,0,0,1,0,0,0};
        auto treeToRoot = (mode & 2u) != 0u ? root : identity;
        if ((mode & 1u) != 0u) treeToRoot = NativeVisualTransform::Compose(local, treeToRoot);
        Same(CorpusPlane(treeToRoot, corpus, centerY), expected,
                "native corpus water plane differs");
    }
    ++records[2];
}

void Table(std::istringstream &row) {
    const auto count = Word(row);
    const auto plane = Floats<4>(row);
    std::vector<Plane> table;
    for (unsigned i = 0; i < count; ++i) table.push_back(Floats<4>(row));
    AppendPlane(table, plane);
    const auto expectedCount = Word(row);
    Check(table.size() == expectedCount, "native plane table extent differs");
    for (unsigned i = 0; i < expectedCount; ++i) {
        const auto expected = Floats<4>(row);
        if (i < table.size()) Same(table[i], expected, "native plane table order/value differs");
    }
    ++records[3];
}

void Wrap(std::istringstream &row) {
    const auto count = Word(row), active = Word(row);
    const bool strict = Word(row), forced = Word(row);
    const auto expected = Word(row);
    Check(static_cast<unsigned>(SelectShader(forced, active < count,
                    active != 4u, strict)) == expected, "native shader identity wrapping differs");
    ++records[4];
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    Check(CaptureForcesLowMip(0x0987c7b2u), "reflection must force physical low MIP");
    Check(!CaptureForcesLowMip(0x86800fb2u), "refraction must retain ordinary MIP mode");
    for (unsigned bit = 0; bit < 32; ++bit) {
        const std::uint32_t flag = std::uint32_t{1} << bit;
        Check(CaptureForcesLowMip(flag) == (bit == 24u), "wrong base-render low-MIP bit");
        Check(CaptureForcesLowMip(~flag) == (bit != 24u), "unrelated base-render flags changed MIP mode");
    }
    try {
        std::ifstream fixture(argv[1]);
        if (!fixture) throw std::runtime_error("native corpus missing");
        std::string line;
        while (std::getline(fixture, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line);
            char type; row >> type;
            switch (type) {
                case 'D': Dispatch(row); break;
                case 'M': Math(row); break;
                case 'S': Surface(row); break;
                case 'T': Table(row); break;
                case 'W': Wrap(row); break;
                default: throw std::runtime_error("unknown native record");
            }
            row >> std::ws;
            if (!row.eof()) throw std::runtime_error("unconsumed native words");
        }
        Check(records[0] == 4096 && records[1] == 1024 && records[2] == 384 &&
                records[3] != 0 && records[4] == 100, "native corpus incomplete");
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 2;
    }
    std::cout << "Water geometry: " << checks << " checks, " << failures << " mismatches; records";
    for (const auto count : records) std::cout << ' ' << count;
    std::cout << '\n';
    return failures ? 1 : 0;
}
