#pragma once

// Helpers renderer.cpp and the files of its stages share.

#include "app/viewer/native_untextured_vertex_material.h"
#include "app/vk/gpu.h"
#include "engine/rendering/native_function_shader_uv.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <glm/glm.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>

// Draw consults dozens of diagnostic switches every frame, some on every
// draw, and getenv scans the whole environment each time. Each call site
// reads its variable once; hosts set the environment before the first frame.
#define CACHED_GETENV(name)                                       \
    ([]() -> const char * {                                       \
        static const char *const cachedValue = std::getenv(name); \
        return cachedValue;                                       \
    }())

namespace foreverviewer {

// A render target of textures (0: none), as a GL framebuffer of them, at
// a mip level of the color.
inline vk::PassTarget TextureTarget(vk::Gpu &gpu, vk::TextureId color, vk::TextureId depth = 0u,
                             std::uint32_t colorLevel = 0u) {
    vk::PassTarget target;
    if (color != 0u) {
        target.colors[0] = &gpu.ImageOf(color);
        target.colorLevels[0] = colorLevel;
        target.colorCount = 1u;
    }
    if (depth != 0u) target.depth = &gpu.ImageOf(depth);
    return target;
}

inline bool HasRaceColorMaterialDefinition(
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material) {
    // A visual with only CPlugShaderApply's default SMaterial has no native
    // color pass. These nodes are used by collision helpers and authored
    // shadow-caster solids, but must remain eligible for the depth corpus.
    return !material.sourcePath.empty() || !material.modelPath.empty() ||
            !material.shaderPath.empty() || !material.bitmaps.empty() ||
            NativeUntexturedVertexColorMaterial(material);
}

inline glm::mat4 ToMatrix(const forevervalidator::experimental::PhysicsSandboxTransform &transform) {
    glm::mat4 result(1.0f);
    result[0] = glm::vec4(transform.basisX.x, transform.basisX.y,
                          transform.basisX.z, 0.0f);
    result[1] = glm::vec4(transform.basisY.x, transform.basisY.y,
                          transform.basisY.z, 0.0f);
    result[2] = glm::vec4(transform.basisZ.x, transform.basisZ.y,
                          transform.basisZ.z, 0.0f);
    result[3] = glm::vec4(transform.translation.x,
                          transform.translation.y,
                          transform.translation.z, 1.0f);
    return result;
}

// A CFuncShaderLayerUV's CFuncPlug phase runs on the scene adapter clock
// (race time plus the prestart), the clock the native material functions use.
inline std::array<float, 2u> BaySignAnimationWithPeriod(float period, std::uint32_t adapterTimeMs) {
    if (!(period > 0.0f)) return {0.0f, 0.0f};
    return {NativeFunctionShaderUv::TimePhase(adapterTimeMs, period), 0.0f};
}

// Whether the calling thread records draws for later frames (or another
// pass) than the main view's: see renderer.cpp's use.
inline bool &RecordingOffScene() {
    static thread_local bool recording = false;
    return recording;
}

}  // namespace foreverviewer
