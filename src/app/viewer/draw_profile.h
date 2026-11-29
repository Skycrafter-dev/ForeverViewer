#ifndef FOREVERVIEWER_DRAW_PROFILE_H
#define FOREVERVIEWER_DRAW_PROFILE_H

// FOREVERVIEWER_FRAME_PROFILE=N prints, every N frames, the mean CPU
// milliseconds of each stage Draw passed through, and how often per frame
// each counted event happened in it. The thread column is the frame
// thread's CPU time (POSIX), less than cpu where it slept: waiting for
// workers past their spin, or for the GPU. Without the variable every call
// is a test of a null pointer. On Linux the instr column is the frame
// thread's user-mode instructions retired (thousands), which a loaded
// machine does not inflate as it does times.
//
// FOREVERVIEWER_GPU_PROFILE=N also enables the marks: each names the GPU
// stage that ends there (vk::GpuProfile), with or without the CPU report.
//
// FOREVERVIEWER_INSTANCE_STATS (with the CPU report) counts per stage the
// draws ("idraws"), those repeating the previous draw's mesh and state
// ("iadjacent") and the distinct mesh+state keys ("idistinct"); see
// vk::DrawState::TakeInstanceStats.


#include "app/vk/gpu.h"
#include "app/vk/gpu_profile.h"
#include "app/vk/state_audit.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <utility>
#include <vector>

#if defined(__linux__)
#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace foreverviewer {

class DrawProfile {
public:
    static DrawProfile *Get() {
        static DrawProfile *const cpu = []() -> DrawProfile * {
            const char *value = std::getenv("FOREVERVIEWER_FRAME_PROFILE");
            if (value == nullptr) return nullptr;
            static DrawProfile instance;
            instance.reportEvery_ = std::max(1, std::atoi(value));
            return &instance;
        }();
        if (cpu != nullptr) return cpu;
        // While the GPU profile is on (it can be turned on at run time) or
        // the state audit (its stages are the marks): the marks, and CPU
        // means kept for Latest() without a report.
        if (vk::GpuProfile::Get() == nullptr && !vk::StateAudit::On()) return nullptr;
        static DrawProfile *const marks = [] {
            static DrawProfile instance;
            instance.reportEvery_ = 30;
            instance.print_ = false;
            return &instance;
        }();
        return marks;
    }

    // CPU ms per stage, means of the last report's frames.
    struct StageMs {
        const char *name;
        double cpuMs;
        double threadMs;
    };
    const std::vector<StageMs> &Latest() const { return latest_; }

    void BeginFrame() {
        // What drew after the previous frame's last mark (and before the
        // first frame) is its own stage.
        vk::StateAudit::Stage("frame-start");
        if (reportEvery_ == 0) return;
        Frame &frame = frames_[frameIndex_ % FramesInFlight];
        frame.names.clear();
        frame.cpuMs.clear();
        frame.threadMs.clear();
        frame.instructions.clear();
        if (print_) OpenCounter();
        frame.open = true;
        pendingCounts_.clear();
        Record(frame, nullptr);
    }

    // Counts an event in the stage in progress.
    void Count(const char *event, long amount = 1) {
        if (reportEvery_ == 0) return;
        for (auto &pending : pendingCounts_) {
            if (pending.first == event) {
                pending.second += amount;
                return;
            }
        }
        pendingCounts_.emplace_back(event, amount);
    }

    // Ends the stage named by `stage`, which began at the previous mark.
    void Mark(const char *stage) {
        if (vk::GpuProfile *gpu = vk::GpuProfile::Get()) gpu->Stage(stage);
        vk::StateAudit::Stage(stage);
        if (reportEvery_ == 0) return;
        Frame &frame = frames_[frameIndex_ % FramesInFlight];
        if (!frame.open) return;
        Record(frame, stage);
        vk::DrawState::InstanceStats instanceStats;
        if (vk::DrawState::TakeInstanceStats(&instanceStats) && instanceStats.draws != 0) {
            Count("idraws", instanceStats.draws);
            Count("iadjacent", instanceStats.adjacent);
            Count("idistinct", instanceStats.distinct);
            Count("i-attr", instanceStats.anyAttributes);
            Count("i-offs", instanceStats.anyOffsets);
            Count("i-large", instanceStats.anyLarge);
        }
        Totals &totals = Stage(stage);
        for (const auto &pending : pendingCounts_) {
            bool found = false;
            for (auto &count : totals.counts) {
                if (count.first == pending.first) {
                    count.second += static_cast<double>(pending.second);
                    found = true;
                }
            }
            if (!found) {
                totals.counts.emplace_back(
                        pending.first, static_cast<double>(pending.second));
            }
        }
        pendingCounts_.clear();
    }

    void EndFrame() {
        if (reportEvery_ == 0) return;
        Frame &frame = frames_[frameIndex_ % FramesInFlight];
        if (!frame.open) return;
        frame.open = false;
        for (std::size_t index = 1u; index < frame.names.size(); ++index) {
            Totals &totals = Stage(frame.names[index]);
            totals.cpuMs += frame.cpuMs[index] - frame.cpuMs[index - 1u];
            totals.threadMs += frame.threadMs[index] - frame.threadMs[index - 1u];
            totals.instructions += frame.instructions[index] - frame.instructions[index - 1u];
        }
        ++frameIndex_;
        if (reportEvery_ == 1 && !frame.cpuMs.empty())
            std::fprintf(stderr, "draw profile span %.9f %.9f\n",
                    frame.cpuMs.front() * 0.001, frame.cpuMs.back() * 0.001);
        if (++framesSinceReport_ >= reportEvery_) Report();
    }

private:
    static constexpr std::size_t FramesInFlight = 4u;
    static constexpr std::size_t MaximumMarks = 64u;

    struct Frame {
        std::vector<const char *> names;
        std::vector<double> cpuMs;
        std::vector<double> threadMs;
        std::vector<double> instructions;
        bool open = false;
    };
    struct Totals {
        const char *name = nullptr;
        double cpuMs = 0.0;
        double threadMs = 0.0;
        double instructions = 0.0;
        std::vector<std::pair<const char *, double>> counts;
    };

    static double NowMs() {
        return std::chrono::duration<double, std::milli>(
                       std::chrono::steady_clock::now().time_since_epoch())
                .count();
    }
    static double ThreadMs() {
#if defined(CLOCK_THREAD_CPUTIME_ID)
        timespec time{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time);
        return static_cast<double>(time.tv_sec) * 1.0e3 + static_cast<double>(time.tv_nsec) / 1.0e6;
#else
        return 0.0;
#endif
    }

    void Record(Frame &frame, const char *stage) {
        if (frame.names.size() >= MaximumMarks) return;
        frame.names.push_back(stage);
        frame.cpuMs.push_back(NowMs());
        frame.threadMs.push_back(ThreadMs());
        frame.instructions.push_back(Instructions());
    }

    // A user-mode instruction counter on the thread that draws.
    void OpenCounter() {
#if defined(__linux__)
        if (counterOpened_) return;
        counterOpened_ = true;
        perf_event_attr attributes{};
        attributes.size = sizeof attributes;
        attributes.type = PERF_TYPE_HARDWARE;
        attributes.config = PERF_COUNT_HW_INSTRUCTIONS;
        attributes.exclude_kernel = 1;
        attributes.exclude_hv = 1;
        counter_ = static_cast<int>(syscall(SYS_perf_event_open, &attributes, 0, -1, -1, 0));
#endif
    }
    double Instructions() const {
#if defined(__linux__)
        std::uint64_t value = 0u;
        if (counter_ >= 0 && read(counter_, &value, sizeof value) == sizeof value)
            return static_cast<double>(value) * 1.0e-3;
#endif
        return 0.0;
    }

    Totals &Stage(const char *name) {
        for (Totals &totals : stages_) {
            if (totals.name == name) return totals;
        }
        stages_.push_back({name});
        return stages_.back();
    }

    void Report() {
        double cpu = 0.0;
        double thread = 0.0;
        double instructions = 0.0;
        latest_.clear();
        if (print_) {
            std::fprintf(stderr, "draw profile, mean ms over %d frames:\n",
                         framesSinceReport_);
        }
        for (Totals &totals : stages_) {
            const double cpuMean = totals.cpuMs / framesSinceReport_;
            const double threadMean = totals.threadMs / framesSinceReport_;
            const double instructionMean = totals.instructions / framesSinceReport_;
            cpu += cpuMean;
            thread += threadMean;
            instructions += instructionMean;
            latest_.push_back({totals.name, cpuMean, threadMean});
            if (print_) {
                std::fprintf(stderr, "  %-26s cpu %7.3f  thread %7.3f  instr %8.0f", totals.name, cpuMean,
                             threadMean, instructionMean);
            }
            for (auto &count : totals.counts) {
                if (print_) std::fprintf(stderr, "  %s %.0f", count.first, count.second / framesSinceReport_);
                count.second = 0.0;
            }
            if (print_) std::fprintf(stderr, "\n");
            totals.cpuMs = 0.0;
            totals.threadMs = 0.0;
            totals.instructions = 0.0;
        }
        if (print_) {
            std::fprintf(stderr, "  %-26s cpu %7.3f  thread %7.3f  instr %8.0f\n", "total", cpu, thread,
                         instructions);
        }
        framesSinceReport_ = 0;
    }

    std::array<Frame, FramesInFlight> frames_{};
    std::vector<Totals> stages_;
    std::vector<std::pair<const char *, long>> pendingCounts_;
    std::size_t frameIndex_ = 0u;
    int reportEvery_ = 120;
    bool print_ = true;
    int framesSinceReport_ = 0;
    std::vector<StageMs> latest_;
    bool counterOpened_ = false;
    int counter_ = -1;
};

}  // namespace foreverviewer

#endif
