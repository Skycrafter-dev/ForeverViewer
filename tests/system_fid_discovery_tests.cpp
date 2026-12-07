#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_file_operations.h"
#include "engine/resources/system_manager_file.h"
#include "format/pack/installed/installed_pack_fid_source.h"
#include "format/pack/installed/plug_file_pack.h"

#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
unsigned checks = 0;
void Check(bool value, const char *message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}
u32 Word(std::istringstream &row) {
    u32 value;
    Check(bool(row >> std::hex >> value), "Incomplete native record");
    return value;
}
std::u16string String(std::istringstream &row) {
    std::string hex;
    Check(bool(row >> hex), "Missing native string");
    std::u16string result;
    if (hex == "-") return result;
    Check(hex.size() % 4 == 0, "Malformed UTF-16 string");
    for (std::size_t i = 0; i < hex.size(); i += 4) result.push_back(std::stoul(hex.substr(i, 4), nullptr, 16));
    return result;
}
struct FileSystem final : tmnf::platform::SystemFileOperations {
    tmnf::platform::SystemFileOperations *previous = tmnf::platform::GetSystemFileOperations();
    u32 mode = 0;
    mutable unsigned attributes = 0, metadata = 0;
    bool overrideAttributes = false;
    u32 attributeValue = 0;
    mutable std::u16string lastPath;
    FileSystem() { tmnf::platform::SetSystemFileOperations(this); }
    ~FileSystem() override { tmnf::platform::SetSystemFileOperations(previous); }
    std::unique_ptr<tmnf::platform::SystemFileHandle> CreateHandle() const override { return nullptr; }
    u32 Attributes(const CFastStringInt &name) const {
        if (overrideAttributes) return attributeValue;
        if (!mode) return UINT32_MAX;
        auto path = name.View();
        if (!path.empty() && path.front() == u'\\') path.remove_prefix(1);
        if (path == u"Physical" || path == u"Physical\\Nested" || path == u"LooksLikeFile.txt") return 0x10u;
        if (path == u"Physical\\Source.txt" || path == u"Physical\\Nested\\Source.txt") return mode & 1u;
        if (path == u"Collection\\Media\\Texture\\Resource.Texture.Gbx" && mode >= 2u) return 0u;
        return UINT32_MAX;
    }
    tmnf::platform::SystemFileAttributes ReadAttributes(const CFastStringInt &name) const override {
        ++attributes;
        lastPath = name.String();
        const auto value = Attributes(name);
        return {value != UINT32_MAX, (value & 0x10u) != 0u};
    }
    tmnf::platform::SystemFileMetadata ReadMetadata(const CFastStringInt &name) const override {
        ++metadata;
        const auto value = Attributes(name);
        return {value != UINT32_MAX && !(value & 0x10u), bool(value & 1u), 0x112345678ull};
    }
};

void Pack(CPlugFilePack &pack, u32 flags, bool second, u32 seed) {
    pack.folders = {{UINT32_MAX, "Collection\\"}, {0u, "Media\\"}, {1u, "Texture\\"}};
    const char *names[] = {"Resource.Texture.Gbx", "Nested\\Other.Texture.Gbx", "Eager.Texture.Gbx", "NoClass.Texture.Gbx"};
    const u32 classes[] = {0x09011000u, 0x09024000u, 0x09026000u, UINT32_MAX};
    for (u32 i = 0; i < 4; ++i) {
        CPlugFileFidContainer_SFileDesc file;
        file.folderIndex = 2;
        file.flags = (i == 2 ? 2 : i == 3 ? (seed & 16 ? 2 : 0) : flags) |
                     CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag;
        if (file.flags & 1u) {
            CFastString hash;
            InstalledPackFidSource::HashFileName(CFastStringInt(names[i])).GetUtf8(hash, 0);
            file.name = hash.String();
        } else file.name = names[i];
        file.uncompressedSize = i == 3 ? 0 : 9 + seed % 7 + i;
        file.compressedSize = file.uncompressedSize;
        file.offsetRel = 16 + i * 24;
        file.classId = second && i < 3 ? 0x09025000u : classes[i];
        pack.files.push_back(std::move(file));
    }
    unsigned char payload[128];
    for (u32 i = 0; i < 128; ++i) payload[i] = static_cast<unsigned char>(i * 17 + seed * 3 + (second ? 29 : 0));
    Check(pack.bytes.Copy(payload, sizeof payload), "Pack byte allocation");
}
struct Case {
    CSystemEngine engine;
    CSystemEngine::Scope scope{engine};
    CSystemFidsDrive root;
    CPlugFilePack packA, packB;
    std::unique_ptr<InstalledPackFidSource> a, b;
    CSystemFid::CLoader *loaderA, *loaderB;
    u32 seed;
    explicit Case(u32 seed) : seed(seed) {
        Pack(packA, seed & 3, false, seed); Pack(packB, (seed >> 2) & 3, true, seed);
        const CFastStringInt eager("Collection\\Media\\Texture\\Eager.Texture.Gbx");
        a = std::make_unique<InstalledPackFidSource>(engine, packA, &root);
        loaderA = a->Resolve(eager)->VirtualLoader();
        b = std::make_unique<InstalledPackFidSource>(engine, packB, &root);
        loaderB = b->Resolve(eager)->VirtualLoader();
        engine.FindOrAddFidAt(&root, CFastStringInt("Preexisting.txt"), nullptr);
    }
};
}  // namespace

int main(int argc, char **argv) {
    unsigned lineNumber = 0, rows = 0, attributeRows = 0, positive = 0, matched = 0;
    const bool countOnly = argc == 3 && std::string(argv[2]) == "--count";
    try {
        Check(argc == 2 || countOnly, "Expected native fixture");
        std::ifstream input(argv[1]); Check(bool(input), "Cannot read native fixture");
        FileSystem files;
        std::unique_ptr<Case> context;
        std::string line;
        while (std::getline(input, line)) {
            ++lineNumber;
            std::istringstream row(line);
            char tag; row >> tag;
            if (tag == 'A') {
                const auto length = Word(row), slash = Word(row);
                files.attributeValue = Word(row); files.overrideAttributes = true;
                std::u16string value(length, u'x');
                if (length && slash) value.back() = u'\\';
                CFastStringInt name; name.SetString(SStringParamInt(value));
                const auto fileResult = Word(row); const auto fileName = String(row);
                const auto folderResult = Word(row); const auto folderName = String(row);
                Check(CSystemManagerFile::IsFileExists(name) == bool(fileResult) && files.lastPath == fileName,
                      "File attributes or untruncated filename differs");
                Check(CSystemManagerFile::IsFolderExists(name) == bool(folderResult) && files.lastPath == folderName,
                      "Folder attributes or native prepared filename differs");
                files.overrideAttributes = false; ++attributeRows; continue;
            }
            if (tag == 'B') {
                context.reset(); const u32 seed = Word(row); files.mode = seed >> 4;
                context = std::make_unique<Case>(seed);
                continue;
            }
            Check(tag == 'F' && context != nullptr, "Unknown native record");
            const auto step = Word(row), browse = Word(row), way = Word(row);
            if (step == 64) { if (context->seed & 32) context->a.reset(); else context->b.reset(); }
            std::string path; Check(bool(row >> path), "Missing query path");
            const auto present = Word(row), owner = Word(row), attributes = Word(row);
            const auto metadata = Word(row), closes = Word(row);
            files.attributes = files.metadata = 0;
            auto *fid = dynamic_cast<CSystemFidFile *>(context->root.FindFid(CFastStringInt(path.c_str()), browse,
                static_cast<CSystemFids::EFindWay>(way)));
            const auto actualOwner = fid && context->a && fid->VirtualLoader() == context->loaderA ? 1u :
                fid && context->b && fid->VirtualLoader() == context->loaderB ? 2u : 0u;
            if (present) { ++positive; if (fid && actualOwner == owner) ++matched; }
            if (!countOnly) {
                Check(bool(fid) == bool(present), "FindFid presence differs");
                Check(actualOwner == owner, "FindFid pack owner differs");
                Check(files.attributes == attributes, "OS attribute query count differs");
                Check(files.metadata == metadata && closes == metadata, "Physical metadata update differs");
            }
            if (present) {
                const auto argument = Word(row), low = Word(row), high = Word(row);
                const auto name = String(row);
                if (!countOnly) {
                    Check(fid->VirtualLoaderArgument() == argument, "Descriptor argument differs");
                    Check(fid->FileByteSize() == (std::uint64_t(high) << 32 | low), "File metadata size differs");
                    Check(fid->FileName().View() == name, "Canonical filename differs");
                }
            }
            const auto cached = Word(row);
            if (!countOnly) Check((context->root.FindFid(CFastStringInt(path.c_str()), 0,
                    static_cast<CSystemFids::EFindWay>(way)) == fid) == bool(cached), "Failed lookup left an unclaimed FID cached");
            std::string trailing; Check(!(row >> trailing), "Trailing native fields");
            ++rows;
        }
        Check(rows == 6144 && attributeRows == 96, "Incomplete discovery corpus");
        std::cout << rows << " native discovery records, " << attributeRows << " attribute records, " << matched << '/' << positive
                  << " positive owner matches, " << checks << " checks\n";
    } catch (const std::exception &error) {
        std::cerr << "line " << lineNumber << ": " << error.what() << '\n'; return 1;
    }
    return 0;
}
