#include "app/viewer/native_world_fixed_state.h"
#include "app/viewer/native_world_shader_constants.h"

#include <cstring>
#include <fstream>
#include <iostream>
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
    std::uint32_t Word() { std::uint32_t v; Check(bool(stream >> v), "Incomplete record"); return v; }
    float Float() { const auto v = Word(); float result; std::memcpy(&result, &v, 4); return result; }
    template<std::size_t N> std::array<float, N> Floats() {
        std::array<float, N> result;
        for (auto &v : result) v = Float();
        return result;
    }
    NativeWorldShaderFog Fog() {
        NativeWorldShaderFog fog;
        fog.enabled = Word(); fog.mode = Word();
        fog.start = Float(); fog.end = Float(); fog.exponent = Float();
        fog.heightStart = Float(); fog.heightEnd = Float();
        fog.heightMultiplierStart = Float(); fog.heightMultiplierEnd = Float();
        fog.outputStart = Float(); fog.outputEnd = Float();
        return fog;
    }
    void End() { std::string extra; Check(!(stream >> extra), "Trailing fields"); }
};
NativeAuthoredValueRequest Request(std::size_t index) {
    const auto &entry = NativeAuthoredBuiltinRegistry()[index];
    NativeAuthoredValueRequest request;
    request.name = entry.name; request.bank = entry.bank; request.definition = index;
    return request;
}
std::array<std::uint32_t, 11> FogWords(const NativeWorldShaderFog &fog) {
    std::array<std::uint32_t, 11> result{fog.enabled, fog.mode};
    const std::array<float, 9> floats{fog.start, fog.end, fog.exponent, fog.heightStart, fog.heightEnd,
        fog.heightMultiplierStart, fog.heightMultiplierEnd, fog.outputStart, fog.outputEnd};
    std::memcpy(result.data() + 2, floats.data(), sizeof floats);
    return result;
}
void CheckInvalid() {
    NativeWorldFixedState state;
    NativeAuthoredWords destination{1, 2, 3, 4};
    const auto before = destination;
    auto request = Request(206);
    Check(!state(request, &destination, 1) && destination == before, "Unwritten fixed value was synthesized");
    state.BeginCamera(0xffffffffu, {}, {1, 0x300});
    request.bank = AuthoredConstantBank::Float;
    Check(!state(request, &destination, 1) && destination == before, "Wrong bank accepted");
    request = Request(206); request.usage = 1;
    Check(!state(request, &destination, 1) && destination == before, "Indexed fixed value accepted");
    request = Request(206);
    Check(!state(request, &destination, 2) && destination == before, "Wrong fixed size accepted");
    request.definition = UINT32_MAX;
    Check(state(request, &destination, 1) && destination[0] == 0xffffffffu, "Raw camera word normalized");
    NativeWorldShaderInputs inputs;
    inputs.fixedState = &state;
    NativeWorldShaderConstants provider(inputs);
    const auto height = Request(111);
    destination = before;
    Check(!provider(height, &destination, 1) && destination == before, "Unwritten fog height was synthesized");
}
} // namespace

int main(int argc, char **argv) {
    try {
        Check(argc == 2, "Expected native fixture");
        CheckInvalid();
        std::ifstream file(argv[1]); Check(bool(file), "Cannot open fixture");
        std::string line; Check(bool(std::getline(file, line)) && line[0] == 'D', "Missing constructor fixture");
        Reader defaults(line.substr(2));
        Check(FogWords(defaults.Fog()) == FogWords(NativeWorldShaderFog{}), "Native fog constructor mismatch");
        defaults.End();
        NativeWorldFixedState state;
        std::size_t cases = 0, words = 0;
        while (std::getline(file, line)) {
            Check(line.size() > 2 && line[0] == 'T', "Invalid trace row");
            Reader reader(line.substr(2));
            const auto index = reader.Word();
            Check(index == cases, "Out-of-order state trace");
            const bool present = reader.Word();
            NativeWorldFixedState::Capabilities capabilities;
            capabilities.deviceType = reader.Word(); capabilities.pixelShaderVersion = reader.Word();
            const bool cameraPresent = reader.Word(); const auto ortho = reader.Word();
            const bool ambientPresent = reader.Word(), useAmbient = reader.Word();
            const auto directionCount = reader.Word();
            NativeWorldFixedState::AmbientLight ambient; ambient.flags = reader.Word();
            const auto fog = reader.Fog();
            const auto color = reader.Floats<3>();
            const auto camera = reader.Floats<12>();
            ambient.rgb = reader.Floats<3>(); ambient.intensity = reader.Float();
            std::array<NativeWorldFixedState::DirectionalLight, 2> directional;
            for (auto &light : directional) {
                light.flags = reader.Word(); light.rgb = reader.Floats<3>(); light.doubleSidedRgb = reader.Floats<3>();
            }
            Check(directionCount <= directional.size(), "Invalid directional count");
            const auto valid = reader.Word(); const bool heightValid = reader.Word();
            std::array<NativeAuthoredWords, 14> expected;
            for (auto &row : expected) for (auto &word : row) word = reader.Word();
            const auto expectedHeight = reader.Floats<2>(); reader.End();
            state.SetFog(present ? &fog : nullptr, color, capabilities);
            state.BeginCamera(cameraPresent ? std::optional<std::uint32_t>(ortho) : std::nullopt, camera, capabilities);
            state.SetLighting(ambientPresent ? &ambient : nullptr, useAmbient, directional.data(), directionCount);
            NativeWorldShaderInputs inputs; inputs.fixedState = &state;
            NativeWorldShaderConstants provider(inputs);
            NativeAuthoredBindings bindings;
            for (std::size_t i = 206; i < 218; ++i) {
                const auto &entry = NativeAuthoredBuiltinRegistry()[i];
                const auto row = i - 206;
                const auto mask = ((1u << entry.registers) - 1u) << row;
                const bool available = (valid & mask) == mask;
                std::array<NativeAuthoredWords, 3> actual;
                for (auto &v : actual) v = {0xdeadbeef, 0xdeadbeef, 0xdeadbeef, 0xdeadbeef};
                const auto before = actual;
                Check(provider(Request(i), actual.data(), entry.registers) == available,
                      "Availability mismatch case " + std::to_string(index) + " definition " + std::to_string(i));
                if (available) {
                    for (std::size_t j = 0; j < entry.registers; ++j)
                        for (std::size_t k = 0; k < 4; ++k) {
                            if (actual[j][k] != expected[row + j][k]) {
                                std::cerr << "case " << index << " definition " << i << " row " << j << " word " << k
                                          << " actual " << std::hex << actual[j][k] << " expected " << expected[row+j][k] << '\n';
                                throw std::runtime_error("Fixed register mismatch");
                            }
                            ++words;
                        }
                    bindings.fixed.push_back({true, static_cast<std::uint32_t>(i), entry.fixedRegister, 0, false});
                } else Check(actual == before, "Unavailable lookup modified destination");
            }
            std::string error;
            const auto resolved = ResolveNativeAuthoredRegisters(bindings,
                    [&](const auto &request, auto *out, auto count) { return provider(request, out, count); }, &error);
            Check(bool(resolved), error);
            for (const auto &load : bindings.fixed) {
                const auto &entry = NativeAuthoredBuiltinRegistry()[load.definition];
                const auto *bank = entry.bank == AuthoredConstantBank::Boolean ? resolved->boolean.data() : resolved->floating.data();
                for (std::size_t i = 0; i < entry.registers; ++i)
                    Check(bank[load.slot + i] == expected[load.definition - 206 + i], "Fixed resolver placement mismatch");
            }
            Check(state.FogHeight().has_value() == heightValid, "Height availability mismatch");
            if (heightValid) {
                Check(!std::memcmp(state.FogHeight()->data(), expectedHeight.data(), sizeof expectedHeight),
                      "Height mismatch case " + std::to_string(index));
                words += 2;
            }
            ++cases;
        }
        Check(cases == 1024, "Incomplete state corpus");
        std::cout << cases << " native fixed-state traces, " << words << " exact register/cache words; "
                  << "all 12 fixed definitions and real resolver placement passed\n";
        return 0;
    } catch (const std::exception &failure) {
        std::cerr << failure.what() << '\n'; return 1;
    }
}
