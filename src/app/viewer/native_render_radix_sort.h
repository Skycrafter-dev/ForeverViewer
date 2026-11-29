#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

#include "app/viewer/native_render_geometry.h"

namespace foreverviewer {

namespace render_sort_detail {

using render_geometry_detail::RoundMantissa;
using render_geometry_detail::Multiply;
using render_geometry_detail::Add;

} // namespace render_sort_detail

// RadixSortDelayedFrontToBack_CpuExt<0> transforms the visual's aligned-box
// center with SDelayedRender's camera location, then sorts squared distance.
// Requires round-to-nearest and gradual binary32 underflow, as in the
// viewer's deterministic floating-point execution scope.
inline float NativeDeferredSortDistanceSquared(
        const std::array<float, 3> &center,
        const std::array<float, 12> &visualToCamera) {
    using namespace render_sort_detail;
    const auto transformed = NativeRenderTransformPoint(center, visualToCamera);
    const double x = transformed[0], y = transformed[1], z = transformed[2];
    return static_cast<float>(Add(Add(Multiply(x, x), Multiply(y, y)), Multiply(z, z)));
}

// CFastRadixSort keeps its permutation between calls, including calls that
// switch key types. Deferred queues share this state on the native viewport.
class NativeRenderRadixSort {
public:
    void SortFloat(const float *values, std::uint32_t count) {
        if (values == nullptr || count == 0u) return;
        Sort(count, KeyKind::Float, [&](std::uint32_t index) {
            std::uint32_t bits;
            std::memcpy(&bits, values + index, sizeof(bits));
            return bits;
        });
    }

    void SortInteger(const std::uint32_t *values, std::uint32_t count,
                     bool signedValues = false) {
        if (values == nullptr || count == 0u) return;
        Sort(count, signedValues ? KeyKind::Signed : KeyKind::Unsigned,
             [&](std::uint32_t index) { return values[index]; });
    }

    const std::uint32_t *Indices() const { return indices_.data(); }
    std::uint32_t Capacity() const { return capacity_; }
    std::uint32_t LastCount() const { return lastCount_; }
    std::uint32_t SortCalls() const { return sortCalls_; }
    std::uint32_t CoherentCalls() const { return coherentCalls_; }

private:
    enum class KeyKind { Float, Signed, Unsigned };

    static bool Greater(std::uint32_t first, std::uint32_t second,
                        KeyKind kind) {
        if (kind == KeyKind::Unsigned) return first > second;
        if (kind == KeyKind::Signed)
            return (first ^ 0x80000000u) > (second ^ 0x80000000u);
        const auto firstMagnitude = first & 0x7fffffffu;
        const auto secondMagnitude = second & 0x7fffffffu;
        // Native FCOMP treats unordered operands and signed zeros as not
        // decreasing. The histogram still consumes the original key bits.
        if (firstMagnitude > 0x7f800000u || secondMagnitude > 0x7f800000u ||
            (firstMagnitude == 0u && secondMagnitude == 0u)) return false;
        const bool firstNegative = (first & 0x80000000u) != 0u;
        const bool secondNegative = (second & 0x80000000u) != 0u;
        if (firstNegative != secondNegative) return !firstNegative;
        return firstNegative ? first < second : first > second;
    }

    template <typename ReadKey>
    void Sort(std::uint32_t count, KeyKind kind, ReadKey readKey) {
        ++sortCalls_;
        if (count != lastCount_) {
            if (count > capacity_) {
                indices_.resize(count);
                scratch_.resize(count);
                capacity_ = count;
            }
            for (std::uint32_t index = 0; index < capacity_; ++index)
                indices_[index] = index;
            lastCount_ = count;
        }

        bool coherent = true;
        auto previous = readKey(indices_[0]);
        for (std::uint32_t index = 0; index < count; ++index) {
            const auto current = readKey(indices_[index]);
            if (Greater(previous, current, kind)) {
                coherent = false;
                break;
            }
            previous = current;
        }
        if (coherent) {
            ++coherentCalls_;
            return;
        }

        std::array<std::array<std::uint32_t, 256>, 4> histogram{};
        for (std::uint32_t index = 0; index < count; ++index) {
            const auto key = readKey(index);
            for (unsigned pass = 0; pass < 4; ++pass)
                ++histogram[pass][(key >> (pass * 8u)) & 0xffu];
        }
        std::uint32_t negativeCount = 0;
        if (kind != KeyKind::Unsigned)
            for (unsigned byte = 128; byte < 256; ++byte)
                negativeCount += histogram[3][byte];

        for (unsigned pass = 0; pass < 4; ++pass) {
            const auto &counts = histogram[pass];
            const auto firstByte = (readKey(0) >> (pass * 8u)) & 0xffu;
            if (counts[firstByte] == count) {
                if (pass == 3 && kind == KeyKind::Float && firstByte >= 128u) {
                    for (std::uint32_t index = 0; index < count; ++index)
                        scratch_[index] = indices_[count - index - 1u];
                    indices_.swap(scratch_);
                }
                continue;
            }
            std::array<std::uint32_t, 256> offsets{};
            if (pass == 3 && kind != KeyKind::Unsigned) {
                offsets[0] = negativeCount;
                for (unsigned byte = 1; byte < 128; ++byte)
                    offsets[byte] = offsets[byte - 1] + counts[byte - 1];
                if (kind == KeyKind::Float) {
                    // Float negatives reverse both bucket and within-bucket
                    // order; this is deliberately not a stable float sort.
                    offsets[255] = counts[255];
                    for (unsigned byte = 255; byte > 128; --byte)
                        offsets[byte - 1] = offsets[byte] + counts[byte - 1];
                } else {
                    for (unsigned byte = 129; byte < 256; ++byte)
                        offsets[byte] = offsets[byte - 1] + counts[byte - 1];
                }
            } else {
                for (unsigned byte = 1; byte < 256; ++byte)
                    offsets[byte] = offsets[byte - 1] + counts[byte - 1];
            }
            for (std::uint32_t index = 0; index < count; ++index) {
                const auto rank = indices_[index];
                const auto byte = (readKey(rank) >> (pass * 8u)) & 0xffu;
                const bool reverse = pass == 3 && kind == KeyKind::Float && byte >= 128u;
                const auto destination = reverse ? --offsets[byte] : offsets[byte]++;
                scratch_[destination] = rank;
            }
            indices_.swap(scratch_);
        }
    }

    std::vector<std::uint32_t> indices_;
    std::vector<std::uint32_t> scratch_;
    std::uint32_t capacity_ = 0;
    std::uint32_t lastCount_ = 0;
    std::uint32_t sortCalls_ = 0;
    std::uint32_t coherentCalls_ = 0;
};

} // namespace foreverviewer
