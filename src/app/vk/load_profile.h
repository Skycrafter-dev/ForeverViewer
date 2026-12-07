#pragma once

// FOREVERVIEWER_LOAD_PROFILE=1 times the phases of loading a map: each
// phase's wall milliseconds (summed over calls, and over threads for phases
// that run on several), with a call count. LoadProfile::Print writes the
// table and clears it. Without the variable every call is one test of a
// cached flag.

#if defined(__EMSCRIPTEN__) || defined(__linux__)
#include <malloc.h>
#endif
#include <cstdio>
#include <cstdlib>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

namespace foreverviewer {

class LoadProfile {
public:
    using Clock = std::chrono::steady_clock;

    static bool Enabled() {
        static const bool enabled = std::getenv("FOREVERVIEWER_LOAD_PROFILE") != nullptr;
        return enabled;
    }

    static void Add(const std::string &phase, double ms, long count = 1) {
        if (!Enabled()) return;
        State &state = Get();
        std::lock_guard<std::mutex> lock(state.mutex);
        for (Entry &entry : state.entries) {
            if (entry.phase == phase) {
                entry.ms += ms;
                entry.count += count;
                return;
            }
        }
        state.entries.push_back({phase, ms, count});
    }

    static double Since(Clock::time_point start) {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }

    static void Print(std::FILE *out, const char *title) {
        if (!Enabled()) return;
        State &state = Get();
        std::lock_guard<std::mutex> lock(state.mutex);
        std::fprintf(out, "load profile: %s\n", title);
        for (const Entry &entry : state.entries) {
            std::fprintf(out, "  %-34s %9.1f ms  x%ld\n", entry.phase.c_str(), entry.ms, entry.count);
        }
        state.entries.clear();
    }

private:
    struct Entry {
        std::string phase;
        double ms = 0.0;
        long count = 0;
    };
    struct State {
        std::mutex mutex;
        std::vector<Entry> entries;
    };
    static State &Get() {
        static State state;
        return state;
    }
};

// Times a scope as one phase.
class LoadPhase {
public:
    explicit LoadPhase(const char *phase) : phase_(LoadProfile::Enabled() ? phase : nullptr) {
        if (phase_ != nullptr) start_ = LoadProfile::Clock::now();
    }
    ~LoadPhase() {
        if (phase_ != nullptr) LoadProfile::Add(phase_, LoadProfile::Since(start_));
    }
    LoadPhase(const LoadPhase &) = delete;
    LoadPhase &operator=(const LoadPhase &) = delete;

private:
    const char *phase_;
    LoadProfile::Clock::time_point start_;
};

// Consecutive phases of one function: Next(name) ends the phase that began
// at the previous mark (or construction) under `prefix/name`.
// The last load mark passed (memory diagnostics).
inline std::atomic<const char *> &LastLoadMark() {
    static std::atomic<const char *> mark{""};
    return mark;
}

class LoadMarks {
public:
    explicit LoadMarks(const char *prefix) : prefix_(prefix), start_(LoadProfile::Clock::now()) {}
    void Next(const char *name) {
        static const bool memory = std::getenv("FVW_MEMORY_LOG") != nullptr;
#if defined(__EMSCRIPTEN__) || defined(__linux__)
        if (memory) {
            std::fprintf(stderr, "MARK %s/%s in use %.0f MB\n", prefix_, name,
                         static_cast<double>(mallinfo().uordblks) / 1048576.0);
            LastLoadMark().store(name);
        }
#endif
        if (!LoadProfile::Enabled()) return;
        const auto now = LoadProfile::Clock::now();
        LoadProfile::Add(std::string(prefix_) + "/" + name,
                         std::chrono::duration<double, std::milli>(now - start_).count());
        start_ = now;
    }

private:
    const char *prefix_;
    LoadProfile::Clock::time_point start_;
};

}  // namespace foreverviewer
