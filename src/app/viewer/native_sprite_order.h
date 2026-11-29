#pragma once

#include "engine/core/native_float.h"
#include "engine/rendering/native_visual_transform.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <numeric>
#include <vector>

namespace foreverviewer::NativeSpriteOrder {

using Vector = std::array<float, 3>;

struct DepthContext {
    Vector camera;
    Vector forward;
};

inline DepthContext Initialize(const NativeVisualTransform::Pose &view) {
    using namespace NativeFloat;
    DepthContext result{};
    // PrepareSprite (0097d100) uses SetInverseTranslation (00973170),
    // not the flattened world position or a normalized camera direction.
    for (std::size_t axis = 0; axis < 3; ++axis) {
        result.camera[axis] = static_cast<float>(Add(Add(
                Multiply(-view[9], view[axis]),
                -Multiply(view[3 + axis], view[10])),
                -Multiply(view[6 + axis], view[11])));
        result.forward[axis] = -view[6 + axis];
    }
    return result;
}

inline float Key(const DepthContext &context, const Vector &point) {
    using namespace NativeFloat;
    Vector delta{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        delta[axis] = static_cast<float>(Add(point[axis], -context.camera[axis]));
    }
    return static_cast<float>(Add(Add(
            Multiply(delta[1], context.forward[1]),
            Multiply(delta[0], context.forward[0])),
            Multiply(delta[2], context.forward[2])));
}

class RadixSort {
public:
    const std::vector<std::uint32_t> &Sort(const float *keys, std::size_t count) {
        if (keys == nullptr || count == 0) return indices_;
        if (count != indices_.size()) {
            indices_.resize(count);
            scratch_.resize(count);
            std::iota(indices_.begin(), indices_.end(), 0u);
        }
        // CFastRadixSort::Sort(float*) (0090f3a0) retains the last order
        // when the count is unchanged, including ties and signed zeros.
        bool sorted = true;
        float previous = keys[indices_.front()];
        for (const auto index : indices_) {
            const float next = keys[index];
            if (previous > next) { sorted = false; break; }
            previous = next;
        }
        if (sorted) return indices_;

        std::array<std::array<std::size_t, 256>, 4> histogram{};
        for (std::size_t i = 0; i < count; ++i) {
            const auto bits = Bits(keys[i]);
            for (unsigned byte = 0; byte < 4; ++byte) {
                ++histogram[byte][(bits >> (8u * byte)) & 255u];
            }
        }
        for (unsigned byte = 0; byte < 4; ++byte) {
            const auto &buckets = histogram[byte];
            const auto first = (Bits(keys[0]) >> (8u * byte)) & 255u;
            if (buckets[first] == count) {
                // A performed sign pass reverses negative equal-key groups;
                // a generic stable comparison sort cannot reproduce this.
                if (byte == 3 && first >= 128u) {
                    std::reverse_copy(indices_.begin(), indices_.end(), scratch_.begin());
                    indices_.swap(scratch_);
                }
                continue;
            }
            std::array<std::size_t, 256> offsets{};
            if (byte == 3) {
                std::size_t negative = 0;
                for (std::size_t bucket = 256; bucket-- > 128;) {
                    negative += buckets[bucket];
                    offsets[bucket] = negative;
                }
                offsets[0] = negative;
                for (std::size_t bucket = 1; bucket < 128; ++bucket) {
                    offsets[bucket] = offsets[bucket - 1] + buckets[bucket - 1];
                }
            } else {
                for (std::size_t bucket = 1; bucket < 256; ++bucket) {
                    offsets[bucket] = offsets[bucket - 1] + buckets[bucket - 1];
                }
            }
            for (const auto index : indices_) {
                const auto bucket = (Bits(keys[index]) >> (8u * byte)) & 255u;
                const auto destination = byte == 3 && bucket >= 128u
                        ? --offsets[bucket] : offsets[bucket]++;
                scratch_[destination] = index;
            }
            indices_.swap(scratch_);
        }
        return indices_;
    }

private:
    static std::uint32_t Bits(float value) {
        std::uint32_t bits;
        std::memcpy(&bits, &value, sizeof bits);
        return bits;
    }

    std::vector<std::uint32_t> indices_;
    std::vector<std::uint32_t> scratch_;
};

} // namespace foreverviewer::NativeSpriteOrder
