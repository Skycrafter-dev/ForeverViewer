#include "app/viewer/encoder/video_encoder_backend.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <vector>

#include "app/viewer/encoder/ffmpeg_process.h"

namespace foreverviewer {
namespace encoder {
namespace {

constexpr int ProbeFrameCount = 4;

std::string CandidateLabel(const EncoderCandidate &candidate) {
    if (candidate.encoder == "h264_vaapi" && !candidate.vaapiDevice.empty()) {
        return candidate.encoder + " (" + candidate.vaapiDevice + ")";
    }
    return candidate.encoder;
}

EncoderArgOptions ArgOptionsFromRequest(const EncoderRequest &request) {
    EncoderArgOptions options;
    options.width = request.width;
    options.height = request.height;
    options.fps = request.fps;
    options.container = request.container;
    if (const char *extra = std::getenv("FOREVERVIEWER_VIDEO_FFMPEG_EXTRA")) {
        options.extraArguments = SplitExtraArguments(extra);
    }
    return options;
}

// Runs a few zero frames through each candidate's exact encode pipeline
// into the null muxer and keeps the first that exits cleanly. A probe is
// the only reliable availability test: an encoder listed by
// `ffmpeg -encoders` may still lack a driver or device at runtime. The
// probe runs once per Open (one export per process), so no caching.
EncoderSelection ProbeEncoderChain(const std::vector<EncoderCandidate> &candidates,
                                   const EncoderArgOptions &options) {
    EncoderSelection selection;
    selection.probed = true;
    const std::vector<std::uint8_t> frame(
            static_cast<std::size_t>(options.width) * options.height * 3u, 0u);
    for (const EncoderCandidate &candidate : candidates) {
        std::vector<std::string> arguments = BuildProbeArguments(
                candidate, options, ProbeFrameCount);
        arguments.insert(arguments.begin(), FfmpegBinaryName());
        FfmpegProcess probe;
        std::string error;
        bool ok = probe.Start(arguments, &error);
        for (int frameIndex = 0; ok && frameIndex < ProbeFrameCount;
             ++frameIndex) {
            ok = probe.Write(frame.data(), frame.size(), &error);
        }
        if (ok) {
            ok = probe.Finish(&error);
        }
        if (ok) {
            selection.encoder = candidate.encoder;
            selection.vaapiDevice = candidate.vaapiDevice;
            return selection;
        }
        selection.log.push_back(CandidateLabel(candidate) + ": " +
                                (error.empty() ? "probe failed" : error));
    }
    return selection;
}

class FfmpegEncoderBackend final : public VideoEncoderBackend {
public:
    bool Open(const EncoderRequest &request, std::string *error) override;
    bool WriteFrame(const std::uint8_t *rgbTopDown,
                    std::string *error) override;
    bool Close(std::string *error) override;

    int width() const override { return width_; }
    int height() const override { return height_; }
    const EncoderSelection &selection() const override { return selection_; }

private:
    FfmpegProcess process_;
    int width_ = 0;
    int height_ = 0;
    EncoderSelection selection_;
};

bool FfmpegEncoderBackend::Open(const EncoderRequest &request,
                                std::string *error) {
    if (process_.startAttempted()) {
        if (error != nullptr) {
            *error = "video encoder already open";
        }
        return false;
    }
    if (request.width <= 0 || request.height <= 0) {
        if (error != nullptr) {
            *error = "video dimensions must be positive";
        }
        return false;
    }
    if ((request.width % 2) != 0 || (request.height % 2) != 0) {
        if (error != nullptr) {
            *error = "video dimensions must be even for yuv420p (pass even "
                     "--width/--height)";
        }
        return false;
    }
    if (request.fps < 1) {
        if (error != nullptr) {
            *error = "video fps must be at least 1";
        }
        return false;
    }
    const std::filesystem::path output(request.outputPath);
    if (request.outputPath.empty() ||
        (!output.parent_path().empty() &&
         !std::filesystem::exists(output.parent_path()))) {
        if (error != nullptr) {
            *error = "video output directory does not exist: " +
                     output.parent_path().string();
        }
        return false;
    }

    const EncoderArgOptions options = ArgOptionsFromRequest(request);
    EncoderCandidate candidate;
    if (request.container == Container::Webm) {
        // VP9 has no hardware candidates in this chain; no probe needed.
        candidate.encoder = "libvpx-vp9";
    } else {
        const ForcedEncoderResolution forced =
                ResolveForcedEncoder(request.forcedEncoder);
        if (!forced.error.empty()) {
            if (error != nullptr) {
                *error = "unknown video encoder '" + request.forcedEncoder +
                         "' (" + forced.error + ")";
            }
            return false;
        }
        if (!forced.autoSelect) {
            candidate = forced.candidate;
        } else {
            selection_ = ProbeEncoderChain(AutoEncoderCandidates(), options);
            if (selection_.encoder.empty()) {
                if (error != nullptr) {
                    *error = "no usable video encoder (ffmpeg \"" +
                             FfmpegBinaryName() + "\")";
                    for (const std::string &line : selection_.log) {
                        *error += "; " + line;
                    }
                }
                return false;
            }
            candidate.encoder = selection_.encoder;
            candidate.vaapiDevice = selection_.vaapiDevice;
        }
    }

    if (selection_.encoder.empty()) {
        selection_.encoder = candidate.encoder;
        selection_.vaapiDevice = candidate.vaapiDevice;
        selection_.probed = false;
    }
    std::vector<std::string> arguments = BuildEncodeArguments(
            candidate, options, request.outputPath);
    arguments.insert(arguments.begin(), FfmpegBinaryName());
    if (!process_.Start(arguments, error)) {
        width_ = 0;
        height_ = 0;
        selection_ = EncoderSelection{};
        return false;
    }
    width_ = request.width;
    height_ = request.height;
    return true;
}

bool FfmpegEncoderBackend::WriteFrame(const std::uint8_t *rgbTopDown,
                                      std::string *error) {
    if (!process_.startAttempted()) {
        if (error != nullptr) {
            *error = "video encoder is not open";
        }
        return false;
    }
    const std::size_t frameBytes =
            static_cast<std::size_t>(width_) * height_ * 3u;
    return process_.Write(rgbTopDown, frameBytes, error);
}

bool FfmpegEncoderBackend::Close(std::string *error) {
    if (!process_.startAttempted()) {
        if (error != nullptr) {
            *error = "video encoder is not open";
        }
        return false;
    }
    return process_.Finish(error);
}

} // namespace

std::string EncoderSelection::DisplayName() const {
    if (encoder == "h264_vaapi" && !vaapiDevice.empty()) {
        return encoder + " (" + vaapiDevice + ")";
    }
    return encoder;
}

std::unique_ptr<VideoEncoderBackend> CreateFfmpegEncoderBackend() {
    return std::unique_ptr<VideoEncoderBackend>(new FfmpegEncoderBackend());
}

} // namespace encoder
} // namespace foreverviewer
