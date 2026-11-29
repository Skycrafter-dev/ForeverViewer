#pragma once

#include <string>
#include <vector>

namespace foreverviewer {
namespace encoder {

enum class Container { Mp4, Webm };

// One selectable encoder configuration. vaapiDevice is non-empty only for
// VAAPI, where ffmpeg needs -vaapi_device plus a hwupload filter chain.
struct EncoderCandidate {
    std::string encoder;
    std::string vaapiDevice;
};

struct EncoderArgOptions {
    int width = 0;
    int height = 0;
    int fps = 60;
    Container container = Container::Mp4;
    // Trailing encoder arguments injected through
    // $FOREVERVIEWER_VIDEO_FFMPEG_EXTRA (already whitespace split).
    std::vector<std::string> extraArguments;
};

enum class EncoderPlatform { Linux, Windows };
EncoderPlatform CurrentEncoderPlatform();

// Builds the full ffmpeg argument vector (without the binary itself) that
// encodes raw RGB24 stdin frames into outputPath with the candidate's
// encoder. The libx264/MP4 argument order matches the historical hardcoded
// invocation bit for bit; keep it that way so pinned-encoder renders stay
// reproducible across this change.
std::vector<std::string> BuildEncodeArguments(
        const EncoderCandidate &candidate,
        const EncoderArgOptions &options,
        const std::string &outputPath);

// Same input/codec pipeline, but stops after probeFrames frames and writes
// to the null muxer. Used to verify that a candidate encoder actually works
// on this machine before committing an export to it.
std::vector<std::string> BuildProbeArguments(
        const EncoderCandidate &candidate,
        const EncoderArgOptions &options,
        int probeFrames);

// Static per-platform preference order without VAAPI render node expansion.
std::vector<EncoderCandidate> BuiltinEncoderCandidates(EncoderPlatform platform);

// Render nodes usable as -vaapi_device targets, sorted. Empty on platforms
// without /dev/dri (Windows).
std::vector<std::string> EnumerateVaapiRenderNodes();

// Expands h264_vaapi entries into one candidate per render node (or the
// conventional default node when none were found). Pure for testability;
// nodes are sorted for a deterministic chain.
std::vector<EncoderCandidate> ExpandVaapiCandidates(
        const std::vector<EncoderCandidate> &candidates,
        std::vector<std::string> renderNodes);

// Builtin order for a platform with VAAPI node expansion applied.
std::vector<EncoderCandidate> DefaultEncoderCandidates(EncoderPlatform platform);

// The auto-selection candidate chain for the machine running right now.
std::vector<EncoderCandidate> AutoEncoderCandidates();

struct ForcedEncoderResolution {
    // true when name was empty or "auto": probe the auto chain instead.
    bool autoSelect = false;
    EncoderCandidate candidate;
    std::string error;
};

// Resolves a user-forced encoder name. Accepted: auto, nvenc, vaapi, qsv,
// amf, libx264 (plus their full ffmpeg names h264_nvenc, h264_vaapi,
// h264_qsv, h264_amf). Forcing skips probing and fallback entirely.
ForcedEncoderResolution ResolveForcedEncoder(const std::string &name);

// Whitespace-separated split used for $FOREVERVIEWER_VIDEO_FFMPEG_EXTRA.
std::vector<std::string> SplitExtraArguments(const std::string &value);

} // namespace encoder
} // namespace foreverviewer
