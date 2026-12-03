#pragma once

// The main pass's queue preparation: the transparent and cloud lists sorted
// and culled, and the real-key (+424) queue's providers and keys. Its steps
// run as side work (see FrameSideWork); FOREVERVIEWER_SIDE_WORK=check runs
// them again on copies (MainQueueStore).

#include "app/viewer/native_deferred_real_queue.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace foreverviewer {

// What the steps read and write.
using InstanceList = std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *>;
struct MainQueueLists {
    InstanceList *transparent, *clouds;
    std::vector<std::uint8_t> *selected, *eligible;
    std::vector<NativeDeferredRealProvider> *providers;
    std::vector<NativeDeferredRealKey> *queue;
    bool *supported;
};
struct MainQueueStore {
    InstanceList transparent, clouds;
    std::vector<std::uint8_t> selected, eligible;
    std::vector<NativeDeferredRealProvider> providers;
    std::vector<NativeDeferredRealKey> queue;
    bool supported = false;
    MainQueueLists Lists() {
        return {&transparent, &clouds, &selected, &eligible, &providers, &queue, &supported};
    }
};

// Sorts instances by a key computed once each, in the order the comparator
// on keys computed per comparison would leave.
template <typename Instances, typename Key>
void SortByDescendingKey(Instances &instances, const Key &key, bool stable) {
    std::vector<std::pair<float, typename Instances::value_type>> keyed;
    keyed.reserve(instances.size());
    for (const auto *instance : instances) keyed.emplace_back(key(instance), instance);
    const auto farther = [](const auto &left, const auto &right) { return left.first > right.first; };
    if (stable) std::stable_sort(keyed.begin(), keyed.end(), farther);
    else std::sort(keyed.begin(), keyed.end(), farther);
    for (std::size_t index = 0u; index < keyed.size(); ++index) instances[index] = keyed[index].second;
}

}  // namespace foreverviewer
