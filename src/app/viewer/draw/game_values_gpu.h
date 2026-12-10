#pragma once

// The game windows' per-frame values made by the GPU (GameValuesGpu): for
// each kept draw it holds, the values of the camera (its clip matrix, the
// eye in its visual space, its fog row and its shadow maps' matrices) are
// written into the draw's slot words by a compute dispatch that runs before
// the frame's passes, in the native arithmetic's order (binary32, no fused
// operations). A dispatch is reserved before the draws that read its
// values (Reserve) and takes tasks until the commands holding it are
// submitted: then the next takes them (a kick submits outside passes only,
// so a pass's draws find theirs before them).

#include "app/vk/frame.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>

namespace foreverviewer {

namespace vk {
class Gpu;
}

class GameValuesGpu {
public:
    // What a task writes (each 4 words a register).
    enum Kind : std::uint32_t {
        // Project(model-view, a matrix): 4 registers (the clip matrix,
        // a shadow map's matrix).
        Project = 0u,
        // The view's eye through the visual's inverse world pose: 1 register.
        Eye = 1u,
        // The view's fog row of the model-view: 1 register.
        Fog = 2u,
        // The model-view's third row and Z translation: 1 register.
        Row = 3u,
        // A table entry's first `chain` registers (a value the same for
        // every draw of a view).
        Copy = 4u,
        // The deferred shadow mask's matrix (GbxVisualPw01Shadow of a mask
        // receiver): the entry `matrix` the projection, the next its two
        // rows' scales; 4 registers.
        Mask = 5u,
        // The clouds' projected UV rows: the draw's generated rows (after
        // its chain in its poses) through the entry's 6 cloud UV floats; 2
        // registers.
        Cloud = 6u,
        // Nothing (a task past the frame's room).
        None = 7u,
    };
    // A view: its pose (NativeVisualViewPose), its eye, its fog (mode 0:
    // none (0, 0, 0, 1); 1: exponential, `fogA` the scale; 2: linear,
    // `fogA` the inverse span, `fogB` the end).
    struct View {
        std::array<float, 12> pose{};
        std::array<float, 3> eye{};
        std::uint32_t fogMode = 0u;
        float fogA = 0.0f, fogB = 0.0f;
    };
    // A task: the words it writes (device address), the instance's poses
    // (device address: its inverse world pose, then the chain composed with
    // the view, innermost last), its view and matrix.
    struct Task {
        VkDeviceAddress destination = 0u;
        VkDeviceAddress poses = 0u;
        std::uint32_t kind = 0u, chain = 0u, view = 0u, matrix = 0u;
    };

    explicit GameValuesGpu(vk::Gpu &gpu);
    ~GameValuesGpu();
    GameValuesGpu(const GameValuesGpu &) = delete;
    GameValuesGpu &operator=(const GameValuesGpu &) = delete;

    // Records a dispatch here (ending the pass in progress, if any) unless
    // one is live; false when none can be (on a slot's lane, or the frame
    // holds no more).
    bool Reserve();
    // Whether tasks given now run before what is recorded next: a dispatch
    // recorded on this lane and nothing submitted since.
    bool Live() const;
    // The frame thread: a view and a matrix (their indices).
    std::uint32_t AddView(const View &view);
    std::uint32_t AddMatrix(const std::array<float, 16> &matrix);
    // Any thread: false when the frame holds no more.
    bool AddTasks(const Task *tasks, std::uint32_t count);
    // A window's tasks kept in its own buffer (StaticTask each), read
    // through a table of this frame's entries (AddWords: per requirement
    // its view, projection, constant and masks, after `stride` and the
    // clouds' place; then the clouds' entries): the frame thread, while
    // live. False when the dispatch holds no more.
    struct StaticTask {
        VkDeviceAddress destination = 0u;
        VkDeviceAddress poses = 0u;
        // Kind; chain; the requirement; for a mask, its size's place, for
        // a cloud, its material's.
        std::uint32_t kind = 0u, chain = 0u, requirement = 0u, selector = 0u;
    };
    bool AddJob(VkDeviceAddress tasks, std::uint32_t count, std::uint32_t tableWord);
    // The frame thread: words for this frame's table (~0u: no room).
    std::uint32_t AddWords(const std::uint32_t *words, std::uint32_t count);
    // The frame thread, once the tasks given are all in (before anything is
    // submitted): the live dispatch's count.
    void Publish();
    // Before the frame is submitted: the count and tables, flushed.
    void Finish();

private:
    vk::Gpu &gpu_;
    struct Slot {
        std::unique_ptr<vk::Arena> tasks, table;
    };
    std::array<Slot, vk::FramesInFlight> slots_;
    std::uint32_t slot_ = 0u;
    std::uint64_t reservedFrame_ = ~std::uint64_t(0);
    std::uint32_t reservedSubmissions_ = 0u;
    // The frame's dispatches so far; the live one's first task.
    std::uint32_t reservations_ = 0u, first_ = 0u, jobs_ = 0u, jobGroups_ = 0u;
    bool live_ = false;
    std::atomic<std::uint32_t> taskCount_{0u};
    std::uint32_t viewCount_ = 0u, matrixCount_ = 0u;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
};

}  // namespace foreverviewer
