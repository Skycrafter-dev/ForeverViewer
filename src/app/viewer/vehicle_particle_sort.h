#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <numeric>
#include <vector>

namespace foreverviewer {

// LoadAndPrepareGeometry_Sprite (TMUF 0097cdf0): ascending signed axial
// floats, not squared radial distances. Only visual flag 0x10 enables this.
inline std::vector<std::size_t> NativeVehicleParticleSpriteOrder(
        const std::vector<float> &axialKeys, bool enabled,
        std::vector<std::size_t> *retainedOrder = nullptr) {
    std::vector<std::size_t> order(axialKeys.size()), temporary(order.size());
    std::iota(order.begin(), order.end(), 0u);
    if (!enabled) return order;
    if (retainedOrder && retainedOrder->size() == order.size()) order = *retainedOrder;
    bool sorted = true;
    for (std::size_t i = 1; i < order.size(); ++i)
        if (axialKeys[order[i-1]] > axialKeys[order[i]]) { sorted = false; break; }
    if (sorted) {
        if (retainedOrder) *retainedOrder = order;
        return order;
    }
    std::vector<std::uint32_t> keys;
    keys.reserve(axialKeys.size());
    for (float value : axialKeys) {
        std::uint32_t bits;
        std::memcpy(&bits, &value, sizeof bits);
        keys.push_back(bits);
    }
    for (unsigned shift = 0; shift < 32; shift += 8) {
        std::array<std::size_t, 256> counts{};
        for (auto index : order) ++counts[(keys[index] >> shift) & 255u];
        if (counts[(keys.front() >> shift) & 255u] == keys.size() && shift != 24u) continue;
        std::size_t offset = 0;
        if (shift == 24u) {
            for (std::size_t i = 256; i-- > 128;) {
                offset += counts[i];
                counts[i] = offset;
            }
        }
        for (std::size_t i = 0; i < (shift == 24u ? 128u : 256u); ++i) {
            const auto size = counts[i];
            counts[i] = offset;
            offset += size;
        }
        for (auto index : order) {
            const auto byte = (keys[index] >> shift) & 255u;
            const auto destination = shift == 24u && byte >= 128u
                    ? --counts[byte] : counts[byte]++;
            temporary[destination] = index;
        }
        order.swap(temporary);
    }
    if (retainedOrder) *retainedOrder = order;
    return order;
}

} // namespace foreverviewer
