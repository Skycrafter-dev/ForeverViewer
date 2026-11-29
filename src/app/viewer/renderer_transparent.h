#pragma once

// What the transparent and additive lists (Renderer::DrawTransparent) need
// of the frame Renderer::Draw draws.

#include "app/viewer/function_ref.h"
#include "app/viewer/native_world_render_state.h"
#include "app/viewer/renderer.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace foreverviewer {

struct Renderer::TransparentFrame {
    using Instance = forevervalidator::experimental::PhysicsSandboxRenderInstance;
    using Instances = std::vector<const Instance *>;
    using StateView = forevervalidator::experimental::PhysicsSandboxStateView;

    // The frame's lists (the classification's, sorted).
    const Instances &transparent, &vehicleDistance, &additive, &vehicleAdditive, &alphaAdditive,
            &vehicleAlphaAdditive;
    // Instances the real-key queue drew.
    const std::vector<std::uint8_t> &mainRealSelected;
    // The frame's state they change, and scratch.
    bool &localVehicleCameraPass;
    bool &nativeWorldPassActive;
    Instances &windowInstances;
    // The vehicle particles drawn after them.
    const StateView &effectsState;
    const StateView *particleEmitterState;
    bool deferStandardParticles;
    const forevervalidator::camera::RaceCameraOutput *vehicleCamera;
    const glm::mat4 &viewProjection, &vehicleViewProjection;
    const glm::vec3 &vehicleCameraRight, &vehicleCameraUp, &vehicleCameraPosition;
    bool fixedFunctionFog;
    const glm::vec3 &fixedFunctionFogColor;

    // Draw's helpers.
    FunctionRef<const NativeWorldRenderState *(const Instance &)> nativeWorldBinding;
    FunctionRef<bool(const Instance &)> mainWorldPlaneRejected;
    FunctionRef<void(const Instance &)> drawInstance;
    FunctionRef<void(const Instances &)> drawInstances;
    // A resident window of `master` (no tests on the GPU), `visible` the
    // frame's test.
    FunctionRef<void(ResidentMain &, vk::ResidentCommands *, std::uint64_t, const Instances &,
                     FunctionRef<bool(const Instance &)>)> drawResidentList;
    // The same in an order of the frame's (see DrawResidentWindow).
    FunctionRef<void(ResidentMain &, vk::ResidentCommands *, std::uint64_t, const Instances &,
                     FunctionRef<bool(const Instance &)>, const std::vector<std::uint32_t> &)> drawResidentOrdered;
    // Whether an instance is drawn by the real-key queue's rules.
    FunctionRef<bool(const Instance &)> mainRealKey;
};

}  // namespace foreverviewer
