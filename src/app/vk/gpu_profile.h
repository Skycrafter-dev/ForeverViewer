#pragma once

// GPU time per stage and per pass, from timestamps.
//
// FOREVERVIEWER_GPU_PROFILE=N prints, every N frames, the mean GPU
// milliseconds of each stage of the frame (the renderer names stages with
// Stage(), as its CPU draw profile marks them) and of each pass in it.
// Timestamps are written at the bottom of the pipe on the frame's primary
// command buffer: at the frame's start and end, around every pass, and at
// each stage mark outside a pass. Each interval between two timestamps
// counts once: a pass's to that pass (and to the stage it began in), the
// others (copies, compute, barriers between passes) to "outside" in the
// stage they end in. The parts add up to the frame's GPU time. Gaps
// between the frame's submissions (the GPU waiting for the next part) count
// as idle, apart from the stages.
//
// Without the variable only the frame's and its submissions' start and end
// timestamps are written (Context::LastFrameGpuMs, LastFrameGpuSpanMs),
// unless Enable() turns the profile on at run time (the debug overlay):
// then Latest() holds the means, nothing printed.

#include <atomic>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace foreverviewer::vk {

class Frame;
class Pass;

class GpuProfile {
public:
    // The profile, or null when FOREVERVIEWER_GPU_PROFILE is unset and
    // Enable has not turned it on.
    static GpuProfile *Get() {
        static const bool fromEnvironment = InitFromEnvironment();
        (void)fromEnvironment;
        return active_.load(std::memory_order_relaxed);
    }
    // Turns the profile on or off between frames (always on with the
    // variable). Without the variable, means cover `windowFrames` frames.
    static void Enable(bool enable, int windowFrames = 30);
    // "WxH attachments(format,load)" of a pass.
    static std::string PassLabel(const Pass &pass);

    // The means of the last completed window of frames.
    struct Entry {
        std::string name;
        double ms = 0.0;
        double passes = 0.0;
        double draws = 0.0;
        double vertices = 0.0, primitives = 0.0, clipped = 0.0, fragments = 0.0;
        double segments = 0.0;  // secondary command buffers the pass executes
    };
    struct Snapshot {
        std::uint64_t serial = 0u;  // counts windows
        int frames = 0;
        double frameMs = 0.0;  // first to last timestamp
        double idleMs = 0.0;   // of which between submissions
        std::vector<Entry> stages;  // in frame order
        std::vector<Entry> passes;  // slowest first, "stage | label"
    };
    const Snapshot &Latest() const { return latest_; }

    // Names the stage that ends here (everything since the previous mark).
    void Stage(const char *stage);

    // Frame hooks.
    void FrameStarted(Frame &frame);
    void PassBegan(Frame &frame, const Pass &pass);
    void PassEnded(Frame &frame, const Pass &pass);
    void FrameEnding(Frame &frame);
    // A submission of the frame ends or the next begins at `query`: the
    // time between them is the GPU waiting for the frame's next part.
    void Submission(Frame &frame, std::uint32_t query, bool begin);
    void FrameRetired(Frame &frame, const std::vector<std::uint64_t> &results, std::uint64_t mask,
                      double periodNs);

    struct Event {
        enum Kind : std::uint8_t { Start, PassBegin, PassEnd, Mark, End, SubmitEnd, SubmitBegin } kind = Start;
        std::uint32_t query = ~0u;   // ~0: no timestamp (a mark inside a pass)
        const char *stage = nullptr; // marks
        std::string label;           // passes
        std::uint64_t draws = 0u;    // pass ends
        std::uint32_t segments = 0u; // pass ends: secondary command buffers
        std::uint32_t statistics = ~0u;  // pass ends: the frame's statistics query
    };

private:
    struct Totals {
        double ms = 0.0;
        double count = 0.0;
        double draws = 0.0;
        double segments = 0.0;
        // Pipeline statistics (FOREVERVIEWER_GPU_STATS): vertex shader
        // invocations, primitives into and out of clipping, fragments.
        double vertices = 0.0, primitives = 0.0, clipped = 0.0, fragments = 0.0;
        std::uint32_t order = 0u;
        bool seen = false;
    };
    static bool InitFromEnvironment();
    static GpuProfile &Instance();
    void Write(Frame &frame, Event event);
    void Report();

    static std::atomic<GpuProfile *> active_;
    bool print_ = false;
    int reportEvery_ = 120;
    int frames_ = 0;
    double frameMs_ = 0.0;
    double idleMs_ = 0.0;
    Frame *current_ = nullptr;
    std::map<std::string, Totals> stages_;
    std::map<std::string, Totals> passes_;
    std::uint32_t order_ = 0u;
    Snapshot latest_;
};

}  // namespace foreverviewer::vk
