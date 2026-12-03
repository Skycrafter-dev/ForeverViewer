#include "app/viewer/renderer_internals.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace foreverviewer {


// Per scene, a grid in X and Z of the lights a corpus may select (not
// the vehicles', with a radius), each in the cells its radius box
// covers: a query returns, in order, every such light whose box
// reaches a corpus box's cells, which the tests then select from.
void Renderer::UpdateLightGrid() {
    if (lightGridScene_ != scene_.get() || lightGridCount_ != scene_->lights.size()) {
        lightGridScene_ = scene_.get();
        lightGridCount_ = scene_->lights.size();
        lightGridStarts_.clear();
        lightGridIndices_.clear();
        glm::vec2 minimum(std::numeric_limits<float>::max()), maximum(std::numeric_limits<float>::lowest());
        std::size_t gridded = 0u;
        for (const auto &light : scene_->lights) {
            if (light.dynamicVehicle || !(light.radius > 0.0f) || !std::isfinite(light.radius)) continue;
            minimum = glm::min(minimum, glm::vec2(light.position.x - light.radius, light.position.z - light.radius));
            maximum = glm::max(maximum, glm::vec2(light.position.x + light.radius, light.position.z + light.radius));
            ++gridded;
        }
        if (gridded >= 16u && glm::all(glm::lessThan(minimum, maximum))) {
            constexpr int Cells = 64;
            lightGridOrigin_ = minimum;
            lightGridCellSize_ = glm::max((maximum - minimum) / static_cast<float>(Cells), glm::vec2(1.0f));
            lightGridDimensions_ = glm::ivec2(glm::ceil((maximum - minimum) / lightGridCellSize_)) + 1;
            std::vector<std::vector<std::uint32_t>> cells(
                    static_cast<std::size_t>(lightGridDimensions_.x) * lightGridDimensions_.y);
            for (std::size_t index = 0u; index < scene_->lights.size(); ++index) {
                const auto &light = scene_->lights[index];
                if (light.dynamicVehicle || !(light.radius > 0.0f) || !std::isfinite(light.radius)) continue;
                const glm::ivec2 first = lightGridCell(glm::vec2(light.position.x - light.radius,
                                                                 light.position.z - light.radius));
                const glm::ivec2 last = lightGridCell(glm::vec2(light.position.x + light.radius,
                                                                light.position.z + light.radius));
                for (int z = first.y; z <= last.y; ++z) {
                    for (int x = first.x; x <= last.x; ++x) {
                        cells[static_cast<std::size_t>(z) * lightGridDimensions_.x + x].push_back(
                                static_cast<std::uint32_t>(index));
                    }
                }
            }
            lightGridStarts_.push_back(0u);
            for (const auto &cell : cells) {
                lightGridIndices_.insert(lightGridIndices_.end(), cell.begin(), cell.end());
                lightGridStarts_.push_back(static_cast<std::uint32_t>(lightGridIndices_.size()));
            }
        }
    }
}

}  // namespace foreverviewer
