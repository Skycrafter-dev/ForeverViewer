#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace foreverviewer {

struct NativeShadowVolumeLifetime {
    std::uint32_t groupIndex = ~0u, group = 0, light = 0, corpus = 0;
    std::uint32_t flags = 0x100u;
    std::int32_t cascadeIndex = -1, casterCategory = -1;
    std::array<std::uint32_t, 3> bitmaps{};
    float shadeSlope = 1.0f;
    std::uint32_t fileGpuP = 0;
    std::array<float, 6> casterBounds{{0.0f, 0.0f, 0.0f, -1.0f, -1.0f, -1.0f}};
};

struct NativeShadowVolumeLists {
    std::vector<std::uint32_t> unused, cached, active;
};

struct NativeShadowVolumeGroup {
    std::uint32_t flags = 0;
    std::vector<std::uint32_t> cascades;
};

// Shadow_AllocDynamic (009c0f50): LIFO transfer, without resetting retained
// volume metadata. Construction, including allocation failure, is a boundary.
template <class Backend>
std::uint32_t AllocateNativeDynamicShadowVolume(NativeShadowVolumeLists &lists, Backend &backend) {
    if (lists.unused.empty()) return backend.CreateVolume();
    const auto volume = lists.unused.back();
    lists.unused.pop_back();
    return volume;
}

// Shadow_Alloc (009c0ff0). Group zero matches the stored corpus instead of
// group index. Null stored corpus/light are wildcards, not request wildcards.
template <class Backend>
std::uint32_t AllocateNativeShadowVolume(NativeShadowVolumeLists &lists, Backend &backend,
        std::uint32_t groupIndex, std::uint32_t light, std::uint32_t corpus) {
    for (std::size_t i = 0; i < lists.cached.size(); ++i) {
        const auto candidate = lists.cached[i];
        const auto &volume = backend.Volume(candidate);
        if (groupIndex ? volume.groupIndex != groupIndex : volume.corpus && volume.corpus != corpus) continue;
        if (volume.light && volume.light != light) continue;
        lists.cached[i] = lists.cached.back();
        lists.cached.pop_back();
        return candidate;
    }
    return AllocateNativeDynamicShadowVolume(lists, backend);
}

// ShadowFreeBitmaps (00962740). External-mask color has ordinary reference
// lifetime, not texture-pool lifetime. The other slots always use pool Free.
template <class Bitmaps>
void FreeNativeShadowVolumeBitmaps(NativeShadowVolumeLifetime &volume, Bitmaps &bitmaps) {
    if ((volume.flags & 3u) == 3u && volume.bitmaps[0]) {
        bitmaps.ReleaseBitmap(volume.bitmaps[0]);
        volume.bitmaps[0] = 0;
    }
    for (auto &bitmap : volume.bitmaps) if (bitmap) bitmaps.FreeBitmap(bitmap);
}

// Shadow_VolumesEndFrame (009ac800). Visit active volumes first, then group
// cascades in group/slot order. Cached volumes retain their light/corpus keys;
// ordinary and cascade volumes clear only those two keys, not group or flags.
// Group identities are backend-owned; zero denotes a missing group.
template <class Backend>
void EndNativeShadowVolumeFrame(NativeShadowVolumeLists &lists,
        std::vector<NativeShadowVolumeGroup> &groups, Backend &backend) {
    const auto recycle = [&](std::uint32_t id) {
        lists.unused.push_back(id);
        auto &volume = backend.Volume(id);
        volume.light = volume.corpus = 0;
    };
    for (auto id : lists.active) {
        auto &volume = backend.Volume(id);
        FreeNativeShadowVolumeBitmaps(volume, backend);
        if (volume.group && (backend.GroupFlags(volume.group) & 0x10000u)) lists.cached.push_back(id);
        else recycle(id);
    }
    lists.active.clear();
    for (auto &group : groups) {
        for (auto id : group.cascades) if (id) {
            FreeNativeShadowVolumeBitmaps(backend.Volume(id), backend);
            recycle(id);
        }
        group.cascades.clear();
    }
}

} // namespace foreverviewer
