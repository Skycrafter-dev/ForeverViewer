#pragma once

// FOREVERVIEWER_VK_SUBMIT_STATS=N prints, every N retired frames, how the
// GPU and the submitting thread overlapped: GPU busy time per frame (from
// timestamps at the start and end of each submission), GPU idle time
// between frames and between a frame's submissions, the CPU's waits for
// the GPU by place, wall time per frame and submissions per frame, and the
// longest a submitted command buffer of the frame thread ran.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace foreverviewer::vk {

// Where the submitting thread waited for the GPU; Submit counts the time
// spent ending and submitting command buffers, Acquire and Present the
// swapchain calls.
enum class GpuWait : std::uint8_t { BeginFrame, Flush, WaitFor, Query, Submit, Acquire, Present, Count };

class SubmitStats {
public:
    // Every how many frames to report; 0 when off.
    static std::uint32_t Interval() {
        static const std::uint32_t interval = [] {
            const char *value = std::getenv("FOREVERVIEWER_VK_SUBMIT_STATS");
            return value != nullptr ? static_cast<std::uint32_t>(std::max(1, std::atoi(value))) : 0u;
        }();
        return interval;
    }

    static double NowMs() {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch())
                .count();
    }

    void Wait(GpuWait place, double ms) { waitMs_[static_cast<std::size_t>(place)] += ms; }

    // Device ticks to the CPU's steady clock: cpuMs - gpuMs at one instant
    // (calibrated timestamps), for the latency from a frame's last
    // submission to its end on the GPU.
    void Calibrate(double cpuMinusGpuMs) {
        offsetMs_ = cpuMinusGpuMs;
        calibrated_ = true;
    }
    bool NeedsCalibration() const { return !calibrated_; }
    static double TicksToMs(std::uint64_t ticks, double periodNs) {
        return static_cast<double>(ticks) * periodNs * 1.0e-6;
    }

    // A retired frame: the begin and end timestamps (device ticks) of its
    // timed submissions in order (pairs), and how many it submitted.
    void Retired(const std::vector<std::uint64_t> &times, std::uint32_t submissions, std::uint32_t bits,
                 double periodNs, std::uint32_t passes, std::uint32_t segments, double lastSubmitCpuMs) {
        const auto pairs = static_cast<std::uint32_t>(times.size() / 2u);
        passes_ += passes;
        segments_ += segments;
        const std::uint64_t mask = bits >= 64u ? ~std::uint64_t(0) : (std::uint64_t(1) << bits) - 1u;
        const auto ms = [&](std::uint64_t from, std::uint64_t to) {
            return static_cast<double>((to - from) & mask) * periodNs * 1.0e-6;
        };
        if (pairs != 0u) {
            for (std::uint32_t index = 0u; index < pairs; ++index) {
                const double part = ms(times[2u * index], times[2u * index + 1u]);
                busyMs_ += part;
                longestMs_ = std::max(longestMs_, part);
                if (index != 0u) insideMs_ += ms(times[2u * index - 1u], times[2u * index]);
            }
            if (haveLast_) {
                const double gap = ms(lastEnd_, times[0]);
                // A gap past a second is a pause (loading, a drain), not idling.
                if (gap < 1000.0) betweenMs_ += gap;
            }
            lastEnd_ = times[2u * pairs - 1u];
            haveLast_ = true;
            if (calibrated_) {
                latencyMs_ += TicksToMs(lastEnd_, periodNs) + offsetMs_ - lastSubmitCpuMs;
                ++latencies_;
            }
        }
        submissions_ += submissions;
        const double now = NowMs();
        if (frames_ == 0u) startMs_ = now;
        if (++frames_ <= Interval()) return;
        const double n = static_cast<double>(frames_);
        const double wallMs = (now - startMs_) / (n - 1.0);
        const auto wait = [&](GpuWait place) { return waitMs_[static_cast<std::size_t>(place)] / n; };
        std::fprintf(stderr,
                     "vk submit: %.0f frames, wall %.3f ms (%.1f fps) gpu busy %.3f idle-between %.3f "
                     "idle-inside %.3f latency %.3f | cpu waits begin %.3f flush %.3f waitfor %.3f query %.3f "
                     "acquire %.3f, submitting %.3f present %.3f | per frame %.2f submits %.0f passes %.0f "
                     "segments | longest part %.3f ms\n",
                     n, wallMs, 1000.0 / wallMs, busyMs_ / n, betweenMs_ / n, insideMs_ / n,
                     latencies_ != 0u ? latencyMs_ / static_cast<double>(latencies_) : -1.0,
                     wait(GpuWait::BeginFrame), wait(GpuWait::Flush), wait(GpuWait::WaitFor), wait(GpuWait::Query),
                     wait(GpuWait::Acquire), wait(GpuWait::Submit), wait(GpuWait::Present),
                     static_cast<double>(submissions_) / n, static_cast<double>(passes_) / n,
                     static_cast<double>(segments_) / n, longestMs_);
        const SubmitStats kept = *this;
        *this = SubmitStats{};
        haveLast_ = kept.haveLast_;
        lastEnd_ = kept.lastEnd_;
        frames_ = 0u;
    }

private:
    std::uint32_t frames_ = 0u;
    std::uint64_t submissions_ = 0u;
    std::uint64_t passes_ = 0u, segments_ = 0u;
    double startMs_ = 0.0;
    double busyMs_ = 0.0, betweenMs_ = 0.0, insideMs_ = 0.0, longestMs_ = 0.0;
    std::array<double, static_cast<std::size_t>(GpuWait::Count)> waitMs_{};
    bool haveLast_ = false;
    bool calibrated_ = false;
    double offsetMs_ = 0.0;
    double latencyMs_ = 0.0;
    std::uint32_t latencies_ = 0u;
    std::uint64_t lastEnd_ = 0u;
};

}  // namespace foreverviewer::vk
