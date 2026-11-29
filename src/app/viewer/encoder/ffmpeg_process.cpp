#include "app/viewer/encoder/ffmpeg_process.h"

#include <cstdio>
#include <cstdlib>

#if defined(_WIN32)
#include <windows.h>
#else
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace foreverviewer {
namespace encoder {
namespace {

#if defined(_WIN32)
// _popen routes through cmd.exe, so every argument that could contain a
// shell metacharacter (the VAAPI filter uses '|') must be quoted. Quoting
// everything except an explicitly safe character set keeps cmd from ever
// reparsing an argument.
bool ArgumentNeedsQuoting(const std::string &item) {
    if (item.empty()) {
        return true;
    }
    for (const char character : item) {
        const bool safe =
                (character >= 'a' && character <= 'z') ||
                (character >= 'A' && character <= 'Z') ||
                (character >= '0' && character <= '9') ||
                character == '/' || character == '.' || character == '_' ||
                character == '-' || character == ':' || character == '=' ||
                character == ',' || character == '+';
        if (!safe) {
            return true;
        }
    }
    return false;
}
#endif

} // namespace

std::string FfmpegBinaryName() {
    if (const char *forced = std::getenv("FOREVERVIEWER_FFMPEG")) {
        return forced;
    }
    return "ffmpeg";
}

FfmpegProcess::~FfmpegProcess() {
    if (pipe_ != nullptr && !closeAttempted_) {
        Finish(nullptr);
    }
}

bool FfmpegProcess::Start(const std::vector<std::string> &arguments,
                          std::string *error) {
    if (startAttempted()) {
        if (error != nullptr) {
            *error = "ffmpeg process already started";
        }
        return false;
    }
#if defined(_WIN32)
    std::string commandLine;
    for (const std::string &item : arguments) {
        if (!commandLine.empty()) {
            commandLine += ' ';
        }
        if (ArgumentNeedsQuoting(item)) {
            commandLine += '"' + item + '"';
        } else {
            commandLine += item;
        }
    }
    pipe_ = _popen(commandLine.c_str(), "wb");
    if (pipe_ == nullptr) {
        if (error != nullptr) {
            *error = "ffmpeg could not be started (\"" +
                     FfmpegBinaryName() +
                     "\"); is it installed and on PATH, or set "
                     "FOREVERVIEWER_FFMPEG?";
        }
        return false;
    }
#else
    // A dead ffmpeg must surface as a failed write, not kill the viewer.
    std::signal(SIGPIPE, SIG_IGN);

    int pipeFds[2];
    if (pipe(pipeFds) != 0) {
        if (error != nullptr) {
            *error = "ffmpeg process pipe could not be created";
        }
        return false;
    }
    const int readEnd = pipeFds[0];
    const int writeEnd = pipeFds[1];
    const pid_t child = fork();
    if (child < 0) {
        close(readEnd);
        close(writeEnd);
        if (error != nullptr) {
            *error = "ffmpeg process could not be forked";
        }
        return false;
    }
    if (child == 0) {
        close(writeEnd);
        if (dup2(readEnd, STDIN_FILENO) < 0) {
            _exit(126);
        }
        close(readEnd);
        std::vector<char *> argv;
        argv.reserve(arguments.size() + 1u);
        for (const std::string &item : arguments) {
            argv.push_back(const_cast<char *>(item.c_str()));
        }
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    close(readEnd);
    childProcess_ = static_cast<std::int64_t>(child);
    pipe_ = fdopen(writeEnd, "wb");
    if (pipe_ == nullptr) {
        close(writeEnd);
        if (error != nullptr) {
            *error = "ffmpeg process pipe could not be opened";
        }
        // Reap the child so it does not linger as a zombie.
        int status = 0;
        waitpid(child, &status, 0);
        childProcess_ = -1;
        return false;
    }
#endif
    closeAttempted_ = false;
    pendingError_.clear();
    return true;
}

bool FfmpegProcess::Write(const std::uint8_t *data, std::size_t size,
                          std::string *error) {
    if (pipe_ == nullptr || closeAttempted_) {
        if (error != nullptr) {
            *error = pendingError_.empty()
                     ? "ffmpeg process is not open" : pendingError_;
        }
        return false;
    }
    const std::uint8_t *cursor = data;
    std::size_t remaining = size;
    while (remaining > 0u) {
        const std::size_t written =
                std::fwrite(cursor, 1u, remaining, pipe_);
        if (written == 0u) {
            if (std::ferror(pipe_) != 0) {
                Finish(nullptr);
                if (error != nullptr) {
                    *error = pendingError_.empty()
                             ? "ffmpeg frame write failed" : pendingError_;
                }
                return false;
            }
            continue;
        }
        cursor += written;
        remaining -= written;
    }
    if (std::fflush(pipe_) != 0) {
        Finish(nullptr);
        if (error != nullptr) {
            *error = pendingError_.empty()
                     ? "ffmpeg frame write failed" : pendingError_;
        }
        return false;
    }
    return true;
}

bool FfmpegProcess::Finish(std::string *error) {
    if (closeAttempted_) {
        if (error != nullptr) {
            *error = pendingError_;
        }
        return pendingError_.empty();
    }
    closeAttempted_ = true;
    int status = 0;
    if (pipe_ != nullptr) {
#if defined(_WIN32)
        status = _pclose(pipe_);
#else
        std::fclose(pipe_);
        const pid_t child =
                static_cast<pid_t>(static_cast<std::int64_t>(childProcess_));
        if (child > 0) {
            waitpid(child, &status, 0);
        }
#endif
        pipe_ = nullptr;
    }
    if (status != 0) {
#if defined(_WIN32)
        pendingError_ = "ffmpeg exited with status " +
                std::to_string(status);
#else
        if (WIFEXITED(status)) {
            const int code = WEXITSTATUS(status);
            if (code == 127) {
                pendingError_ = "ffmpeg could not be started (\"" +
                        FfmpegBinaryName() + "\"); is it installed and on "
                        "PATH, or set FOREVERVIEWER_FFMPEG?";
            } else {
                pendingError_ = "ffmpeg exited early (status " +
                        std::to_string(code) + ")";
            }
        } else {
            pendingError_ = "ffmpeg terminated abnormally";
        }
#endif
    }
    if (error != nullptr) {
        *error = pendingError_;
    }
    return pendingError_.empty();
}

} // namespace encoder
} // namespace foreverviewer
