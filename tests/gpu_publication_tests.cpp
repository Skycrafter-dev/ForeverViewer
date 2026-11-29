#include "engine/resources/plug_file_gpu.h"
#include "engine/core/classic_buffer.h"
#include "engine/rendering/plug_shader.h"
#include "format/archive/system_archive_nod.h"
#include "format/materials/shader_pass_archive_codec.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
using Codec = TmnfFormat::ShaderPassArchiveCodec;
struct Reader {
    std::string bytes;
    std::size_t position = 0;
    explicit Reader(const std::string &hex) {
        Check(hex.size() % 2 == 0, "Invalid GPU fixture hex");
        for (std::size_t i = 0; i < hex.size(); i += 2)
            bytes.push_back(static_cast<char>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    }
    u32 Word() {
        Check(position + 4 <= bytes.size(), "Truncated GPU fixture");
        u32 value = 0;
        for (unsigned i = 0; i < 4; ++i) value |= u32(static_cast<unsigned char>(bytes[position++])) << (8 * i);
        return value;
    }
    PlugGpuFxState State() {
        PlugGpuFxState result;
        const auto loads = Word(); Check(loads < 10000, "Oversized GPU fixture");
        for (u32 i = 0; i < loads; ++i) {
            const auto id = Word();
            result.loads.push_back({CMwId::CreateFromLocalName(std::to_string(id).c_str()), Word()});
        }
        const auto count = Word(); Check(count < 10000, "Oversized GPU values");
        result.values.resize(count);
        for (auto &value : result.values) for (auto &component : value) {
            const auto word = Word(); std::memcpy(&component, &word, 4);
        }
        return result;
    }
    void End() const { Check(position == bytes.size(), "Trailing GPU fixture data"); }
};
bool Same(const PlugGpuFxState &a, const PlugGpuFxState &b) {
    if (a.loads.size() != b.loads.size() || a.values.size() != b.values.size()) return false;
    for (std::size_t i = 0; i < a.loads.size(); ++i)
        if (a.loads[i].name != b.loads[i].name || a.loads[i].fields != b.loads[i].fields) return false;
    return a.values.empty() || std::memcmp(a.values.data(), b.values.data(), a.values.size() * sizeof(a.values.front())) == 0;
}
u32 ValueHash(const PlugGpuFxState &fx) {
    u32 hash = (2166136261u ^ static_cast<u32>(fx.values.size())) * 16777619u;
    for (const auto &value : fx.values) for (auto component : value) {
        u32 word; std::memcpy(&word, &component, 4); hash = (hash ^ word) * 16777619u;
    }
    return hash;
}
unsigned long References(CMwNod &node) {
    const auto count = node.MwForceRef(0); node.MwForceRef(count); return count;
}
struct Gpu : CPlugFileGPU {
    unsigned compiles = 0;
    bool success = true, publish = false;
    void Seed(PlugGpuFxState fx, bool ready) {
        if (ready) Publish(0xffff0300u, std::move(fx)); else fx_ = std::move(fx);
    }
    bool Compile(int force, std::string *) override {
        Check(force == 1, "SetFileGpu compile force mismatch"); ++compiles;
        if (publish) Publish(0xffff0300u, fx_);
        return success;
    }
    void Update(PlugGpuFxState fx, u32 version = 0xffff0300u) { Publish(version, std::move(fx)); }
};
struct Pass : CPlugShaderPass {
    unsigned messages = 0;
    void MwReceiveMessage(u32 *message, CMwNod *sender, u32 *data) override {
        ++messages; CPlugShaderPass::MwReceiveMessage(message, sender, data);
    }
};
struct Observer : CMwNod {
    CPlugShader *shader = nullptr;
    CPlugShaderPass *pass = nullptr;
    unsigned stage = 0;
    std::vector<u32> hashes;
    void MwReceiveMessage(u32 *message, CMwNod *sender, u32 *data) override {
        Check(*message == 0x09002000u && sender == shader && data == nullptr, "Shader message identity mismatch");
        Check(!shader->IsDirty() && !shader->IsVisionDirty(), "Dirty applied before owner notification");
        hashes.push_back(ValueHash(pass->FxState(stage)));
    }
};
void SetRenderState(CPlugShaderPass &pass, u32 state) {
    const unsigned char bytes[]{static_cast<unsigned char>(state), static_cast<unsigned char>(state >> 8),
        static_cast<unsigned char>(state >> 16), static_cast<unsigned char>(state >> 24)};
    CClassicBufferMemory buffer; buffer.WriteAll(bytes, sizeof bytes); buffer.Reset();
    CSystemArchiveNod archive; archive.SetArchiveBuffer(&buffer);
    Check(Codec::ReadChunk(archive, pass, 0x09067007u), "Cannot seed archived pass render state");
}
void Corpus(const char *path) {
    std::ifstream file(path); Check(bool(file), "Missing original GPU lifecycle fixture");
    std::string line; unsigned cases = 0;
    while (std::getline(file, line)) {
        if (line.empty() || line.front() == '#') continue;
        std::istringstream fields(line); std::string input, output;
        Check(bool(fields >> input >> output), "Malformed GPU lifecycle row");
        Reader in(input), expected(output);
        const auto id = in.Word(), operation = in.Word(), stage = in.Word(), old = in.Word(), incoming = in.Word();
        const auto ready = in.Word(), success = in.Word(), after = in.Word(), owner = in.Word(), renderState = in.Word();
        auto fx = in.State(); const auto defaults = in.State(); in.End();
        Check(expected.Word() == id, "GPU fixture identity mismatch");
        Gpu a, b; CPlugShader shader; Pass pass; Observer observer;
        // The original publication oracle seeds a zeroed owner, not a shader constructor.
        shader.SetDirty(0, 0);
        a.Seed(defaults, ready); b.Seed(defaults, ready);
        CPlugFileGPU *oldGpu = old ? (old == 1 ? &a : &b) : nullptr;
        Check(pass.SetFileGpu(stage, oldGpu), "Cannot seed old GPU identity");
        pass.FxState(stage) = fx;
        if (owner) pass.AttachShader(&shader, 0);
        SetRenderState(pass, renderState);
        a.MwForceRef(2); b.MwForceRef(2); a.compiles = b.compiles = 0;
        b.success = success; b.publish = after;
        observer.shader = &shader; observer.pass = &pass; observer.stage = stage; shader.MwAddReceiver(&observer);
        std::string error;
        if (operation == 1) {
            const bool admitted = old == incoming || !incoming || ready || success;
            Check(pass.SetFileGpu(stage, incoming ? &b : nullptr, &error) == admitted, "Native compile admission mismatch");
        } else if (operation == 2) pass.FxValueUpdateFromGpu(stage);
        else if (operation == 4) (oldGpu ? oldGpu : &b)->MwSendMessage(CPlugFileGPU::ChangedMessage);
        else {
            Check(operation == 5 || operation == 6, "Unknown native operation");
            u32 message = operation == 5 ? CPlugFileGPU::ChangedMessage : 0x09040001u;
            pass.MwReceiveMessage(&message, &observer, nullptr);
        }
        const auto events = expected.Word(); unsigned compiles = 0, notifications = 0; bool dirty = false;
        std::vector<u32> hashes;
        for (u32 i = 0; i < events; i += 2) {
            const auto kind = expected.Word(), value = expected.Word();
            if (kind == 1) ++compiles;
            else if (kind == 6) ++notifications;
            else if (kind == 7) dirty = true;
            else if (kind == 8) hashes.push_back(value);
        }
        Check(b.compiles == compiles && a.compiles == 0, "Native compile call count mismatch");
        Check(observer.hashes == hashes && hashes.size() == notifications, "Owner observed different GPU/pass state");
        Check(shader.IsDirty() == dirty && shader.IsVisionDirty() == dirty, "Native dirty notification mismatch");
        Check(Codec::RenderState(pass) == expected.Word(), "Native sticky compile flag mismatch");
        const auto slot = expected.Word();
        Check(pass.FileGpu(stage) == (slot == 1 ? &a : slot == 2 ? &b : nullptr), "Native GPU identity mismatch");
        Check(References(a) == expected.Word() && References(b) == expected.Word(), "Native resource ownership mismatch");
        Check(b.IsReady() == bool(expected.Word()), "Native ready state mismatch");
        for (auto *gpu : {&a, &b}) {
            const auto before = pass.messages; gpu->MwSendMessage(0x12345678u);
            Check(pass.messages - before == expected.Word(), "Native receiver registration mismatch");
        }
        Check(Same(pass.FxState(stage), expected.State()), "Native GPU/pass value mismatch"); expected.End();
        Check(pass.FileGpu(1-stage) == nullptr && pass.FxState(1-stage).loads.empty() && pass.FxState(1-stage).values.empty(),
              "GPU update modified the other stage");
        shader.MwSubReceiver(&observer); pass.DetachShader(); ++cases;
    }
    Check(cases > 0, "Empty GPU lifecycle fixture");
    std::cout << cases << " original GPU/pass lifecycle cases matched exactly\n";
}
void Controls() {
    const auto id = CMwId::CreateFromLocalName("Tint");
    PlugGpuFxState fx{{{id, 0x20cu}}, {{{1, 2, 3, 4}}}};
    auto gpu = MakeMwNod<Gpu>(); gpu->Update(fx);
    CPlugShader shader;
    {
        Pass pass; pass.AttachShader(&shader, 0);
        Check(pass.SetFileGpu(0, gpu.Get()) && pass.SetFileGpu(1, gpu.Get()) && References(*gpu) == 3,
              "Same GPU in two stage slots lost an independent reference");
        pass.FxState(0).values[0] = {5, 6, 7, 8};
        pass.FxState(1).values[0] = {9, 10, 11, 12};
        auto changed = fx; changed.loads.push_back({CMwId::CreateFromLocalName("Added"), 0x8020cu});
        changed.values.push_back({13, 14, 15, 16});
        gpu->Update(changed, 0xffff0200u);
        Check(pass.messages == 2 && gpu->Version() == 0x0200u && gpu->IsReady(), "Publication or duplicate subscription lost");
        Check(pass.FxState(0).values.size() == 2 && pass.FxState(0).values[0][0] == 5 &&
              pass.FxState(1).values.size() == 1, "Shared-slot sender routing differed from native stage-zero selection");
        const auto count = gpu->compiles;
        Check(pass.SetFileGpu(0, gpu.Get()) && gpu->compiles == count, "Same identity recompiled");
        std::string error;
        Check(!pass.SetFileGpu(2, gpu.Get(), &error) && !error.empty() && References(*gpu) == 3,
              "Invalid stage changed ownership");
    }
    Check(References(*gpu) == 1, "Pass destruction retained GPU references");
    gpu->Update(fx); // Any surviving subscription would dereference the destroyed pass.
    struct ReleaseProbe : Gpu {
        Gpu *incoming = nullptr; CPlugShaderPass *pass = nullptr; bool *destroyed = nullptr;
        ~ReleaseProbe() override {
            Check(References(*incoming) == 2, "Old GPU released before new GPU acquired");
            const auto before = static_cast<Pass *>(pass)->messages;
            incoming->MwSendMessage(0x12345678u);
            Check(static_cast<Pass *>(pass)->messages == before + 1, "Incoming receiver added too late");
            const auto previous = static_cast<Pass *>(pass)->messages;
            MwSendMessage(0x12345678u);
            Check(static_cast<Pass *>(pass)->messages == previous, "Old receiver removed too late");
            *destroyed = true;
        }
    };
    auto incoming = MakeMwNod<Gpu>(); incoming->Update(fx);
    Pass pass; bool destroyed = false;
    auto *old = new ReleaseProbe; old->Update(fx); old->incoming = incoming.Get(); old->pass = &pass; old->destroyed = &destroyed;
    Check(pass.SetFileGpu(0, old) && pass.SetFileGpu(0, incoming.Get()) && destroyed,
          "Replacement ownership lifetime mismatch");
}
}
int main(int argc, char **argv) {
    try { Check(argc == 2, "Expected GPU lifecycle fixture path"); Controls(); Corpus(argv[1]); return 0; }
    catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
