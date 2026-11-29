#pragma once

#include "native_shadow_volume_lifetime.h"

#include <array>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace foreverviewer {

struct NativeWorldShadowCasterCategory {
    std::uint32_t groupIndex = 1, maximumUpdates = 0, activeVolumeIndex = 0;
    std::array<float, 6> bounds{{0.0f, 0.0f, 0.0f, -1.0f, -1.0f, -1.0f}};
};

// VisibleZoneCleanShadowAndProjectors (009a2c50). Retire every visible zone
// before clearing the shared groups' base-volume and cascade references.
template <class Backend>
void CleanNativeShadowAndProjectors(Backend &backend) {
    const auto zones = backend.VisibleZoneCount();
    for (std::uint32_t i = 0; i < zones; ++i) backend.EndZoneShadowVolumes(i);
    const auto groups = backend.GroupCount();
    for (std::uint32_t i = 0; i < groups; ++i) {
        backend.ShadowGroup(i).baseVolume = 0;
        backend.ClearGroupCascades(i);
    }
}

// ForceShadowVolumeUpdate (0098cfa0). Invalidation precedes all three
// callbacks, including cleanup. Uncached groups retain their dirty state.
template <class Backend>
auto ForceNativeShadowVolumeUpdate(Backend &backend) {
    const auto count = backend.GroupCount();
    for (std::uint32_t i = 0; i < count; ++i) {
        auto &flags = backend.ShadowGroup(i).flags;
        if (flags & 0x10000u) flags |= 0x20000u;
    }
    backend.CleanShadowAndProjectors();
    backend.PrepareShadowAndProjectors();
    return backend.UpdateLightDependentTextures();
}

// Shadow_CreateVolumes (009b21f0), nonzero world-group categories. Group zero
// has a separate corpus/nearest-local-light path and is deliberately rejected.
// The supplied light IDs are the zone's category-1 order, before filtering.
// Geometric fitting, target operations and caster submission remain backend
// calls; their ordering and the surrounding ownership/state changes are here.
template <class Backend>
std::uint32_t CreateNativeWorldShadowVolumes(std::vector<NativeWorldShadowCasterCategory> &categories,
        const std::vector<std::uint32_t> &directionalLights, NativeShadowVolumeLists &lists,
        std::uint32_t &volumeFlag10Count, Backend &backend) {
    for (const auto &category : categories)
        if (category.groupIndex == 0u) throw std::invalid_argument("World shadow scheduling requires a nonzero group");
    backend.PrepareWorldReceiverBounds();
    for (std::uint32_t categoryIndex = 0; categoryIndex < categories.size(); ++categoryIndex) {
        auto &category = categories[categoryIndex];
        const auto externalBitmap = backend.ShadowGroup(category.groupIndex).bitmap;
        std::vector<std::uint32_t> lights;
        for (auto light : directionalLights)
            if (backend.LightGeneratorFlags(light) & 4u) lights.push_back(light);
        if (externalBitmap && lights.empty()) {
            if (backend.ValidateEmptyShadowTarget(externalBitmap)) backend.SetEmptyShadowTarget(externalBitmap);
            backend.ClearEmptyShadowTarget();
        }
        auto updatesLeft = category.maximumUpdates;
        for (std::uint32_t i = 0; i < lights.size() && updatesLeft; ++i) {
            const auto light = lights[i];
            const bool pointLight = backend.LightIsPoint(light);
            const auto id = AllocateNativeShadowVolume(lists, backend, category.groupIndex, light, 0u);
            backend.InitializeVolume(id, category.groupIndex, light);
            auto &volume = backend.Volume(id);
            auto &group = backend.ShadowGroup(category.groupIndex);
            const auto hasMap = [&] { return volume.bitmaps[0] || volume.bitmaps[1]; };
            const auto recycle = [&] {
                FreeNativeShadowVolumeBitmaps(volume, backend);
                lists.unused.push_back(id);
            };
            if (group.flags & 0x10000u) {
                if (!backend.CreateTextures(volume)) { recycle(); continue; }
                if (!hasMap()) group.flags |= 0x20000u;
            }
            volume.casterCategory = i + 1u < lights.size() ? static_cast<std::int32_t>(i + 1u) : -1;
            const bool cached = (group.flags & 0x30000u) == 0x10000u && hasMap();
            if (cached) {
                category.activeVolumeIndex = static_cast<std::uint32_t>(lists.active.size());
                lists.active.push_back(id);
                if (!group.baseVolume) group.baseVolume = id;
                if (volume.flags & 0x10u) ++volumeFlag10Count;
                continue;
            }
            volume.casterBounds = category.bounds;
            volume.corpus = 0;
            if (!backend.ComputeFrustumLocation(id) || (!hasMap() && !backend.CreateTextures(volume))) {
                recycle(); continue;
            }
            const bool draw = (group.flags & 0x3c00u) == 0u;
            std::uint32_t clearFlags = 0;
            if (draw && !backend.SetShadowTarget(id, clearFlags)) { recycle(); continue; }
            --updatesLeft;
            volume.flags = (volume.flags & ~8u) | ((volume.flags & 3u) ? 8u : 0u);
            volume.flags = (volume.flags & ~0x40u) | (pointLight ? 0x40u : 0u);
            volume.flags = (volume.flags & ~0x100u) | (~backend.LightFlags(light) & 0x100u);
            volume.flags = (volume.flags & ~0x20u) | (pointLight || (volume.flags & 0x10u) ? 0x20u : 0u);
            category.activeVolumeIndex = static_cast<std::uint32_t>(lists.active.size());
            lists.active.push_back(id);
            if (volume.flags & 0x10u) ++volumeFlag10Count;
            // Cache bookkeeping uses the category's original group, even
            // when light override made volume.group refer to another group.
            group.flags &= ~0x20000u;
            if (!group.baseVolume) group.baseVolume = id;
            backend.ComputeWorldProjection(id, pointLight, light);
            if (draw) backend.RenderCaster(id, categoryIndex, clearFlags);
        }
    }
    return static_cast<std::uint32_t>(categories.size());
}

} // namespace foreverviewer
