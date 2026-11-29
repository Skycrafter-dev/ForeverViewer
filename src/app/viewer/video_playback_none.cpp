#include "app/viewer/video_playback.h"

// Built without FFmpeg: no video opens.

namespace foreverviewer {

struct VideoPlayback::Impl {};

VideoPlayback::VideoPlayback(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}
VideoPlayback::~VideoPlayback() = default;

std::shared_ptr<VideoPlayback> VideoPlayback::Open(
        const std::filesystem::path &, VideoClock, std::string *error) {
    if (error != nullptr) *error = "built without video decoding (FFmpeg)";
    return {};
}

std::shared_ptr<VideoPlayback> VideoPlayback::Open(
        std::vector<std::uint8_t>, VideoClock, std::string *error) {
    if (error != nullptr) *error = "built without video decoding (FFmpeg)";
    return {};
}

std::uint32_t VideoPlayback::Width() const { return 0u; }
std::uint32_t VideoPlayback::Height() const { return 0u; }
std::uint32_t VideoPlayback::FrameCount() const { return 0u; }
std::uint32_t VideoPlayback::RateNumerator() const { return 0u; }
std::uint32_t VideoPlayback::RateDenominator() const { return 0u; }
std::uint32_t VideoPlayback::DecodedFrameTimeMs() const { return 0u; }
void VideoPlayback::InitializeNativeClock(std::optional<std::uint32_t>,
                                          std::uint32_t) {}
void VideoPlayback::DisableNativeClock() {}
bool VideoPlayback::HasNativeClock() const { return false; }
void VideoPlayback::CheckNativeClockBinding(std::optional<std::uint32_t>) {}
std::optional<std::uint32_t> VideoPlayback::NativeFrame(VideoClock,
                                                        std::string *) {
    return std::nullopt;
}
bool VideoPlayback::HasNativeOpaqueBinkFrame() const { return false; }
const std::vector<std::uint16_t> *VideoPlayback::FrameRgb565(std::uint32_t,
                                                             std::string *) {
    return nullptr;
}
const std::vector<std::uint8_t> *VideoPlayback::Frame(std::uint32_t,
                                                      std::string *) {
    return nullptr;
}

void VideoPlayback::Prefetch(std::uint32_t, bool) {}

}  // namespace foreverviewer
