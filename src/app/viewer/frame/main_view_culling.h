#pragma once

// The main view's culling of world geometry this frame: the high-MIP
// branches the camera rejects, the world planes' visibility and each
// instance's tested result. Workers test instances concurrently: the
// per-instance and per-branch results are atomics.

#include "engine/rendering/native_visual_transform.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace foreverviewer {

// FOREVERVIEWER_BRANCH_FILTER: 1 (default) the high-MIP branch and leaf tests
// (main view and shadow cascades) are decided in binary64 where clearly so
// (FilteredRejected), 0 never, "check" both ways (aborting where they differ;
// branches).
inline int MainBranchFilterMode() {
    static const int mode = [] {
        const char *value = std::getenv("FOREVERVIEWER_BRANCH_FILTER");
        return value == nullptr ? 1 : std::strcmp(value, "check") == 0 ? 2 : std::strcmp(value, "0") != 0 ? 1 : 0;
    }();
    return mode;
}

struct MainViewCulling {
    // FOREVERVIEWER_NO_SCENE_CULLING, FOREVERVIEWER_NO_FENCE_CULLING.
    bool disableScene = false;
    bool disableFence = false;
    // Per instance, whether the plane cull scene keeps it (empty without one).
    std::vector<std::uint8_t> worldPlaneVisibility;
    NativeVisualTransform::Pose viewPose{};
    // Branches tested only when asked (lazily, each once: branchKnown, 0
    // untested, 1 kept, 2 rejected), else all up front, each instance of
    // the rejected ones marked in highMipBranchRejected.
    bool lazyBranches = false;
    std::vector<std::uint8_t> highMipBranchRejected;
    std::vector<std::atomic<std::uint8_t>> branchKnown;
    // Each instance's result, once tested (0 untested, 1 kept, 2 rejected).
    std::vector<std::atomic<std::uint8_t>> worldRejection;
    // The main opaque test's result per instance, once made (0 untested,
    // 1 visible, 2 not): the pre-pass windows and the main window share it.
    std::vector<std::atomic<std::uint8_t>> opaqueVisible;
};

}  // namespace foreverviewer
