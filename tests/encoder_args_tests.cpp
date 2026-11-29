#include "app/viewer/encoder/encoder_args.h"

#include <iostream>
#include <string>
#include <vector>

#define CHECK(condition)                                          \
    do {                                                          \
        if (!(condition)) {                                       \
            std::cerr << "FAIL line " << __LINE__ << ": " #condition \
                      << '\n';                                    \
            return 1;                                             \
        }                                                         \
    } while (false)

namespace {

using foreverviewer::encoder::Container;
using foreverviewer::encoder::EncoderArgOptions;
using foreverviewer::encoder::EncoderCandidate;
using foreverviewer::encoder::EncoderPlatform;

int IndexOf(const std::vector<std::string> &arguments,
            const std::string &value) {
    for (std::size_t index = 0u; index < arguments.size(); ++index) {
        if (arguments[index] == value) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

bool Contains(const std::vector<std::string> &arguments,
              const std::string &value) {
    return IndexOf(arguments, value) >= 0;
}

EncoderArgOptions Mp4Options() {
    EncoderArgOptions options;
    options.width = 1280;
    options.height = 720;
    options.fps = 60;
    options.container = Container::Mp4;
    return options;
}

int TestLibx264MatchesLegacyInvocation() {
    const EncoderArgOptions options = Mp4Options();
    const std::vector<std::string> arguments =
            foreverviewer::encoder::BuildEncodeArguments(
                    {"libx264", ""}, options, "/tmp/out.mp4");
    // Byte-for-byte the argument vector used before encoder selection
    // existed; pinned-encoder renders must stay reproducible across that
    // change.
    const std::vector<std::string> legacy = {
            "-hide_banner", "-nostats", "-loglevel", "error", "-y",
            "-f", "rawvideo", "-pixel_format", "rgb24",
            "-video_size", "1280x720", "-framerate", "60",
            "-i", "-",
            "-c:v", "libx264", "-preset", "medium", "-crf", "18",
            "-pix_fmt", "yuv420p", "-movflags", "+faststart",
            "/tmp/out.mp4"};
    CHECK(arguments == legacy);
    return 0;
}

int TestWebmMatchesLegacyInvocation() {
    EncoderArgOptions options = Mp4Options();
    options.container = Container::Webm;
    const std::vector<std::string> arguments =
            foreverviewer::encoder::BuildEncodeArguments(
                    {"libx264", ""}, options, "/tmp/out.webm");
    const std::vector<std::string> legacy = {
            "-hide_banner", "-nostats", "-loglevel", "error", "-y",
            "-f", "rawvideo", "-pixel_format", "rgb24",
            "-video_size", "1280x720", "-framerate", "60",
            "-i", "-",
            "-c:v", "libvpx-vp9", "-crf", "30", "-b:v", "0",
            "-pix_fmt", "yuv420p",
            "/tmp/out.webm"};
    CHECK(arguments == legacy);
    return 0;
}

int TestNvencArguments() {
    const std::vector<std::string> arguments =
            foreverviewer::encoder::BuildEncodeArguments(
                    {"h264_nvenc", ""}, Mp4Options(), "/tmp/out.mp4");
    CHECK(Contains(arguments, "h264_nvenc"));
    CHECK(Contains(arguments, "constqp"));
    CHECK(Contains(arguments, "18"));
    CHECK(Contains(arguments, "yuv420p"));
    CHECK(Contains(arguments, "+faststart"));
    CHECK(!Contains(arguments, "-vaapi_device"));
    CHECK(!Contains(arguments, "-vf"));
    return 0;
}

int TestVaaapiArguments() {
    const std::vector<std::string> arguments =
            foreverviewer::encoder::BuildEncodeArguments(
                    {"h264_vaapi", "/dev/dri/renderD129"}, Mp4Options(),
                    "/tmp/out.mp4");
    const int deviceIndex = IndexOf(arguments, "-vaapi_device");
    CHECK(deviceIndex >= 0);
    CHECK(arguments[static_cast<std::size_t>(deviceIndex) + 1u] ==
          "/dev/dri/renderD129");
    // The device is a global option and must precede the rawvideo input.
    CHECK(deviceIndex < IndexOf(arguments, "-f"));
    const int filterIndex = IndexOf(arguments, "-vf");
    CHECK(filterIndex >= 0);
    CHECK(arguments[static_cast<std::size_t>(filterIndex) + 1u] ==
          "format=nv12|vaapi,hwupload");
    CHECK(Contains(arguments, "h264_vaapi"));
    CHECK(Contains(arguments, "18"));
    CHECK(Contains(arguments, "+faststart"));
    return 0;
}

int TestQsvArguments() {
    const std::vector<std::string> arguments =
            foreverviewer::encoder::BuildEncodeArguments(
                    {"h264_qsv", ""}, Mp4Options(), "/tmp/out.mp4");
    CHECK(Contains(arguments, "h264_qsv"));
    CHECK(Contains(arguments, "-global_quality"));
    CHECK(Contains(arguments, "nv12"));
    CHECK(Contains(arguments, "+faststart"));
    return 0;
}

int TestExtraArgumentsPlacement() {
    EncoderArgOptions options = Mp4Options();
    options.extraArguments = {"-threads", "2"};
    const std::vector<std::string> arguments =
            foreverviewer::encoder::BuildEncodeArguments(
                    {"libx264", ""}, options, "/tmp/out.mp4");
    const int threadsIndex = IndexOf(arguments, "-threads");
    CHECK(threadsIndex > IndexOf(arguments, "+faststart"));
    CHECK(threadsIndex < IndexOf(arguments, "/tmp/out.mp4"));
    return 0;
}

int TestProbeArguments() {
    const std::vector<std::string> arguments =
            foreverviewer::encoder::BuildProbeArguments(
                    {"h264_vaapi", "/dev/dri/renderD128"}, Mp4Options(), 4);
    CHECK(Contains(arguments, "-frames:v"));
    CHECK(arguments[static_cast<std::size_t>(
                  IndexOf(arguments, "-frames:v")) + 1u] == "4");
    CHECK(Contains(arguments, "null"));
    CHECK(arguments.back() == "-");
    // The probe exercises the exact device + filter chain of the real
    // encode, so a driver failure must surface here.
    CHECK(Contains(arguments, "-vaapi_device"));
    CHECK(Contains(arguments, "format=nv12|vaapi,hwupload"));
    return 0;
}

int TestCandidateOrdering() {
    const std::vector<foreverviewer::encoder::EncoderCandidate> windows =
            foreverviewer::encoder::BuiltinEncoderCandidates(
                    EncoderPlatform::Windows);
    CHECK(windows.size() == 4u);
    CHECK(windows[0].encoder == "h264_nvenc");
    CHECK(windows[1].encoder == "h264_amf");
    CHECK(windows[2].encoder == "h264_qsv");
    CHECK(windows[3].encoder == "libx264");

    const std::vector<foreverviewer::encoder::EncoderCandidate> linuxChain =
            foreverviewer::encoder::BuiltinEncoderCandidates(
                    EncoderPlatform::Linux);
    CHECK(linuxChain.size() == 4u);
    CHECK(linuxChain.front().encoder == "h264_nvenc");
    CHECK(linuxChain.back().encoder == "libx264");
    CHECK(linuxChain[1].encoder == "h264_vaapi");
    CHECK(linuxChain[2].encoder == "h264_qsv");
    return 0;
}

int TestVaapiExpansion() {
    const std::vector<foreverviewer::encoder::EncoderCandidate> builtin =
            foreverviewer::encoder::BuiltinEncoderCandidates(
                    EncoderPlatform::Linux);
    const std::vector<foreverviewer::encoder::EncoderCandidate> expanded =
            foreverviewer::encoder::ExpandVaapiCandidates(
                    builtin, {"/dev/dri/renderD129", "/dev/dri/renderD128"});
    CHECK(expanded.size() == 5u);
    CHECK(expanded[0].encoder == "h264_nvenc");
    CHECK(expanded[1].encoder == "h264_vaapi");
    CHECK(expanded[1].vaapiDevice == "/dev/dri/renderD128");
    CHECK(expanded[2].encoder == "h264_vaapi");
    CHECK(expanded[2].vaapiDevice == "/dev/dri/renderD129");
    CHECK(expanded[3].encoder == "h264_qsv");
    CHECK(expanded[4].encoder == "libx264");

    const std::vector<foreverviewer::encoder::EncoderCandidate> noNodes =
            foreverviewer::encoder::ExpandVaapiCandidates(builtin, {});
    CHECK(noNodes.size() == 4u);
    CHECK(noNodes[1].encoder == "h264_vaapi");
    CHECK(noNodes[1].vaapiDevice == "/dev/dri/renderD128");

    const std::vector<foreverviewer::encoder::EncoderCandidate> current =
            foreverviewer::encoder::AutoEncoderCandidates();
    CHECK(!current.empty());
    CHECK(current.front().encoder == "h264_nvenc");
    CHECK(current.back().encoder == "libx264");
    for (const foreverviewer::encoder::EncoderCandidate &candidate :
         current) {
        if (candidate.encoder == "h264_vaapi") {
            CHECK(!candidate.vaapiDevice.empty());
        }
    }
    return 0;
}

int TestForcedEncoderResolution() {
    const auto autoEmpty =
            foreverviewer::encoder::ResolveForcedEncoder("");
    CHECK(autoEmpty.autoSelect && autoEmpty.error.empty());
    const auto autoNamed =
            foreverviewer::encoder::ResolveForcedEncoder("auto");
    CHECK(autoNamed.autoSelect && autoNamed.error.empty());

    struct Alias {
        const char *name;
        const char *encoder;
    };
    const Alias aliases[] = {
            {"nvenc", "h264_nvenc"}, {"h264_nvenc", "h264_nvenc"},
            {"qsv", "h264_qsv"},     {"h264_qsv", "h264_qsv"},
            {"amf", "h264_amf"},     {"h264_amf", "h264_amf"},
            {"libx264", "libx264"},  {"x264", "libx264"},
    };
    for (const Alias &alias : aliases) {
        const auto resolved =
                foreverviewer::encoder::ResolveForcedEncoder(alias.name);
        CHECK(!resolved.autoSelect);
        CHECK(resolved.error.empty());
        CHECK(resolved.candidate.encoder == alias.encoder);
    }

    const auto vaapi =
            foreverviewer::encoder::ResolveForcedEncoder("vaapi");
    CHECK(!vaapi.autoSelect && vaapi.error.empty());
    CHECK(vaapi.candidate.encoder == "h264_vaapi");
    CHECK(!vaapi.candidate.vaapiDevice.empty());

    const auto full =
            foreverviewer::encoder::ResolveForcedEncoder("h264_vaapi");
    CHECK(full.candidate.encoder == "h264_vaapi");

    const auto bogus =
            foreverviewer::encoder::ResolveForcedEncoder("h264_bogus");
    CHECK(!bogus.autoSelect);
    CHECK(!bogus.error.empty());
    return 0;
}

int TestSplitExtraArguments() {
    CHECK(foreverviewer::encoder::SplitExtraArguments("").empty());
    const std::vector<std::string> split =
            foreverviewer::encoder::SplitExtraArguments("  -threads   2 ");
    CHECK(split.size() == 2u);
    CHECK(split[0] == "-threads");
    CHECK(split[1] == "2");
    return 0;
}

} // namespace

int main() {
    if (TestLibx264MatchesLegacyInvocation() != 0) return 1;
    if (TestWebmMatchesLegacyInvocation() != 0) return 1;
    if (TestNvencArguments() != 0) return 1;
    if (TestVaaapiArguments() != 0) return 1;
    if (TestQsvArguments() != 0) return 1;
    if (TestExtraArgumentsPlacement() != 0) return 1;
    if (TestProbeArguments() != 0) return 1;
    if (TestCandidateOrdering() != 0) return 1;
    if (TestVaapiExpansion() != 0) return 1;
    if (TestForcedEncoderResolution() != 0) return 1;
    if (TestSplitExtraArguments() != 0) return 1;
    return 0;
}
