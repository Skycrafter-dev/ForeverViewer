#include "format/materials/shader_node_archive_codec.h"
#include "format/materials/material_node_archive_codec.h"
#include "format/archive/system_archive_nod.h"
#include "engine/core/classic_buffer.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>

namespace {
using Codec = TmnfFormat::ShaderNodeArchiveCodec;
using Archive = CSystemArchiveNod;
constexpr u32 Shader = 0x09026000u, Material = 0x09079000u, End = 0xfacade01u, Null = 0xffffffffu;
unsigned cases = 0, checks = 0, failures = 0, positiveCases = 0, positiveFailures = 0;
void Check(bool ok, const char *message) {
    ++checks;
    if (!ok) { if (failures < 15) std::cerr << "case " << cases << ": " << message << '\n'; ++failures; }
}
void Word(CClassicBufferMemory &buffer, u32 value) {
    const unsigned char bytes[] = {static_cast<unsigned char>(value),static_cast<unsigned char>(value >> 8u),
        static_cast<unsigned char>(value >> 16u),static_cast<unsigned char>(value >> 24u)};
    buffer.WriteAll(bytes,4);
}
std::vector<std::string> Fields(const std::string &line) {
    std::istringstream input(line); std::vector<std::string> fields; std::string field;
    while (std::getline(input,field,'\t')) fields.push_back(field);
    return fields;
}
std::vector<unsigned char> Unhex(const std::string &hex) {
    std::vector<unsigned char> bytes;
    for (std::size_t i=0;i<hex.size();i+=2) bytes.push_back(std::stoul(hex.substr(i,2),nullptr,16));
    return bytes;
}
struct MemoryLoader : CSystemFid::CLoader {
    CClassicBufferMemory bytes;
    mutable unsigned opened=0,closed=0,referenceOpens=0;
    CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode mode, int refs) const override {
        Check(mode==CClassicBuffer::EMode::Read && (refs==0 || refs==1),"shader source opening contract");
        referenceOpens+=refs!=0;
        ++opened; auto &buffer=const_cast<CClassicBufferMemory &>(bytes); buffer.Reset(); return &buffer;
    }
    void CloseBuffer(const CSystemFid *, CClassicBuffer *buffer) const override {
        Check(buffer==&bytes,"shader source buffer identity"); ++closed;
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
    unsigned expectedReferenceOpens=0;
    Fixture(u32 type, u32 count, bool compressed, u32 archiveFlags=9) {
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        std::unique_ptr<CSystemFid> fid(engine.GetManagerFile().CreateFidFromArchiveFlags(archiveFlags));
        source=static_cast<CSystemFidFile *>(fid.get()); source->SetFileName(CFastStringInt("Shader.Gbx"));
        engine.GetLocationData()->AdoptLeave(std::move(fid)); source->SetVirtualLoader(&loader,0);
        const unsigned char header[]={'G','B','X',6,0,'B','U',static_cast<unsigned char>(compressed ? 'C' : 'U'),'R'};
        loader.bytes.WriteAll(header,sizeof header);
        for (u32 word : {type,0u,count,0u}) Word(loader.bytes,word);
    }
    ~Fixture() { owner.reset(); source->SetVirtualLoader(nullptr,0); }
    CMwNod *Load(CClassicBufferMemory &body,bool compressed,bool positive=true) {
        if (compressed) loader.bytes.AddCompressedBlock(body); else loader.bytes.WriteAll(body.Data(),body.GetActualSize());
        CMwNod *raw=nullptr; const bool good=source->LoadNode(raw); owner.reset(raw);
        if (positive) { ++positiveCases; positiveFailures+=!good; Check(good,"public shader load succeeds"); }
        else Check(!good && !raw && !source->LoadedNode(),"unsupported or malformed shader fails without stale cache");
        Check(loader.opened==1+expectedReferenceOpens && loader.closed==loader.opened &&
            loader.referenceOpens==expectedReferenceOpens,"balanced shader source lifetime");
        if (good) {
            CMwNod *cached=nullptr;
            Check(source->LoadNode(cached) && cached==raw && loader.opened==1+expectedReferenceOpens,"shader cache identity");
        }
        return raw;
    }
};
void SameState(const CPlugShaderApply &shader, const std::vector<std::string> &row, std::size_t offset) {
    const auto words=Codec::StateWords(shader);
    for (std::size_t i=0;i<words.size();++i) {
        if (words[i]!=std::stoul(row[offset+i]) && failures<15)
            std::cerr << "word " << i << ": " << words[i] << " != " << row[offset+i] << '\n';
        Check(words[i]==std::stoul(row[offset+i]),"unchanged native shader state");
    }
    Check(shader.RequiresVertexNormal()==((words[2]&0x40u)!=0),"native normal requirement reaches consumers");
    Check(shader.RequiresVertexColor()==((words[2]&0x200u)!=0),"native color requirement reaches consumers");
}
void NativeCase(const std::vector<std::string> &row, const std::vector<std::string> &finalized) {
    Check(row.size()==64,"native shader trace shape"); if (row.size()!=64) return;
    const auto payload=Unhex(row[2]);
    CClassicBufferMemory bytes; bytes.WriteAll(payload.data(),payload.size()); bytes.Reset();
    Archive archive; archive.SetArchiveBuffer(&bytes); CPlugShaderApply standalone;
    while (archive.Good() && bytes.GetCurOffset()<bytes.GetActualSize()) {
        unsigned long chunk=0; archive.ReadNatural(&chunk,1,0);
        if (!Codec::ReadChunk(archive,standalone,chunk)) { Check(false,"direct native shader chunk read"); break; }
    }
    Check(archive.Good() && bytes.GetCurOffset()==std::stoul(row[3]),"native shader byte consumption");
    SameState(standalone,row,4);
    Check(Codec::OnNodLoaded(archive,standalone),"direct native OnNodLoaded");
    SameState(standalone,row,34);
    const bool compressed=cases%2;
    Fixture fixture(Shader,1,compressed); CClassicBufferMemory body;
    body.WriteAll(payload.data(),payload.size()); Word(body,End);
    auto *shader=dynamic_cast<CPlugShaderApply *>(fixture.Load(body,compressed));
    if (!shader) return;
    Check(finalized.size()==32 && finalized[0]=="D" && std::stoul(finalized[1])==cases-1,
          "native post-parameterization trace shape/order");
    SameState(*shader,row,34);
    Check(shader->IsDirty() && shader->IsVisionDirty(),"native finalization dirty flags");
    Check(shader->ArchiveFlags()==Codec::StateWords(*shader)[1],"shader flags reach engine-side consumers");
    Fixture parameterized(Shader,1,compressed,1);
    auto *specialized=dynamic_cast<CPlugShaderApply *>(parameterized.Load(body,compressed));
    if (specialized && finalized.size()==32) SameState(*specialized,finalized,2);
}
void GraphsAndFailures() {
    for (unsigned compressed=0;compressed<2;++compressed) {
        ++cases; Fixture fixture(Material,2,compressed); CClassicBufferMemory body;
        for (u32 word : {Material,1u,3u,1u,Shader,0x09002016u,0xb003f800u,0x0000fff0u,0x3f800000u,Null}) Word(body,word);
        const unsigned char visible[]={4,0}; body.WriteAll(visible,2); Word(body,End); Word(body,End);
        auto *material=dynamic_cast<CPlugMaterial *>(fixture.Load(body,compressed));
        if (!material) continue;
        const auto &devices=TmnfFormat::MaterialNodeArchiveCodec::Devices(*material);
        Check(devices.size()==1,"typed material retains inline shader record");
        auto *shader=devices.empty() ? nullptr : dynamic_cast<CPlugShaderApply *>(devices[0].ActiveShader());
        Check(shader && shader->VisibleId()==4 && shader->IsDirty(),"inline shader owns finalized native visibility");
    }
    for (u32 bad=0;bad<9;++bad) {
        ++cases; Fixture fixture(bad==7 ? 0x09002000u : bad==8 ? 0x09004000u : Shader,2,false);
        CClassicBufferMemory body;
        if (bad==0) { Word(body,0x0900200e); Word(body,Null); Word(body,1); }
        if (bad==1) { Word(body,Shader+2); Word(body,1); }
        if (bad==2) { Word(body,0x09004003); Word(body,0); }
        if (bad==3) { Word(body,0x09002016); Word(body,0); Word(body,0); Word(body,0); Word(body,0); }
        if (bad==4) { for (u32 word : {0x0900200eu,Null,0u,Null,7u}) Word(body,word); }
        if (bad==5) { for (u32 word : {0x09002007u,1u,0x09056000u,End,0u,Null}) Word(body,word); }
        if (bad==6) { Word(body,0x09002016); }
        Word(body,End);
        fixture.Load(body,false,false);
    }
    // Nondefault scopes are now qualified for passless shader graphs.
    ++cases; Fixture fixture(Shader,1,false); CClassicBufferMemory body; Word(body,End);
    fixture.expectedReferenceOpens=1;
    CPlugMaterialCustom custom; custom.UpdateFidParameters();
    CSystemFidParameters::Scope parameters(custom.FidParameters(),0); fixture.Load(body,false);
}
}
int main(int argc,char **argv) {
    if (argc!=3) return 2;
    std::ifstream input(argv[1]), finalized(argv[2]);
    Check(input.good() && finalized.good(),"native shader traces exist"); std::string line, finalLine;
    while (std::getline(input,line)) {
        ++cases; Check(bool(std::getline(finalized,finalLine)),"post-parameterization row exists");
        NativeCase(Fields(line),Fields(finalLine));
    }
    Check(!std::getline(finalized,finalLine),"no extra post-parameterization rows");
    GraphsAndFailures();
    std::cout << cases << " cases, " << checks << " checks, " << failures << " failures\n"
              << "Positive shader load failures: " << positiveFailures << '/' << positiveCases << '\n';
    return failures ? 1 : 0;
}
