#include "app/viewer/native_shadow_caster_cache.h"

#include <array>
#include <cstring>
#include <iostream>

namespace N = foreverviewer::NativeShadowCasterCache;
namespace S = forevervalidator::experimental;

bool Exact(const N::Box &a, const N::Box &b) {
    return std::memcmp(a.data(), b.data(), sizeof(a)) == 0;
}

N::Box FromWords(const std::array<std::uint32_t, 6> &words) {
    N::Box box{};
    std::memcpy(box.data(), words.data(), sizeof(box));
    return box;
}

bool TestRegistrationOrder() {
    // Complete original 008e5610, PC24: reversing this fold loses an ULP
    // in center Y and half Z. Sort lifetime/component, then retain tree order.
    const std::array<N::Box, 3> boxes{{
        FromWords({{0x445224d3u, 0xc314577fu, 0x43d7c454u, 0x40b90aaau, 0x3d1f475au, 0x40cddeafu}}),
        FromWords({{0xc2fd61afu, 0x43ba12d1u, 0x442cb840u, 0x4116d256u, 0x3f510352u, 0x411d29feu}}),
        FromWords({{0xc361a1cdu, 0x42c72c70u, 0x44010444u, 0x40bfb323u, 0x41111e7cu, 0x40a8e94du}})}};
    std::vector<S::PhysicsSandboxVpackerRegistration> history(3);
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        const auto &box = boxes[i];
        auto &entry = history[2u - i];
        entry.cachesWorldShadowBounds = true;
        entry.object.hasAlignedBounds = true;
        entry.object.boundsCenter = {box[0], box[1], box[2]};
        entry.object.boundsHalfExtents = {box[3], box[4], box[5]};
        entry.added = i == 2u ? 2u : 1u;
        entry.componentOrder = static_cast<std::uint32_t>(i);
    }
    if (!Exact(N::Build(history), FromWords({{0x4399af0eu, 0x42e09534u,
            0x440cb9aau, 0x4406bf61u, 0x43825606u, 0x4309ccf8u}}))) return false;
    for (auto &entry : history) { entry.added = 1u; entry.componentOrder = 0u; }
    return Exact(N::Build(history), FromWords({{0x4399af0eu, 0x42e09533u,
            0x440cb9aau, 0x4406bf61u, 0x43825606u, 0x4309ccf7u}}));
}

bool TestRetainedRegistrations() {
    std::vector<S::PhysicsSandboxVpackerRegistration> history(4);
    for (auto &entry : history) {
        entry.object.hasAlignedBounds = true;
        entry.object.boundsHalfExtents = {1.0f, 1.0f, 1.0f};
        entry.cachesWorldShadowBounds = true;
    }
    history[0].removed = 3u;
    history[0].object.contributesToShadowBounds = false;
    history[0].object.boundsCenter = {10.0f, 2.0f, 3.0f};
    history[1].object.boundsCenter = {-10.0f, 2.0f, 3.0f};
    history[2].object.mipRecord = true;
    history[2].object.boundsCenter = {1000.0f, 0.0f, 0.0f};
    history[3].cachesWorldShadowBounds = false;
    history[3].object.boundsCenter = {-1000.0f, 0.0f, 0.0f};
    return Exact(N::Build(history), {{0.0f, 2.0f, 3.0f, 11.0f, 1.0f, 1.0f}}) &&
            Exact(N::Build({}), N::Invalid) &&
            Exact(N::WorldGroup(N::Invalid, {}), N::Invalid);
}

bool TestWorldCategories() {
    std::vector<S::PhysicsSandboxShadowCorpus> corpuses(2);
    corpuses[0].staticVision = true;
    corpuses[0].boundsCenter = {100.0f, 0.0f, 0.0f};
    corpuses[0].boundsHalfExtents = {2.0f, 2.0f, 2.0f};
    corpuses[1].boundsCenter = {2.0f, 0.0f, 0.0f};
    corpuses[1].boundsHalfExtents = {1.0f, 1.0f, 1.0f};
    corpuses[1].worldTransform.translation = {10.0f, 0.0f, 0.0f};
    const N::Box cache{{0.0f, 0.0f, 0.0f, 2.0f, 2.0f, 2.0f}};
    return Exact(N::WorldGroup(cache, corpuses), {{5.5f, 0.0f, 0.0f, 7.5f, 2.0f, 2.0f}}) &&
            Exact(N::WorldGroup(N::Invalid, corpuses), {{56.5f, 0.0f, 0.0f, 45.5f, 2.0f, 2.0f}});
}

bool TestNativeRaceGroup() {
    const std::array<std::uint32_t, 6> cacheWords{{
            0x44000000u, 0x4215fff0u, 0x44000000u,
            0x44d78c90u, 0x4382bffcu, 0x449c2c8au}};
    N::Box cache{};
    std::memcpy(cache.data(), cacheWords.data(), sizeof(cache));
    N::Box group = cache;
    // Captured Desert checkpoint helper, native GROUPS event 8699.
    N::AddCorpus(group,
            {{16.006168365478516f, 4.694094657897949f, 16.558677673339844f,
              13.472801208496094f, 5.305905342102051f, 0.1513214111328125f}},
            {{0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f,
              512.0f, 16.0f, 512.0f}});
    N::Box invalid = N::Invalid;
    N::Union(invalid, cache);
    N::Union(group, N::Invalid);
    return Exact(group, cache) && Exact(invalid, cache);
}

int main() {
    if (!TestRegistrationOrder() || !TestRetainedRegistrations() ||
        !TestWorldCategories() || !TestNativeRaceGroup()) {
        std::cerr << "native retained caster cache/group regression\n";
        return 1;
    }
    return 0;
}
