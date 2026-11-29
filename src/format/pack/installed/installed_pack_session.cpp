#include "format/pack/installed/installed_pack_session.h"

#include <cstdio>
#include <vector>

#include "format/pack/installed/installed_pack_key_catalog.h"

namespace {

thread_local InstalledPackSession *activeSession = nullptr;

}  // namespace

InstalledPackSession::InstalledPackSession() : outer_(activeSession) {
    if (outer_ == nullptr) activeSession = this;
}

InstalledPackSession::~InstalledPackSession() {
    if (activeSession == this) activeSession = outer_;
}

std::shared_ptr<const CPlugFilePack> OpenInstalledPack(
        const foreverviewer::assets::Provider &packs,
        const std::string &fileStem, const std::string &packName) {
    using foreverviewer::assets::Area;
    char provider[2u + 2u * sizeof(void *) + 1u];
    std::snprintf(provider, sizeof provider, "%p",
                  static_cast<const void *>(&packs));
    const std::string key = std::string(provider) + '\n' + fileStem + '\n' +
            packName;
    if (activeSession != nullptr) {
        const auto found = activeSession->packs_.find(key);
        if (found != activeSession->packs_.end()) return found->second;
    }
    std::vector<unsigned char> packList;
    std::vector<unsigned char> bytes;
    InstalledPackKeyCatalog keys;
    auto pack = std::make_shared<CPlugFilePack>();
    if (!packs.Read(Area::Packs, "packlist.dat", &packList) ||
        !packs.Read(Area::Packs, fileStem + ".pak", &bytes) ||
        !keys.LoadFromMemory(packList.data(), packList.size(),
                             "TmForever") ||
        !pack->OpenFromMemory(bytes.data(), bytes.size(), keys,
                              packName.c_str())) {
        return nullptr;
    }
    if (activeSession != nullptr) activeSession->packs_.emplace(key, pack);
    return pack;
}
