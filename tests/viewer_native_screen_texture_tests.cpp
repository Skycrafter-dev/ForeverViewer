#include "app/viewer/native_screen_texture.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
using Input = std::array<std::uint32_t, 33>;
using Output = std::array<std::uint32_t, 13>;
unsigned cases = 0, checks = 0, mismatches = 0;
void Check(bool value, const char *label) {
    ++checks;
    if (!value && ++mismatches <= 5) std::cerr << label << " at case " << cases << '\n';
}
void Verify(const Input &input, const Output &expected) {
    NativeVisualTransform::Matrix projection{};
    std::memcpy(projection.data(), input.data() + 11, sizeof projection);
    std::optional<std::array<float, 6>> xy;
    if (input[7]) { xy.emplace(); std::memcpy(xy->data(), input.data() + 27, sizeof *xy); }
    const auto flags = input[8]
            ? foreverviewer::NativeBitmapOrigin(input[3], input[9] != 0) : input[3];
    const auto rows = foreverviewer::NativeScreenTextureProjection(
            projection, input[5], input[6], input[4], flags, xy);
    Output actual{};
    const unsigned count = input[0] == 153 || input[0] == 157 ? 12 : 8;
    std::memcpy(actual.data(), rows.data(), count * sizeof(float));
    for (unsigned word = 0; word < count; ++word)
        Check(actual[word] == expected[word], "Original native uploaded word");
    Check(flags == expected[12], "Original native origin flags");
    ++cases;
}
void Route(const char *path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("Cannot read renderer");
    const std::string source{std::istreambuf_iterator<char>(input), {}};
    for (const char *token : {"NativeScreenTextureProjection(visualProjection,",
            "NativeBitmapOrigin(bitmap.archivedFlags54.value_or(0u), true)",
            "bitmap.fileGenIntegerParameters[0], bitmap.fileGenIntegerParameters[1]",
            "bitmap.textureCoordinateTransform", "NativeShaderUvGenerateMode(*bitmap.generatedUv) != 16u",
            "glUniform4fv(waterScreenProjectionLocation_, 3, rows[0].data());",
            "vWaterBumpCoordinates = screen.xyzz;", "vec3 positionToEye = vWaterEyeVector;",
            "uWaterReflectionTexture, vWaterBumpCoordinates)",
            "capture->target->nativeColor : capture->target->color",
            "materialWaterCaptures[instance.materialIndex]",
            "for (auto &capture : waterCaptures)",
            "if (!admission.skip) drawWaterCapture(capture,",
            "NativeWaterGeometry::AdmitCapture(static_cast<std::uint32_t>(stencilBits)",
            "GL_FRAMEBUFFER_ATTACHMENT_STENCIL_SIZE, &stencilBits)",
            "waterZone.position[1], waterZone.geometryPlanes)"})
        Check(source.find(token) != std::string::npos, "Screen projection or capture route missing");
    Check(source.find("uWaterReflectionViewProjection") == std::string::npos,
            "Captured-camera fragment projection still present");
}
} // namespace

int main(int argc, char **argv) {
    try {
        if (argc == 4 && std::string(argv[1]) == "--bulk") {
            std::ifstream input(argv[2], std::ios::binary), native(argv[3], std::ios::binary);
            if (!input || !native) throw std::runtime_error("Cannot read bulk corpus");
            Input row{}; Output expected{};
            while (input.read(reinterpret_cast<char *>(row.data()), sizeof row)) {
                if (!native.read(reinterpret_cast<char *>(expected.data()), sizeof expected))
                    throw std::runtime_error("Truncated native output");
                Verify(row, expected);
            }
            if (!input.eof() || input.gcount() || native.peek() != EOF)
                throw std::runtime_error("Invalid bulk length");
        } else {
            if (argc != 3) return 2;
            std::ifstream input(argv[1]);
            if (!input) throw std::runtime_error("Cannot read fixture");
            for (std::string line; std::getline(input, line);) {
                if (line.empty() || line.front() == '#') continue;
                std::istringstream words(line); words >> std::hex;
                Input row{}; Output expected{};
                for (auto &word : row) if (!(words >> word)) throw std::runtime_error("Truncated fixture input");
                for (auto &word : expected) if (!(words >> word)) throw std::runtime_error("Truncated fixture output");
                std::string extra;
                if (words >> extra) throw std::runtime_error("Extra fixture word");
                Verify(row, expected);
            }
            Check(cases == 128, "Fixture count");
            Route(argv[2]);
        }
        std::cout << "Native screen texture: " << cases << " cases, " << checks << " checks, "
                  << mismatches << " mismatches\n";
        return mismatches ? 1 : 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
