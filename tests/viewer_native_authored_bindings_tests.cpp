#include "app/viewer/native_authored_bindings.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using namespace foreverviewer;

void Check(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}

AuthoredShaderConstant Constant(std::string name, unsigned slot = 0, unsigned count = 1,
        AuthoredConstantBank bank = AuthoredConstantBank::Float) {
    return {std::move(name), bank, slot, count, 1, 3, 1, 4, count, 0, {}};
}

NativeAuthoredBindings Build(std::vector<AuthoredShaderConstant> constants) {
    std::string error;
    auto result = BuildNativeAuthoredBindings(constants, AuthoredShaderStage::Pixel, &error);
    if (!result) throw std::runtime_error(error);
    return std::move(*result);
}

void Controls() {
    const auto &registry = NativeAuthoredBuiltinRegistry();
    Check(registry.size() == 218 && registry[0].name == "VisualPrCamera" &&
            registry[217].name == "P3WorldToCamera", "Native registry order changed");
    auto camera = Constant("$GbxVisualPrCamera", 9, 4);
    auto light = Constant("GbxLightDirRgb0 1tail", 4);
    auto tex = Constant("$MapLights", 6, 3, AuthoredConstantBank::Sampler);
    tex.parameterClass = 4;
    tex.parameterType = 14;
    auto uv = Constant("GbxVTexCoordToTexCoord_MapLight1", 13, 2);
    auto late = Constant("GbxVTexCoordToTexCoord_MapAbsent", 16, 2);
    auto lateAgain = Constant("GbxVPositionToTexCoord_MapAbsent", 18, 2);
    auto fixed = Constant("GbxV2CameraIsOrtho", 15, 1, AuthoredConstantBank::Boolean);
    auto custom = Constant("InvComp2GridSize", 21);
    custom.defaultWords = {0x3e800000u, 0x3f000000u, 0x7fc12345u, 0x80000000u};
    auto bindings = Build({camera, light, tex, uv, late, lateAgain, fixed, custom});
    Check(bindings.samplers.size() == 3 && bindings.samplers[1].name == "Light1" &&
            bindings.samplers[1].dimension == 3 && bindings.samplers[1].slot == 7, "Sampler array binding changed");
    Check(bindings.loads[2].size() == 6 && bindings.loads[2][0].usage == 1 &&
            bindings.loads[2][2].usage == 7, "Numeric or sampler usage changed");
    Check(bindings.lateSamplers == std::vector<std::string>{"Absent"} &&
            bindings.loads[2][3].lateSampler && bindings.loads[2][4].usage == 0, "Late sampler deduplication changed");
    Check(bindings.fixed.size() == 1 && bindings.fixed[0].definition == 206 && bindings.loads[0].empty(),
            "Fixed keeper constant entered the variable load bank");
    Check(bindings.parameters.size() == 1 && bindings.parameters[0].name == "GridSize" &&
            bindings.parameters[0].components == 2 && bindings.parameters[0].valueKind == 2 &&
            bindings.floatRegisterEnd == 22, "Custom descriptor changed");
    std::string error;
    auto registers = ResolveNativeAuthoredRegisters(bindings,
            [&](const auto &request, NativeAuthoredWords *destination, std::size_t count) {
                if (request.parameter) {
                    Check(request.definition == UINT32_MAX, "Custom value acquired a built-in identity");
                    // A failed custom lookup must not retain partial writes.
                    destination[0].fill(0xdeadbeefu);
                    return false;
                }
                if (request.name == "V2CameraIsOrtho") {
                    Check(request.definition == 206, "Fixed built-in identity was lost");
                    Check(request.bank == AuthoredConstantBank::Boolean && count == 1, "Fixed bank changed");
                    destination[0] = {1, 0, 0, 0};
                    return true;
                }
                if (request.name == "VisualPrCamera") {
                    Check(request.definition == 0, "Matrix built-in identity was lost");
                    Check(count == 4, "Matrix register count changed");
                    for (unsigned i = 0; i < count; ++i) destination[i] = {i + 1, i + 2, i + 3, i + 4};
                } else {
                    for (unsigned i = 0; i < count; ++i) destination[i] = {request.usage, 0, 0, 0};
                    if (request.sampler == "Absent") destination[0][1] = 1;
                }
                return true;
            }, &error);
    Check(registers && error.empty() && registers->floating[9][0] == 1 && registers->floating[12][3] == 7 &&
            registers->floating[16][1] == 1 && registers->boolean[15][0] == 1, "Logical register resolution failed");
    Check(registers->floating[21] == NativeAuthoredWords{0x3e800000u, 0x3f000000u, 0x7fc12345u, 0x80000000u},
            "Custom values were converted, clamped, reciprocated or lost their bit patterns");
    Check(!ResolveNativeAuthoredRegisters(bindings, {}, &error) && !error.empty(), "Missing built-in silently accepted");
    auto malformed = bindings;
    malformed.loads[2][0].definition = 1000;
    Check(!ResolveNativeAuthoredRegisters(malformed, {}, &error), "Invalid definition accepted");
    malformed = Build({Constant("GbxVisualPrCamera", 254, 4)});
    Check(!ResolveNativeAuthoredRegisters(malformed, {}, &error), "Out-of-bank constants accepted");
    auto wrongFixed = fixed;
    wrongFixed.firstRegister = 14;
    auto fallback = Build({wrongFixed, Constant("GbxVisualPrCamera", 0, 3), Constant("GbxUnknown", 5)});
    Check(fallback.fixed.empty() && fallback.loads[0].empty() && fallback.parameters.size() == 3 &&
            fallback.loads[2].size() == 3, "Native custom fallback bank changed");
    for (const auto &words : fallback.defaults)
        Check(words == NativeAuthoredWords{0, 0, 0, 0x3f800000u}, "Absent default is not (0,0,0,1)");
    const auto overlap = Build({Constant("Large", 0, 10), Constant("Last", 1)});
    Check(overlap.floatRegisterEnd == 2, "Float end must use last sorted load, not maximum end");
    for (const auto name : {"GbxLightDirRgb0tail", "GbxLightDirRgb_1", "GbxLightDirRgb4",
                           "GbxVisualPrCameraX", "GbxSamplerGetTexelSizeU_MapMissing"})
        Check(Build({Constant(name)}).parameters.size() == 1, "Unknown usage should fall back");
    for (const auto suffix : {"0", "00", "1tail", "0 1tail"})
        Check(Build({Constant(std::string("GbxLightDirRgb") + suffix)}).parameters.empty(), "Natural suffix rejected");
    auto overread = Constant("Unknown", 0, 1, AuthoredConstantBank::Boolean);
    overread.defaultWords = {1};
    Check(!BuildNativeAuthoredBindings({overread}, AuthoredShaderStage::Pixel, &error), "Unqualified Boolean default overread accepted");
    overread = Constant("Structure");
    overread.structureMembers = 2;
    Check(!BuildNativeAuthoredBindings({overread}, AuthoredShaderStage::Pixel, &error), "Unqualified nested structure accepted");
    overread.structureMembers = 0;
    overread.parameterClass = 2;
    Check(!BuildNativeAuthoredBindings({overread}, AuthoredShaderStage::Pixel, &error), "Undefined custom row-major shape accepted");
    const auto vertexSamplers = BuildNativeAuthoredBindings({tex}, AuthoredShaderStage::Vertex, &error);
    Check(vertexSamplers && vertexSamplers->samplers.empty(), "Legacy vertex sampler enumeration changed");
    const auto aliases = Build({Constant("First", 2), Constant("Second", 2), Constant("Third", 2)});
    Check(aliases.loads[2][0].definition == 1 && aliases.loads[2][1].definition == 2 &&
            aliases.loads[2][2].definition == 0, "Native equal-slot shortsort order changed");
    std::vector<AuthoredShaderConstant> partition;
    for (unsigned i = 0; i < 24; ++i) partition.push_back(Constant("Alias" + std::to_string(i), i % 4));
    const auto sorted = Build(std::move(partition));
    constexpr std::array<unsigned, 24> order{0,20,16,12,4,8,1,21,5,9,13,17,10,14,6,18,2,22,19,11,7,3,15,23};
    for (std::size_t i = 0; i < order.size(); ++i)
        Check(sorted.loads[2][i].definition == order[i], "Native equal-slot partition order changed");
}

void PassValues() {
    auto tint = Constant("RgbTint", 2);
    tint.defaultWords = {0x80000000u, 0x7fa12345u, 0x7fcabcdeu, 0x3f800000u};
    auto bindings = Build({tint});
    std::string error;
    auto pass = BuildNativeAuthoredFxState(bindings, &error);
    Check(pass && pass->loads.size() == 1 && pass->loads[0].fields == 0x2ccu,
          "Native FX descriptor packing changed");
    auto next = Build({Constant("New", 7), Constant("InvTint", 9)});
    const auto defaults = BuildNativeAuthoredFxState(next, &error);
    Check(defaults && UpdatePlugGpuFx(*pass, &*defaults, true) == PlugGpuFxUpdate::Updated,
          "Reflected FX values did not migrate");
    Check(pass->loads[1].name == CMwId::CreateFromLocalName("Tint") &&
          pass->loads[1].fields == (0x80000u | 0x28cu), "Reflected FX relocation/kind lost");
    const auto registers = ResolveNativeAuthoredRegisters(next, *pass,
        [](const auto &, auto *, auto) -> bool { throw std::runtime_error("Pass values must own custom constants"); }, &error);
    Check(registers && registers->floating[9] == NativeAuthoredWords{0x80000000u, 0x7fa12345u, 0x7fcabcdeu, 0x3f800000u} &&
          registers->floating[7] == NativeAuthoredWords{0, 0, 0, 0x3f800000u},
          "FX migration changed value words, reapplied editor semantics, or lost new defaults");
    pass->loads[1].fields ^= 0x1c0u;
    Check(ResolveNativeAuthoredRegisters(next, *pass, {}, &error).has_value(), "Ignored FX kind bits rejected");
    pass->loads[1].fields ^= 1u;
    Check(!ResolveNativeAuthoredRegisters(next, *pass, {}, &error), "Unsynchronized FX shape accepted");
    pass->loads[1].fields ^= 1u;
    pass->values.pop_back();
    Check(!ResolveNativeAuthoredRegisters(next, *pass, {}, &error), "Truncated FX storage accepted");
    for (unsigned field = 0; field < 6; ++field) {
        auto bad = bindings;
        auto &parameter = bad.parameters[0];
        switch (field) {
        case 0: parameter.components = 8; break;
        case 1: parameter.vectors = 8; break;
        case 2: parameter.valueKind = 8; break;
        case 3: parameter.elements = 1024; break;
        case 4: parameter.valueStart = 8192; break;
        case 5: parameter.name += '\0'; break;
        }
        Check(!BuildNativeAuthoredFxState(bad, &error), "Unrepresentable FX field silently truncated");
    }
}

std::uint32_t Word(std::istream &input) {
    std::uint32_t value;
    Check(bool(input.read(reinterpret_cast<char *>(&value), sizeof(value))), "Truncated binding fixture");
    return value;
}

std::vector<AuthoredShaderConstant> ReadConstants(const std::string &path) {
    std::ifstream input(path, std::ios::binary);
    const auto count = Word(input);
    Check(count < 4096, "Oversized binding fixture");
    std::vector<AuthoredShaderConstant> constants;
    for (unsigned i = 0; i < count; ++i) {
        AuthoredShaderConstant constant;
        const auto size = Word(input);
        Check(size < 65536, "Oversized fixture name");
        constant.name.resize(size);
        Check(bool(input.read(constant.name.data(), size)), "Truncated fixture name");
        constant.bank = static_cast<AuthoredConstantBank>(Word(input));
        for (auto *field : {&constant.firstRegister, &constant.registerCount, &constant.parameterClass,
                &constant.parameterType, &constant.rows, &constant.columns, &constant.elements, &constant.structureMembers})
            *field = Word(input);
        const auto words = Word(input);
        Check(words < 65536, "Oversized fixture defaults");
        for (unsigned j = 0; j < words; ++j) constant.defaultWords.push_back(Word(input));
        constants.push_back(std::move(constant));
    }
    Check(input.peek() == std::char_traits<char>::eof(), "Trailing fixture bytes");
    return constants;
}

void Dump(const NativeAuthoredBindings &bindings, const std::string &path) {
    std::ofstream out(path);
    out << "END\t" << std::hex << bindings.floatRegisterEnd << '\n';
    const auto prefix = [&](unsigned slot, std::size_t index) {
        out << "ARRAY\t" << std::dec << slot << '\t' << index << '\t' << std::hex;
    };
    for (std::size_t i = 0; i < bindings.samplers.size(); ++i) {
        const auto &value = bindings.samplers[i];
        prefix(16, i); out << value.name << '\t' << ((value.slot << 2) | value.dimension) << '\n';
    }
    for (unsigned bank = 0; bank < 3; ++bank) {
        for (std::size_t i = 0; i < bindings.loads[bank].size(); ++i) {
            const auto &value = bindings.loads[bank][i];
            prefix(bank == 0 ? 27 : bank == 1 ? 25 : 19, i);
            out << (unsigned(value.builtin) | (value.definition << 1) | (unsigned(value.lateSampler) << 16) |
                    (value.usage << 17)) << '\t' << value.slot << '\n';
        }
    }
    for (std::size_t i = 0; i < bindings.parameters.size(); ++i) {
        const auto &value = bindings.parameters[i];
        prefix(21, i);
        out << value.name << '\t' << (value.components | (value.vectors << 3) | (value.valueKind << 6) |
                (value.elements << 9) | (value.valueStart << 19)) << '\n';
    }
    for (std::size_t i = 0; i < bindings.defaults.size(); ++i) {
        prefix(23, i);
        const auto &value = bindings.defaults[i];
        out << value[0] << '\t' << value[1] << '\t' << value[2] << '\t' << value[3] << '\n';
    }
    for (std::size_t i = 0; i < bindings.lateSamplers.size(); ++i) {
        prefix(29, i); out << bindings.lateSamplers[i] << '\n';
    }
    Check(bool(out), "Binding fixture output failed");
}
} // namespace

int main(int argc, char **argv) {
    try {
        PassValues();
        Controls();
        unsigned fixtures = 0;
        if (argc == 2) {
            std::ifstream input(argv[1]);
            Check(bool(input), "Missing binding manifest");
            for (std::string line; std::getline(input, line);) {
                std::istringstream row(line);
                std::string path, output, stage, policy, error;
                Check(bool(std::getline(row, path, '\t')) && bool(std::getline(row, output, '\t')), "Invalid binding manifest");
                Check(bool(std::getline(row, stage, '\t')) && (stage == "ps" || stage == "vs"), "Missing fixture stage");
                std::getline(row, policy);
                auto bindings = BuildNativeAuthoredBindings(ReadConstants(path),
                        stage == "ps" ? AuthoredShaderStage::Pixel : AuthoredShaderStage::Vertex, &error);
                if (policy == "reject") {
                    Check(!bindings && !error.empty(), "Undefined fixture accepted");
                    std::ofstream(output) << "REJECT\t" << error << '\n';
                } else {
                    if (!bindings) throw std::runtime_error(path + ": " + error);
                    Dump(*bindings, output);
                }
                ++fixtures;
            }
        } else Check(argc == 1, "Unexpected binding test arguments");
        std::cout << "Native binding controls and " << fixtures << " external fixtures passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
