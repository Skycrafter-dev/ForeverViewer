#include "app/viewer/native_water_coordinates.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
using Input = std::array<std::uint32_t, 33>;
using Output = std::array<std::uint32_t, 68>;
unsigned cases = 0, checks = 0, mismatches = 0;
void Check(bool value, const char *label) {
    ++checks;
    if (!value && ++mismatches <= 5) std::cerr << label << " at case " << cases << '\n';
}
void Word(float value, std::uint32_t expected, const char *label) {
    std::uint32_t actual; std::memcpy(&actual, &value, 4);
    Check(actual == expected, label);
}
void Verify(const Input &raw, const Output &expected) {
    std::array<float, 33> values{};
    std::memcpy(values.data(), raw.data(), sizeof raw);
    NativeCameraView::Pose pose{};
    NativeFrustumMath::Values rendered{}, retained{};
    std::array<float, 4> plane{};
    std::copy_n(values.data() + 3, 12, pose.data());
    std::copy_n(values.data() + 16, 6, rendered.data());
    std::copy_n(values.data() + 23, 6, retained.data());
    std::copy_n(values.data() + 29, 4, plane.data());
    const auto frustum = foreverviewer::NativeWaterCaptureFrustum(
            rendered, retained, pose, raw[0], values[1], values[2]);
    const auto camera = foreverviewer::BuildNativeWaterCamera(pose, raw[0] & 2u ? &plane : nullptr);
    const auto combined = NativeVisualTransform::Project(camera.view,
            NativeFrustumMath::Projection(false, frustum, true));
    const auto rows = foreverviewer::NativeWaterDirectionProjection(camera, frustum, raw[0]);
    const auto projective = foreverviewer::NativeWaterDirectionProjection(camera, frustum, raw[0] | 8u);
    for (unsigned word = 0; word < 12; ++word) Word(camera.world[word], expected[word], "World pose");
    Check(expected[12] == 0u, "Perspective flag");
    for (unsigned word = 0; word < 6; ++word) Word(frustum[word], expected[13 + word], "Frustum");
    for (unsigned word = 0; word < 16; ++word) Word(combined[word], expected[19 + word], "Combined matrix");
    for (unsigned row = 0; row < 3; ++row)
        for (unsigned column = 0; column < 3; ++column)
            Word(projective[row * 4 + column], expected[35 + row * 3 + column], "Stored projective row");
    for (unsigned word = 0; word < 12; ++word) {
        Word(rows[word], expected[44 + word], "Reflection getter");
        Word(rows[word], expected[56 + word], "Refraction getter");
    }
    ++cases;
}
void Route(const char *path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("Cannot read renderer");
    const std::string source{std::istreambuf_iterator<char>(file), {}};
    for (const char *token : {"NativeWaterCaptureFrustum(cameraFrustum, cameraFrustum, mainCameraLocation,",
            "NativeWaterDirectionProjection(", "uniform vec4 uWaterReflectionProjection[3];",
            "uniform vec4 uWaterRefractionProjection[3];",
            "glUniform4fv(slot == 0u ? waterReflectionProjectionLocation_ : waterRefractionProjectionLocation_",
            "3, capture->coordinates.data())", "CopyNativeWaterTextureRows(target.framebuffer,",
            "capture->target->nativeColor : capture->target->color",
            "nativeWaterProjection(flatReflection, uWaterReflectionProjection)",
            "nativeWaterProjection(reflectionDirection, uWaterReflectionProjection)",
            "nativeWaterProjection(refractionDirection, uWaterRefractionProjection)"})
        Check(source.find(token) != std::string::npos, "Water coordinate route missing");
    Check(source.find("waterReflectionDirectionProjection") == std::string::npos,
            "Generic direction matrix still used");
    Check(source.find("flatCoordinate.w * 0.5 + 0.5") == std::string::npos,
            "Per-fragment texture bias still used");
}
} // namespace

int main(int argc, char **argv) {
    try {
        if (argc == 4 && std::string(argv[1]) == "--bulk") {
            std::ifstream input(argv[2], std::ios::binary), reference(argv[3], std::ios::binary);
            if (!input || !reference) throw std::runtime_error("Cannot read bulk corpus");
            Input raw{}; Output expected{};
            while (input.read(reinterpret_cast<char *>(raw.data()), sizeof raw)) {
                if (!reference.read(reinterpret_cast<char *>(expected.data()), sizeof expected))
                    throw std::runtime_error("Truncated native output");
                Verify(raw, expected);
            }
            if (!input.eof() || input.gcount() || reference.peek() != EOF)
                throw std::runtime_error("Invalid bulk corpus length");
        } else {
            if (argc != 3) return 2;
            std::ifstream input(argv[1]);
            if (!input) throw std::runtime_error("Cannot read fixture");
            for (std::string line; std::getline(input, line);) {
                if (line.empty() || line.front() == '#') continue;
                std::istringstream words(line); words >> std::hex;
                Input raw{}; Output expected{};
                for (auto &word : raw) if (!(words >> word)) throw std::runtime_error("Truncated input fixture");
                for (auto &word : expected) if (!(words >> word)) throw std::runtime_error("Truncated native fixture");
                std::string extra;
                if (words >> extra) throw std::runtime_error("Extra fixture data");
                Verify(raw, expected);
            }
            Check(cases == 128, "Fixture count");
            Route(argv[2]);
        }
        std::cout << "Native water coordinates: " << cases << " cases, " << checks << " checks, "
                  << mismatches << " mismatches\n";
        return mismatches ? 1 : 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
