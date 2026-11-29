#pragma once

#include <memory>

struct CFastStringInt;
struct CPlugFilePack;
struct CSystemEngine;
struct CSystemFid;
struct CSystemFidFile;
struct CSystemFids;

// The engine and immutable pack must outlive their mounted resource source.
class InstalledPackFidSource {
public:
    InstalledPackFidSource(CSystemEngine &engine, const CPlugFilePack &pack,
                          CSystemFids *location = nullptr);
    ~InstalledPackFidSource();
    InstalledPackFidSource(const InstalledPackFidSource &) = delete;
    InstalledPackFidSource &operator=(const InstalledPackFidSource &) = delete;

    CSystemFidFile *Resolve(const CFastStringInt &logicalName);
    // Source compatibility only; selected pack names are not loaded-node keys.
    bool IsSelectedSource(const CSystemFid *fid, const char *selectedPath) const;
    static CFastStringInt HashFileName(const CFastStringInt &logicalName);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
