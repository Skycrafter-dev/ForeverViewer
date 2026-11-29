#include "app/viewer/native_water_camera.h"
#include "engine/rendering/native_water_geometry.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
std::vector<std::uint32_t> Words(const std::string &line) {
    std::istringstream stream(line); std::vector<std::uint32_t> result;
    std::uint32_t value = 0;
    while (stream >> std::hex >> value) result.push_back(value);
    Check(stream.eof(), "malformed native record"); return result;
}
float Float(std::uint32_t value) { float result; std::memcpy(&result, &value, 4); return result; }
std::uint32_t Word(float value) { std::uint32_t result; std::memcpy(&result, &value, 4); return result; }
}

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    try {
        using namespace NativeWaterGeometry;
        unsigned dispatches = 0, states = 0;
        for (unsigned corpus = 0; corpus < 2; ++corpus) {
            std::ifstream input(argv[corpus + 1]); Check(bool(input), "missing native plane corpus");
            std::string line;
            while (std::getline(input, line)) {
                if (line.empty() || line[0] == '#') continue;
                const auto words = Words(line);
                if (corpus == 0) {
                    Check(words.size() >= 8 && words[4] <= 4, "truncated native dispatch");
                    std::vector<Plane> planes{{0,1,0,-28},{0,1,0,-35},{0,1,0,-42},{0,1,0,-49}};
                    planes.resize(words[4]);
                    const auto admission = AdmitCapture(words[1], words[0], false, true, true,
                            words[2] != 0, {0,Float(words[5]),0}, 28, planes);
                    const auto passes = CapturePasses(admission, words[3] != 0);
                    Check(words[6] == !admission.skip && passes.size() == words[7], "native dispatch admission/count");
                    Check(words.size() == 8 + 3 * passes.size(), "native dispatch extent");
                    for (std::size_t index = 0; index < passes.size(); ++index) {
                        const auto &pass = passes[index];
                        const auto plane = pass.stencil == 0u || pass.stencil == UINT32_MAX ? UINT32_MAX : pass.stencil - 1u;
                        Check(words[8 + 3*index] == plane && words[9 + 3*index] == pass.stencil &&
                                words[10 + 3*index] == pass.lastPlane, "native plane order/reference/final pass");
                    }
                    ++dispatches;
                } else {
                    Check(words.size() == 33, "native plane state extent");
                    const auto flags = words[0], water = words[1], stencilBits = words[2], reference = words[3];
                    const auto clear = (flags & 0x10u) ? (stencilBits ? 7u : 3u) : 1u;
                    Check(words[4] == CaptureClearMask(clear, reference), "native per-plane clear mask");
                    Check(words[5] == 0x00245086u && words[6] == 0x3f800000u && words[7] == 0u, "native clear payload");
                    Check(words[8] == (reference != 0u && (water & 4u) != 0u), "native mask must omit user clip planes");
                    Check(words[9] == (reference == 0u) && words[10] == (reference == 0u), "native mask shader selection");
                    constexpr std::uint32_t Unset = UINT32_MAX;
                    std::array<std::uint32_t, 10> expected{{Unset,Unset,Unset,Unset,Unset,Unset,Unset,Unset,Unset,Unset}};
                    if (reference != UINT32_MAX) {
                        expected[1] = expected[2] = expected[3] = expected[4] = 1u;
                        expected[6] = reference == 0u ? 8u : 3u;
                        expected[9] = reference == 0u ? 0u : 15u;
                        if (reference == 0u) expected[5] = 3u;
                        else expected[7] = reference;
                    }
                    for (unsigned index = 0; index < expected.size(); ++index)
                        Check(words[11 + index] == expected[index], "native stencil state write");
                    const NativeCameraView::Pose pose{{1,0,0,0,1,0,0,0,1,264,44.75f,349}};
                    const Plane plane{{0,1,0,-35}};
                    const auto camera = foreverviewer::BuildNativeWaterCamera(pose,
                            reference != 0u && (water & 2u) != 0u ? &plane : nullptr);
                    for (unsigned index = 0; index < camera.world.size(); ++index)
                        Check(Word(camera.world[index]) == words[21 + index], "native plane camera pose");
                    ++states;
                }
            }
        }
        std::ifstream rectangles(argv[3]); Check(bool(rectangles), "missing native rectangle corpus");
        unsigned rectangleCount = 0; std::string line;
        while (std::getline(rectangles, line)) {
            if (line.empty() || line[0] == '#') continue;
            const auto words = Words(line); Check(words.size() == 6, "native rectangle extent");
            const auto rectangle = CaptureFullRect(words[0], words[1]);
            for (unsigned index = 0; index < 4; ++index)
                Check(Word(rectangle[index]) == words[index + 2], "native full rectangle");
            ++rectangleCount;
        }
        Check(dispatches == 1920 && states == 128 && rectangleCount == 256, "incomplete native plane corpora");
        std::cout << "1920 original dispatches, 128 planar states/poses and 256 rectangles: exact\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
