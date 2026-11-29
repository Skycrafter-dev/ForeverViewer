#include "app/viewer/video_playback.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <future>
#include <limits>
#include <mutex>
#include <utility>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

#include "app/viewer/native_bink_color.h"
#include "app/viewer/native_video_clock.h"

namespace foreverviewer {

namespace {

std::string AvErrorText(int code) {
    std::array<char, AV_ERROR_MAX_STRING_SIZE> text{};
    av_strerror(code, text.data(), text.size());
    return text.data();
}

class FfmpegVideo {
public:
    ~FfmpegVideo() {
        sws_freeContext(scaler_);
        av_frame_free(&frame_);
        av_packet_free(&packet_);
        avcodec_free_context(&codec_);
        avformat_close_input(&format_);
        if (memoryIo_ != nullptr) {
            av_freep(&memoryIo_->buffer);
            avio_context_free(&memoryIo_);
        }
    }

    FfmpegVideo(const FfmpegVideo &) = delete;
    FfmpegVideo &operator=(const FfmpegVideo &) = delete;

    static std::shared_ptr<FfmpegVideo> Open(
            const std::filesystem::path &path, VideoClock clock,
            std::string *error) {
        auto video = std::shared_ptr<FfmpegVideo>(new FfmpegVideo());
        video->clock_ = clock;
        if (!video->OpenInternal(path, error)) {
            return {};
        }
        return video;
    }

    // A video held in memory (a provider's file with no place on disk).
    static std::shared_ptr<FfmpegVideo> Open(
            std::vector<std::uint8_t> bytes, VideoClock clock,
            std::string *error) {
        auto video = std::shared_ptr<FfmpegVideo>(new FfmpegVideo());
        video->clock_ = clock;
        video->memory_ = std::move(bytes);
        if (!video->OpenInternal({}, error)) {
            return {};
        }
        return video;
    }

    std::uint32_t Width() const { return width_; }
    std::uint32_t Height() const { return height_; }
    std::uint32_t FrameCount() const { return frameCount_; }
    std::uint32_t RateNumerator() const { return rateNumerator_; }
    std::uint32_t RateDenominator() const { return rateDenominator_; }
    std::uint32_t DecodedFrameTimeMs() const { return lastDecodeTimeMs_; }
    void InitializeNativeClock(std::optional<std::uint32_t> bitmapFlags54, std::uint32_t nowMs) {
        nativeClockEnabled_ = false;
        // Core-adapter/manual modes need their own native clock producers;
        // neither a local race time nor wall time is a substitute for them.
        if (!bitmapFlags54 || ((*bitmapFlags54 >> 25u) & 7u) != 1u) return;
        // Bink's audio-backed scheduler is a different path. Retain the
        // existing fallback until that path has an original-code proof.
        if (rateNumerator_ < rateDenominator_) return;
        for (unsigned i = 0; i < format_->nb_streams; ++i) {
            if (format_->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) return;
        }
        nativeClockEnabled_ = true;
        nativeClock_ = {};
        nativeClock_.loopStartMs = firstFrameTimeMs_;
        nativeClock_.Decoded(nowMs);
    }

    void DisableNativeClock() { nativeClockEnabled_ = false; }
    bool HasNativeClock() const { return nativeClockEnabled_; }
    void CheckNativeClockBinding(std::optional<std::uint32_t> flags54) {
        if (!flags54 || ((*flags54 >> 25u) & 7u) != 1u) {
            // Shared image aliases with conflicting bitmap clocks require
            // the native binding/update order, which is not modeled yet.
            DisableNativeClock();
        }
    }

    template <class ReadClock>
    std::optional<std::uint32_t> NativeFrame(ReadClock readClock, std::string *error) {
        if (!nativeClockEnabled_ || frameCount_ == 0u) return std::nullopt;
        if (frameCount_ == 1u) return 0u;
        while (!nativeClock_.WaitWithClock(readClock, rateNumerator_, rateDenominator_)) {
            nativeClock_.BeforeNextFrameWithClock(readClock, rateNumerator_, rateDenominator_);
            const auto next = (currentFrame_ + 1u) % frameCount_;
            if (next == 0u) nativeClock_.LoopFrame(readClock());
            nativeClock_.BeginDecode();
            if (Frame(next, error) == nullptr) return std::nullopt;
            nativeClock_.Decoded(lastDecodeTimeMs_);
        }
        return currentFrame_;
    }
    bool HasNativeOpaqueBinkFrame() const {
        return codec_ && frame_ && codec_->codec_id == AV_CODEC_ID_BINKVIDEO &&
                frame_->format == AV_PIX_FMT_YUV420P &&
                frame_->width == static_cast<int>(width_) &&
                frame_->height == static_cast<int>(height_);
    }

    const std::vector<std::uint16_t> *FrameRgb565(
            std::uint32_t requestedFrame, std::string *error) {
        // Converted already (a Prefetch): the same frame's pixels.
        if (frameCount_ != 0u && rgb565Frame_ == requestedFrame % frameCount_ &&
            currentFrame_ == rgb565Frame_) {
            return &rgb565_;
        }
        if (Frame(requestedFrame, error) == nullptr || !HasNativeOpaqueBinkFrame()) return nullptr;
        rgb565Frame_ = currentFrame_;
        rgb565_.resize(static_cast<std::size_t>(width_) * height_);
        // UpdateVideoTexture (0083a960) passes a negative destination pitch.
        // Dithering coordinates remain in source order before this row flip.
        NativeBinkYuv420ToRgb565(
                frame_->data[0], frame_->linesize[0],
                frame_->data[1], frame_->linesize[1],
                frame_->data[2], frame_->linesize[2], width_, height_,
                rgb565_.data() + static_cast<std::size_t>(height_ - 1u) * width_,
                -static_cast<std::ptrdiff_t>(width_));
        return &rgb565_;
    }

    const std::vector<std::uint8_t> *Frame(
            std::uint32_t requestedFrame, std::string *error) {
        if (frameCount_ == 0u) {
            return nullptr;
        }
        const std::uint32_t target = requestedFrame % frameCount_;
        if (currentFrame_ == target) {
            return &rgba_;
        }
        if (currentFrame_ == std::numeric_limits<std::uint32_t>::max() ||
            target != currentFrame_ + 1u) {
            const std::int64_t timestamp = av_rescale_q(
                    target, AVRational{static_cast<int>(rateDenominator_),
                                       static_cast<int>(rateNumerator_)},
                    stream_->time_base);
            const int seekResult = av_seek_frame(
                    format_, streamIndex_, timestamp, AVSEEK_FLAG_BACKWARD);
            if (seekResult < 0) {
                if (error != nullptr) {
                    *error = "video seek: " + AvErrorText(seekResult);
                }
                return nullptr;
            }
            avcodec_flush_buffers(codec_);
            av_packet_unref(packet_);
            currentFrame_ = std::numeric_limits<std::uint32_t>::max();
        }
        while (DecodeNext(error)) {
            if (currentFrame_ >= target) {
                return &rgba_;
            }
        }
        return nullptr;
    }

private:
    FfmpegVideo() = default;

    static int ReadMemory(void *opaque, std::uint8_t *buffer, int size) {
        auto &video = *static_cast<FfmpegVideo *>(opaque);
        const std::size_t left = video.memory_.size() - video.memoryOffset_;
        if (left == 0u) return AVERROR_EOF;
        const std::size_t count = std::min<std::size_t>(left, static_cast<std::size_t>(size));
        std::copy_n(video.memory_.data() + video.memoryOffset_, count, buffer);
        video.memoryOffset_ += count;
        return static_cast<int>(count);
    }

    static std::int64_t SeekMemory(void *opaque, std::int64_t offset, int whence) {
        auto &video = *static_cast<FfmpegVideo *>(opaque);
        const auto size = static_cast<std::int64_t>(video.memory_.size());
        if ((whence & AVSEEK_SIZE) != 0) return size;
        std::int64_t target = offset;
        switch (whence & ~AVSEEK_FORCE) {
        case SEEK_SET: break;
        case SEEK_CUR: target += static_cast<std::int64_t>(video.memoryOffset_); break;
        case SEEK_END: target += size; break;
        default: return -1;
        }
        if (target < 0 || target > size) return -1;
        video.memoryOffset_ = static_cast<std::size_t>(target);
        return target;
    }

    bool ReadBinkTiming(
            const std::filesystem::path &path, std::uint32_t *frameCount,
            std::uint32_t *rateNumerator,
            std::uint32_t *rateDenominator) const {
        std::array<std::uint8_t, 36u> header{};
        if (!memory_.empty()) {
            if (memory_.size() < header.size()) return false;
            std::copy_n(memory_.begin(), header.size(), header.begin());
        } else {
            std::ifstream input(path, std::ios::binary);
            if (!input.read(reinterpret_cast<char *>(header.data()),
                            static_cast<std::streamsize>(header.size()))) {
                return false;
            }
        }
        if (header[0] != 'B' || header[1] != 'I' || header[2] != 'K') {
            return false;
        }
        const auto u32 = [&](std::size_t offset) {
            return static_cast<std::uint32_t>(header[offset]) |
                    (static_cast<std::uint32_t>(header[offset + 1u]) << 8u) |
                    (static_cast<std::uint32_t>(header[offset + 2u]) << 16u) |
                    (static_cast<std::uint32_t>(header[offset + 3u]) << 24u);
        };
        *frameCount = u32(8u);
        *rateNumerator = u32(28u);
        *rateDenominator = u32(32u);
        return *frameCount != 0u && *rateNumerator != 0u &&
                *rateDenominator != 0u;
    }

    bool OpenInternal(const std::filesystem::path &path, std::string *error) {
        if (!ReadBinkTiming(path, &frameCount_, &rateNumerator_,
                            &rateDenominator_)) {
            if (error != nullptr) {
                *error = "invalid Bink header";
            }
            return false;
        }
        int result = 0;
        if (!memory_.empty()) {
            constexpr int BufferBytes = 32 * 1024;
            auto *buffer = static_cast<unsigned char *>(av_malloc(BufferBytes));
            memoryIo_ = buffer == nullptr ? nullptr
                    : avio_alloc_context(buffer, BufferBytes, 0, this,
                                         &FfmpegVideo::ReadMemory, nullptr,
                                         &FfmpegVideo::SeekMemory);
            format_ = memoryIo_ == nullptr ? nullptr : avformat_alloc_context();
            if (format_ == nullptr) {
                if (memoryIo_ == nullptr) av_free(buffer);
                if (error != nullptr) *error = "video reader allocation failed";
                return false;
            }
            format_->pb = memoryIo_;
            result = avformat_open_input(&format_, nullptr, nullptr, nullptr);
        } else {
            // FFmpeg takes UTF-8 file names on every platform.
            result = avformat_open_input(
                    &format_, path.u8string().c_str(), nullptr, nullptr);
        }
    if (result < 0) {
        if (error != nullptr) {
            *error = "avformat_open_input: " + AvErrorText(result);
        }
        return false;
    }
        result = avformat_find_stream_info(format_, nullptr);
    if (result < 0) {
        if (error != nullptr) {
            *error = "avformat_find_stream_info: " + AvErrorText(result);
        }
        return false;
    }
        streamIndex_ = av_find_best_stream(
                format_, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (streamIndex_ < 0) {
        if (error != nullptr) {
            *error = "video stream: " + AvErrorText(streamIndex_);
        }
        return false;
    }
        stream_ = format_->streams[streamIndex_];
    const AVCodec *codec = avcodec_find_decoder(
                stream_->codecpar->codec_id);
    if (codec == nullptr) {
        if (error != nullptr) {
            *error = "video decoder unavailable";
        }
        return false;
    }
        codec_ = avcodec_alloc_context3(codec);
    if (codec_ == nullptr) {
        if (error != nullptr) {
            *error = "video decoder allocation failed";
        }
        return false;
    }
        result = avcodec_parameters_to_context(codec_, stream_->codecpar);
    if (result >= 0) {
            result = avcodec_open2(codec_, codec, nullptr);
    }
    if (result < 0) {
        if (error != nullptr) {
            *error = "video decoder open: " + AvErrorText(result);
        }
        return false;
    }
        frame_ = av_frame_alloc();
        packet_ = av_packet_alloc();
    if (frame_ == nullptr || packet_ == nullptr) {
        if (error != nullptr) {
            *error = "video frame allocation failed";
        }
        return false;
    }
        width_ = static_cast<std::uint32_t>(codec_->width);
        height_ = static_cast<std::uint32_t>(codec_->height);
        if (width_ == 0u || height_ == 0u) {
            if (error != nullptr) {
                *error = "video has invalid dimensions";
            }
            return false;
        }
        firstFrameTimeMs_ = clock_();
        return Frame(0u, error) != nullptr;
    }

    bool DecodeNext(std::string *error) {
        for (;;) {
            const int receiveResult = avcodec_receive_frame(
                    codec_, frame_);
            if (receiveResult == 0) {
                lastDecodeTimeMs_ = clock_();
                rgba_.resize(static_cast<std::size_t>(width_) * height_ * 4u);
                if (codec_->codec_id == AV_CODEC_ID_BINKVIDEO &&
                    frame_->format == AV_PIX_FMT_YUV420P &&
                    frame_->width == static_cast<int>(width_) &&
                    frame_->height == static_cast<int>(height_)) {
                    NativeBinkYuv420ToRgba(
                            frame_->data[0], frame_->linesize[0],
                            frame_->data[1], frame_->linesize[1],
                            frame_->data[2], frame_->linesize[2],
                            width_, height_, rgba_.data(),
                            static_cast<std::ptrdiff_t>(width_) * 4);
                } else {
                    scaler_ = sws_getCachedContext(
                            scaler_, frame_->width, frame_->height,
                            static_cast<AVPixelFormat>(frame_->format),
                            static_cast<int>(width_), static_cast<int>(height_),
                            AV_PIX_FMT_RGBA, SWS_BILINEAR,
                            nullptr, nullptr, nullptr);
                    if (scaler_ == nullptr) {
                        if (error != nullptr) {
                            *error = "video color conversion allocation failed";
                        }
                        return false;
                    }
                    std::uint8_t *destination[] = {rgba_.data()};
                    int destinationStride[] = {static_cast<int>(width_ * 4u)};
                    sws_scale(scaler_, frame_->data, frame_->linesize, 0,
                              frame_->height, destination, destinationStride);
                }
                const std::int64_t timestamp =
                        frame_->best_effort_timestamp == AV_NOPTS_VALUE
                        ? frame_->pts : frame_->best_effort_timestamp;
                if (timestamp == AV_NOPTS_VALUE) {
                    currentFrame_ = currentFrame_ ==
                                    std::numeric_limits<std::uint32_t>::max()
                            ? 0u : currentFrame_ + 1u;
                } else {
                    const std::int64_t start = stream_->start_time ==
                                    AV_NOPTS_VALUE
                            ? 0 : stream_->start_time;
                    const std::int64_t frameIndex = av_rescale_q_rnd(
                            timestamp - start, stream_->time_base,
                            AVRational{static_cast<int>(rateDenominator_),
                                       static_cast<int>(rateNumerator_)},
                            static_cast<AVRounding>(
                                    AV_ROUND_NEAR_INF | AV_ROUND_PASS_MINMAX));
                    currentFrame_ = static_cast<std::uint32_t>(std::clamp<
                            std::int64_t>(frameIndex, 0,
                                         frameCount_ - 1u));
                }
                return true;
            }
            if (receiveResult != AVERROR(EAGAIN)) {
                if (error != nullptr && receiveResult != AVERROR_EOF) {
                    *error = "video decode: " + AvErrorText(receiveResult);
                }
                return false;
            }
            int readResult = 0;
            do {
                av_packet_unref(packet_);
                readResult = av_read_frame(format_, packet_);
            } while (readResult >= 0 &&
                     packet_->stream_index != streamIndex_);
            if (readResult < 0) {
                const int flushResult = avcodec_send_packet(codec_, nullptr);
                if (flushResult < 0 && flushResult != AVERROR_EOF) {
                    if (error != nullptr) {
                        *error = "video flush: " + AvErrorText(flushResult);
                    }
                    return false;
                }
                continue;
            }
            const int sendResult = avcodec_send_packet(codec_, packet_);
            if (sendResult < 0 && sendResult != AVERROR(EAGAIN)) {
                if (error != nullptr) {
                    *error = "video packet: " + AvErrorText(sendResult);
                }
                return false;
            }
        }
    }

    AVFormatContext *format_ = nullptr;
    AVCodecContext *codec_ = nullptr;
    AVStream *stream_ = nullptr;
    AVFrame *frame_ = nullptr;
    AVPacket *packet_ = nullptr;
    SwsContext *scaler_ = nullptr;
    int streamIndex_ = -1;
    std::uint32_t width_ = 0u;
    std::uint32_t height_ = 0u;
    std::uint32_t frameCount_ = 0u;
    std::uint32_t rateNumerator_ = 0u;
    std::uint32_t rateDenominator_ = 1u;
    std::uint32_t currentFrame_ = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t firstFrameTimeMs_ = 0u;
    std::uint32_t lastDecodeTimeMs_ = 0u;
    bool nativeClockEnabled_ = false;
    NativeSilentBinkClock nativeClock_;
    VideoClock clock_ = nullptr;
    // A video in memory, read through memoryIo_.
    std::vector<std::uint8_t> memory_;
    std::size_t memoryOffset_ = 0u;
    AVIOContext *memoryIo_ = nullptr;
    std::vector<std::uint8_t> rgba_;
    std::vector<std::uint16_t> rgb565_;
    std::uint32_t rgb565Frame_ = std::numeric_limits<std::uint32_t>::max();
};

}  // namespace

struct VideoPlayback::Impl {
    std::shared_ptr<FfmpegVideo> video;
    // A Prefetch in progress (it owns the decoder until done).
    std::future<void> prefetch;
    void Wait() {
        if (prefetch.valid()) prefetch.get();
    }
};

VideoPlayback::VideoPlayback(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}
VideoPlayback::~VideoPlayback() {
    if (impl_) impl_->Wait();
}

std::shared_ptr<VideoPlayback> VideoPlayback::Open(
        const std::filesystem::path &path, VideoClock clock,
        std::string *error) {
    std::shared_ptr<FfmpegVideo> video = FfmpegVideo::Open(path, clock, error);
    if (!video) return {};
    return std::shared_ptr<VideoPlayback>(new VideoPlayback(
            std::make_unique<Impl>(Impl{std::move(video)})));
}

std::shared_ptr<VideoPlayback> VideoPlayback::Open(
        std::vector<std::uint8_t> bytes, VideoClock clock,
        std::string *error) {
    std::shared_ptr<FfmpegVideo> video =
            FfmpegVideo::Open(std::move(bytes), clock, error);
    if (!video) return {};
    return std::shared_ptr<VideoPlayback>(new VideoPlayback(
            std::make_unique<Impl>(Impl{std::move(video)})));
}

std::uint32_t VideoPlayback::Width() const { return impl_->video->Width(); }
std::uint32_t VideoPlayback::Height() const { return impl_->video->Height(); }
std::uint32_t VideoPlayback::FrameCount() const {
    return impl_->video->FrameCount();
}
std::uint32_t VideoPlayback::RateNumerator() const {
    return impl_->video->RateNumerator();
}
std::uint32_t VideoPlayback::RateDenominator() const {
    return impl_->video->RateDenominator();
}
std::uint32_t VideoPlayback::DecodedFrameTimeMs() const {
    return impl_->video->DecodedFrameTimeMs();
}
void VideoPlayback::InitializeNativeClock(
        std::optional<std::uint32_t> bitmapFlags54, std::uint32_t nowMs) {
    impl_->video->InitializeNativeClock(bitmapFlags54, nowMs);
}
void VideoPlayback::DisableNativeClock() { impl_->video->DisableNativeClock(); }
bool VideoPlayback::HasNativeClock() const {
    return impl_->video->HasNativeClock();
}
void VideoPlayback::CheckNativeClockBinding(
        std::optional<std::uint32_t> flags54) {
    impl_->video->CheckNativeClockBinding(flags54);
}
std::optional<std::uint32_t> VideoPlayback::NativeFrame(
        VideoClock readClock, std::string *error) {
    impl_->Wait();
    return impl_->video->NativeFrame(readClock, error);
}
bool VideoPlayback::HasNativeOpaqueBinkFrame() const {
    return impl_->video->HasNativeOpaqueBinkFrame();
}
const std::vector<std::uint16_t> *VideoPlayback::FrameRgb565(
        std::uint32_t requestedFrame, std::string *error) {
    impl_->Wait();
    return impl_->video->FrameRgb565(requestedFrame, error);
}
const std::vector<std::uint8_t> *VideoPlayback::Frame(
        std::uint32_t requestedFrame, std::string *error) {
    impl_->Wait();
    return impl_->video->Frame(requestedFrame, error);
}
void VideoPlayback::Prefetch(std::uint32_t frame, bool rgb565) {
    impl_->Wait();
    std::shared_ptr<FfmpegVideo> video = impl_->video;
    impl_->prefetch = std::async(std::launch::async, [video, frame, rgb565] {
        std::string ignored;
        if (rgb565) video->FrameRgb565(frame, &ignored);
        else video->Frame(frame, &ignored);
    });
}

}  // namespace foreverviewer
