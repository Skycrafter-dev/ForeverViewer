#pragma once

// A range of clip planes (a, b, c, d: inside where ax + by + cz + d >= 0)
// an instance's box is tested against.

#include <glm/glm.hpp>

namespace foreverviewer {

struct PlaneRange {
    const glm::vec4 *first = nullptr, *last = nullptr;
    template <typename Container>
    PlaneRange(const Container &planes) : first(planes.data()), last(planes.data() + planes.size()) {}
    const glm::vec4 *begin() const { return first; }
    const glm::vec4 *end() const { return last; }
};

}  // namespace foreverviewer
