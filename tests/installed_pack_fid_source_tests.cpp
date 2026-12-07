#include "format/pack/installed/installed_pack_fid_source.h"

#include <array>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <vector>

#include "engine/core/fast_string.h"
#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "format/archive/asset_type_archive_codec.h"
#include "format/pack/installed/plug_file_pack.h"

namespace {
unsigned checks = 0;
unsigned admitted = 0, rejected = 0;
void Check(bool value, const char *message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}
u32 Word(std::istringstream &row) {
    u32 word = 0u;
    if (!(row >> std::hex >> word)) throw std::runtime_error("Incomplete native record");
    return word;
}
void Equal(std::istringstream &row, u32 value, const char *message) { Check(Word(row) == value, message); }
CFastStringInt String(std::istringstream &row) {
    std::string hex;
    Check(bool(row >> hex), "Missing native string");
    CFastStringInt result;
    if (hex == "-") return result;
    Check(hex.size() % 4u == 0u, "Native UTF-16 units");
    for (std::size_t i = 0; i < hex.size(); i += 4u) result.Concat(std::stoul(hex.substr(i, 4u), nullptr, 16));
    return result;
}
struct Callback {
    u32 id = 0, accept = 0;
    std::vector<u32> *visits = nullptr;
    static bool First(void *self, CSystemFid *fid) {
        auto &value = *static_cast<Callback *>(self);
        Check(fid == reinterpret_cast<CSystemFid *>(0x1234), "Callback FID transport");
        value.visits->push_back(value.id);
        return value.accept != 0;
    }
    static bool Second(void *self, CSystemFid *fid) {
        auto &value = *static_cast<Callback *>(self);
        Check(fid == reinterpret_cast<CSystemFid *>(0x1234), "Second callback FID transport");
        value.visits->push_back(value.id + 16u);
        return value.accept != 0;
    }
};
struct CallbackCase {
    CSystemEngine engine;
    std::array<Callback, 4> callbacks;
    std::vector<u32> visits;
    u32 seed;
    explicit CallbackCase(u32 seed) : seed(seed) {
        for (u32 i = 0; i < callbacks.size(); ++i) callbacks[i] = {i, (seed >> i) & 1u, &visits};
    }
    void Step(std::istringstream &row) {
        Word(row);
        const u32 owner = Word(row), kind = Word(row), remove = Word(row);
        Check(owner < callbacks.size() && kind < 2u && remove < 2u, "Callback operation");
        const auto callback = kind ? Callback::Second : Callback::First;
        if (remove) engine.UnregisterOnFidConnectedCallback(&callbacks[owner], callback);
        else engine.RegisterOnFidConnectedCallback(&callbacks[owner], callback);
        const u32 registryCount = Word(row);
        const auto dispatch = [&] {
            visits.clear(); engine.OnFidConnected(reinterpret_cast<CSystemFid *>(0x1234));
            Equal(row, static_cast<u32>(visits.size()), "Callback dispatch length");
            for (u32 id : visits) Equal(row, id, "Callback dispatch order");
        };
        dispatch();
        for (auto &entry : callbacks) entry.accept = 0;
        dispatch(); Check(visits.size() == registryCount, "Complete callback registry");
        for (u32 i = 0; i < callbacks.size(); ++i) callbacks[i].accept = (seed >> i) & 1u;
    }
};

void Pack(CPlugFilePack &pack, u32 flags, bool second, u32 seed) {
    pack.folders = {{UINT32_MAX, "Collection\\"}, {0u, "Media\\"}, {1u, "Texture\\"}};
    const char *names[]{"Resource.Texture.Gbx", "Nested\\Other.Texture.Gbx", "Eager.Texture.Gbx", "NoClass.Texture.Gbx"};
    const u32 classes[]{0x09011000u, 0x09024000u, 0x09026000u, UINT32_MAX};
    for (u32 i = 0; i < 4u; ++i) {
        CPlugFileFidContainer_SFileDesc file;
        file.folderIndex = 2u;
        file.flags = (i == 2u ? 2u : i == 3u ? (seed & 16u ? 2u : 0u) : flags) |
            CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag;
        if (file.flags & 1u) {
            CFastString hash;
            InstalledPackFidSource::HashFileName(CFastStringInt(names[i])).GetUtf8(hash, 0);
            file.name = hash.String();
        } else file.name = names[i];
        file.uncompressedSize = i == 3u ? 0u : 9u + seed % 7u + i;
        file.compressedSize = file.uncompressedSize;
        file.offsetRel = 16u + i * 24u;
        file.classId = second && i < 3u ? 0x09025000u : classes[i];
        pack.files.push_back(std::move(file));
    }
    unsigned char payload[128];
    for (u32 i = 0; i < 128u; ++i) payload[i] = static_cast<unsigned char>(i * 17u + seed * 3u + (second ? 29u : 0u));
    Check(pack.bytes.Copy(payload, sizeof payload), "Pack byte allocation");
}

struct RoutingCase {
    CSystemEngine engine;
    CSystemEngine::Scope scope{engine};
    CPlugFilePack packA, packB;
    std::unique_ptr<InstalledPackFidSource> a, b;
    CSystemFid::CLoader *loaderA = nullptr, *loaderB = nullptr;
    u32 seed;
    const std::array<const char *, 6> paths{{"Collection\\Media\\Texture\\Resource.Texture.Gbx",
        "collection\\media\\texture\\resource.texture.gbx", "Collection\\Media\\Texture\\Nested\\Other.Texture.Gbx",
        "Collection\\Media\\Texture\\Eager.Texture.Gbx", "Collection\\Media\\Texture\\Missing.Texture.Gbx",
        "Collection\\Media\\Texture\\NoClass.Texture.Gbx"}};
    explicit RoutingCase(u32 seed) : seed(seed) {
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        Pack(packA, seed & 3u, false, seed); Pack(packB, (seed >> 2u) & 3u, true, seed);
        a = std::make_unique<InstalledPackFidSource>(engine, packA);
        loaderA = a->Resolve(CFastStringInt(paths[3]))->VirtualLoader();
        b = std::make_unique<InstalledPackFidSource>(engine, packB);
        loaderB = b->Resolve(CFastStringInt(paths[3]))->VirtualLoader();
        Check(loaderA != loaderB, "Distinct pack loaders");
    }
    void Step(std::istringstream &row, bool admissionOnly = false) {
        const u32 slot = Word(row); Check(slot < 12u, "Routing operation");
        if (slot == 6u) { if (seed & 32u) a.reset(); else b.reset(); }
        int created = -1;
        auto *fid = engine.FindOrAddFidAt(engine.GetLocationData(), CFastStringInt(paths[slot % 6u]), &created);
        if (admissionOnly) {
            Word(row);
            const u32 nativeOwner = Word(row);
            if (nativeOwner != 0u) {
                auto *buffer = fid->UsesDefaultFileLoader() ? nullptr : fid->BufferOpen(CClassicBuffer::EMode::Read);
                if (buffer != nullptr) { ++admitted; fid->BufferClose(buffer); } else ++rejected;
            }
            return;
        }
        Equal(row, static_cast<u32>(created), "Canonical FID admission");
        const u32 owner = a && fid->VirtualLoader() == loaderA ? 1u : b && fid->VirtualLoader() == loaderB ? 2u : 0u;
        Equal(row, owner, "Native pack precedence");
        Equal(row, fid->VirtualLoaderArgument(), "Native descriptor loader argument");
        for (u32 packIndex = 0u; packIndex < 2u; ++packIndex) {
            const auto *source = packIndex == 0u ? a.get() : b.get();
            const auto &pack = packIndex == 0u ? packA : packB;
            if (source == nullptr) continue;
            for (u32 index = 0u; index < pack.files.size(); ++index) {
                char selected[512];
                Check(pack.FileDescPlainPath(&pack.files[index], selected, sizeof(selected)), "Selected native descriptor path");
                Check(source->IsSelectedSource(fid, selected) ==
                        (owner == packIndex + 1u && fid->VirtualLoaderArgument() == index + 1u),
                        "Selected path must identify the native owner and descriptor");
            }
            Check(!source->IsSelectedSource(fid, "Collection\\Media\\Texture\\Missing.Texture.Gbx") &&
                  !source->IsSelectedSource(nullptr, paths[0]), "Missing selected source rejected");
        }
        const u32 classId = Word(row);
        if (classId != UINT32_MAX) Check(fid->GetAssetType() == TmnfFormat::AssetTypeArchiveCodec::Decode(classId), "Pack-supplied resource type");
        Equal(row, static_cast<u32>(fid->FileByteSize()), "Associated file byte size"); Equal(row, 0u, "File size high word");
        Check(String(row).String() == fid->FileName().String(), "Logical filename retained");
        if (owner != 0u) {
            fid->VirtualLoader()->UpdateFidProps(fid);
            Equal(row, static_cast<u32>(fid->FileByteSize()), "Updated file byte size"); Equal(row, 0u, "Updated size high word");
            Equal(row, static_cast<u32>(fid->IsReadOnly()), "Virtual file is read-only");
            Equal(row, static_cast<u32>(fid->OSCheckIfExists()), "Virtual file is not an OS file");
            auto *buffer = fid->BufferOpen(CClassicBuffer::EMode::Read);
            Check(buffer != nullptr, "Installed payload opened");
            const u32 count = static_cast<u32>(buffer->GetActualSize()); Equal(row, count, "Payload size");
            std::vector<unsigned char> bytes(count);
            const auto read = buffer->Read(bytes.data(), count); Equal(row, static_cast<u32>(read), "Payload read count");
            for (unsigned char byte : bytes) Equal(row, byte, "Native payload byte");
            fid->BufferClose(buffer);
            Equal(row, 0u, "First native pack buffer balance"); Equal(row, 0u, "Second native pack buffer balance");
            Check(fid->BufferOpen(CClassicBuffer::EMode::Write) == nullptr, "Pack writes rejected");
        }
    }
};

struct LoaderHistory final : CSystemFid::CLoader {
    std::array<LoaderHistory, 2> *all = nullptr;
    u32 count = 0u, oldArgument = 0u, next = 0u;
    void OnLoaderOverriden(const CSystemFid *fid, CSystemFid::CLoader *loader) override {
        ++count; oldArgument = fid->VirtualLoaderArgument();
        next = loader == &(*all)[0] ? 1u : loader == &(*all)[1] ? 2u : 0u;
    }
    CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode, int) const override { return nullptr; }
    void CloseBuffer(const CSystemFid *, CClassicBuffer *) const override {}
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
};
}

int main(int argc, char **argv) {
    unsigned lineNumber = 0u;
    try {
        Check(argc == 2 || (argc == 3 && std::string(argv[2]) == "--admission"), "Native fixture required");
        const bool admissionOnly = argc == 3;
        std::ifstream input(argv[1]); Check(bool(input), "Cannot open native fixture");
        std::unique_ptr<CallbackCase> callbacks;
        std::unique_ptr<RoutingCase> routing;
        std::array<LoaderHistory, 2> history;
        for (auto &entry : history) entry.all = &history;
        CSystemFidFile loaderFid;
        unsigned callbackRows = 0u, hashRows = 0u, routingRows = 0u, lifetimes = 0u, loaderRows = 0u;
        std::string line;
        while (std::getline(input, line)) {
            ++lineNumber;
            std::istringstream row(line); char kind;
            if (!(row >> kind) || kind == '#') continue;
            if (admissionOnly && (kind == 'C' || kind == 'H' || kind == 'V')) continue;
            if (kind == 'C') {
                const u32 seed = Word(row);
                if (!callbacks || callbacks->seed != seed) callbacks = std::make_unique<CallbackCase>(seed);
                callbacks->Step(row); ++callbackRows;
            } else if (kind == 'H') {
                Word(row);
                const auto name = String(row), expected = String(row);
                Check(InstalledPackFidSource::HashFileName(name).String() == expected.String(), "Native UTF-8 name hash"); ++hashRows;
            } else if (kind == 'B') {
                routing.reset(); routing = std::make_unique<RoutingCase>(Word(row)); ++lifetimes;
            } else if (kind == 'V') {
                const u32 choice = Word(row), argument = Word(row);
                Check(choice <= 2u, "Loader choice");
                loaderFid.StoreFileMetadata(true, false, 123u);
                loaderFid.SetVirtualLoader(choice != 0u ? &history[choice - 1u] : nullptr, argument);
                Equal(row, loaderFid.VirtualLoader() == &history[0] ? 1u : loaderFid.VirtualLoader() == &history[1] ? 2u : 0u, "Loader identity");
                Equal(row, loaderFid.VirtualLoaderArgument(), "Loader argument transition");
                for (const auto &entry : history) {
                    Equal(row, entry.count, "Loader override calls"); Equal(row, entry.oldArgument, "Old argument observed by callback");
                    Equal(row, entry.next, "Next loader observed by callback");
                }
                if (choice != 0u) {
                    Equal(row, static_cast<u32>(loaderFid.IsReadOnly()), "Virtual read-only overrides stale OS properties");
                    Equal(row, static_cast<u32>(loaderFid.OSCheckIfExists()), "Virtual existence ignores stale OS properties");
                }
                ++loaderRows;
            } else if (kind == 'R') {
                Check(bool(routing), "Routing lifetime started"); routing->Step(row, admissionOnly); ++routingRows;
            } else throw std::runtime_error("Unknown native record");
            if (!admissionOnly) { std::string extra; Check(!(row >> extra), "All native fields consumed"); }
        }
        routing.reset(); callbacks.reset();
        Check(lifetimes == 64u && routingRows == 768u, "Complete native pack lifetimes");
        if (admissionOnly) {
            std::cout << admitted << " admitted; " << rejected << " rejected; " << checks << " checks passed\n";
            return 0;
        }
        Check(callbackRows == 768u && hashRows == 48u && loaderRows == 9u, "Complete native routing controls");
        std::cout << callbackRows << " callback operations; " << hashRows << " hashes; " << lifetimes
                  << " pack lifetimes; " << routingRows << " FID admissions; " << loaderRows << " loader transitions; " << checks << " checks passed\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << "Line " << lineNumber << ": " << error.what() << '\n'; return 1; }
}
