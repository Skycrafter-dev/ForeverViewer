#include "engine/core/func_shader.h"
#include "engine/core/classic_buffer.h"
#include "engine/core/fast_string.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/resources/system_fid_file.h"
#include "format/archive/system_archive_nod.h"
#include "format/materials/function_shader_archive_codec.h"

#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using Params = CSystemFidParameters;
using Functions = CPlugMaterialCustom::SParamFuncShader;
unsigned records = 0, checks = 0, mismatches = 0;
void Check(bool okay, const char *message) {
    ++checks;
    if (!okay) { if (mismatches < 15) std::cerr << "record " << records << ": " << message << '\n'; ++mismatches; }
}
struct Row {
    std::vector<std::string> fields;
    std::size_t at = 2;
    explicit Row(const std::string &line) {
        std::istringstream in(line); std::string field;
        while (std::getline(in, field, '\t')) fields.push_back(field);
    }
    u32 Next() { return static_cast<u32>(std::stoul(fields.at(at++), nullptr, 16)); }
    std::string Text() {
        const auto hex = fields.at(at++); std::string text;
        if (hex != "-") for (std::size_t i = 0; i < hex.size(); i += 2)
            text.push_back(static_cast<char>(std::stoul(hex.substr(i, 2), nullptr, 16)));
        return text;
    }
    void Eq(u32 actual, const char *message) { Check(actual == Next(), message); }
    void End() { Check(at == fields.size(), "complete native record consumed"); }
};
constexpr const char *Names[]{"Clouds", "clouds", "Road", "Missing", "EnvMap", "", "road", "Other"};
constexpr unsigned LeafNames[]{0, 1, 2, 2, 3, 4, 7};
u32 Refs(CMwNod &node) { const auto refs = node.MwAddRef() - 1; node.MwRelease(); return refs; }
std::function<int(CMwNod *&, CSystemFid *)> load;
struct Shader : CPlugShader {
    u32 count = 0, offset = 0;
    u32 GetBitmapAdrToRenderCount() const override { return count; }
    bool GetLayerName(u32 index, CFastString &out) override {
        Check(index < count, "native virtual layer-name index");
        out = CFastString(Names[(offset + index) % 8]); return true;
    }
};
struct Stub : CFuncShader { void ComputeInternal(float, CPlugShader &, CCache *&) override {} };
struct Context {
    Shader shader;
    std::array<std::unique_ptr<CFuncShader>, 7> leaves;
    std::array<std::unique_ptr<CFuncShaders>, 4> groups;
    std::array<CSystemFidFile, 4> fids;
    explicit Context(u32 mode) {
        for (unsigned i = 0; i < 7; ++i) {
            if (i == 6) leaves[i] = std::make_unique<Stub>();
            else {
                leaves[i].reset(new CFuncShaderLayerUV());
                static_cast<CFuncShaderLayerUV &>(*leaves[i]).SetLayerName(Names[LeafNames[i]]);
            }
            leaves[i]->MwForceRef(100);
        }
        for (auto &group : groups) { group = std::make_unique<CFuncShaders>(); group->MwForceRef(100); }
        groups[2]->AddFuncShader(leaves[3].get()); groups[2]->AddFuncShader(leaves[4].get());
        if (mode == 1) shader.SetFuncShader(leaves[0].get());
        if (mode == 2) {
            for (unsigned i = 0; i < 3; ++i) groups[0]->AddFuncShader(leaves[i].get());
            shader.SetFuncShader(groups[0].get());
        }
        if (mode == 3) {
            groups[1]->AddFuncShader(leaves[0].get()); groups[1]->AddFuncShader(leaves[1].get());
            groups[0]->AddFuncShader(groups[1].get()); groups[0]->AddFuncShader(leaves[2].get());
            shader.SetFuncShader(groups[0].get());
        }
        if (mode == 4) shader.SetFuncShader(groups[0].get());
        if (mode == 5) shader.SetFuncShader(leaves[6].get());
        if (mode == 6) {
            groups[0]->AddFuncShader(leaves[2].get()); groups[0]->AddFuncShader(leaves[3].get());
            shader.SetFuncShader(groups[0].get());
        }
        if (mode == 7) {
            groups[0]->AddFuncShader(groups[2].get()); groups[0]->AddFuncShader(leaves[2].get());
            shader.SetFuncShader(groups[0].get());
        }
    }
    ~Context() {
        load = {};
        shader.SetFuncShader(nullptr);
        for (unsigned i = 0; i < groups.size(); ++i) {
            Check(Refs(*groups[i]) == 100, "native group ownership balances after parameter destruction");
            groups[i].reset();
        }
        for (auto &leaf : leaves) Check(Refs(*leaf) == 100, "native leaf ownership balances after graph destruction");
    }
    CFuncShader *Function(u32 id) const {
        if (!id) return nullptr;
        if (id <= 7) return leaves.at(id - 1).get();
        return groups.at(id - 11).get();
    }
    u32 Id(const CFuncShader *node) const {
        if (!node) return 0;
        for (unsigned i = 0; i < leaves.size(); ++i) if (leaves[i].get() == node) return i + 1;
        for (unsigned i = 0; i < groups.size(); ++i) if (groups[i].get() == node) return i + 11;
        return 99;
    }
    void Serialize(const CFuncShader *node, std::vector<u32> &words, unsigned depth = 0) const {
        if (depth > 12) throw std::logic_error("recursive test graph");
        words.push_back(Id(node)); const auto *group = dynamic_cast<const CFuncShaders *>(node);
        words.push_back(group ? group->Count() : 0);
        if (group) for (u32 i = 0; i < group->Count(); ++i) Serialize(group->At(i), words, depth + 1);
    }
    void Graph(Row &row, const CFuncShader *node) const {
        std::vector<u32> words; Serialize(node, words); const u32 count = row.Next();
        Check(count == words.size(), "native graph shape");
        for (u32 i = 0; i < count; ++i) row.Eq(i < words.size() ? words[i] : 0xffffffffu, "native graph identity and traversal order");
    }
};
void Binding(Row &row) {
    const u32 mode = row.Next(), count = row.Next(), offset = row.Next(), variant = row.Next(), steps = row.Next();
    Context c(mode); c.shader.count = count; c.shader.offset = offset;
    Params incoming, collected(Params::None); CFastBuffer<CMwNod::SManuallyLoadedFid> manual;
    std::array<CFuncShader *, 4> targets{}; std::vector<u32> calls;
    {
        Functions functions; std::vector<CSystemFid *> fids; std::vector<CFuncShader *> cached;
        for (u32 i = 0; i < steps; ++i) {
            const u32 fid = row.Next(), target = row.Next(), present = row.Next();
            fids.push_back(fid ? &c.fids.at(fid - 1) : nullptr); targets[i] = c.Function(target);
            cached.push_back(present ? targets[i] : nullptr);
        }
        functions.SetFids(std::move(fids));
        for (u32 i = 0; i < steps; ++i) functions.SetLoadedFunction(i, cached[i]);
        incoming.AddParam(functions);
    }
    load = [&](CMwNod *&out, CSystemFid *fid) {
        for (unsigned i = 0; i < 4; ++i) if (fid == &c.fids[i]) {
            calls.push_back(i + 1); out = targets[i]; return static_cast<int>(variant & 1);
        }
        throw std::logic_error("unknown fixture FID");
    };
    c.shader.ApplyFidParameters(&incoming, &collected, manual);
    const u32 callCount = row.Next(); Check(calls.size() == callCount, "native per-slot load and cached-node selection");
    for (u32 i = 0; i < callCount; ++i) row.Eq(i < calls.size() ? calls[i] : 0, "native load order");
    c.Graph(row, c.shader.GetFuncShader());
    for (const auto &group : c.groups) c.Graph(row, group.get());
    for (const auto &leaf : c.leaves) row.Eq(Refs(*leaf), "native leaf references during collected parameter lifetime");
    for (const auto &group : c.groups) row.Eq(Refs(*group), "native group references during collected parameter lifetime");
    Check(manual.empty(), "function FIDs are not appended to GPU dependency reports");
    Functions saved; Check(collected.GetParamValue(saved), "function parameter is collected");
    const auto fids = saved.Fids(); Check(fids.size() == steps, "native collected slot count");
    for (u32 i = 0; i < steps; ++i) {
        u32 fid = 0;
        if (i < fids.size()) for (unsigned j = 0; j < 4; ++j) if (fids[i] == &c.fids[j]) fid = j + 1;
        row.Eq(fid, "collected function FID identity");
        row.Eq(c.Id(saved.LoadedFunction(i)), "collected cache precedes local lazy loading");
    }
}
void Word(CClassicBufferMemory &buffer, u32 word) { buffer.WriteAll(&word, 4); }
void SetOldIndex(CFuncShaderLayerUV &function, u32 index) {
    CClassicBufferMemory bytes;
    for (u32 word : {index, 0x3f800000u, 0u}) Word(bytes, word);
    bytes.Reset(); CSystemArchiveNod archive; archive.SetArchiveBuffer(&bytes);
    Check(TmnfFormat::FunctionShaderArchiveCodec::ReadChunk(archive, function, 0x05015002u), "legacy index comes from native archive chunk");
}
void Conversion(Row &row) {
    const u32 mode = row.Next(), count = row.Next(), offset = row.Next(), index = row.Next();
    Context c(mode); c.shader.count = count; c.shader.offset = offset;
    for (unsigned i = 0; i < 6; ++i) SetOldIndex(static_cast<CFuncShaderLayerUV &>(*c.leaves[i]), index == 0xffffffffu ? index : (index + i) % 9);
    auto *selected = mode == 0 ? c.leaves[3].get() : c.shader.GetFuncShader(); selected->ConvertOldChunks(c.shader);
    for (unsigned i = 0; i < 6; ++i) {
        const auto &leaf = static_cast<const CFuncShaderLayerUV &>(*c.leaves[i]);
        row.Eq(leaf.LegacyLayerIndex(), "native conversion retains old index");
        Check(leaf.LayerName() == row.Text(), "native legacy index-to-name conversion");
    }
    const auto names = selected->LayerNames(); const u32 size = row.Next(); Check(names.size() == size, "native recursive layer-name count");
    for (u32 i = 0; i < size; ++i) Check((i < names.size() ? names[i] : "absent") == row.Text(), "native depth-first layer names");
}
struct Death final : CFuncShaderLayerUV {
    std::vector<u32> &events; u32 id; CFuncShader **live;
    Death(std::vector<u32> &events, u32 id, CFuncShader **live = nullptr) : events(events), id(id), live(live) {}
    ~Death() override { events.push_back(id); if (live != nullptr) *live = nullptr; }
};
void Destruction(Row &row) {
    const auto count = row.Next(); row.Next(); std::vector<u32> events;
    {
        std::array<CMwNodRef<Death>, 3> nodes;
        Functions functions; functions.SetFids(std::vector<CSystemFid *>(count, nullptr));
        for (u32 i = 0; i < count; ++i) {
            const auto id = row.Next();
            if (!nodes[id - 1]) nodes[id - 1] = MakeMwNod<Death>(events, id);
            functions.SetLoadedFunction(i, nodes[id - 1].Get());
        }
        for (auto &node : nodes) node = nullptr;
    }
    const auto size = row.Next(); Check(events.size() == size, "native cached-node destruction count");
    for (u32 i = 0; i < size; ++i) row.Eq(i < events.size() ? events[i] : 0, "native reverse cached-node destruction");
}
void Copy(Row &row) {
    const auto before = row.Next(), after = row.Next(); row.Next(); const bool self = row.Next() != 0;
    std::vector<u32> events; std::array<CFuncShader *, 3> nodes{}; std::array<CSystemFidFile, 4> fids;
    auto destination = std::make_unique<Functions>(), source = std::make_unique<Functions>();
    for (unsigned side = 0; side < 2; ++side) {
        auto &parameter = side ? *source : *destination;
        const auto count = side ? after : before;
        std::vector<CSystemFid *> references; std::vector<u32> ids;
        for (u32 i = 0; i < count; ++i) {
            const auto fid = row.Next(); references.push_back(fid ? &fids.at(fid - 1) : nullptr); ids.push_back(row.Next());
        }
        parameter.SetFids(std::move(references));
        for (u32 i = 0; i < count; ++i) if (const auto id = ids[i]) {
            if (nodes[id - 1] == nullptr) nodes[id - 1] = new Death(events, id, &nodes[id - 1]);
            parameter.SetLoadedFunction(i, nodes[id - 1]);
        }
    }
    const auto checkEvents = [&] {
        const auto count = row.Next(); Check(events.size() == count, "native copy/release callback count");
        for (u32 i = 0; i < count; ++i) row.Eq(i < events.size() ? events[i] : 0, "native copy/release callback order");
    };
    destination->CopyFrom(self ? *destination : *source); checkEvents();
    const auto count = row.Next(); const auto references = destination->Fids();
    Check(count == references.size(), "native copied function array size");
    for (u32 i = 0; i < count; ++i) {
        u32 fid = 0, node = 0;
        if (i < references.size()) for (u32 j = 0; j < fids.size(); ++j) if (references[i] == &fids[j]) fid = j + 1;
        if (const auto *function = destination->LoadedFunction(i))
            for (u32 j = 0; j < nodes.size(); ++j) if (function == nodes[j]) node = j + 1;
        row.Eq(fid, "native copied weak FID"); row.Eq(node, "native copied cached node");
    }
    for (auto *node : nodes) row.Eq(node ? Refs(*node) : 0, "native copy retains shared nodes");
    destination.reset(); source.reset(); checkEvents();
    for (auto *node : nodes) Check(node == nullptr, "copy test owns no surviving nodes");
}
void SafetyAndCache() {
    CSystemFidFile first, second; auto leaf = MakeMwNod<CFuncShaderLayerUV>();
    Functions functions; functions.SetFids({&first, &first}); unsigned loads = 0;
    load = [&](CMwNod *&out, CSystemFid *) { ++loads; out = leaf.Get(); return 0; };
    Check(functions.LoadFunction(0) == leaf.Get() && functions.LoadFunction(0) == leaf.Get() && loads == 1, "failed-status nonnull load is cached per slot");
    Check(functions.LoadFunction(1) == leaf.Get() && loads == 2 && Refs(*leaf) == 3, "same FID in another slot retains independent lazy reference");
    functions.functionShaderFids[0] = second;
    Check(functions.LoadedFunction(0) == nullptr && functions.LoadFunction(0) == leaf.Get() && loads == 3, "legacy writable FID API invalidates stale slot cache");
    Functions copy(functions); int same = 0, different = 0;
    copy.SetLoadedFunction(0, nullptr); functions.Compare(copy, same, different);
    Check(same && !different, "native function parameter comparison ignores cached nodes");
    functions.SetFids({}); copy.SetFids({}); Check(Refs(*leaf) == 1, "FID replacement releases cache references");
    load = [&](CMwNod *&out, CSystemFid *) { out = nullptr; return 0; };
    functions.SetFids({&first}); Params current, collected(Params::None); current.AddParam(functions);
    CPlugShader shader; CFastBuffer<CMwNod::SManuallyLoadedFid> manual; bool rejected = false;
    try { shader.ApplyFidParameters(&current, &collected, manual); } catch (const std::logic_error &) { rejected = true; }
    Check(rejected && shader.GetFuncShader() == nullptr, "null function resolution fails instead of native null dereference");
    auto group = MakeMwNod<CFuncShaders>(); Functions cyclic; cyclic.SetFids({nullptr}); cyclic.SetLoadedFunction(0, group.Get());
    current = Params{}; current.AddParam(cyclic); shader.SetFuncShader(group.Get()); rejected = false;
    try { shader.ApplyFidParameters(&current, &collected, manual); } catch (const std::logic_error &) { rejected = true; }
    Check(rejected && group->Count() == 0, "self-recursive override is not constructed");
    load = {};
}
}
extern "C" int __wrap__ZN17CSystemArchiveNod11LoadFromFidERP6CMwNodP10CSystemFidNS_8EArchiveE(
        CMwNod *&output, CSystemFid *fid, CSystemArchiveNod::EArchive mode) {
    Check(mode == CSystemArchiveNod::Archive_Default && output == nullptr && bool(load), "native function load boundary");
    return load(output, fid);
}
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    try {
        std::ifstream input(argv[1]); Check(bool(input), "native binding corpus exists"); std::string line;
        while (std::getline(input, line)) {
            if (line.empty() || line[0] == '#') continue;
            Row row(line); Check(std::stoul(row.fields[1], nullptr, 16) == records, "native record order"); ++records;
            if (row.fields[0] == "B") Binding(row);
            else if (row.fields[0] == "L") Conversion(row);
            else if (row.fields[0] == "D") Destruction(row);
            else if (row.fields[0] == "C") Copy(row);
            else Check(false, "unknown native record type");
            row.End();
        }
        Check(records == 3474, "complete native binding corpus"); SafetyAndCache();
    } catch (const std::exception &error) { std::cerr << "record " << records << ": " << error.what() << '\n'; ++mismatches; }
    std::cout << records << " native records; " << checks << " checks; " << mismatches << " mismatches.\n";
    return mismatches ? 1 : 0;
}
