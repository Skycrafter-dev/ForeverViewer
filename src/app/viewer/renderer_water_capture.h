#pragma once

// What a water capture's passes (Renderer::DrawWaterCapture) need of the
// frame Renderer::Draw draws: its state and the helpers Draw defines.

#include "app/viewer/function_ref.h"
#include "app/viewer/native_special_shader_queue.h"
#include "app/viewer/renderer.h"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace foreverviewer {

class DrawProfile;

struct Renderer::WaterCaptureFrame {
    using Instance = forevervalidator::experimental::PhysicsSandboxRenderInstance;
    using Instances = std::vector<const Instance *>;
    // Planes an instance's box is tested against (a range of them).
    struct Planes {
        const glm::vec4 *first = nullptr, *last = nullptr;
        template <typename Container>
        Planes(const Container &planes) : first(planes.data()), last(planes.data() + planes.size()) {}
        const glm::vec4 *begin() const { return first; }
        const glm::vec4 *end() const { return last; }
    };

    // The frame's state the captures read and change.
    WaterPassState &pass;
    FogState &fog;
    std::optional<std::vector<std::uint32_t>> &mipLevels;
    bool &nativeWorldPassActive;
    std::vector<NativeSpecialShaderQueueEntry> &worldSpecial412;
    // The captures drawn this frame and those kept from earlier frames.
    std::vector<std::pair<std::vector<std::uint32_t>, const WaterCapture *>> &drawnWaterCaptures;
    std::vector<std::vector<std::uint32_t>> &keptWaterCaptures;
    std::uint64_t &waterCaptureGroups;
    // The frame's values.
    DrawProfile *profile;
    const std::array<float, 12> &mainCameraLocation;
    const forevervalidator::experimental::PhysicsSandboxRenderWater &waterZone;
    const std::array<float, 4> &waterPlane;
    const std::vector<std::uint32_t> &mainMipLevels;
    std::vector<std::uint32_t> &activeMipLevels;
    const char *forcedMipLevel;
    std::uint32_t activeVehicleLod;
    const bool &mainSceneColorPass;
    const bool &useMainMipLevels;
    bool nativeMainRasterSupported;
    bool nativeWaterPassesSupported;
    bool worldGpuCulling;
    bool disableCaptureCulling;
    bool amortizeWaterCaptures;
    std::uint32_t keptCaptureFrames;
    bool waterCaptureCopies;
    bool reorderBackground;

    // Draw's helpers.
    FunctionRef<void(std::size_t, std::size_t, FunctionRef<void(std::size_t, std::size_t, std::size_t)>)>
            parallelChunks;
    FunctionRef<bool(const Instance &)> raceDrawEligible;
    FunctionRef<bool(const Instance &, bool *)> captureOmits;
    FunctionRef<bool(const Instance *, bool, Planes)> outsideFrustumPlanes;
    FunctionRef<void(const Instance &)> drawInstance;
    FunctionRef<void(const Instances &)> drawInstances;
    FunctionRef<void(const Instances &, FunctionRef<void(vk::DrawState &, const Instance &)>)> drawInstancesAfter;
    // A resident window of `master` (no tests on the GPU), `visible` the
    // frame's test.
    FunctionRef<void(ResidentMain &, vk::ResidentCommands *, std::uint64_t, const Instances &,
                     FunctionRef<bool(const Instance &)>)> drawResidentList;
    FunctionRef<void()> flushWaterMips;
    FunctionRef<void(WaterCapture &)> publishWaterCapture;
    FunctionRef<void()> resetUncoveredDepth;
};

}  // namespace foreverviewer
