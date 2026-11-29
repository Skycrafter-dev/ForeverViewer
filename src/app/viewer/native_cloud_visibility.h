#pragma once

#include "native_cloud_motion.h"
#include "native_world_clipping.h"

#include <cassert>
#include <cmath>
#include <optional>
#include <vector>

namespace foreverviewer::NativeCloudVisibility {

using Box = std::array<float, 6>;
using Pose = NativeVisualTransform::Pose;
constexpr Box InvalidBox{{0, 0, 0, -1, -1, -1}};
constexpr std::size_t RootCount = 64u;

// GmBoxAligned::SetMult, 008e5230. RenderTree tests the stored parent-space
// box through the parent's retained model-view, before pushing this node.
inline Box Transform(const Box &box, const Pose &pose) {
    using namespace NativeFloat;
    const auto center = NativeRenderTransformPoint({box[0], box[1], box[2]}, pose);
    Box result{{center[0], center[1], center[2], 0, 0, 0}};
    if (Binary32Exact(box.data() + 3, 3) && Binary32Exact(pose.data(), 9)) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            result[axis + 3] = (std::fabs(pose[axis * 3 + 1]) * box[4] +
                                std::fabs(pose[axis * 3]) * box[3]) +
                    std::fabs(pose[axis * 3 + 2]) * box[5];
        }
        return result;
    }
    for (std::size_t axis = 0; axis < 3; ++axis) {
        result[axis + 3] = static_cast<float>(Add(Add(
                Multiply(std::fabs(pose[axis * 3 + 1]), box[4]),
                Multiply(std::fabs(pose[axis * 3]), box[3])),
                Multiply(std::fabs(pose[axis * 3 + 2]), box[5])));
    }
    return result;
}

// GmBoxAligned::Union, 008e5610, including SetMinMax's binary32 stores.
inline void Union(Box &box, const Box &other) {
    using namespace NativeFloat;
    if (box[3] < 0.0f) {
        box = other;
        return;
    }
    if (other[3] < 0.0f) return;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float minimum = std::min(
                static_cast<float>(Add(box[axis], -static_cast<double>(box[axis + 3]))),
                static_cast<float>(Add(other[axis], -static_cast<double>(other[axis + 3]))));
        const float maximum = std::max(
                static_cast<float>(Add(box[axis], box[axis + 3])),
                static_cast<float>(Add(other[axis + 3], other[axis])));
        const float sum = static_cast<float>(Add(minimum, maximum));
        const float difference = static_cast<float>(Add(maximum, -static_cast<double>(minimum)));
        box[axis] = static_cast<float>(Multiply(sum, 0.5));
        box[axis + 3] = static_cast<float>(Multiply(difference, 0.5));
    }
}

// GmFrustum::TestInter(GmBoxAligned), 008dfe20. The slope selectors use
// raw sign bits (including -0), not symmetric +/- tan(FOV) shortcuts.
inline bool Intersects(const NativeWorldFrustum &frustum, const Box &box, bool skipFar = false) {
    using namespace NativeFloat;
    const auto &v = frustum.values;
    if (frustum.orthographic) {
        for (int axis = 2; axis >= 0; --axis) {
            const float distance = std::fabs(static_cast<float>(Add(box[axis], -static_cast<double>(v[axis]))));
            const float extent = static_cast<float>(Add(box[axis + 3], v[axis + 3]));
            if (axis == 0) return extent >= distance;
            if (extent < distance) return false;
        }
    }
    const float maximumZ = static_cast<float>(Add(box[5], box[2]));
    if (v[2] > maximumZ) return false;
    const float minimumZ = static_cast<float>(Add(box[2], -static_cast<double>(box[5])));
    if (!skipFar && v[5] < minimumZ) return false;
    const float left = static_cast<float>(Multiply(std::signbit(v[0]) ? maximumZ : minimumZ, v[0]));
    const float bottom = static_cast<float>(Multiply(std::signbit(v[1]) ? maximumZ : minimumZ, v[1]));
    const float right = static_cast<float>(Multiply(std::signbit(v[3]) ? minimumZ : maximumZ, v[3]));
    const float top = static_cast<float>(Multiply(std::signbit(v[4]) ? minimumZ : maximumZ, v[4]));
    const float minimumX = static_cast<float>(Add(box[0], -static_cast<double>(box[3])));
    const float minimumY = static_cast<float>(Add(box[1], -static_cast<double>(box[4])));
    const float maximumX = static_cast<float>(Add(box[0], box[3]));
    const float maximumY = static_cast<float>(Add(box[4], box[1]));
    return minimumX <= right && maximumX >= left && minimumY <= top && maximumY >= bottom;
}

// Intersects(frustum, Transform(box, pose)) for pose = the camera's pose
// composed with chain[0], then each next (Compose(chain[i], pose)), decided
// in binary64 when every comparison is clear of a rigorous error bound;
// empty otherwise (then the exact way decides). Perspective frusta with
// the far plane tested, or orthographic ones.
// Why the bound holds. The exact way (NativeFloat: x87 PC24, or binary32
// where that rounds the same) computes the same expressions on the same
// binary32 inputs (poses, box, frustum values), each + and * rounded to 24
// bits: fl(a op b) = (a op b)(1 + d) with |d| <= u = 2^-24 (PC24 keeps an
// unbounded exponent; the binary32 path is taken only where products stay
// normal, and sums below the normal range are exact). The binary32 stores
// of these 24-bit values are exact but below the normal range, where they
// lose at most 2^-150: the 1e-30 absolute slack. Forward error analysis
// over the expression tree (Higham, Accuracy and Stability, sec. 3.1-3.3)
// then gives |computed - exact| <= g_k * M, where M is the same expression
// evaluated on absolute values (tracked here beside each value: a, cm, em
// and the *M sums) and g_k = k u / (1 - k u) <= 2 k u, with k the most
// operations on any path from an input: 4 per composition (a product, then
// up to three sums for the translation), 4 for the box's center (a product,
// three sums), 1 for the Z bounds, 1 for the slopes' products, 1 for the X
// and Y bounds (orthographic: 1 for the distance, 1 for the extents):
// k <= 4 * count + 7. A comparison x <= y (or <, >) whose
// exact operands differ by more than g_k (Mx + My) therefore comes out the
// same in the exact way; `clear` asks 2 (4 count + 8) u (Mx + My) + 1e-30,
// which also covers binary64's own rounding (about k 2^-53 M). The slopes'
// selections depend on the frustum's signs only. Magnitudes of 1e30 or more
// (overflow) are left to the exact way.
inline std::optional<bool> FilteredRejected(const Pose *chain, std::size_t count, const Pose &camera, const Box &box,
                                            const NativeWorldFrustum &frustum) {
    std::array<double, 12> p{}, a{};
    for (std::size_t k = 0; k < 12; ++k) {
        p[k] = camera[k];
        a[k] = std::fabs(static_cast<double>(camera[k]));
    }
    for (std::size_t link = 0; link < count; ++link) {
        const Pose &l = chain[link];
        std::array<double, 12> np{}, na{};
        for (std::size_t row = 0; row < 3; ++row) {
            for (std::size_t column = 0; column < 3; ++column) {
                np[row * 3 + column] = p[row * 3] * l[column] + p[row * 3 + 1] * l[3 + column] +
                        p[row * 3 + 2] * l[6 + column];
                na[row * 3 + column] = a[row * 3] * std::fabs(l[column]) + a[row * 3 + 1] * std::fabs(l[3 + column]) +
                        a[row * 3 + 2] * std::fabs(l[6 + column]);
            }
            np[9 + row] = p[row * 3 + 1] * l[10] + p[row * 3] * l[9] + p[row * 3 + 2] * l[11] + p[9 + row];
            na[9 + row] = a[row * 3 + 1] * std::fabs(l[10]) + a[row * 3] * std::fabs(l[9]) +
                    a[row * 3 + 2] * std::fabs(l[11]) + a[9 + row];
        }
        p = np;
        a = na;
    }
    double c[3], cm[3], e[3], em[3];
    for (std::size_t axis = 0; axis < 3; ++axis) {
        c[axis] = p[axis * 3] * box[0] + p[axis * 3 + 1] * box[1] + p[axis * 3 + 2] * box[2] + p[9 + axis];
        cm[axis] = a[axis * 3] * std::fabs(box[0]) + a[axis * 3 + 1] * std::fabs(box[1]) +
                a[axis * 3 + 2] * std::fabs(box[2]) + a[9 + axis];
        e[axis] = std::fabs(p[axis * 3]) * box[3] + std::fabs(p[axis * 3 + 1]) * box[4] + std::fabs(p[axis * 3 + 2]) * box[5];
        em[axis] = a[axis * 3] * std::fabs(box[3]) + a[axis * 3 + 1] * std::fabs(box[4]) + a[axis * 3 + 2] * std::fabs(box[5]);
        if (!(cm[axis] < 1e30) || !(em[axis] < 1e30)) return std::nullopt;
    }
    // 2 (4 count + 8) u: twice the operation depth bound k (see above).
    const double unit = std::ldexp(2.0 * static_cast<double>(4 * count + 8), -24);
    const auto clear = [&](double difference, double magnitude) {
        return std::fabs(difference) > unit * magnitude + 1e-30;
    };
    const auto &v = frustum.values;
    if (frustum.orthographic) {
        // Per axis (Z, Y, X): rejected where |center - v| exceeds the
        // extents' sum.
        for (int axis = 2; axis >= 0; --axis) {
            const double distance = std::fabs(c[axis] - v[axis]), distanceM = cm[axis] + std::fabs(v[axis]);
            const double extent = e[axis] + v[axis + 3], extentM = em[axis] + std::fabs(v[axis + 3]);
            if (!clear(extent - distance, extentM + distanceM)) return std::nullopt;
            if (extent < distance) return true;
        }
        return false;
    }
    const double maximumZ = e[2] + c[2], maximumZm = em[2] + cm[2];
    const double minimumZ = c[2] - e[2], minimumZm = maximumZm;
    // v[2] > maximumZ, v[5] < minimumZ: rejected.
    if (!clear(v[2] - maximumZ, maximumZm) || !clear(v[5] - minimumZ, minimumZm)) return std::nullopt;
    if (v[2] > maximumZ || v[5] < minimumZ) return true;
    const double left = (std::signbit(v[0]) ? maximumZ : minimumZ) * v[0];
    const double bottom = (std::signbit(v[1]) ? maximumZ : minimumZ) * v[1];
    const double right = (std::signbit(v[3]) ? minimumZ : maximumZ) * v[3];
    const double top = (std::signbit(v[4]) ? minimumZ : maximumZ) * v[4];
    const double leftM = maximumZm * std::fabs(v[0]), bottomM = maximumZm * std::fabs(v[1]);
    const double rightM = maximumZm * std::fabs(v[3]), topM = maximumZm * std::fabs(v[4]);
    const double minimumX = c[0] - e[0], maximumX = c[0] + e[0], xM = cm[0] + em[0];
    const double minimumY = c[1] - e[1], maximumY = c[1] + e[1], yM = cm[1] + em[1];
    if (!clear(minimumX - right, xM + rightM) || !clear(maximumX - left, xM + leftM) ||
        !clear(minimumY - top, yM + topM) || !clear(maximumY - bottom, yM + bottomM)) {
        return std::nullopt;
    }
    return !(minimumX <= right && maximumX >= left && minimumY <= top && maximumY >= bottom);
}

struct Leaf {
    std::uint32_t rootIndex = 0;
    Box box{};
    Pose local{};
};

struct Hierarchy {
    Box box = InvalidBox;
    std::array<Box, RootCount> roots;
    std::vector<Box> leaves;
};

// OnRenderBefore refreshes the complete tree with UpdateBoundingBox(0),
// 00849940. Union in child order, then transform each grid root and union
// those in root order. Reboxing all world-space centers is not equivalent.
inline Hierarchy Build(const std::vector<Leaf> &leaves) {
    Hierarchy result;
    result.roots.fill(InvalidBox);
    result.leaves.reserve(leaves.size());
    for (const auto &leaf : leaves) {
        assert(leaf.rootIndex < RootCount);
        result.leaves.push_back(Transform(leaf.box, leaf.local));
        Union(result.roots[leaf.rootIndex], result.leaves.back());
    }
    for (std::size_t root = 0; root < RootCount; ++root) {
        auto &box = result.roots[root];
        if (box[3] < 0.0f) continue;
        box = Transform(box, NativeCloudMotion::GridRoot(static_cast<std::uint32_t>(root)));
        Union(result.box, box);
    }
    return result;
}

// RenderTree (0052fe40) traverses this cloud hierarchy using the active
// camera. Main and LightOcc passes have no user clipping planes; water
// passes with additional planes require their separate native tests.
inline std::vector<std::uint8_t> Cull(const std::vector<Leaf> &leaves,
        const Hierarchy &hierarchy, const Pose &camera, const NativeWorldFrustum &frustum) {
    assert(leaves.size() == hierarchy.leaves.size());
    std::vector<std::uint8_t> visible(leaves.size(), 0u);
    if (!Intersects(frustum, Transform(hierarchy.box, camera))) return visible;
    std::array<bool, RootCount> rootVisible{};
    std::array<Pose, RootCount> parentViews{};
    for (std::size_t root = 0; root < RootCount; ++root) {
        if (hierarchy.roots[root][3] < 0.0f) continue;
        rootVisible[root] = Intersects(frustum, Transform(hierarchy.roots[root], camera));
        if (rootVisible[root]) {
            parentViews[root] = NativeVisualTransform::Compose(
                    NativeCloudMotion::GridRoot(static_cast<std::uint32_t>(root)), camera);
        }
    }
    for (std::size_t index = 0; index < leaves.size(); ++index) {
        const auto root = leaves[index].rootIndex;
        visible[index] = rootVisible[root] && Intersects(frustum,
                Transform(hierarchy.leaves[index], parentViews[root]));
    }
    return visible;
}

} // namespace foreverviewer::NativeCloudVisibility
