#include "engine/core/func_shader.h"
#include "engine/core/fast_string.h"
#include "engine/rendering/plug_shader.h"
#include "engine/rendering/plug_bitmap.h"
#include "format/materials/shader_requirement_archive_codec.h"
#include "format/materials/shader_node_archive_codec.h"
#include "format/archive/system_archive_nod.h"
#include "app/viewer/native_shader_uv.h"

#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using namespace NativeFunctionShaderUv;
u32 record = 0, checks = 0, failures = 0;
void Check(bool ok, const char *label) {
    ++checks;
    if (!ok) {
        if (failures < 16) std::cerr << "Record " << record << ": " << label << '\n';
        ++failures;
    }
}
struct Row {
    std::istringstream input;
    explicit Row(const std::string &line) : input(line) {}
    u32 Next() {
        std::string value;
        if (!(input >> value)) throw std::runtime_error("Truncated function fixture");
        return static_cast<u32>(std::stoul(value, nullptr, 16));
    }
    void Eq(u32 value, const char *label) {
        const auto expected = Next();
        if (value != expected && failures < 16)
            std::cerr << std::hex << "  actual=" << value << " expected=" << expected << std::dec << '\n';
        Check(value == expected, label);
    }
};
struct Layer : CPlugBitmapAddress {
    void Seed(CPlugShader &owner, Row &row) {
        shader_ = &owner;
        const auto present = row.Next();
        std::array<float, 6> xy; for (auto &x : xy) x = Real(row.Next());
        std::array<float, 16> matrix; for (auto &x : matrix) x = Real(row.Next());
        if (present & 1) texCoordTransfo_ = xy;
        if (present & 2) texCoordMatrix_ = matrix;
    }
    void State(Row &row) const {
        row.Eq((texCoordTransfo_ ? 1u : 0u) | (texCoordMatrix_ ? 2u : 0u), "Transform presence");
        for (u32 i = 0; i < 6; ++i) row.Eq(texCoordTransfo_ ? Word((*texCoordTransfo_)[i]) : 0u, "2D word");
        for (u32 i = 0; i < 16; ++i) row.Eq(texCoordMatrix_ ? Word((*texCoordMatrix_)[i]) : 0u, "3D word");
    }
};
struct Shader : CPlugShader {
    u32 count = 1;
    CPlugBitmapAddress *layer = nullptr;
    u32 GetBitmapAdrToRenderCount() const override { return count; }
    CPlugBitmapAddress *GetBitmapAdrToRenderFromId(u32 i) override { return i < count ? layer : nullptr; }
};
struct TimeSpy : CFuncShader {
    u32 captured = 0;
    void Seed(float period, float phase) { period_ = period; phase_ = phase; }
    void ComputeInternal(float phase, CPlugShader &, CCache *&) override { captured = Word(phase); }
};
void Uv(Row &row) {
    CFuncShaderLayerUV function;
    const auto flags = row.Next(); const float phase = Real(row.Next());
    function.SetSignalType(flags & 0xffu); function.SetSignalModifiers(flags);
    Shader shader; shader.count = row.Next(); const bool hasLayer = row.Next() != 0;
    CFuncShader::CCache *cache = new CFuncShaderLayerUV::CCacheLayerUV(row.Next());
    for (auto &word : function.Parameters()) word = row.Next();
    Layer layer; layer.Seed(shader, row); shader.layer = hasLayer ? &layer : nullptr;
    shader.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({0u, 0u});
    function.PreComputeWhenDirty();
    for (auto word : function.Parameters()) row.Eq(word, "Precomputed payload");
    function.ComputeInternal(phase, shader, cache);
    row.Eq(cache != nullptr, "Cache invalidation");
    row.Eq(TmnfFormat::ShaderRequirementArchiveCodec::Encode(shader.Requirement())[0], "Owner notification");
    layer.State(row);
    if ((flags & 0xffu) == 4u && cache && hasLayer) {
        const auto &p = function.Parameters();
        const auto actual = foreverviewer::NativeShaderUvType4Transform({Real(p[0]), Real(p[1])},
                {Real(p[2]), Real(p[3])}, {Real(p[4]), Real(p[5])}, phase, flags);
        Check(actual.has_value(), "Viewer rejects native type 4");
        for (u32 i = 0; actual && i < 6; ++i)
            Check(Word(actual->at(i)) == Word(layer.TexCoordTransfo()->at(i)), "Viewer/runtime UV differs");
    }
    delete cache;
}
void Time(Row &row) {
    const auto time = row.Next(); const float period = Real(row.Next()), phase = Real(row.Next());
    const auto mode = row.Next(), value = row.Next();
    TimeSpy function; function.Seed(period, phase);
    CFuncPlug::InputValues inputs; CMwId id; id.SetNumber(17);
    if (mode) function.SetInputId(id);
    if (mode == 2) inputs.emplace(id, Real(value));
    CPlugShader shader; CFuncShader::CCache *cache = nullptr;
    function.ComputeFromTime(time, shader, cache, inputs);
    row.Eq(function.captured, "Time/input phase");
    row.Eq(mode != 0, "Input lookup condition"); row.Eq(cache != nullptr, "Time cache creation");
    if (mode != 2) Check(Word(foreverviewer::NativeShaderUvTimePhase(time, period)) == function.captured, "Viewer time differs");
    delete cache;
}
void Signal(Row &row) {
    CFuncShaderLayerUV function;
    const auto old = row.Next(), next = row.Next();
    function.SetSignalType(old & 0xffu); function.SetSignalModifiers(old);
    for (auto &word : function.Parameters()) word = row.Next();
    function.SetSignalType(next);
    row.Eq(function.SignalFlags(), "Signal flags");
    for (auto word : function.Parameters()) row.Eq(word, "Signal payload");
}
void Period(Row &row) {
    TimeSpy function; const auto value = row.Next();
    function.SetPeriod(Real(value)); function.SetPhase(Real(value));
    row.Eq(Word(function.Period()), "Period setter"); row.Eq(Word(function.Phase()), "Phase setter");
}
void Reset(Row &row) {
    Shader shader; CFuncShaderLayerUV function;
    shader.count = row.Next(); const bool present = row.Next() != 0;
    CFuncShader::CCache *cache = new CFuncShaderLayerUV::CCacheLayerUV(row.Next());
    Layer layer; layer.Seed(shader, row); shader.layer = present ? &layer : nullptr;
    shader.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({0u, 0u});
    function.ResetShader(shader, cache);
    row.Eq(TmnfFormat::ShaderRequirementArchiveCodec::Encode(shader.Requirement())[0], "Reset dirty flags");
    layer.State(row); delete cache;
}

using Event = std::array<u32, 9>;
struct GraphContext;
struct CacheSpy : CFuncShader::CCache {
    GraphContext &context;
    u32 id, serial;
    CacheSpy(GraphContext &context, u32 id, u32 serial) : context(context), id(id), serial(serial) {}
    ~CacheSpy() override;
    std::optional<u32> LayerIndexWord() const override { return id; }
};
struct GraphContext {
    CFuncShaders *root = nullptr;
    CFuncShader::CCache *cache = nullptr;
    CFuncShaderProxy *proxy = nullptr;
    std::array<CFuncShader *, 4> nodes{};
    std::array<bool, 4> alive{};
    std::vector<Event> events;
    u32 serial = 0;
    bool recording = true;
    u32 Id(CFuncShader *p) const {
        if (!p) return 0;
        for (u32 i = 0; i < 4; ++i) if (p == nodes[i]) return i + 1;
        return 9;
    }
    void Emit(u32 kind, u32 who, u32 value, u32 cacheId = 0) {
        if (!recording) return;
        u32 functions = 0, caches = 0;
        for (u32 i = 0; i < root->Count(); ++i) if (root->At(i)) functions |= 1u << i;
        const auto *array = dynamic_cast<const CFuncShaders::CCacheArray *>(cache);
        if (array) for (u32 i = 0; i < array->children.size(); ++i) if (array->children[i]) caches |= 1u << i;
        events.push_back({kind, who, value, cacheId, root->Count(), functions,
                array ? static_cast<u32>(array->children.size()) : 0u, caches, proxy ? Id(proxy->function.Get()) : 0u});
    }
    void State(Row &row) {
        row.Eq(static_cast<u32>(events.size()), "Event count");
        for (const auto &event : events) for (auto word : event) row.Eq(word, "Native dispatch/lifetime event");
    }
};
CacheSpy::~CacheSpy() { context.Emit(4, id, serial); }
struct LeafSpy : CFuncShader {
    GraphContext &context;
    u32 id;
    LeafSpy(GraphContext &context, u32 id) : context(context), id(id) { context.alive[id - 1] = true; }
    ~LeafSpy() override { context.Emit(5, id, 0); context.alive[id - 1] = false; }
    CCache *CreateNewCache(CPlugShader &) override {
        auto *cache = new CacheSpy(context, id, ++context.serial);
        context.Emit(1, id, context.serial); return cache;
    }
    void ComputeInternal(float phase, CPlugShader &, CCache *&cache) override {
        context.Emit(2, id, Word(phase), dynamic_cast<CacheSpy &>(*cache).id);
    }
    void ResetShader(CPlugShader &, CCache *&cache) override {
        context.Emit(3, id, cache->LayerIndexWord().value(), cache == context.cache);
    }
};
struct AuxSpy : CMwNod {
    GraphContext &context;
    explicit AuxSpy(GraphContext &context) : context(context) {}
    ~AuxSpy() override { context.Emit(6, 0, 0); }
};
u32 Refs(CMwNod &node) { const auto refs = node.MwAddRef() - 1; node.MwRelease(); return static_cast<u32>(refs); }
void Group(Row &row) {
    const auto mode = row.Next();
    GraphContext c; c.root = new CFuncShaders;
    auto nested = std::make_unique<CFuncShaders>(); nested->MwForceRef(100);
    c.root->SetPeriod(7.0f);
    CPlugShader shader;
    for (u32 i = 0; i < 4; ++i) {
        c.nodes[i] = new LeafSpy(c, i + 1);
        c.nodes[i]->SetPeriod(static_cast<float>(1u << i)); c.nodes[i]->SetPhase(0.25f);
        if (mode < 16 || mode >= 20) c.nodes[i]->MwForceRef(100);
    }
    auto *group = mode >= 20 ? nested.get() : c.root;
    group->AddFuncShader(c.nodes[0]); group->AddFuncShader(c.nodes[1]); group->AddFuncShader(c.nodes[0]);
    if (mode >= 20) { c.root->AddFuncShader(nested.get()); c.root->AddFuncShader(c.nodes[2]); }
    row.Eq(c.root->Count(), "Deduplicated function count");
    row.Eq(Refs(*c.nodes[0]), "First function references"); row.Eq(Refs(*c.nodes[1]), "Second function references");
    if (mode < 16 || mode >= 20) {
        c.root->ComputeInternal(0.25f, shader, c.cache);
        c.root->ComputeInternal(0.5f, shader, c.cache);
        group->AddFuncShader(c.nodes[mode >= 20 ? 3 : 2]);
        c.root->ComputeFromTime(1250 + mode * 137, shader, c.cache);
        group->SubFuncShader(mode % 3);
        c.root->ComputeInternal(0.75f, shader, c.cache);
        c.root->ResetShader(shader, c.cache);
        delete c.cache; c.cache = nullptr;
    } else if (mode & 1) c.root->SubFuncShader(mode % 2);
    delete c.root; c.root = nullptr;
    c.State(row); c.recording = false;
    nested.reset();
    for (u32 i = 0; i < 4; ++i) if (c.alive[i]) delete c.nodes[i];
}
void Proxy(Row &row) {
    const auto mode = row.Next();
    GraphContext c; CFuncShaders root; c.root = &root; CPlugShader shader;
    for (u32 i = 0; i < 4; ++i) c.nodes[i] = new LeafSpy(c, i + 1);
    c.proxy = new CFuncShaderProxy(c.nodes[0]);
    row.Eq(Refs(*c.nodes[0]), "Proxy owning reference");
    row.Eq(c.proxy->cache != nullptr, "Initial proxy cache"); row.Eq(c.proxy->auxiliary != nullptr, "Initial auxiliary");
    c.proxy->cache = c.nodes[0]->CreateNewCache(shader); c.proxy->auxiliary = new AuxSpy(c);
    c.proxy->SetFuncShader(c.nodes[mode & 1]);
    row.Eq(c.proxy->cache != nullptr, "Same-root cache reset"); row.Eq(c.Id(c.proxy->function.Get()), "Proxy root");
    row.Eq(c.proxy->auxiliary != nullptr, "Retained auxiliary");
    c.proxy->cache = c.nodes[2]->CreateNewCache(shader);
    if (mode & 2) c.proxy->CacheReset();
    delete c.proxy; c.proxy = nullptr;
    c.State(row); c.recording = false;
    for (u32 i = 0; i < 4; ++i) if (c.alive[i]) delete c.nodes[i];
}
const char *Names[] = {"Clouds", "envmap", "ENVMap", "clouds2", "Unassigned", "missing"};
void Lookup(Row &row) {
    const auto count = row.Next(), offset = row.Next(), name = row.Next();
    CPlugShaderApply shader;
    for (u32 i = 0; i < count; ++i)
        shader.AddTextureApply(nullptr, 1, 0)->SetSamplerName(CMwId::CreateFromLocalName(Names[(i + offset) % 5]));
    row.Eq(shader.FindLayerIndexByName(CFastString(Names[name])), "Case-insensitive layer lookup");
    row.Eq(shader.FindLayerIndexByName(name >= 4 ? CMwId() : CMwId::CreateFromLocalName(Names[name])), "Layer identity lookup");
    CFuncShaderLayerUV uv; uv.SetLayerName(Names[name]);
    std::unique_ptr<CFuncShader::CCache> cache(uv.CreateNewCache(shader));
    row.Eq(cache->LayerIndexWord().value(), "Missing layer fallback");
}
void Removal(Row &row) {
    const auto mode = row.Next(), name = row.Next();
    auto root = MakeMwNod<CFuncShaders>(), nested = MakeMwNod<CFuncShaders>();
    std::array<CMwNodRef<CFuncShaderLayerUV>, 3> nodes;
    for (u32 i = 0; i < 3; ++i) { nodes[i] = MakeMwNod<CFuncShaderLayerUV>(); nodes[i]->SetLayerName(Names[i]); }
    if (mode == 0) for (auto &node : nodes) root->AddFuncShader(node.Get());
    else if (mode == 1) { nested->AddFuncShader(nodes[0]); nested->AddFuncShader(nodes[1]); root->AddFuncShader(nested); root->AddFuncShader(nodes[2]); }
    else if (mode == 2) { for (auto &node : nodes) nested->AddFuncShader(node); root->AddFuncShader(nested); }
    CFuncShader *selected = mode == 3 ? static_cast<CFuncShader *>(nodes[0].Get()) : root.Get();
    const auto target = name < 6 ? CMwId::CreateFromLocalName(Names[name]) : CMwId();
    row.Eq(CFuncShader::RemoveByLayerName_IsLayerFound(selected, target), "Nested removal result");
    row.Eq(selected != nullptr, "Root removal"); row.Eq(root->Count(), "Root size"); row.Eq(nested->Count(), "Nested size");
    const auto id = [&](CFuncShader *node) {
        for (u32 i = 0; i < 3; ++i) if (node == nodes[i].Get()) return i + 1;
        return 9u;
    };
    for (u32 i = 0; i < root->Count(); ++i) row.Eq(id(root->At(i)), "Root slot order");
    for (u32 i = 0; i < nested->Count(); ++i) row.Eq(id(nested->At(i)), "Nested slot order");
}
void Integration() {
    CPlugShader original; original.SetArchiveFlags(0x1234); original.SetVisibleId(17);
    original.Requirement().SetRequiresVertexNormal(true);
    CPlugShader copied(original), assigned; assigned = original;
    for (auto *copy : {&copied, &assigned})
        Check(copy->ArchiveFlags() == original.ArchiveFlags() && copy->VisibleId() == 17 &&
                copy->RequiresVertexNormal() && copy->GetFuncShader() == nullptr, "Function-free shader copy compatibility");
    CPlugShaderApply shader; auto root = MakeMwNod<CFuncShaderLayerUV>();
    shader.SetDirty(0, 0);
    shader.SetFuncShader(root); Check(shader.GetFuncShader() == root.Get() && Refs(*root) == 2, "Shader proxy ownership");
    shader.SetFuncShader(root); Check(Refs(*root) == 2, "Same-root reference count changed");
    Check(!shader.IsDirty() && !shader.IsVisionDirty(), "Function assignment dirtied the shader");
    CSystemArchiveNod archive;
    Check(TmnfFormat::ShaderNodeArchiveCodec::OnNodLoaded(archive, shader) && root->LayerName().empty() &&
            shader.IsDirty() && shader.IsVisionDirty(), "Finalization did not convert the out-of-range legacy function binding");
    bool copyRejected = false;
    try { CPlugShader invalid(shader); } catch (const std::logic_error &) { copyRejected = true; }
    Check(copyRejected && Refs(*root) == 2, "Unproven function clone was accepted");
    copyRejected = false;
    try { assigned = shader; } catch (const std::logic_error &) { copyRejected = true; }
    Check(copyRejected && assigned.VisibleId() == 17, "Rejected function clone mutated its destination");
    shader.SetFuncShader(nullptr); Check(shader.GetFuncShader() == nullptr && Refs(*root) == 1, "Function detach ownership");
    root->SetSignalType(5);
    CPlugBitmap bitmap;
    bool rejected = false;
    try { root->SetBitmapToCopy(&bitmap); } catch (const std::logic_error &) { rejected = true; }
    Check(rejected, "Unproven bitmap animation was accepted");
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    std::ifstream input(argv[1]); if (!input) return 2;
    std::string line; u32 records = 0;
    while (std::getline(input, line)) {
        if (line.empty() || line.front() == '#') continue;
        Row row(line.substr(2)); record = row.Next(); ++records;
        switch (line.front()) {
            case 'U': Uv(row); break;
            case 'T': Time(row); break;
            case 'S': Signal(row); break;
            case 'P': Period(row); break;
            case 'Z': Reset(row); break;
            case 'G': Group(row); break;
            case 'O': Proxy(row); break;
            case 'N': Lookup(row); break;
            case 'R': Removal(row); break;
            default: throw std::runtime_error("Unknown function record");
        }
        std::string extra; Check(!(row.input >> extra), "Unconsumed record words");
    }
    Check(records == 7986, "Fixture incomplete");
    Integration();
    // PC3 water draw 4743 cF4..7, driven by the completed 9070-ms core step.
    for (const auto period : {2.0f, 5.17000008f}) {
        const bool first = period == 2.0f;
        const Words words{Word(0), Word(0), Word(first ? .0403000005f : .0149999997f),
                Word(first ? .0399999991f : .0270000007f), Word(0), Word(0)};
        Transform2 xy; Transform4 matrix;
        Transform(1, words, Wave(TimePhase(9070, period), 1), xy, matrix);
        Check(xy && Word((*xy)[4]) == Word(first ? -.03932945058f : .000410112465f) &&
                Word((*xy)[5]) == Word(first ? -.008725699037f : -.02698990703f),
                "PC3 foam native animated texture rows");
    }
    std::cout << records << " native records; " << checks << " checks; " << failures << " mismatches.\n";
    return failures ? 1 : 0;
}
