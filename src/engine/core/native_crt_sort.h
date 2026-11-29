#pragma once

#include <cstddef>
#include <utility>
#include <vector>

namespace tmnf::native_crt_sort_detail {

// CRT qsort (009c1270). Its shortsort and partition permutations are observable
// with equal keys and with the delayed renderer's non-reflexive real key.
template <typename Key, typename Compare>
void Sort(std::vector<Key> &keys, std::ptrdiff_t first, std::ptrdiff_t last,
          const Compare &compare) {
    while (first < last) {
        const auto count = last - first + 1;
        if (count <= 8) {
            for (; last > first; --last) {
                auto maximum = first;
                for (auto i = first + 1; i <= last; ++i)
                    if (compare(keys[i], keys[maximum]) > 0) maximum = i;
                std::swap(keys[maximum], keys[last]);
            }
            return;
        }
        auto middle = first + count / 2;
        if (compare(keys[first], keys[middle]) > 0) std::swap(keys[first], keys[middle]);
        if (compare(keys[first], keys[last]) > 0) std::swap(keys[first], keys[last]);
        if (compare(keys[middle], keys[last]) > 0) std::swap(keys[middle], keys[last]);
        auto low = first, high = last;
        for (;;) {
            if (middle > low) {
                do { ++low; } while (low < middle && compare(keys[low], keys[middle]) <= 0);
            }
            if (middle <= low) {
                do { ++low; } while (low <= last && compare(keys[low], keys[middle]) <= 0);
            }
            do { --high; } while (high > middle && compare(keys[high], keys[middle]) > 0);
            if (low > high) break;
            std::swap(keys[low], keys[high]);
            if (middle == high) middle = low;
        }
        ++high;
        if (middle < high) {
            do { --high; } while (high > middle && compare(keys[high], keys[middle]) == 0);
        }
        if (middle >= high) {
            do { --high; } while (high > first && compare(keys[high], keys[middle]) == 0);
        }
        // Recurse into the smaller partition, retaining the CRT's order.
        if (high - first < last - low) {
            if (first < high) Sort(keys, first, high, compare);
            first = low;
        } else {
            if (low < last) Sort(keys, low, last, compare);
            last = high;
        }
    }
}

} // namespace tmnf::native_crt_sort_detail
