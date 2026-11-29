#include "engine/physics/dynamics/hms_corpus.h"
#include "engine/core/native_category_buffer.h"
#include "engine/physics/dynamics/hms_corpus_registry.h"
#include "engine/rendering/native_water_geometry.h"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace {
using NativeWaterGeometry::Plane;
unsigned checks=0,failures=0;
void Check(bool result,const char *message) {
    ++checks;if(!result && ++failures<=12)std::cerr<<message<<'\n';
}
std::uint32_t Word(std::istringstream &row) {
    std::uint32_t word;if(!(row>>std::hex>>word))throw std::runtime_error("truncated fixture");return word;
}
float Float(std::istringstream &row) {
    auto word=Word(row);float value;std::memcpy(&value,&word,4);return value;
}
template<std::size_t N> std::array<float,N> Floats(std::istringstream &row) {
    std::array<float,N> values{};for(auto &v:values)v=Float(row);return values;
}
template<std::size_t N> void Same(const std::array<float,N> &a,const std::array<float,N> &b) {
    for(unsigned i=0;i<N;++i)Check(std::memcmp(&a[i],&b[i],4)==0,"plane bits/order differ");
}
}
int main(int argc,char **argv) {
    if(argc!=2)return 2;
    try {
        std::ifstream file(argv[1]);if(!file)throw std::runtime_error("missing fixture");
        std::string line;
        CHmsCorpusCategoryStore registry;
        std::array<CHmsCorpus,16> objects;
        std::array<Plane,16> candidates{};
        std::array<bool,16> found{};
        std::array<unsigned,16> flags{};
        NativeWaterGeometry::PlaneTable table;
        NativeCategoryBuffer<CHmsCorpus,5> ordered;
        unsigned trials=0,mutations=0,removed=0;
        const auto order=[&] {
            std::vector<unsigned> indices;
            for(unsigned i=0;i<16;++i)if(registry.Find(objects[i]))indices.push_back(i);
            std::sort(indices.begin(),indices.end(),[&](auto a,auto b) {
                const auto x=registry.Find(objects[a]),y=registry.Find(objects[b]);
                return std::tie(x->category,x->index)<std::tie(y->category,y->index);
            });return indices;
        };
        while(std::getline(file,line)) {
            if(line.empty()||line[0]=='#')continue;
            std::istringstream row(line);char type;row>>type;
            if(type=='B') {
                (void)Word(row);Check(Word(row)==16,"corpus extent differs");
                registry.Clear();ordered.Clear();table={};removed=0;++trials;
            } else if(type=='C') {
                const auto id=Word(row);flags[id]=Word(row);found[id]=Word(row);
                const auto pose=Floats<12>(row);const float center=Float(row);
                const auto expected=Floats<4>(row);
                candidates[id]=NativeWaterGeometry::CorpusPlane({1,0,0,0,1,0,0,0,1,0,0,0},pose,center);
                if(found[id])Same(candidates[id],expected);
            } else {
                const auto id=Word(row),input=Word(row);
                if(type=='A') {
                    const auto f=flags[id];
                    const unsigned category=(f&0x200u)?4u:(f&255u)?((f&0x100u)?1u:2u):((f&0x100u)?0u:3u);
                    registry.Add(objects[id],static_cast<EHmsCorpusCat>(category));
                    ordered.Add(objects[id],category);
                    table.AddCorpus(found[id]?std::optional<Plane>(candidates[id]):std::nullopt);
                } else if(type=='D') {
                    Check(registry.Remove(objects[id]),"remove failed");
                    Check(ordered.Remove(objects[id]),"ordered remove failed");++removed;
                } else if(type=='H') {
                    float next;std::memcpy(&next,&input,4);
                    table.SetTileHeight(next,[&](auto visit) {
                        ordered.ForEach([&](const CHmsCorpus &corpus) {
                            const auto index=static_cast<unsigned>(&corpus-objects.data());
                            visit(found[index]?std::optional<Plane>(candidates[index]):std::nullopt);
                        });
                    });
                } else throw std::runtime_error("unknown fixture record");
                const float height=table.TileHeight(),expectedHeight=Float(row);
                const auto &planes=table.Planes();
                Check(std::memcmp(&height,&expectedHeight,4)==0,"tile-height state differs");
                const auto count=Word(row);Check(planes.size()==count,"plane-table extent differs");
                for(unsigned i=0;i<count;++i) { const auto expected=Floats<4>(row);if(i<planes.size())Same(planes[i],expected); }
                const auto indices=order();
                std::vector<unsigned> orderedIndices;
                ordered.ForEach([&](const CHmsCorpus &corpus) {
                    orderedIndices.push_back(static_cast<unsigned>(&corpus-objects.data()));
                });
                Check(orderedIndices==indices,"category parsing differs");
                const auto expectedCount=Word(row);
                Check(indices.size()==expectedCount,"registry extent differs");
                for(unsigned i=0;i<expectedCount;++i) {const auto expected=Word(row);Check(i<indices.size()&&indices[i]==expected,"native corpus order differs");}
                Check(removed==Word(row),"native removal fixture differs");++mutations;
            }
            row>>std::ws;Check(row.eof(),"unconsumed native words");
        }
        Check(trials==64 && mutations==4096,"incomplete native corpus");
        std::cout<<trials<<" zones, "<<mutations<<" mutations, "<<checks<<" checks, "<<failures<<" mismatches\n";
        return failures?1:0;
    }catch(const std::exception &error){std::cerr<<error.what()<<'\n';return 2;}
}
