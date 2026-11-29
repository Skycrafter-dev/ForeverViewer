#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fid_memory.h"
#include "engine/resources/system_fid_parameter_types.h"
#include "engine/resources/system_fids.h"
#include "engine/rendering/plug_shader.h"
#include "format/archive/system_archive_nod.h"
#include "format/materials/bitmap_archive_codec.h"

#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>

namespace {
using Archive = CSystemArchiveNod;
using Codec = TmnfFormat::BitmapArchiveCodec;
using Bytes = std::vector<unsigned char>;
std::size_t checks = 0u, failures = 0u, tables = 0u, cachedLoads = 0u, loads = 0u, clones = 0u, reloads = 0u;
std::map<std::string, std::size_t> fields;
std::string record;
void Check(bool value, const char *field) {
    ++checks;
    if (!value) {
        ++fields[field];
        if (++failures <= 16u) std::cerr << record << ": " << field << '\n';
    }
}
void Require(bool value, const char *field) { if (!value) throw std::runtime_error(record + ": " + field); }
u32 Refs(CMwNod *node) {
    if (node == nullptr) return 0u;
    const u32 result = node->MwForceRef(1u); node->MwForceRef(result); return result;
}
CMwId Id(u32 value) { CMwId id; id.SetNumber(value); return id; }
void AddId(CSystemFidParameters &parameters, u32 value) {
    parameters.AddParam(CSystemFidParameters::SParam_Id(Id(100u), value, AnyAssetAudience(), 0));
}
Bytes Hex(const std::string &text) {
    if (text == "-") return {};
    Require(text.size() % 2u == 0u, "hex extent"); Bytes bytes;
    for (std::size_t i = 0u; i < text.size(); i += 2u) bytes.push_back(std::stoul(text.substr(i, 2u), nullptr, 16));
    return bytes;
}
struct Row {
    std::istringstream stream;
    explicit Row(const std::string &line) : stream(line) {}
    u32 Next() { u32 value = 0u; Require(bool(stream >> std::hex >> value), "state field"); return value; }
    void Equal(u32 value, const char *field) { Check(value == Next(), field); }
    std::string Token() { std::string value; Require(bool(stream >> value), "fixture token"); return value; }
    void Wide(const CFastStringInt &value, const char *field) {
        const auto token = Token(); std::u16string expected;
        if (token != "-") {
            Require(token.size() % 4u == 0u, "wide extent");
            for (std::size_t i = 0u; i < token.size(); i += 4u) expected.push_back(std::stoul(token.substr(i, 4u), nullptr, 16));
        }
        Check(value.String() == expected, field);
    }
};
void Equal(const CClassicBufferMemory &buffer, const std::string &expected, const char *field) {
    const auto bytes = Hex(expected); Check(buffer.GetActualSize() == bytes.size(), field);
    if (buffer.GetActualSize() == bytes.size())
        for (std::size_t i = 0u; i < bytes.size(); ++i) Check(buffer.Data()[i] == bytes[i], field);
}
std::unique_ptr<CPlugBitmap> Load(const std::string &hex) {
    const auto bytes = Hex(hex); CClassicBufferMemory buffer;
    buffer.WriteAll(bytes.data(), bytes.size()); buffer.Reset();
    CSystemFidMemory fid; Archive archive(&fid, Archive::Archive_Default); archive.SetArchiveBuffer(&buffer);
    Require(archive.DoLoadHeader() && archive.DoLoadRef(), "inline header/references");
    auto result = std::make_unique<CPlugBitmap>(); CMwNod *node = result.get();
    Require(archive.DoLoadBody(node), "inline body"); return result;
}
struct Fixture {
    std::unique_ptr<CSystemEngine> engine = std::make_unique<CSystemEngine>();
    std::unique_ptr<Archive::EngineScope> scope = std::make_unique<Archive::EngineScope>(*engine);
    explicit Fixture(const char *path = "Z:\\TMUF\\", bool populate = true) {
        engine->SetLocationDataShortName(CFastStringInt(""));
        CSystemFidsDrive *drive = nullptr; CFastStringInt relative;
        Require(engine->FindDriveAndRelName(CFastStringInt(":resource:\\"), drive, relative) != 0 && drive, "resource drive");
        drive->SetDriveName(CFastStringInt(path));
        if (populate) engine->LoadResourceTable();
    }
    CSystemFidFile *Fid(u32 index) { return engine->GetFidFromResource(0x40000000u + index); }
    CMwNod *Cached(u32 index) { return engine->GetResourceFromId(0x40000000u + index); }
    void Destroy() { scope.reset(); engine.reset(); }
};
std::unique_ptr<CSystemFidFile> File(CSystemFids &location, const char *name, CMwNod *node) {
    auto fid = std::make_unique<CSystemFidFile>(); fid->SetFileName(CFastStringInt(name)); location.AddLeave(fid.get());
    fid->SetNod(node); fid->SetAssetType(AssetType::PlugBitmap); return fid;
}
struct Loader : CSystemFid::CLoader {
    mutable CClassicBufferMemory buffer;
    bool fail = false;
    mutable u32 opens = 0u, closes = 0u, mask = 0u;
    mutable std::array<u32, 5u> values{};
    Loader(const std::string &bytes, bool fail) : fail(fail) {
        const auto data = Hex(bytes); buffer.WriteAll(data.data(), data.size());
    }
    CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode mode, int) const override {
        Check(mode == CClassicBuffer::EMode::Read, "read-only resource loader"); ++opens;
        for (u32 i = 0u; i < values.size(); ++i) {
            CSystemFidParameters::SParam_Id value(Id(100u + i), 0u, AnyAssetAudience(), 0);
            mask |= static_cast<u32>(CSystemFidParameters::GetCurrentParameters().GetParamValue(value)) << i;
            values[i] = value.value;
        }
        if (fail) return nullptr;
        buffer.Reset(); return &buffer;
    }
    void CloseBuffer(const CSystemFid *, CClassicBuffer *value) const override {
        Check(value == &buffer, "closed resource buffer identity"); ++closes;
    }
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
    void State(Row &row) const {
        row.Equal(opens, "loader opens"); row.Equal(closes, "loader closes"); row.Equal(mask, "loader parameter mask");
        for (u32 value : values) row.Equal(value, "loader parameter value");
    }
};
void Table(Row &row, u32 pass, u32 index) {
    const char *paths[]{"Z:\\TMUF\\", "PackRoot", "X:\\Media\\", ""}; Require(pass < 4u, "table pass");
    Fixture fixture(paths[pass]); auto *fid = fixture.Fid(index);
    const bool present = row.Next() != 0u; Check((fid != nullptr) == present, "resource slot presence");
    if (!present) { ++tables; return; } Require(fid != nullptr, "resource slot");
    row.Equal(Refs(fid), "unretained table FID"); row.Equal(fid->ArchiveFlags(), "resource flags");
    const u32 nativeIndex = row.Next(); Check(fixture.Fid(nativeIndex) == fid, "resource index");
    row.Wide(fid->FileName(), "resource basename"); CFastStringInt name;
    fid->GetFullName(name, 0, 0); row.Wide(name, "resource physical path");
    fid->GetFullName(name, 1, 0); row.Wide(name, "resource logical path");
    row.Equal(fixture.engine->FindFidResource(fid) == fid, "resource lookup"); row.Equal(fixture.Cached(index) == nullptr, "empty resource cache"); ++tables;
}
void Cached(Row &row, u32 index, u32 route) {
    Fixture fixture; auto *fid = fixture.Fid(index); Require(fid != nullptr, "cached resource FID");
    CMwNodRef<CPlugBitmap> source(new CPlugBitmap), variant;
    fid->SetNod(source.Get()); fid->SetAssetType(AssetType::PlugBitmap); Loader loader("-", true); fid->SetVirtualLoader(&loader, 0u);
    CSystemFidParameters current;
    if (route) { AddId(fid->Parameters(), route == 3u ? 0u : 7u); AddId(current, route == 2u ? 7u : 99u); }
    if (route == 3u) {
        variant.MwSetNod(new CPlugBitmap); auto child = File(*fid->Location(), "Variant.Gbx?7", variant.Get());
        AddId(child->Parameters(), 99u); fid->ParametrizedAddFid(child.release());
    }
    {
        CSystemFidParameters::Scope frame(current, 0);
        auto *selected = fid->GetNod(CSystemFidParameters::GetCurrentParameters());
        row.Equal(selected == source.Get() ? 1u : selected == variant.Get() && variant ? 2u : 0u, "parameterized comparison selection");
        CMwNod *result = nullptr; row.Equal(Archive::LoadResource(0x40000000u + index, result), "public cached load result");
        row.Equal(result == source.Get(), "raw cached node identity"); row.Equal(fixture.Cached(index) == source.Get(), "raw cache accessor");
        row.Equal(Refs(source.Get()), "cached node references"); row.Equal(Refs(variant.Get()), "variant node references");
        row.Equal(Refs(fid), "cached FID references"); loader.State(row);
        row.Equal(CSystemFidParameters::ActiveScopeCount(), "cached parameter stack");
        source.MwSetNod(nullptr); variant.MwSetNod(nullptr); row.Equal(fixture.Cached(index) == nullptr, "dead cached node unbound");
    }
    fixture.Destroy(); ++cachedLoads;
}
void Imported(Row &row, u32 index, u32 mode) {
    const auto input = row.Token(); Fixture fixture; auto *fid = fixture.Fid(index); Require(fid != nullptr, "import resource FID");
    Loader loader(input, (mode >> 1u) & 1u); fid->SetVirtualLoader(&loader, 0u);
    CSystemFidParameters current;
    if (mode & 4u) {
        for (u32 i = 0u; i < 2u; ++i)
            current.AddParam(CSystemFidParameters::SParam_Id(Id(100u + i), mode & 1u ? 99u : 0u,
                    AssetAudience(i ? AssetType::PlugShader : AssetType::PlugBitmap), 0));
    } else if (mode & 1u) AddId(current, 99u);
    {
        CSystemFidParameters::Scope frame(current, 0);
        CMwNod *first = nullptr, *second = nullptr;
        row.Equal(Archive::LoadResource(0x40000000u + index, first), "public uncached load result");
        std::unique_ptr<CMwNod> owner(first);
        row.Equal(first != nullptr, "published imported node"); row.Equal(Refs(first), "unretained imported node");
        row.Equal(first && first->fid == fid, "imported FID identity"); row.Equal(first && fixture.Cached(index) == first, "imported raw cache");
        const auto saved = row.Token();
        if (first) {
            auto *bitmap = dynamic_cast<CPlugBitmap *>(first); Require(bitmap != nullptr, "imported bitmap type");
            CClassicBufferMemory bytes; Check(Codec::WriteMemory(bytes, *bitmap), "imported bitmap write"); Equal(bytes, saved, "native imported bitmap bytes");
        } else Check(saved == "-", "failed import has no bytes");
        loader.State(row);
        row.Equal(Archive::LoadResource(0x40000000u + index, second), "repeated resource load result");
        row.Equal(first && second == first, "repeated resource node identity"); loader.State(row);
        if (second && second != first) delete second;
        owner.reset(); row.Equal(fixture.Cached(index) == nullptr, "imported node teardown");
        row.Equal(CSystemFidParameters::ActiveScopeCount(), "import parameter stack");
    }
    fixture.Destroy(); ++loads;
}
u32 Identity(const CPlugBitmap *value, const CPlugBitmap *source, const CPlugBitmap *swap, const CPlugBitmap *copy) {
    return !value ? 0u : value == source ? 1u : value == swap ? 2u : value == copy ? 3u : 4u;
}
void CloneState(Row &row, CPlugBitmap *source, CPlugBitmap *swap, CPlugBitmap *copy) {
    for (auto *node : {source, swap, copy}) {
        row.Equal(Refs(node), "bitmap references");
        const auto flags = node ? node->NativeFlags() : std::array<u32, 3u>{};
        for (u32 value : flags) row.Equal(value, "bitmap flags");
        row.Equal(node ? Identity(node->BitmapShareSize(), source, swap, copy) : 0u, "size-sharing identity");
        auto *image = node ? node->Image() : nullptr; row.Equal(Refs(image), "image references");
        row.Equal(image ? Identity(image->BitmapOwner(), source, swap, copy) : 0u, "image owner identity");
    }
}
void Clone(Row &row, u32 index, u32 seed) {
    const auto input = row.Token(), expected = row.Token(), after = row.Token(), cloned = row.Token();
    Fixture fixture; CMwNodRef<CPlugBitmap> source(Load(input).release()); auto *swap = source->ShaderPayload()->BitmapToSwap();
    Require(swap != nullptr, "source swap"); auto *swapFid = fixture.Fid(index); swapFid->SetNod(swap); swapFid->SetAssetType(AssetType::PlugBitmap);
    auto *shader = new CPlugShader; auto *shaderFid = fixture.Fid(29u); shaderFid->SetNod(shader); shaderFid->SetAssetType(AssetType::PlugShader);
    source->ShaderPayload()->SetShader(shader);
    std::unique_ptr<CSystemFidFile> rootFid;
    if (seed & 2u) rootFid = File(*fixture.engine->GetLocationData(), "Source.Gbx", source.Get());
    CClassicBufferMemory bytes; Check(Codec::WriteMemory(bytes, *source), "resource graph write"); Equal(bytes, expected, "native resource graph bytes");
    CMwNod *raw = source.Get(); Check(Archive::Duplicate(raw, 0) != 0, "public resource clone availability");
    Require(raw != source.Get(), "resource clone identity"); std::unique_ptr<CMwNod> owner(raw);
    auto *copy = dynamic_cast<CPlugBitmap *>(raw); Require(copy != nullptr, "resource clone type");
    CClassicBufferMemory sourceAfter, copyAfter; Check(Codec::WriteMemory(sourceAfter, *source), "source reserialization");
    Equal(sourceAfter, after, "native source after clone bytes"); Check(Codec::WriteMemory(copyAfter, *copy), "copy reserialization");
    Equal(copyAfter, cloned, "native resource clone bytes");
    row.Equal(copy->ShaderPayload()->BitmapToSwap() == swap, "resource swap alias");
    row.Equal(copy->ShaderPayload()->ShaderFid() == shaderFid, "resource shader FID");
    row.Equal(copy->ShaderPayload()->CachedShader() == nullptr, "uncopied shader cache");
    row.Equal(source->fid == rootFid.get(), "source root FID preserved"); CloneState(row, source.Get(), swap, copy);
    owner.reset(); CloneState(row, source.Get(), swap, nullptr);
    CMwNodRef<CPlugFileGen> image(new CPlugFileGen); const u32 sizes[]{4u, 8u, 16u, 5u, 7u};
    image->GenPixels(sizes[(seed + 7u) % 5u], 4u, 4u, 0u, 1u);
    std::unique_ptr<CPlugBitmap> instance(source->CreateBitmapInstanceFromNewImage(image.Get()));
    Require(instance != nullptr && instance.get() != source.Get(), "resource image instance");
    row.Equal(instance->Image() == image.Get(), "replacement image identity"); row.Equal(Refs(image.Get()), "replacement references");
    CloneState(row, source.Get(), swap, instance.get()); instance.reset();
    row.Equal(Refs(image.Get()), "replacement teardown references"); row.Equal(image->BitmapOwner() == nullptr, "replacement owner cleared");
    CloneState(row, source.Get(), swap, nullptr); ++clones;
}
void Reload(Row &row, u32 index) {
    Fixture fixture; auto *old = fixture.Fid(index); CMwNodRef<CPlugBitmap> source(new CPlugBitmap); old->SetNod(source.Get());
    fixture.engine->LoadResourceTable(); auto *next = fixture.Fid(index);
    row.Equal(old != next, "reload creates a new FID"); row.Equal(old->Location() == next->Location(), "reload reuses folder");
    row.Equal(fixture.engine->FindFidResource(old) == next, "reload index resolves latest entry"); row.Equal(fixture.Cached(index) == nullptr, "reload starts uncached");
    row.Equal(old->LoadedNode() == source.Get(), "reload retains old binding"); row.Equal(source->fid == old, "reload retains old node FID");
    row.Equal(Refs(old), "old FID remains unretained"); row.Equal(Refs(next), "new FID remains unretained");
    fixture.Destroy(); row.Equal(source->fid == nullptr, "resource teardown unbinds node"); row.Equal(Refs(source.Get()), "resource teardown does not release node"); ++reloads;
}
void Boundaries() {
    record = "boundaries"; Fixture fixture("", false); CMwNod *node = reinterpret_cast<CMwNod *>(1u);
    Check(fixture.Fid(2u) == nullptr, "uninitialized table has no FIDs");
    Check(Archive::LoadResource(0x40000002u, node) == 0 && node == nullptr, "uninitialized resource load rejected");
    fixture.engine->LoadResourceTable();
    for (u32 id : {0u, 2u, 0x40000000u, 0x40000001u, 0x4000002cu, 0x4000002du, 0x80000002u, 0xc0000002u, 0xffffffffu}) {
        Check(fixture.engine->GetFidFromResource(id) == nullptr, "invalid or empty resource ID");
        Check(fixture.engine->GetResourceFromId(id) == nullptr, "invalid resource cache lookup");
        node = reinterpret_cast<CMwNod *>(1u); Check(Archive::LoadResource(id, node) == 0 && node == nullptr, "invalid resource load rejected");
    }
    if constexpr (sizeof(unsigned long) > 4u) {
        node = reinterpret_cast<CMwNod *>(1u);
        Check(Archive::LoadResource(static_cast<unsigned long>(0x140000002ull), node) == 0 && node == nullptr,
                "wide resource ID cannot alias a valid slot");
    }
    fixture.Destroy(); node = reinterpret_cast<CMwNod *>(1u);
    Check(Archive::LoadResource(0x40000002u, node) == 0 && node == nullptr, "missing engine rejected");
}
}
int main(int argc, char **argv) {
    try {
        Require(argc == 2, "fixture argument"); std::ifstream input(argv[1]); Require(bool(input), "fixture open");
        std::string line;
        while (std::getline(input, line)) {
            if (line.empty() || line[0] == '#') continue;
            Row row(line); char tag; u32 first, second, third; row.stream >> tag >> first;
            record = std::string(1u, tag) + ':' + std::to_string(first);
            if (tag == 'T') { row.stream >> second; Table(row, first, second); }
            else if (tag == 'C') { row.stream >> second; Cached(row, first, second); }
            else if (tag == 'L') { row.stream >> second >> third; Imported(row, first, third); }
            else if (tag == 'B') { row.stream >> second; Clone(row, first, second); }
            else if (tag == 'R') Reload(row, first);
            else Require(false, "record type");
            std::string extra; Require(!(row.stream >> extra), "fixture exhausted");
        }
        Require(tables == 180u && cachedLoads == 168u && loads == 416u && clones == 416u && reloads == 42u, "complete native corpus");
        Boundaries();
        for (const auto &[field, count] : fields) std::cerr << field << ": " << count << '\n';
        std::cout << "tables=" << tables << " cached=" << cachedLoads << " loads=" << loads << " clones=" << clones << " reloads=" << reloads
                  << " checks=" << checks << " mismatches=" << failures << '\n';
        return failures ? 1 : 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 2; }
}
