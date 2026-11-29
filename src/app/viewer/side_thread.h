// One thread that runs a job of the frame thread's at a time, beside it:
// Start(job) hands it over, Wait() returns once it ran (rethrowing what it
// threw). OnSideThread() tells code running there that it is.
#pragma once

#include <condition_variable>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace foreverviewer {

class SideThread {
public:
    SideThread() : thread_([this] { Loop(); }) {}
    ~SideThread() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        thread_.join();
    }
    SideThread(const SideThread &) = delete;
    SideThread &operator=(const SideThread &) = delete;

    void Start(std::function<void()> job) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            job_ = std::move(job);
            running_ = true;
        }
        wake_.notify_all();
    }
    void Wait() {
        std::unique_lock<std::mutex> lock(mutex_);
        done_.wait(lock, [this] { return !running_; });
        if (error_) std::rethrow_exception(std::exchange(error_, nullptr));
    }
    bool Running() {
        std::lock_guard<std::mutex> lock(mutex_);
        return running_;
    }
    static bool OnSideThread() { return Flag(); }

private:
    static bool &Flag() {
        static thread_local bool flag = false;
        return flag;
    }
    void Loop() {
        Flag() = true;
        std::unique_lock<std::mutex> lock(mutex_);
        for (;;) {
            wake_.wait(lock, [this] { return stop_ || (running_ && job_); });
            if (stop_) return;
            std::function<void()> job = std::move(job_);
            job_ = nullptr;
            lock.unlock();
            std::exception_ptr error;
            try {
                job();
            } catch (...) {
                error = std::current_exception();
            }
            lock.lock();
            error_ = error;
            running_ = false;
            done_.notify_all();
        }
    }
    std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable done_;
    std::function<void()> job_;
    std::exception_ptr error_;
    bool running_ = false;
    bool stop_ = false;
    std::thread thread_;
};

}  // namespace foreverviewer
