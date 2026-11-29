#include "engine/resources/plug_file_gpu.h"
#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fid_parameter_types.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"
#include "engine/core/classic_buffer.h"
#include "format/archive/asset_type_archive_codec.h"
#include "format/archive/system_archive_nod.h"
#include "format/archive/system_archive_node_codec.h"

#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using Archive = CSystemArchiveNod;
using Codec = TmnfFormat::SystemArchiveNodeCodec;
using Params = CSystemFidParameters;
constexpr u32 Classes[]{0x09074000u, 0x09077000u, 0x09041000u};
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
void Nat(CClassicBufferMemory &buffer, u32 value) {
    const unsigned char bytes[]{static_cast<unsigned char>(value), static_cast<unsigned char>(value >> 8),
        static_cast<unsigned char>(value >> 16), static_cast<unsigned char>(value >> 24)};
    buffer.WriteAll(bytes, sizeof bytes);
}
void Text(CClassicBufferMemory &buffer, const std::string &text) {
    Nat(buffer, static_cast<u32>(text.size())); buffer.WriteAll(text.data(), text.size());
}
struct Loader : CSystemFid::CLoader {
    CClassicBufferMemory buffer;
    mutable unsigned opens = 0, closes = 0;
    bool unavailable = false;
    void Set(const std::string &text) { buffer.Empty(); buffer.WriteAll(text.data(), text.size()); buffer.Reset(); }
    CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode mode, int refs) const override {
        Check(mode == CClassicBuffer::EMode::Read && refs == 0, "Wrong file buffer mode"); ++opens;
        if (unavailable) return nullptr;
        auto &value = const_cast<CClassicBufferMemory &>(buffer); value.Reset(); return &value;
    }
    void CloseBuffer(const CSystemFid *, CClassicBuffer *value) const override {
        Check(value == &buffer, "Closing another file's buffer"); ++closes;
    }
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
};
struct Fixture {
    CSystemEngine engine;
    CSystemEngine::Scope scope{engine};
    Loader loader;
    CSystemFidFile *source;
    explicit Fixture(const char *name, u32 flags = 1) {
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        std::unique_ptr<CSystemFid> fid(engine.GetManagerFile().CreateFidFromArchiveFlags(flags));
        source = dynamic_cast<CSystemFidFile *>(fid.get()); Check(source != nullptr, "File flags did not create a file FID");
        source->SetFileName(CFastStringInt(name)); source->SetVirtualLoader(&loader, 0);
        engine.GetLocationData()->AdoptLeave(std::move(fid));
    }
    ~Fixture() { source->SetVirtualLoader(nullptr, 0); }
};
struct Gpu : CPlugFileGPU {
    std::string *trace = nullptr;
    CMwNod **output = nullptr;
    unsigned *destroyed = nullptr;
    int importResult = -1;
    bool throwImport = false;
    unsigned compiles = 0;
    Gpu(u32 type, PlugGpuParameterContext context = {}) : CPlugFileGPU(type, std::move(context)) {}
    Gpu(u32 type, std::nullopt_t) : CPlugFileGPU(type) {}
    ~Gpu() override { if (destroyed) ++*destroyed; }
    void SeedReady() { Publish(0xffff0300u, {{{CMwId::CreateFromLocalName("Tint"), 0x20cu}}, {{{1, 2, 3, 4}}}}); }
    int Import(CSystemFid *source) override {
        if (output) Check(*output == this, "File output pointer was not published before import");
        if (trace) {
            Check(fid && fid->ParametrizedGetLoadableFid() == source->ParametrizedGetLoadableFid(),
                  "Import ran before FID admission");
            *trace += "BI";
        }
        if (throwImport) throw std::runtime_error("import control");
        return importResult >= 0 ? importResult : CPlugFileGPU::Import(source);
    }
    void ApplyFidParameters(const Params *current, Params *collected,
                           CFastBuffer<SManuallyLoadedFid> &dependencies) override {
        if (output) Check(*output == this, "File output pointer was not retained during finalization");
        if (trace) *trace += 'P';
        CPlugFileGPU::ApplyFidParameters(current, collected, dependencies);
    }
    bool Compile(int force, std::string *) override {
        Check(ClassId() == 0x09045000u && force == 1, "Only Psh finalization compiles immediately");
        ++compiles;
        return true;
    }
};
CPlugFileGPU::Factory Factory(PlugGpuParameterContext context = {}) {
    return [context = std::move(context)](u32 type, CSystemFid *) { return std::make_unique<Gpu>(type, context); };
}
std::vector<std::string> Fields(const std::string &line) {
    std::istringstream input(line); std::vector<std::string> values; std::string value;
    while (std::getline(input, value, '\t')) values.push_back(value);
    return values;
}
void Native(const char *path) {
    std::ifstream input(path); Check(bool(input), "Missing original file lifecycle fixture");
    std::string line; unsigned loads = 0, ancestry = 0, archives = 0, constructors = 0;
    while (std::getline(input, line)) {
        if (line.empty() || line.front() == '#') continue;
        const auto row = Fields(line); const auto kind = std::stoul(row.at(1));
        Check(kind < 3, "Unknown native file kind");
        const auto type = Classes[kind];
        if (row[0] == "K") {
            const auto parent = TmnfFormat::AssetTypeArchiveCodec::Decode(std::stoul(row.at(2), nullptr, 16));
            Check(AssetAudience(parent).Accepts(TmnfFormat::AssetTypeArchiveCodec::Decode(type)) == bool(std::stoul(row.at(3))),
                  "Native Text/HLSL class ancestry mismatch"); ++ancestry;
        } else if (row[0] == "C") {
            CPlugFileGPU::FactoryScope factory(Factory());
            auto node = Codec::Create(type); auto *text = dynamic_cast<CPlugFileText *>(node.get());
            Check(text && text->Text().Length() == std::stoul(row.at(3)), "Native file constructor text mismatch");
            if (auto *gpu = dynamic_cast<CPlugFileGPU *>(node.get())) {
                const auto &source = gpu->SourceState();
                Check(gpu->Version() == std::stoul(row.at(4)) && gpu->IsReady() == bool(std::stoul(row.at(5))) &&
                      source.defineIds.size() == std::stoul(row.at(6)) && source.skipSamplers.size() == std::stoul(row.at(7)) &&
                      source.qualities.size() == std::stoul(row.at(8)) && source.extraTexCoordStart == std::stoul(row.at(9)),
                      "Native HLSL constructor state mismatch");
            }
            ++constructors;
        } else if (row[0] == "L" && kind < 2) {
            const bool cached = std::stoul(row[2]), created = std::stoul(row[3]);
            const int result = std::stoi(row[4]);
            Fixture fixture(kind ? "Source.PHlsl.Cry" : "Source.VHlsl.Txt");
            std::string trace;
            auto cachedGpu = MakeMwNod<Gpu>(type);
            if (cached) {
                fixture.source->SetAssetType(TmnfFormat::AssetTypeArchiveCodec::Decode(type));
                fixture.source->SetNod(cachedGpu.Get());
            }
            CMwNod *raw = std::stoul(row[5]) ? reinterpret_cast<CMwNod *>(std::uintptr_t{1}) : nullptr;
            CPlugFileGPU::FactoryScope factory([&](u32 actual, CSystemFid *origin) -> std::unique_ptr<CPlugFileGPU> {
                Check(actual == type && origin == fixture.source, "File factory lost its original FID/class"); trace += 'F';
                if (!created) return nullptr;
                auto gpu = std::make_unique<Gpu>(type); gpu->trace = &trace; gpu->output = &raw; gpu->importResult = result; return gpu;
            });
            Archive archive(fixture.source, Archive::Archive_Default);
            const int actual = archive.DoFidLoadFile(raw);
            CMwNodRef<CMwNod> owned(raw);
            Check(actual == std::stoi(row[6]) && bool(raw) == bool(std::stoul(row[7])), "Native failed-import output/status mismatch");
            const bool admitted = raw && raw->fid && !cached;
            Check(admitted == bool(std::stoul(row[8])), "Native file admission mismatch");
            const std::string expected = cached ? "" : row[9].substr(4, row[9].size() - 5);
            Check(trace == expected, "Native file factory/admission/import/finalization order mismatch");
            if (raw) {
                CMwNod *again = nullptr;
                Check(archive.DoFidLoadFile(again) == 1 && again == raw && trace == expected,
                      "A retained native failed-import node must be a subsequent cache hit");
            }
            ++loads;
        } else if (row[0] == "A") {
            Check(row[3] == "0" && row[4] == "1" && row[5] == "S", "Unexpected native Text::Archive contract");
            CPlugFileGPU::FactoryScope factory(Factory()); auto node = Codec::Create(type);
            std::string text = "DGbxUV1 DTwkPSkipMap_Test "; text.push_back(static_cast<char>(std::stoul(row[2])));
            text += std::string("\0\1tail\177", 7);
            CClassicBufferMemory buffer; Text(buffer, text); Nat(buffer, 0x12345678u); buffer.Reset();
            Archive archive; archive.SetArchiveBuffer(&buffer);
            Check(Codec::ReadBody(archive, *node, type) && buffer.GetCurOffset() == text.size() + 4 &&
                  dynamic_cast<CPlugFileText &>(*node).Text().String() == text, "Archived text was filtered or treated as facade chunks");
            if (auto *gpu = dynamic_cast<CPlugFileGPU *>(node.get()))
                Check(gpu->SourceState().defineIds.empty() && gpu->SourceState().skipSamplers.empty() && !gpu->IsReady(),
                      "Archived GPU strings must not run the import scanner or compiler");
            ++archives;
        }
    }
    Check(loads == 64 && ancestry == 30 && archives == 384 && constructors == 3, "Incomplete file lifecycle corpus");
    std::cout << loads << " native load cases, " << ancestry << " ancestry checks, " << constructors
              << " constructors and " << archives << " archive dispatch controls matched\n";
}
void Controls() {
    Check(!Codec::Create(Classes[0]) && !Codec::Create(Classes[1]), "Missing GPU backend was silently admitted");
    CPlugFileGPU::FactoryScope factory(Factory());
    {
        CPlugFileGPU::FactoryScope absent({});
        Check(!Codec::Create(Classes[0]), "Empty nested factory did not suppress outer backend");
    }
    Check(bool(Codec::Create(Classes[0])), "Nested factory scope did not restore its parent");
    {
        CPlugFileGPU::FactoryScope wrong([](u32, CSystemFid *) { return std::make_unique<Gpu>(Classes[1]); });
        Check(!Codec::Create(Classes[0]), "Factory stage mismatch was admitted");
    }
    {
        CPlugFileGPU::FactoryScope missing([](u32 type, CSystemFid *) { return std::make_unique<Gpu>(type, std::nullopt); });
        Check(!Codec::Create(Classes[0]) && !Codec::Create(Classes[1]), "Factory invented missing native parameter context");
    }
    {
        Fixture fixture("Reimport.PHlsl.Txt"); Gpu gpu(Classes[1]); gpu.SeedReady();
        fixture.loader.Set("DGbxUV1 DTwkPSkipMap_Diffuse ");
        Check(gpu.Import(fixture.source) == 1 && gpu.IsReady() && gpu.Version() == 0x300u &&
              gpu.FxState().values.at(0)[0] == 1 && gpu.SourceState().skipSamplers.size() == 1,
              "Reimport cleared the previously published GPU state");
        fixture.loader.unavailable = true;
        Check(!gpu.Import(fixture.source) && gpu.IsReady() && gpu.SourceState().skipSamplers.size() == 1,
              "Failed import reset declarations/readiness");
    }
    {
        Fixture fixture("Source.Psh.Txt"); fixture.loader.Set("ps.1.1\n// Decl(t2, Scale)\n");
        CMwNod *raw = nullptr;
        Check(fixture.source->LoadNode(raw) != 0, "Psh source was not admitted by the typed file loader");
        CMwNodRef<CMwNod> owner(raw); auto *gpu = dynamic_cast<Gpu *>(raw);
        Check(gpu && gpu->compiles == 1 && gpu->Version() == 0x101u &&
              gpu->Text().View() == "ps.1.1\n// Decl(t2, Scale)\n", "Psh load/finalization order changed");
        const auto type = TmnfFormat::AssetTypeArchiveCodec::Decode(0x09045000u);
        Check(type == AssetType::PlugFilePsh && AssetAudience(AssetType::PlugFileGPUP).Accepts(type) &&
              AssetAudience(AssetType::PlugFileGPU).Accepts(type) && !AssetAudience(AssetType::PlugFileGPUV).Accepts(type),
              "Psh constructor ancestry differs from 0089b070");
        CClassicBufferMemory bytes; Text(bytes, "ps.1.2\n"); bytes.Reset();
        Archive archive; archive.SetArchiveBuffer(&bytes); auto inlineGpu = Codec::Create(0x09045000u);
        Check(Codec::ReadBody(archive, *inlineGpu, 0x09045000u) &&
              dynamic_cast<Gpu &>(*inlineGpu).compiles == 0, "Inline Psh archive compiled before its pass");
    }
    for (const char *name : {"Source.Vsh.Txt", "Source.bmp", "Source.xml", "Source.hlsl"}) {
        Fixture fixture(name); CMwNod *raw = nullptr;
        Check(!fixture.source->LoadNode(raw) && !raw && fixture.loader.opens == 0, "Unsupported file type fell back to generic text");
    }
    for (bool unavailable : {false, true}) {
        Fixture fixture("Source.Text.Txt"); fixture.loader.Set(std::string("a\1b\177c\0tail", 11));
        fixture.loader.unavailable = unavailable; CMwNod *raw = nullptr;
        Check(fixture.source->LoadNode(raw) == !unavailable, "Plain text load status mismatch");
        CMwNodRef<CMwNod> owner(raw); auto *text = dynamic_cast<CPlugFileText *>(raw);
        Check(text && text->Text().String() == (unavailable ? "" : "abc"), "Plain text factory failed import/filtering");
        Check(fixture.loader.opens == 1 && fixture.loader.closes == !unavailable, "Plain text buffers were not balanced");
    }
    for (u32 type : Classes) for (bool compressed : {false, true}) {
        Fixture fixture("Inline.Gbx"); auto &bytes = fixture.loader.buffer;
        const unsigned char header[]{'G','B','X',6,0,'B','U',static_cast<unsigned char>(compressed ? 'C' : 'U'),'R'};
        bytes.WriteAll(header, sizeof header); Nat(bytes, type); Nat(bytes, 0); Nat(bytes, 1); Nat(bytes, 0);
        CClassicBufferMemory body; const std::string text("DGbxUV1 \0\1\177", 11); Text(body, text);
        if (compressed) bytes.AddCompressedBlock(body); else bytes.WriteAll(body.Data(), body.GetActualSize());
        CMwNod *raw = nullptr; Check(fixture.source->LoadNode(raw) == 1, "Typed GPU/Text root GBX did not load");
        CMwNodRef<CMwNod> owner(raw);
        Check(dynamic_cast<CPlugFileText &>(*raw).Text().String() == text && fixture.loader.closes == 1,
              "Root archive lost raw bytes or buffer ownership");
    }
    for (u32 type : Classes) for (unsigned bytes = 0; bytes < 12; ++bytes) {
        auto node = Codec::Create(type); CClassicBufferMemory buffer;
        Nat(buffer, 12); const std::string payload(bytes, 'a'); buffer.WriteAll(payload.data(), payload.size()); buffer.Reset();
        Archive archive; archive.SetArchiveBuffer(&buffer);
        Check(!Codec::ReadBody(archive, *node, type), "Truncated raw text body was admitted");
    }
    {
        Fixture fixture("Truncated.Gbx"); auto &bytes = fixture.loader.buffer;
        const unsigned char header[]{'G','B','X',6,0,'B','U','U','R'};
        bytes.WriteAll(header, sizeof header); Nat(bytes, Classes[1]); Nat(bytes, 0); Nat(bytes, 1); Nat(bytes, 0); Nat(bytes, 10);
        CMwNod *raw = reinterpret_cast<CMwNod *>(std::uintptr_t{1});
        Check(!fixture.source->LoadNode(raw) && !raw && !fixture.source->GetNod(Params::GetCurrentParameters()) &&
              fixture.loader.opens == 1 && fixture.loader.closes == 1, "GBX failure inherited the non-GBX partial-node contract");
    }
    {
        Fixture fixture("MissingChild.Gbx"); Loader childLoader; childLoader.unavailable = true;
        std::unique_ptr<CSystemFid> child(fixture.engine.GetManagerFile().CreateFidFromArchiveFlags(1));
        auto *childFid = static_cast<CSystemFidFile *>(child.get());
        childFid->SetFileName(CFastStringInt("Missing.PHlsl.Txt")); childFid->SetVirtualLoader(&childLoader, 0);
        fixture.engine.GetLocationData()->AdoptLeave(std::move(child));
        auto &bytes = fixture.loader.buffer;
        const unsigned char header[]{'G','B','X',6,0,'B','U','U','R'};
        bytes.WriteAll(header, sizeof header); Nat(bytes, 0x09056000u); Nat(bytes, 0); Nat(bytes, 2);
        Nat(bytes, 1); Nat(bytes, 0); Nat(bytes, 0);
        Nat(bytes, 1); Text(bytes, "Missing.PHlsl.Txt"); Nat(bytes, 1); Nat(bytes, 0); Nat(bytes, 0);
        unsigned created = 0, destroyed = 0;
        CPlugFileGPU::FactoryScope tracked([&](u32 type, CSystemFid *) {
            ++created; auto node = std::make_unique<Gpu>(type); node->destroyed = &destroyed; return node;
        });
        CMwNod *raw = nullptr;
        Check(!fixture.source->LoadNode(raw) && !raw, "Missing external shader unexpectedly loaded its parent");
        Check(created == 1 && destroyed == 1 && !childFid->GetNod(Params::GetCurrentParameters()),
              "Abandoned failed external reference leaked its unowned imported node");
        childFid->SetVirtualLoader(nullptr, 0);
    }
    const auto user = CMwId::CreateFromLocalName("DGbxFileUser");
    PlugGpuParameterContext context;
    context.vertexUsers.push_back({user, [](std::string &text, u32 value) { text = std::to_string(value); return true; }});
    CPlugFileGPU::FactoryScope parameterized(Factory(context));
    Fixture fixture("Parameterized.VHlsl.Txt"); fixture.loader.Set("DGbxFileUser ");
    CMwNodRef<CMwNod> variants[2];
    for (u32 i = 0; i < 2; ++i) {
        Params incoming; incoming.AddParam(Params::SParam_Id(user, 7 + i,
                AssetAudience({AssetType::PlugShader, AssetType::PlugShaderPass,
                               AssetType::PlugFileVHlsl, AssetType::PlugFileGPUP}), 0));
        Params::Scope parameters(incoming, 0);
        CMwNod *raw = nullptr; Check(fixture.source->LoadNode(raw) == 1, "Parameterized file did not load"); variants[i] = raw;
        const auto &gpu = dynamic_cast<CPlugFileGPU &>(*raw);
        Check(gpu.Compilation().definitions.size() == 1 && gpu.Compilation().definitions[0].value == std::to_string(7 + i) &&
              raw->fid->Parameters().GetParamIdValue(user) == 7 + i, "File finalization dropped a generated definition/cache parameter");
        CMwNod *again = nullptr; Check(fixture.source->LoadNode(again) == 1 && again == raw, "Parameterized file cache missed");
    }
    Check(variants[0] != variants[1] && fixture.loader.opens == 2 && fixture.loader.closes == 2,
          "Different source parameters reused one GPU instance");
    Fixture failed("Failure.PHlsl.Txt");
    {
        CPlugFileGPU::FactoryScope throwing([](u32 type, CSystemFid *) {
            auto node = std::make_unique<Gpu>(type); node->throwImport = true; return node;
        });
        CMwNod *raw = nullptr; bool threw = false;
        try { failed.source->LoadNode(raw); } catch (const std::runtime_error &) { threw = true; }
        Check(threw && !raw && !failed.source->GetNod(Params::GetCurrentParameters()), "Exceptional load left an admitted dangling node");
    }
}
}
int main(int argc, char **argv) {
    try {
        Check(argc == 2, "Expected native lifecycle fixture"); Native(argv[1]); Controls();
        std::cout << "File import/archive/cache/finalization controls passed\n"; return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
