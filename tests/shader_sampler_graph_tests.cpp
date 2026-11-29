#include "engine/rendering/plug_shader.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/resources/plug_file_gpu.h"
#include "format/materials/shader_requirement_archive_codec.h"
#include "format/materials/shader_node_archive_codec.h"
#include "format/archive/system_archive_nod.h"
#include "engine/rendering/plug_material.h"
#include "engine/game/material_render_definition.h"
#include "format/archive/archive_class_ids.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
u32 record = 0, checks = 0, failures = 0;
void Check(bool ok, const char *message) {
    ++checks;
    if (!ok) {
        if (failures < 16) std::cerr << "Record " << record << ": " << message << '\n';
        ++failures;
    }
}
u32 Bits(float value) { u32 result; std::memcpy(&result, &value, 4); return result; }
float Float(u32 value) { float result; std::memcpy(&result, &value, 4); return result; }
CMwId Id(u32 value) { CMwId id; if (value != 0xffffffffu) id.SetNumber(value); return id; }
u32 IdWord(const CMwId &id) {
    u32 result = 0xffffffffu;
    if (!id.IsInvalid()) Check(id.TryGetNumber(result) != 0, "Non-numeric fixture name");
    return result;
}
struct Row {
    std::istringstream input;
    explicit Row(const std::string &line) : input(line) {}
    u32 Next() {
        std::string value;
        if (!(input >> value)) throw std::runtime_error("Truncated sampler fixture");
        return static_cast<u32>(std::stoul(value, nullptr, 16));
    }
    void Eq(u32 value, const char *label) {
        const auto expected = Next();
        if (value != expected && failures < 16)
            std::cerr << std::hex << "  actual=" << value << " expected=" << expected << std::dec << '\n';
        Check(value == expected, label);
    }
};
u32 Flags(const CPlugShader &shader) {
    return TmnfFormat::ShaderRequirementArchiveCodec::Encode(shader.Requirement())[0];
}
u32 Refs(CMwNod &node) { const auto count = node.MwAddRef() - 1; node.MwRelease(); return static_cast<u32>(count); }
struct Probe : CPlugBitmapApply {
    void Bind(CPlugShader *owner, CPlugBitmap *bitmap) {
        shader_ = owner; bitmap_ = bitmap; samplerFlags_ = 0x604u;
    }
    void Seed(Row &row, CPlugShader *owners, CPlugBitmap *bitmaps) {
        const u32 owner = row.Next(), bitmap = row.Next();
        shader_ = owner ? &owners[owner - 1u] : nullptr;
        bitmap_ = bitmap ? &bitmaps[bitmap - 1u] : nullptr;
        samplerName_ = Id(row.Next()); samplerFlags_ = row.Next(); borderColor_.value = row.Next();
        mipMapLodBias_ = Float(row.Next()); bumpEnvironmentScale_ = Float(row.Next());
        uvState_ = row.Next(); textureOperation_ = row.Next();
        const auto transforms = row.Next();
        std::array<float, 6> xy; for (auto &value : xy) value = Float(row.Next());
        std::array<float, 16> matrix; for (auto &value : matrix) value = Float(row.Next());
        if (transforms & 1u) texCoordTransfo_ = xy;
        if (transforms & 2u) texCoordMatrix_ = matrix;
    }
};
struct Context {
    std::array<CPlugShader, 2> owners;
    std::array<CPlugBitmap, 2> bitmaps;
    Probe dst, src;
    Context() { for (auto &bitmap : bitmaps) bitmap.MwForceRef(100); }
    void Ready() {
        for (auto &bitmap : bitmaps) bitmap.MwForceRef(100);
        for (auto &owner : owners) owner.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({0u, 0u});
    }
    void BitmapInput(Row &row) {
        const auto flags = row.Next(), filter = row.Next(), u = row.Next(), v = row.Next(), w = row.Next();
        auto &bitmap = bitmaps[0];
        bitmap.SetDefaultTexFilter(filter);
        bitmap.SetDefaultTexAddress(static_cast<EGxTexAddress>(u), static_cast<EGxTexAddress>(v), static_cast<EGxTexAddress>(w));
        if (flags & 1u) {
            const auto previous = CPlugFileImg::s_NonPowOfTwoSupport;
            CPlugFileImg::s_NonPowOfTwoSupport = CPlugFileImg::ENonPowOfTwo_Conditional;
            auto image = MakeMwNod<CPlugFileImg>();
            image->AssignPixels(3u, 1u, 1u, CPlugFileImg::EFormat_RGB8, std::vector<unsigned char>(9u));
            bitmap.SetImage(image.Get());
            CPlugFileImg::s_NonPowOfTwoSupport = previous;
        }
        auto &tc = bitmap.DefaultTexCoord();
        tc.useScale = (flags & 2u) != 0; tc.forceGenerate = (flags & 4u) != 0; tc.generatedUv = (flags >> 3u) % 24u;
        tc.scale = {Float(row.Next()), Float(row.Next())};
        tc.translation = {Float(row.Next()), Float(row.Next())}; tc.rotation = Float(row.Next());
    }
    void State(Row &row) {
        row.Eq(dst.Shader() == nullptr ? 0u : dst.Shader() == &owners[0] ? 1u : 2u, "Owner differs");
        row.Eq(dst.Bitmap() == nullptr ? 0u : dst.Bitmap() == &bitmaps[0] ? 1u : 2u, "Bitmap differs");
        row.Eq(IdWord(dst.SamplerName()), "Name differs");
        row.Eq(dst.SamplerFlags(), "Sampler flags differ"); row.Eq(dst.BorderColor().value, "Border differs");
        row.Eq(Bits(dst.MipMapLodBias()), "LOD bias bits differ"); row.Eq(Bits(dst.BumpEnvironmentScale()), "Bump scale differs");
        row.Eq(dst.UvState(), "UV state differs"); row.Eq(dst.TextureOperation(), "Texture operation differs");
        row.Eq((dst.TexCoordTransfo() ? 1u : 0u) | (dst.TexCoordMatrix() ? 2u : 0u), "Transform presence differs");
        for (u32 i = 0; i < 6; ++i) row.Eq(dst.TexCoordTransfo() ? Bits(dst.TexCoordTransfo()->at(i)) : 0u, "2D transform differs");
        for (u32 i = 0; i < 16; ++i) row.Eq(dst.TexCoordMatrix() ? Bits(dst.TexCoordMatrix()->at(i)) : 0u, "3D transform differs");
        row.Eq(Flags(owners[0]), "First owner notification differs"); row.Eq(Flags(owners[1]), "Second owner notification differs");
        row.Eq(Refs(bitmaps[0]), "First bitmap references differ"); row.Eq(Refs(bitmaps[1]), "Second bitmap references differ");
        row.Eq(dst.IsBorderColorUsed(), "Border predicate differs");
        row.Eq(dst.CPlugBitmapAddress::NeedTexCoord(), "Address coordinate predicate differs");
        row.Eq(dst.NeedTexCoord(), "Apply coordinate predicate differs");
    }
};
void Scalar(Row &row) {
    Context c;
    const u32 op = row.Next(); c.dst.Seed(row, c.owners.data(), c.bitmaps.data());
    const u32 x = row.Next(), y = row.Next(), z = row.Next(); c.BitmapInput(row); c.Ready();
    auto &s = c.dst;
    switch (op) {
        case 0: s.CPlugBitmapSampler::SetDefaultProperties(); break;
        case 1: s.SetFiltering(x); break;
        case 2: s.SetMipMapLodBias(Float(x)); break;
        case 3: s.SetTreeMipLodBiasStartZ(Float(x)); break;
        case 4: s.SetMaxMipLevel(x); break;
        case 5: s.SetBorderColorSM3({x}); break;
        case 6: s.SetTexAddress(x, y, z); break;
        case 7: s.SetTexAddressU(x); break;
        case 8: s.SetTexAddressV(x); break;
        case 9: s.SetTexAddressW(x); break;
        case 10: s.SetUseBitmapDefaults(x % 2u); break;
        case 11: s.ApplyBitmapDefaults(); break;
        case 12: s.CheckNonPow2Requirements(); break;
        case 13: s.CPlugBitmapSampler::OnBitmapDirty(); break;
        case 14: s.OnBitmapDirty(); break;
        case 15: s.SetUseBitmapTcScale(x % 2u); break;
        case 16: s.Force3Components(x % 2u); break;
        case 17: s.SetSkipAuto_m11_01(x % 2u); break;
        case 18: s.SetTexOp(x); break;
        case 19: s.SetTexInput(x); break;
        case 20: s.SetTexArg(x); break;
        case 21: s.SetTexOutput(x); break;
        case 22: s.EnableTexCoordTransfo(x % 2u, (y / 3u / 2u) % 2u); break;
        case 23: s.SetDefaultProperties(); break;
        default: throw std::runtime_error("Unknown sampler operation");
    }
    c.State(row);
}
void Copy(Row &row) {
    Context c; const u32 op = row.Next();
    c.dst.Seed(row, c.owners.data(), c.bitmaps.data()); c.src.Seed(row, c.owners.data(), c.bitmaps.data());
    const u32 replacement = row.Next(), newOwner = row.Next(), coordinate = row.Next(); c.Ready();
    auto *bitmap = replacement ? &c.bitmaps.at(replacement - 1u) : nullptr;
    switch (op) {
        case 0: c.dst.SetBitmap(bitmap); break;
        case 1: c.dst.CreateBitmapAddress(newOwner ? &c.owners.at(newOwner - 1u) : nullptr, bitmap, coordinate); break;
        case 2: c.dst.CopyFromBitmapSampler(c.src); break;
        case 3: c.dst.CopyFromBitmapAddress(c.src); break;
        case 4: c.dst.CopyFromBitmapApply(c.src); break;
        default: throw std::runtime_error("Unknown copy operation");
    }
    c.State(row);
}
struct Gpu : CPlugFileGPU {
    Gpu() { Publish(0x300u, {}); }
    bool Compile(int, std::string *) override { return true; }
    void Alpha(u32 index) { outputAlphaTextureApplyIndex_ = index; }
    void Names(std::vector<CMwId> names) { samplerNames_ = std::move(names); }
};
void Layers(Row &row) {
    std::array<CPlugBitmap, 2> bitmaps;
    for (auto &bitmap : bitmaps) bitmap.MwForceRef(100);
    CPlugShaderApply shader;
    const u32 flags = row.Next(), req = row.Next(), passes = row.Next(), presence = row.Next();
    const std::array<u32, 2> alpha{row.Next(), row.Next()};
    for (u32 i = 0; i < passes; ++i) {
        auto pass = MakeMwNod<CPlugShaderPass>();
        if (presence & (1u << i)) { auto gpu = MakeMwNod<Gpu>(); gpu->Alpha(alpha[i]); Check(pass->SetFileGpu(1u, gpu.Get()), "GPU binding failed"); }
        shader.AddPass(pass.Get());
    }
    shader.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({flags, req});
    for (u32 i = 0; i < 3; ++i) {
        const u32 coordinate = row.Next(), operation = row.Next();
        auto *layer = shader.AddTextureApply(&bitmaps[i % 2u], operation, coordinate);
        row.Eq(Flags(shader), "Layer-add dirty flags differ");
        row.Eq(TmnfFormat::ShaderRequirementArchiveCodec::Encode(shader.Requirement())[1], "Layer-add count flags differ");
        row.Eq(shader.GetBitmapAdrToRenderCount(), "Layer count differs");
        row.Eq(layer->SamplerFlags(), "New layer sampler differs"); row.Eq(Bits(layer->MipMapLodBias()), "New layer LOD differs");
        row.Eq(layer->UvState(), "New layer coordinates differ"); row.Eq(layer->TextureOperation(), "New layer operation differs");
        const auto *output = shader.GetTextureApplyOutputAlpha(); u32 found = 0xffffffffu;
        for (u32 j = 0; j < shader.GetBitmapAdrToRenderCount(); ++j) if (shader.GetLayer(j) == output) found = j;
        row.Eq(found, "Output-alpha layer differs");
        Check(layer == shader.GetRenderBeforeAt(i) && layer == shader.GetBitmapAdrToRenderFromId(i) &&
                shader.GetRenderBeforeCount() == i + 1u, "Layer accessors still use GPU passes");
    }
    shader.SetDirty(0, 0); shader.RemoveTextureApplyAt(1u);
    row.Eq(Flags(shader), "Remove-one notification differs"); row.Eq(shader.GetBitmapAdrToRenderCount(), "Remove-one count differs");
    row.Eq(shader.GetPassToRenderCount(), "Remove-one changed passes"); row.Eq(Refs(bitmaps[0]), "Remove-one first references differ");
    row.Eq(Refs(bitmaps[1]), "Remove-one second references differ");
    shader.SetDirty(0, 0); shader.RemoveLayers();
    row.Eq(Flags(shader), "Remove-all notification differs"); row.Eq(shader.GetBitmapAdrToRenderCount(), "Remove-all count differs");
    row.Eq(shader.GetPassToRenderCount(), "Remove-all changed passes"); row.Eq(Refs(bitmaps[0]), "Remove-all first references differ");
    row.Eq(Refs(bitmaps[1]), "Remove-all second references differ");
    row.Eq(shader.GetTextureApplyOutputAlpha() != nullptr, "Empty alpha output differs");
}
void Samplers(Row &row) {
    Gpu gpu; const auto count = row.Next(); std::vector<CMwId> names;
    for (u32 i = 0; i < 8; ++i) { const auto name = row.Next(); row.Next(); if (i < count) names.push_back(Id(name)); }
    gpu.Names(std::move(names)); const auto query = Id(row.Next());
    row.Eq(gpu.FindSamplerIndex(query), "GPU sampler lookup differs");
}
void Events(Row &row) {
    const auto kind = row.Next(), expectedCount = row.Next();
    struct Bitmap : CPlugBitmap {
        std::function<void()> onDeath;
        ~Bitmap() override { if (onDeath) onDeath(); }
    };
    CPlugShaderApply owner0; CPlugShader owner1; Probe dst, src;
    std::array<Bitmap *, 2> bitmaps{new Bitmap, new Bitmap};
    std::array<bool, 2> dead{};
    std::vector<std::array<u32, 12>> events;
    bool collect = true;
    const auto refs = [&](u32 i) { return dead[i] ? 0u : Refs(*bitmaps[i]); };
    for (u32 i = 0; i < 2; ++i) {
        bitmaps[i]->MwForceRef(100);
        bitmaps[i]->onDeath = [&, i] {
            dead[i] = true;
            if (collect) events.push_back({i + 1u, Flags(owner0), Flags(owner1), refs(0), refs(1),
                dst.Bitmap() == nullptr ? 0u : dst.Bitmap() == bitmaps[0] ? 1u : 2u,
                dst.Shader() == nullptr ? 0u : dst.Shader() == &owner0 ? 1u : 2u,
                owner0.GetBitmapAdrToRenderCount(), owner0.GetLayer(0) != nullptr,
                owner0.GetLayer(1) != nullptr, owner0.GetLayer(2) != nullptr, kind});
        };
    }
    if (kind < 3u) {
        dst.Bind(&owner0, bitmaps[0]); src.Bind(&owner1, bitmaps[1]);
        bitmaps[0]->MwForceRef(1); bitmaps[1]->MwForceRef(7);
        owner0.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({0u, 0u});
        owner1.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({0u, 0u});
        if (kind == 0u) dst.SetBitmap(bitmaps[1]);
        if (kind == 1u) dst.CreateBitmapAddress(&owner1, bitmaps[1], 3u);
        if (kind == 2u) dst.CopyFromBitmapSampler(src);
    } else {
        for (u32 i = 0; i < 2; ++i) { owner0.AddTextureApply(bitmaps[i], 1u, 0u); bitmaps[i]->MwForceRef(1); }
        owner0.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({0u, 0u});
        owner1.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({0u, 0u});
        if (kind == 3u) owner0.RemoveTextureApplyAt(0u); else owner0.RemoveTextureApplys();
    }
    Check(events.size() == expectedCount, "Destruction event count differs");
    for (u32 i = 0; i < expectedCount; ++i)
        for (u32 j = 0; j < 12; ++j) row.Eq(i < events.size() ? events[i][j] : 0xffffffffu, "Destruction ordering differs");
    row.Eq(Flags(owner0), "Final first-owner flags differ"); row.Eq(Flags(owner1), "Final second-owner flags differ");
    row.Eq(owner0.GetBitmapAdrToRenderCount(), "Final layer count differs");
    row.Eq(refs(0), "Final first references differ"); row.Eq(refs(1), "Final second references differ");
    collect = false;
    dst.SetBitmap(nullptr); src.SetBitmap(nullptr); owner0.RemoveLayers();
    for (u32 i = 0; i < 2; ++i) if (!dead[i]) { bitmaps[i]->MwForceRef(1); bitmaps[i]->MwRelease(); }
}
void Integration() {
    CPlugShaderApply shaderWithNullBitmap; shaderWithNullBitmap.AddTextureApply(nullptr, 1u, 0u);
    CSystemArchiveNod archive;
    Check(TmnfFormat::ShaderNodeArchiveCodec::OnNodLoaded(archive, shaderWithNullBitmap) &&
            shaderWithNullBitmap.GetLayer(0u)->Shader() == &shaderWithNullBitmap,
          "Opaque null-bitmap finalization did not assign the layer owner");
    MaterialRenderDefinition definition;
    definition.SetShaderRenderDeviceWord(0u);
    std::vector<MaterialRenderBitmapDefinition> bitmaps(2);
    bitmaps[0].renderClassId = TMNF_CLASS_CPlugBitmapRenderCamera;
    bitmaps[1].renderClassId = TMNF_CLASS_CPlugBitmapRenderWater;
    bitmaps[1].archivedFlags4c = 0x200005u;
    bitmaps[1].archivedFlags54 = 0x01000000u;
    bitmaps[1].fileGen.emplace(); bitmaps[1].fileGen->kind = 2u;
    auto image = std::make_shared<MaterialRenderImageDefinition>();
    image->nativeBlendFromOpacityEligible = true; bitmaps[1].image = image;
    definition.ReplaceBitmaps(std::move(bitmaps));
    CPlugMaterial material; material.SetReplayRenderDefinition(definition);
    auto *shader = dynamic_cast<CPlugShaderApply *>(material.ReplayArchiveShader());
    Check(shader != nullptr && shader->GetBitmapAdrToRenderCount() == 2u && shader->GetPassToRenderCount() == 0u,
          "Replay bitmap bridge still invents GPU passes");
    if (shader != nullptr) {
        CPlugBitmap *bitmap = nullptr; CPlugBitmapAddress *address = nullptr;
        auto *render = shader->FindBitmapRenderByClassId(TMNF_CLASS_CPlugBitmapRenderWater, &bitmap, &address);
        Check(render != nullptr && address == shader->GetLayer(1u) && address->Bitmap() == bitmap,
              "Replay render lookup did not traverse actual layers");
        const auto *metadata = bitmap ? bitmap->ReplayRenderDefinition() : nullptr;
        Check(metadata && metadata != &definition.Bitmaps()[1] && metadata->archivedFlags4c == 0x200005u &&
                metadata->archivedFlags54 == 0x01000000u && metadata->fileGen && metadata->fileGen->kind == 2u &&
                metadata->image == image, "Replay bitmap bridge did not retain exact source metadata");
    }
}
} // namespace

int main(int argc, char **argv) {
    try {
        if (argc != 2) throw std::runtime_error("Expected native sampler fixture");
        std::ifstream stream(argv[1]); if (!stream) throw std::runtime_error("Cannot open native sampler fixture");
        std::string line; u32 records = 0;
        while (std::getline(stream, line)) {
            if (line.empty() || line[0] == '#') continue;
            Row row(line.substr(2)); record = row.Next(); Check(record == records++, "Record sequence differs");
            switch (line[0]) {
                case 'D': { Context c; c.Ready(); c.State(row); break; }
                case 'S': Scalar(row); break;
                case 'C': Copy(row); break;
                case 'L': Layers(row); break;
                case 'G': Samplers(row); break;
                case 'E': Events(row); break;
                default: throw std::runtime_error("Unknown native record");
            }
            std::string extra; Check(!(row.input >> extra), "Unconsumed native record");
        }
        Check(records == 7814u, "Wrong native record count");
        Integration();
        std::cout << records << " original sampler/layer records; " << checks << " checks; " << failures << " mismatches.\n";
        return failures ? 1 : 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
