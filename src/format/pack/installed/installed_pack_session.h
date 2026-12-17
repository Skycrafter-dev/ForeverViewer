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

// An installed pack file's bytes (tens of MB, read by the physics loader,
// the scene upload and mood lookups): while anyone holds them, every reader
// of the same provider's file gets the same bytes. Null when unreadable.
// The pack files read and still held (diagnostics).
std::string LiveInstalledPackFiles();

// A pack file's bytes: the file mapped from the disk when it is one (the
// pages are the system's to drop and read again), else read into memory.
class SharedPackBytes {
public:
    SharedPackBytes(const unsigned char *data, std::size_t size, std::shared_ptr<const void> owner)
        : data_(data), size_(size), owner_(std::move(owner)) {}
    const unsigned char *data() const { return data_; }
    std::size_t size() const { return size_; }

private:
    const unsigned char *data_ = nullptr;
    std::size_t size_ = 0u;
    std::shared_ptr<const void> owner_;  // the mapping or the bytes
};

std::shared_ptr<const SharedPackBytes> SharedInstalledPackFile(
        const foreverviewer::assets::Provider &packs,
        const std::string &fileName);

// Opens the packs' <fileStem>.pak with packlist.dat's key for packName.
// Returns nullptr when the pack cannot be read or opened.
std::shared_ptr<const CPlugFilePack> OpenInstalledPack(
        const foreverviewer::assets::Provider &packs,
        const std::string &fileStem, const std::string &packName);

#endif
