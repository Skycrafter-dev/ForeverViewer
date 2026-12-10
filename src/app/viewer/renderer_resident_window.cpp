// A window of the scene's instances (resident windows): its exact
// visibility tests on the workers, then its game window draws it (or, an
// ordered window, its instances in order).

#include "app/viewer/renderer_resident_window.h"
#include "app/viewer/renderer.h"
#include "app/viewer/draw/instance_recording.h"
#include "app/viewer/frame/frame_scheduler.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>

namespace foreverviewer {
namespace sandbox = forevervalidator::experimental;

std::uint8_t Renderer::ResidentExactKept(ResidentWindowRun &win, std::size_t index) {
    return win.kept[index];
}

// An ordered window's instances in its order.
inline void Renderer::DrawResidentInOrder(ResidentWindowRun &win) {
    lists_.drawFrameLists.visibleInstances.clear();
    for (const std::uint32_t at : *win.order) {
        if (ResidentExactKept(win, at) != 0u) lists_.drawFrameLists.visibleInstances.push_back(win.master[at]);
    }
    DrawInstances(win.context, lists_.drawFrameLists.visibleInstances);
}

// The window's tests, in slices on the workers: per master entry 0 (not
// visible), 1 (visible, not drawable here) or 2 (visible and drawable).
void Renderer::StartResidentWindow(ResidentWindowRun &win) {
    win.dt0 = std::chrono::steady_clock::now();
    win.kept.assign(win.master.size(), 0u);
    win.context.scheduler.Chunks(win.master.size(), VisibleChunk, [&](std::size_t, std::size_t first, std::size_t last) {
        constexpr std::size_t Ahead = 16u;
        if (win.ahead != nullptr)
            for (std::size_t index = first; index < std::min(last, first + Ahead); ++index) (*win.ahead)(index);
        for (std::size_t index = first; index < last; ++index) {
            if (win.ahead != nullptr && index + Ahead < last) (*win.ahead)(index + Ahead);
            const auto &instance = *win.master[index];
            if (win.visibleAt != nullptr ? !(*win.visibleAt)(index) : !win.visible(instance)) continue;
            win.kept[index] = win.context.visibility.DrawEligible(instance) ? 2u : 1u;
        }
    });
    win.dt1 = std::chrono::steady_clock::now();
}

void Renderer::DrawResidentWindow(ResidentWindowRun &win) {
    StartResidentWindow(win);
    if (win.order != nullptr) {
        DrawResidentInOrder(win);
        return;
    }
    if (DrawGameWindow(win)) return;
    lists_.drawFrameLists.visibleInstances.clear();
    for (std::size_t index = 0u; index < win.master.size(); ++index) {
        if (ResidentExactKept(win, index) != 0u) lists_.drawFrameLists.visibleInstances.push_back(win.master[index]);
    }
    DrawInstances(win.context, lists_.drawFrameLists.visibleInstances);
}

void Renderer::DrawResidentMain(ResidentWindowFrame &frame, ResidentMain &resident, vk::DrawState &main,
                                std::uint64_t masterVersion, vk::ResidentCommands *commands, bool testsOnGpu,
                                const std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> &master,
                                InstanceTest visible, InstanceTest visibleButBox, InstanceTest boxed, bool fencesCulled,
                                const std::array<glm::vec4, 6u> *planes, const std::vector<std::uint8_t> *planeVisibility,
                                const std::vector<std::uint8_t> *branchRejected,
                                const std::vector<std::uint32_t> *order, const IndexTest *visibleAt,
                                const IndexHint *ahead) {
    const FrameContext &context = frame.context;
    const auto &windowProjection = context.pass.water.viewProjection != nullptr ? context.pass.water.capture->nativeProjection
            : context.pass.vdepCapture ? context.nativeVdepProjection : context.camera.nativeProjection;
    ResidentWindowRun win{frame, context, resident, main, masterVersion, commands, testsOnGpu, master,
                          visible, visibleButBox, boxed, fencesCulled, planes, planeVisibility, branchRejected, order, visibleAt, ahead,
                          lists_.drawFrameLists.visibleKept, windowProjection,
                          context.pass.water.viewProjection != nullptr ? *context.pass.water.view : context.camera.view,
                          context.pass.water.cameraPosition != nullptr ? *context.pass.water.cameraPosition
                                                                       : context.camera.position};
    DrawResidentWindow(win);
}

}  // namespace foreverviewer
