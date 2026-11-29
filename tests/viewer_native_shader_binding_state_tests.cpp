#include "app/viewer/native_authored_bindings.h"
#include "app/viewer/native_shader_pass_samplers.h"
#include "app/viewer/native_world_shader_constants.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_shader.h"
#include "engine/resources/plug_file_gpu.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using namespace foreverviewer;
constexpr unsigned Definitions[]{149, 150, 152, 153, 156, 157};
constexpr unsigned Counts[]{2, 3, 2, 3, 2, 3};
constexpr const char *Names[]{"Diffuse", "Diffuse", "Detail", "Missing", "Reflect", "reflect"};
unsigned records = 0, loadsChecked = 0, wordsChecked = 0, offsetsChecked = 0;

void Check(bool value, const char *message) {
    if (!value) throw std::runtime_error(std::to_string(records) + ": " + message);
}
unsigned Word(std::istringstream &row) {
    unsigned value;
    Check(bool(row >> std::hex >> value), "Incomplete native record");
    return value;
}
class SamplerGpu : public CPlugFileGPU {
public:
    explicit SamplerGpu(unsigned count) { Publish(0x300, {}, {}, std::vector<CMwId>(count)); }
    bool Compile(int, std::string *) override { return true; }
};

struct Fixture {
    std::array<CMwNodRef<CPlugShaderApply>, 2> shaders;
    std::array<std::array<CMwNodRef<CPlugShaderPass>, 2>, 2> passes;
    NativeAuthoredBindings state;
    std::array<NativeWorldShaderInputs, 2> inputs;
    unsigned index;

    explicit Fixture(unsigned n) : index(n) {
        auto gpu = MakeMwNod<SamplerGpu>(1 + n % 3);
        for (unsigned s = 0; s < shaders.size(); ++s) {
            shaders[s] = MakeMwNod<CPlugShaderApply>();
            auto &in = inputs[s];
            in.world = in.modelView = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
            in.projection = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            const unsigned count = n == 192 ? 32772u : 24u;
            for (unsigned i = 0; i < count; ++i) {
                shaders[s]->AddTextureApply(nullptr, 1, i);
                NativeWorldShaderSampler sampler;
                sampler.uvState = 3;
                const auto variant = n + (s ? 31u : 0u);
                sampler.xy = std::array<float, 6>{1 + float(i % 3), float(i % 5) * 0.25f,
                        -float(i % 7) * 0.125f, 2, float(i + variant), -float(i + 2 * variant)};
                in.samplers.push_back(sampler);
            }
            AssignNames(s, s ? 4u : 0u);
            for (unsigned p = 0; p < 2; ++p) {
                passes[s][p] = MakeMwNod<CPlugShaderPass>();
                shaders[s]->AddPass(passes[s][p].Get());
            }
            if (n & 1u) Check(passes[s][0]->SetFileGpu(1, gpu.Get()), "Preceding pixel GPU rejected");
        }
        Fresh();
    }
    void AssignNames(unsigned s, unsigned variant) {
        auto &shader = *shaders[s];
        const auto set = [&](unsigned layer, const char *name) {
            shader.GetLayer(layer)->SetSamplerName(CMwId::CreateFromLocalName(name));
        };
        if (index == 192) {
            set(32769, "Diffuse"); set(32770, "Detail"); set(32771, "Reflect"); return;
        }
        for (unsigned i = 0; i < 24; ++i) set(i, "Unused");
        set((index + variant) % 9, "Diffuse"); set(9 + (index + variant) % 3, "Detail");
        set(12 + (index + variant) % 3, "Reflect"); set(16, "Diffuse");
    }
    void Fresh() {
        state = {};
        state.lateSamplers.resize(6);
        unsigned slot = 0;
        for (unsigned i = 0; i < 6; ++i) {
            const auto late = (i + index) % 6;
            state.lateSamplers[late] = Names[i];
            state.loads[2].push_back({true, Definitions[i], slot, late, true});
            slot += Counts[i];
        }
        state.floatRegisterEnd = slot;
    }
    void StateWords(std::istringstream &row) const {
        for (const auto &load : state.loads[2]) {
            const unsigned packed = 1u | (load.definition << 1u) | (load.usage << 17u) | (load.lateSampler ? 0x10000u : 0u);
            Check(Word(row) == packed && Word(row) == load.slot, "Retained native load differs");
        }
    }
    void Draw(std::istringstream &row, unsigned action, unsigned target) {
        if (action == 1) {
            AssignNames(0, 2);
            state.lateSamplers.assign(6, "ChangedAfterResolution");
        }
        if (action == 4) Fresh();
        StateWords(row);
        const auto s = action >= 2 ? 1u : 0u;
        auto &in = inputs[s];
        const std::vector<unsigned> flags{2, 0, 2};
        std::string error;
        const auto offset = NativeShaderPassSamplerOffset(*shaders[s], passes[s][target].Get(),
                [&](const CPlugShaderPass &, unsigned) { return NativeFixedFunctionSamplerStages{0x80000003u, flags}; }, &error);
        Check(offset && error.empty(), "Sampler offset did not resolve");
        in.precedingSamplers = *offset;
        NativeWorldShaderConstants constants(in);
        unsigned calls = 0;
        const auto values = ResolveNativeAuthoredPassRegisters(state, shaders[s].Get(), {},
                [&](const NativeAuthoredValueRequest &request, NativeAuthoredWords *destination, std::size_t count) {
                    Check(request.sampler.empty() && request.definition == Definitions[calls++], "Late request was not normalized");
                    // Other coordinate families are deliberately outside this
                    // provider's proven arithmetic scope; test their state only.
                    if (request.definition == 149 || request.definition == 150 || request.definition == 157) return true;
                    return constants(request, destination, count);
                }, &error);
        Check(values && error.empty() && calls == 6, "Retained register resolution failed");
        StateWords(row);
        unsigned slot = 0;
        for (unsigned i = 0; i < 6; ++i) {
            for (unsigned j = 0; j < Counts[i]; ++j) for (unsigned k = 0; k < 4; ++k) {
                const auto expected = Word(row);
                if (Definitions[i] == 152 || Definitions[i] == 153 || Definitions[i] == 156) {
                    Check(values->floating[slot + j][k] == expected, "Selected world constant differs from original upload");
                    ++wordsChecked;
                }
            }
            slot += Counts[i]; ++loadsChecked;
        }
    }
};

void Offset(std::istringstream &row) {
    const auto n = Word(row), count = Word(row), target = Word(row);
    (void)n;
    auto shader = MakeMwNod<CPlugShaderApply>();
    for (unsigned i = 0; i < 96; ++i) shader->AddTextureApply(nullptr, 1, i);
    std::array<CMwNodRef<CPlugShaderPass>, 6> passes;
    std::array<unsigned, 6> stageCounts{};
    std::array<std::vector<unsigned>, 6> flags;
    for (unsigned i = 0; i < 6; ++i) passes[i] = MakeMwNod<CPlugShaderPass>();
    for (unsigned i = 0; i < count; ++i) {
        const auto programmable = Word(row), samplers = Word(row);
        stageCounts[i] = Word(row);
        for (unsigned j = 0; j < (stageCounts[i] & 0x7fffffffu); ++j) flags[i].push_back(Word(row));
        if (programmable) {
            auto gpu = MakeMwNod<SamplerGpu>(samplers);
            Check(passes[i]->SetFileGpu(1, gpu.Get()), "Preceding GPU rejected");
        } else {
            // A vertex GPU is not a substitute for the preceding pixel GPU.
            auto vertex = MakeMwNod<SamplerGpu>(9);
            Check(passes[i]->SetFileGpu(0, vertex.Get()), "Preceding vertex rejected");
        }
        shader->AddPass(passes[i].Get());
    }
    const auto usage = Word(row), expected = Word(row);
    std::string error;
    const auto *address = NativeShaderBitmapAtPass(*shader, target < 6 ? passes[target].Get() : nullptr, usage,
            [&](const CPlugShaderPass &pass, unsigned index) {
                Check(&pass == passes[index].Get(), "Wrong keeper pass index");
                return NativeFixedFunctionSamplerStages{stageCounts[index], flags[index]};
            }, &error);
    Check(error.empty() && address == shader->GetLayer(expected), "Mixed-pass bitmap selection differs");
    ++offsetsChecked;
}

void Controls() {
    Fixture fixture(0);
    auto state = fixture.state;
    std::string error;
    unsigned calls = 0;
    const auto fail = [&](const NativeAuthoredValueRequest &, NativeAuthoredWords *, std::size_t) { ++calls; return false; };
    Check(!ResolveNativeAuthoredPassRegisters(state, nullptr, {}, fail, &error) && calls == 0 &&
            state.loads[2][0].lateSampler, "Missing shader mutated state");
    Check(!ResolveNativeAuthoredPassRegisters(state, fixture.shaders[0].Get(), {}, fail, &error) && calls == 1 &&
            !state.loads[2][0].lateSampler && state.loads[2][1].lateSampler, "Resolution was eager or rolled back after failure");
    fixture.AssignNames(0, 4);
    Check(!ResolveNativeAuthoredPassRegisters(state, fixture.shaders[0].Get(), {}, fail, &error) &&
            state.loads[2][0].usage == 0, "Failed value lookup retried the retained name");
    state = fixture.state; state.loads[2][0].usage = 6;
    Check(!ResolveNativeAuthoredPassRegisters(state, fixture.shaders[0].Get(), {}, fail, &error) &&
            state.loads[2][0].lateSampler, "Invalid late index accepted");
    state = fixture.state; state.loads[2][0].definition = 43;
    Check(!ResolveNativeAuthoredPassRegisters(state, fixture.shaders[0].Get(), {}, fail, &error),
            "Unrelated constant resolved a late sampler");
    Check(!NativeShaderPassSamplerOffset(*fixture.shaders[0], fixture.passes[0][1].Get(), {}, &error) && !error.empty(),
            "Missing fixed-function keeper state guessed from material");
    const std::vector<unsigned> shortStages{2};
    Check(!NativeShaderPassSamplerOffset(*fixture.shaders[0], fixture.passes[0][1].Get(),
            [&](const CPlugShaderPass &, unsigned) { return NativeFixedFunctionSamplerStages{2, shortStages}; }, &error),
            "Truncated keeper stage array accepted");
    Check(!NativeShaderBitmapAtPass(*fixture.shaders[0], fixture.passes[0][0].Get(), 100, {}, &error) && !error.empty(),
            "Undefined bitmap array read accepted");
}
} // namespace

int main(int argc, char **argv) {
    try {
        Check(argc == 2, "Expected native fixture");
        std::ifstream input(argv[1]); Check(input.good(), "Cannot open fixture");
        std::unique_ptr<Fixture> fixture;
        for (std::string line; std::getline(input, line);) {
            ++records;
            std::istringstream row(line); char kind; Check(bool(row >> kind), "Empty record");
            if (kind == 'D') {
                const auto n = Word(row), action = Word(row), target = Word(row);
                if (!fixture || fixture->index != n) fixture = std::make_unique<Fixture>(n);
                fixture->Draw(row, action, target);
            } else { Check(kind == 'P', "Unknown record"); Offset(row); }
            std::string extra; Check(!(row >> extra), "Trailing fixture fields");
        }
        Check(records == 1729 && loadsChecked == 5766 && wordsChecked == 26908 && offsetsChecked == 768,
                "Native fixture coverage changed");
        Controls();
        std::cout << loadsChecked << " native retained loads, " << wordsChecked << " bit-exact world words, "
                  << offsetsChecked << " mixed-pass lookups; controls passed\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
