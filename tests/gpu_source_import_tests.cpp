#include "engine/resources/plug_file_text.h"
#include "engine/resources/plug_file_gpu.h"
#include "engine/resources/plug_gpu_source.h"
#include "engine/resources/system_fid_file.h"
#include "engine/core/classic_buffer.h"
#include "engine/game/material_render_definition.h"

#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
unsigned cases = 0u, checks = 0u, failures = 0u, consumerCases = 0u, consumerFailures = 0u;
void Check(bool condition, const char *message) {
    ++checks;
    if (!condition) {
        if (failures < 15u) std::cerr << "case " << cases << ": " << message << '\n';
        ++failures;
    }
}
std::vector<std::string> Fields(const std::string &line) {
    std::istringstream input(line); std::vector<std::string> result; std::string value;
    while (std::getline(input, value, '\t')) result.push_back(value);
    return result;
}
std::string Unhex(const std::string &hex) {
    if (hex == "-") return {};
    std::string result;
    for (std::size_t i = 0u; i < hex.size(); i += 2u)
        result += static_cast<char>(std::stoul(hex.substr(i, 2u), nullptr, 16));
    return result;
}
std::string Name(const CMwId &id) { return id.IsInvalid() ? "" : id.GetString(); }

struct Loader : CSystemFid::CLoader {
    CClassicBufferMemory source;
    mutable unsigned opened = 0u, closed = 0u;
    bool unavailable = false;
    void Set(const std::string &bytes, bool cry) {
        source.Empty();
        if (cry) {
            CClassicBufferMemory encoded;
            encoded.WriteAll(bytes.data(), bytes.size()); source.AddCompressedBlock(encoded);
        } else source.WriteAll(bytes.data(), bytes.size());
        source.Reset();
    }
    CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode mode, int refs) const override {
        Check(mode == CClassicBuffer::EMode::Read && refs == 0, "text loader opening contract");
        ++opened;
        if (unavailable) return nullptr;
        auto &buffer = const_cast<CClassicBufferMemory &>(source); buffer.Reset(); return &buffer;
    }
    void CloseBuffer(const CSystemFid *, CClassicBuffer *buffer) const override {
        Check(buffer == &source, "text loader buffer identity"); ++closed;
    }
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
};

struct Gpu : CPlugFileGPU {
    Gpu(u32 classId, PlugGpuParameterContext context) : CPlugFileGPU(classId, std::move(context)) {}
    bool Compile(int, std::string *) override { throw std::runtime_error("Import must not compile"); }
};

void NativeCase(const std::vector<std::string> &row) {
    Check(row.at(0) == "I", "native import trace tag");
    const unsigned kind = std::stoul(row.at(1)), cry = std::stoul(row.at(2)), repeat = std::stoul(row.at(3));
    constexpr u32 classes[]{0u, 0x09074000u, 0x09077000u, 0x09045000u, 0x09042000u};
    Loader loader; CSystemFidFile fid;
    fid.SetFileName(CFastStringInt(cry ? "Source.PHlsl.Cry" : "Source.PHlsl.Txt"));
    fid.SetVirtualLoader(&loader, 0u);
    CPlugFileText text; PlugGpuSourceState state;
    std::vector<CMwId> userDefines;
    if (std::stoul(row.back()) != 0u) userDefines.push_back(CMwId::CreateFromLocalName("DGbxVertexUser"));
    std::unique_ptr<Gpu> gpu;
    if (kind == 1u || kind == 2u) {
        PlugGpuParameterContext context;
        for (const auto &id : userDefines) context.vertexUsers.push_back({id, {}});
        gpu = std::make_unique<Gpu>(classes[kind], std::move(context));
    }
    std::size_t cursor = 6u;
    for (unsigned step = 0u; step <= repeat; ++step) {
        loader.Set(Unhex(row.at(4u + step)), cry);
        const int result = gpu ? gpu->Import(&fid) : text.Import(&fid);
        Check(result == std::stoi(row.at(cursor++)), "native text import result");
        if (gpu) state = gpu->SourceState();
        else if (result != 0 && kind != 0u) Check(state.Update(classes[kind], text.Text().View(), userDefines), "supported GPU source class");
    }
    const auto &importedText = gpu ? gpu->Text() : text.Text();
    Check(importedText.String() == Unhex(row.at(cursor++)), "native imported source bytes");
    if (gpu) Check(gpu->Version() == 0x101u && !gpu->IsReady() && gpu->Compilation().definitions.empty(),
                   "source import must retain constructor version without compiling or parameterizing");
    const auto word = [&](u32 actual) { Check(actual == std::stoul(row.at(cursor++)), "native import metadata word"); };
    const auto id = [&](const CMwId &actual) { Check(Name(actual) == Unhex(row.at(cursor++)), "native import ID"); };
    word(loader.opened);
    const auto nativeClosed = std::stoul(row.at(cursor++));
    Check(nativeClosed <= loader.closed && loader.closed == loader.opened, "balanced portable text lifetime");
    word(cry ? repeat + 1u : 0u);
    word(state.extraTexCoordStart);
    word(state.defineIds.size()); for (const auto &value : state.defineIds) id(value);
    word(state.skipSamplers.size()); for (const auto &value : state.skipSamplers) { id(value.name); word(value.enabled); }
    word(state.qualities.size()); for (const auto &value : state.qualities) { id(value.name); word(value.level); }
    word(state.inputTexCoordUsages.size()); for (const auto &value : state.inputTexCoordUsages) id(value);
    word(userDefines.size());
    Check(cursor == row.size(), "complete native import record");
    if (kind != 0u && repeat == 0u) {
        ++consumerCases;
        std::vector<std::string> expected;
        for (const auto &value : state.skipSamplers) expected.push_back(Name(value.name));
        const bool matches = MaterialRenderShaderSamplerDeclarations(classes[kind], importedText.View()) == expected;
        consumerFailures += !matches; Check(matches, "material sampler consumer matches native discovery");
    }
    fid.SetVirtualLoader(nullptr, 0u);
}

void Errors() {
    ++cases; Loader loader; CSystemFidFile fid; CPlugFileText text;
    fid.SetFileName(CFastStringInt("Source.Text.Cry")); fid.SetVirtualLoader(&loader, 0u);
    loader.Set("not a compressed block", false);
    Check(text.Import(&fid) == 0 && loader.opened == loader.closed, "malformed encrypted text fails and closes");
    loader.unavailable = true;
    Check(text.Import(&fid) == 0 && loader.opened == loader.closed + 1u, "unavailable text source fails without close");
    Check(text.Import(nullptr) == 0, "null text FID rejected");
    PlugGpuSourceState state;
    Check(!state.Update(0u, "DTwkPSkipMap_Diffuse"), "unsupported class is not guessed");
    fid.SetVirtualLoader(nullptr, 0u);
}
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    std::ifstream input(argv[1]); Check(input.good(), "native import trace exists");
    std::string line;
    while (std::getline(input, line)) { ++cases; NativeCase(Fields(line)); }
    Errors();
    std::cout << cases << " cases, " << checks << " checks, " << failures << " failures\n"
              << "Material sampler consumer failures: " << consumerFailures << '/' << consumerCases << '\n';
    return failures ? 1 : 0;
}
