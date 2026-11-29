#include "format/materials/shader_pass_archive_codec.h"
#include "engine/core/classic_buffer.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"
#include "engine/rendering/plug_vertex_stream.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/resources/plug_file_gpu.h"
#include "format/archive/system_archive_nod.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>

namespace {
using Codec=TmnfFormat::ShaderPassArchiveCodec;
constexpr u32 Pass=0x09067000u, End=0xfacade01u, Null=0xffffffffu;
unsigned cases=0,checks=0,failures=0,positiveCases=0,positiveFailures=0;
void Check(bool okay,const char *message) {
    ++checks;
    if (!okay) { if (failures<15) std::cerr << "case " << cases << ": " << message << '\n'; ++failures; }
}
void Word(CClassicBufferMemory &buffer,u32 value) {
    const unsigned char bytes[]={static_cast<unsigned char>(value),static_cast<unsigned char>(value>>8u),
        static_cast<unsigned char>(value>>16u),static_cast<unsigned char>(value>>24u)};
    buffer.WriteAll(bytes,4);
}
void String(CClassicBufferMemory &buffer,const std::string &value) {
    Word(buffer,value.size()); buffer.WriteAll(value.data(),value.size());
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
u32 ReadWord(const std::vector<unsigned char> &bytes,std::size_t offset) {
    return u32(bytes.at(offset)) | u32(bytes.at(offset+1))<<8u | u32(bytes.at(offset+2))<<16u | u32(bytes.at(offset+3))<<24u;
}
std::string Id(const CMwId &id) {
    if (id.IsInvalid()) return "i";
    u32 number;
    if (id.TryGetNumber(number)) return "n:"+std::to_string(number);
    std::string result="l:"; constexpr char hex[]="0123456789abcdef";
    for (const unsigned char *p=reinterpret_cast<const unsigned char *>(id.GetString());p && *p;++p) {
        result+=hex[*p>>4]; result+=hex[*p&15];
    }
    return result;
}
struct MemoryLoader : CSystemFid::CLoader {
    CClassicBufferMemory bytes;
    mutable unsigned opened=0,closed=0,refs=0;
    CClassicBuffer *OpenBuffer(const CSystemFid *,CClassicBuffer::EMode mode,int forRefs) const override {
        Check(mode==CClassicBuffer::EMode::Read,"pass source opening mode"); ++opened; refs+=forRefs!=0;
        auto &buffer=const_cast<CClassicBufferMemory &>(bytes); buffer.Reset(); return &buffer;
    }
    void CloseBuffer(const CSystemFid *,CClassicBuffer *buffer) const override {
        Check(buffer==&bytes,"pass source buffer identity"); ++closed;
    }
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
};
struct Fixture {
    CSystemEngine engine;
    CSystemEngine::Scope scope{engine};
    MemoryLoader loader;
    CSystemFidFile *source;
    std::array<CSystemFid *,8> fids{};
    std::unique_ptr<CMwNod> discarded,owner;
    unsigned expectedRefs=0;
    Fixture(bool compressed,bool discardedFirst=false,u32 nodeCount=9u,bool gpuReferences=false) {
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        const auto makeFid=[&](const std::string &name) {
            std::unique_ptr<CSystemFid> fid(engine.GetManagerFile().CreateFidFromArchiveFlags(9));
            auto *result=static_cast<CSystemFidFile *>(fid.get()); result->SetFileName(CFastStringInt(name.c_str()));
            engine.GetLocationData()->AdoptLeave(std::move(fid)); return result;
        };
        source=makeFid("Pass.Gbx"); source->SetVirtualLoader(&loader,0);
        for (unsigned i=0;i<8;++i) fids[i]=makeFid("Gpu"+std::to_string(i+1)+".Gbx");
        if (discardedFirst) { discarded=std::make_unique<CPlugVertexStream>(); fids[0]->SetNod(discarded.get()); }
        const unsigned char header[]={'G','B','X',6,0,'B','U',static_cast<unsigned char>(compressed?'C':'U'),'R'};
        loader.bytes.WriteAll(header,sizeof header);
        for (u32 value : {Pass,0u,nodeCount,8u,0u,0u}) Word(loader.bytes,value);
        for (unsigned i=0;i<8;++i) {
            Word(loader.bytes,9u); String(loader.bytes,"Gpu"+std::to_string(i+1)+".Gbx");
            Word(loader.bytes,i+1); Word(loader.bytes,(i==0 && discardedFirst) || (gpuReferences && i<2) ? 0 : 1); Word(loader.bytes,0);
        }
    }
    ~Fixture() { owner.reset(); discarded.reset(); source->SetVirtualLoader(nullptr,0); }
    CPlugShaderPass *Load(CClassicBufferMemory &body,bool compressed,bool positive=true) {
        if (compressed) loader.bytes.AddCompressedBlock(body); else loader.bytes.WriteAll(body.Data(),body.GetActualSize());
        CMwNod *raw=nullptr; const bool good=source->LoadNode(raw); owner.reset(raw);
        if (positive) { ++positiveCases; positiveFailures+=!good; Check(good,"public shader-pass load succeeds"); }
        else Check(!good && !raw && !source->LoadedNode(),"invalid pass fails without stale cache");
        Check(loader.opened==1+expectedRefs && loader.closed==loader.opened && loader.refs==expectedRefs,"balanced pass source lifetime");
        if (good) {
            const auto opens=loader.opened;
            CMwNod *cached=nullptr; Check(source->LoadNode(cached) && cached==raw && loader.opened==opens,"pass cache identity");
        }
        return dynamic_cast<CPlugShaderPass *>(raw);
    }
    u32 Token(CSystemFid *fid) const {
        if (!fid) return Null;
        for (u32 i=0;i<fids.size();++i) if (fids[i]==fid) return i+1;
        return Null-1;
    }
};
void NativeCase(const std::vector<std::string> &row) {
    const auto payload=Unhex(row.at(1));
    Check(payload.size()==std::stoul(row.at(2)),"native pass byte consumption");
    const u32 second=payload.size()>=12 ? ReadWord(payload,8) : 0;
    const bool discard=ReadWord(payload,0)==Pass+7 &&
        ((second>=Pass+1 && second<=Pass+4) || second==Pass+6);
    const bool compressed=cases%2;
    Fixture fixture(compressed,discard); CClassicBufferMemory body;
    body.WriteAll(payload.data(),payload.size()); Word(body,End);
    auto *pass=fixture.Load(body,compressed); if (!pass) return;
    std::size_t cursor=3;
    const auto word=[&](u32 actual) {
        Check(cursor<row.size(),"native pass trace bounds");
        if (cursor>=row.size()) return;
        if (actual!=std::stoul(row[cursor]) && failures<15) std::cerr << "word " << cursor << ": " << actual << " != " << row[cursor] << '\n';
        Check(actual==std::stoul(row[cursor++]),"native shader-pass state");
    };
    const auto id=[&](const CMwId &actual) { Check(cursor<row.size() && Id(actual)==row[cursor++],"native shader-pass ID identity"); };
    word(Codec::RenderState(*pass)); word(Codec::SamplerSkips(*pass).size());
    for (const auto &skip : Codec::SamplerSkips(*pass)) id(skip);
    for (const auto &pipeline : Codec::Pipelines(*pass)) {
        word(fixture.Token(pipeline.source)); word(pipeline.loads.size());
        for (const auto &load : pipeline.loads) { id(load.name); word(load.fields); }
        word(pipeline.values.size());
        for (const auto &value : pipeline.values) for (const float &component : value) {
            u32 bits; std::memcpy(&bits,&component,4); word(bits);
        }
    }
    const u32 attach=std::stoul(row.at(cursor++)); CPlugShaderApply shader;
    pass->AttachShader(&shader,attach); word(Codec::RenderState(*pass));
    pass->DetachShader(); word(Codec::RenderState(*pass));
    Check(cursor==row.size(),"complete native pass trace");
}
void Malformed() {
    for (u32 bad=0;bad<9;++bad) {
        ++cases; Fixture fixture(false,false,10u); CClassicBufferMemory body;
        if (bad==0) { for (u32 value : {Pass+10,0u,1u,1u,Null}) Word(body,value); }
        if (bad==1) { for (u32 value : {Pass+10,0u,1u,1u,0u,Null}) Word(body,value); }
        if (bad==2) { Word(body,Pass+7); }
        if (bad==3) { for (u32 value : {Pass+6,1u,0u}) Word(body,value); }
        if (bad==4) { for (u32 value : {Pass+8,0u}) Word(body,value); }
        if (bad==5) { for (u32 value : {Pass+10,0u,1u,0u}) Word(body,value); }
        if (bad==7) { for (u32 value : {Pass+6,2u,9u,Pass,End,9u}) Word(body,value); }
        if (bad==8) { for (u32 value : {Pass+1,Null,9u,Pass,End,Null}) Word(body,value); }
        Word(body,End);
        if (bad==6) {
            CPlugMaterialCustom custom; custom.UpdateFidParameters();
            CSystemFidParameters::Scope parameters(custom.FidParameters(),0); fixture.expectedRefs=1;
            fixture.Load(body,false,true);
        } else fixture.Load(body,false,false);
    }
}
struct ArchiveGpu : CPlugFileGPU {
    unsigned token=0;
    bool accepted=true;
    unsigned *destroyed=nullptr;
    std::string *events=nullptr;
    ArchiveGpu() : CPlugFileGPU(0x09077000u,PlugGpuParameterContext{}) {}
    ~ArchiveGpu() override { if (destroyed) ++*destroyed; }
    void Ready(unsigned value) {
        token=value;
        CMwId id; id.SetNumber(100);
        PlugGpuFxState state; state.loads.push_back({id,0x20cu|0x1c0u});
        std::array<float,4> color;
        for (unsigned i=0;i<4;++i) { const u32 word=0x40000000u+(value-1)*32+i; std::memcpy(&color[i],&word,4); }
        state.values.push_back(color); Publish(0xffff0300u,std::move(state));
    }
    bool Compile(int force,std::string *) override {
        Check(force==1 && Text().Length()==4,"Inline archive GPU compilation contract");
        if (Text().Length()!=4 || !accepted) return false;
        if (events) *events+="C"+Text().String().substr(0,1);
        Ready(static_cast<unsigned>(Text().String()[0]-'0')); return true;
    }
    void OnNodLoaded() override { if (events) *events+="R"+Text().String().substr(0,1); }
};
void NativeGpuCase(const std::vector<std::string> &row) {
    const bool inlineNodes=std::stoul(row.at(1)),compressed=cases%2;
    const auto payload=Unhex(row.at(2));
    Check(payload.size()==std::stoul(row.at(3)),"native non-null pass byte consumption");
    Fixture fixture(compressed,false,11u,!inlineNodes);
    std::array<CMwNodRef<ArchiveGpu>,2> external;
    std::string events;
    if (!inlineNodes) for (unsigned i=0;i<2;++i) {
        external[i]=MakeMwNod<ArchiveGpu>(); external[i]->Ready(i+1);
        fixture.fids[i]->SetAssetType(AssetType::PlugFilePHlsl);
        fixture.fids[i]->SetNod(external[i].Get());
    }
    CPlugFileGPU::FactoryScope factory([&](u32 type,CSystemFid *origin) {
        Check(type==0x09077000u && origin==nullptr,"Inline GPU factory origin was invented");
        auto gpu=std::make_unique<ArchiveGpu>(); gpu->events=&events; return gpu;
    });
    CClassicBufferMemory body; body.WriteAll(payload.data(),payload.size()); Word(body,End);
    auto *pass=fixture.Load(body,compressed); if (!pass) return;
    std::size_t cursor=4;
    const auto word=[&](u32 value) { Check(value==std::stoul(row.at(cursor++)),"non-null native pass state mismatch"); };
    word(Codec::RenderState(*pass));
    for (unsigned stage=0;stage<2;++stage) {
        auto *gpu=dynamic_cast<ArchiveGpu *>(pass->FileGpu(stage));
        word(gpu?gpu->token:0); word(pass->SourceFid(stage)?fixture.Token(pass->SourceFid(stage)):0);
        const auto &fx=pass->FxState(stage); word(fx.loads.size());
        for (const auto &load:fx.loads) {
            u32 number=0; Check(load.name.TryGetNumber(number),"Native numeric GPU load ID changed"); word(number); word(load.fields);
        }
        word(fx.values.size());
        for (const auto &value:fx.values) for (float component:value) {
            u32 bits; std::memcpy(&bits,&component,4);
            Check(bits==std::stoul(row.at(cursor++),nullptr,16),"Native non-null archived value bits changed");
        }
    }
    Check(row.at(cursor++)==(events.empty()?"-":events),"Native legacy read/compile ordering changed");
    Check(cursor==row.size(),"Complete non-null native pass record");
    // The fixture's root must release its receivers before the external owners.
    fixture.owner.reset();
}
void GpuSlotLifetime() {
    for (bool compile : {false,true}) {
        ++cases; Fixture fixture(false,false,10u); CClassicBufferMemory body; unsigned destroyed=0;
        CPlugFileGPU::FactoryScope factory([&](u32,CSystemFid *) {
            auto gpu=std::make_unique<ArchiveGpu>(); gpu->accepted=compile; gpu->destroyed=&destroyed; return gpu;
        });
        for (u32 value : {Pass+8,9u,0x09077000u,4u,0x31u,0u,0u,Null}) Word(body,value);
        if (compile) for (u32 value : {Pass+8,Null,Null}) Word(body,value);
        for (u32 value : {Pass+8,9u,0u,0u,Null,End}) Word(body,value);
        fixture.Load(body,false,true);
        fixture.owner.reset();
        Check(destroyed==1,"Unowned/replaced inline GPU leaked or was destroyed twice");
    }
}
}
int main(int argc,char **argv) {
    if (argc!=2) return 2;
    std::ifstream input(argv[1]); Check(input.good(),"native pass trace exists"); std::string line;
    while (std::getline(input,line)) {
        ++cases; const auto row=Fields(line);
        if (row.at(0)=="A") NativeGpuCase(row); else NativeCase(row);
    }
    Malformed(); GpuSlotLifetime();
    std::cout << cases << " cases, " << checks << " checks, " << failures << " failures\n"
              << "Positive pass load failures: " << positiveFailures << '/' << positiveCases << '\n';
    return failures ? 1 : 0;
}
