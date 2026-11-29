#include "engine/resources/plug_gpu_fx.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
struct Reader {
    std::string bytes;
    std::size_t position = 0;
    explicit Reader(const std::string &hex) {
        Check(hex.size() % 2u == 0u, "Odd fixture hex");
        for (std::size_t i = 0; i < hex.size(); i += 2)
            bytes.push_back(static_cast<char>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    }
    u32 Word() {
        Check(position + 4 <= bytes.size(), "Truncated fixture");
        u32 value = 0;
        for (unsigned i = 0; i < 4; ++i) value |= static_cast<unsigned char>(bytes[position++]) << (8 * i);
        return value;
    }
    PlugGpuFxState State() {
        PlugGpuFxState result;
        const auto loads = Word(); Check(loads < 10000, "Oversized fixture loads");
        for (u32 i = 0; i < loads; ++i) {
            const auto id = Word();
            result.loads.push_back({CMwId::CreateFromLocalName(std::to_string(id).c_str()), Word()});
        }
        const auto values = Word(); Check(values < 10000, "Oversized fixture values");
        result.values.resize(values);
        for (auto &value : result.values) for (auto &component : value) {
            const auto word = Word(); std::memcpy(&component, &word, 4);
        }
        return result;
    }
    void End() const { Check(position == bytes.size(), "Trailing fixture bytes"); }
};
bool Same(const PlugGpuFxState &a, const PlugGpuFxState &b) {
    if (a.loads.size() != b.loads.size() || a.values.size() != b.values.size()) return false;
    for (std::size_t i = 0; i < a.loads.size(); ++i)
        if (a.loads[i].name != b.loads[i].name || a.loads[i].fields != b.loads[i].fields) return false;
    return a.values.empty() || std::memcmp(a.values.data(), b.values.data(), a.values.size() * sizeof(a.values.front())) == 0;
}
void Corpus(const char *path) {
    std::ifstream file(path); Check(bool(file), "Missing native FX fixture");
    std::string line; unsigned count = 0, updated = 0;
    while (std::getline(file, line)) {
        if (line.empty() || line.front() == '#') continue;
        std::istringstream fields(line); std::string input, output;
        Check(bool(fields >> input >> output), "Malformed fixture row");
        Reader in(input), expected(output);
        const auto id = in.Word(), operation = in.Word(), stage = in.Word(), old = in.Word(), incoming = in.Word();
        const auto ready = in.Word(), success = in.Word(), after = in.Word(), owner = in.Word(), renderState = in.Word();
        (void)stage; (void)renderState;
        auto pass = in.State(); const auto gpu = in.State(); in.End();
        Check(expected.Word() == id, "Fixture case id mismatch");
        Check(PlugGpuLoadsEqual(pass.loads, gpu.loads) == bool(expected.Word()), "Native descriptor equality mismatch");
        const auto events = expected.Word(); bool notified = false;
        for (u32 i = 0; i < events; i += 2) {
            const auto kind = expected.Word(); (void)expected.Word();
            if (kind == 6) notified = true;
        }
        for (unsigned i = 0; i < 5; ++i) (void)expected.Word();
        if (operation == 1 && old != incoming && (!incoming || ready || success))
            ReplacePlugGpuFx(pass, incoming ? &gpu : nullptr, ready || after);
        else if (operation == 2) {
            const auto result = UpdatePlugGpuFx(pass, old ? &gpu : nullptr, ready);
            Check(result != PlugGpuFxUpdate::Invalid, "Safe native update rejected");
            Check(notified == (owner && result == PlugGpuFxUpdate::Updated), "Native update/no-op boundary mismatch");
            updated += result == PlugGpuFxUpdate::Updated;
        } else if (operation == 3 && ready) pass.loads = gpu.loads;
        const auto result = expected.State(); expected.End();
        if (!Same(pass, result)) throw std::runtime_error("Native FX mismatch at case " + std::to_string(id));
        ++count;
    }
    Check(count > 0, "Empty native FX fixture");
    std::cout << count << " original ShaderPass FX cases, " << updated << " value migrations matched exactly\n";
}
void Controls() {
    const auto id = CMwId::CreateFromLocalName("Tint");
    PlugGpuFxState pass{{{id, 0x20cu}}, {{{0.25f, 0.5f, 1.0f, 1.0f}}}};
    const auto retained = pass;
    PlugGpuFxState invalid{{{id, 0x80000u | 0x20cu}}, {{{1, 2, 3, 4}}}};
    Check(UpdatePlugGpuFx(pass, &invalid, true) == PlugGpuFxUpdate::Invalid && Same(pass, retained),
          "Out-of-range destination changed retained state");
    invalid.values.resize(2);
    Check(UpdatePlugGpuFx(pass, &invalid, true) == PlugGpuFxUpdate::Invalid && Same(pass, retained),
          "Unwritten native allocation gap was guessed");
    invalid = pass; invalid.loads[0].fields ^= 1u;
    invalid.values.clear();
    Check(UpdatePlugGpuFx(pass, &invalid, true) == PlugGpuFxUpdate::Invalid && Same(pass, retained),
          "Missing source defaults accepted");
    auto shortOld = pass; shortOld.values.clear();
    invalid = pass; invalid.loads.push_back({CMwId::CreateFromLocalName("Other"), 0x80000u | 0x20cu});
    invalid.values.resize(2);
    Check(UpdatePlugGpuFx(shortOld, &invalid, true) == PlugGpuFxUpdate::Invalid && shortOld.values.empty(),
          "Old matching value overread accepted");
    Check(UpdatePlugGpuFx(pass, nullptr, true) == PlugGpuFxUpdate::Unchanged && Same(pass, retained),
          "Null GPU changed pass values");
    Check(UpdatePlugGpuFx(pass, &invalid, false) == PlugGpuFxUpdate::Unchanged && Same(pass, retained),
          "Unready GPU changed pass values");
}
}
int main(int argc, char **argv) {
    try {
        Check(argc == 2, "Expected native FX fixture path");
        Controls(); Corpus(argv[1]); return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
