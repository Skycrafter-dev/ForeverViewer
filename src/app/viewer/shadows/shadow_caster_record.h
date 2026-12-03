#pragma once

// A directional shadow caster as the shadow pass draws it.

#include "app/viewer/renderer.h"

namespace foreverviewer {

// A caster the selection loop admitted, with the decisions its draw uses.
struct Renderer::ShadowCasterRecord {
    const forevervalidator::experimental::PhysicsSandboxRenderInstance *instance = nullptr;
    // Set for physical shadow geometry only.
    const NativeShadowPhysicalSource *physicalSource = nullptr;
    std::uint32_t sourceShaderFlags = 0u;
    bool packed = false;
    bool retained = false;
    bool sprite = false;
    bool cullDisabled = false;
    // No alpha test: drawn through shadowOpaqueProgram_ when there is one.
    bool opaque = false;
    // In the base cascade, a caster outside the static casters' copy:
    // one whose geometry may leave its box (the map is drawn whole), one
    // whose depth may change in its box, or one that stays put.
    enum : std::uint8_t { BaseRedraw, BaseMoving, BaseStable } baseKind = BaseRedraw;
    // Whether the base cascade may keep it in the static casters' copy
    // (with the static copy enabled), whether its plane sources decide
    // its visibility and whether the light interaction planes test it.
    bool staticEligible = false;
    bool sourcesVisibility = false;
    bool planeTested = false;
    std::array<std::int32_t, 4> baseRect{};
    // Its scene instance's index and, when plane tested, its light
    // interaction box (center, half extents), so the per-frame visibility
    // test reads the record alone.
    std::uint32_t sceneIndex = 0u;
    std::uint32_t meshIndex = 0u;
    std::array<float, 6> planeBox{};
};

}  // namespace foreverviewer
