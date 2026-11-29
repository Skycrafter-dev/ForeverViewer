#pragma once

// Writes RGBA frames to an H.264 MP4 file: OpenH264 encodes, minimp4
// muxes. Small and self-contained, so a release needs no ffmpeg.

#include <memory>
#include <string>

namespace forevertas_module {

class VideoWriter {
public:
    VideoWriter();
    ~VideoWriter();
    VideoWriter(const VideoWriter &) = delete;
    VideoWriter &operator=(const VideoWriter &) = delete;

    // width and height must be even.
    bool Open(const std::string &path, int width, int height,
              int framesPerSecond, int bitrateKbps, std::string *error);
    // rgba: width * height pixels, top row first.
    bool Write(const unsigned char *rgba, std::string *error);
    bool Close(std::string *error);

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace forevertas_module
