#include "app/viewer/native_world_shader_constants.h"
#include "app/viewer/native_cloud_light_occ.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>

namespace {
using namespace foreverviewer;
void Check(bool value, const std::string &message) {
    if (!value) throw std::runtime_error(message);
}
struct Reader {
    std::istringstream stream;
    explicit Reader(const std::string &line) : stream(line) { stream >> std::hex; }
    std::uint32_t Word() {
        std::uint32_t value;
        Check(bool(stream >> value), "Incomplete fixture record");
        return value;
    }
    float Float() {
        const auto bits = Word(); float value;
        std::memcpy(&value, &bits, sizeof value); return value;
    }
    template<std::size_t N> std::array<float, N> Floats() {
        std::array<float, N> values;
        for (auto &value : values) value = Float();
        return values;
    }
    void End() { std::string extra; Check(!(stream >> extra), "Trailing fixture fields"); }
};
struct Fixture {
    NativeWorldShaderInputs inputs;
    std::uint32_t index = 0, usage = 0;
};
Fixture Read(Reader &reader) {
    Fixture fixture; auto &in = fixture.inputs;
    fixture.index = reader.Word(); const auto flags = reader.Word();
    fixture.usage = reader.Word(); in.precedingSamplers = reader.Word();
    in.rasterization.texCoordCount = reader.Word(); in.rasterization.declarationType = reader.Word();
    in.world = reader.Floats<12>(); in.modelView = reader.Floats<12>();
    const auto raster = reader.Floats<12>();
    if (flags & 16u) in.rasterization.texCoordToRaster = raster;
    NativeWorldShaderInputs::WaterPlane water;
    water.position = reader.Floats<3>(); water.normal = reader.Floats<3>(); water.fraction = reader.Float();
    if (flags & 1u) in.activeWaterPlane = water;
    NativeWorldShaderInputs::WaterDepth depth;
    depth.maximum = reader.Float(); depth.offset = reader.Float();
    depth.bitmapKind = (flags & 4u) ? 4u : 0u; depth.renderKind = (flags & 8u) ? 2u : 11u;
    if (flags & 2u) in.waterDepth = depth;
    for (unsigned i = 0; i < 6; ++i) {
        NativeWorldShaderSampler sampler;
        sampler.bitmapFlags = reader.Word() << 8u;
        NativeWorldShaderSampler::LightOcclusion light;
        light.renderKind = reader.Word(); light.projection = reader.Floats<16>();
        sampler.lightOcclusion = light; in.samplers.push_back(sampler);
    }
    reader.End(); return fixture;
}
}

int main(int argc, char **argv) {
    try {
        Check(argc == 2, "Expected native projection fixture");
        std::ifstream file(argv[1]); Check(bool(file), "Missing native projection fixture");
        Fixture fixture;
        std::size_t contexts = 0, producers = 0, loads = 0, words = 0, rejected = 0;
        std::set<unsigned> definitions;
        std::string line;
        while (std::getline(file, line)) {
            Check(line.size() > 2, "Invalid fixture line"); Reader reader(line.substr(2));
            if (line[0] == 'I') { fixture = Read(reader); ++contexts; continue; }
            if (line[0] == 'P') {
                Check(contexts > 0, "Producer without context");
                NativeCloudLightOcc::Camera camera;
                camera.view = fixture.inputs.modelView;
                camera.projection = fixture.inputs.samplers[0].lightOcclusion->projection;
                const auto actual = NativeCloudLightOcc::WorldProjection(camera);
                for (const auto value : actual) {
                    std::uint32_t bits; std::memcpy(&bits, &value, sizeof bits);
                    Check(bits == reader.Word(), "Original cached projection differs in context " +
                            std::to_string(fixture.index));
                }
                reader.End(); ++producers; continue;
            }
            Check(line[0] == 'O' && contexts, "Output without context");
            const auto id = reader.Word(), count = reader.Word(), valid = reader.Word();
            Check(id < NativeAuthoredBuiltinRegistry().size() && count <= 4, "Invalid definition");
            const auto &definition = NativeAuthoredBuiltinRegistry()[id];
            Check(count == definition.registers, "Wrong native register count");
            NativeAuthoredValueRequest request;
            request.definition = id; request.name = definition.name; request.bank = definition.bank;
            request.usage = fixture.usage;
            std::array<NativeAuthoredWords, 4> expected{}, output;
            const NativeAuthoredWords sentinel{0x31415926u,0x53589793u,0x23846264u,0x33832795u};
            output.fill(sentinel);
            for (unsigned i = 0; i < count; ++i) for (auto &word : expected[i]) word = reader.Word();
            reader.End();
            const bool written = NativeWorldShaderConstants(fixture.inputs)(request, output.data(), count);
            const auto label = "context " + std::to_string(fixture.index) + " definition " + std::to_string(id);
            Check(written == bool(valid), label + " availability differs");
            if (valid) {
                for (unsigned i = 0; i < count; ++i) for (unsigned j = 0; j < 4; ++j)
                    Check(output[i][j] == expected[i][j], label + " word " + std::to_string(i*4+j) +
                            " expected " + std::to_string(expected[i][j]) + " got " + std::to_string(output[i][j]));
                words += count * 4;
            } else {
                ++rejected;
                for (const auto &row : output) Check(row == sentinel, label + " wrote undefined native state");
            }
            for (unsigned i = count; i < output.size(); ++i) Check(output[i] == sentinel, label + " overwrote tail");
            ++loads; definitions.insert(id);
        }
        Check(contexts == 1024 && producers == contexts && loads == 5120 && words == 27216 && rejected == 804 &&
                definitions == std::set<unsigned>{32,40,41,42,179}, "Incomplete projection fixture coverage");
        std::cout << contexts << " contexts, " << words << " exact original projection/water words, "
                  << producers * 16 << " cached projection words, "
                  << rejected << " explicit undefined-state rejections\n";
    } catch (const std::exception &failure) { std::cerr << failure.what() << '\n'; return 1; }
}
