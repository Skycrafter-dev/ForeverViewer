#pragma once

// Bink videos (adverts, screens) decoded frame by frame for video textures.
// Decoding uses FFmpeg; a build without it (FOREVERVIEWER_WITH_FFMPEG off)
// opens no video and the textures keep their still image.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace foreverviewer {

// Milliseconds on the renderer's video clock.
using VideoClock = std::uint32_t (*)();

class VideoPlayback {
public:
    ~VideoPlayback();
    VideoPlayback(const VideoPlayback &) = delete;
    VideoPlayback &operator=(const VideoPlayback &) = delete;

    static std::shared_ptr<VideoPlayback> Open(
            const std::filesystem::path &path, VideoClock clock,
            std::string *error);
    // A video held in memory.
    static std::shared_ptr<VideoPlayback> Open(
            std::vector<std::uint8_t> bytes, VideoClock clock,
            std::string *error);

    std::uint32_t Width() const;
    std::uint32_t Height() const;
    std::uint32_t FrameCount() const;
    std::uint32_t RateNumerator() const;
    std::uint32_t RateDenominator() const;
    std::uint32_t DecodedFrameTimeMs() const;
    void InitializeNativeClock(std::optional<std::uint32_t> bitmapFlags54,
                               std::uint32_t nowMs);
    void DisableNativeClock();
    bool HasNativeClock() const;
    void CheckNativeClockBinding(std::optional<std::uint32_t> flags54);
    std::optional<std::uint32_t> NativeFrame(VideoClock readClock,
                                             std::string *error);
    bool HasNativeOpaqueBinkFrame() const;
    const std::vector<std::uint16_t> *FrameRgb565(
            std::uint32_t requestedFrame, std::string *error);
    // Top-down RGBA.
    const std::vector<std::uint8_t> *Frame(std::uint32_t requestedFrame,
                                           std::string *error);
    // Decodes a frame ahead on a worker thread (with its RGB565 or RGBA
    // pixels), for FrameRgb565 or Frame to return later: the same pixels
    // they would decode then. A frame call waits for a decode in progress.
    // Not for the native clock (NativeFrame times its own decodes).
    void Prefetch(std::uint32_t frame, bool rgb565);

private:
    struct Impl;
    explicit VideoPlayback(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace foreverviewer
