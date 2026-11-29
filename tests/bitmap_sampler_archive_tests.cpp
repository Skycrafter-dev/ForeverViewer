#include "format/materials/bitmap_sampler_archive_codec.h"
#include "format/materials/shader_requirement_archive_codec.h"
#include "format/archive/system_archive_node_codec.h"
#include "format/archive/system_archive_nod.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/asset_type_archive_codec.h"
#include "engine/core/classic_buffer.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <type_traits>

namespace {
using Codec = TmnfFormat::BitmapSamplerArchiveCodec;
constexpr u32 Null = 0xffffffffu, End = 0xfacade01u;
constexpr std::array<u32, 3> Classes{TMNF_CLASS_CPlugBitmapSampler, TMNF_CLASS_CPlugBitmapAddress, TMNF_CLASS_CPlugBitmapApply};
constexpr std::array<const char *, 5> Names{"Layer ?", "Road", "Clouds", "clouds", "PreLightGenTx"};
u32 record = 0, checks = 0, failures = 0, publicLoads = 0;
void Check(bool ok, const char *message) {
    ++checks;
    if (!ok) { if (failures < 16) std::cerr << "Record " << record << ": " << message << '\n'; ++failures; }
}
u32 Bits(float value) { u32 word; std::memcpy(&word, &value, sizeof word); return word; }
float Float(u32 word) { float value; std::memcpy(&value, &word, sizeof word); return value; }
u32 Refs(CMwNod &node) { const auto count = node.MwAddRef() - 1; node.MwRelease(); return count; }
CMwId Id(u32 word) {
    CMwId id;
    if (word != Null) {
        if ((word & 0xc0000000u) == 0x40000000u) id.SetLocalName(Names.at(word & 0x3fffffffu));
        else id.SetNumber(word);
    }
    return id;
}
u32 IdWord(const CMwId &id) {
    if (id.IsInvalid()) return Null;
    u32 word;
    if (id.TryGetNumber(word)) return word;
    for (u32 i = 0; i < Names.size(); ++i) if (id == Id(0x40000000u | i)) return 0x40000000u | i;
    throw std::runtime_error("Unrecognized fixture sampler name");
}
void Word(CClassicBufferMemory &buffer, u32 value) {
    const unsigned char bytes[]{static_cast<unsigned char>(value), static_cast<unsigned char>(value >> 8u),
            static_cast<unsigned char>(value >> 16u), static_cast<unsigned char>(value >> 24u)};
    buffer.WriteAll(bytes, sizeof bytes);
}
void String(CClassicBufferMemory &buffer, const std::string &value) {
    Word(buffer, value.size()); buffer.WriteAll(value.data(), value.size());
}
struct Row {
    std::istringstream input;
    explicit Row(const std::string &line) : input(line) {}
    u32 Next() {
        std::string word;
        if (!(input >> word)) throw std::runtime_error("Truncated sampler archive fixture");
        return std::stoul(word, nullptr, 16);
    }
    std::array<u32, 35> State() { std::array<u32, 35> state; for (auto &word : state) word = Next(); return state; }
    std::vector<unsigned char> Blob() {
        std::string hex; input >> hex;
        if (hex.size() % 2u != 0u) throw std::runtime_error("Invalid fixture byte string");
        std::vector<unsigned char> data;
        for (std::size_t i = 0; i < hex.size(); i += 2) data.push_back(std::stoul(hex.substr(i, 2), nullptr, 16));
        return data;
    }
};
template <class Base> struct Probe : Base {
    void Seed(const std::array<u32, 35> &state, CPlugShader &owner, std::array<CPlugBitmap, 2> &bitmaps) {
        this->shader_ = state[0] ? &owner : nullptr;
        this->bitmap_ = state[1] ? &bitmaps.at(state[1] - 1u) : nullptr;
        this->samplerName_ = Id(state[2]); this->samplerFlags_ = state[3]; this->borderColor_.value = state[4];
        this->mipMapLodBias_ = Float(state[5]);
        if constexpr (std::is_base_of_v<CPlugBitmapAddress, Base>) {
            this->bumpEnvironmentScale_ = Float(state[6]); this->uvState_ = state[7];
            if (state[9] & 1u) {
                this->texCoordTransfo_.emplace();
                for (u32 i = 0; i < 6; ++i) this->texCoordTransfo_->at(i) = Float(state[10u + i]);
            }
            if (state[9] & 2u) {
                this->texCoordMatrix_.emplace();
                for (u32 i = 0; i < 16; ++i) this->texCoordMatrix_->at(i) = Float(state[16u + i]);
            }
        }
        if constexpr (std::is_base_of_v<CPlugBitmapApply, Base>) this->textureOperation_ = state[8];
        owner.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({state[32], 0u});
        for (u32 i = 0; i < 2; ++i) bitmaps[i].MwForceRef(state[33u + i]);
    }
};
void Bitmaps(std::array<CPlugBitmap, 2> &bitmaps) {
    for (auto &bitmap : bitmaps) {
        bitmap.MwForceRef(100);
        bitmap.SetDefaultTexFilter(2u);
        bitmap.SetDefaultTexAddress(EGxTexAddress_Mirror, EGxTexAddress_Mirror, EGxTexAddress_Mirror);
    }
}
void State(const CPlugBitmapSampler &sampler, CPlugShader &owner, std::array<CPlugBitmap, 2> &bitmaps,
           const std::array<u32, 35> &expected) {
    const auto *address = dynamic_cast<const CPlugBitmapAddress *>(&sampler);
    const auto *apply = dynamic_cast<const CPlugBitmapApply *>(&sampler);
    std::array<u32, 35> actual{};
    actual[0] = sampler.Shader() != nullptr;
    actual[1] = sampler.Bitmap() == nullptr ? 0u : sampler.Bitmap() == &bitmaps[0] ? 1u : 2u;
    Check(sampler.Bitmap() == nullptr || sampler.Bitmap() == &bitmaps[0] || sampler.Bitmap() == &bitmaps[1], "Unknown bitmap identity");
    actual[2] = IdWord(sampler.SamplerName()); actual[3] = sampler.SamplerFlags(); actual[4] = sampler.BorderColor().value;
    actual[5] = Bits(sampler.MipMapLodBias()); actual[8] = apply ? apply->TextureOperation() : 0u;
    if (address != nullptr) {
        actual[6] = Bits(address->BumpEnvironmentScale()); actual[7] = address->UvState();
        actual[9] = (address->TexCoordTransfo() ? 1u : 0u) | (address->TexCoordMatrix() ? 2u : 0u);
        if (address->TexCoordTransfo()) for (u32 i = 0; i < 6; ++i) actual[10u + i] = Bits(address->TexCoordTransfo()->at(i));
        if (address->TexCoordMatrix()) for (u32 i = 0; i < 16; ++i) actual[16u + i] = Bits(address->TexCoordMatrix()->at(i));
    }
    actual[32] = TmnfFormat::ShaderRequirementArchiveCodec::Encode(owner.Requirement())[0];
    actual[33] = Refs(bitmaps[0]); actual[34] = Refs(bitmaps[1]);
    for (u32 i = 0; i < actual.size(); ++i) {
        if (actual[i] != expected[i] && failures < 16)
            std::cerr << "state[" << i << "] " << std::hex << actual[i] << " != " << expected[i] << std::dec << '\n';
        Check(actual[i] == expected[i], "Native sampler archive state mismatch");
    }
}
struct Archive : CSystemArchiveNod {
    std::array<CPlugBitmap, 2> &bitmaps;
    u32 offset;
    Archive(std::array<CPlugBitmap, 2> &b, u32 o) : bitmaps(b), offset(o) {}
    void DoNodPtr(CMwNod *&node) override {
        unsigned long index = Null; ReadNatural(&index, 1u, 0); node = nullptr;
        if (index == Null || !Good()) return;
        if (index < offset || index - offset >= bitmaps.size()) { Fail(); return; }
        node = &bitmaps[index - offset];
    }
};
template <class Base> void Direct(const std::array<u32, 35> &initial, const std::vector<unsigned char> &payload,
        const std::array<u32, 35> &decoded, const std::array<u32, 35> &loaded, bool fresh) {
    CPlugShader owner; std::array<CPlugBitmap, 2> bitmaps; Bitmaps(bitmaps);
    Probe<Base> sampler; sampler.Seed(initial, owner, bitmaps);
    CClassicBufferMemory buffer; buffer.WriteAll(payload.data(), payload.size()); buffer.Reset();
    Archive archive(bitmaps, fresh ? 1u : 0u); archive.SetArchiveBuffer(&buffer);
    bool okay = true;
    while (archive.Good() && buffer.GetCurOffset() < buffer.GetActualSize()) {
        unsigned long chunk = 0; archive.ReadNatural(&chunk, 1u, 1);
        if (!Codec::ReadChunk(archive, sampler, chunk)) { okay = false; break; }
    }
    Check(okay && archive.Good() && buffer.GetCurOffset() == payload.size(), "Native archive byte consumption");
    State(sampler, owner, bitmaps, decoded); sampler.OnNodLoaded(); State(sampler, owner, bitmaps, loaded);
}
struct MemoryLoader : CSystemFid::CLoader {
    CClassicBufferMemory bytes;
    mutable u32 opens = 0, closes = 0;
    CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode mode, int) const override {
        Check(mode == CClassicBuffer::EMode::Read, "Read-only loader"); ++opens;
        auto &buffer = const_cast<CClassicBufferMemory &>(bytes); buffer.Reset(); return &buffer;
    }
    void CloseBuffer(const CSystemFid *, CClassicBuffer *buffer) const override {
        Check(buffer == &bytes, "Balanced buffer identity"); ++closes;
    }
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
};
struct Fixture {
    CSystemEngine engine;
    CSystemEngine::Scope scope{engine};
    MemoryLoader loader;
    std::array<CPlugBitmap, 2> bitmaps;
    CSystemFidFile *source = nullptr;
    std::unique_ptr<CMwNod> node;
    Fixture(u32 kind, bool compressed, bool parameters, bool fidReference = false, u32 count = 4u) {
        engine.SetLocationDataShortName(CFastStringInt("Data")); Bitmaps(bitmaps);
        const auto makeFid = [&](const std::string &name, u32 flags) {
            std::unique_ptr<CSystemFid> fid(engine.GetManagerFile().CreateFidFromArchiveFlags(flags));
            auto *raw = static_cast<CSystemFidFile *>(fid.get()); raw->SetFileName(CFastStringInt(name.c_str()));
            engine.GetLocationData()->AdoptLeave(std::move(fid)); return raw;
        };
        source = makeFid("Sampler.Gbx", parameters ? 1u : 9u); source->SetVirtualLoader(&loader, 0);
        for (u32 i = 0; i < 2; ++i) makeFid("Bitmap" + std::to_string(i) + ".Gbx", 9)->SetNod(&bitmaps[i]);
        const unsigned char header[]{'G', 'B', 'X', 6, 0, 'B', 'U', static_cast<unsigned char>(compressed ? 'C' : 'U'), 'R'};
        loader.bytes.WriteAll(header, sizeof header);
        for (u32 word : {Classes.at(kind), 0u, count, 2u, 0u, 0u}) Word(loader.bytes, word);
        for (u32 i = 0; i < 2; ++i) {
            Word(loader.bytes, 9u); String(loader.bytes, "Bitmap" + std::to_string(i) + ".Gbx");
            Word(loader.bytes, i + 1u); Word(loader.bytes, fidReference ? 1u : 0u); Word(loader.bytes, 0u);
        }
    }
    ~Fixture() { node.reset(); source->SetVirtualLoader(nullptr, 0); }
    CPlugBitmapSampler *Load(CClassicBufferMemory &body, bool compressed, bool positive) {
        if (compressed) loader.bytes.AddCompressedBlock(body);
        else loader.bytes.WriteAll(body.Data(), body.GetActualSize());
        CMwNod *raw = nullptr; const bool good = source->LoadNode(raw); node.reset(raw);
        if (positive) { ++publicLoads; Check(good && raw, "Public sampler GBX load"); }
        else Check(!good && !raw && !source->LoadedNode(), "Malformed sampler rejected without stale cache");
        Check(loader.opens != 0u && loader.opens == loader.closes, "Balanced GBX loader lifetime");
        if (good) {
            const auto opens = loader.opens; CMwNod *cached = nullptr;
            Check(source->LoadNode(cached) && cached == raw && loader.opens == opens, "Sampler GBX cache identity");
        }
        return dynamic_cast<CPlugBitmapSampler *>(raw);
    }
};
void Public(u32 kind, const std::vector<unsigned char> &payload, const std::array<u32, 35> &loaded) {
    for (bool parameters : {false, true}) {
        const bool compressed = (record & 1u) != 0u;
        Fixture fixture(kind, compressed, parameters); CClassicBufferMemory body;
        body.WriteAll(payload.data(), payload.size()); Word(body, End);
        auto *sampler = fixture.Load(body, compressed, true);
        if (sampler != nullptr) {
            CPlugShader owner; owner.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({0u, 0u});
            State(*sampler, owner, fixture.bitmaps, loaded);
        }
    }
}
void NativeCase(Row &row, bool fresh) {
    record = row.Next(); const u32 kind = row.Next(); const auto initial = row.State();
    const auto payload = row.Blob(); Check(row.Next() == payload.size(), "Fixture native byte consumption");
    const auto decoded = row.State(), loaded = row.State(); std::string extra;
    Check(!(row.input >> extra), "Complete native trace");
    if (kind == 0u) Direct<CPlugBitmapSampler>(initial, payload, decoded, loaded, fresh);
    else if (kind == 1u) Direct<CPlugBitmapAddress>(initial, payload, decoded, loaded, fresh);
    else Direct<CPlugBitmapApply>(initial, payload, decoded, loaded, fresh);
    if (fresh) Public(kind, payload, loaded);
}
void Malformed() {
    for (u32 kind = 0; kind < 3; ++kind) for (u32 bad = 0; bad < 13; ++bad) {
        ++record; Fixture fixture(kind, bad % 2u, false, bad == 4u); CClassicBufferMemory body;
        const u32 sampler = TMNF_CLASS_CPlugBitmapSampler;
        if (bad == 0u) Word(body, sampler + 8u);
        else if (bad <= 5u) {
            Word(body, sampler); Word(body, bad == 1u ? 0u : bad == 2u ? 4u : bad == 4u ? 1u : 3u);
            if (bad == 3u || bad == 5u) { Word(body, bad == 3u ? TMNF_CLASS_CPlugShaderPass : Classes[kind]); Word(body, End); }
        } else if (bad == 6u) { Word(body, sampler + 8u); Word(body, 3u); Word(body, Null); Word(body, Null); Word(body, 0x18u); Word(body, 0u); }
        else if (bad == 7u) { Word(body, 0xdeadbeefu); Word(body, 0u); }
        else if (bad == 12u) {
            for (u32 word : {sampler, 3u, Classes[kind], sampler, 3u}) Word(body, word);
        }
        else if (kind == 0u) { Word(body, TMNF_CLASS_CPlugBitmapAddress); Word(body, Null); }
        else if (bad == 8u) { Word(body, TMNF_CLASS_CPlugBitmapAddress + 2u); Word(body, Null); }
        else if (bad == 11u) {
            Word(body, TMNF_CLASS_CPlugBitmapAddress + 4u); Word(body, 0u);
            const unsigned char mask = 0; body.WriteAll(&mask, 1u);
            for (u32 word : {0x100u, 0u, 0u, 0u}) Word(body, word);
        }
        else {
            Word(body, TMNF_CLASS_CPlugBitmapAddress + 7u); Word(body, bad == 9u ? 24u : 0u); Word(body, 0u);
            const unsigned char mask = bad == 10u ? 3u : 0u; body.WriteAll(&mask, 1u);
        }
        // Bad 6 must omit the conditional border word, not let FACADE supply it.
        if (bad != 6u && bad != 10u) Word(body, End);
        fixture.Load(body, bad % 2u, false);
    }
    CClassicBufferMemory body; Word(body, 0u); body.Reset();
    CSystemArchiveNod archive; archive.SetArchiveBuffer(&body); CPlugBitmapSampler sampler;
    archive.SetWriting(true); Check(!Codec::ReadChunk(archive, sampler, TMNF_CLASS_CPlugBitmapSampler), "Writing not silently accepted");
    archive.SetWriting(false); archive.SetTextMode(true);
    Check(!Codec::ReadChunk(archive, sampler, TMNF_CLASS_CPlugBitmapSampler), "Text not silently accepted");
}
void Parameters() {
    for (u32 bitmap = 0; bitmap < 2; ++bitmap) for (u32 disabled = 0; disabled < 2; ++disabled)
        for (u32 match = 0; match < 3; ++match) {
            ++record; std::array<CPlugBitmap, 2> bitmaps; Bitmaps(bitmaps); CPlugShader owner;
            Probe<CPlugBitmapSampler> sampler; std::array<u32, 35> initial{};
            initial[1] = bitmap; initial[2] = 7u; initial[3] = disabled ? 0x100u : 0u; initial[33] = initial[34] = 100u;
            sampler.Seed(initial, owner, bitmaps);
            CSystemFidParameters current, collected;
            CPlugMaterialCustom::SBitmap value(Id(match == 0u ? 8u : 7u), nullptr);
            if (match != 1u) current.AddParam(value);
            CFastBuffer<CMwNod::SManuallyLoadedFid> loaded;
            sampler.ApplyFidParameters(&current, &collected, loaded);
            u32 count = 0;
            collected.VisitParameters([&](const auto &parameter) {
                ++count; const auto *found = dynamic_cast<const CPlugMaterialCustom::SBitmap *>(&parameter);
                Check(found && found->samplerId == Id(7u) && found->bitmapFid == nullptr, "Default bitmap parameter collected with sampler key");
            });
            Check(count == (bitmap && !disabled ? 1u : 0u) && loaded.empty(), "Native default-parameter guard");
            CSystemFidFile replacement;
            current.AddParam(CPlugMaterialCustom::SBitmap(Id(7u), &replacement));
            auto *previous = sampler.Bitmap();
            sampler.ApplyFidParameters(&current, &collected, loaded);
            Check(sampler.Bitmap() == previous, "Failed replacement load preserves sampler bitmap");
        }
    for (bool compressed : {false, true}) {
        ++record; Fixture fixture(2u, compressed, true); CClassicBufferMemory body;
        for (u32 word : {TMNF_CLASS_CPlugBitmapSampler + 8u, 3u, 7u, 1u, 0u, 0u, End}) Word(body, word);
        CSystemFidFile replacement;
        CSystemFidParameters parameters; parameters.AddParam(CPlugMaterialCustom::SBitmap(Id(7u), &replacement));
        CSystemFidParameters::Scope scope(parameters, 0);
        auto *sampler = fixture.Load(body, compressed, true);
        Check(sampler && sampler->Bitmap() == &fixture.bitmaps[0] && fixture.source->LoadedNode() == sampler,
                "Failed replacement retains archived bitmap and permits sampler caching");
        Check(fixture.loader.opens == fixture.loader.closes, "Failed replacement balances buffer lifetime");
        fixture.node.reset();
        Check(Refs(fixture.bitmaps[0]) == 100u && Refs(fixture.bitmaps[1]) == 100u, "Sampler destruction releases bitmap bindings");
    }
}
template <class Base> void NativeParameters(Row &row) {
    std::array<CPlugBitmap, 2> bitmaps; Bitmaps(bitmaps); CPlugShader owner;
    std::array<u32, 35> initial{};
    initial[1] = row.Next(); initial[3] = row.Next(); initial[2] = row.Next(); initial[33] = initial[34] = 100u;
    Probe<Base> sampler; sampler.Seed(initial, owner, bitmaps);
    const bool supplied = row.Next() != 0u; const auto key = Id(row.Next());
    CSystemFidParameters current, collected;
    if (supplied) current.AddParam(CPlugMaterialCustom::SBitmap(key, nullptr));
    CFastBuffer<CMwNod::SManuallyLoadedFid> loaded;
    CSystemFidFile sentinel;
    for (u32 repeat = 0; repeat < 2; ++repeat) {
        sampler.ApplyFidParameters(&current, &collected, loaded);
        CPlugMaterialCustom::SBitmap query(Id(initial[2]), &sentinel);
        Check(static_cast<u32>(collected.GetParamValue(query)) == row.Next(), "Native default-parameter lookup");
        Check(static_cast<u32>(query.bitmapFid == nullptr) == row.Next(), "Native default-parameter value");
        Check(static_cast<u32>(collected.HasNonDefaultParameters()) == row.Next(), "Native collected nondefault count");
    }
    Check(loaded.size() == row.Next(), "Native manually-loaded FID list");
    std::string extra; Check(!(row.input >> extra), "Complete native parameter trace");
}
void NativeTypes(Row &row) {
    const u32 kind = row.Next(), classId = row.Next();
    Check(classId == Classes.at(kind), "Native sampler class ID");
    const auto type = TmnfFormat::AssetTypeArchiveCodec::Decode(classId);
    Check(type != AssetType::Unknown, "Decoded sampler class metadata");
    CSystemFidFile fid; auto node = TmnfFormat::SystemArchiveNodeCodec::Create(classId); fid.SetNod(node.get());
    for (u32 query : {0x01001000u, 0x0902b000u, 0x0907e000u, 0x09047000u, 0x09012000u, 0x09011000u}) {
        const auto accepted = TmnfFormat::AssetTypeArchiveCodec::Decode(query);
        const auto expected = row.Next();
        Check(static_cast<u32>(AssetAudience(accepted).Accepts(type)) == expected, "Native sampler class ancestry");
        if (query == TMNF_CLASS_CPlugBitmapSampler || query == TMNF_CLASS_CPlugBitmapAddress || query == TMNF_CLASS_CPlugBitmapApply)
            Check(static_cast<u32>(AssetAudience(accepted).Accepts(fid)) == expected, "Native loaded sampler class audience");
    }
}
}
int main(int argc, char **argv) {
    if (argc != 3) return 2;
    try {
        std::ifstream input(argv[1]); if (!input) return 2;
        std::string line; u32 records = 0;
        while (std::getline(input, line)) {
            if (line.empty() || line[0] == '#') continue;
            Row row(line); char type; row.input >> type;
            if (type != 'S' && type != 'F') throw std::runtime_error("Unknown fixture record");
            NativeCase(row, type == 'F'); ++records;
        }
        Check(records == 4544u, "Complete original archive corpus");
        std::ifstream parameters(argv[2]); if (!parameters) return 2;
        u32 parameterRecords = 0, typeRecords = 0;
        while (std::getline(parameters, line)) {
            if (line.empty() || line[0] == '#') continue;
            Row row(line); char type; row.input >> type;
            if (type == 'T') { NativeTypes(row); ++typeRecords; continue; }
            if (type != 'P') throw std::runtime_error("Unknown parameter fixture record");
            ++record; const u32 kind = row.Next();
            if (kind == 0u) NativeParameters<CPlugBitmapSampler>(row);
            else if (kind == 1u) NativeParameters<CPlugBitmapAddress>(row);
            else NativeParameters<CPlugBitmapApply>(row);
            ++parameterRecords;
        }
        Check(parameterRecords == 384u, "Complete original parameter corpus");
        Check(typeRecords == 3u, "Complete original class metadata corpus");
        Malformed(); Parameters();
        std::cout << records << " original sampler archive cases, " << parameterRecords << " original parameter cases, "
                  << publicLoads << " public GBX loads, "
                  << checks << " checks, " << failures << " mismatches.\n";
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 2; }
    return failures ? 1 : 0;
}
