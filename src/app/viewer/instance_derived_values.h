#pragma once

#include "app/viewer/native_world_specular.h"
#include "app/viewer/renderer.h"

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <array>
#include <cstddef>
#include <cstring>
#include <vector>

namespace foreverviewer {

// Values Draw derives per instance from its pose (and the light), which
// are the same every frame for static instances. Each entry keeps the input
// bits it was computed from and is recomputed when they change.
struct Renderer::InstanceDerivedValues {
    struct Specular {
        bool valid = false;
        std::array<float, 16> model{};
        std::array<float, 9> light{};
        NativeWorldSpecularFrame frame;
    };
    struct Inverse {
        bool valid = false;
        std::array<float, 16> model{};
        glm::mat4 inverse{1.0f};
    };
    std::vector<Specular> specular;
    std::vector<Inverse> inverse;

    // Entries for every instance up front: draws recorded on several
    // threads then only touch their own instance's.
    void Reserve(std::size_t instances) {
        if (specular.size() < instances) specular.resize(instances);
        if (inverse.size() < instances) inverse.resize(instances);
    }

    const NativeWorldSpecularFrame &SpecularFrame(std::size_t index, const glm::mat4 &model,
                                                  const glm::mat3 &light) {
        if (specular.size() <= index) specular.resize(index + 1u);
        Specular &entry = specular[index];
        if (!entry.valid ||
            std::memcmp(entry.model.data(), glm::value_ptr(model), sizeof entry.model) != 0 ||
            std::memcmp(entry.light.data(), glm::value_ptr(light), sizeof entry.light) != 0) {
            entry.frame = MakeNativeWorldSpecularFrame(model, light);
            std::memcpy(entry.model.data(), glm::value_ptr(model), sizeof entry.model);
            std::memcpy(entry.light.data(), glm::value_ptr(light), sizeof entry.light);
            entry.valid = true;
        }
        return entry.frame;
    }

    const glm::mat4 &InverseModel(std::size_t index, const glm::mat4 &model) {
        if (inverse.size() <= index) inverse.resize(index + 1u);
        Inverse &entry = inverse[index];
        if (!entry.valid ||
            std::memcmp(entry.model.data(), glm::value_ptr(model), sizeof entry.model) != 0) {
            entry.inverse = glm::inverse(model);
            std::memcpy(entry.model.data(), glm::value_ptr(model), sizeof entry.model);
            entry.valid = true;
        }
        return entry.inverse;
    }
};

}  // namespace foreverviewer
