#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/rendering/plug_shader.h"
#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"
#include "engine/resources/system_pack_manager.h"
#include "format/archive/system_archive_nod.h"
#include "format/materials/material_custom_shader_parameter_archive_codec.h"
#include "format/materials/shader_node_archive_codec.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using ShaderCodec = TmnfFormat::ShaderNodeArchiveCodec;
constexpr const char *Names[]{"Anchor0", "Anchor1", "Anchor2", "Anchor3",
                             "Reflect", "Refrac", "Detail", "Diffuse"};
unsigned checks = 0, failures = 0, cases = 0, loads = 0;

void Check(bool okay, const char *field) {
    ++checks;
    if (!okay && ++failures <= 20u) std::cerr << "case " << cases << ": " << field << '\n';
}

u32 Word(std::istringstream &row) {
    u32 word;
    if (!(row >> std::hex >> word)) throw std::runtime_error("Truncated native record");
    return word;
}

void Equal(std::istringstream &row, u32 actual, const char *field) {
    const u32 expected = Word(row);
    if (actual != expected && failures < 20u)
        std::cerr << std::hex << actual << " != " << expected << std::dec << ' ';
    Check(actual == expected, field);
}

u32 Bits(float value) {
    u32 result;
    std::memcpy(&result, &value, sizeof result);
    return result;
}

u32 References(CMwNod &node) {
    const u32 count = node.MwForceRef(0);
    node.MwForceRef(count);
    return count;
}

struct Loader final : CSystemFid::CLoader {
    CClassicBufferMemory bytes;
    mutable u32 opens = 0, closes = 0;

    CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode mode, int forRefs) const override {
        Check(mode == CClassicBuffer::EMode::Read && forRefs == 0, "loader mode");
        ++opens;
        auto &buffer = const_cast<CClassicBufferMemory &>(bytes);
        buffer.Reset();
        return &buffer;
    }
    void CloseBuffer(const CSystemFid *, CClassicBuffer *buffer) const override {
        Check(buffer == &bytes, "closed buffer identity");
        ++closes;
    }
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
};

struct Fixture {
    CSystemEngine engine;
    CSystemEngine::Scope scope{engine};
    std::array<Loader, 7> loaders;
    std::array<CSystemFidFile *, 7> fids{};
    std::array<CMwNodRef<CPlugShader>, 8> loaded;
    std::array<u32, 5> flags{};
    std::vector<const void *> tokens;
    unsigned dataCount = 0, loadCount = 0, releaseCount = 0;
    bool parametersRead = false, reloaded = false;

    Fixture() {
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        const char *paths[]{"Root0.Shader.Gbx", "Root1.Shader.Gbx", "A.Texture.Gbx", "B.Texture.Gbx",
                            "C.Texture.Gbx", "D.Texture.Gbx", "Replacement.Texture.Gbx"};
        for (unsigned i = 0; i < fids.size(); ++i) {
            std::unique_ptr<CSystemFid> owned(engine.GetManagerFile().CreateFidFile());
            fids[i] = static_cast<CSystemFidFile *>(owned.get());
            fids[i]->SetFileName(CFastStringInt(paths[i]));
            fids[i]->SetAssetType(i < 2u ? AssetType::PlugShaderApply : AssetType::PlugBitmap);
            engine.GetLocationData()->AdoptLeave(std::move(owned));
            fids[i]->SetVirtualLoader(&loaders[i], 0);
        }
    }
    ~Fixture() {
        for (auto &node : loaded) node = nullptr;
        for (auto *fid : fids) fid->SetVirtualLoader(nullptr, 0);
    }

    void Complete() const {
        Check(parametersRead && dataCount == 7u && loadCount == 8u && releaseCount == 8u && reloaded,
              "complete native lifetime");
    }

    u32 Token(const void *node) {
        if (node == nullptr) return 0u;
        const auto found = std::find(tokens.begin(), tokens.end(), node);
        if (found != tokens.end()) return static_cast<u32>(found - tokens.begin() + 1);
        tokens.push_back(node);
        return static_cast<u32>(tokens.size());
    }

    void Data(std::istringstream &row) {
        const u32 id = Word(row);
        Check(id == dataCount++, "native asset order");
        std::string hex;
        row >> hex;
        if (hex.empty() || hex.size() % 2u != 0u) throw std::runtime_error("Invalid native asset bytes");
        std::vector<unsigned char> bytes;
        bytes.reserve(hex.size() / 2u);
        for (std::size_t i = 0; i < hex.size(); i += 2u) {
            std::size_t used = 0;
            bytes.push_back(static_cast<unsigned char>(std::stoul(hex.substr(i, 2u), &used, 16)));
            if (used != 2u) throw std::runtime_error("Invalid native asset hex");
        }
        loaders.at(id).bytes.WriteAll(bytes.data(), bytes.size());
    }

    CPlugShader *Load(unsigned slot) {
        CSystemFidParameters parameters;
        if (slot == 3u) {
            const AssetType types[]{AssetType::PlugBitmapSampler, AssetType::PlugFileImg,
                                    AssetType::PlugBitmap, AssetType::PlugShader};
            for (unsigned i = 0; i < 5u; ++i) {
                CMwId id;
                id.SetNumber(100u + i);
                parameters.AddParam(CSystemFidParameters::SParam_Id(id, 2000u + i,
                        i < 4u ? AssetAudience(types[i]) : AnyAssetAudience(), 0));
            }
        }
        if (slot >= 4u) {
            const auto id = CMwId::CreateFromLocalName(slot == 5u ? "Refrac" : "Reflect");
            parameters.AddParam(CPlugMaterialCustom::SBitmap(id, fids[6]));
        }
        if (slot >= 6u)
            parameters.AddParam(TmnfFormat::MaterialCustomShaderParameterArchiveCodec::Decode(flags));
        CSystemFidParameters::Scope frame(parameters, 0);
        CMwNod *raw = nullptr;
        const bool okay = fids[slot == 2u ? 1u : 0u]->LoadNode(raw);
        auto *shader = dynamic_cast<CPlugShader *>(raw);
        if (!okay || shader == nullptr) {
            CMwNodRef<CMwNod> cleanup(raw);
            throw std::runtime_error("Native-positive shader graph rejected");
        }
        return shader;
    }

    void Snapshot(std::istringstream &row, CPlugShader &shader) {
        Equal(row, Token(&shader), "shader identity");
        Equal(row, References(shader), "shader references");
        Equal(row, shader.GetBitmapAdrToRenderCount(), "sampler count");
        for (u32 word : ShaderCodec::StateWords(static_cast<CPlugShaderApply &>(shader)))
            Equal(row, word, "shader state");
        for (unsigned i = 0; i < 8u; ++i) {
            const auto *sampler = dynamic_cast<const CPlugBitmapApply *>(shader.GetBitmapAdrToRenderFromId(i));
            if (sampler == nullptr || sampler->Bitmap() == nullptr)
                throw std::runtime_error("Missing native-positive bitmap apply");
            Equal(row, sampler->Shader() == &shader, "sampler owner");
            Equal(row, sampler->SamplerName() == CMwId::CreateFromLocalName(Names[i]), "sampler name");
            Equal(row, sampler->SamplerFlags(), "sampler flags");
            Equal(row, sampler->BorderColor().value, "sampler border");
            Equal(row, Bits(sampler->MipMapLodBias()), "sampler bias");
            Equal(row, Bits(sampler->BumpEnvironmentScale()), "sampler bump");
            Equal(row, sampler->UvState(), "sampler UV");
            Equal(row, sampler->TextureOperation(), "texture operation");
            auto *bitmap = sampler->Bitmap();
            Equal(row, Token(bitmap), "bitmap identity");
            Equal(row, References(*bitmap), "bitmap references");
            Equal(row, Token(bitmap->RenderPayload()), "render identity");
            for (u32 word : bitmap->NativeFlags()) Equal(row, word, "bitmap flags");
        }
        for (unsigned i = 0; i < fids.size(); ++i) {
            Equal(row, loaders[i].opens, "file opens");
            Equal(row, loaders[i].closes, "file closes");
            Equal(row, fids[i]->LoadedNode() != nullptr, "weak root cache");
        }
        for (const char *name : Names) {
            CPlugMaterialCustom::SBitmap value(CMwId::CreateFromLocalName(name), nullptr);
            Equal(row, shader.fid->Parameters().GetParamValue(value), "collected bitmap key");
            u32 id = 0;
            if (value.bitmapFid != nullptr) {
                const auto found = std::find(fids.begin(), fids.end(), value.bitmapFid);
                Check(found != fids.end(), "collected bitmap FID belongs to fixture");
                id = static_cast<u32>(found - fids.begin() + 1);
            }
            Equal(row, id, "collected bitmap FID");
        }
    }
};

void RejectionBoundaries() {
    CSystemFidParameters parameters;
    parameters.AddParam(CSystemFidParameters::SParam_Id(
            CMwId::CreateFromLocalName("Unrelated"), 1u, AnyAssetAudience(), 0));
    CSystemFidParameters::Scope scope(parameters, 0);
    CSystemArchiveNod archive;
    CPlugShaderApply shader;
    shader.AddPass(new CPlugShaderPass);
    Check(ShaderCodec::OnNodLoaded(archive, shader), "nondefault pass graph finalizes");
    Check(shader.GetPassToRenderCount() == 1u, "finalization retains the empty pass");
    shader.RemovePasses();
    archive.Fail();
    Check(!ShaderCodec::OnNodLoaded(archive, shader), "failed archive stays rejected");
}
}  // namespace

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    try {
        CSystemPackManager packs;
        CSystemEngine::s_PackManager = &packs;
        std::ifstream input(argv[1]);
        if (!input) throw std::runtime_error("Missing native fixture");
        std::array<std::array<bool, 3>, 256> seen{};
        std::unique_ptr<Fixture> fixture;
        std::string line;
        while (std::getline(input, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line);
            char tag;
            row >> tag;
            if (tag == 'B') {
                const u32 seed = Word(row), mode = Word(row);
                Check(!seen.at(seed).at(mode), "unique native lifetime");
                seen.at(seed).at(mode) = true;
                if (fixture) fixture->Complete();
                fixture.reset();
                fixture = std::make_unique<Fixture>();
                ++cases;
            } else if (!fixture) throw std::runtime_error("Missing native lifetime header");
            else if (tag == 'P') {
                Check(!fixture->parametersRead, "one shader parameter input");
                fixture->parametersRead = true;
                for (u32 &word : fixture->flags) word = Word(row);
            } else if (tag == 'D') fixture->Data(row);
            else if (tag == 'L') {
                const u32 slot = Word(row);
                Check(slot == fixture->loadCount++, "native load order");
                fixture->loaded.at(slot) = fixture->Load(slot);
                fixture->Snapshot(row, *fixture->loaded[slot]);
                ++loads;
            } else if (tag == 'F') {
                const u32 slot = Word(row);
                Check(slot == fixture->releaseCount++, "native release order");
                fixture->loaded.at(slot) = nullptr;
                for (auto *fid : fixture->fids) Equal(row, fid->LoadedNode() != nullptr, "release cache state");
            } else if (tag == 'R') {
                Check(Word(row) == 0u && !fixture->reloaded, "one root reload");
                fixture->reloaded = true;
                fixture->tokens.clear();
                const CMwNodRef<CPlugShader> reloaded(fixture->Load(0));
                fixture->Snapshot(row, *reloaded);
                ++loads;
            } else throw std::runtime_error("Unknown native record");
            row >> std::ws;
            Check(row.eof(), "unconsumed native words");
        }
        if (fixture) fixture->Complete();
        fixture.reset();
        Check(cases == 768u && loads == 6912u, "complete native corpus");
        RejectionBoundaries();
        CSystemEngine::s_PackManager = nullptr;
        std::cout << cases << " lifetimes, " << loads << " loads, " << checks << " checks, "
                  << failures << " mismatches\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 2;
    }
    return failures ? 1 : 0;
}
