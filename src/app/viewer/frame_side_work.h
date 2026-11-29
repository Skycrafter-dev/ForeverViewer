#ifndef FOREVERVIEWER_FRAME_SIDE_WORK_H
#define FOREVERVIEWER_FRAME_SIDE_WORK_H

// Frame-thread steps that may run early. A window's last jobs often run on
// the draw workers while the frame thread, out of jobs to take, waits for
// them; steps added here run in that wait (RenderWorkers::WaitAllWhile),
// in the order added, and Finish runs the ones that did not before their
// results are read.
//
// A step must read nothing that changes between Add and Finish, and the
// workers' jobs of the batches in between must not touch what it writes:
// a step is the same computation moved earlier in time, on the same
// thread, in the same order with the other steps.
// FOREVERVIEWER_SIDE_WORK=0 runs every step at its Finish; =check tells
// the callers (Check) to also compute the steps' results where they ran
// before and abort on any difference.

#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace foreverviewer {

class FrameSideWork {
public:
    static constexpr std::size_t MaxSteps = 8u;

    // Adds step (an object that outlives its Finish) and returns its number.
    template <class Step>
    std::size_t Add(const Step &step) {
        if (count_ == MaxSteps) throw std::logic_error("Too many frame side steps");
        steps_[count_].object = &step;
        steps_[count_].call = [](const void *object) { (*static_cast<const Step *>(object))(); };
        return count_++;
    }
    // Runs the next step not run yet, where steps may run early; false when
    // there is none.
    bool RunNext() {
        if (!Early() || next_ == count_) return false;
        RunOne();
        return true;
    }
    // Runs the steps up to `step` that did not run yet.
    void Finish(std::size_t step) {
        while (next_ <= step && next_ < count_) RunOne();
    }
    // True while a step runs (it must not start a batch of its own: one is
    // in flight when it runs early).
    bool Running() const { return running_; }

    static bool Check() {
        static const bool check = [] {
            const char *value = std::getenv("FOREVERVIEWER_SIDE_WORK");
            return value != nullptr && std::strcmp(value, "check") == 0;
        }();
        return check;
    }

private:
    struct Entry {
        const void *object = nullptr;
        void (*call)(const void *) = nullptr;
    };

    static bool Early() {
        static const bool early = [] {
            const char *value = std::getenv("FOREVERVIEWER_SIDE_WORK");
            return value == nullptr || std::strcmp(value, "0") != 0;
        }();
        return early;
    }

    void RunOne() {
        // Marked run first: a step that throws is not run again.
        const Entry entry = steps_[next_++];
        running_ = true;
        struct Done {
            bool &running;
            ~Done() { running = false; }
        } done{running_};
        entry.call(entry.object);
    }

    Entry steps_[MaxSteps];
    std::size_t count_ = 0u;
    std::size_t next_ = 0u;
    bool running_ = false;
};

}  // namespace foreverviewer

#endif
