#include "app/viewer/native_assembly_pixel.h"
#include "engine/core/fast_string.h"

#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using namespace foreverviewer;

void Check(bool condition, const std::string &message) {
    if (!condition) throw std::runtime_error(message);
}

std::string Decode(const std::string &text) {
    if (text == "-") return {};
    Check(text.size() % 2 == 0, "Odd fixture hex length");
    std::string result;
    for (std::size_t i = 0; i < text.size(); i += 2)
        result += static_cast<char>(std::stoul(text.substr(i, 2), nullptr, 16));
    return result;
}

void Word(std::ostream &out, unsigned value) {
    out << std::hex << std::setfill('0') << std::setw(8) << value << std::dec;
}

void Dump(std::ostream &out, std::string_view label, unsigned version,
        const NativeAssemblyPixelState &state) {
    const auto &bindings = state.bindings;
    out << label << " version="; Word(out, version);
    out << " ready=" << state.ready << " compiled=" << state.compiled
        << " alpha=" << state.outputAlphaTextureApplyIndex << " registers=" << bindings.floatRegisterEnd
        << " samplers=" << bindings.samplers.size() << " loads=" << bindings.loads[2].size()
        << " fx=" << bindings.parameters.size() << " values=" << bindings.defaults.size() << '\n';
    Check(bindings.loads[0].empty() && bindings.loads[1].empty() && bindings.fixed.empty() &&
          bindings.lateSamplers.empty(), "Assembly unexpectedly used HLSL-only binding arrays");
    for (const auto &sampler : bindings.samplers) {
        const auto id = CMwId::CreateFromLocalName(sampler.name.c_str());
        out << "sampler " << (id.GetString() ? id.GetString() : "(null)") << ' ';
        Word(out, sampler.dimension | (sampler.slot << 2)); out << '\n';
    }
    for (const auto &load : bindings.loads[2]) {
        Check(load.usage == 0 && !load.lateSampler, "Assembly load gained an HLSL usage suffix");
        out << "load "; Word(out, (load.definition << 1) | load.builtin); out << ' ';
        Word(out, load.slot); out << '\n';
    }
    std::string error;
    const auto fx = BuildNativeAuthoredFxState(bindings, &error);
    Check(fx.has_value(), error);
    for (const auto &parameter : fx->loads) {
        const auto name = parameter.name.GetString();
        out << "fx " << (name ? name : "(null)") << ' '; Word(out, parameter.fields); out << '\n';
    }
    for (const auto &value : bindings.defaults)
        for (const auto word : value) { out << "value "; Word(out, word); out << '\n'; }
}

std::string Run(const std::vector<std::string> &row) {
    Check(row.size() == 9, "Invalid assembly fixture columns");
    const auto text = Decode(row[1]);
    const int mode = std::stoi(row[2]);
    PlugGpuCompileState source;
    source.version = 0x101;
    NativeAssemblyPixelState state;
    std::ostringstream out;
    unsigned callbacks = 0;
    bool callbackResult = true;
    const auto callback = [&](const NativeAssemblyPixelState &temporary) {
        ++callbacks;
        out << "owner version="; Word(out, source.version);
        out << " ready=" << state.ready << " compiled=" << state.compiled << '\n';
        Dump(out, "callback", 0x101, temporary);
        return callbackResult;
    };
    std::string error;
    if (row[6] == "1") {
        Check(CompileNativeAssemblyPixel("ps.1.1\n// Decl(t5,Old,Opacity)\n// LoadFx(Old,c0,1,2,3,4)",
                source, state, callback, &error), error);
        callbacks = 0;
        out << "seeded\n";
    }
    callbackResult = mode > 0;
    if (row[3] != "-") source.version = static_cast<unsigned>(std::stoul(row[3], nullptr, 0));
    std::istringstream definitions(Decode(row[5]));
    for (std::string definition; std::getline(definitions, definition, ';');) {
        const auto equals = definition.find('=');
        Check(equals != definition.npos, "Invalid fixture definition");
        source.definitions.push_back({CMwId::CreateFromLocalName(definition.substr(0, equals).c_str()),
                definition.substr(equals + 1)});
    }
    Dump(out, "before", source.version, state);
    std::ostringstream before;
    Dump(before, "state", 0, state);
    const NativeAssemblyPixelCompiler compiler = mode < 0 ? NativeAssemblyPixelCompiler{} : callback;
    const bool result = CompileNativeAssemblyPixel(text, source, state, compiler, &error);
    Check(result || !error.empty(), "Failed compilation omitted diagnostic");
    if (row[7] == "reject") {
        std::ostringstream after;
        Dump(after, "state", 0, state);
        Check(!result && callbacks == 0 && error.find("Uninitialized native") != error.npos &&
              after.str() == before.str(), "Undefined native conditional did not fail closed");
    }
    out << "result=" << result << " callbacks=" << callbacks << '\n';
    Dump(out, "published", source.version, state);
    return out.str();
}

void SafetyControls() {
    PlugGpuCompileState source;
    source.version = 0x101;
    NativeAssemblyPixelState state;
    std::string error;
    const NativeAssemblyPixelCompiler success = [](const auto &) { return true; };
    Check(CompileNativeAssemblyPixel("ps.1.1\n// Decl(t5,Old,Opacity)", source, state, success, &error), error);
    const auto old = [&] { std::ostringstream out; Dump(out, "state", 0, state); return out.str(); }();
    const auto unchanged = [&] {
        std::ostringstream out; Dump(out, "state", 0, state);
        Check(out.str() == old, "Failed callback/overflow changed published state");
    };
    Check(!CompileNativeAssemblyPixel("ps.2.0\n// Decl(t2,New)", source, state,
            [](const auto &) -> bool { throw std::runtime_error("Assembler exception"); }, &error) &&
            error == "Assembler exception" && source.version == 0x200, "Callback exception/version contract lost");
    unchanged();
    std::string overflow = "ps.1.1\n";
    for (unsigned i = 0; i <= 8192; ++i)
        overflow += "// LoadFx(Value,c" + std::to_string(i) + ")\n";
    unsigned calls = 0;
    Check(!CompileNativeAssemblyPixel(overflow, source, state,
            [&](const auto &) { ++calls; return true; }, &error) && calls == 0 &&
            error.find("packed indices") != error.npos, "Native packed-index overflow was silently wrapped");
    unchanged();
}
} // namespace

int main(int argc, char **argv) {
    try {
        Check(argc == 2, "Expected original assembly metadata fixture");
        SafetyControls();
        std::ifstream input(argv[1]);
        Check(bool(input), "Missing original assembly metadata fixture");
        unsigned count = 0, failures = 0, rejected = 0;
        for (std::string line; std::getline(input, line);) {
            if (line.empty() || line.front() == '#') continue;
            std::vector<std::string> row;
            std::istringstream fields(line);
            for (std::string field; std::getline(fields, field, '\t');) row.push_back(field);
            const auto output = Run(row), expected = Decode(row[8]);
            if (row[7] == "reject") ++rejected;
            else if (output != expected) {
                if (failures++ < 5) std::cerr << "Case " << count << " (" << row[0] << ")\nExpected:\n"
                    << expected << "Actual:\n" << output;
            }
            ++count;
        }
        Check(count >= 801, "Incomplete native metadata corpus");
        Check(failures == 0, std::to_string(failures) + " native metadata mismatches");
        std::cout << count - rejected << " original assembly pixel metadata/lifecycle cases and "
                  << rejected << " undefined-state rejection controls passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
