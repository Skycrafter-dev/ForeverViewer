#include "engine/physics/dynamics/hms_corpus.h"

#include "engine/physics/dynamics/hms_dyna.h"
#include "engine/physics/dynamics/hms_item.h"
#include "engine/physics/world/hms_zone.h"

CHmsDyna::CHmsDyna(void) = default;

CHmsDyna::~CHmsDyna(void) = default;

CHmsCorpus::CHmsCorpus(void) = default;

CHmsCorpus::~CHmsCorpus(void) {
    DetachFromWorld();
}

void CHmsCorpus::SetItem(CHmsItem *newItem) {
    if (item == newItem) {
        return;
    }
    if (item != nullptr) {
        item->RemoveCorpus(this);
    }
    item = newItem;
    if (item != nullptr) {
        item->AddCorpus(this);
    }
}

void CHmsCorpus::DetachFromWorld(void) {
    if (zone_ != nullptr) {
        zone_->RemoveCorpus(this);
    }
    if (collisionManagerZone != nullptr) {
        collisionManagerZone->RemoveCorpus(this);
    }
    SetItem(nullptr);
}

CHmsZone *CHmsCorpus::OwningZone(void) const {
    return zone_;
}

void CHmsCorpus::BindCollisionManagerRegistration(
        CHmsCollisionManagerSZone &managerZone,
        CHmsCollisionManagerSGroup *managerGroup,
        CHmsCorpusId id) {
    collisionManagerZone = &managerZone;
    collisionManagerGroup = managerGroup;
    collisionManagerId = id;
}

void CHmsCorpus::ClearCollisionManagerRegistration(
        const CHmsCollisionManagerSZone &managerZone) {
    if (collisionManagerZone != &managerZone) {
        return;
    }
    collisionManagerZone = nullptr;
    collisionManagerGroup = nullptr;
    collisionManagerId = {};
}

CHmsCollisionManagerSZone *
CHmsCorpus::RegisteredCollisionManagerZone(void) const {
    return collisionManagerZone;
}

CHmsCollisionManagerSGroup *
CHmsCorpus::RegisteredCollisionManagerGroup(void) const {
    return collisionManagerGroup;
}

void CHmsCorpus::Reset(void) {
    if (dyna != nullptr) {
        dyna->Reset();
    }
}
