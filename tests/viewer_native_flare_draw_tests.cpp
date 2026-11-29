#include "app/viewer/vehicle_flare_composition.h"
#include "app/viewer/vehicle_flare_occlusion.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
using namespace foreverviewer;

void Check(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

std::uint32_t Bits(float value) {
    std::uint32_t word;
    std::memcpy(&word, &value, sizeof(word));
    return word;
}

float Float(std::uint32_t word) {
    float value;
    std::memcpy(&value, &word, sizeof(value));
    return value;
}

std::uint32_t Packed(const std::array<float, 3> &color) {
    // Recover byte channels from the renderer's normalized uniform values.
    return 0xff000000u |
            (static_cast<std::uint32_t>(std::lround(color[0] * 255.0f)) << 16u) |
            (static_cast<std::uint32_t>(std::lround(color[1] * 255.0f)) << 8u) |
            static_cast<std::uint32_t>(std::lround(color[2] * 255.0f));
}

void TestDirectional(const char *path) {
    std::ifstream input(path);
    Check(bool(input), "Missing directional fixture");
    input >> std::hex;
    std::size_t contexts = 0;
    std::string tag;
    while (input >> tag) {
        Check(tag == "I", "Missing directional inputs");
        std::uint32_t index, visible, words[8], factor, color;
        input >> index >> visible;
        for (auto &word : words) input >> word;
        input >> tag >> factor >> color;
        Check(bool(input) && tag == "O" && index == contexts && visible <= 1u,
              "Malformed directional fixture");
        const std::array<float, 3> base{Float(words[0]), Float(words[1]), Float(words[2])};
        const float target = static_cast<float>(NativeFloat::Multiply(Float(words[6]), Float(words[7])));
        const float actual = NativeVehicleFlareAdvanceIntensity(
                Float(words[4]), target, Float(words[5]), visible != 0u);
        Check(Bits(actual) == factor, "Directional retained intensity differs");
        Check(Packed(NativeDirectionalFlarePackedColor(base, Float(words[3]), actual)) == color,
              "Directional packed draw color differs");
        ++contexts;
    }
    Check(contexts == 16384u, "Incomplete directional coverage");
    std::cout << contexts << " exact native directional draw records\n";
}

void TestPoint(const char *path) {
    std::ifstream input(path);
    Check(bool(input), "Missing point fixture");
    input >> std::hex;
    std::size_t contexts = 0;
    std::string tag;
    while (input >> tag) {
        Check(tag == "I", "Missing point inputs");
        std::uint32_t index, visible, words[23], depth, factor, color;
        input >> index >> visible;
        for (auto &word : words) input >> word;
        input >> tag >> depth >> factor >> color;
        Check(bool(input) && tag == "O" && index == contexts && visible <= 1u,
              "Malformed point fixture");
        const std::array<float, 3> base{Float(words[0]), Float(words[1]), Float(words[2])};
        const float target = static_cast<float>(NativeFloat::Multiply(Float(words[5]), Float(words[6])));
        std::array<float, 12> view;
        for (std::size_t i = 0; i < view.size(); ++i) view[i] = Float(words[8 + i]);
        std::array<float, 3> position;
        for (std::size_t i = 0; i < position.size(); ++i) position[i] = Float(words[20 + i]);
        const float actualDepth = NativePointFlareViewDepth(view, position);
        Check(Bits(actualDepth) == depth, "Unbiased source view depth differs");
        float actual = NativeVehicleFlareAdvanceIntensity(
                Float(words[3]), target, Float(words[4]), visible != 0u);
        if (visible) actual = NativePointFlareDepthIntensity(actual, actualDepth, Float(words[7]));
        Check(Bits(actual) == factor, "Point retained depth-faded intensity differs");
        Check(Packed(NativeVehicleFlarePackedColor(base, actual)) == color,
              "Point packed draw color differs");
        ++contexts;
    }
    Check(contexts == 16384u, "Incomplete point coverage");
    std::cout << contexts << " exact native point draw records\n";
}

void TestBindings(const char *path) {
    std::ifstream input(path);
    Check(bool(input), "Missing renderer source");
    const std::string source((std::istreambuf_iterator<char>(input)), {});
    Check(source.find("directionalFlareParameter_ = directionalState.initialFlareParameter") != std::string::npos &&
            source.find("NativeDirectionalFlarePackedColor(\n                    {sunColor_[0], sunColor_[1], sunColor_[2]},\n                    directionalFlareParameter_,\n                    directionalFlareState_.visibleIntensity)") != std::string::npos,
          "Directional draw bypasses its retained parameter/factor");
    const auto visible = source.find("if (flare.visible && issueVisibility)");
    const auto hidden = source.find("} else {", visible);
    const auto point = source.find("flare.visibleIntensity = NativePointFlareDepthIntensity(", visible);
    Check(visible != std::string::npos && point > visible && point < hidden &&
            source.find("NativeVisualViewPose(sceneFlare ? view : vehicleView),\n                            {worldPosition.x, worldPosition.y, worldPosition.z}", visible) < hidden &&
            source.find("sceneFlare ? farDistance : vehicleFarDistance", point) < hidden,
          "Point depth fade lost its visible branch, unbiased source or camera domain");
}
} // namespace

int main(int argc, char **argv) {
    try {
        Check(argc == 4, "Expected directional/point fixtures and renderer source");
        TestDirectional(argv[1]); TestPoint(argv[2]); TestBindings(argv[3]);
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
