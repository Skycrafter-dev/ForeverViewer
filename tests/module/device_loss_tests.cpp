// A lost device (simulated: FOREVERVIEWER_VULKAN_LOSE_DEVICE=N makes the
// Nth queue submission report VK_ERROR_DEVICE_LOST): wherever it strikes
// (context, load, frame), calls fail with FVR_ERROR_DEVICE and keep
// failing, nothing hangs or crashes, teardown is clean, and a new context
// draws again.

#include "module_test.h"

#include <signal.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace fvt {
namespace {

constexpr std::uint32_t Width = 160u, Height = 90u;

const char *volatile stage = "start";

void Hung(int) {
    char message[160];
    const int length = std::snprintf(message, sizeof message, "FAIL: hung in %s\n", stage);
    if (length > 0) (void)!write(STDOUT_FILENO, message, static_cast<std::size_t>(length));
    _exit(Fail);
}

const char *ResultName(fvr_result result) {
    switch (result) {
    case FVR_OK: return "ok";
    case FVR_ERROR_DEVICE: return "device";
    case FVR_ERROR_LOAD: return "load";
    case FVR_ERROR_INTERNAL: return "internal";
    case FVR_ERROR_INSTALLATION: return "installation";
    default: return "other";
    }
}

struct Outcome {
    bool ok = true;        // every call behaved
    bool lost = false;     // the loss struck
    std::string where = "nowhere";
};

// A context whose Nth submission loses the device, used until it fails.
Outcome LoseAt(const Options &options, unsigned submission) {
    Outcome outcome;
    setenv("FOREVERVIEWER_VULKAN_LOSE_DEVICE", std::to_string(submission).c_str(), 1);
    // A result is fine when it is a success before the loss or
    // FVR_ERROR_DEVICE from the loss on.
    auto expect = [&](fvr_result result, const char *what) {
        if (result == FVR_OK && !outcome.lost) return true;
        if (result == FVR_ERROR_DEVICE) {
            if (!outcome.lost) outcome.where = what;
            outcome.lost = true;
            return true;
        }
        std::printf("  N=%u: %s returned %s (%d) %s: %s\n", submission, what, ResultName(result), result,
                    outcome.lost ? "after the loss" : "before any loss", fvr_last_error());
        outcome.ok = false;
        return false;
    };
    fvr_context_desc desc = ContextDesc(options);
    fvr_context context = nullptr;
    stage = "fvr_context_create";
    if (!expect(fvr_context_create(&desc, &context), "context") || context == nullptr) {
        unsetenv("FOREVERVIEWER_VULKAN_LOSE_DEVICE");
        return outcome;
    }
    fvr_target target = nullptr;
    fvr_target_desc targetDesc = FVR_INIT(fvr_target_desc);
    targetDesc.width = Width;
    targetDesc.height = Height;
    stage = "fvr_target_create";
    expect(fvr_target_create(context, &targetDesc, &target), "target");
    fvr_scene scene = nullptr;
    const fvr_blocks_desc blocks = ShowroomDesc();
    stage = "fvr_scene_load_blocks";
    expect(fvr_scene_load_blocks(context, &blocks, &scene), "load");
    const fvr_vehicle car = ShowroomCarPose();
    std::vector<unsigned char> pixels(Width * Height * 4u);
    for (int frame = 0; scene != nullptr && target != nullptr && frame < 8; ++frame) {
        const fvr_view view = ShowroomView(frame, &car);
        stage = "fvr_render";
        expect(fvr_render(scene, target, &view, nullptr), "render");
        stage = "fvr_target_read_pixels";
        expect(fvr_target_read_pixels(target, FVR_FORMAT_RGBA8, pixels.data(), pixels.size(), 0u), "read_pixels");
    }
    if (outcome.lost && scene != nullptr && target != nullptr) {
        // Still lost: no call pretends to work.
        const fvr_view view = ShowroomView(0, &car);
        stage = "fvr_render after the loss";
        const fvr_result again = fvr_render(scene, target, &view, nullptr);
        if (again != FVR_ERROR_DEVICE) {
            std::printf("  N=%u: render after the loss returned %s\n", submission, ResultName(again));
            outcome.ok = false;
        }
    }
    stage = "fvr_context_wait_idle";
    const fvr_result idle = fvr_context_wait_idle(context);
    if (idle != FVR_OK && idle != FVR_ERROR_DEVICE) outcome.ok = false;
    stage = "teardown";
    fvr_scene_destroy(scene);
    fvr_target_destroy(target);
    fvr_context_destroy(context);
    unsetenv("FOREVERVIEWER_VULKAN_LOSE_DEVICE");
    return outcome;
}

int DeviceLoss(const Options &options) {
    if (options.packs.empty()) return Skipped("no installation (--packs)");
    signal(SIGALRM, Hung);
    alarm(55u);
    // First an ordinary context: the showroom draws (and its light map is
    // cached for the runs below).
    {
        fvr::Context context;
        if (const int opened = OpenContext(options, 0u, &context); opened != Pass) return opened;
        stage = "warm-up";
        fvr::Scene scene = LoadShowroom(context);
        if (!FVT_CHECK(scene)) return Fail;
    }
    // Losses early on strike the context or the load. Double N until one
    // lands past the load, then narrow down to one inside the frames.
    bool ok = true;
    int struck = 0, inFrames = 0;
    auto run = [&](unsigned submission) {
        const Outcome outcome = LoseAt(options, submission);
        std::printf("lose at submission %4u: %s, lost in %s\n", submission, outcome.ok ? "clean" : "WRONG",
                    outcome.lost ? outcome.where.c_str() : "nothing (not reached)");
        ok = ok && outcome.ok;
        struck += outcome.lost ? 1 : 0;
        const bool frame = outcome.lost && (outcome.where == "render" || outcome.where == "read_pixels");
        inFrames += frame ? 1 : 0;
        return !outcome.lost ? 1 : frame ? 0 : -1; // past the run, in a frame, before the frames
    };
    unsigned before = 0u, after = 1u;
    int where = -1;
    while (ok && where < 0 && after < 100000u) {
        where = run(after);
        if (where < 0) before = after, after *= 2u;
    }
    while (ok && where != 0 && after - before > 1u) {
        const unsigned middle = before + (after - before) / 2u;
        where = run(middle);
        if (where < 0) before = middle;
        else if (where > 0) after = middle;
    }
    // Recovery: a new context on the same device draws.
    stage = "recovery";
    fvr::Context context;
    if (const int opened = OpenContext(options, 0u, &context); opened != Pass) return Failed("no context after losses");
    fvr::Scene scene = LoadShowroom(context);
    fvr::Target target = fvr::Target::Create(context, Width, Height);
    const fvr_vehicle car = ShowroomCarPose();
    const fvr_view view = ShowroomView(0, &car);
    Image frame;
    const bool recovered = FVT_CHECK(scene) && FVT_CHECK(target) && FVT_CHECK(scene.Render(target, view)) &&
                           ReadFrame(target.Get(), Width, Height, &frame) && FVT_CHECK(Lit(frame) > 0.2);
    std::printf("losses struck %d times (%d in frames); new context draws: %s\n", struck, inFrames,
                recovered ? "yes" : "NO");
    ok = ok && recovered && FVT_CHECK(struck >= 3) && FVT_CHECK(inFrames >= 1);
    alarm(0u);
    return ok ? Pass : Failed("device loss handling");
}
FVT_CASE("device-loss", DeviceLoss, "a lost device fails calls cleanly; a new context works");

} // namespace
} // namespace fvt
