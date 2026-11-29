#pragma once

#include <array>
#include <string>
#include <vector>

#include "engine/core/engine_types.h"
#include "format/archive/archive_node_reference.h"
#include "format/static_solid/static_solid_archive_id.h"

struct StaticSolidArchiveControlNodeKey {
    StaticSolidArchiveId payload = StaticSolidArchiveId::Invalid();
    ArchiveNodeReference node = ArchiveNodeReference::Invalid();

    bool Matches(const StaticSolidArchiveControlNodeKey &other) const {
        return payload.Matches(other.payload) && node.Matches(other.node);
    }
};

struct StaticSolidArchiveFontGlyph {
    u32 character = 0u;
    std::array<float, 4> textureRect{};
    std::array<std::int16_t, 5> metrics{};
    u32 page = 0u;
};

struct StaticSolidArchiveFontKerning {
    u32 pair = 0u;
    std::int16_t adjustment = 0;
};

struct StaticSolidArchiveControlNode {
    StaticSolidArchiveControlNodeKey key;
    StaticSolidArchiveControlNodeKey style;
    u32 classId = 0u;
    std::string id;
    std::string rangeStyleId;
    std::vector<std::string> genericCardValues;
    ArchiveNodeReference bitmapApplyBitmap = ArchiveNodeReference::Invalid();
    std::array<float, 6> bitmapApplyTransform{};
    bool hasBitmapApplyTransform = false;
    std::string text;
    std::string secondaryText;
    std::string iconId;
    std::string styleId;
    u32 flags = 0u;
    u32 quadMode = 0u;
    u32 quadBlend = 0u;
    std::array<float, 2> size{};
    std::array<float, 6> bounds{};
    ArchiveNodeReference styleFont = ArchiveNodeReference::Invalid();
    ArchiveNodeReference styleSheetDefaultStyle = ArchiveNodeReference::Invalid();
    ArchiveNodeReference styleSheetBuffer = ArchiveNodeReference::Invalid();
    std::array<float, 2> styleTextScale{};
    std::array<u32, 3> styleTextMode{};
    std::array<std::array<float, 4>, 3> styleTextColor{};
    std::array<std::string, 3> styleTextCharacters{};
    u32 fontBase = 0u;
    std::int32_t fontAscent = 0;
    std::array<float, 4> fontAlignmentRect{};
    std::vector<StaticSolidArchiveFontGlyph> fontGlyphs;
    std::vector<StaticSolidArchiveFontKerning> fontKerning;
    std::vector<ArchiveNodeReference> funcEnumValues;
    std::vector<std::int32_t> funcEnumValueOffsets;
    std::array<u32, 3> funcEnumLayout{};
    std::array<float, 2> funcEnumTextureMin{};
    std::array<float, 2> funcEnumTextureMax{};
    std::array<u32, 6> controlIconStateIndices{};
    std::array<float, 4> controlIconTextureRect{};
    std::array<u32, 4> gameGridPageLayout{};
    std::array<u32, 2> controlLayoutModes{};
    std::array<float, 4> controlLayoutPadding{};
    u32 childCount = 0u;
    u32 verticalAlign = 0u;
    u32 horizontalAlign = 0u;
    u32 entryFormat = 0u;
    u32 entryMaxCharacters = 0u;
    bool hasFlags = false;
    bool hasStyle = false;
    bool hasSize = false;
    bool hasBounds = false;
    bool hasStyleTextSettings = false;
    bool hasFontMetrics = false;
    bool hasFontAlignmentRect = false;
    bool hasFuncEnumLayout = false;
    bool hasControlIconIndex = false;
    bool hasGameGridPageLayout = false;
    bool hasControlLayout = false;
    bool hasAlignment = false;
    bool hasEntryFormat = false;
};

struct StaticSolidArchiveControlChild {
    StaticSolidArchiveControlNodeKey parent;
    StaticSolidArchiveControlNodeKey child;
    std::string instanceId;
    std::array<float, 12> archiveTransform{};
    std::array<float, 12> frameTransform{};
    bool hasArchiveTransform = false;
    bool hasFrameTransform = false;
};

class StaticSolidArchiveControlModel {
public:
    StaticSolidArchiveControlNode *TouchNode(
            StaticSolidArchiveControlNodeKey key,
            u32 classId);
    StaticSolidArchiveControlNode *FindMutable(
            StaticSolidArchiveControlNodeKey key);
    const StaticSolidArchiveControlNode *Find(
            StaticSolidArchiveControlNodeKey key) const;
    const StaticSolidArchiveControlNode *FindById(const char *id) const;
    int AddChild(const StaticSolidArchiveControlChild &child);
    StaticSolidArchiveControlChild *LastChildFor(
            StaticSolidArchiveControlNodeKey parent);
    u32 NodeCount() const;
    u32 ChildCount() const;
    const std::vector<StaticSolidArchiveControlNode> &Nodes() const;
    const std::vector<StaticSolidArchiveControlChild> &Children() const;
    int ResizePrefix(u32 nodeCount, u32 childCount);
    void Clear();

private:
    std::vector<StaticSolidArchiveControlNode> nodes_;
    std::vector<StaticSolidArchiveControlChild> children_;
};
