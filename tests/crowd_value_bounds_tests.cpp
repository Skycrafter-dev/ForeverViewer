#include "app/viewer/crowd/crowd_value_bounds.h"

#include <cstdint>
#include <limits>

using foreverviewer::crowd::ValueRangeFits;
using foreverviewer::crowd::ValueStrides;

constexpr bool CrossPassGrowth() {
    ValueStrides plan;
    constexpr std::uint64_t blocks = 1u << 20u, glasses = 1u << 18u;
    const auto oldBytes = plan.active.Bytes(blocks, glasses);
    // Regression: publishing the new opaque stride immediately moves the
    // glass's write to the end of or past its still-old allocation.
    if (ValueRangeFits(blocks * 12u, glasses, 8u, oldBytes)) return false;
    if (plan.Request(false, 11u) || !plan.NeedsAllocation()) return false;
    const auto stillOld = [&] {
        return plan.active.opaque == 8u && plan.active.glass == 8u &&
               ValueRangeFits(blocks * plan.active.opaque, glasses, plan.active.glass, oldBytes);
    };
    if (!stillOld()) return false;
    // A glass capture may still run with its current stride this frame.
    if (!plan.Request(true, 7u) || !stillOld()) return false;
    // Both passes can ask for larger blocks; neither changes the current
    // frame's offsets even if allocation is rejected and later retried.
    if (plan.Request(true, 13u) || plan.pending.opaque != 12u || plan.pending.glass != 16u ||
        plan.pending.Fits(blocks, glasses, oldBytes) || !stillOld()) return false;
    const auto newBytes = plan.pending.Bytes(blocks, glasses);
    if (!plan.pending.Fits(blocks, glasses, newBytes) || plan.pending.Fits(blocks, glasses, newBytes - 1u)) return false;
    plan.CommitAllocation();
    return !plan.NeedsAllocation() && plan.active.opaque == 12u && plan.active.glass == 16u &&
        ValueRangeFits(blocks * plan.active.opaque, glasses, plan.active.glass, newBytes);
}

static_assert(CrossPassGrowth());
static_assert(ValueRangeFits(8, 2, 4, 256));
static_assert(!ValueRangeFits(8, 2, 4, 255));
static_assert(!ValueRangeFits(17, 0, 4, 256));
static_assert(!ValueRangeFits(0, 1, 0, 256));
static_assert(!ValueRangeFits(0, std::numeric_limits<std::uint64_t>::max(), 4, 256));

int main() { return CrossPassGrowth() ? 0 : 1; }
