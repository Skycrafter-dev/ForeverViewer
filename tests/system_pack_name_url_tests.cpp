#include "engine/resources/system_pack_manager.h"
#include "engine/resources/system_file_operations.h"
#include "engine/resources/system_manager_file.h"

#include <iostream>
#include <map>
#include <stdexcept>

namespace {

bool Check(bool value, const char *message) {
    if (!value) std::cerr << message << '\n';
    return value;
}

class FileTimes final : public tmnf::platform::SystemFileOperations {
public:
    FileTimes() : previous(tmnf::platform::GetSystemFileOperations()) {
        tmnf::platform::SetSystemFileOperations(this);
    }
    ~FileTimes() override { tmnf::platform::SetSystemFileOperations(previous); }
    std::unique_ptr<tmnf::platform::SystemFileHandle> CreateHandle() const override {
        return nullptr;
    }
    tmnf::platform::SystemFileMetadata ReadMetadata(const CFastStringInt &) const override {
        return {};
    }
    std::optional<std::uint64_t> ReadWriteTime(const CFastStringInt &name) const override {
        ++reads;
        const auto found = times.find(std::u16string(name.View()));
        return found == times.end() ? std::nullopt : std::optional<std::uint64_t>(found->second);
    }
    void Set(CSystemFidFile &fid, std::uint64_t value) {
        CFastStringInt name;
        fid.GetFullName(name, 0, 0);
        times[std::u16string(name.View())] = value;
    }
    mutable unsigned reads = 0;
    std::map<std::u16string, std::uint64_t> times;
private:
    tmnf::platform::SystemFileOperations *previous;
};

}  // namespace

int main() {
    bool okay = true;
    const CFastStringInt name(L"Skins\\Any\\Advertisement\\Proof.zip");
    const CFastStringInt folded(L"skins\\any\\advertisement\\PROOF.ZIP");
    const SNat128 checksum{{2u, 0u, 0u, 0u}}, special{{1u, 0u, 0u, 0u}};
    FileTimes times;
    {
        CFastString url(" \thttp://example.test/a\r\n\r.zip \n ");
        CSystemPackManager::NormalizeUrl(url);
        okay &= Check(url.View() == "http://example.test/a.zip", "URL trim/remove-CR-LF differs");
        url = CFastString("\vHTTP://example.test/a b\t.zip\f");
        CSystemPackManager::NormalizeUrl(url);
        okay &= Check(url.View() == "\vHTTP://example.test/a b\t.zip\f",
                      "URL normalization changed case or non-trim whitespace");
        url = CFastString(" \t\r\n ");
        CSystemPackManager::NormalizeUrl(url);
        okay &= Check(url.Empty(), "whitespace-only URL did not become empty");
    }
    {
        CSystemPackManager manager;
        auto *fallback = manager.AddPackDesc(checksum, name, nullptr, nullptr, 0);
        auto *matching = manager.AddPackDesc(SNat128{}, name, nullptr, nullptr, 0);
        matching->SetURL(CFastString(" \thttp://example.test/a\r\n.zip \n"));
        okay &= Check(manager.FindPackDescFromNameAndUrl(folded, CFastString("http://example.test/a.zip"), 1) == matching,
                      "exact URL bucket did not override the blank-URL fallback");
        okay &= Check(manager.FindPackDescFromNameAndUrl(name, CFastString("HTTP://example.test/a.zip"), 1) == fallback,
                      "URL comparison was case insensitive");
        okay &= Check(manager.FindPackDesc(name, 0) == nullptr,
                      "resolved-only query accepted an unresolved descriptor");
        okay &= Check(manager.FindOrAddPackDesc(SNat128{}, folded) == fallback,
                      "null-checksum wrapper excluded a known checksum or changed pool order");
        okay &= Check(manager.FindPackDesc(CFastStringInt{}, 1) == nullptr,
                      "empty name became a wildcard for name lookup");
        okay &= Check(manager.FindPackDesc(CFastStringInt(L"Skins/Any/Advertisement/Proof.zip"), 1) == nullptr,
                      "name lookup normalized the query");
        okay &= Check(manager.FindPackDesc(CFastStringInt(L"Skins\\Any\\Advertisement\\Proof.zipx"), 1) == nullptr,
                      "name lookup accepted a prefix");
        auto *preferred = manager.AddPackDesc(special, name, nullptr, nullptr, 0);
        preferred->SetURL(CFastString("http://example.test/foreign.zip"));
        okay &= Check(manager.FindPackDescFromNameAndUrl(name, CFastString("http://example.test/a.zip"), 1) == preferred,
                      "special checksum did not win across URL buckets");
    }
    {
        CSystemFidsFolder cache;
        cache.SetDirName(CFastStringInt(L"Cache\\"));
        CSystemFidFile first, second, shortName;
        first.SetFileName(CFastStringInt(L"first.zip"));
        second.SetFileName(CFastStringInt(L"second.zip"));
        shortName.SetFileName(CFastStringInt(L"PROOF.ZIP"));
        cache.AddLeave(&first);
        cache.AddLeave(&second);
        cache.AddLeave(&shortName);
        times.Set(first, 9u);
        times.Set(second, 10u);
        CSystemPackManager manager;
        manager.SetCacheDir(&cache);
        auto *unresolved = manager.AddPackDesc(SNat128{}, name, nullptr, nullptr, 0);
        okay &= Check(manager.FindPackDesc(name, 1) == unresolved && times.reads == 0,
                      "single-candidate selection read a source timestamp");
        auto *old = manager.AddPackDesc(SNat128{}, name, &first, nullptr, 0);
        auto *newer = manager.AddPackDesc(SNat128{}, name, &second, nullptr, 0);
        okay &= Check(manager.FindPackDesc(name, 1) == newer, "newest file was not selected");
        times.Set(first, 10u);
        okay &= Check(manager.FindPackDesc(name, 1) == old, "timestamp ties did not keep the first source");
        times.Set(first, 0u);
        times.Set(second, 0u);
        okay &= Check(manager.FindPackDesc(name, 1) == unresolved, "zero times replaced the first unresolved candidate");
        okay &= Check(manager.FindPackDesc(name, 0) == old, "resolved-only query retained an unresolved fallback");
        auto *literal = manager.AddPackDesc(SNat128{}, name, &shortName, nullptr, 0);
        times.Set(first, UINT64_MAX);
        okay &= Check(manager.FindPackDesc(name, 1) == literal, "short source filename did not beat the newest file");
        times.times.clear();
        bool rejected = false;
        try { (void)manager.FindPackDesc(name, 1); }
        catch (const std::runtime_error &) { rejected = true; }
        okay &= Check(rejected, "unsupported failed timestamp read silently invented a selection");
        std::uint64_t sentinel = 123u;
        okay &= Check(!CSystemManagerFile::GetTimeWrite(CFastStringInt(L"missing"), sentinel) && sentinel == 123u,
                      "failed timestamp read overwrote its output");
    }
    {
        CSystemFidsFolder user, data, shared, cache, cacheChild, userChild, dataChild, sharedChild;
        user.AddTree(&cache);
        cache.AddTree(&cacheChild);
        user.AddTree(&userChild);
        data.AddTree(&dataChild);
        shared.AddTree(&sharedChild);
        CSystemFidsFolder *folders[] = {&cache, &cacheChild, &userChild, &dataChild, &sharedChild};
        const bool allowed[] = {true, false, false, false, true};
        CSystemFidFile files[5];
        CSystemPackManager manager;
        manager.SetStorageRoots(&user, &data, &shared);
        manager.SetCacheDir(&cache);
        for (unsigned i = 0; i < 5; ++i) {
            folders[i]->AddLeave(&files[i]);
            auto *descriptor = manager.AddPackDesc(SNat128{}, name, &files[i], nullptr, 0);
            okay &= Check(static_cast<bool>(descriptor->CanSetURL()) == allowed[i],
                          "URL write guard lost root identity or treated a cache descendant as exact cache");
        }
    }
    return okay ? 0 : 1;
}
