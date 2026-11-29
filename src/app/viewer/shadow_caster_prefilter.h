#pragma once

// Finds the shadow casters whose boxes may reach an orthographic cascade's
// clip volume, without testing every caster: casters are binned once by
// where their boxes fall on the plane across the light, and a cascade
// visits the bins its volume covers, then tests each caster found with
// its clip projection. Every caster left out lies clearly outside the
// volume on one of the clip axes (x, y or z within -w..w), so its geometry
// makes no fragments.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include <glm/glm.hpp>

namespace foreverviewer {

class ShadowCasterPrefilter {
public:
    // A caster's world box: center and half extents. Infinite half extents
    // stand for a caster never left out.
    using Box = std::array<float, 6>;

    // Bins `boxes` (one per caster) across `light`, the light's direction.
    void Build(std::vector<Box> boxes, const std::array<float, 3> &light) {
        boxes_ = std::move(boxes);
        always_.clear();
        cellFirst_.clear();
        cellCasters_.clear();
        marks_.assign((boxes_.size() + 63u) / 64u, 0u);
        cellsU_ = cellsV_ = 0u;
        // Two unit axes across the light.
        glm::dvec3 s(light[0], light[1], light[2]);
        const double length = glm::length(s);
        if (!(length > 0.0) || !std::isfinite(length)) {
            for (std::uint32_t index = 0u; index < boxes_.size(); ++index) always_.push_back(index);
            return;
        }
        s /= length;
        const glm::dvec3 seed = std::abs(s.y) < 0.9 ? glm::dvec3(0.0, 1.0, 0.0) : glm::dvec3(1.0, 0.0, 0.0);
        axisU_ = glm::normalize(glm::cross(seed, s));
        axisV_ = glm::cross(s, axisU_);
        // Each caster's square on the plane: its center, and how far from
        // it the caster can reach the volume and stay unseparated on the
        // clip axes, whatever their turn on the plane (the box's radius on
        // the plane times the square root of two), plus a margin.
        struct Square {
            double u, v, reach;
        };
        std::vector<Square> squares(boxes_.size());
        double lowU = std::numeric_limits<double>::max(), lowV = lowU;
        double highU = std::numeric_limits<double>::lowest(), highV = highU;
        for (std::size_t index = 0u; index < boxes_.size(); ++index) {
            const Box &box = boxes_[index];
            const glm::dvec3 center(box[0], box[1], box[2]), half(box[3], box[4], box[5]);
            Square &square = squares[index];
            square.u = glm::dot(axisU_, center);
            square.v = glm::dot(axisV_, center);
            const double halfU = glm::dot(glm::abs(axisU_), half), halfV = glm::dot(glm::abs(axisV_), half);
            square.reach = std::sqrt(2.0 * (halfU * halfU + halfV * halfV));
            square.reach += Margin(square.u, square.v, square.reach);
            if (!std::isfinite(square.u + square.v + square.reach)) {
                square.reach = -1.0;
                continue;
            }
            // (The grid spans the centers: squares and volumes beyond it
            // take its edge cells.)
            lowU = std::min(lowU, square.u);
            highU = std::max(highU, square.u);
            lowV = std::min(lowV, square.v);
            highV = std::max(highV, square.v);
        }
        if (!(lowU <= highU && lowV <= highV)) {
            for (std::uint32_t index = 0u; index < boxes_.size(); ++index) always_.push_back(index);
            return;
        }
        constexpr double MaxCells = 256.0;
        cell_ = std::max({MinCell, (highU - lowU) / MaxCells, (highV - lowV) / MaxCells});
        lowU_ = lowU;
        lowV_ = lowV;
        cellsU_ = static_cast<std::uint32_t>(std::min(MaxCells, std::floor((highU - lowU) / cell_) + 1.0));
        cellsV_ = static_cast<std::uint32_t>(std::min(MaxCells, std::floor((highV - lowV) / cell_) + 1.0));
        // Counting sort of the casters' cells, each cell's casters
        // ascending; a caster over many cells is visited always.
        std::vector<std::array<std::uint32_t, 4>> ranges(boxes_.size(), {1u, 1u, 0u, 0u});
        cellFirst_.assign(static_cast<std::size_t>(cellsU_) * cellsV_ + 1u, 0u);
        for (std::uint32_t index = 0u; index < boxes_.size(); ++index) {
            const Square &square = squares[index];
            if (square.reach < 0.0) {
                always_.push_back(index);
                continue;
            }
            auto &range = ranges[index];
            range = {CellU(square.u - square.reach), CellV(square.v - square.reach),
                     CellU(square.u + square.reach), CellV(square.v + square.reach)};
            if (static_cast<std::uint64_t>(range[2] - range[0] + 1u) * (range[3] - range[1] + 1u) > MaxCellsPerCaster) {
                always_.push_back(index);
                range = {1u, 1u, 0u, 0u};
                continue;
            }
            for (std::uint32_t v = range[1]; v <= range[3]; ++v)
                for (std::uint32_t u = range[0]; u <= range[2]; ++u) ++cellFirst_[v * cellsU_ + u + 1u];
        }
        for (std::size_t cell = 1u; cell < cellFirst_.size(); ++cell) cellFirst_[cell] += cellFirst_[cell - 1u];
        cellCasters_.resize(cellFirst_.back());
        std::vector<std::uint32_t> fill(cellFirst_.begin(), cellFirst_.end() - 1);
        for (std::uint32_t index = 0u; index < boxes_.size(); ++index) {
            const auto &range = ranges[index];
            if (range[0] > range[2]) continue;
            for (std::uint32_t v = range[1]; v <= range[3]; ++v)
                for (std::uint32_t u = range[0]; u <= range[2]; ++u) {
                    Entry &entry = cellCasters_[fill[v * cellsU_ + u]++];
                    entry.index = index;
                    entry.box = boxes_[index];
                }
        }
    }

    bool Empty() const { return boxes_.empty(); }
    std::size_t Size() const { return boxes_.size(); }

    // Starts a cascade: `clip` maps world positions to its clip space, w = 1.
    // False when the projection is not usable (then no caster is left out).
    bool Begin(const glm::mat4 &clip) {
        for (int axis = 0; axis < 3; ++axis) rows_[axis] = glm::vec4(clip[0][axis], clip[1][axis], clip[2][axis],
                                                                     clip[3][axis]);
        if (clip[0][3] != 0.0f || clip[1][3] != 0.0f || clip[2][3] != 0.0f || clip[3][3] != 1.0f) return false;
        // The bins hold for clip axes x and y across the light and at right
        // angles (up to a rounding the margins cover), z along it.
        const glm::dvec3 x(rows_[0]), y(rows_[1]), z(rows_[2]), s = glm::cross(axisU_, axisV_);
        const auto aligned = [](double product, const glm::dvec3 &a, const glm::dvec3 &b) {
            return std::abs(product) <= 1.0e-5 * glm::length(a) * glm::length(b);
        };
        if (!aligned(glm::dot(x, s), x, s) || !aligned(glm::dot(y, s), y, s) || !aligned(glm::dot(x, y), x, y) ||
            !aligned(glm::length(glm::cross(z, s)), z, s)) return false;
        // The volume's corners on the plane across the light.
        const glm::dmat3 linear{glm::dvec3(clip[0]), glm::dvec3(clip[1]), glm::dvec3(clip[2])};
        const double determinant = glm::determinant(linear);
        if (!(std::abs(determinant) > 0.0) || !std::isfinite(determinant)) return false;
        const glm::dmat3 inverse = glm::inverse(linear);
        const glm::dvec3 offset(clip[3]);
        double lowU = std::numeric_limits<double>::max(), lowV = lowU;
        double highU = std::numeric_limits<double>::lowest(), highV = highU;
        for (int corner = 0; corner < 8; ++corner) {
            const glm::dvec3 world = inverse * (glm::dvec3((corner & 1) ? 1.0 : -1.0, (corner & 2) ? 1.0 : -1.0,
                                                           (corner & 4) ? 1.0 : -1.0) - offset);
            const double u = glm::dot(axisU_, world), v = glm::dot(axisV_, world);
            lowU = std::min(lowU, u);
            highU = std::max(highU, u);
            lowV = std::min(lowV, v);
            highV = std::max(highV, v);
        }
        if (!std::isfinite(lowU + highU + lowV + highV)) return false;
        // Marks the casters kept: in a bin the volume covers, not Outside
        // (tested from the bins' copies of the boxes, read in order).
        std::fill(marks_.begin(), marks_.end(), 0u);
        for (const std::uint32_t index : always_) {
            marks_[index >> 6u] |= std::uint64_t{!Outside(boxes_[index])} << (index & 63u);
        }
        if (cellsU_ != 0u) {
            const std::uint32_t firstU = CellU(lowU), lastU = CellU(highU);
            const std::uint32_t firstV = CellV(lowV), lastV = CellV(highV);
            for (std::uint32_t v = firstV; v <= lastV; ++v) {
                for (std::uint32_t u = firstU; u <= lastU; ++u) {
                    const std::size_t cell = static_cast<std::size_t>(v) * cellsU_ + u;
                    for (std::uint32_t at = cellFirst_[cell]; at < cellFirst_[cell + 1u]; ++at) {
                        const Entry &entry = cellCasters_[at];
                        marks_[entry.index >> 6u] |= std::uint64_t{!Outside(entry.box)} << (entry.index & 63u);
                    }
                }
            }
        }
        return true;
    }

    // Whether caster `index`'s box is clearly outside the volume on a clip
    // axis (after Begin): beyond -1..1 by a margin far above the rounding
    // of the box and of the drawn matrices' products.
    bool Outside(std::size_t index) const { return Outside(boxes_[index]); }
    bool Outside(const Box &box) const {
        bool out = false;
        for (const glm::vec4 &row : rows_) {
            const float c = row.x * box[0] + row.y * box[1] + row.z * box[2] + row.w;
            const float e = std::fabs(row.x) * box[3] + std::fabs(row.y) * box[4] + std::fabs(row.z) * box[5];
            const float tolerance = 1.0e-3f + 1.0e-4f * (std::fabs(row.x * box[0]) + std::fabs(row.y * box[1]) +
                                                         std::fabs(row.z * box[2]) + std::fabs(row.w) + e);
            out = out | (c - e > 1.0f + tolerance) | (c + e < -1.0f - tolerance);
        }
        return out;
    }

    // Whether caster `index` is left out (after Begin): not in a bin the
    // volume covers, or Outside.
    bool LeftOut(std::size_t index) const {
        return (marks_[index >> 6u] & (std::uint64_t{1} << (index & 63u))) == 0u;
    }

    // Calls visit(index) for every caster kept, ascending (after Begin).
    template <class Visit>
    void ForEachKept(const Visit &visit) const {
        for (std::size_t word = 0u; word < marks_.size(); ++word) {
            std::uint64_t bits = marks_[word];
            while (bits != 0u) {
                visit(word * 64u + static_cast<std::size_t>(__builtin_ctzll(bits)));
                bits &= bits - 1u;
            }
        }
    }

private:
    static constexpr double MinCell = 16.0;
    static constexpr std::uint64_t MaxCellsPerCaster = 64u;
    // World units beyond any rounding of positions near (u, v) and extents
    // near `reach`, and beyond the margin of the test that decides whether
    // a caster draws (prepareShadowCasters: 1e-5 of w, a hundred-thousandth
    // of the volume's half width in world units). It need not cover
    // Outside's wider tolerance: a caster the bins leave out but Outside
    // would keep still lies outside the volume by more than that margin.
    static double Margin(double u, double v, double reach) {
        return 2.0 + 1.0e-3 * (std::abs(u) + std::abs(v) + reach);
    }
    std::uint32_t CellU(double u) const {
        return static_cast<std::uint32_t>(std::clamp(std::floor((u - lowU_) / cell_), 0.0,
                                                     static_cast<double>(cellsU_ - 1u)));
    }
    std::uint32_t CellV(double v) const {
        return static_cast<std::uint32_t>(std::clamp(std::floor((v - lowV_) / cell_), 0.0,
                                                     static_cast<double>(cellsV_ - 1u)));
    }

    std::vector<Box> boxes_;
    glm::dvec3 axisU_{1.0, 0.0, 0.0}, axisV_{0.0, 1.0, 0.0};
    double lowU_ = 0.0, lowV_ = 0.0, cell_ = MinCell;
    std::uint32_t cellsU_ = 0u, cellsV_ = 0u;
    struct Entry {
        std::uint32_t index;
        Box box;
    };
    std::vector<std::uint32_t> cellFirst_, always_;
    std::vector<Entry> cellCasters_;
    std::array<glm::vec4, 3> rows_{};
    std::vector<std::uint64_t> marks_;
};

}  // namespace foreverviewer
