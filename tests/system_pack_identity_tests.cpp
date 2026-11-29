#include "engine/resources/system_pack_manager.h"

#include <iostream>

namespace {

bool Check(bool value, const char *message) {
    if (!value) std::cerr << message << '\n';
    return value;
}

}  // namespace

int main() {
    const SNat128 nullChecksum{};
    const SNat128 checksum{{2u, 0u, 0u, 0u}};
    const SNat128 special{{1u, 0u, 0u, 0u}};
    const CFastStringInt name(L"Skins\\Any\\Advertisement\\Proof.zip");
    const CFastStringInt folded(L"skins\\any\\advertisement\\PROOF.ZIP");
    const CFastStringInt other(L"Skins\\Any\\Advertisement\\Other.zip");
    CSystemFidFile installed, cached;
    bool okay = true;
    {
        CSystemPackManager manager;
        okay &= Check(!manager.IsDirty(), "new manager is dirty");
        auto *first = manager.AddPackDesc(nullChecksum, name, nullptr, nullptr, 0);
        okay &= Check(manager.IsDirty(), "new descriptor did not mark the manager dirty");
        okay &= Check(manager.AddPackDesc(nullChecksum, folded, &cached, nullptr, 1) == first,
                      "null checksum reuse did not preserve first case-insensitive name identity");
        okay &= Check(!first->HasSourceFid(), "reuse changed the original source FID");
        auto *second = manager.AddPackDesc(nullChecksum, name, &cached, nullptr, 0);
        okay &= Check(second != first && second->ReferencesFid(&cached),
                      "disabled null-checksum reuse did not create a descriptor");
        okay &= Check(manager.AddPackDesc(nullChecksum, name, nullptr, nullptr, 1) == first,
                      "null checksum reuse selected a later duplicate");
        okay &= Check(manager.AddPackDesc(nullChecksum, other, nullptr, nullptr, 1) != first,
                      "different null-checksum names were aliased");
    }
    {
        CSystemPackManager manager;
        auto *first = manager.AddPackDesc(checksum, name, &installed, nullptr, 0);
        okay &= Check(manager.AddPackDesc(checksum, other, &installed, nullptr, 0) == first,
                      "checksum/FID reuse incorrectly depended on name or the reuse flag");
        auto *second = manager.AddPackDesc(checksum, name, &cached, nullptr, 1);
        auto *third = manager.AddPackDesc(checksum, name, &cached, nullptr, 1);
        okay &= Check(first != second && second != third && first != third,
                      "lookup searched past the first checksum match to reuse a later source FID");
        okay &= Check(second->ReferencesFid(&cached) && third->ReferencesFid(&cached),
                      "new checksum descriptors lost their source FID");
        auto *empty = manager.AddPackDesc(special, name, nullptr, nullptr, 0);
        okay &= Check(manager.AddPackDesc(special, other, nullptr, nullptr, 1) == empty,
                      "special checksum did not use ordinary checksum/FID identity");
    }
    {
        CSystemPackManager manager;
        const CFastStringInt unnormalized(L"Skins//Unused/../Any/Advertisement/Proof.zip");
        auto *first = manager.AddPackDesc(nullChecksum, unnormalized, nullptr, nullptr, 0);
        okay &= Check(manager.AddPackDesc(nullChecksum, name, nullptr, nullptr, 1) == first,
                      "constructor did not normalize the stored pack name");
        okay &= Check(manager.AddPackDesc(nullChecksum, unnormalized, nullptr, nullptr, 1) != first,
                      "lookup normalized the query before comparing instead of only at construction");
    }
    {
        CSystemPackManager manager;
        auto *known = manager.AddPackDesc(checksum, name, nullptr, nullptr, 0);
        auto *unknown = manager.AddPackDesc(nullChecksum, name, nullptr, nullptr, 1);
        okay &= Check(known != unknown, "null checksum reuse selected a known checksum");
    }
    {
        CSystemFidsFolder cache, child, data;
        cache.AddTree(&child);
        CSystemFidFile cacheFile, childFile, dataFile, otherDataFile;
        cache.AddLeave(&cacheFile);
        child.AddLeave(&childFile);
        data.AddLeave(&dataFile);
        data.AddLeave(&otherDataFile);
        CSystemPackManager manager;
        manager.SetCacheDir(&cache);
        auto *unresolved = manager.AddPackDesc(checksum, name, nullptr, nullptr, 0);
        okay &= Check(manager.FindPackDesc(checksum) == unresolved,
                      "checksum lookup lost its unresolved fallback");
        auto *firstCached = manager.AddPackDesc(checksum, name, &childFile, nullptr, 0);
        okay &= Check(manager.FindOrAddPackDesc(checksum, folded) == firstCached,
                      "a cached descendant did not replace the unresolved fallback");
        manager.AddPackDesc(checksum, name, &cacheFile, nullptr, 0);
        okay &= Check(manager.FindPackDesc(checksum, name) == firstCached,
                      "checksum lookup did not preserve the first cached match");
        auto *firstInstalled = manager.AddPackDesc(checksum, name, &dataFile, nullptr, 0);
        manager.AddPackDesc(checksum, name, &otherDataFile, nullptr, 0);
        okay &= Check(manager.FindOrAddPackDesc(checksum, name) == firstInstalled,
                      "checksum lookup did not prefer the first resolved non-cache match");
        okay &= Check(manager.FindPackDesc(checksum, CFastStringInt{}) == firstInstalled,
                      "empty checksum-lookup name was not a wildcard");
        okay &= Check(manager.FindPackDesc(nullChecksum) == nullptr &&
                      manager.FindPackDesc(nullChecksum, name) == nullptr,
                      "checksum lookup accepted a null checksum");
    }
    {
        CSystemFidsFolder cache, data;
        CSystemFidFile cacheFile, dataFile;
        cache.AddLeave(&cacheFile);
        data.AddLeave(&dataFile);
        CSystemPackManager manager;
        manager.SetCacheDir(&cache);
        manager.AddPackDesc(checksum, other, &dataFile, nullptr, 0);
        auto *matching = manager.AddPackDesc(checksum, name, &cacheFile, nullptr, 0);
        okay &= Check(manager.FindOrAddPackDesc(checksum, folded) == matching,
                      "source priority ran before filtering the descriptor name");
        okay &= Check(manager.FindPackDesc(checksum, CFastStringInt(L"Skins\\Any\\Advertisement\\Proof.zipx")) == nullptr,
                      "checksum lookup accepted a partial name match");
        okay &= Check(manager.FindPackDesc(checksum, CFastStringInt(L"Skins/Any/Advertisement/Proof.zip")) == nullptr,
                      "checksum lookup normalized the query name");
        for (unsigned word = 0; word < checksum.words.size(); ++word) {
            auto different = checksum;
            ++different.words[word];
            okay &= Check(manager.FindPackDesc(different, name) == nullptr,
                          "checksum lookup ignored a checksum word");
        }
        auto *created = manager.FindOrAddPackDesc(special, name);
        okay &= Check(created->IsChecksumSpecial() && !created->HasSourceFid(),
                      "missing checksum lookup did not create an unresolved descriptor");
    }
    {
        CSystemPackManager manager;
        auto *first = manager.AddPackDesc(checksum, other, nullptr, nullptr, 0);
        okay &= Check(manager.FindPackDesc(checksum, name) == nullptr,
                      "named lookup matched a differently named unresolved descriptor");
        okay &= Check(manager.FindOrAddPackDesc(checksum, name) == first,
                      "failed lookup bypassed the native AddPackDesc first-checksum reuse rule");
    }
    return okay ? 0 : 1;
}
