#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace foreverviewer {
namespace encoder {

// An ffmpeg subprocess fed raw frames on stdin. POSIX implementation uses
// fork/execvp (no shell); the Windows implementation uses _popen. A dead
// ffmpeg surfaces as a failed Write, not a killed viewer.
class FfmpegProcess {
public:
    FfmpegProcess() = default;
    ~FfmpegProcess();
    FfmpegProcess(const FfmpegProcess &) = delete;
    FfmpegProcess &operator=(const FfmpegProcess &) = delete;

    // arguments[0] must be the ffmpeg binary to run (the caller resolves
    // it through FfmpegBinaryName()).
    bool Start(const std::vector<std::string> &arguments, std::string *error);
    bool Write(const std::uint8_t *data, std::size_t size, std::string *error);
    // Closes stdin (letting ffmpeg finalize its output) and checks the exit
    // status. Must be called once after a successful Start; safe to call
    // after an error, in which case the remembered error is returned.
    bool Finish(std::string *error);

    bool startAttempted() const { return pipe_ != nullptr || closeAttempted_; }

private:
    std::FILE *pipe_ = nullptr;
    bool closeAttempted_ = false;
    // POSIX child pid (pid_t stored as int64 to keep the header system-free).
    std::int64_t childProcess_ = -1;
    std::string pendingError_;
};

// $FOREVERVIEWER_FFMPEG if set, else "ffmpeg" from PATH.
std::string FfmpegBinaryName();

} // namespace encoder
} // namespace foreverviewer
