#include "format/materials/material_custom_node_archive_codec.h"
#include "format/materials/material_custom_gpu_parameter_archive_codec.h"
#include "format/archive/system_archive_nod.h"
#include "engine/core/classic_buffer.h"
#include "engine/rendering/plug_vertex_stream.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"

#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>

namespace {
using Codec = TmnfFormat::MaterialCustomNodeArchiveCodec;
using GpuCodec = TmnfFormat::MaterialCustomGpuParameterArchiveCodec;
using Archive = CSystemArchiveNod;
constexpr u32 Custom = 0x0903a000u, Material = 0x09079000u, End = 0xfacade01u, Null = 0xffffffffu;
unsigned cases = 0, checks = 0, failures = 0, positiveCases = 0, positiveFailures = 0;
bool controlled = false;
std::array<CSystemFidFile, 16> fids;
std::array<CMwNodRef<CPlugVertexStream>, 16> nodes;
void Check(bool condition, const char *message) {
    ++checks;
    if (!condition) { if (failures < 14) std::cerr << "case " << cases << ": " << message << '\n'; ++failures; }
}
void Word(CClassicBufferMemory &buffer, u32 value) {
    const unsigned char bytes[] = {static_cast<unsigned char>(value), static_cast<unsigned char>(value >> 8u),
        static_cast<unsigned char>(value >> 16u), static_cast<unsigned char>(value >> 24u)};
    buffer.WriteAll(bytes, 4);
}
void String(CClassicBufferMemory &buffer, const char *text) {
    Word(buffer, std::strlen(text)); buffer.WriteAll(text, std::strlen(text));
}
u32 Natural(Archive &archive) { unsigned long value = 0; archive.ReadNatural(&value, 1, 0); return value; }
std::vector<std::string> Fields(const std::string &line) {
    std::istringstream in(line); std::string field; std::vector<std::string> out;
    while (std::getline(in, field, '\t')) out.push_back(field);
    return out;
}
std::vector<unsigned char> Unhex(const std::string &hex) {
    std::vector<unsigned char> data;
    for (std::size_t i = 0; i < hex.size(); i += 2) data.push_back(std::stoul(hex.substr(i, 2), nullptr, 16));
    return data;
}
u32 Id(const CMwId &id) { u32 value = Null; Check(id.TryGetNumber(value), "numeric archive ID preserved"); return value; }
u32 FidId(const CSystemFid *fid) {
    if (!fid) return Null;
    for (u32 i = 0; i < fids.size(); ++i) if (fid == &fids[i]) return i;
    return Null - 1;
}
struct MemoryLoader : CSystemFid::CLoader {
    CClassicBufferMemory bytes;
    mutable unsigned opened = 0, closed = 0;
    CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode mode, int refs) const override {
        Check(mode == CClassicBuffer::EMode::Read && !refs, "custom body open contract");
        ++opened; auto &buffer = const_cast<CClassicBufferMemory &>(bytes); buffer.Reset(); return &buffer;
    }
    void CloseBuffer(const CSystemFid *, CClassicBuffer *buffer) const override {
        Check(buffer == &bytes, "custom source buffer identity"); ++closed;
    }
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
};
struct Fixture {
    CSystemEngine engine;
    CSystemEngine::Scope scope{engine};
    MemoryLoader loader;
    CSystemFidFile *source;
    std::unique_ptr<CMwNod> owner;
    Fixture(u32 type, u32 count, bool compressed) {
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        std::unique_ptr<CSystemFid> owned(engine.GetManagerFile().CreateFidFromArchiveFlags(9));
        source = static_cast<CSystemFidFile *>(owned.get()); source->SetFileName(CFastStringInt("Custom.Gbx"));
        engine.GetLocationData()->AdoptLeave(std::move(owned)); source->SetVirtualLoader(&loader, 0);
        const unsigned char header[] = {'G','B','X',6,0,'B','U',static_cast<unsigned char>(compressed ? 'C' : 'U'),'R'};
        loader.bytes.WriteAll(header, sizeof header); Word(loader.bytes, type); Word(loader.bytes, 0); Word(loader.bytes, count);
    }
    ~Fixture() { owner.reset(); source->SetVirtualLoader(nullptr, 0); }
    CMwNod *Load(CClassicBufferMemory &body, bool compressed, bool positive = true) {
        if (compressed) loader.bytes.AddCompressedBlock(body); else loader.bytes.WriteAll(body.Data(), body.GetActualSize());
        CMwNod *raw = nullptr; const bool good = source->LoadNode(raw); owner.reset(raw);
        if (positive) {
            ++positiveCases; positiveFailures += !good;
            Check(good, "public custom-material load succeeds");
        } else Check(!good && !raw, "invalid custom material fails closed");
        Check(loader.opened == 1 && loader.closed == 1, "balanced custom body loader lifetime");
        if (good) {
            CMwNod *again = nullptr; Check(source->LoadNode(again) && again == raw && loader.opened == 1,
                "custom cache hit preserves identity");
        }
        return raw;
    }
};
std::vector<u32> Snapshot(CPlugMaterialCustom &custom) {
    const auto state = Codec::StateWords(custom); std::vector<u32> words(state.begin(), state.end());
    auto &skips = custom.SkipSamplerParameters(); words.push_back(skips.size());
    for (auto &skip : skips) { words.push_back(Id(skip.samplerId)); words.push_back(skip.skip); }
    auto &bitmaps = custom.BitmapParameters(); words.push_back(bitmaps.size());
    for (auto &bitmap : bitmaps) { words.push_back(Id(bitmap.samplerId)); words.push_back(FidId(bitmap.bitmapFid)); }
    for (auto *parameters : {&custom.VertexGpuFxParameters(), &custom.PixelGpuFxParameters()}) {
        words.push_back(parameters->size());
        for (const auto &parameter : *parameters) {
            const auto shape = GpuCodec::EncodeShape(parameter);
            words.push_back(Id(parameter.Id()));
            words.push_back((shape.registerCount << 5u) | (shape.componentCount << 2u) |
                (shape.archiveFlag1 ? 2u : 0u) | parameter.IsDefault());
            std::unique_ptr<CSystemFidParameters::SParam> cloned(parameter.Duplicate());
            const auto &copy = static_cast<const CPlugMaterialCustom::SGpuFx &>(*cloned);
            const auto copied = GpuCodec::EncodeShape(copy);
            Check(copied.componentCount == shape.componentCount && copied.registerCount == shape.registerCount &&
                copied.archiveFlag1 == shape.archiveFlag1 && copy.Id() == parameter.Id() && copy.IsDefault() == parameter.IsDefault(),
                "native GPU copy preserves shape, opaque flag, default and ID");
            for (u32 r = 0; r < shape.registerCount; ++r) {
                Check(std::memcmp(copy.RegisterAt(r).data(), parameter.RegisterAt(r).data(), 16) == 0,
                    "native GPU copy preserves all register bits");
                for (float scalar : parameter.RegisterAt(r)) { u32 value; std::memcpy(&value, &scalar, 4); words.push_back(value); }
            }
        }
    }
    const auto functions = Codec::FunctionFids(custom); words.push_back(functions.size());
    for (auto *fid : functions) words.push_back(FidId(fid));
    return words;
}
void NativeCase(const std::vector<std::string> &row) {
    const u32 chunk = std::stoul(row[1]); const auto input = Unhex(row[2]);
    const bool oldNode = chunk == Custom+2;
    const u32 nodeIndex = oldNode ? u32(input[0]) | (u32(input[1]) << 8u) |
        (u32(input[2]) << 16u) | (u32(input[3]) << 24u) : Null;
    Fixture fixture(Custom, nodeIndex == Null ? 1 : 2, cases%2);
    if (nodeIndex != Null && nodeIndex%2 == 0) {
        auto &fid = fids.at(nodeIndex); fid.SetFileName(CFastStringInt("Function.Gbx"));
        fixture.engine.GetLocationData()->AddLeave(&fid); fid.SetNod(nodes.at(nodeIndex));
        Word(fixture.loader.bytes, 1); Word(fixture.loader.bytes, 0); Word(fixture.loader.bytes, 0);
        Word(fixture.loader.bytes, fid.ArchiveFlags()); String(fixture.loader.bytes, "Function.Gbx");
        Word(fixture.loader.bytes, 1); Word(fixture.loader.bytes, 0); Word(fixture.loader.bytes, 0);
    } else Word(fixture.loader.bytes, 0);
    CClassicBufferMemory body; if (chunk != 0) Word(body, chunk);
    if (chunk == Custom+9) { Word(body, 0x534b4950); Word(body, input.size()); }
    if (nodeIndex != Null) {
        Word(body, 1);
        if (nodeIndex%2) { Word(body, 0x09056000); Word(body, End); }
    } else body.WriteAll(input.data(), input.size());
    Word(body, End);
    controlled = true; auto *custom = dynamic_cast<CPlugMaterialCustom *>(fixture.Load(body, cases%2)); controlled = false;
    if (!custom) return;
    Check(std::stoul(row[3]) == input.size(), "native chunk consumes exact input");
    std::vector<u32> expected;
    for (std::size_t i = 4; i < row.size(); ++i) expected.push_back(std::stoul(row[i]));
    for (u32 i = 0; i < expected[5]; ++i) expected[7+i*2] = expected[7+i*2] != 0;
    const auto actual = Snapshot(*custom);
    Check(actual == expected, "native custom field/register/reference snapshot");
    custom->UpdateFidParameters();
    CPlugMaterialCustom::SParamFuncShader functions;
    const bool found = custom->FidParameters().GetParamValue(functions);
    Check(found == !Codec::FunctionFids(*custom).empty(), "function parameter presence follows native count, not non-null count");
    if (found) Check(functions.Fids() == Codec::FunctionFids(*custom), "nullable function identities survive parameter collection");
    for (auto *parameters : {&custom->VertexGpuFxParameters(), &custom->PixelGpuFxParameters()}) {
        for (const auto &parameter : *parameters) {
            CPlugMaterialCustom::SGpuFx queried; queried.CopyFrom(parameter);
            Check(bool(custom->FidParameters().GetParamValue(queried)) == !parameter.IsDefault(),
                "native legacy/default GPU inclusion");
        }
    }
}
void FunctionCase(const std::vector<std::string> &row) {
    std::size_t field = 1;
    const bool differentCategory = std::stoul(row[field++]) != 0;
    auto read = [&]() {
        std::vector<CSystemFid *> values(std::stoul(row[field++]));
        for (auto &value : values) {
            const u32 id = std::stoul(row[field++]); value = id == Null ? nullptr : &fids.at(id);
        }
        return values;
    };
    CPlugMaterialCustom::SParamFuncShader left, right;
    left.SetFids(read()); right.SetFids(read());
    int same = -1, different = -1;
    if (differentCategory) {
        CPlugMaterialCustom::SGpuFx other; left.Compare(other, same, different);
    } else left.Compare(right, same, different);
    Check(left.IsDefault() == int(std::stoul(row[field++])), "native nullable function default");
    Check(same == int(std::stoul(row[field++])), "native function equality compares FID slots");
    Check(different == int(std::stoul(row[field++])), "native function comparison category");
}
void FullGraphs() {
    for (u32 compressed = 0; compressed < 2; ++compressed) {
        ++cases; Fixture fixture(Material, 3, compressed);
        std::unique_ptr<CSystemFid> owned(fixture.engine.GetManagerFile().CreateFidFromArchiveFlags(9));
        auto *bitmap = static_cast<CSystemFidFile *>(owned.get());
        bitmap->SetFileName(CFastStringInt("Bitmap.Gbx"));
        fixture.engine.GetLocationData()->AdoptLeave(std::move(owned));
        Word(fixture.loader.bytes, 1); Word(fixture.loader.bytes, 0); Word(fixture.loader.bytes, 0);
        Word(fixture.loader.bytes, 9); String(fixture.loader.bytes, "Bitmap.Gbx");
        Word(fixture.loader.bytes, 2); Word(fixture.loader.bytes, 1); Word(fixture.loader.bytes, 0);
        CClassicBufferMemory body;
        for (u32 value : {Material+7,1u,Custom,Custom+6,1u,3u,66u,0u,2u,
                Custom+4,3u,2u,Null,2u,Custom+10,1u,67u,0u,2u,1u,0u,End,End}) Word(body, value);
        auto *material = dynamic_cast<CPlugMaterial *>(fixture.Load(body, compressed));
        Check(material && material->CustomMaterial(), "real inline custom material graph");
        if (!material || !material->CustomMaterial()) continue;
        auto &custom = *material->CustomMaterial();
        Check(custom.BitmapParameters()[0].bitmapFid == bitmap, "real external bitmap FID identity");
        Check(Codec::FunctionFids(custom) == std::vector<CSystemFid *>({bitmap,nullptr,bitmap}), "real nullable function FID slots");
        const auto shape = GpuCodec::EncodeShape(custom.VertexGpuFxParameters()[0]);
        Check(shape.componentCount == 0 && shape.registerCount == 2 && shape.archiveFlag1, "zero-component GPU shape through nested archive");
        CPlugMaterialCustom::SParamFuncShader functions;
        Check(custom.FidParameters().GetParamValue(functions) && functions.Fids() == Codec::FunctionFids(custom),
            "SetMaterialCustom builds native function parameters");
        fixture.owner.reset();
    }
    for (u32 bad = 0; bad < 9; ++bad) {
        ++cases; Fixture fixture(Custom, 1, false); Word(fixture.loader.bytes, 0); CClassicBufferMemory body;
        if (bad == 0) { Word(body, Custom+10); Word(body, 1); Word(body, 3); Word(body, 66); Word(body, 5); Word(body, 1); Word(body, 0); }
        if (bad == 1) { Word(body, Custom+10); Word(body, 1); Word(body, 3); Word(body, 66); Word(body, 1); Word(body, 1024); Word(body, 0); }
        if (bad == 2) { Word(body, Custom+6); Word(body, Null); }
        if (bad == 3) { Word(body, Custom+9); Word(body, 0); Word(body, 12); Word(body, 0); Word(body, 0); Word(body, 0); }
        if (bad == 4) { Word(body, Custom+9); Word(body, 0x534b4950); Word(body, 13); Word(body, 0); Word(body, 0); Word(body, 0); }
        if (bad == 5) { Word(body, Custom+13); }
        if (bad == 6) { Word(body, Custom+12); Word(body, 1); Word(body, 3); Word(body, 0x40000001); Word(body, 1); }
        if (bad == 7) { Word(body, Custom+4); Word(body, 1); Word(body, 0); }
        if (bad == 8) { Word(body, Custom+2); Word(body, 0); }
        Word(body, End); fixture.Load(body, false, false);
    }
}
void LegacyFunctionApi() {
    ++cases; CPlugMaterialCustom::SParamFuncShader functions;
    functions.functionShaderFids.emplace_back(fids[0]);
    Check(functions.Fids() == std::vector<CSystemFid *>({&fids[0]}), "legacy writable function API unchanged");
    functions.SetFids({&fids[0], nullptr, &fids[1], nullptr});
    Check(functions.functionShaderFids.size() == 2 && functions.Fids().size() == 4, "non-null API projection preserves null slots");
    CPlugMaterialCustom::SParamFuncShader copy; copy.CopyFrom(functions);
    Check(copy.Fids() == functions.Fids(), "nullable function copy");
    functions.functionShaderFids.pop_back();
    Check(functions.Fids() == std::vector<CSystemFid *>({&fids[0]}), "legacy list edits replace old projection");
    functions.SetFids({nullptr});
    Check(!functions.IsDefault(), "all-null nonempty function list is not native default");
    functions.SetFids({}); Check(functions.IsDefault(), "explicit nullable list clear");
}
}  // namespace
void RealFid(Archive *, CSystemFid *&) asm("__real__ZN17CSystemArchiveNod5DoFidERP10CSystemFid");
void WrapFid(Archive *archive, CSystemFid *&fid) asm("__wrap__ZN17CSystemArchiveNod5DoFidERP10CSystemFid");
void WrapFid(Archive *archive, CSystemFid *&fid) {
    if (!controlled) { RealFid(archive, fid); return; }
    const u32 index = Natural(*archive); fid = index == Null ? nullptr : &fids.at(index);
}
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    for (u32 i = 0; i < nodes.size(); ++i) { nodes[i] = MakeMwNod<CPlugVertexStream>(); nodes[i]->fid = i%2 ? nullptr : &fids[i]; }
    std::ifstream input(argv[1]); Check(input.good(), "native custom trace exists"); std::string line;
    while (std::getline(input, line)) {
        ++cases; const auto fields = Fields(line);
        if (fields[0] == "P") FunctionCase(fields); else NativeCase(fields);
    }
    FullGraphs(); LegacyFunctionApi();
    std::cout << cases << " cases, " << checks << " checks, " << failures << " failures\n"
              << "Positive custom load failures: " << positiveFailures << '/' << positiveCases << '\n';
    return failures ? 1 : 0;
}
