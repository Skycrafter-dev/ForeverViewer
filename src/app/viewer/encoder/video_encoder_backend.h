#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "app/viewer/encoder/encoder_args.h"

namespace foreverviewer {
namespace encoder {

// Outcome of encoder selection: the chosen encoder, how it was chosen, and
// one log line per failed probe candidate (empty for forced/software).
struct EncoderSelection {
    std::string encoder;
    std::string vaapiDevice;
    bool probed = false;
    std::vector<std::string> log;

    // "h264_vaapi (/dev/dri/renderD128)" or the plain encoder name.
    std::string DisplayName() const;
};

struct EncoderRequest {
    std::string outputPath;
    int width = 0;
    int height = 0;
    int fps = 60;
    Container container = Container::Mp4;
    // Empty or "auto" probes the platform chain; any other accepted name
    // (see ResolveForcedEncoder) locks one encoder with no fallback.
    std::string forcedEncoder;
};

// Isolated encoding backend: raw top-down RGB24 frames in, an MP4/WebM
// file out. No GL, sandbox, or FFmpeg library dependencies — the ffmpeg
// CLI subprocess is the entire engine, which keeps GPL x264 at arm's
// length and makes the interface portable to Windows unchanged.
class VideoEncoderBackend {
public:
    virtual ~VideoEncoderBackend() = default;

    // width/height must be positive and even (yuv420p) and fps >= 1.
    virtual bool Open(const EncoderRequest &request, std::string *error) = 0;
    // rgbTopDown: width*height*3 bytes, first row = top row.
    virtual bool WriteFrame(const std::uint8_t *rgbTopDown,
                            std::string *error) = 0;
    // Finalizes the container; must be called once after Open.
    virtual bool Close(std::string *error) = 0;

    virtual int width() const = 0;
    virtual int height() const = 0;
    virtual const EncoderSelection &selection() const = 0;
};

std::unique_ptr<VideoEncoderBackend> CreateFfmpegEncoderBackend();

} // namespace encoder
} // namespace foreverviewer
