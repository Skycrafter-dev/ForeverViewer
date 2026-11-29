#include "simulation/runtime/replay_media_presentation.h"

#include <iostream>
#include <limits>

namespace {

bool Check(bool okay, const char *message) {
    if (!okay) std::cerr << message << '\n';
    return okay;
}

ReplayChallengeMedia Fixture() {
    ReplayChallengeMedia media;
    media.status = ReplayMediaArchiveStatus::Decoded;
    media.inGameGroup = 10u;
    auto &group = media.nodes[10u];
    group.classId = 0x0307a000u; group.children = {1u, 2u, ReplayMediaNullNode};
    group.triggers.resize(3u);
    for (std::uint32_t i = 0u; i < 3u; ++i) group.triggers[i].cells.push_back({i, 0u, 0u});
    for (std::uint32_t clip = 1u; clip <= 2u; ++clip) {
        media.nodes[clip].classId = 0x03079000u;
        media.nodes[clip].children = {clip + 2u};
        media.nodes[clip + 2u].classId = 0x03078000u;
        media.nodes[clip + 2u].children = {clip + 4u};
        auto &block = media.nodes[clip + 4u];
        block.classId = 0x0304c000u;
        CGameCtnMediaTriangles triangle;
        triangle.times = {0.0f, 1.0f}; triangle.keyCount = 2u; triangle.vertexCount = 3u;
        triangle.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {0, 1, 1}};
        triangle.colors.resize(3u, {1, 0.5f, 0, 1}); triangle.triangles = {{0u, 1u, 2u}};
        block.triangles = triangle;
    }
    return media;
}

} // namespace

int main() {
    bool okay = true;
    const auto material = CGameCtnMediaTriangles::Material();
    okay &= Check(material.ShaderClassId() == 0x09026000u &&
            material.ShaderRequirementFlags() == 0xb003ec00u &&
            material.EffectiveShaderRequirementFlags() == 0xb003ec00u &&
            material.ShaderFlags() == 0u && material.ShaderShadowReceiverGroupMask() == 0u &&
            material.ShaderApplyField() == 0x06000001u && material.ShaderApplyField2() == 0x007f007fu &&
            material.ShaderTextureOperationConstant() == 0x01010101u &&
            material.ShaderTextureApplyCount() == 0u && material.ShaderTextureApplySlotsComplete() &&
            material.ShaderPassesComplete() && material.ShaderPasses().empty() && material.Bitmaps().empty() &&
            material.GenericMaterial() && material.GenericMaterial()->flags == 10u &&
            material.GenericMaterial()->values[10u] == 20.0f,
            "generated material differs from Install constructor/setter chain");
    const auto cell = ReplayMediaTriggerCell({-15.0f, -5.0f, 33.0f}, 16.0f, 4.0f);
    okay &= Check(cell && cell->x == 0u && cell->y == UINT32_MAX && cell->z == 2u,
                  "trigger coordinates rounded down instead of truncating");
    okay &= Check(!ReplayMediaTriggerCell({0, 0, 0}, 0.0f, 4.0f) &&
            !ReplayMediaTriggerCell({std::numeric_limits<float>::infinity(), 0, 0}, 16.0f, 4.0f),
            "invalid cell input did not fail closed");
    okay &= Check(ReplayMediaBlockActive(1.0f, {2.0f, -1.0f}, 1u) &&
            ReplayMediaBlockActive(1.0f, {0.0f, 1.0f}, 0u) &&
            !ReplayMediaBlockActive(1.1f, {0.0f, 1.0f}, 0u), "native lifetime predicate differs");
    auto media = Fixture();
    auto &group = media.nodes.at(10u);
    ReplayMediaTriggerState triggers;
    okay &= Check(triggers.Check(group, {0, 0, 0}, -10, 0) == 1u && triggers.last == 0u &&
            triggers.history == std::vector<std::uint32_t>{0u}, "trigger was not consumed before Start");
    okay &= Check(!triggers.Check(group, {20, 0, 0}, 0, 0) &&
            !triggers.Check(group, {0, 0, 0}, 0, 0), "leaving a trigger incorrectly rearms it");
    group.triggers[1].condition = 2u; group.triggers[1].conditionValue = 1.0f;
    okay &= Check(!triggers.Check(group, {1, 0, 0}, 1000, 0) && triggers.last == 0u,
                  "strict time condition or failed-trigger memory differs");
    okay &= Check(triggers.Check(group, {1, 0, 0}, 1001, 0) == 2u, "eligible time trigger missing");
    triggers.RespawnPlayer();
    okay &= Check(triggers.last == ReplayMediaNullNode && triggers.history.size() == 2u &&
            triggers.Check(group, {0, 0, 0}, 0, 0) == 1u && triggers.history.size() == 2u,
            "respawn cleared history or duplicated its entry");
    okay &= Check(triggers.Check(group, {2, 0, 0}, 0, 0) == ReplayMediaNullNode &&
            triggers.last == 2u && triggers.history.size() == 3u, "failed clip start lost trigger history");
    triggers.ResetPlayer();
    okay &= Check(triggers.last == ReplayMediaNullNode && triggers.history.empty(), "reset retained history");
    group.triggers[0].cells.push_back({1, 0, 0});
    okay &= Check(ReplayMediaFindTrigger(group, {1, 0, 0}) == 0u, "overlapping trigger selected last");

    ReplayMediaTrianglePlayer player(media);
    okay &= Check(player.Start(1u) && player.IsPlaying() && player.Time() == 0 && player.EndTime() == 1 &&
            player.Objects().size() == 1u && player.Objects()[0].visual.visible &&
            player.Objects()[0].visual.vertices[0].position.z == 0, "Create missed its initial block update");
    okay &= Check(!player.UpdateClipTime(0.5f) && player.Time() == 0.5f &&
            player.Objects()[0].visual.vertices[0].position.z == 0, "clock command updated geometry early");
    okay &= Check(player.UpdateTracks() && player.Objects()[0].visual.vertices[0].position.z == 0.5f,
                  "track command did not consume clip time");
    okay &= Check(!player.Start(ReplayMediaNullNode) && player.IsPlaying(), "null Start stopped a running clip");
    okay &= Check(player.UpdateClipTime(0.5f) && !player.IsPlaying() && player.Objects().empty(),
                  "end callback did not destroy before the later track update");
    okay &= Check(player.UpdateTracks() && !player.UpdateClipTime(0.5f), "stopped clip advanced");

    media.nodes[3u].keepPlaying = 7u;
    media.nodes[3u].children = {5u, 6u};
    media.nodes[1u].children = {3u, 4u};
    // Shared block 6 is last of both tracks: the second assignment wins.
    okay &= Check(player.Start(1u) && player.EndTime() == std::numeric_limits<float>::max() &&
            player.Objects().size() == 2u && player.Objects()[1].keepPlaying == 0u,
            "alias duplicated a generated object or retained an earlier KeepPlaying assignment");
    okay &= Check(!player.UpdateClipTime(2.0f) && player.UpdateTracks() &&
            !player.Objects()[0].visual.visible && !player.Objects()[1].visual.visible,
            "non-last or aliased blocks incorrectly kept playing");
    media.nodes[4u].keepPlaying = 1u;
    okay &= Check(player.Start(1u) && !player.UpdateClipTime(2.0f) && player.UpdateTracks() &&
            player.Objects()[1].visual.visible && player.Objects()[1].visual.vertices[0].position.z == 1.0f,
            "KeepPlaying did not hold the final key");
    okay &= Check(player.Start(2u) && player.Objects().size() == 1u && player.Objects()[0].node == 6u,
                  "RACE replacement appended old KeepPlaying tracks");
    media.nodes[4u].children = {77u, 6u};
    okay &= Check(!player.Start(2u) && player.Objects().empty(), "missing non-last block accepted");
    media.status = ReplayMediaArchiveStatus::Unsupported;
    okay &= Check(!player.Start(1u) && !player.IsPlaying(), "unsupported graph started");
    return okay ? 0 : 1;
}
