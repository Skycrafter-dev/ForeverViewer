#include "native_island_windows_test_support.h"
#include "app/viewer/world_light_binding.h"
#include <sstream>

int main(int argc, char **argv) { try {
    using namespace cube_test;
    Require(argc == 3, "fixture and renderer paths required");
    Context context;
    std::ifstream input(argv[1]); Require(bool(input), "Fixture open");
    const std::string renderer = Read(argv[2]);
    Target target;
    const GLuint consumer = Consumer(renderer);
    Textures nearest(0), linear(1);
    unsigned cases = 0, checks = 0, mismatches = 0, maximumUlp = 0;
    const auto check = [&](bool okay, const char *why) {
        ++checks; if (!okay && ++mismatches < 12) std::cerr << why << '\n';
    };
    std::string line;
    while (std::getline(input, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream row(line); char tag; unsigned index; Vec expected;
        Require(bool(row >> tag >> std::hex >> index) && tag == 'P', "Pixel case");
        for (auto &value : expected) { unsigned bits; Require(bool(row >> bits), "Pixel output"); value = Float(bits); }
        const auto test = Case(index);
        const auto actual = DrawConsumer(consumer, test, test.filtering ? linear : nearest, target);
        for (unsigned c = 0; c < 4; ++c) {
            const auto a = Bits(actual[c]), b = Bits(expected[c]), distance = a > b ? a - b : b - a;
            maximumUlp = std::max(maximumUlp, distance);
            const bool equal = std::isfinite(actual[c]) && std::isfinite(expected[c]) && distance <= 2;
            if (!equal && mismatches < 12) std::cerr << "case=" << index << " channel=" << c << " actual="
                    << std::hex << a << " expected=" << b << std::dec << '\n';
            check(equal, "Original Island pixel channel");
        }
        ++cases;
    }
    check(cases == 512, "Fixture coverage");
    for (const char *token : {"materialMode == 24 || materialMode == 25 || materialMode == 55",
            "materialMode == 55 && visualCoordinates >= 1 && visualCoordinates <= 3",
            "!hasTextureIndex(normalizationCubeTextureIndex)",
            "(!hasTextureIndex(reflectionTextureIndex) && environmentTexture_ == 0u)))",
            "vWaterEyeVector = uWaterVisualToWorld * (uWaterEyeInVisual - waterPosition);"})
        check(renderer.find(token) != std::string::npos, "Consumer dispatch or transport missing");
    check(foreverviewer::NativeWorldReflectionTexture(55, 123, 0, false, false, 0, 0) == 123,
            "DefaultEnvCubic did not resolve the active environment");
    std::cout << "Native Island windows: " << cases << " pixel cases, " << checks << " checks, "
              << maximumUlp << " maximum ULP, " << mismatches << " mismatches\n";
    glDeleteProgram(consumer);
    return mismatches ? 1 : 0;
} catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; } }
