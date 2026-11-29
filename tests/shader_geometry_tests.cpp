#include "engine/rendering/plug_shader.h"
#include "engine/rendering/plug_material.h"
#include "engine/rendering/plug_visual.h"
#include "engine/rendering/native_bitmap_uv.h"
#include "engine/resources/plug_file_gpu.h"
#include "engine/core/classic_buffer.h"
#include "format/archive/system_archive_nod.h"
#include "format/materials/shader_node_archive_codec.h"
#include "format/materials/shader_requirement_archive_codec.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <type_traits>

namespace {
unsigned checks = 0, failures = 0, record = 0, compileCount = 0, compileTrace = 0;
void Check(bool value, const char *message) {
    ++checks;
    if (!value) {
        if (failures < 12) std::cerr << "Record " << record << ": " << message << '\n';
        ++failures;
    }
}
struct Row {
    std::istringstream input;
    explicit Row(const std::string &line) : input(line) {}
    u32 Next(int base = 10) {
        std::string value;
        if (!(input >> value)) throw std::runtime_error("Truncated native fixture");
        return static_cast<u32>(std::stoul(value, nullptr, base));
    }
};
struct Gpu : CPlugFileGPU {
    unsigned id = 0, after = 0, ok = 0;
    Gpu() { Publish(0x300u, {}); }
    void Seed(unsigned index, u32 before, u32 compiled, bool fixed, unsigned result) {
        id = index; geometry_.inputs = before; after = compiled; fixedFunction_ = fixed; ok = result;
    }
    bool Compile(int force, std::string *error) override {
        Check(force == 1 && error == nullptr, "Wrong lazy-compile arguments");
        ++compileCount; compileTrace = compileTrace * 5u + id + 1u;
        geometry_.inputs = after;
        return ok != 0;
    }
    void Emit(PlugGpuGeometry geometry) { Publish(0xfffe0300u, {}, geometry); }
};
template<class Base> struct Shader : Base {
    unsigned calls = 0, addressCount = 0;
    std::array<CMwNodRef<CPlugBitmapAddress>, 4> addresses;
    std::array<bool, 4> present{};
    u32 GetBitmapAdrToRenderCount() const override { return addressCount; }
    CPlugBitmapAddress *GetBitmapAdrToRenderFromId(u32 i) override {
        return present.at(i) ? addresses.at(i).Get() : nullptr;
    }
    void CheckGeometryRequirement() override {
        if (++calls > 100) throw std::runtime_error("Geometry recursion did not converge");
        Base::CheckGeometryRequirement();
    }
};
template<class Base> void Geometry(Row &row) {
    Shader<Base> shader;
    const u32 initial0 = row.Next(16), initial1 = row.Next(16), flags = row.Next(16);
    std::array<u32, 3> diffuse{row.Next(16), row.Next(16), row.Next(16)};
    if constexpr (std::is_base_of_v<CPlugShaderGeneric, Base>) {
        std::array<u32, 22> material{};
        std::copy(diffuse.begin(), diffuse.end(), material.begin() + 3); material.back() = flags;
        CClassicBufferMemory bytes; bytes.WriteAll(material.data(), sizeof material); bytes.Reset();
        CSystemArchiveNod archive; archive.SetArchiveBuffer(&bytes);
        Check(TmnfFormat::ShaderNodeArchiveCodec::ReadChunk(archive, shader, 0x09004003u), "Material seed failed");
    }
    const unsigned passCount = row.Next(), presence = row.Next();
    shader.addressCount = row.Next(); const unsigned owned = row.Next();
    std::array<CMwNodRef<Gpu>, 3> gpus;
    for (unsigned i = 0; i < 3; ++i) {
        const auto before = row.Next(16), after = row.Next(16), fixed = row.Next(), ok = row.Next();
        gpus[i] = MakeMwNod<Gpu>(); gpus[i]->Seed(i, before, after, fixed != 0, ok);
        if (i < passCount) {
            auto pass = MakeMwNod<CPlugShaderPass>();
            if (presence & (1u << i)) Check(pass->SetFileGpu(0, gpus[i].Get()), "GPU attachment failed");
            shader.AddPass(pass.Get());
        }
    }
    for (unsigned i = 0; i < 4; ++i) {
        shader.present[i] = row.Next() != 0;
        const u32 packed = row.Next(16);
        auto &address = shader.addresses[i]; address = MakeMwNod<CPlugBitmapAddress>();
        address->SetGenerateUV(packed & 0xffu, (packed & 0x100u) != 0u);
        address->CreateBitmapAddress((owned & (1u << i)) ? &shader : nullptr, nullptr, (packed >> 15u) & 31u);
    }
    shader.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({initial0, initial1});
    compileCount = compileTrace = 0;
    shader.CheckGeometryRequirement();
    const auto words = TmnfFormat::ShaderRequirementArchiveCodec::Encode(shader.Requirement());
    Check(words[0] == row.Next(16), "Dirty/render-state word differs");
    Check(words[1] == row.Next(16), "Texture count/render-state word differs");
    const u32 expected = row.Next(16);
    Check(shader.Requirement().GeometryDeclarations() == expected, "Packed geometry declaration differs");
    Check(shader.calls == row.Next(), "Re-entrant geometry call count differs");
    const auto expectedCompiles = row.Next(), expectedTrace = row.Next(16);
    Check(compileCount == expectedCompiles && compileTrace == expectedTrace, "Lazy-compile order differs");
    for (unsigned i = 0; i < 4; ++i) {
        const u32 packed = row.Next(16);
        Check((shader.addresses[i]->UvState() & 0xf81ffu) == (packed & 0xf81ffu), "Bitmap coordinate remapping differs");
        Check(shader.addresses[i]->TextureCoordinateSet() == static_cast<u32>(NativeBitmapUv::TexCoordIndex(packed)),
              "Bitmap index lost native signed extension");
    }
    for (const auto &gpu : gpus) Check(gpu->Geometry().inputs == row.Next(16), "Lazy-compile declaration not retained");
    Check(shader.RequiresVertexNormal() == ((expected & 0x40u) != 0) &&
          shader.RequiresVertexColor() == ((expected & 0x200u) != 0) &&
          shader.RequiresFirstTangent() == ((expected & 0x08000000u) != 0) &&
          shader.RequiresSecondTangent() == ((expected & 0x20000000u) != 0), "Geometry consumer flags differ");
}
void Semantics(Row &row) {
    const bool vertex = row.Next() != 0;
    std::vector<PlugGpuSemantic> inputs, outputs;
    for (unsigned i = row.Next(); i; --i) inputs.push_back({row.Next(), row.Next()});
    for (unsigned i = row.Next(); i; --i) outputs.push_back({row.Next(), row.Next()});
    const auto geometry = ReflectPlugGpuGeometry(vertex, inputs, outputs);
    const auto first = row.Next(16), second = row.Next(16), third = row.Next(16), version = row.Next(16);
    const auto ready = row.Next(), sends = row.Next(); row.Next(); // Diagnostic sink call count is not rendering state.
    Check(geometry.inputs == first, "Reflected input declarations differ");
    Check(geometry.outputs == (vertex ? third : second), "Reflected output semantics differ");
    Check(geometry.texCoordCount == (vertex ? second : 0u), "Highest reflected UV channel differs");
    struct Observer : CMwNod {
        PlugGpuGeometry expected; unsigned count = 0;
        void MwReceiveMessage(u32 *message, CMwNod *sender, u32 *) override {
            auto *gpu = dynamic_cast<CPlugFileGPU *>(sender);
            Check(*message == CPlugFileGPU::ChangedMessage && gpu && gpu->IsReady(), "Publication preceded readiness");
            Check(gpu && gpu->Geometry().inputs == expected.inputs && gpu->Geometry().outputs == expected.outputs &&
                  gpu->Geometry().texCoordCount == expected.texCoordCount, "Notification preceded semantic publication");
            ++count;
        }
    } observer;
    Gpu gpu; observer.expected = geometry; gpu.MwAddReceiver(&observer); gpu.Emit(geometry);
    Check(gpu.Version() == version && gpu.IsReady() == (ready != 0) && observer.count == sends, "Semantic publication differs");
    gpu.MwSubReceiver(&observer);
}
void Bitmap(Row &row) {
    auto word = row.Next(16); const auto index = row.Next(), mode = row.Next(), local = row.Next();
    NativeBitmapUv::SetTexCoordIndex(word, index);
    Check(word == row.Next(16), "Packed bitmap index setter differs");
    NativeBitmapUv::SetGenerateUV(word, mode, local != 0);
    Check(word == row.Next(16), "Packed bitmap generator setter differs");
}
void Material(Row &row) {
    auto first = MakeMwNod<CPlugShader>(), second = MakeMwNod<CPlugShader>();
    first->Requirement().SetGeometryDeclarations(row.Next(16));
    second->Requirement().SetGeometryDeclarations(row.Next(16));
    CPlugMaterial material(first.Get());
    Check(material.ShaderAdd(second.Get(), PlugRenderDevice_PC1, PlugRenderQuality_VLow) != 0,
          "Material did not install the second device shader");
    SPlugVDcls declarations; declarations.MergePacked(0xa5a5a5a5u);
    material.AllShadersGetGeometryRequirement(declarations);
    Check(declarations.Packed() == row.Next(16), "Material lost packed declaration dimensions");
}
void MaterialDeclarations() {
    for (unsigned i = 0; i < 32; ++i) {
        auto shader = MakeMwNod<CPlugShader>(); shader->Requirement().SetGeometryDeclarations(1u << i);
        CPlugMaterial material(shader.Get()); SPlugVDcls declarations;
        declarations.Require(EPlugVDcl_Normal); material.AllShadersGetGeometryRequirement(declarations);
        for (unsigned j = 0; j < 22; ++j) {
            const auto type = static_cast<EPlugVDcl>(j);
            Check(declarations.Requires(type) == ((PlugVDclMask(type) & (1u << i)) != 0u), "Material discarded a declaration");
        }
    }
    auto shader = MakeMwNod<CPlugShaderGeneric>();
    auto pass = MakeMwNod<CPlugShaderPass>(); auto gpu = MakeMwNod<Gpu>();
    gpu->Seed(0, 1u | PlugVDclDefaultMask(EPlugVDcl_TexCoord7), 0, false, 0);
    pass->SetFileGpu(0, gpu.Get()); shader->AddPass(pass.Get());
    CPlugMaterial material(shader.Get()); material.AllShadersCheckGeometryRequirement();
    Check(shader->RequiredTexCoordCount() == 8u && !shader->RequiresVertexNormal(), "Material geometry did not reach shader");
    CPlugVisualIndexedTriangles visual; visual.positions.resize(9u); visual.EnableVertexNormal(0);
    const CPlugShader *selected = shader.Get();
    Check(visual.UpdateVisualFromShaderRequirement(selected, nullptr) == 1 && selected == shader.Get() &&
          visual.TexCoordSetCount() == 8u && !visual.HasVertexNormal(), "Compiled requirements did not reach visual UV allocation");
}
}

int main(int argc, char **argv) {
    try {
        if (argc != 2) throw std::runtime_error("Expected native fixture");
        std::ifstream input(argv[1]); if (!input) throw std::runtime_error("Cannot open native fixture");
        std::string line; unsigned records = 0, geometry = 0, semantics = 0, bitmap = 0, defaults = 0, materials = 0, masks = 0;
        while (std::getline(input, line)) {
            if (line.empty() || line[0] == '#') continue;
            Row row(line.substr(2)); record = row.Next(); Check(record == records++, "Native record sequence differs");
            if (line[0] == 'G') {
                if (row.Next()) Geometry<CPlugShaderApply>(row); else Geometry<CPlugShader>(row);
                ++geometry;
            } else if (line[0] == 'S') { Semantics(row); ++semantics; }
            else if (line[0] == 'U') { Bitmap(row); ++bitmap; }
            else if (line[0] == 'M') { Material(row); ++materials; }
            else if (line[0] == 'V') {
                const auto type = static_cast<EPlugVDcl>(row.Next());
                Check(PlugVDclMask(type) == row.Next(16), "Native declaration mask differs");
                SPlugVDcls declarations; declarations.Require(type);
                Check(declarations.Packed() == row.Next(16), "Native default declaration differs");
                ++masks;
            }
            else if (line[0] == 'D') {
                CPlugBitmapAddress address;
                Check(address.UvState() == row.Next(16), "Default bitmap UV state differs");
                const float scale = address.BumpEnvironmentScale(); u32 bits;
                std::memcpy(&bits, &scale, sizeof bits);
                Check(bits == row.Next(16), "Default bitmap bump scale differs");
                ++defaults;
            }
            else throw std::runtime_error("Unknown native record");
            std::string extra; Check(!(row.input >> extra), "Unconsumed fixture fields");
        }
        Check(geometry == 3872 && semantics == 1082 && bitmap == 768 && defaults == 1 && materials == 1024 && masks == 22,
              "Incomplete native fixture");
        MaterialDeclarations();
        std::cout << records << " original records (" << geometry << " geometry, " << semantics << " signatures, " << bitmap
                  << " UV setters), " << checks << " checks, " << failures << " mismatches.\n";
        return failures ? 1 : 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 2; }
}
