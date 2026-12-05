#pragma once

#include "app/viewer/capture_camera_argument.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <forevervalidator/camera.h>
#include <forevervalidator/experimental/physics_sandbox.h>

#include "app/viewer/encoder/video_encoder_backend.h"
#include "app/viewer/renderer.h"

namespace foreverviewer {

// Thin holder over the isolated ffmpeg encoder backend
// (encoder/video_encoder_backend.h); no GL code and no subprocess code
// live here.
class VideoEncoder {
public:
    using Container = encoder::Container;

    VideoEncoder() = default;
    ~VideoEncoder();
    VideoEncoder(const VideoEncoder &) = delete;
    VideoEncoder &operator=(const VideoEncoder &) = delete;

    // width/height must be positive and even (yuv420p) and fps >= 1. The
    // ffmpeg binary is resolved from $FOREVERVIEWER_FFMPEG, else "ffmpeg"
    // from PATH. forcedEncoder is empty/"auto" (probe GPU chains and fall
    // back to software) or one of the names accepted by
    // encoder::ResolveForcedEncoder. Extra encoder arguments can be
    // injected through $FOREVERVIEWER_VIDEO_FFMPEG_EXTRA (whitespace
    // separated).
    bool Open(const std::string &outputPath, int width, int height, int fps,
              Container container, const std::string &forcedEncoder,
              std::string *error);
    // rgbTopDown: width*height*3 bytes, first row = top row.
    bool WriteFrame(const std::uint8_t *rgbTopDown, std::string *error);
    // Closes stdin (letting ffmpeg finalize the container) and checks the
    // exit status. Must be called once; safe to call after an error, in
    // which case the remembered error is returned.
    bool Close(std::string *error);

    int width() const;
    int height() const;
    // Which encoder was selected (and the probe fallback log) for
    // reporting; valid after a successful Open.
    const encoder::EncoderSelection &selection() const;

private:
    std::unique_ptr<encoder::VideoEncoderBackend> backend_;
};

struct VideoCaptureSettings {
    std::string outputPath;
    std::string framesDir;      // empty = no debug PPM dump
    int fps = 60;
    bool webm = false;          // false = mp4
    std::string encoder;        // empty = auto GPU/CPU selection
    // Diagnostics: race-time camera poses replacing the race camera's
    // (--capture-camera-history), e.g. a recording of the original game's.
    const CaptureCameraHistory *cameraHistory = nullptr;
};

namespace camera = forevervalidator::camera;
namespace sandbox = forevervalidator::experimental;

// Offline deterministic rendering of one replay into a video file through
// the headless renderer. Consumes the shared viewer session state prepared
// by main(). Returns the process exit code: 0 on success, 11 on simulation
// failure and 12 on render/encode failure (matching main.cpp's codes).
int RunVideoCapture(
        const VideoCaptureSettings &settings,
        sandbox::PhysicsSandbox &session,
        sandbox::PhysicsSandboxStateView state,
        const sandbox::PhysicsSandboxStateView &countdownState,
        const sandbox::PhysicsSandboxStateView &countdownCameraTargetState,
        const sandbox::PhysicsSandboxStateView &startingWheelContact,
        camera::RaceCameraSession &raceCamera,
        std::uint32_t prestartDurationMs,
        Renderer &renderer);

} // namespace foreverviewer
