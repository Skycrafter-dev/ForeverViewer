#include "app/viewer/native_world_shader_constants.h"
#include "app/viewer/mood_image_binding.h"
#include "engine/rendering/native_directional_flare.h"
#include "engine/rendering/native_image_filter.h"
#include "engine/rendering/native_weather_time.h"
#include "format/pack/block_info_catalog/decoration_mood_lighting.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace {
using namespace foreverviewer;
void Check(bool value, const std::string &message) {
    if (!value) throw std::runtime_error(message);
}
std::uint32_t Bits(float value) {
    std::uint32_t bits; std::memcpy(&bits, &value, sizeof bits); return bits;
}
struct Reader {
    std::istringstream stream;
    explicit Reader(const std::string &line) : stream(line) { stream >> std::hex; }
    std::uint32_t Word() {
        std::uint32_t word; Check(bool(stream >> word), "Incomplete record"); return word;
    }
    float Float() { const auto word = Word(); float value; std::memcpy(&value, &word, sizeof value); return value; }
    void End() { std::string extra; Check(!(stream >> extra), "Trailing fields"); }
};
void AppendPixel(std::vector<std::uint8_t> &rgba, std::uint32_t bgra) {
    for (const auto shift : {16u, 8u, 0u, 24u}) rgba.push_back(static_cast<std::uint8_t>(bgra >> shift));
}
void TestFlare(const char *path) {
    std::ifstream input(path); Check(bool(input), "Missing flare fixture");
    NativeWorldShaderInputs in;
    std::array<NativeWorldShaderLight::Flare, 3> lights;
    std::uint32_t index = 0, usage = 0;
    float factor = 0;
    std::size_t contexts = 0, changes = 0, direct = 0, loads = 0, words = 0;
    std::string line;
    while (std::getline(input, line)) {
        Check(line.size() > 2, "Invalid record"); Reader reader(line.substr(2));
        if (line[0] == 'W') {
            Check(reader.Word() == changes++, "Weather change sequence");
            const auto phase = reader.Word(), expected = reader.Word();
            Check(Bits(NativeDirectionalFlare::WeatherParameter(phase)) == expected, "Weather write differs");
        } else if (line[0] == 'I') {
            Check(direct == contexts && loads == contexts, "Missing flare outputs");
            index = reader.Word(); Check(index == contexts++, "Flare context sequence");
            const auto count = reader.Word(); usage = reader.Word(); factor = reader.Float();
            Check(count <= lights.size() && usage < 4u, "Invalid light count/usage");
            in.lights.resize(count); in.precedingSamplers = index % 8u;
            for (std::size_t i = 0; i < lights.size(); ++i) {
                for (auto &value : lights[i].baseRgb) value = reader.Float();
                lights[i].parameter = reader.Float();
                if (i < count) { in.lights[i].flare = lights[i]; in.lights[i].rgb = {7, 11, 13}; }
            }
        } else if (line[0] == 'F') {
            Check(contexts == direct + 1u, "Unexpected direct output"); ++direct;
            const auto actual = NativeDirectionalFlare::Color(lights[0].baseRgb, lights[0].parameter, factor);
            for (const float value : actual) { ++words; Check(Bits(value) == reader.Word(), "Flare differs at " + std::to_string(index)); }
        } else {
            Check(line[0] == 'O' && contexts == loads + 1u, "Unexpected constant output"); ++loads;
            NativeAuthoredValueRequest request;
            request.definition = 47; request.name = "LightDirRgbFlare"; request.usage = usage;
            request.bank = NativeAuthoredBuiltinRegistry()[47].bank;
            std::array<NativeAuthoredWords, 2> actual;
            const NativeAuthoredWords sentinel{17, 19, 23, 29}; actual.fill(sentinel);
            Check(NativeWorldShaderConstants(in)(request, actual.data(), 1), "Constant 47 rejected");
            for (const auto value : actual[0]) { ++words; Check(value == reader.Word(), "Constant 47 differs at " + std::to_string(index)); }
            Check(actual[1] == sentinel, "Constant 47 overwrote tail");
            if (usage < in.lights.size()) {
                in.lights[usage].flare.reset(); actual.fill(sentinel);
                Check(!NativeWorldShaderConstants(in)(request, actual.data(), 1) && actual[0] == sentinel &&
                        actual[1] == sentinel, "Missing retained flare input was guessed");
            }
        }
        reader.End();
    }
    Check(contexts == 8192 && changes == 256 && direct == contexts && loads == contexts && words == 57344,
            "Incomplete flare coverage");
    std::cout << words << " exact flare/constant words, " << changes << " original weather writes\n";
}
void TestWeather(const char *path) {
    std::ifstream input(path); Check(bool(input), "Missing weather fixture");
    std::array<std::uint32_t, 11> actual{};
    float retainedParameter = 0;
    std::size_t contexts = 0, outputs = 0, samples = 0, words = 0;
    std::uint32_t index = 0;
    std::string line;
    while (std::getline(input, line)) {
        Check(line.size() > 2, "Invalid weather record"); Reader reader(line.substr(2));
        if (line[0] == 'I') {
            Check(contexts == outputs, "Missing weather output");
            index = reader.Word(); Check(index == contexts++, "Weather context sequence");
            const bool reset = reader.Word() != 0u;
            const float remapped = reader.Float();
            NativeWeatherTime::State time;
            Check(NativeWeatherTime::FromRemapped(remapped, &time), "Weather time rejected");
            DecorationMoodLighting mood; mood.remappedTime = remapped;
            DecorationMoodDirectionalState directional;
            Check(ComputeDecorationMoodDirectionalState(mood, &directional) &&
                    Bits(directional.imageSampleU) == Bits(time.sample), "Mood bypasses native time");
            Check(Bits(directional.initialFlareParameter) ==
                    Bits(NativeDirectionalFlare::WeatherParameter(time.phase)),
                    "Fresh decoration did not initialize the retained flare parameter");
            if (reset) retainedParameter = NativeDirectionalFlare::WeatherParameter(time.phase);
            std::array<std::array<float, 3>, 3> colors;
            for (auto &color : colors) {
                std::vector<std::uint8_t> rgba; AppendPixel(rgba, reader.Word());
                const auto pixel = NativeImageFilter::WrappedBilinearRgba(rgba, 1, 1, time.sample, 0);
                Check(bool(pixel), "Weather sample rejected"); color = NativeWeatherImageRgb(*pixel);
            }
            const auto &base = DecorationMoodDirectionalLightCastsShadows(colors[1], colors[2]) ? colors[1] : colors[2];
            const auto flare = NativeDirectionalFlare::Color(base, retainedParameter);
            actual = {time.timer, time.day, time.phase, Bits(time.sample), Bits(retainedParameter)};
            for (std::size_t i = 0; i < base.size(); ++i) { actual[5 + i] = Bits(base[i]); actual[8 + i] = Bits(flare[i]); }
        } else if (line[0] == 'O') {
            Check(contexts == outputs + 1u, "Unexpected weather output"); ++outputs;
            for (std::size_t i = 0; i < actual.size(); ++i) {
                ++words;
                Check(actual[i] == reader.Word(), "Weather context " + std::to_string(index) + " word " + std::to_string(i));
            }
        } else {
            Check(line[0] == 'P' && reader.Word() == samples++, "Unexpected pixel record");
            const auto width = reader.Word(), height = reader.Word();
            Check(width && height && width <= 8 && height <= 8, "Invalid pixel dimensions");
            const float u = reader.Float(), v = reader.Float();
            std::vector<std::uint8_t> pixels;
            for (std::uint32_t i = 0; i < width * height; ++i) AppendPixel(pixels, reader.Word());
            const auto color = NativeImageFilter::WrappedBilinearRgba(pixels, width, height, u, v);
            Check(bool(color), "Pixel rejected");
            const auto packed = (std::uint32_t((*color)[3]) << 24u) | (std::uint32_t((*color)[0]) << 16u) |
                    (std::uint32_t((*color)[1]) << 8u) | (*color)[2];
            ++words; Check(packed == reader.Word(), "Native image filter differs");
        }
        reader.End();
    }
    Check(contexts == 1024 && outputs == contexts && samples == 1024 && words == 12288, "Incomplete weather coverage");
    std::cout << words << " exact weather/filter words\n";
}
void TestGuardsAndBinding(const char *path) {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    NativeWeatherTime::State time; time.timer = 17;
    Check(!NativeWeatherTime::FromRemapped(nan, &time) && time.timer == 17 &&
            !NativeWeatherTime::FromRemapped(0, nullptr) &&
            !NativeWeatherTime::FromRemapped(std::numeric_limits<float>::max(), &time) && time.timer == 17,
            "Invalid weather input changed output");
    const std::vector<std::uint8_t> pixel(4, 17);
    Check(!NativeImageFilter::WrappedBilinearRgba(pixel, 0, 1, 0, 0) &&
            !NativeImageFilter::WrappedBilinearRgba(pixel, 2, 1, 0, 0) &&
            !NativeImageFilter::WrappedBilinearRgba(pixel, 1, 1, nan, 0) &&
            !NativeImageFilter::WrappedBilinearRgba(pixel, 1, 1, 0x1p32f, 0), "Invalid image input accepted");
    std::ifstream file(path); Check(bool(file), "Missing renderer");
    const std::string source((std::istreambuf_iterator<char>(file)), {});
    Check(source.find("return NativeImageFilter::WrappedBilinearRgba(pixels, width, height, u, v)") != std::string::npos,
            "Renderer bypasses native image filter");
    Check(source.find("NativeDirectionalFlare::Color(\n            direct, directionalState.initialFlareParameter)") != std::string::npos &&
            source.find("cloudLightOccColor_[channel] = cloudFlare[channel]") != std::string::npos &&
            source.find("glUniform3fv(cloudLightOccColorLocation_, 1, cloudLightOccColor_)") != std::string::npos,
            "Cloud color bypasses the initialized native directional light");
}
void TestLifecycle(const char *path) {
    std::ifstream input(path); Check(bool(input), "Missing live lifecycle fixture");
    std::string line;
    std::size_t scenes = 0, cloudConstants = 0;
    while (std::getline(input, line)) {
        const auto split = line.find(' '); Check(split != std::string::npos, "Missing scene name");
        Reader reader(line.substr(split + 1));
        DecorationMoodLighting mood; mood.remappedTime = reader.Float();
        Check(reader.Word() == ~0u, "Live manager did not begin with an invalid weather index");
        NativeWeatherTime::State time;
        Check(NativeWeatherTime::FromRemapped(mood.remappedTime, &time), "Live mood time rejected");
        Check(time.timer == reader.Word() && reader.Word() == 86400000u &&
                time.day == reader.Word() && time.phase == reader.Word() &&
                Bits(time.sample) == reader.Word(), "Live initial weather state differs");
        DecorationMoodDirectionalState directional;
        Check(ComputeDecorationMoodDirectionalState(mood, &directional) &&
                Bits(directional.initialFlareParameter) == reader.Word(), "Live retained flare parameter differs");
        std::array<float, 3> base;
        for (auto &value : base) value = reader.Float();
        const auto observed = reader.Word(); Check(observed <= 1u, "Invalid constant observation flag");
        const auto color = NativeDirectionalFlare::Color(base, directional.initialFlareParameter);
        for (const auto value : color) {
            const auto expected = reader.Word();
            Check(observed ? Bits(value) == expected : expected == 0u, "Live constant-47 RGB differs");
        }
        cloudConstants += observed;
        reader.End(); ++scenes;
    }
    Check(scenes == 7 && cloudConstants == 3, "Incomplete seven-environment lifecycle coverage");
    std::cout << scenes << " exact live RACE weather initializations, " << cloudConstants << " cloud constants\n";
}
} // namespace

int main(int argc, char **argv) {
    try {
        Check(argc == 5, "Expected flare/weather fixtures, renderer and lifecycle fixture");
        TestFlare(argv[1]); TestWeather(argv[2]); TestGuardsAndBinding(argv[3]);
        TestLifecycle(argv[4]);
    } catch (const std::exception &failure) { std::cerr << failure.what() << '\n'; return 1; }
}
