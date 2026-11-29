#include "engine/rendering/plug_bitmap.h"
#include "engine/core/classic_buffer.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fid_memory.h"
#include "engine/resources/system_pack_manager.h"
#include "format/archive/system_archive_nod.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>

namespace {
std::size_t checks = 0u, failures = 0u, instances = 0u, samplers = 0u;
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
    const u32 count = node->MwForceRef(1u); node->MwForceRef(count); return count;
}
u32 Bits(float value) { u32 bits; std::memcpy(&bits, &value, sizeof bits); return bits; }
CMwId Id(u32 number) { CMwId id; id.SetNumber(number); return id; }
struct Row {
    std::istringstream stream;
    explicit Row(const std::string &line) : stream(line) { stream >> std::hex; }
    u32 Next() { u32 value = 0; Require(static_cast<bool>(stream >> value), "fixture word"); return value; }
    void Equal(u32 value, const char *field) { Check(value == Next(), field); }
    std::vector<unsigned char> Bytes() {
        std::string hex; Require(static_cast<bool>(stream >> hex), "fixture bytes");
        if (hex == "-") return {};
        Require(hex.size() % 2u == 0u, "fixture byte extent");
        std::vector<unsigned char> result;
        for (std::size_t i = 0; i < hex.size(); i += 2u) result.push_back(std::stoul(hex.substr(i, 2u), nullptr, 16));
        return result;
    }
};
CPlugBitmap *Load(const std::vector<unsigned char> &bytes) {
    CClassicBufferMemory buffer; buffer.WriteAll(bytes.data(), bytes.size()); buffer.Reset();
    CSystemFidMemory fid;
    CSystemArchiveNod archive(&fid, CSystemArchiveNod::Archive_Default); archive.SetArchiveBuffer(&buffer);
    Require(archive.DoLoadHeader() && archive.DoLoadRef(), "source archive header");
    auto bitmap = std::make_unique<CPlugBitmap>(); CMwNod *node = bitmap.get();
    Require(archive.DoLoadBody(node) && buffer.GetCurOffset() == buffer.GetActualSize(), "source archive body");
    return bitmap.release();
}
CPlugFileGen *Pixels(u32 seed) {
    constexpr u32 sizes[]{4u, 8u, 16u, 5u, 7u}; auto *image = new CPlugFileGen;
    image->GenPixels(sizes[seed % 5u], 4u, 4u, 0u, 1u);
    for (std::size_t i = 0; i < image->PixelBytes().size(); ++i) image->PixelData()[i] = seed * 29u + i * 13u;
    return image;
}
void AddIds(CSystemFidParameters &parameters, u32 base) {
    const AssetAudience audiences[]{AssetAudience(AssetType::PlugBitmapSampler), AssetAudience(AssetType::PlugShader),
        AssetAudience(AssetType::PlugBitmap), AssetAudience(AssetType::PlugFileImg), AnyAssetAudience()};
    for (u32 i = 0; i < 5u; ++i)
        parameters.AddParam(CSystemFidParameters::SParam_Id(Id(100u + i), base ? base + i : 0u, audiences[i], 0));
}
struct Loader : CSystemFid::CLoader {
    CClassicBufferMemory bytes;
    bool fail = false;
    mutable u32 opens = 0u, closes = 0u, mask = 0u;
    mutable std::array<u32, 5> values{};
    CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode mode, int) const override {
        Check(mode == CClassicBuffer::EMode::Read, "read-only replacement loader"); ++opens;
        const auto &current = CSystemFidParameters::GetCurrentParameters();
        for (u32 i = 0; i < 5u; ++i) {
            CSystemFidParameters::SParam_Id query(Id(100u + i), 0u, AnyAssetAudience(), 0);
            mask |= static_cast<u32>(current.GetParamValue(query)) << i; values[i] = query.value;
        }
        if (fail) return nullptr;
        auto &buffer = const_cast<CClassicBufferMemory &>(bytes); buffer.Reset(); return &buffer;
    }
    void CloseBuffer(const CSystemFid *, CClassicBuffer *buffer) const override {
        Check(buffer == &bytes, "replacement loader buffer identity"); ++closes;
    }
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
    void State(Row &row) const {
        row.Equal(opens, "native loader opens"); row.Equal(closes, "native loader closes");
        row.Equal(mask, "class-filtered global parameter frame");
        for (u32 value : values) row.Equal(value, "global rather than callback parameter values");
    }
};
struct Fixture {
    Loader loader;
    CSystemEngine engine;
    CSystemEngine::Scope engineScope{engine};
    CSystemPackManager manager;
    CSystemPackManager *previous = CSystemEngine::s_PackManager;
    std::vector<CSystemFidFile *> files;
    Fixture() {
        engine.SetLocationDataShortName(CFastStringInt("")); CSystemEngine::s_PackManager = &manager;
        manager.SetLooseFileResolver([this](const CFastStringInt &name, const AssetAudience &) {
            return engine.FindFid(nullptr, name, 0);
        });
    }
    ~Fixture() {
        for (auto *file : files) file->SetVirtualLoader(nullptr, 0u);
        CSystemEngine::s_PackManager = previous;
    }
    CSystemFidFile *File(const char *name, CMwNod *node, AssetType type) {
        auto *file = engine.FindOrAddFidAt(engine.GetLocationData(), CFastStringInt(name));
        file->SetAssetType(type); if (node != nullptr) file->SetNod(node); files.push_back(file); return file;
    }
    void Bind(CSystemFidFile *fid, const std::vector<unsigned char> &bytes, bool fail) {
        loader.bytes.WriteAll(bytes.data(), bytes.size()); loader.fail = fail; fid->SetVirtualLoader(&loader, 0u);
    }
};
u32 Identity(const CPlugBitmap *value, const CPlugBitmap *source, const CPlugBitmap *candidate, const CPlugBitmap *result) {
    return value == nullptr ? 0u : value == source ? 1u : value == candidate ? 2u : value == result ? 3u : 4u;
}
void State(Row &row, CPlugBitmap *result, CPlugBitmap *source, CPlugBitmap *candidate, CPlugFileImg *image) {
    row.Equal(Identity(result, source, candidate, result), "native result identity");
    for (auto *bitmap : {source, candidate, result}) {
        row.Equal(Refs(bitmap), "native bitmap references");
        for (u32 flags : bitmap ? bitmap->NativeFlags() : std::array<u32, 3>{}) row.Equal(flags, "native bitmap flags");
        auto *g = bitmap ? bitmap->Image() : nullptr;
        row.Equal(g == image, "replacement image identity"); row.Equal(Refs(g), "native image references");
        row.Equal(g ? g->Width() : 0u, "native image width"); row.Equal(g ? g->Height() : 0u, "native image height");
        row.Equal(g ? g->Depth() : 0u, "native image depth"); row.Equal(g ? g->NativeLayout().flags : 0u, "native image layout");
        u32 hash = 2166136261u;
        if (g) for (unsigned char byte : g->PixelBytes()) hash = (hash ^ byte) * 16777619u;
        row.Equal(g ? hash : 0u, "native image pixel hash");
        row.Equal(g ? Identity(g->BitmapOwner(), source, candidate, result) : 0u, "native image weak owner");
    }
    row.Equal(Refs(image), "replacement image references");
    row.Equal(Identity(image->BitmapOwner(), source, candidate, result), "replacement image weak owner");
    row.Equal(CSystemFidParameters::ActiveScopeCount(), "balanced native parameter stack");
}
void Instance(Row &row) {
    const u32 seed = row.Next(), route = row.Next(); record = "I/" + std::to_string(seed) + "/" + std::to_string(route);
    const auto input = row.Bytes(), bytes = row.Bytes(); Fixture fixture;
    CMwNodRef<CPlugBitmap> source(Load(input));
    CMwNodRef<CPlugFileImg> image(route == 7u ? source->Image() : Pixels(seed + 9u));
    CSystemFidFile *root = nullptr;
    if (route == 1u || route == 3u || (route >= 4u && route <= 6u)) root = fixture.File("Source.Gbx", source.Get(), AssetType::PlugBitmap);
    if (route == 2u || route == 3u || (route >= 4u && route <= 6u)) fixture.File("New.Gbx", image.Get(), AssetType::PlugFileGen);
    if (route >= 4u && route <= 6u) {
        auto *old = fixture.File("Old.Gbx", source->Image(), AssetType::PlugFileGen);
        if (route != 5u) root->Parameters().AddDefaultFidRemap(old);
        fixture.Bind(root, bytes, route == 6u);
    }
    CMwNodRef<CPlugBitmap> result(source->CreateBitmapInstanceFromNewImage(image.Get()));
    State(row, result.Get(), source.Get(), nullptr, image.Get()); fixture.loader.State(row);
    row.Equal(result.Get() && result->fid, "native instance FID presence");
    row.Equal(result.Get() && root && result->fid == root, "native cached instance FID identity");
    result.MwSetNod(nullptr);
    row.Equal(Refs(image.Get()), "instance destruction releases image");
    row.Equal(Identity(image->BitmapOwner(), source.Get(), nullptr, nullptr), "instance destruction clears weak owner");
    ++instances;
}
template <class Base> struct SamplerProbe : Base {
    void Configure(u32 seed, u32 route) {
        this->SetSamplerName(Id(seed % 7u));
        if (seed & 2u) this->samplerFlags_ &= ~1u;
        if (route == 12u) this->samplerFlags_ |= 0x100u;
    }
};
template <class Base> void Sampler(Row &row, u32 seed, u32 route) {
    const auto input = row.Bytes(), candidateInput = row.Bytes(), bytes = row.Bytes(); Fixture fixture;
    CMwNodRef<CPlugBitmap> source(Load(input)), candidate(Load(candidateInput));
    CMwNodRef<CPlugFileImg> image(Pixels(seed + 9u));
    if (route == 1u) candidate->SetImage(image.Get());
    if (route == 14u) image.MwSetNod(source->Image());
    CMwNod *loaded = nullptr;
    if (route == 0u || route == 7u) loaded = candidate.Get();
    else if (route == 1u || (route >= 2u && route <= 6u) || (route >= 14u && route <= 16u)) loaded = image.Get();
    else if (route == 9u) loaded = source.Get();
    auto *target = route == 10u ? nullptr : fixture.File("Target.Gbx", loaded,
            loaded == image.Get() ? AssetType::PlugFileGen : AssetType::PlugBitmap);
    CSystemFidFile *root = nullptr;
    if (route == 3u || (route >= 4u && route <= 6u)) root = fixture.File("Source.Gbx", source.Get(), AssetType::PlugBitmap);
    if (route >= 4u && route <= 6u) {
        auto *old = fixture.File("Old.Gbx", source->Image(), AssetType::PlugFileGen);
        if (route != 5u) root->Parameters().AddDefaultFidRemap(old);
        fixture.Bind(root, bytes, route == 6u);
    } else if (route == 7u) {
        target->DetachNod(candidate.Get()); fixture.Bind(target, bytes, false);
    } else if (route == 16u) {
        target->DetachNod(image.Get()); fixture.Bind(target, bytes, false);
    } else if (route == 8u || (route >= 11u && route <= 13u)) fixture.Bind(target, {}, true);
    CSystemFidParameters incoming, collected(CSystemFidParameters::None), global;
    const bool cached = route == 0u || route == 1u || route == 9u || route == 14u;
    AddIds(global, cached ? 0u : 1000u); AddIds(incoming, 2000u);
    if (cached) AddIds(target->Parameters(), 0u);
    const auto id = Id(seed % 7u);
    incoming.AddParam(CPlugMaterialCustom::SBitmap(route == 13u ? Id(seed % 7u + 100u) : id, target));
    auto sampler = std::make_unique<SamplerProbe<Base>>();
    if (route != 11u) sampler->SetBitmap(source.Get());
    sampler->Configure(seed, route);
    std::unique_ptr<CSystemFidParameters::Scope> scope;
    if (route != 15u) scope = std::make_unique<CSystemFidParameters::Scope>(global, 0);
    CFastBuffer<CMwNod::SManuallyLoadedFid> manual;
    for (u32 repeat = 0; repeat < 2u; ++repeat) {
        sampler->ApplyFidParameters(&incoming, &collected, manual);
        State(row, sampler->Bitmap(), source.Get(), candidate.Get(), image.Get()); fixture.loader.State(row);
        row.Equal(sampler->SamplerFlags(), "native sampler defaults and non-power-of-two addressing");
        row.Equal(sampler->BorderColor().value, "native sampler border"); row.Equal(Bits(sampler->MipMapLodBias()), "native sampler mip bias");
        if constexpr (std::is_base_of_v<CPlugBitmapAddress, Base>) {
            row.Equal(sampler->UvState(), "native address UV state");
            row.Equal(sampler->TexCoordTransfo().has_value(), "native address transform presence");
            for (float value : sampler->TexCoordTransfo().value_or(std::array<float, 6>{})) row.Equal(Bits(value), "native address transform bits");
        } else { for (u32 i = 0; i < 8u; ++i) row.Equal(0u, "sampler has no address state"); }
        u32 count = 0; collected.VisitParameters([&](const auto &) { ++count; }); row.Equal(count, "native collected parameter count");
        CPlugMaterialCustom::SBitmap query(id, nullptr);
        row.Equal(collected.GetParamValue(query), "collected sampler key"); row.Equal(query.bitmapFid != nullptr, "collected sampler FID");
        for (u32 i = 0; i < 5u; ++i) {
            CSystemFidParameters::SParam_Id value(Id(100u + i), 0u, AnyAssetAudience(), 0);
            row.Equal(collected.GetParamValue(value), "sampler-only child parameter audience"); row.Equal(value.value, "child parameter value");
        }
        row.Equal(manual.size(), "no manually loaded FID report");
    }
    sampler.reset(); row.Equal(Refs(source.Get()), "source refs after sampler destruction");
    row.Equal(Refs(candidate.Get()), "candidate refs after sampler destruction"); row.Equal(Refs(image.Get()), "image refs after sampler destruction");
    row.Equal(Identity(image->BitmapOwner(), source.Get(), candidate.Get(), nullptr), "weak owner after sampler destruction"); ++samplers;
}
void Boundaries() {
    record = "portable boundaries"; Fixture fixture;
    CMwNodRef<CPlugBitmap> source(new CPlugBitmap); source->SetImage(Pixels(0u));
    CMwNodRef<CPlugFileImg> replacement(Pixels(1u));
    auto *original = source->Image(); fixture.File("Old.Gbx", original, AssetType::PlugFileGen);
    bool rejected = false;
    {
        std::unique_ptr<CPlugBitmap> instance(source->CreateBitmapInstanceFromNewImage(replacement.Get()));
        Check(instance != nullptr && instance->Image() == replacement.Get() && source->Image() == original,
              "qualified external clone replaces only the instance image");
    }
    Check(replacement->BitmapOwner() == nullptr, "external instance teardown clears owner");
    rejected = false;
    try { source->CreateBitmapInstanceFromNewImage(nullptr); }
    catch (const std::invalid_argument &) { rejected = true; }
    Check(rejected, "null instance image rejected");
    CMwNodRef<CMwNod> wrong(new CMwNod); auto *fid = fixture.File("Wrong.Gbx", wrong.Get(), AssetType::MwNod);
    CPlugBitmapSampler sampler; sampler.SetBitmap(source.Get()); CSystemFidParameters current, collected;
    current.AddParam(CPlugMaterialCustom::SBitmap(sampler.SamplerName(), fid)); CFastBuffer<CMwNod::SManuallyLoadedFid> manual;
    rejected = false;
    try { sampler.ApplyFidParameters(&current, &collected, manual); }
    catch (const std::runtime_error &) { rejected = true; }
    Check(rejected && sampler.Bitmap() == source.Get() && Refs(wrong.Get()) == 1u, "wrong replacement type releases temporary and preserves sampler");
    Check(CSystemFidParameters::ActiveScopeCount() == 0u, "failure balances parameter stack");
}
}
int main(int argc, char **argv) {
    try {
        if (argc != 2) throw std::runtime_error("Expected native instance fixture");
        std::ifstream file(argv[1]); Require(file.good(), "fixture open"); std::string line;
        while (std::getline(file, line)) {
            if (line.empty() || line.front() == '#') continue;
            Row row(line); char tag; row.stream >> tag;
            if (tag == 'I') Instance(row);
            else if (tag == 'S') {
                const u32 seed = row.Next(), kind = row.Next(), route = row.Next();
                record = "S/" + std::to_string(seed) + "/" + std::to_string(kind) + "/" + std::to_string(route);
                const auto run = [&] {
                    if (kind == 0u) Sampler<CPlugBitmapSampler>(row, seed, route);
                    else if (kind == 1u) Sampler<CPlugBitmapAddress>(row, seed, route);
                    else if (kind == 2u) Sampler<CPlugBitmapApply>(row, seed, route);
                    else throw std::runtime_error("Unknown sampler kind");
                };
#ifdef BITMAP_INSTANCE_BASELINE
                try { run(); }
                catch (const std::runtime_error &) { ++samplers; Check(false, "public sampler replacement availability"); continue; }
#else
                run();
#endif
            } else throw std::runtime_error("Unknown fixture tag");
            std::string extra; Require(!(row.stream >> extra), "fixture exhausted");
        }
        Require(instances == 256u && samplers == 1632u, "complete native corpus"); Boundaries();
        for (const auto &[field, count] : fields) std::cerr << field << ": " << count << '\n';
        std::cout << instances << " native instances, " << samplers << " repeated sampler cases; " << checks << " exact checks, " << failures << " mismatches.\n";
        return failures == 0u ? 0 : 1;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 2; }
}
