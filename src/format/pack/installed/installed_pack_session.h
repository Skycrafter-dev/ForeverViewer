#ifndef TMNF_INSTALLED_PACK_SESSION_H
#define TMNF_INSTALLED_PACK_SESSION_H

#include <map>
#include <memory>
#include <string>

#include <foreverviewer/assets.h>

#include "format/pack/installed/plug_file_pack.h"

// Opening an installed pack reads and decrypts its whole file (90 MB for
// Stadium), while a scene upload reads a few dozen files from the same
// packs. While a session is alive on a thread, OpenInstalledPack on that
// thread opens each pack once and shares it. Sessions nest; the outermost
// one owns the packs and releases them when it ends.
class InstalledPackSession {
public:
    InstalledPackSession();
    ~InstalledPackSession();
    InstalledPackSession(const InstalledPackSession &) = delete;
    InstalledPackSession &operator=(const InstalledPackSession &) = delete;

private:
    friend std::shared_ptr<const CPlugFilePack> OpenInstalledPack(
            const foreverviewer::assets::Provider &, const std::string &,
            const std::string &);

    InstalledPackSession *outer_ = nullptr;
    std::map<std::string, std::shared_ptr<const CPlugFilePack>> packs_;
};

// Opens the packs' <fileStem>.pak with packlist.dat's key for packName.
// Returns nullptr when the pack cannot be read or opened.
std::shared_ptr<const CPlugFilePack> OpenInstalledPack(
        const foreverviewer::assets::Provider &packs,
        const std::string &fileStem, const std::string &packName);

#endif
