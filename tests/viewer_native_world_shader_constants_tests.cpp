#include "app/viewer/native_world_shader_constants.h"
#include "app/viewer/native_world_specular.h"

#include <algorithm>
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
        std::uint32_t result;
        Check(bool(stream >> result), "Incomplete input record");
        return result;
    }
    float Float() {
        const auto word = Word();
        float result;
        std::memcpy(&result, &word, sizeof result);
        return result;
    }
    template<std::size_t N> std::array<float, N> Floats() {
        std::array<float, N> result;
        for (auto &value : result) value = Float();
        return result;
    }
    void End() { std::string extra; Check(!(stream >> extra), "Trailing record fields"); }
};

struct Fixture {
    NativeWorldShaderInputs inputs;
    std::uint32_t index = 0, usage = 0;
};

Fixture ReadInputs(Reader &reader) {
    Fixture fixture;
    auto &in = fixture.inputs;
    fixture.index = reader.Word();
    Check(reader.Word() == fixture.index, "Input record index mismatch");
    fixture.usage = reader.Word();
    const auto lights = reader.Word(), flags = reader.Word();
    NativeWorldShaderSampler sampler;
    sampler.uvState = reader.Word();
    sampler.flags = reader.Word();
    sampler.bitmapFlags = reader.Word();
    sampler.bitmapFlags54 = reader.Word();
    sampler.image = NativeWorldShaderSampler::Image{reader.Word(), reader.Word(), reader.Word()};
    NativeWorldShaderInputs::Material material;
    material.flags = reader.Word();
    NativeWorldShaderInputs::Mip mip;
    mip.level = reader.Word();
    in.fog.mode = reader.Word();
    in.fog.enabled = in.fog.mode != 0;
    const auto projectionFlags = reader.Word();
    in.world = reader.Floats<12>();
    const auto camera = reader.Floats<12>();
    in.modelView = NativeVisualTransform::Compose(in.world, camera);
    in.projection = reader.Floats<16>();
    in.eye = reader.Floats<3>();
    in.frustum = reader.Floats<6>();
    in.orthographic = flags & 512u;
    in.viewportFlags = (flags & 128u) ? 2u : 0u;
    if (flags & 256u) sampler.image.reset();
    in.ambient = reader.Floats<4>();
    in.time = reader.Floats<3>();
    const auto materialValues = reader.Floats<21>();
    std::copy_n(materialValues.begin() + 3, 4, material.diffuse.begin());
    std::copy_n(materialValues.begin() + 11, 3, material.emissive.begin());
    in.material = material;
    const auto center = reader.Floats<3>(), halfExtent = reader.Floats<3>();
    if (flags & 1u) in.bounds = NativeWorldShaderInputs::Bounds{center, halfExtent};
    in.cloudsMin = reader.Floats<4>();
    in.cloudsMax = reader.Floats<4>();
    in.cloudsOpacityStart = reader.Float();
    if (flags & 1024u) in.activeWaterHeight = in.cloudsOpacityStart;
    in.prelightScale = reader.Floats<4>();
    in.turboRoulette = reader.Floats<4>();
    std::array<NativeWorldShaderLight, 4> directional;
    for (auto &light : directional) light.world = reader.Floats<12>();
    for (auto &light : directional) light.rgb = reader.Floats<3>();
    for (auto &light : directional) light.doubleSidedRgb = reader.Floats<3>();
    Check(lights <= directional.size(), "Too many fixture lights");
    in.lights.assign(directional.begin(), directional.begin() + lights);
    const auto bitmapProjection = reader.Floats<16>();
    const auto xy = reader.Floats<6>();
    in.worldToClouds = reader.Floats<12>();
    const auto lightGen = reader.Floats<8>();
    if (flags & 4u) in.lightGen = lightGen;
    const auto farDepths = reader.Floats<4>();
    mip.farDepths.assign(farDepths.begin(), farDepths.end());
    mip.depth = reader.Float();
    if ((flags & 3u) == 3u) in.mip = mip;
    in.fog.density = reader.Float();
    in.fog.end = reader.Float();
    in.fog.inverseSpan = reader.Float();
    if (projectionFlags & 8u) in.screenProjection = bitmapProjection;
    if (flags & 8u) sampler.xy = xy;
    if (flags & 16u) {
        sampler.bitmapFlags = (sampler.bitmapFlags & ~0xff00u) | 0x400u;
        sampler.plane.emplace();
        sampler.plane->flags = (flags & 2u) | ((flags & 32u) ? 8u : 0u);
        sampler.plane->camera = camera;
        sampler.plane->frustum = in.frustum;
        sampler.plane->projection = bitmapProjection;
        std::copy_n(bitmapProjection.begin(), 9, sampler.plane->directionProjection.begin());
        if (flags & 2048u) {
            sampler.plane->kind = 8;
            sampler.plane->isWater = false;
            std::copy_n(in.worldToClouds.begin(), 9, sampler.plane->environmentProjection.begin());
            std::copy_n(in.worldToClouds.begin() + 2, 7, sampler.plane->directionProjection.begin());
        }
    }
    in.rebaseTerrain = flags & 1u;
    in.precedingSamplers = (flags & 4096u) ? 2u : 0u;
    in.samplers.assign(in.precedingSamplers + 4, sampler);
    if (fixture.index >= 1408) for (std::size_t i = 0; i < in.samplers.size(); ++i)
        in.samplers[i].uvState += static_cast<std::uint32_t>(i);
    reader.End();
    return fixture;
}

void Controls() {
    NativeWorldShaderInputs inputs;
    inputs.world = inputs.modelView = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    NativeAuthoredValueRequest request;
    request.name = "LightAmbient";
    const NativeAuthoredWords sentinel{0x12345678u, 0xabcdef01u, 0x87654321u, 0x11111111u};
    const auto reject = [&] {
        std::array<NativeAuthoredWords, 4> output;
        output.fill(sentinel);
        Check(!NativeWorldShaderConstants(inputs)(request, output.data(),
                request.name == "VPositionToTexCoord" ? 2u : 1u), "Undefined input accepted");
        for (const auto &row : output) Check(row == sentinel, "Failed resolution modified destination");
    };
    request.bank = AuthoredConstantBank::Integer;
    reject();
    request.bank = AuthoredConstantBank::Float;
    request.definition = 0;
    reject();
    request.definition = 1000;
    reject();
    request.definition = UINT32_MAX;
    request.sampler = "UnresolvedLateName";
    reject();
    request.sampler = {};
    NativeAuthoredParameter custom;
    request.parameter = &custom;
    reject();
    request.parameter = nullptr;
    request.name = "NotABuiltin";
    reject();
    request.name = "LightBallPos";
    reject();
    request.name = "VisualToFogTnL";
    inputs.fog.enabled = true;
    reject();
    request.name = "MaterialDiffuseRGBA";
    reject();
    request.name = "TransTreeMip";
    inputs.mip.emplace();
    reject();
    request.name = "TreeMip_MinMaxZ";
    reject();
    request.name = "VPositionToTexCoord";
    reject();
    inputs.samplers.emplace_back();
    inputs.samplers[0].uvState = 16;
    reject();
    inputs.samplers[0].image = NativeWorldShaderSampler::Image{2, 0, 1};
    reject();
    inputs.samplers[0].uvState = 0;
    inputs.precedingSamplers = UINT32_MAX;
    reject();
    inputs.precedingSamplers = 0;
    request.usage = UINT32_MAX;
    reject();
    request.usage = 0;
    inputs.samplers[0].uvState = 21;
    inputs.samplers[0].bitmapFlags = 0x400;
    reject();
    request.name = "WorldPz01PlaneReflec";
    std::array<NativeAuthoredWords, 4> invalidPlane;
    invalidPlane.fill(sentinel);
    Check(!NativeWorldShaderConstants(inputs)(request, invalidPlane.data(), 3) && invalidPlane[0] == sentinel,
          "Missing render-plane payload was approximated");
    request.name = "VPositionToTexCoord";
    std::array<NativeAuthoredWords, 4> output;
    output.fill(sentinel);
    Check(!NativeWorldShaderConstants(inputs)(request, output.data(), 1) && output[0] == sentinel,
          "Wrong register count accepted");
    Check(!NativeWorldShaderConstants(inputs)(request, nullptr, 2), "Null output accepted");
}

void Specular(const Fixture &fixture, std::uint32_t id, const std::array<NativeAuthoredWords, 4> &expected) {
    if (id != 35 && id != 51 && id != 55) return;
    const auto &in = fixture.inputs;
    if (fixture.usage >= in.lights.size()) return;
    glm::mat4 model(1);
    glm::mat3 light(1);
    for (int row = 0; row < 3; ++row) {
        model[3][row] = in.world[9 + row];
        for (int column = 0; column < 3; ++column) {
            model[column][row] = in.world[row * 3 + column];
            light[column][row] = in.lights[fixture.usage].world[row * 3 + column];
        }
    }
    const auto result = MakeNativeWorldSpecularContext(model, {in.eye[0], in.eye[1], in.eye[2]}, light);
    for (int row = 0; row < 3; ++row) {
        if (id == 55) {
            for (int column = 0; column < 3; ++column)
                Check(!std::memcmp(&result.visualToLight[column][row], &expected[row][column], sizeof(float)),
                      "Live specular matrix differs from original loader");
        } else {
            const float value = id == 35 ? result.eyeInVisual[row] : result.lightDirectionInVisual[row];
            Check(!std::memcmp(&value, &expected[0][row], sizeof(float)),
                  "Live specular vector differs from original loader");
        }
    }
}
} // namespace

int main(int argc, char **argv) {
    try {
        Check(argc == 2, "Expected native fixture path");
        Controls();
        std::ifstream file(argv[1]);
        Check(bool(file), "Missing native fixture");
        Fixture fixture;
        std::unique_ptr<NativeWorldShaderConstants> constants;
        std::string line;
        std::size_t contexts = 0, records = 0, words = 0;
        const std::set<std::uint32_t> definitions{0,5,25,28,35,36,39,43,46,48,51,53,55,112,137,
                152,153,156,171,172,175,176,177,182,184,187,189,200};
        std::set<std::uint32_t> seen;
        while (std::getline(file, line)) {
            if (line.empty() || line[0] == '#') continue;
            Reader reader(line.substr(1));
            if (line[0] == 'I') {
                Check(!contexts || seen == definitions, "Incomplete per-context constant set");
                seen.clear();
                fixture = ReadInputs(reader);
                constants = std::make_unique<NativeWorldShaderConstants>(fixture.inputs);
                ++contexts;
                continue;
            }
            Check(line[0] == 'O' && bool(constants), "Unexpected fixture record");
            const auto id = reader.Word(), count = reader.Word();
            Check(seen.insert(id).second, "Duplicate constant record");
            Check(id < NativeAuthoredBuiltinRegistry().size() && count <= 4, "Invalid native output");
            const auto &definition = NativeAuthoredBuiltinRegistry()[id];
            std::array<NativeAuthoredWords, 4> output{}, expected{};
            for (std::size_t row = 0; row < count; ++row)
                for (auto &word : expected[row]) word = reader.Word();
            reader.End();
            Specular(fixture, id, expected);
            NativeAuthoredValueRequest request;
            request.name = definition.name;
            request.usage = fixture.usage;
            Check((*constants)(request, output.data(), count), "Unresolved " + std::string(request.name));
            for (std::size_t row = 0; row < count; ++row) for (std::size_t column = 0; column < 4; ++column) {
                if (output[row][column] != expected[row][column]) {
                    std::ostringstream error;
                    error << "Context " << fixture.index << " " << definition.name << " [" << row << "][" << column
                          << "] actual " << std::hex << output[row][column] << " native " << expected[row][column];
                    throw std::runtime_error(error.str());
                }
                ++words;
            }
            NativeAuthoredBindings bindings;
            bindings.loads[2].push_back({true, id, 7, fixture.usage, false});
            bindings.floatRegisterEnd = 7 + count;
            std::string error;
            const auto resolved = ResolveNativeAuthoredRegisters(bindings, std::cref(*constants), &error);
            Check(bool(resolved), error);
            for (std::size_t row = 0; row < count; ++row)
                Check(resolved->floating[7 + row] == expected[row], "Binding resolver changed native values");
            ++records;
        }
        Check(contexts >= 1858 && seen == definitions && records == contexts * definitions.size(),
              "Incomplete native fixture corpus");
        std::cout << contexts << " native draw contexts; " << records << " constants; " << words
                  << " bit-exact words and binding transport checks\n";
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
