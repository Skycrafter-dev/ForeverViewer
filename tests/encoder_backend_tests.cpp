#include "app/viewer/encoder/video_encoder_backend.h"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#endif

#define CHECK(condition)                                          \
    do {                                                          \
        if (!(condition)) {                                       \
            std::cerr << "FAIL line " << __LINE__ << ": " #condition \
                      << '\n';                                    \
            return 1;                                             \
        }                                                         \
    } while (false)

namespace {

namespace encoder = foreverviewer::encoder;
using encoder::Container;
using encoder::EncoderRequest;
using encoder::VideoEncoderBackend;

// Dimensions matter for probing: NVENC rejects frames smaller than its
// minimum (a 64x48 probe would fall back to software on a GPU machine),
// so tests use a realistic export size.
constexpr int TestWidth = 640;
constexpr int TestHeight = 480;
constexpr int TestFps = 30;
constexpr int IntegrationFrames = 8;

#if !defined(_WIN32)

std::filesystem::path WriteScript(const std::filesystem::path &directory,
                                  const char *name,
                                  const std::string &content) {
    const std::filesystem::path path = directory / name;
    std::ofstream output(path, std::ios::binary);
    output << content;
    output.close();
    std::filesystem::permissions(
            path, std::filesystem::perms::owner_exec,
            std::filesystem::perm_options::add);
    return path;
}

// The "hardware fails, software works" machine: nvenc, every vaapi node,
// and qsv exit nonzero; libx264 succeeds.
const char *HardwareFailsScript =
        "#!/bin/sh\n"
        "cat >/dev/null\n"
        "case \" $* \" in\n"
        "  *\" -c:v h264_nvenc \"*) exit 1 ;;\n"
        "  *\" -c:v h264_vaapi \"*) exit 2 ;;\n"
        "  *\" -c:v h264_qsv \"*) exit 3 ;;\n"
        "esac\n"
        "exit 0\n";

const char *AllFailScript =
        "#!/bin/sh\n"
        "cat >/dev/null\n"
        "exit 9\n";

const char *AllSucceedScript =
        "#!/bin/sh\n"
        "cat >/dev/null\n"
        "exit 0\n";

EncoderRequest MakeRequest(const std::string &outputPath,
                           Container container,
                           const std::string &forcedEncoder = "") {
    EncoderRequest request;
    request.outputPath = outputPath;
    request.width = TestWidth;
    request.height = TestHeight;
    request.fps = TestFps;
    request.container = container;
    request.forcedEncoder = forcedEncoder;
    return request;
}

// Writes deterministic synthetic frames; used by every encode path.
bool WriteSyntheticFrames(VideoEncoderBackend *backend, int frameCount,
                          std::string *error) {
    std::vector<std::uint8_t> frame(
            static_cast<std::size_t>(TestWidth) * TestHeight * 3u);
    for (int frameIndex = 0; frameIndex < frameCount; ++frameIndex) {
        for (std::size_t pixel = 0u; pixel < frame.size(); ++pixel) {
            frame[pixel] = static_cast<std::uint8_t>(
                    frameIndex * 7u + pixel * 13u);
        }
        if (!backend->WriteFrame(frame.data(), error)) {
            return false;
        }
    }
    return true;
}

int TestAutoFallsBackToSoftware() {
    const std::filesystem::path dir =
            std::filesystem::temp_directory_path() /
            "foreverviewer-encoder-test-fallback";
    std::filesystem::create_directories(dir);
    const std::filesystem::path script =
            WriteScript(dir, "fake-ffmpeg", HardwareFailsScript);
    setenv("FOREVERVIEWER_FFMPEG", script.c_str(), 1);
    unsetenv("FOREVERVIEWER_VIDEO_FFMPEG_EXTRA");

    auto backend = encoder::CreateFfmpegEncoderBackend();
    std::string error;
    CHECK(backend->Open(
            MakeRequest((dir / "out.mp4").string(), Container::Mp4),
            &error));
    CHECK(backend->selection().probed);
    CHECK(backend->selection().encoder == "libx264");
    // One failure per hardware candidate (vaapi appears once per render
    // node, so the exact count is machine-dependent).
    CHECK(backend->selection().log.size() >= 3u);
    bool sawNvenc = false;
    bool sawQsv = false;
    for (const std::string &line : backend->selection().log) {
        if (line.find("h264_nvenc") != std::string::npos) sawNvenc = true;
        if (line.find("h264_qsv") != std::string::npos) sawQsv = true;
    }
    CHECK(sawNvenc);
    CHECK(sawQsv);
    CHECK(backend->width() == TestWidth);
    CHECK(backend->height() == TestHeight);
    CHECK(!backend->selection().DisplayName().empty());
    CHECK(WriteSyntheticFrames(backend.get(), 3, &error));
    CHECK(backend->Close(&error));

    unsetenv("FOREVERVIEWER_FFMPEG");
    std::filesystem::remove_all(dir);
    return 0;
}

int TestAllCandidatesFail() {
    const std::filesystem::path dir =
            std::filesystem::temp_directory_path() /
            "foreverviewer-encoder-test-allfail";
    std::filesystem::create_directories(dir);
    const std::filesystem::path script =
            WriteScript(dir, "fake-ffmpeg", AllFailScript);
    setenv("FOREVERVIEWER_FFMPEG", script.c_str(), 1);
    unsetenv("FOREVERVIEWER_VIDEO_FFMPEG_EXTRA");

    auto backend = encoder::CreateFfmpegEncoderBackend();
    std::string error;
    CHECK(!backend->Open(
            MakeRequest((dir / "out.mp4").string(), Container::Mp4),
            &error));
    CHECK(error.find("no usable video encoder") != std::string::npos);
    CHECK(!backend->selection().log.empty());

    unsetenv("FOREVERVIEWER_FFMPEG");
    std::filesystem::remove_all(dir);
    return 0;
}

int TestForcedEncoderHasNoFallback() {
    const std::filesystem::path dir =
            std::filesystem::temp_directory_path() /
            "foreverviewer-encoder-test-forced";
    std::filesystem::create_directories(dir);
    // Even with an ffmpeg that fails every encode, a forced encoder must
    // not be silently swapped: the failure surfaces at Close.
    const std::filesystem::path script =
            WriteScript(dir, "fake-ffmpeg", AllFailScript);
    setenv("FOREVERVIEWER_FFMPEG", script.c_str(), 1);
    unsetenv("FOREVERVIEWER_VIDEO_FFMPEG_EXTRA");

    auto backend = encoder::CreateFfmpegEncoderBackend();
    std::string error;
    CHECK(backend->Open(MakeRequest((dir / "out.mp4").string(),
                                    Container::Mp4, "libx264"),
                        &error));
    CHECK(!backend->selection().probed);
    CHECK(backend->selection().encoder == "libx264");
    CHECK(backend->selection().log.empty());
    CHECK(WriteSyntheticFrames(backend.get(), 3, &error));
    CHECK(!backend->Close(&error));
    CHECK(error.find("status 9") != std::string::npos);

    unsetenv("FOREVERVIEWER_FFMPEG");
    std::filesystem::remove_all(dir);
    return 0;
}

int TestMissingFfmpegBinary() {
    unsetenv("FOREVERVIEWER_VIDEO_FFMPEG_EXTRA");
    setenv("FOREVERVIEWER_FFMPEG",
           "/nonexistent/foreverviewer-test-ffmpeg", 1);
    const std::filesystem::path dir =
            std::filesystem::temp_directory_path() /
            "foreverviewer-encoder-test-missing";
    std::filesystem::create_directories(dir);

    auto backend = encoder::CreateFfmpegEncoderBackend();
    std::string error;
    CHECK(!backend->Open(
            MakeRequest((dir / "out.mp4").string(), Container::Mp4),
            &error));
    CHECK(error.find("could not be started") != std::string::npos);

    unsetenv("FOREVERVIEWER_FFMPEG");
    std::filesystem::remove_all(dir);
    return 0;
}

int TestOpenValidation() {
    unsetenv("FOREVERVIEWER_FFMPEG");
    unsetenv("FOREVERVIEWER_VIDEO_FFMPEG_EXTRA");
    auto backend = encoder::CreateFfmpegEncoderBackend();
    std::string error;

    EncoderRequest oddWidth =
            MakeRequest("/tmp/x.mp4", Container::Mp4, "libx264");
    oddWidth.width = 65;
    CHECK(!backend->Open(oddWidth, &error));
    CHECK(error.find("even") != std::string::npos);

    EncoderRequest zeroFps =
            MakeRequest("/tmp/x.mp4", Container::Mp4, "libx264");
    zeroFps.fps = 0;
    CHECK(!backend->Open(zeroFps, &error));

    EncoderRequest missingDir =
            MakeRequest("/nonexistent-dir/x.mp4", Container::Mp4,
                        "libx264");
    CHECK(!backend->Open(missingDir, &error));
    CHECK(error.find("does not exist") != std::string::npos);

    EncoderRequest unknown =
            MakeRequest("/tmp/x.mp4", Container::Mp4, "h264_bogus");
    CHECK(!backend->Open(unknown, &error));
    CHECK(error.find("unknown video encoder") != std::string::npos);

    // Not open: writes and closes must fail cleanly.
    std::vector<std::uint8_t> frame(
            static_cast<std::size_t>(TestWidth) * TestHeight * 3u, 0u);
    CHECK(!backend->WriteFrame(frame.data(), &error));
    CHECK(!backend->Close(&error));
    return 0;
}

int TestWebmIgnoresForcedEncoder() {
    const std::filesystem::path dir =
            std::filesystem::temp_directory_path() /
            "foreverviewer-encoder-test-webm";
    std::filesystem::create_directories(dir);
    const std::filesystem::path script =
            WriteScript(dir, "fake-ffmpeg", AllSucceedScript);
    setenv("FOREVERVIEWER_FFMPEG", script.c_str(), 1);
    unsetenv("FOREVERVIEWER_VIDEO_FFMPEG_EXTRA");

    auto backend = encoder::CreateFfmpegEncoderBackend();
    std::string error;
    CHECK(backend->Open(MakeRequest((dir / "out.webm").string(),
                                    Container::Webm, "nvenc"),
                        &error));
    CHECK(backend->selection().encoder == "libvpx-vp9");
    CHECK(!backend->selection().probed);
    CHECK(WriteSyntheticFrames(backend.get(), 2, &error));
    CHECK(backend->Close(&error));

    unsetenv("FOREVERVIEWER_FFMPEG");
    std::filesystem::remove_all(dir);
    return 0;
}

int TestExtraArgumentsReachFfmpeg() {
    const std::filesystem::path dir =
            std::filesystem::temp_directory_path() /
            "foreverviewer-encoder-test-extra";
    std::filesystem::create_directories(dir);
    // The script records its argv so the test can prove that
    // FOREVERVIEWER_VIDEO_FFMPEG_EXTRA arguments were appended.
    const std::string script =
            "#!/bin/sh\n"
            "cat >/dev/null\n"
            "printf '%s\\n' \"$@\" >> \"" + (dir / "argv.log").string() +
            "\"\n"
            "exit 0\n";
    const std::filesystem::path fake =
            WriteScript(dir, "fake-ffmpeg", script);
    setenv("FOREVERVIEWER_FFMPEG", fake.c_str(), 1);
    setenv("FOREVERVIEWER_VIDEO_FFMPEG_EXTRA", "-threads 2", 1);

    auto backend = encoder::CreateFfmpegEncoderBackend();
    std::string error;
    CHECK(backend->Open(MakeRequest((dir / "out.mp4").string(),
                                    Container::Mp4, "libx264"),
                        &error));
    CHECK(WriteSyntheticFrames(backend.get(), 1, &error));
    CHECK(backend->Close(&error));

    std::ifstream log(dir / "argv.log");
    std::string argument;
    bool sawThreads = false;
    bool sawValue = false;
    std::string previous;
    while (std::getline(log, argument)) {
        if (previous == "-threads" && argument == "2") {
            sawThreads = true;
        }
        if (argument == "2") {
            sawValue = true;
        }
        previous = argument;
    }
    CHECK(sawThreads);
    CHECK(sawValue);

    unsetenv("FOREVERVIEWER_FFMPEG");
    unsetenv("FOREVERVIEWER_VIDEO_FFMPEG_EXTRA");
    std::filesystem::remove_all(dir);
    return 0;
}

bool IntegrationEnabled() {
    const char *flag = std::getenv("FOREVERVIEWER_ENCODER_INTEGRATION_TESTS");
    return flag != nullptr && flag[0] != '\0' && std::strcmp(flag, "0") != 0;
}

// Real-ffmpeg cases: auto-selection on this machine, forced software
// encodes, and byte-identical determinism with a pinned encoder.
int TestIntegration() {
    if (!IntegrationEnabled()) {
        std::cerr << "integration: set FOREVERVIEWER_ENCODER_INTEGRATION_"
                     "TESTS=1 to run; skipping\n";
        return 0;
    }
    unsetenv("FOREVERVIEWER_FFMPEG");
    unsetenv("FOREVERVIEWER_VIDEO_FFMPEG_EXTRA");
    const std::filesystem::path dir =
            std::filesystem::temp_directory_path() /
            "foreverviewer-encoder-test-integration";
    std::filesystem::create_directories(dir);
    std::string error;

    // Auto chain on the real machine: whatever is selected must be one of
    // the known candidates and must actually encode.
    {
        auto backend = encoder::CreateFfmpegEncoderBackend();
        CHECK(backend->Open(
                MakeRequest((dir / "auto.mp4").string(), Container::Mp4),
                &error));
        const std::string chosen = backend->selection().encoder;
        std::cerr << "integration: auto-selected encoder: "
                  << backend->selection().DisplayName() << '\n';
        CHECK(chosen == "h264_nvenc" || chosen == "h264_vaapi" ||
              chosen == "h264_qsv" || chosen == "libx264");
        CHECK(WriteSyntheticFrames(backend.get(), IntegrationFrames,
                                   &error));
        CHECK(backend->Close(&error));
        CHECK(std::filesystem::file_size(dir / "auto.mp4") > 0u);
    }

    // Determinism: identical inputs with a pinned encoder and pinned
    // threads produce byte-identical files.
    setenv("FOREVERVIEWER_VIDEO_FFMPEG_EXTRA", "-threads 1", 1);
    for (const char *run : {"a", "b"}) {
        auto backend = encoder::CreateFfmpegEncoderBackend();
        const std::string path =
                (dir / (std::string("determinism-") + run + ".mp4"))
                        .string();
        CHECK(backend->Open(
                MakeRequest(path, Container::Mp4, "libx264"), &error));
        CHECK(WriteSyntheticFrames(backend.get(), IntegrationFrames,
                                   &error));
        CHECK(backend->Close(&error));
    }
    std::ifstream first(dir / "determinism-a.mp4", std::ios::binary);
    std::ifstream second(dir / "determinism-b.mp4", std::ios::binary);
    CHECK(first && second);
    for (;;) {
        const int a = first.get();
        const int b = second.get();
        if (a != b) {
            std::cerr << "FAIL: pinned-encoder encodes differ at byte "
                      << first.tellg() << '\n';
            return 1;
        }
        if (a == std::char_traits<char>::eof()) {
            break;
        }
    }

    unsetenv("FOREVERVIEWER_VIDEO_FFMPEG_EXTRA");
    std::filesystem::remove_all(dir);
    return 0;
}

#endif // !defined(_WIN32)

} // namespace

int main() {
#if !defined(_WIN32)
    if (TestAutoFallsBackToSoftware() != 0) return 1;
    if (TestAllCandidatesFail() != 0) return 1;
    if (TestForcedEncoderHasNoFallback() != 0) return 1;
    if (TestMissingFfmpegBinary() != 0) return 1;
    if (TestOpenValidation() != 0) return 1;
    if (TestWebmIgnoresForcedEncoder() != 0) return 1;
    if (TestExtraArgumentsReachFfmpeg() != 0) return 1;
    if (TestIntegration() != 0) return 1;
    std::cerr << "encoder backend tests passed\n";
#else
    std::cerr << "encoder backend tests require POSIX; skipping\n";
#endif
    return 0;
}
