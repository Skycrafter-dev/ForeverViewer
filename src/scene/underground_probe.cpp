#include "scene/underground_probe.h"

#include "engine/game/game_ctn_block.h"
#include "engine/game/game_ctn_block_info.h"
#include "engine/game/game_ctn_block_unit.h"
#include "engine/game/game_ctn_challenge.h"
#include "engine/game/game_ctn_field_unit.h"
#include "engine/game/game_ctn_utils.h"
#include "engine/scene/replay_scene_placements.h"
#include "engine/scene/static_scene_model.h"
#include "scene/static_render_scene.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <unordered_map>
#include <utility>

namespace sandbox = forevervalidator::experimental;

namespace {

constexpr float kCellSize = 32.0f;
constexpr float kRayLength = 40.0f;

std::int32_t CellOf(float value) {
    return static_cast<std::int32_t>(std::floor(value / kCellSize));
}

// A field coordinate's world point (CGameCtnChallenge 0x5ab460): the unit's
// horizontal centre at the bottom of the level below it.
forevervalidator::Vector3 FieldPoint(const GmNat3 &coord, float squareSize, float squareHeight) {
    const auto unsignedFloat = [](u32 value) { return static_cast<float>(static_cast<double>(value)); };
    const float half = squareSize * 0.5f;
    return {unsignedFloat(coord.x) * squareSize + half, unsignedFloat(coord.y - 1u) * squareHeight,
            unsignedFloat(coord.z) * squareSize + half};
}

// A partly underground block's segment (0x5ad360): across its units' clip
// faces, the face toward a clip underground throughout is the inside end,
// any other the outside end.
bool TransitionSegment(CGameCtnChallenge &challenge, const CGameCtnBlock &block,
                       sandbox::PhysicsSandboxUndergroundZone *zone) {
    const float squareSize = challenge.CollectionSquareSize();
    const float squareHeight = challenge.CollectionSquareHeight();
    bool outside = false;
    bool inside = false;
    for (const auto &unit : block.BlockUnits()) {
        if (unit == nullptr) continue;
        const GmNat3 coord = unit->GetCoord();
        for (u32 direction = 0u; direction < 4u; ++direction) {
            const CGameCtnBlockInfoClip *clip = unit->JunctionAt(static_cast<ECardinalDir>(direction));
            if (clip == nullptr) continue;
            const GmNat3 neighbour = CGameCtnUtils::GetNeighbourCoord(coord, static_cast<ECardinalDir>(direction));
            const forevervalidator::Vector3 a = FieldPoint(coord, squareSize, squareHeight);
            const forevervalidator::Vector3 b = FieldPoint(neighbour, squareSize, squareHeight);
            const forevervalidator::Vector3 face{(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f};
            // (The clip's unit family follows the neighbour cell: ground
            // unless it is a field unit off the ground.)
            const CGameCtnFieldUnit *field = challenge.GetFieldUnit(neighbour);
            const int clipGround = field == nullptr || field->Terrain() == ETerrain::Ground ? 1 : 0;
            if (clip->IsAllUnderground(clipGround)) {
                zone->inside = face;
                inside = true;
            } else {
                zone->outside = face;
                outside = true;
            }
        }
    }
    zone->transition = outside && inside;
    return zone->transition;
}

}  // namespace

sandbox::PhysicsSandboxUndergroundProbe BuildUndergroundProbe(
        CGameCtnChallenge &challenge,
        const ReplaySceneBlockPlacements &placements,
        const StaticSceneModelCollection &models) {
    sandbox::PhysicsSandboxUndergroundProbe probe;
    std::unordered_map<const CGameCtnBlock *, std::int32_t> blockZones;
    std::set<std::pair<std::int32_t, std::int32_t>> columns;
    const float squareSize = challenge.CollectionSquareSize();
    const float squareHeight = challenge.CollectionSquareHeight();
    const bool diagnostics = std::getenv("FOREVERVIEWER_TRACE_UNDERGROUND") != nullptr;
    for (const auto &owned : challenge.Blocks()) {
        const CGameCtnBlock *block = owned.get();
        if (block == nullptr || block->BlockInfoRef() == nullptr) continue;
        CGameCtnBlockInfo *info = block->BlockInfoRef();
        const int ground = block->UsesGroundMobilSize() ? 1 : 0;
        if (!info->IsPartUnderground(ground)) continue;
        sandbox::PhysicsSandboxUndergroundZone zone;
        if (!TransitionSegment(challenge, *block, &zone) && !info->IsAllUnderground(ground)) continue;
        blockZones.emplace(block, static_cast<std::int32_t>(probe.zones.size()));
        if (diagnostics) {
            const GmNat3 &coord = block->BaseCoord();
            std::fprintf(stderr, "underground zone %zu block=%s coord=%u,%u,%u transition=%d outside=%g,%g,%g inside=%g,%g,%g\n",
                         probe.zones.size(), block->Identifier().id.GetString() ? block->Identifier().id.GetString() : "",
                         coord.x, coord.y, coord.z, zone.transition ? 1 : 0, zone.outside.x, zone.outside.y,
                         zone.outside.z, zone.inside.x, zone.inside.y, zone.inside.z);
        }
        probe.zones.push_back(zone);
        for (const auto &unit : block->BlockUnits()) {
            if (unit == nullptr) continue;
            const forevervalidator::Vector3 point = FieldPoint(unit->GetCoord(), squareSize, squareHeight);
            const float half = squareSize * 0.5f;
            for (std::int32_t x = CellOf(point.x - half); x <= CellOf(point.x + half - 0.001f); ++x)
                for (std::int32_t z = CellOf(point.z - half); z <= CellOf(point.z + half - 0.001f); ++z)
                    columns.emplace(x, z);
        }
    }
    if (probe.zones.empty()) return probe;
    std::unordered_map<std::uint64_t, const CGameCtnBlock *> ordinalBlocks;
    const auto addPlacements = [&](const std::vector<ReplaySceneBlockPlacement> &list) {
        for (const ReplaySceneBlockPlacement &placement : list)
            ordinalBlocks.emplace(placement.InstallationOrdinal(), &placement.Block());
    };
    addPlacements(placements.Placements());
    addPlacements(placements.CollisionPlacements());
    addPlacements(placements.DedicatedCollisionPlacements());
    std::vector<ReplayStaticCollisionTriangle> triangles;
    for (const StaticSceneModel &model : models.Models()) {
        if (model.Purpose() == StaticScenePurpose::DedicatedInitialCollision ||
            model.Purpose() == StaticScenePurpose::CheckpointTrigger)
            continue;
        triangles.clear();
        AppendModelCollisionTriangles(model, triangles);
        if (triangles.empty()) continue;
        std::int32_t zone = -1;
        if (const auto &ordinal = model.Provenance().placementIdentity) {
            const auto block = ordinalBlocks.find(*ordinal);
            if (block != ordinalBlocks.end()) {
                const auto found = blockZones.find(block->second);
                if (found != blockZones.end()) zone = found->second;
            }
        }
        for (const ReplayStaticCollisionTriangle &triangle : triangles) {
            const float lowX = std::min({triangle.a.x, triangle.b.x, triangle.c.x});
            const float highX = std::max({triangle.a.x, triangle.b.x, triangle.c.x});
            const float lowZ = std::min({triangle.a.z, triangle.b.z, triangle.c.z});
            const float highZ = std::max({triangle.a.z, triangle.b.z, triangle.c.z});
            bool reached = false;
            for (std::int32_t x = CellOf(lowX); x <= CellOf(highX) && !reached; ++x)
                for (std::int32_t z = CellOf(lowZ); z <= CellOf(highZ) && !reached; ++z)
                    reached = columns.count({x, z}) != 0u;
            if (!reached) continue;
            probe.triangles.push_back({{triangle.a.x, triangle.a.y, triangle.a.z},
                                       {triangle.b.x, triangle.b.y, triangle.b.z},
                                       {triangle.c.x, triangle.c.y, triangle.c.z}, zone});
        }
    }
    if (diagnostics)
        std::fprintf(stderr, "underground probe zones=%zu triangles=%zu columns=%zu\n", probe.zones.size(),
                     probe.triangles.size(), columns.size());
    return probe;
}

UndergroundProbeQuery::UndergroundProbeQuery(const sandbox::PhysicsSandboxUndergroundProbe &probe)
    : probe_(&probe) {
    for (std::uint32_t index = 0; index < probe.triangles.size(); ++index) {
        const auto &triangle = probe.triangles[index];
        const float lowX = std::min({triangle.a.x, triangle.b.x, triangle.c.x});
        const float highX = std::max({triangle.a.x, triangle.b.x, triangle.c.x});
        const float lowZ = std::min({triangle.a.z, triangle.b.z, triangle.c.z});
        const float highZ = std::max({triangle.a.z, triangle.b.z, triangle.c.z});
        for (std::int32_t x = CellOf(lowX); x <= CellOf(highX); ++x)
            for (std::int32_t z = CellOf(lowZ); z <= CellOf(highZ); ++z) cells_[CellKey(x, z)].push_back(index);
    }
}

bool UndergroundProbeQuery::Cast(float x, float z, float bottom, float top, bool down, Hit *hit) const {
    const auto cell = cells_.find(CellKey(CellOf(x), CellOf(z)));
    if (cell == cells_.end()) return false;
    bool found = false;
    float best = 0.0f;
    for (const std::uint32_t index : cell->second) {
        const auto &triangle = probe_->triangles[index];
        // The vertical through (x, z) in the triangle's horizontal
        // projection (either winding).
        const float e1x = triangle.b.x - triangle.a.x, e1z = triangle.b.z - triangle.a.z;
        const float e2x = triangle.c.x - triangle.a.x, e2z = triangle.c.z - triangle.a.z;
        const float determinant = e1x * e2z - e1z * e2x;
        if (std::fabs(determinant) < 1e-12f) continue;
        const float px = x - triangle.a.x, pz = z - triangle.a.z;
        const float u = (px * e2z - pz * e2x) / determinant;
        const float v = (e1x * pz - e1z * px) / determinant;
        if (u < 0.0f || v < 0.0f || u + v > 1.0f) continue;
        const float y = triangle.a.y + u * (triangle.b.y - triangle.a.y) + v * (triangle.c.y - triangle.a.y);
        if (y < bottom || y > top) continue;
        const float distance = down ? top - y : y - bottom;
        if (found && distance >= best) continue;
        found = true;
        best = distance;
        hit->zone = triangle.zone;
        hit->point = {x, y, z};
    }
    return found;
}

UndergroundSample UndergroundProbeQuery::Classify(const Hit &hit) const {
    if (hit.zone < 0) return {};
    const auto &zone = probe_->zones[static_cast<std::size_t>(hit.zone)];
    if (!zone.transition) return {true, 1.0f};
    const float dx = zone.inside.x - zone.outside.x, dy = zone.inside.y - zone.outside.y,
                dz = zone.inside.z - zone.outside.z;
    const float length = dx * dx + dy * dy + dz * dz;
    const float along = (hit.point.x - zone.outside.x) * dx + (hit.point.y - zone.outside.y) * dy +
                        (hit.point.z - zone.outside.z) * dz;
    return {true, std::clamp(length > 0.0f ? along / length : 0.0f, 0.0f, 1.0f)};
}

UndergroundSample UndergroundProbeQuery::Sample(const forevervalidator::Vector3 &position) const {
    if (Empty()) return {};
    Hit below;
    if (!Cast(position.x, position.z, position.y + 1.0f - kRayLength, position.y + 1.0f, true, &below)) return {};
    const UndergroundSample ground = Classify(below);
    if (!ground.underground) return {};
    // Without an underground ceiling the car is above ground, with the
    // blend found below it.
    Hit above;
    if (!Cast(position.x, position.z, position.y, position.y + kRayLength, false, &above)) return {false, ground.blend};
    const UndergroundSample ceiling = Classify(above);
    return ceiling.underground ? ceiling : UndergroundSample{false, ground.blend};
}
