#include "format/materials/material_node_archive_codec.h"
#include "format/materials/material_archive_schema.h"
#include "format/archive/system_archive_nod.h"
#include "engine/core/classic_buffer.h"
#include "format/archive/system_archive_node_codec.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"
#include "engine/resources/system_fid_parameter_types.h"
#include "engine/rendering/plug_material_custom_parameters.h"

#include <array>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>

namespace {
using Codec = TmnfFormat::MaterialNodeArchiveCodec;
using Archive = CSystemArchiveNod;
constexpr u32 Material = 0x09079000u, End = 0xfacade01u, Null = 0xffffffffu;
unsigned checks = 0u, failures = 0u, cases = 0u, loads = 0u, positiveFailures = 0u, positiveCases = 0u;
std::array<CSystemFidFile, 16> modelFids;
std::array<CMwNodRef<CPlugShader>, 16> modelShaders;
CPlugMaterialCustom *expectedCustom = nullptr;
bool controlLoads = false;
void Check(bool good, const char *message) {
    ++checks;
    if (!good) { if (failures < 15) std::cerr << message << '\n'; ++failures; }
}
void Word(CClassicBufferMemory &b, u32 word, unsigned size = 4u) {
    const unsigned char bytes[] = {static_cast<unsigned char>(word), static_cast<unsigned char>(word >> 8u),
        static_cast<unsigned char>(word >> 16u), static_cast<unsigned char>(word >> 24u)};
    b.WriteAll(bytes, size);
}
void String(CClassicBufferMemory &b, const std::string &s) { Word(b, s.size()); b.WriteAll(s.data(), s.size()); }
std::vector<std::string> Fields(const std::string &line) {
    std::istringstream in(line); std::string field; std::vector<std::string> values;
    while (std::getline(in, field, '\t')) values.push_back(field);
    return values;
}
std::vector<unsigned char> Unhex(const std::string &text) {
    std::vector<unsigned char> data;
    for (std::size_t i = 0; i < text.size(); i += 2) data.push_back(std::stoul(text.substr(i, 2), nullptr, 16));
    return data;
}
u32 Value(const std::vector<std::string> &row, unsigned index) { return std::stoul(row.at(index)); }
u32 DeviceWord(const CPlugMaterial::SDeviceMat &d) {
    return (static_cast<u32>(d.renderDevice.device) << 16u) | (d.renderDevice.subDevice << 8u) |
           static_cast<u32>(d.renderDevice.quality);
}
struct MemoryLoader : CSystemFid::CLoader {
    CClassicBufferMemory bytes;
    mutable unsigned opened = 0, closed = 0;
    CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode mode, int forRefs) const override {
        Check(mode == CClassicBuffer::EMode::Read && !forRefs, "material body loader open contract");
        ++opened; auto &buffer = const_cast<CClassicBufferMemory &>(bytes); buffer.Reset(); return &buffer;
    }
    void CloseBuffer(const CSystemFid *, CClassicBuffer *buffer) const override {
        Check(buffer == &bytes, "material closes its source buffer"); ++closed;
    }
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
};
void Header(CClassicBufferMemory &b, u32 count, bool compressed) {
    const unsigned char header[] = {'G','B','X',6,0,'B','U',static_cast<unsigned char>(compressed ? 'C' : 'U'),'R'};
    b.WriteAll(header, sizeof header); Word(b, Material); Word(b, 0); Word(b, count);
}
struct Fixture {
    CSystemEngine engine;
    CSystemEngine::Scope scope{engine};
    MemoryLoader loader;
    std::array<CMwNodRef<CPlugShader>, 16> shaders;
    std::array<CSystemFid *, 16> fids{};
    CSystemFidFile *source = nullptr;
    explicit Fixture(bool external = true, bool collect = false) {
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        source = Make("Material.Gbx", collect ? 1u : 9u); source->SetAssetType(AssetType::PlugMaterial);
        source->SetVirtualLoader(&loader, 0);
        if (external) for (u32 i = 0; i < 16; ++i) {
            const auto name = std::to_string(i) + ".Shader.Gbx";
            fids[i] = Make(name); fids[i]->SetAssetType(AssetType::PlugShader);
            shaders[i] = MakeMwNod<CPlugShader>(); fids[i]->SetNod(shaders[i]);
        }
    }
    ~Fixture() { source->SetVirtualLoader(nullptr, 0); }
    CSystemFidFile *Make(const std::string &name, u32 flags = 9u) {
        std::unique_ptr<CSystemFid> owned(engine.GetManagerFile().CreateFidFromArchiveFlags(flags));
        auto *fid = static_cast<CSystemFidFile *>(owned.get()); fid->SetFileName(CFastStringInt(name.c_str()));
        engine.GetLocationData()->AdoptLeave(std::move(owned)); return fid;
    }
    void References() {
        Word(loader.bytes, 32); Word(loader.bytes, 0); Word(loader.bytes, 0);
        for (u32 i = 0; i < 32; ++i) {
            Word(loader.bytes, 9); String(loader.bytes, std::to_string(i % 16) + ".Shader.Gbx");
            Word(loader.bytes, i + 1); Word(loader.bytes, i < 16); Word(loader.bytes, 0);
        }
    }
    std::unique_ptr<CMwNod> Load(CClassicBufferMemory &body, bool compressed) {
        if (compressed) loader.bytes.AddCompressedBlock(body);
        else loader.bytes.WriteAll(body.Data(), body.GetActualSize());
        CMwNod *node = nullptr; const bool success = source->LoadNode(node);
        ++positiveCases; positiveFailures += !success;
        Check(success, "typed material must load through public FID cache-miss path");
        std::unique_ptr<CMwNod> owner(node);
        Check(loader.opened == 1 && loader.closed == 1, "balanced material loader lifetime");
        if (success) { CMwNod *again = nullptr; Check(source->LoadNode(again) && again == node && loader.opened == 1,
            "material cache hit preserves exact graph identity"); }
        return owner;
    }
    u32 FidId(CSystemFid *p) const {
        if (!p) return Null;
        for (u32 i = 0; i < 16; ++i) if (p == fids[i]) return i;
        return Null - 1;
    }
    u32 ShaderId(CPlugShader *p) const {
        if (!p) return Null;
        for (u32 i = 0; i < 16; ++i) if (p == shaders[i]) return i;
        return Null - 1;
    }
};
void DeviceCase(const std::vector<std::string> &row) {
    const u32 chunk = Value(row, 1), seed = Value(row, 2);
    Fixture fixture; auto bytes = Unhex(row[3]);
    std::size_t pos = chunk == Material || chunk == Material + 3 ? 4 : 8;
    const bool fid = chunk == Material + 3 || (chunk != Material && seed % 2);
    const auto remap = [&](std::size_t at, bool useFile) {
        u32 value = bytes[at] | (bytes[at+1] << 8u) | (bytes[at+2] << 16u) | (static_cast<u32>(bytes[at+3]) << 24u);
        if (value != Null) value += useFile ? 1 : 17;
        for (unsigned i = 0; i < 4; ++i) bytes[at+i] = static_cast<unsigned char>(value >> (8u*i));
    };
    remap(pos, fid);
    if (MaterialDeviceSetHasShaderRefs(chunk)) { remap(pos+4, true); remap(pos+8, true); }
    Header(fixture.loader.bytes, 33, seed % 2); fixture.References();
    CClassicBufferMemory body; Word(body, chunk);
    if (IsMaterialDeviceSetChunk(chunk)) Word(body, Null);
    Word(body, 1); body.WriteAll(bytes.data(), bytes.size());
    if (MaterialDeviceSetHasFormats(chunk)) { Word(body, 2); Word(body, 21); Word(body, 0x31545844); }
    Word(body, End);
    auto owner = fixture.Load(body, seed % 2); auto *material = dynamic_cast<CPlugMaterial *>(owner.get());
    Check(material && Codec::Devices(*material).size() == 1, "one native device record");
    if (!material || Codec::Devices(*material).size() != 1) return;
    const auto &d = Codec::Devices(*material)[0];
    u32 expected = Value(row, 4); if ((expected >> 16u) == 3) expected &= 0xffff00ffu;
    const std::array<u32, 7> actual{{DeviceWord(d), fixture.FidId(d.ShaderSourceAt(0)), fixture.FidId(d.ShaderSourceAt(1)),
        fixture.ShaderId(d.LoadedShaderAt(0)), fixture.ShaderId(d.LoadedShaderAt(1)),
        fixture.FidId(d.ActiveShaderSource()), fixture.ShaderId(d.ActiveShader())}};
    for (unsigned i = 0; i < actual.size(); ++i) Check(actual[i] == (i ? Value(row, 4+i) : expected), "native device identity/state mismatch");
    Check(Value(row, 11) == bytes.size(), "native device consumes exact payload");
    Check(Codec::Formats(*material) == (MaterialDeviceSetHasFormats(chunk) ? std::vector<u32>{21,0x31545844} : std::vector<u32>{}),
        "material formats survive typed decoding");
}
void SurfaceCase(const std::vector<std::string> &row) {
    CClassicBufferMemory body; Word(body, Value(row, 2)); body.Reset(); Archive archive; archive.SetArchiveBuffer(&body);
    CPlugMaterial material;
    Check(Codec::ReadChunk(archive, material, Value(row, 1)), "native surface chunk read");
    Check(Codec::SurfaceFlags(material) == Value(row, 3), "native full material flags mismatch");
    Check(body.GetCurOffset() == Value(row, 4), "native surface consumed bytes");
    material.SetSurfaceMaterialId(EPlugSurfaceMaterialId_Grass);
    Check(Codec::SurfaceFlags(material) == ((Value(row, 3) & 0xffffff00u) | 2u), "surface setter preserves other native flags");
}
void SetFlags(CPlugMaterial &material, u32 value) {
    CClassicBufferMemory data; Word(data, value); data.Reset(); Archive archive; archive.SetArchiveBuffer(&data);
    Check(Codec::ReadChunk(archive, material, Material + 14), "set serialized flags");
}
struct ModelArchive : Archive {
    CMwNod *model = nullptr;
    void DoNodPtr(CMwNod *&node) override { node = model; }
};
void ModelCase(const std::vector<std::string> &row) {
    const u32 variant = Value(row, 1);
    auto model = MakeMwNod<CPlugMaterial>(); CPlugMaterial material;
    SetFlags(material, 0xb4aa00cc); SetFlags(*model, variant << 20u);
    auto fill = [&](CPlugMaterial &target, bool isModel) {
        auto &records = const_cast<std::vector<CPlugMaterial::SDeviceMat> &>(Codec::Devices(target));
        records.resize(4);
        for (u32 i = 0; i < 4; ++i) {
            auto &d = records[i]; d.renderDevice = {static_cast<EPlugRenderDevice>(i), 0xab, PlugRenderQuality_VHigh};
            if (!isModel) continue;
            d.SetShaderSourceAt(0, &modelFids[1]); d.SetShaderSourceAt(1, &modelFids[2]);
            d.SetLoadedShaderAt(0, modelShaders[6]); d.SetLoadedShaderAt(1, modelShaders[7]);
            d.SetActiveShaderSource(variant & 4 ? &modelFids[i] : nullptr);
            d.SetActiveShader(variant & 8 ? modelShaders[8].Get() : i % 2 ? modelShaders[9].Get() : nullptr);
        }
    };
    fill(material, false); fill(*model, true);
    if (variant & 1) { ModelArchive archive; archive.model = model; Check(Codec::ReadChunk(archive, material, Material+13), "model reference read"); }
    if (variant & 2) material.SetMaterialCustom(new CPlugMaterialCustom());
    expectedCustom = material.CustomMaterial(); loads = 0; controlLoads = true; material.OnNodLoaded(); controlLoads = false;
    Check(Codec::SurfaceFlags(material) == Value(row, 2), "native model flags inheritance");
    Check(bool(material.CustomMaterial()) == bool(Value(row, 3)), "native custom creation");
    Check(loads == Value(row, 4), "native only already-active devices reload");
    const auto &records = Codec::Devices(material);
    const auto id = [](const void *p, bool fid) {
        if (!p) return Null;
        for (u32 i = 0; i < 16; ++i) if (p == (fid ? static_cast<const void *>(&modelFids[i]) : modelShaders[i].Get())) return i;
        return Null - 1;
    };
    for (u32 i = 0; i < 4; ++i) {
        const auto &d = records[i];
        const u32 actual[] = {DeviceWord(d), id(d.ShaderSourceAt(0), true), id(d.ShaderSourceAt(1), true),
            id(d.LoadedShaderAt(0), false), id(d.LoadedShaderAt(1), false), id(d.ActiveShaderSource(), true), id(d.ActiveShader(), false)};
        for (u32 j = 0; j < 7; ++j) Check(actual[j] == Value(row, 5+i*7+j), "native model device copy/reload identity");
    }
    if (variant & 1) Check(material.CustomMaterial()->FidParameters().HasNonDefaultParameters(), "inherited custom collects shader parameters");
}
void ParameterCase(const std::vector<std::string> &row) {
    CPlugMaterial material; CSystemFidParameters current, collected;
    const auto id = CMwId::CreateFromLocalName("IsNight");
    if (Value(row, 1)) current.AddParam(CSystemFidParameters::SParam_Id(id, Value(row, 2), AnyAssetAudience(), 0));
    auto &records = const_cast<std::vector<CPlugMaterial::SDeviceMat> &>(Codec::Devices(material));
    records.resize(Value(row, 3));
    for (u32 i = 0; i < records.size(); ++i) {
        auto &d = records[i]; d.renderDevice = {static_cast<EPlugRenderDevice>(i), 0xab, PlugRenderQuality_VHigh};
        d.SetShaderSourceAt(0, &modelFids[i]); d.SetShaderSourceAt(1, i % 2 ? nullptr : &modelFids[i+4]);
        d.SetLoadedShaderAt(0, modelShaders[6]); d.SetLoadedShaderAt(1, modelShaders[7]);
        d.SetActiveShaderSource(&modelFids[9]); d.SetActiveShader(modelShaders[10]);
    }
    CFastBuffer<CMwNod::SManuallyLoadedFid> reports;
    material.ApplyFidParameters(&current, &collected, reports);
    CSystemFidParameters::SParam_Id queried(id, 99u, AnyAssetAudience(), 0);
    Check(collected.GetParamValue(queried) && queried.value == Value(row, 4), "native night parameter collection including default");
    Check(Value(row, 5) == 1 && Value(row, 6) == 1 && reports.GetCount() == 0, "native apply boundary calls");
    const auto identity = [](const void *p, bool fid) {
        if (!p) return Null;
        for (u32 i = 0; i < 16; ++i) if (p == (fid ? static_cast<const void *>(&modelFids[i]) : modelShaders[i].Get())) return i;
        return Null - 1;
    };
    for (u32 i = 0; i < records.size(); ++i) {
        const auto &d = records[i];
        const u32 actual[] = {DeviceWord(d), identity(d.ShaderSourceAt(0), true), identity(d.ShaderSourceAt(1), true),
            identity(d.LoadedShaderAt(0), false), identity(d.LoadedShaderAt(1), false),
            identity(d.ActiveShaderSource(), true), identity(d.ActiveShader(), false)};
        for (u32 j = 0; j < 7; ++j) Check(actual[j] == Value(row, 7+i*7+j), "native night source selection must not clear shader identities");
    }
}
void NightLoads() {
    for (u32 variant = 0; variant < 4; ++variant) {
        ++cases; Fixture fixture(true, true);
        CSystemFidParameters parameters;
        if (variant) parameters.AddParam(CSystemFidParameters::SParam_Id(
            CMwId::CreateFromLocalName("IsNight"), variant == 3 ? Null : variant-1, AnyAssetAudience(), 0));
        const CSystemFidParameters::Scope parameterScope(parameters, 0);
        Header(fixture.loader.bytes, 33, variant%2); fixture.References();
        CClassicBufferMemory body;
        for (u32 word : {Material+13,Null,1u,0x04ab0003u,1u,3u,1u,2u,0u,End}) Word(body, word);
        auto owner = fixture.Load(body, variant%2); auto *material = dynamic_cast<CPlugMaterial *>(owner.get());
        Check(material && Codec::Devices(*material).size() == 1, "parameterized material body");
        if (material && Codec::Devices(*material).size() == 1) {
            Check(Codec::Devices(*material)[0].ActiveShaderSource() == fixture.fids[variant >= 2 ? 1 : 0],
                "public LoadNode selects current night/day source during finalization");
        }
    }
}
void IdCase(const std::vector<std::string> &row) {
    const auto bytes = Unhex(row[2]); CClassicBufferMemory buffer;
    buffer.WriteAll(bytes.data(), bytes.size()); buffer.Reset(); Archive archive; archive.SetArchiveBuffer(&buffer);
    std::vector<std::string> interned;
    for (unsigned i = 0; i < 8; ++i) {
        CMwId id; archive.DoId(id); Check(archive.Good(), "native shared identifier read");
        u32 encoded = 0;
        if (id.IsLocalName() || id.IsTranslatedName()) {
            const std::string name = id.GetString(); auto found = std::find(interned.begin(), interned.end(), name);
            if (found == interned.end()) { interned.push_back(name); found = interned.end() - 1; }
            encoded = (id.IsLocalName() ? 0x40000000 : 0x80000000) | (found - interned.begin() + 1);
        } else Check(TmnfFormat::CMwIdArchiveCodec::EncodeStandalone(id, encoded), "standalone native ID encoding");
        Check(encoded == std::stoul(row[3+i], nullptr, 16), "native ID kind/reference mismatch");
    }
    Check(buffer.GetCurOffset() == Value(row, 11), "native ID stream position");
}
void LegacyCase(const std::vector<std::string> &row) {
    const auto bytes = Unhex(row[2]); Fixture fixture(false); Header(fixture.loader.bytes, 1, false);
    Word(fixture.loader.bytes, 0); Word(fixture.loader.bytes, Value(row, 1));
    fixture.loader.bytes.WriteAll(bytes.data(), bytes.size()-4); Word(fixture.loader.bytes, End);
    fixture.loader.bytes.WriteAll(bytes.data()+bytes.size()-4, 4); fixture.loader.bytes.Reset();
    Archive archive(fixture.source, Archive::Archive_Default); archive.SetArchiveBuffer(&fixture.loader.bytes);
    Check(archive.DoLoadHeader() && archive.DoLoadRef(), "legacy chunk reference setup");
    CPlugMaterial material; CMwNod *node = &material;
    const auto start = fixture.loader.bytes.GetCurOffset();
    Check(archive.DoLoadBody(node), "legacy arrays decode through real typed material body");
    Check(fixture.loader.bytes.GetCurOffset()-start == Value(row, 3)+8, "legacy arrays consume native byte count");
    CMwId id; archive.DoId(id);
    Check(archive.Good() && id.IsTranslatedName() && std::string(id.GetString()) == "Specular", "discarded arrays retain full shared identifiers");
    Check(fixture.loader.bytes.GetCurOffset()-start == Value(row, 5)+8, "post-legacy shared identifier cursor");
}
void GraphCases() {
    for (unsigned compressed = 0; compressed < 2; ++compressed) {
        ++cases; Fixture fixture(false); Header(fixture.loader.bytes, 2, compressed); Word(fixture.loader.bytes, 0);
        CClassicBufferMemory body;
        Word(body, Material+13); Word(body, 1); Word(body, Material);
        Word(body, Material+14); Word(body, 0x01e0035a); Word(body, Material+13); Word(body, Null); Word(body, 0); Word(body, 0);
        Word(body, End); Word(body, Material+15); Word(body, 0x1234abcd); Word(body, End);
        auto owner = fixture.Load(body, compressed); auto *root = dynamic_cast<CPlugMaterial *>(owner.get());
        Check(root && root->ModelMaterial() && root->CustomMaterial(), "inline material model graph finalizes");
        if (root) {
            Check(Codec::LegacyField(*root) == 0x1234abcd, "legacy field independent from surface flags");
            Check((Codec::SurfaceFlags(*root) & 0x01e00000) == 0x01e00000, "inline model contributes native render flags");
            Check(root->ModelMaterial()->SurfaceMaterialId() == static_cast<EPlugSurfaceMaterialId>(28), "legacy surface conversion survives inline load");
        }
    }
    for (u32 failure = 0; failure < 9; ++failure) {
        ++cases; Fixture fixture(false); Header(fixture.loader.bytes, 2, false); Word(fixture.loader.bytes, 0);
        CClassicBufferMemory body;
        if (failure == 0) { Word(body, Material+13); Word(body, 0); }
        if (failure == 1) { Word(body, Material+13); Word(body, 1); Word(body, Material); Word(body, Material+13); Word(body, 0); }
        if (failure == 2) { Word(body, Material+13); Word(body, Null); Word(body, Null); }
        if (failure == 3) { Word(body, Material+7); Word(body, 1); Word(body, 0x09011000); }
        if (failure == 4) { Word(body, Material+13); Word(body, Null); Word(body, 1); Word(body, 0x00040004); Word(body, 0); Word(body, Null); }
        if (failure == 5) { Word(body, Material+14); }
        if (failure == 6) { Word(body, Material+6); Word(body, 1); Word(body, 3); Word(body, 0x40000001); Word(body, 0); Word(body, 0); }
        if (failure == 7) { Word(body, Material+13); Word(body, 1); Word(body, 0x09056000); Word(body, End); }
        if (failure == 8) { Word(body, Material+1); Word(body, 1); Word(body, Material); Word(body, End); }
        Word(body, End); fixture.loader.bytes.WriteAll(body.Data(), body.GetActualSize()); CMwNod *raw = nullptr;
        Check(!fixture.source->LoadNode(raw) && raw == nullptr, "malformed/unsupported material fails closed");
        Check(fixture.loader.opened == fixture.loader.closed, "failed material closes source buffer");
    }
    for (u32 shaderSlot = 0; shaderSlot < 2; ++shaderSlot) {
        ++cases; Fixture fixture; Header(fixture.loader.bytes, 33, false); fixture.References();
        Word(fixture.loader.bytes, shaderSlot ? Material : Material+13);
        if (shaderSlot) { Word(fixture.loader.bytes, 1); Word(fixture.loader.bytes, 0); }
        Word(fixture.loader.bytes, 1); Word(fixture.loader.bytes, End);
        CMwNod *raw = nullptr;
        Check(!fixture.source->LoadNode(raw) && raw == nullptr, "FID slots cannot masquerade as model/shader nodes");
        Check(fixture.fids[0]->LoadedNode() == fixture.shaders[0], "wrong reference kind preserves external FID ownership");
    }
    for (u32 failure = 0; failure < 8; ++failure) {
        ++cases; CClassicBufferMemory buffer;
        if (failure < 2) { Word(buffer, failure ? 4 : 0); Word(buffer, 0); }
        else if (failure == 2) { Word(buffer, 3); Word(buffer, 0x40000001); }
        else if (failure == 3) { Word(buffer, 3); Word(buffer, 0x40000000); Word(buffer, Null); }
        else if (failure < 6) { Word(buffer, 1); Word(buffer, 3); String(buffer, failure == 4 ? "2147483648" : "1073741824"); }
        else if (failure == 6) { Word(buffer, 2); Word(buffer, 0x40000000); }
        else { Word(buffer, 3); Word(buffer, 1); }
        buffer.Reset(); Archive archive; archive.SetArchiveBuffer(&buffer); archive.SetWriting(failure == 7);
        CMwId id;
        if (failure == 7) {
            TmnfFormat::ArchiveIdentifierState state;
            Check(!TmnfFormat::CMwIdArchiveCodec::Read(archive, state, id), "identifier reader rejects writing mode");
        } else {
            archive.DoId(id); Check(!archive.Good(), "invalid identifier fails closed");
        }
    }
    ++cases;
    CClassicBufferMemory written, expected;
    Word(expected, 3u); Word(expected, Null);
    Archive writer; writer.SetArchiveBuffer(&written); writer.SetWriting(true);
    CMwId invalid; writer.DoId(invalid);
    Check(writer.Good() && written.IsEqualBuffer(expected), "native mode-3 invalid sentinel write");
    written.Reset(); Archive reader; reader.SetArchiveBuffer(&written);
    CMwId decoded; reader.DoId(decoded);
    Check(reader.Good() && decoded.Kind() == CMwId::IdentityKind::Invalid && written.GetCurOffset() == 8u,
        "invalid sentinel write round trip");
}
}  // namespace

CPlugShader *RealLoad(CSystemFid *, CPlugMaterialCustom *) asm("__real__ZN19CPlugMaterialCustom22ShaderLoadFromFidParamEP10CSystemFidPS_");
CPlugShader *WrapLoad(CSystemFid *fid, CPlugMaterialCustom *custom) asm("__wrap__ZN19CPlugMaterialCustom22ShaderLoadFromFidParamEP10CSystemFidPS_");
CPlugShader *WrapLoad(CSystemFid *fid, CPlugMaterialCustom *custom) {
    if (!controlLoads) return RealLoad(fid, custom);
    Check(custom && (!expectedCustom || custom == expectedCustom), "model reload custom identity"); ++loads;
    return !fid || fid == &modelFids[3] ? nullptr : fid == &modelFids[2] ? modelShaders[8].Get() : modelShaders[9].Get();
}
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    for (auto &shader : modelShaders) shader = MakeMwNod<CPlugShader>();
    std::ifstream input(argv[1]); Check(input.good(), "native fixture exists"); std::string line;
    while (std::getline(input, line)) {
        const auto row = Fields(line); ++cases;
        if (row[0] == "D") DeviceCase(row);
        else if (row[0] == "S") SurfaceCase(row);
        else if (row[0] == "M") ModelCase(row);
        else if (row[0] == "I") IdCase(row);
        else if (row[0] == "L") LegacyCase(row);
        else if (row[0] == "P") ParameterCase(row);
        else Check(false, "unknown fixture row");
    }
    GraphCases();
    NightLoads();
    std::cout << cases << " cases, " << checks << " checks, " << failures << " failures\n"
              << "Positive material load failures: " << positiveFailures << '/' << positiveCases << '\n';
    return failures ? 1 : 0;
}
