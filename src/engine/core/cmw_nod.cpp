#include "engine/core/cmw_nod.h"
#include <algorithm>
#include <stdexcept>
#include "engine/resources/system_fid.h"

// 00923e40 initializes a new identity; it does not copy FID, references,
// dependency bookkeeping or subscriptions from the source node.
CMwNod::CMwNod(const CMwNod &) : CMwNod() {
}

CMwNod::~CMwNod(void) {
    if (fid != nullptr) {
        fid->DetachNod(this);
    }
    DependantSendMwIsKilled();
}

void CMwNod::OnNodLoaded(void) {
}

void CMwNod::ApplyFidParameters(
        const CSystemFidParameters *,
        CSystemFidParameters *,
        CFastBuffer<SManuallyLoadedFid> &) {
}

unsigned long CMwNod::MwAddRef(void) {
    refCount++;
    return refCount;
}

void CMwNod::MwReceiveMessage(u32 *, CMwNod *, u32 *) {
}

void CMwNod::MwAddReceiver(CMwNod *receiver) {
    if (receiver == nullptr) {
        throw std::invalid_argument("Null message receiver");
    }
    if (receiverCount == receiverSlots.size()) {
        receiverSlots.push_back(receiver);
    } else {
        receiverSlots[receiverCount] = receiver;
    }
    ++receiverCount;
}

void CMwNod::MwSubReceiver(CMwNod *receiver) {
    const auto end = receiverSlots.begin() + receiverCount;
    const auto found = std::find(receiverSlots.begin(), end, receiver);
    if (found == end) return;
    *found = receiverSlots[--receiverCount];
    if (receiverCount == 0u) receiverSlots.clear();
}

void CMwNod::MwSendMessage(u32 message, u32 *data) {
    // 009248c0 snapshots the count, not the pointers. ReplaceByLastAt leaves
    // the retired tail readable until the buffer is freed or overwritten.
    const auto count = receiverCount;
    for (std::size_t i = 0; i < count; ++i) {
        if (i >= receiverSlots.size()) {
            throw std::logic_error("Receiver buffer invalidated during message dispatch");
        }
        receiverSlots[i]->MwReceiveMessage(&message, this, data);
    }
}

unsigned long CMwNod::MwForceRef(unsigned long forcedRefCount) {
    const unsigned long previousRefCount = refCount;
    refCount = forcedRefCount;
    return previousRefCount;
}

unsigned long CMwNod::MwRelease(void) {
    if (refCount == 0u) {
        return 0u;
    }

    const unsigned long newRefCount = --refCount;
    if (newRefCount != 0u) {
        return newRefCount;
    }

    if (!dependants.empty()) {
        // 00924910 re-reads the count after each virtual callback. Removing a
        // dependant swaps the last entry into its slot; the last callback may
        // delete this node, so do not access it again in the count-one case.
        std::size_t count = dependants.size(), index = 0u;
        while (index < count) {
            dependants[index]->MwIsUnreferenced(this);
            if (count == 1u) return 0u;
            const auto remaining = dependants.size();
            if (remaining == count) ++index;
            else count = remaining;
        }
        return 0u;
    }

    delete this;
    return 0u;
}

void CMwNod::MwAddDependant(CMwNod *dependant) const {
    if (dependant != nullptr) {
        dependants.push_back(dependant);
    }
}

void CMwNod::MwSubDependant(CMwNod *dependant) const {
    const auto found = std::find(dependants.begin(), dependants.end(), dependant);
    if (found != dependants.end()) {
        *found = dependants.back();
        dependants.pop_back();
    }
}

void CMwNod::MwSubDependantSafe(CMwNod *dependant) const {
    MwSubDependant(dependant);
}

void CMwNod::MwFinalSubDependant(CMwNod *dependant) const {
    MwSubDependant(dependant);
    if (refCount == 0u && dependants.empty()) delete this;
}

void CMwNod::MwIsUnreferenced(CMwNod *releasedNod) {
    if (releasedNod != nullptr) releasedNod->MwFinalSubDependant(this);
}

void CMwNod::DependantSendMwIsKilled(void) {
    while (!dependants.empty()) {
        std::vector<CMwNod *> currentDependants;
        currentDependants.swap(dependants);
        for (CMwNod *dependant : currentDependants) {
            if (dependant != nullptr) {
                dependant->MwIsKilled(this);
            }
        }
    }
}

void CMwNod::SetIdName(const char *idName) {
    (void)idName;
}

void CMwNod::MwIsKilled(CMwNod *killedNod) {
    (void)killedNod;
}
