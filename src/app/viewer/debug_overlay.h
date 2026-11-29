#pragma once

// A debug overlay drawn over the finished frame: fps, frame-thread CPU and
// GPU milliseconds, a graph of the last frames' times and, in its second
// mode, the GPU milliseconds of each stage and the slowest passes
// (vk::GpuProfile, which the mode turns on) next to their CPU milliseconds
// on the frame thread (DrawProfile, which follows the GPU profile).
//
// One streamed draw per frame from the frame ring; glyphs come from a font
// built into the program (debug_overlay_font.h), so it needs no game data.

#include "app/vk/gpu.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace foreverviewer {

class DebugOverlay {
public:
    enum class Mode : std::uint8_t {
        Off,
        Timing,  // fps, CPU/GPU ms, frame-time graph
        Passes,  // and GPU ms per stage and pass
    };

    DebugOverlay() = default;
    ~DebugOverlay();
    DebugOverlay(const DebugOverlay &) = delete;
    DebugOverlay &operator=(const DebugOverlay &) = delete;

    // FOREVERVIEWER_OVERLAY=1 (timing) or 2 (passes) sets the first mode.
    static Mode ModeFromEnvironment();

    bool Build(vk::Gpu &gpu, std::string *error);
    void Release();

    Mode CurrentMode() const { return mode_; }
    void SetMode(Mode mode);
    // Off -> Timing -> Passes -> Off.
    void CycleMode();
    // A line of context under the timings (present mode, map...).
    void SetInfo(std::string info) { info_ = std::move(info); }

    // Every frame (shown or not), as the frame's CPU work begins.
    void BeginFrame();
    // Draws into the current target, `width` x `height` pixels, with the
    // state saved and restored around it. Ends the frame's CPU time.
    void Draw(vk::DrawState &ds, int width, int height);
    // After the frame was submitted and presented.
    void FrameFinished();

private:
    struct Vertex {
        float x, y;  // pixels from the top left
        float u, v;  // atlas texels; u < 0: solid
        std::uint32_t color;  // RGBA8
    };
    struct Sample {
        float frameMs = 0.0f;   // wall time between frame starts
        float cpuMs = 0.0f;     // frame thread, frame start to overlay (wall)
        float threadMs = 0.0f;  // the same in the thread's CPU time
        float gpuMs = 0.0f;     // GPU time of the frame retired last
        float presentMs = 0.0f; // overlay to the frame submitted and presented
    };
    static constexpr std::size_t History = 240u;

    void Rect(float x, float y, float width, float height, std::uint32_t color);
    // Returns the x after the text.
    float Text(float x, float y, std::string_view text, std::uint32_t color);
    void DrawGraph(float x, float y, float width, float height);
    void DrawStages(float x, float y, float width, std::size_t maxPasses);
    void UpdateSummary();

    vk::Gpu *gpu_ = nullptr;
    std::unique_ptr<vk::Program> program_;
    vk::Constant fontSlot_;
    vk::Constant viewportSlot_;
    vk::Constant scaleSlot_;
    vk::VertexInputState vertexInput_;
    vk::TextureId font_ = 0u;
    Mode mode_ = Mode::Off;
    float scale_ = 1.0f;
    std::string info_;
    std::vector<Vertex> vertices_;

    std::array<Sample, History> samples_{};
    std::size_t sampleCount_ = 0u;
    std::size_t next_ = 0u;
    std::chrono::steady_clock::time_point frameStart_{};
    std::chrono::steady_clock::time_point drawn_{};
    double threadStartMs_ = 0.0;
    bool started_ = false;
    // Shown values, refreshed a few times a second so they can be read.
    std::chrono::steady_clock::time_point summaryTime_{};
    struct Summary {
        double fps = 0.0, frameMs = 0.0, p99Ms = 0.0, worstMs = 0.0, cpuMs = 0.0, threadMs = 0.0, gpuMs = 0.0, presentMs = 0.0,
               appMs = 0.0;
    } summary_;
};

}  // namespace foreverviewer
