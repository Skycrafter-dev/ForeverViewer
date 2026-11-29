#include "app/viewer/authored_shader_gpu.h"
#include "app/viewer/native_shader_include.h"
#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "format/pack/installed/installed_pack_fid_source.h"
#include "format/pack/installed/plug_file_pack.h"

#include <array>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using namespace foreverviewer;
unsigned checks = 0;
void Check(bool value, const char *message) { ++checks; if (!value) throw std::runtime_error(message); }
u32 Word(std::istringstream &row) {
    u32 value; Check(bool(row >> std::hex >> value), "Incomplete native record"); return value;
}
std::string Blob(std::istringstream &row) {
    std::string hex, result; Check(bool(row >> hex), "Missing native bytes");
    if (hex == "-") return result;
    Check(hex.size() % 2 == 0, "Incomplete hex byte");
    for (std::size_t i = 0; i < hex.size(); i += 2) result += char(std::stoul(hex.substr(i, 2), nullptr, 16));
    return result;
}
struct Source : CSystemFid::CLoader {
    mutable CClassicBufferMemory bytes;
    bool fail = false;
    mutable unsigned opens = 0, closes = 0;
    CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode mode, int refs) const override {
        Check(mode == CClassicBuffer::EMode::Read && refs == 0, "Include open mode");
        ++opens; if (fail) return nullptr; bytes.Reset(); return &bytes;
    }
    void CloseBuffer(const CSystemFid *, CClassicBuffer *buffer) const override {
        Check(buffer == &bytes, "Include close ownership"); ++closes;
    }
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
};
struct Text : CPlugFileText { using CPlugFileText::SetText; };
struct Fixture {
    std::array<Source, 7> sources;
    CSystemEngine engine;
    CSystemEngine::Scope scope{engine};
    CSystemFid *origin;
    std::array<CSystemFid *, 7> fids;
    Text text;
    NativeShaderCommonText common;
    NativeShaderIncludeState state;
    explicit Fixture(u32 seed) {
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        origin = engine.FindOrAddFidAt(engine.GetLocationData(), CFastStringInt("Shaders\\Main.VHlsl.Txt"));
        const char *paths[] = {"Shaders\\Shared.txt", "Shared.txt", "Shaders\\Common.VHlsl.Txt", "Common.VHlsl.Txt",
            "Common.PHlsl.Txt", "Shaders\\Nested\\Leaf.txt", "Shaders\\Broken.txt"};
        for (u32 j = 0; j < 7; ++j) {
            char data[16]; for (u32 k = 0; k < 16; ++k) data[k] = char(seed * 17 + j * 29 + k * 13);
            sources[j].bytes.WriteAll(data, (seed + j * 3) % 17);
            sources[j].fail = j == 6 || (j == 0 && (seed & 16)) || (j == 1 && (seed & 8));
            fids[j] = engine.FindOrAddFidAt(engine.GetLocationData(), CFastStringInt(paths[j]));
            fids[j]->SetVirtualLoader(&sources[j], 0);
        }
        std::string bytes = "COMMON!"; if (seed & 32) bytes.back() = '\0';
        text.SetText(seed & 4 ? std::string{} : bytes);
        common = {seed & 1 ? &text : nullptr, seed & 2 ? &text : nullptr};
    }
};
void NativeRecords(const char *path) {
    std::ifstream input(path); Check(bool(input), "Missing native include fixture");
    std::unique_ptr<Fixture> fixture; std::string line; unsigned rows = 0, lineNumber = 0;
    while (std::getline(input, line)) {
        ++lineNumber;
        try {
            std::istringstream row(line); char kind; Check(bool(row >> kind), "Empty native row");
            if (kind == 'B') { fixture.reset(); fixture = std::make_unique<Fixture>(Word(row)); continue; }
            Check(kind == 'I' && fixture != nullptr, "Invalid native include row");
            auto &f = *fixture;
            const auto index = Word(row), type = Word(row);
            std::string name; Check(bool(row >> name), "Missing include name");
            const auto status = Word(row), size = Word(row);
            if (index == 10) f.state.BeginAttempt();
            const auto actual = OpenNativeShaderInclude(f.state, f.engine, f.origin, type, name, f.common);
            Check(bool(actual) == (status == 0), "Native include result differs");
            if (!status) {
                const auto bytes = Blob(row);
                Check(actual->size() == size && *actual == bytes, "Native include payload differs");
            } else Check(size == 0xccccccccu && Word(row) == 1u, "Native failure output guard changed");
            const auto count = Word(row);
            Check(f.state.dependencies.size() == count, "Native include dependency count differs");
            for (u32 i = 0; i < count; ++i) {
                const auto identity = Word(row); Check(identity > 0 && identity <= 7, "Dependency identity range");
                Check(f.state.dependencies[i] == f.fids[identity - 1], "Native dependency identity/order differs");
            }
            Check(f.state.missing.size() == Word(row), "Native missing-include count differs");
            for (const auto &missing : f.state.missing) Check(missing == Blob(row), "Missing include order/duplicates differ");
            for (const auto &source : f.sources) {
                Check(source.opens == Word(row), "Include loader open count differs");
                Check(source.closes == Word(row), "Include loader close count differs");
            }
            std::string rest; Check(!(row >> rest), "Unexpected native fields"); ++rows;
        } catch (const std::exception &error) {
            throw std::runtime_error("native line " + std::to_string(lineNumber) + ": " + error.what());
        }
    }
    Check(rows == 1152, "Incomplete native include corpus");
}
void CompileAttempts() {
    Fixture fixture(0);
    const std::string included = "float4 Value(){return float4(0.25,0.5,0.75,1);}\n";
    fixture.sources[0].bytes.Empty(); fixture.sources[0].bytes.WriteAll(included.data(), included.size());
    PlugGpuCompileCapabilities caps; caps.deviceType = 1; caps.vertexShaderVersion = 0xfffe0300u;
    AuthoredShaderSource source;
    source.text = "#include \"Shared.txt\"\nvs_3_0 float4 vsMain(float4 p:POSITION):POSITION{return p+Value();}";
    auto gpu = MakeMwNod<AuthoredShaderGpu>(source, caps);
    unsigned attempts = 0;
    gpu->SetNativeIncludeResolver([&](NativeShaderIncludeState &state, std::string_view name, bool local) {
        return OpenNativeShaderInclude(state, fixture.engine, fixture.origin, local ? 0 : 1, name);
    }, [&] { ++attempts; });
    std::string error;
    Check(gpu->Compile(1, &error), error.c_str());
    Check(attempts == 1 && gpu->Includes().dependencies == std::vector<CSystemFid *>{fixture.fids[0]}, "Successful attempt dependencies");
    const auto program = gpu->CompiledProgram();
    gpu->SetSourceText("#include \"Missing.txt\"\nvs_3_0 float4 vsMain(float4 p:POSITION):POSITION{return p;}");
    Check(!gpu->Compile(1, &error) && gpu->CompiledProgram() == program, "Failed include replaced a published program");
    Check(attempts == 2 && gpu->Includes().dependencies.empty() && gpu->Includes().missing == std::vector<std::string>{"Missing.txt"},
          "Actual attempt did not replace include tracking");
    gpu->SetSourceText("float4 no_native_target():POSITION{return 0;}");
    Check(!gpu->Compile(1, &error) && attempts == 2 && gpu->Includes().missing == std::vector<std::string>{"Missing.txt"},
          "Skipped targets cleared previous attempt state");
    // A rejected entry point retries the lower target with a fresh include list.
    gpu->SetSourceText("// vs_3_0\n#include \"Shared.txt\"\nvs_2_0 float4 vsMain(float4 p:POSITION):POSITION{return p+Value();}");
    Check(gpu->Compile(1, &error), error.c_str());
    Check(attempts == 4 && gpu->Includes().missing.empty() && gpu->Includes().dependencies.size() == 1,
          "Fallback compiler attempts did not reset and rebuild include state");
    auto copied = MakeMwNod<AuthoredShaderGpu>(*gpu);
    copied->SetSourceText("#include \"Missing.txt\"\nvs_3_0 float4 vsMain(float4 p:POSITION):POSITION{return p;}");
    Check(!copied->Compile(1, &error) && copied->Includes().missing == std::vector<std::string>{"Missing.txt"} &&
          gpu->Includes().missing.empty() && gpu->Includes().dependencies.size() == 1,
          "Copied GPU callbacks modified the original include state");
    gpu = nullptr;
    copied->SetSourceText(source.text);
    Check(copied->Compile(1, &error) && copied->Includes().missing.empty() && copied->Includes().dependencies.size() == 1,
          "Copied GPU retained a callback to its destroyed original");
}

void ResourceRecords(const char *path) {
    std::ifstream input(path); Check(bool(input), "Missing native resource mounting fixture");
    for (u32 seed = 0; seed < 32; ++seed) {
        CSystemEngine engine; CSystemEngine::Scope scope(engine);
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        CSystemFidsDrive *drive = nullptr; CFastStringInt relative;
        Check(engine.FindDriveAndRelName(CFastStringInt(":resource:\\"), drive, relative) && drive, "Native resource drive");
        CPlugFilePack pack;
        pack.folders = {{UINT32_MAX, "Media\\"}, {0, "Text\\"}, {1, "VHlsl\\"}, {1, "PHlsl\\"}};
        const char *names[]{"Common.VHlsl.txt", "Common.PHlsl.txt"};
        for (u32 i = 0; i < 2; ++i) {
            CPlugFileFidContainer_SFileDesc file;
            file.folderIndex = 2+i; file.name = names[i];
            file.flags = CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag | (seed & 3u);
            file.uncompressedSize = file.compressedSize = 8+(seed >> 3)+i; file.offsetRel = 16+i*24;
            file.classId = i ? 0x09077000u : 0x09074000u;
            if (seed & 1u) {
                CFastString hashed; InstalledPackFidSource::HashFileName(CFastStringInt(names[i])).GetUtf8(hashed, 0);
                file.name = hashed.String();
            }
            pack.files.push_back(std::move(file));
        }
        unsigned char bytes[80]; for (unsigned i = 0; i < sizeof bytes; ++i) bytes[i] = seed*13+i*17;
        Check(pack.bytes.Append(bytes, sizeof bytes), "Resource pack bytes");
        if (!(seed & 4u)) engine.LoadResourceTable();
        InstalledPackFidSource mounted(engine, pack, drive);
        if (seed & 4u) engine.LoadResourceTable();
        for (u32 i = 0; i < 2; ++i) {
            std::string line; Check(bool(std::getline(input, line)), "Incomplete native resource fixture");
            std::istringstream row(line); char kind;
            Check(bool(row >> kind) && kind == 'R' && Word(row) == seed && Word(row) == i, "Native resource record order");
            const auto bound = Word(row), same = Word(row), argument = Word(row);
            auto *resource = engine.GetFidFromResource(0x40000021u+i);
            auto *found = drive->FindFid(CFastStringInt(i ? "Media\\Text\\PHlsl\\Common.PHlsl.txt" :
                "Media\\Text\\VHlsl\\Common.VHlsl.txt"), 1, CSystemFids::FindWay_ChildrenOnly);
            Check(resource && unsigned(!resource->UsesDefaultFileLoader()) == bound && unsigned(found == resource) == same,
                  "Original resource-table/mount order identity differs");
            Check((bound ? resource->VirtualLoaderArgument() : 0) == argument, "Original resource loader identity differs");
            std::string rest; Check(!(row >> rest), "Unexpected resource fields");
        }
    }
    std::string extra; Check(!std::getline(input, extra), "Unexpected native resource records");
}
} // namespace

int main(int argc, char **argv) {
    try {
        Check(argc == 3, "Expected native include and resource fixtures"); NativeRecords(argv[1]); ResourceRecords(argv[2]); CompileAttempts();
        std::cout << "1152 original include calls, 64 resource-mount records, compiler-attempt lifecycle, " << checks << " checks\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
