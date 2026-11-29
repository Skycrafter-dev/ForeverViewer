#pragma once

#include "native_world_visual_location.h"

namespace foreverviewer {

struct NativeShadowCasterLight {
    std::uint32_t volumeFlags = 0u;
    bool positional = false;
    // CHmsCorpusLight::GetDirection (0055c200), not a normalized camera axis
    // or the opposite direction-to-light vector used by some GL adapters.
    std::array<float, 3> direction{};
    float extraBias = 0.0f;
};

struct NativeShadowPhysicalSource {
    NativeWorldObjectVisual visual;
    std::uint32_t shaderFlags = 0u;
    bool packed = false;
};

// Physical RenderStaticGridVisual providers are distinct from high-MIP tree
// callbacks. A flattened instance cannot represent two physical registrations.
inline std::vector<std::optional<NativeShadowPhysicalSource>> BuildNativeShadowPhysicalSources(
        const NativeWorldPlaneCullScene &scene) {
    std::vector<std::optional<NativeShadowPhysicalSource>> result(scene.instanceCount);
    std::vector<bool> seen(scene.instanceCount, false);
    const auto append = [&](const NativeWorldPlaneCullObject &object) {
        for (const auto index : object.sourceInstanceIndices) {
            if (index >= result.size()) continue;
            if (seen[index]) {
                result[index].reset();
            } else if (object.visual && object.sourceShaderFlags) {
                result[index] = NativeShadowPhysicalSource{
                        *object.visual, *object.sourceShaderFlags, object.packed};
            }
            seen[index] = true;
        }
    };
    for (const auto &object : scene.outside) append(object);
    for (const auto &cell : scene.cells)
        for (const auto &object : cell) append(object);
    return result;
}

inline std::optional<NativeWorldVisualLocation> BuildNativeShadowCasterSceneLocation(
        const NativeWorldObjectVisual &visual, const NativeVisualTransform::Pose &camera,
        std::uint32_t sourceShaderFlags, const NativeShadowCasterLight &light) {
    auto result = BuildNativeWorldVisualLocation(visual, camera);
    if (!result) return std::nullopt;
    // Shadow_RenderCaster (009ae954..009ae9f3) restores the delayed location,
    // then tests the volume, light kind and ORIGINAL tree shader, not its
    // forced depth shader. Even zero bias takes the recomposition branch.
    if ((light.volumeFlags & 8u) != 0u && !light.positional &&
            (sourceShaderFlags & 0x10000u) != 0u) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const float offset = static_cast<float>(NativeFloat::Multiply(light.extraBias, light.direction[axis]));
            result->world[9 + axis] = static_cast<float>(NativeFloat::Add(offset, result->world[9 + axis]));
        }
        result->modelView = NativeVisualTransform::Compose(result->world, camera);
    }
    return result;
}

} // namespace foreverviewer
