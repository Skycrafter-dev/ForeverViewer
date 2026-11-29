#include "format/static_solid/static_solid_archive_control_model.h"

#include <new>

StaticSolidArchiveControlNode *StaticSolidArchiveControlModel::TouchNode(
        StaticSolidArchiveControlNodeKey key,
        u32 classId) {
    if (!key.payload.IsValid() || !key.node.IsValid()) return nullptr;
    if (StaticSolidArchiveControlNode *node = FindMutable(key)) {
        if (node->classId == 0u) node->classId = classId;
        return node;
    }
    try {
        nodes_.push_back({});
    } catch (const std::bad_alloc &) {
        return nullptr;
    }
    StaticSolidArchiveControlNode &node = nodes_.back();
    node.key = key;
    node.classId = classId;
    return &node;
}

StaticSolidArchiveControlNode *StaticSolidArchiveControlModel::FindMutable(
        StaticSolidArchiveControlNodeKey key) {
    for (StaticSolidArchiveControlNode &node : nodes_) {
        if (node.key.Matches(key)) return &node;
    }
    return nullptr;
}

const StaticSolidArchiveControlNode *StaticSolidArchiveControlModel::Find(
        StaticSolidArchiveControlNodeKey key) const {
    for (const StaticSolidArchiveControlNode &node : nodes_) {
        if (node.key.Matches(key)) return &node;
    }
    return nullptr;
}

const StaticSolidArchiveControlNode *StaticSolidArchiveControlModel::FindById(
        const char *id) const {
    if (id == nullptr) return nullptr;
    for (const StaticSolidArchiveControlNode &node : nodes_) {
        if (node.id == id) return &node;
    }
    return nullptr;
}

int StaticSolidArchiveControlModel::AddChild(
        const StaticSolidArchiveControlChild &child) {
    try {
        children_.push_back(child);
    } catch (const std::bad_alloc &) {
        return 0;
    }
    return 1;
}

StaticSolidArchiveControlChild *StaticSolidArchiveControlModel::LastChildFor(
        StaticSolidArchiveControlNodeKey parent) {
    for (StaticSolidArchiveControlChild &child : children_) {
        if (child.parent.Matches(parent) && !child.hasFrameTransform) {
            return &child;
        }
    }
    return nullptr;
}

u32 StaticSolidArchiveControlModel::NodeCount() const {
    return static_cast<u32>(nodes_.size());
}

u32 StaticSolidArchiveControlModel::ChildCount() const {
    return static_cast<u32>(children_.size());
}

const std::vector<StaticSolidArchiveControlNode> &
StaticSolidArchiveControlModel::Nodes() const {
    return nodes_;
}

const std::vector<StaticSolidArchiveControlChild> &
StaticSolidArchiveControlModel::Children() const {
    return children_;
}

int StaticSolidArchiveControlModel::ResizePrefix(
        u32 nodeCount,
        u32 childCount) {
    if (nodeCount > nodes_.size() || childCount > children_.size()) return 0;
    nodes_.resize(nodeCount);
    children_.resize(childCount);
    return 1;
}

void StaticSolidArchiveControlModel::Clear() {
    nodes_.clear();
    children_.clear();
}
