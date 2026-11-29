#include "format/materials/bitmap_archive_codec.h"
#include "format/archive/system_archive_nod.h"
#include "engine/core/classic_buffer.h"
#include "engine/rendering/plug_shader.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fid_memory.h"
#include "engine/resources/system_fid_parameter_types.h"
#include "engine/resources/system_fids.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>

namespace {
using Codec = TmnfFormat::BitmapArchiveCodec;
using Archive = CSystemArchiveNod;
using Bytes = std::vector<unsigned char>;
std::size_t checks = 0u, failures = 0u, tables = 0u, clones = 0u, instances = 0u, boundaries = 0u;
std::size_t shaderClones = 0u;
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
CFastStringInt Name(const std::string &text) {
    CFastStringInt result; result.SetString({text.data(), static_cast<u32>(text.size())}); return result;
}
u32 Refs(CMwNod &node) { const u32 value = node.MwForceRef(1u); node.MwForceRef(value); return value; }
Bytes Hex(const std::string &text) {
    Require(text.size() % 2u == 0u, "hex extent"); Bytes result;
    for (std::size_t i = 0; i < text.size(); i += 2u) result.push_back(std::stoul(text.substr(i, 2u), nullptr, 16));
    return result;
}
void Equal(const CClassicBufferMemory &buffer, const std::string &expected, const char *field) {
    const auto bytes = Hex(expected); Check(buffer.GetActualSize() == bytes.size(), field);
    if (buffer.GetActualSize() == bytes.size())
        for (std::size_t i = 0; i < bytes.size(); ++i) Check(buffer.Data()[i] == bytes[i], field);
}
std::unique_ptr<CPlugBitmap> Load(const std::string &hex) {
    const auto bytes = Hex(hex); CClassicBufferMemory buffer;
    buffer.WriteAll(bytes.data(), bytes.size()); buffer.Reset();
    CSystemFidMemory fid; Archive archive(&fid, Archive::Archive_Default); archive.SetArchiveBuffer(&buffer);
    Require(archive.DoLoadHeader() && archive.DoLoadRef(), "inline header/references");
    auto result = std::make_unique<CPlugBitmap>(); CMwNod *node = result.get();
    Require(archive.DoLoadBody(node), "inline body"); return result;
}
std::unique_ptr<CSystemFidsFolder> Folder(CSystemFids &parent, const std::string &name) {
    auto result = std::make_unique<CSystemFidsFolder>(); result->SetDirName(Name(name)); parent.AddTree(result.get()); return result;
}
std::unique_ptr<CSystemFidFile> File(CSystemFids &folder, const std::string &name, CMwNod *node = nullptr) {
    auto result = std::make_unique<CSystemFidFile>(); result->SetFileName(Name(name)); folder.AddLeave(result.get());
    if (node != nullptr) result->SetNod(node);
    return result;
}
void Table(std::istringstream &row, u32 seed) {
    u32 count, base; row >> count >> base; Require(count >= 4u && count < 64u, "folder extent");
    CSystemEngine engine; Archive::EngineScope scope(engine); CSystemFidsDrive isolated, foreign;
    if (base != 0xffffffffu) engine.SetLocationDataShortName(Name(""));
    std::vector<CSystemFids *> folders{base != 0xffffffffu ? engine.GetLocationData() : &isolated, &foreign};
    std::vector<std::unique_ptr<CSystemFidsFolder>> owned;
    for (u32 i = 2u; i < count; ++i) {
        u32 parent; std::string name; row >> parent >> name; Require(parent < i, "folder parent");
        owned.push_back(Folder(*folders[parent], name)); folders.push_back(owned.back().get());
    }
    if (base == 2u) engine.SetLocationDataShortName(Name("Data"));
    if (base == 3u) engine.SetLocationDataShortName(Name("Data\\Deep"));
    u32 refs; row >> refs; Require(refs < 32u, "reference extent");
    std::vector<std::unique_ptr<CSystemFidFile>> fids;
    std::vector<Archive::ExternalReference> references;
    std::vector<CSystemFids *> foreignLocations;
    for (u32 i = 0u; i < refs; ++i) {
        u32 folder; std::string name; row >> folder >> name; Require(folder < folders.size(), "reference folder");
        fids.push_back(File(*folders[folder], name));
        references.push_back({fids.back().get(), 2u * i + 1u, 0xffffffffu, false});
        references.push_back({fids.back().get(), 2u * i + 2u, 0xffffffffu, true});
        if (base == 0xffffffffu || folders[folder]->GetRoot() != folders[base]->GetRoot()) {
            if (std::find(foreignLocations.begin(), foreignLocations.end(), folders[folder]) == foreignLocations.end())
                foreignLocations.push_back(folders[folder]);
        }
    }
    std::string body, expected; row >> body >> expected; Require(row.good() || row.eof(), "table record");
    CClassicBufferMemory buffer; CClassicArchive archive; archive.SetWriting(true); archive.SetMemoryArchive(true);
    archive.SetArchiveBuffer(&buffer); Archive::MemoryReferenceContext context;
    Check(Archive::WriteMemoryReferences(archive, references, &context), "table write");
    Equal(buffer, expected, "native reference table bytes");
    Check(context.foreignLocations == foreignLocations, "foreign location identities"); ++tables;
    CClassicBufferMemory external; CClassicArchive exportArchive;
    exportArchive.SetWriting(true); exportArchive.SetMemoryArchive(true); exportArchive.SetArchiveBuffer(&external);
    Check(Archive::WriteMemoryReferences(exportArchive, references) == foreignLocations.empty(), "portable export boundary"); ++boundaries;
    (void)seed;
}
void Clone(std::istringstream &row, u32 seed) {
    u32 route, supported; std::string input, expected; row >> route >> input >> expected >> supported;
    CSystemEngine engine; Archive::EngineScope scope(engine); CSystemFidsDrive isolated, foreign;
    if (route % 5u != 4u) engine.SetLocationDataShortName(Name(""));
    auto *drive = engine.GetLocationData() ? engine.GetLocationData() : &isolated;
    auto data = Folder(*drive, "Data"), deep = Folder(*data, "Deep");
    if (route % 5u != 4u) engine.SetLocationDataShortName(Name("Data"));
    CSystemFids *locations[]{drive, data.get(), deep.get(), &foreign};
    auto source = Load(input); auto *image = source->Image();
    auto imageFid = File(*locations[route % 4u], "Image.Gbx", image);
    imageFid->SetAssetType(AssetType::PlugFileGen);
    std::unique_ptr<CSystemFidFile> rootFid;
    if (route & 4u) rootFid = File(*drive, "Bitmap.Gbx", source.get());
    CClassicBufferMemory bytes; const bool written = Codec::WriteMemory(bytes, *source);
    const bool portable = route % 4u != 3u && supported;
    Check(written == portable, "graph write availability");
    if (written) Equal(bytes, expected, "native external graph bytes");
    CMwNod *raw = source.get();
    const bool copied = Archive::Duplicate(raw, 0) != 0;
    Check(copied == (supported != 0u), "public external clone availability");
    Check(source->fid == rootFid.get(), "source root FID preserved");
    if (!supported || !copied) { Check(raw == source.get(), "rejection preserves source"); ++boundaries; return; }
    std::unique_ptr<CMwNod> owner(raw); auto *copy = dynamic_cast<CPlugBitmap *>(raw);
    Require(copy != nullptr && copy != source.get(), "clone identity");
    const auto next = [&]() { u32 value; row >> std::hex >> value; Require(!row.fail(), "state field"); return value; };
    Check((copy->Image() == image) == (next() != 0u), "external image reused");
    Check(Refs(*image) == next(), "cloned image references");
    Check((image->BitmapOwner() == copy) == (next() != 0u), "cloned image owner");
    Check((copy->fid != nullptr) == (next() != 0u), "clone unbound");
    owner.reset(); Check(Refs(*image) == next(), "destroyed clone references");
    Check((image->BitmapOwner() == nullptr) == (next() != 0u), "destroyed clone clears owner"); ++clones;
    auto *replacement = new CPlugFileGen;
    const u32 sizes[]{4u, 8u, 16u, 5u, 7u}; replacement->GenPixels(sizes[(seed + 7u) % 5u], 4u, 4u, 0u, 1u);
    CMwNodRef<CPlugFileGen> replacementOwner(replacement);
    std::unique_ptr<CPlugBitmap> instance(source->CreateBitmapInstanceFromNewImage(replacement));
    Check(instance != nullptr && instance.get() != source.get(), "external instance availability");
    Require(instance != nullptr, "instance created");
    Check((instance->Image() == replacement) == (next() != 0u), "replacement installed");
    Check(Refs(*replacement) == next(), "replacement references");
    Check((replacement->BitmapOwner() == instance.get()) == (next() != 0u), "replacement owner");
    Check(Refs(*image) == next(), "old image references");
    Check((image->BitmapOwner() == nullptr) == (next() != 0u), "old image owner cleared");
    instance.reset(); Check(Refs(*replacement) == next(), "instance teardown references");
    Check((replacement->BitmapOwner() == nullptr) == (next() != 0u), "instance teardown owner"); ++instances;
    // Serialized handles are accepted only with an explicit memory context.
    if (route % 4u == 3u) {
        const auto encoded = Hex(expected);
        const auto loadRefs = [&](Archive::MemoryReferenceContext *context, bool ordinary) {
            CClassicBufferMemory buffer; buffer.WriteAll(encoded.data(), encoded.size()); buffer.Reset();
            CSystemFidMemory memory; auto file = File(*data, "Unsafe.Gbx");
            Archive archive(ordinary ? static_cast<CSystemFid *>(file.get()) : &memory, Archive::Archive_Default);
            archive.SetMemoryReferenceContext(context); archive.SetArchiveBuffer(&buffer);
            return archive.DoLoadHeader() && archive.DoLoadRef();
        };
        Archive::MemoryReferenceContext valid{{&foreign}}, empty, null{{nullptr}};
        Check(!loadRefs(nullptr, false), "untrusted handle rejected");
        Check(!loadRefs(&empty, false), "missing handle rejected");
        Check(!loadRefs(&null, false), "null handle rejected");
        Check(!loadRefs(&valid, true), "file archive handle rejected");
        Check(loadRefs(&valid, false), "trusted memory handle resolved"); boundaries += 5u;
    }
}
void AddId(CSystemFidParameters &parameters, u32 value) {
    CMwId id; id.SetNumber(100u);
    parameters.AddParam(CSystemFidParameters::SParam_Id(id, value, AnyAssetAudience(), 0));
}
void ShaderClone(std::istringstream &row, u32 seed) {
    u32 route; std::string input, expected, cloned; row >> route >> input >> expected >> cloned;
    CSystemEngine engine; Archive::EngineScope scope(engine); engine.SetLocationDataShortName(Name(""));
    auto &drive = *engine.GetLocationData(); auto source = Load(input); auto *image = source->Image();
    auto *swap = source->ShaderPayload()->BitmapToSwap(); Require(swap != nullptr, "source swap");
    auto imageFid = File(drive, "Image.Gbx", image); imageFid->SetAssetType(AssetType::PlugFileGen);
    CMwNodRef<CPlugFileGen> baseImage;
    if (route & 2u) {
        imageFid->DetachNod(image); baseImage.MwSetNod(new CPlugFileGen);
        const u32 sizes[]{4u, 8u, 16u, 5u, 7u}; baseImage->GenPixels(sizes[(seed + 1u) % 5u], 4u, 4u, 0u, 1u);
        imageFid->SetNod(baseImage.Get()); auto variant = File(drive, "Image.Gbx?7", image);
        variant->SetAssetType(AssetType::PlugFileGen); AddId(imageFid->Parameters(), 0u); AddId(variant->Parameters(), 100u);
        imageFid->ParametrizedAddFid(variant.release());
    }
    std::unique_ptr<CSystemFidFile> swapFid;
    if (route & 1u) { swapFid = File(drive, "Swap.Gbx", swap); swapFid->SetAssetType(AssetType::PlugBitmap); }
    std::unique_ptr<CSystemFidFile> shaderFid;
    if (route & 8u) {
        // The archive's FID slot is untyped. Exercise a node/FID identity
        // collision without sampling or loading it as a shader.
        struct Slots : CClassicArchive {
            CSystemFid *fid = nullptr; CMwNod *swap = nullptr;
            void DoFid(CSystemFid *&value) override { value = fid; }
            void DoNodPtr(CMwNod *&value) override { value = swap; }
        } slots;
        slots.fid = image->fid; slots.swap = swap;
        Require(Codec::ArchiveShaderChunk(slots, *source->ShaderPayload(), 0x09080002u), "FID alias seed");
    } else {
        auto *shader = new CPlugShader; shaderFid = File(drive, "Shader.Gbx", route & 4u ? nullptr : shader);
        if (route & 4u) {
            auto variant = File(drive, "Shader.Gbx?9", shader); variant->SetAssetType(AssetType::PlugShader);
            shaderFid->ParametrizedAddFid(variant.release());
        }
        shaderFid->SetAssetType(AssetType::PlugShader); source->ShaderPayload()->SetShader(shader);
    }
    CSystemFidParameters current; if (route & 2u) AddId(current, route & 4u ? 100u : 0u);
    CSystemFidParameters::Scope frame(current, 0);
    CClassicBufferMemory buffer; Check(Codec::WriteMemory(buffer, *source), "shader graph write");
    Equal(buffer, expected, "native shader graph bytes");
    CMwNod *raw = source.get(); const bool copied = Archive::Duplicate(raw, 0) != 0;
    Check(copied, "public external clone availability");
#ifdef BITMAP_EXTERNAL_BASELINE
    if (!copied) return;
#endif
    Require(raw != source.get(), "shader clone identity"); std::unique_ptr<CMwNod> owner(raw);
    auto *copy = dynamic_cast<CPlugBitmap *>(raw); Require(copy != nullptr, "shader clone class");
    auto *copyShader = copy->ShaderPayload(); Require(copyShader != nullptr, "shader clone payload");
    auto *copySwap = copyShader->BitmapToSwap();
    CClassicBufferMemory cloneBuffer; Check(Codec::WriteMemory(cloneBuffer, *copy), "clone graph write");
    Equal(cloneBuffer, cloned, "native reserialized clone bytes");
    const auto next = [&]() { u32 value; row >> std::hex >> value; Require(!row.fail(), "shader state field"); return value; };
    Check((copy->Image() == image) == (next() != 0u), "parameterized image identity");
    Check((baseImage.Get() && copy->Image() == baseImage.Get()) == (next() != 0u), "loadable image identity");
    Check((copySwap == swap) == (next() != 0u), "external swap identity");
    Check((copySwap != nullptr) == (next() != 0u), "swap availability");
    Check((copyShader->ShaderFid() == (route & 8u ? imageFid.get() : shaderFid.get())) == (next() != 0u), "shader FID identity");
    Check((copyShader->CachedShader() == nullptr) == (next() != 0u), "shader cache omitted");
    Check(Refs(*image) == next(), "variant image references");
    Check((baseImage.Get() ? Refs(*baseImage) : 0u) == next(), "base image references");
    Check(Refs(*swap) == next(), "external swap references");
    auto *imageOwner = image->BitmapOwner();
    Check((imageOwner == source.get() ? 1u : imageOwner == swap ? 2u : imageOwner == copy ? 3u :
           imageOwner == copySwap ? 4u : 0u) == next(), "shared image owner identity");
    owner.reset(); Check(Refs(*image) == next(), "clone teardown variant references");
    Check((baseImage.Get() ? Refs(*baseImage) : 0u) == next(), "clone teardown base references");
    Check(Refs(*swap) == next(), "clone teardown swap references");
    Check((image->BitmapOwner() == nullptr) == (next() != 0u), "clone teardown shared image owner"); ++shaderClones;
}
void Boundaries() {
    record = "boundaries";
    CSystemEngine engine; Archive::EngineScope scope(engine); engine.SetLocationDataShortName(Name(""));
    CMwNodRef<CPlugBitmap> source(new CPlugBitmap);
    auto *image = new CPlugFileGen; image->GenPixels(4u, 4u, 4u, 0u, 1u); source->SetImage(image);
    auto rootFid = File(*engine.GetLocationData(), "Root.Gbx", source.Get());
    source->SetPixelUpdate(CPlugBitmap::PixelUpdate_Shader, nullptr);
    auto *shader = source->ShaderPayload();
    Check(shader->SetBitmapToSwap(source.Get()) == 1, "self swap setup");
    CClassicBufferMemory buffer; const unsigned char marker = 0x53u; buffer.WriteAll(&marker, 1u);
    Check(!Codec::WriteMemory(buffer, *source), "bound root cycle rejected");
    Check(buffer.GetActualSize() == 1u && buffer.Data()[0] == marker, "rejection preserves output");
    CMwNod *raw = source.Get(); Check(Archive::Duplicate(raw, 0) == 0, "bound root cycle clone rejected");
    Check(raw == source.Get(), "bound root cycle preserves source");
    shader->SetBitmapToSwap(nullptr); boundaries += 5u;
}
}

int main(int argc, char **argv) {
    try {
        Require(argc == 2, "fixture argument"); std::ifstream input(argv[1]); Require(bool(input), "fixture open");
        std::string line;
        while (std::getline(input, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line); char tag; u32 seed; row >> tag >> seed;
            record = std::string(1u, tag) + ':' + std::to_string(seed);
            if (tag == 'T') Table(row, seed); else if (tag == 'B') Clone(row, seed);
            else if (tag == 'S') ShaderClone(row, seed); else Require(false, "record type");
#ifndef BITMAP_EXTERNAL_BASELINE
            std::string extra; Require(!(row >> extra), "fixture exhausted");
#endif
        }
        Boundaries();
        for (const auto &field : fields) std::cerr << field.first << ": " << field.second << '\n';
#ifndef BITMAP_EXTERNAL_BASELINE
        Require(tables == 192u && clones == 168u && instances == 168u && shaderClones == 384u, "complete corpus");
#endif
        std::cout << "tables=" << tables << " clones=" << clones << " instances=" << instances << " shader_clones=" << shaderClones << " boundaries=" << boundaries
                  << " checks=" << checks << " mismatches=" << failures << '\n';
        return failures ? 1 : 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 2; }
}
