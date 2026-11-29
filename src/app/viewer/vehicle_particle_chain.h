#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace foreverviewer {

struct NativeVehicleParticleChainLink {
    std::uint32_t older = UINT32_MAX;
    std::uint32_t newer = UINT32_MAX;
    bool head = false;
    bool broken = false;
};

// Corners are newer[0], newer[1], older[1], older[0]. The two native
// writers use different diagonals and winding while traversing older links.
constexpr std::array<std::uint32_t,6> NativeVehicleParticleChainTriangles(
        bool water) {
    return water ? std::array<std::uint32_t,6>{3,0,1,3,1,2}
                 : std::array<std::uint32_t,6>{3,1,0,3,2,1};
}

// GroupAddParticle (TMUF 00562fe0) truncates at a reused slot rather than
// reconnecting its neighbours. Links are group-ring indices, not vector order.
template <class Find>
void NativeVehicleParticleChainReplace(std::uint32_t slot,
        NativeVehicleParticleChainLink &old, Find find) {
    if (auto *newer = find(old.newer)) newer->older = UINT32_MAX;
    old = {};
    (void)slot;
}

inline void NativeVehicleParticleChainAppend(std::uint32_t slot,
        NativeVehicleParticleChainLink &link, std::uint32_t priorSlot,
        NativeVehicleParticleChainLink *prior, bool broken) {
    link.head = true;
    link.broken = broken;
    if (prior) {
        link.older = priorSlot;
        prior->newer = slot;
        prior->head = false;
    }
}

template <class Find, class Alive>
std::vector<std::uint32_t> NativeVehicleParticleChainOrder(
        std::uint32_t head, Find find, Alive alive, std::size_t capacity) {
    std::vector<std::uint32_t> result;
    while (head != UINT32_MAX && result.size() < capacity) {
        const auto *link = find(head);
        if (!link || !alive(head)) break;
        result.push_back(head);
        head = link->older;
    }
    return result;
}

} // namespace foreverviewer
