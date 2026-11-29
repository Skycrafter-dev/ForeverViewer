#include "app/viewer/native_world_shader_constants.h"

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
        const auto bits = Word();
        float value;
        std::memcpy(&value, &bits, 4);
        return value;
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
    Fixture fixture;
    auto &in = fixture.inputs;
    fixture.index = reader.Word();
    const auto flags = reader.Word();
    fixture.usage = reader.Word();
    in.alphaReference = reader.Word();
    const auto weight = reader.Word();
    Check(weight <= 255, "Invalid byte weight");
    NativeWorldShaderInputs::Material material;
    material.flags = reader.Word();
    in.rasterSize = std::array<std::uint32_t, 2>{reader.Word(), reader.Word()};
    in.renderTargetSize = std::array<std::uint32_t, 2>{reader.Word(), reader.Word()};
    in.world = reader.Floats<12>();
    in.modelView = reader.Floats<12>();
    in.projection = reader.Floats<16>();
    const auto screen = reader.Floats<16>();
    if (flags & 1u) in.screenProjection = screen;
    in.frustum = reader.Floats<6>();
    in.orthographic = flags & 2u;
    in.keeperFlags = (flags & 4u) ? 0x400000u : 0;
    in.fog.heightScale = reader.Float();
    in.fog.heightTranslation = reader.Float();
    const auto bias = reader.Floats<2>();
    if ((flags & 24u) == 24u) in.shadowBias = bias;
    const auto ao = reader.Floats<3>();
    if (flags & 32u) in.ambientOcclusionMidGray = ao;
    if (flags & 64u) in.subVisualWeight = static_cast<std::uint8_t>(weight);
    in.cameraZ01Custom = reader.Floats<4>();
    in.dayTime = reader.Floats<4>();
    in.localDayTime = reader.Floats<4>();
    in.prelightScaleTranslation = reader.Floats<2>();
    const auto underwater = reader.Float();
    if ((flags & 144u) == 144u) in.underwaterBlend = underwater;
    material.ambient = reader.Floats<3>();
    in.material = material;
    in.lightFromMapCameraToWhite = reader.Floats<4>();
    in.lightFromMapScaleADTranslationDA = reader.Floats<4>();
    for (auto &entry : in.shadows) {
        const auto present = reader.Word();
        NativeWorldShaderInputs::Shadow shadow;
        shadow.flags = reader.Word();
        shadow.cameraProjection = reader.Floats<16>();
        if (present) entry = shadow;
    }
    in.precedingSamplers = (flags & 256u) ? 2 : 0;
    for (unsigned i = 0; i < 6; ++i) {
        NativeWorldShaderSampler sampler;
        const auto bits = reader.Word();
        sampler.uvState = reader.Word();
        NativeWorldShaderSampler::Image source;
        source.width = reader.Word();
        source.height = reader.Word();
        if (bits & 1u) sampler.image = source;
        sampler.bitmapFlags54 = (bits & 2u) ? 0x400u : 0;
        sampler.deviceImageSize = std::array<std::uint32_t, 2>{reader.Word(), reader.Word()};
        const auto xy = reader.Floats<6>();
        const auto matrix = reader.Floats<16>();
        if (bits & 4u) sampler.xy = xy;
        if (bits & 8u) sampler.matrix = matrix;
        in.samplers.push_back(sampler);
    }
    reader.End();
    return fixture;
}

void Rejections() {
    NativeWorldShaderInputs in;
    in.world = in.modelView = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    const NativeAuthoredWords sentinel{1, 2, 3, 4};
    auto reject = [&](unsigned id, unsigned usage = 0) {
        const auto &definition = NativeAuthoredBuiltinRegistry()[id];
        NativeAuthoredValueRequest request;
        request.definition = id;
        request.name = definition.name;
        request.usage = usage;
        std::array<NativeAuthoredWords, 4> output;
        output.fill(sentinel);
        Check(!NativeWorldShaderConstants(in)(request, output.data(), definition.registers), "Undefined state accepted");
        for (const auto &row : output) Check(row == sentinel, "Rejected state modified destination");
    };
    reject(118, 4);
    reject(119, UINT32_MAX);
    for (unsigned id : {149, 150, 154, 155, 158, 159, 160, 161, 162}) reject(id);
    in.samplers.emplace_back();
    for (unsigned id : {158, 159, 160, 161, 162}) reject(id);
    in.samplers[0].deviceImageSize = std::array<std::uint32_t, 2>{0, 100};
    for (unsigned id : {158, 159, 160, 161, 162}) reject(id);
    in.samplers[0].deviceImageSize = std::array<std::uint32_t, 2>{100, 0};
    reject(161);
    in.samplers[0].uvState = 13;
    in.samplers[0].image = NativeWorldShaderSampler::Image{0, 0, 100};
    reject(149);
    in.samplers[0].image = NativeWorldShaderSampler::Image{0, 100, 0};
    reject(150);
    in.precedingSamplers = UINT32_MAX;
    reject(149, 1);
    reject(161, UINT32_MAX);
    in.shadows[0] = NativeWorldShaderInputs::Shadow{0x8000u, {}};
    in.keeperFlags = 0x400000u;
    reject(118);
    in.renderTargetSize = std::array<std::uint32_t, 2>{0, 100};
    reject(119);
    in.renderTargetSize = std::array<std::uint32_t, 2>{100, 0};
    reject(118);
    reject(181);
    reject(205);
    in.rasterSize = std::array<std::uint32_t, 2>{0, 100};
    reject(205);
    in.rasterSize = std::array<std::uint32_t, 2>{100, 0};
    reject(205);
}
} // namespace

int main(int argc, char **argv) {
    try {
        Check(argc == 2, "Expected native fixture path");
        Rejections();
        std::ifstream file(argv[1]);
        Check(bool(file), "Missing fixture");
        const std::set<unsigned> definitions{4,7,9,111,115,118,119,125,126,136,140,149,150,154,155,
                158,159,160,161,162,164,165,170,173,174,181,194,196,205};
        std::set<unsigned> seen;
        Fixture fixture;
        std::unique_ptr<NativeWorldShaderConstants> constants;
        std::size_t contexts = 0, records = 0, words = 0, unresolved = 0, mismatched = 0;
        std::string line;
        while (std::getline(file, line)) {
            if (line.empty() || line[0] == '#') continue;
            Reader reader(line.substr(1));
            if (line[0] == 'I') {
                Check(!contexts || seen == definitions, "Incomplete context");
                seen.clear();
                fixture = Read(reader);
                Check(fixture.index == contexts, "Fixture contexts not consecutive");
                constants = std::make_unique<NativeWorldShaderConstants>(fixture.inputs);
                ++contexts;
                continue;
            }
            Check(line[0] == 'O' && bool(constants), "Unexpected record");
            const auto id = reader.Word(), count = reader.Word();
            Check(definitions.count(id) && seen.insert(id).second, "Invalid or duplicate definition");
            const auto &definition = NativeAuthoredBuiltinRegistry()[id];
            Check(count == definition.registers && count <= 4, "Invalid register count");
            std::array<NativeAuthoredWords, 4> expected{}, actual{};
            for (std::size_t row = 0; row < count; ++row) for (auto &word : expected[row]) word = reader.Word();
            reader.End();
            ++records;
            NativeAuthoredValueRequest request;
            request.definition = id;
            request.name = definition.name;
            request.usage = fixture.usage;
            if (!(*constants)(request, actual.data(), count)) { ++unresolved; continue; }
            for (std::size_t row = 0; row < count; ++row) for (std::size_t column = 0; column < 4; ++column) {
                ++words;
                if (actual[row][column] != expected[row][column]) {
                    if (mismatched < 3) std::cerr << "Context " << fixture.index << ' ' << definition.name << " [" << row << "]["
                            << column << "] actual " << std::hex << actual[row][column] << " native " << expected[row][column] << std::dec << '\n';
                    ++mismatched;
                }
            }
            NativeAuthoredBindings bindings;
            bindings.loads[2].push_back({true, id, 9, fixture.usage, false});
            bindings.floatRegisterEnd = 9 + count;
            std::string error;
            const auto resolved = ResolveNativeAuthoredRegisters(bindings, std::cref(*constants), &error);
            Check(bool(resolved), error);
            for (std::size_t row = 0; row < count; ++row)
                Check(resolved->floating[9 + row] == actual[row], "Binding transport changed bits");
        }
        Check(contexts == 512 && seen == definitions && records == contexts * definitions.size(), "Incomplete corpus");
        std::cout << contexts << " contexts; " << records << " records; " << words << " words; "
                  << unresolved << " unresolved; " << mismatched << " bit differences\n";
        Check(!unresolved && !mismatched, "Native runtime input mismatch");
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
