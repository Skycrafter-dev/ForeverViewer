#pragma once

#include <utility>
#include <vector>

#include "engine/core/engine_types.h"
#include "engine/core/cfast_buffer.h"
struct CSystemFid;
struct CSystemFidParameters;
struct CMwNod;

struct CMwNod {
    struct SManuallyLoadedFid {
        CSystemFid *fid = nullptr;
        u32 skipChild = 0u;
    };

    CMwNod(void) = default;
    CMwNod(const CMwNod &);
    virtual ~CMwNod(void);
    virtual void SetIdName(const char *idName);
    virtual void MwIsKilled(CMwNod *killedNod);
    virtual void MwIsUnreferenced(CMwNod *releasedNod);
    virtual void MwReceiveMessage(u32 *message, CMwNod *sender, u32 *data);
    virtual void OnNodLoaded(void);
    virtual void ApplyFidParameters(
            const CSystemFidParameters *currentParameters,
            CSystemFidParameters *collectedParameters,
            CFastBuffer<SManuallyLoadedFid> &manuallyLoadedFids);

    unsigned long MwAddRef(void);
    unsigned long MwForceRef(unsigned long forcedRefCount);
    unsigned long MwRelease(void);
    void MwAddReceiver(CMwNod *receiver);
    void MwSubReceiver(CMwNod *receiver);
    void MwSendMessage(u32 message, u32 *data = nullptr);
    void DependantSendMwIsKilled(void);
    void MwAddDependant(CMwNod *dependant) const;
    void MwSubDependant(CMwNod *dependant) const;
    void MwSubDependantSafe(CMwNod *dependant) const;
    void MwFinalSubDependant(CMwNod *dependant) const;

    CSystemFid *fid = nullptr;

private:
    friend struct CSystemFids;

    u32 refCount = 0u;
    unsigned long fidsTravelInfo = 0ul;
    mutable std::vector<CMwNod *> dependants;
    std::vector<CMwNod *> receiverSlots;
    std::size_t receiverCount = 0u;
};

template <typename T>
class CMwNodRef {
public:
    CMwNodRef() = default;
    explicit CMwNodRef(T *nod) { MwSetNod(nod); }
    CMwNodRef(const CMwNodRef &other) { MwSetNod(other.nod_); }
    CMwNodRef(CMwNodRef &&other) noexcept : nod_(other.nod_) {
        other.nod_ = nullptr;
    }
    ~CMwNodRef() { MwSetNod(nullptr); }

    CMwNodRef &operator=(const CMwNodRef &other) {
        if (this != &other) {
            MwSetNod(other.nod_);
        }
        return *this;
    }

    CMwNodRef &operator=(CMwNodRef &&other) noexcept {
        if (this != &other) {
            MwSetNod(nullptr);
            nod_ = other.nod_;
            other.nod_ = nullptr;
        }
        return *this;
    }

    CMwNodRef &operator=(T *nod) {
        MwSetNod(nod);
        return *this;
    }

    void MwSetNod(T *nod) {
        if (nod == nod_) {
            return;
        }
        if (nod != nullptr) {
            nod->MwAddRef();
        }
        T *old = nod_;
        if (old != nullptr) {
            old->MwRelease();
        }
        nod_ = nod;
    }

    T *Get(void) const { return nod_; }
    T *operator->(void) const { return nod_; }
    T &operator*(void) const { return *nod_; }
    operator T *(void) const { return nod_; }
    explicit operator bool(void) const { return nod_ != nullptr; }

private:
    T *nod_ = nullptr;
};

template <typename T, typename... Args>
CMwNodRef<T> MakeMwNod(Args &&...args) {
    return CMwNodRef<T>(new T(std::forward<Args>(args)...));
}
