#pragma once

#include "forevervalidator/experimental/physics_sandbox.h"
#include "native_shadow_volume.h"

#include <algorithm>
#include <numeric>
#include <vector>

namespace foreverviewer::NativeShadowCasterCache {

using NativeShadowFrame::Box;
using NativeShadowFrame::Pose;
inline constexpr Box Invalid{{0.0f, 0.0f, 0.0f, -1.0f, -1.0f, -1.0f}};

// GmBoxAligned::Union, 008e5610. Each registration stores center/half;
// a min/max reduction rounded only once at the end is not equivalent.
inline void Union(Box &to, const Box &from) {
    if (to[3] < 0.0f) { to = from; return; }
    if (from[3] < 0.0f) return;
    auto low = NativeShadowVolume::Minimum(to);
    auto high = NativeShadowVolume::Maximum(to);
    const auto otherLow = NativeShadowVolume::Minimum(from);
    const auto otherHigh = NativeShadowVolume::Maximum(from);
    for (std::size_t i = 0; i < 3u; ++i) {
        if (low[i] > otherLow[i]) low[i] = otherLow[i];
        if (high[i] < otherHigh[i]) high[i] = otherHigh[i];
    }
    to = NativeShadowFrame::BoxFromBounds(low, high);
}

inline Box Build(const std::vector<forevervalidator::experimental::
                         PhysicsSandboxVpackerRegistration> &history) {
    std::vector<std::size_t> order(history.size());
    std::iota(order.begin(), order.end(), 0u);
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (history[a].added != history[b].added)
            return history[a].added < history[b].added;
        return history[a].componentOrder < history[b].componentOrder;
    });
    Box cache = Invalid;
    for (const auto index : order) {
        const auto &entry = history[index];
        const auto &object = entry.object;
        // RegisterObject (00559623); MIP records use a different producer.
        // Removal, visibility, shader category and current LOD do not shrink it.
        if (object.mipRecord || !entry.cachesWorldShadowBounds) continue;
        const auto box = object.hasAlignedBounds
                ? Box{{object.boundsCenter.x, object.boundsCenter.y, object.boundsCenter.z,
                        object.boundsHalfExtents.x, object.boundsHalfExtents.y, object.boundsHalfExtents.z}}
                : NativeShadowFrame::BoxFromBounds(
                        {{object.boundsMin.x, object.boundsMin.y, object.boundsMin.z}},
                        {{object.boundsMax.x, object.boundsMax.y, object.boundsMax.z}});
        Union(cache, box);
    }
    return cache;
}

inline void AddCorpus(Box &group, const Box &local, const Pose &pose) {
    if (local[3] < 0.0f) return;
    const auto world = NativeRenderTransformBox(local, pose);
    // Shadow_UpdateGroups (009b213a/009b216b) stores the first transform
    // directly and unions later members. It never refreshes the root tree.
    if (group[3] < 0.0f) group = world;
    else Union(group, world);
}

inline Box WorldGroup(const Box &cache, const std::vector<forevervalidator::experimental::
                              PhysicsSandboxShadowCorpus> &corpuses) {
    Box group = cache;
    // 009b1fa8: a valid VPacker cache replaces category 1, not category 2.
    // Without it, the zone visits category 1 before category 2.
    for (const bool staticVision : {true, false}) {
        if (staticVision && cache[3] >= 0.0f) continue;
        for (const auto &corpus : corpuses) {
            if (corpus.staticVision != staticVision) continue;
            const auto &t = corpus.worldTransform;
            AddCorpus(group,
                    {{corpus.boundsCenter.x, corpus.boundsCenter.y, corpus.boundsCenter.z,
                      corpus.boundsHalfExtents.x, corpus.boundsHalfExtents.y, corpus.boundsHalfExtents.z}},
                    {{t.basisX.x, t.basisY.x, t.basisZ.x,
                      t.basisX.y, t.basisY.y, t.basisZ.y,
                      t.basisX.z, t.basisY.z, t.basisZ.z,
                      t.translation.x, t.translation.y, t.translation.z}});
        }
    }
    return group;
}

} // namespace foreverviewer::NativeShadowCasterCache
