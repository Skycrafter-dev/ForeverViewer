#include "app/viewer/encoder/encoder_args.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <sstream>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace foreverviewer {
namespace encoder {
namespace {

constexpr const char *DefaultVaapiRenderNode = "/dev/dri/renderD128";

bool IsVaapi(const EncoderCandidate &candidate) {
    return candidate.encoder == "h264_vaapi";
}

void AppendInputArguments(std::vector<std::string> *arguments,
                          const EncoderCandidate &candidate,
                          const EncoderArgOptions &options) {
    arguments->push_back("-hide_banner");
    arguments->push_back("-nostats");
    arguments->push_back("-loglevel");
    arguments->push_back("error");
    arguments->push_back("-y");
    // -vaapi_device is a global option that also seeds hwupload through the
    // filter hw device; it must precede the inputs.
    if (IsVaapi(candidate) && !candidate.vaapiDevice.empty()) {
        arguments->push_back("-vaapi_device");
        arguments->push_back(candidate.vaapiDevice);
    }
    arguments->push_back("-f");
    arguments->push_back("rawvideo");
    arguments->push_back("-pixel_format");
    arguments->push_back("rgb24");
    arguments->push_back("-video_size");
    arguments->push_back(std::to_string(options.width) + "x" +
                         std::to_string(options.height));
    arguments->push_back("-framerate");
    arguments->push_back(std::to_string(options.fps));
    arguments->push_back("-i");
    arguments->push_back("-");
}

// Quality anchors: libx264 -crf 18 maps to constant-QP 18 on the hardware
// encoders (rough visual parity, not bit parity).
void AppendMp4CodecArguments(std::vector<std::string> *arguments,
                             const EncoderCandidate &candidate) {
    if (candidate.encoder == "h264_nvenc") {
        for (const char *flag : {"-c:v", "h264_nvenc", "-rc", "constqp",
                                 "-qp", "18", "-pix_fmt", "yuv420p",
                                 "-movflags", "+faststart"}) {
            arguments->push_back(flag);
        }
    } else if (IsVaapi(candidate)) {
        // Frames travel to the device through the filter graph; do not pass
        // -pix_fmt alongside it.
        for (const char *flag : {"-vf", "format=nv12|vaapi,hwupload",
                                 "-c:v", "h264_vaapi", "-qp", "18",
                                 "-movflags", "+faststart"}) {
            arguments->push_back(flag);
        }
    } else if (candidate.encoder == "h264_qsv") {
        for (const char *flag : {"-c:v", "h264_qsv", "-global_quality", "18",
                                 "-pix_fmt", "nv12", "-movflags",
                                 "+faststart"}) {
            arguments->push_back(flag);
        }
    } else if (candidate.encoder == "h264_amf") {
        for (const char *flag : {"-c:v", "h264_amf", "-rc", "cqp", "-qp_i",
                                 "18", "-qp_p", "18", "-pix_fmt", "yuv420p",
                                 "-movflags", "+faststart"}) {
            arguments->push_back(flag);
        }
    } else {
        // libx264 and any other forced software encoder: the historical
        // argument set, byte for byte.
        for (const char *flag : {"-c:v", "libx264", "-preset", "medium",
                                 "-crf", "18", "-pix_fmt", "yuv420p",
                                 "-movflags", "+faststart"}) {
            arguments->push_back(flag);
        }
    }
}

void AppendCodecArguments(std::vector<std::string> *arguments,
                          const EncoderCandidate &candidate,
                          const EncoderArgOptions &options) {
    if (options.container == Container::Webm) {
        // WebM stays on software VP9; hardware encoders are H.264 only here.
        for (const char *flag : {"-c:v", "libvpx-vp9", "-crf", "30",
                                 "-b:v", "0", "-pix_fmt", "yuv420p"}) {
            arguments->push_back(flag);
        }
        return;
    }
    AppendMp4CodecArguments(arguments, candidate);
}

void AppendExtraArguments(std::vector<std::string> *arguments,
                          const EncoderArgOptions &options) {
    arguments->insert(arguments->end(),
                      options.extraArguments.begin(),
                      options.extraArguments.end());
}

} // namespace

EncoderPlatform CurrentEncoderPlatform() {
#if defined(_WIN32)
    return EncoderPlatform::Windows;
#else
    return EncoderPlatform::Linux;
#endif
}

std::vector<std::string> BuildEncodeArguments(
        const EncoderCandidate &candidate,
        const EncoderArgOptions &options,
        const std::string &outputPath) {
    std::vector<std::string> arguments;
    AppendInputArguments(&arguments, candidate, options);
    AppendCodecArguments(&arguments, candidate, options);
    AppendExtraArguments(&arguments, options);
    arguments.push_back(outputPath);
    return arguments;
}

std::vector<std::string> BuildProbeArguments(
        const EncoderCandidate &candidate,
        const EncoderArgOptions &options,
        int probeFrames) {
    std::vector<std::string> arguments;
    AppendInputArguments(&arguments, candidate, options);
    AppendCodecArguments(&arguments, candidate, options);
    AppendExtraArguments(&arguments, options);
    arguments.push_back("-frames:v");
    arguments.push_back(std::to_string(probeFrames));
    arguments.push_back("-f");
    arguments.push_back("null");
    arguments.push_back("-");
    return arguments;
}

std::vector<EncoderCandidate> BuiltinEncoderCandidates(EncoderPlatform platform) {
    if (platform == EncoderPlatform::Windows) {
        // AMF exists only on Windows; VAAPI only on Linux.
        return {{"h264_nvenc", ""}, {"h264_amf", ""}, {"h264_qsv", ""},
                {"libx264", ""}};
    }
    return {{"h264_nvenc", ""}, {"h264_vaapi", ""}, {"h264_qsv", ""},
            {"libx264", ""}};
}

std::vector<std::string> EnumerateVaapiRenderNodes() {
    std::vector<std::string> nodes;
    std::error_code error;
    for (const std::filesystem::directory_entry &entry :
         std::filesystem::directory_iterator("/dev/dri", error)) {
        const std::string name = entry.path().filename().string();
        if (name.rfind("renderD", 0u) != 0u) {
            continue;
        }
        bool numeric = name.size() > 7u;
        for (std::size_t index = 7u; numeric && index < name.size();
             ++index) {
            if (std::isdigit(static_cast<unsigned char>(name[index])) ==
                0) {
                numeric = false;
            }
        }
        if (numeric) {
            nodes.push_back(entry.path().string());
        }
    }
    std::sort(nodes.begin(), nodes.end());
    return nodes;
}

std::vector<EncoderCandidate> ExpandVaapiCandidates(
        const std::vector<EncoderCandidate> &candidates,
        std::vector<std::string> renderNodes) {
    std::sort(renderNodes.begin(), renderNodes.end());
    std::vector<EncoderCandidate> expanded;
    for (const EncoderCandidate &candidate : candidates) {
        if (!IsVaapi(candidate)) {
            expanded.push_back(candidate);
            continue;
        }
        if (renderNodes.empty()) {
            // Keep the conventional node so the probe can produce a real
            // failure message instead of silently skipping VAAPI.
            expanded.push_back({"h264_vaapi", DefaultVaapiRenderNode});
            continue;
        }
        for (const std::string &node : renderNodes) {
            expanded.push_back({"h264_vaapi", node});
        }
    }
    return expanded;
}

std::vector<EncoderCandidate> DefaultEncoderCandidates(EncoderPlatform platform) {
    if (platform == EncoderPlatform::Windows) {
        return BuiltinEncoderCandidates(platform);
    }
    return ExpandVaapiCandidates(BuiltinEncoderCandidates(platform),
                                 EnumerateVaapiRenderNodes());
}

std::vector<EncoderCandidate> AutoEncoderCandidates() {
    return DefaultEncoderCandidates(CurrentEncoderPlatform());
}

ForcedEncoderResolution ResolveForcedEncoder(const std::string &name) {
    ForcedEncoderResolution result;
    if (name.empty() || name == "auto") {
        result.autoSelect = true;
        return result;
    }
    if (name == "nvenc" || name == "h264_nvenc") {
        result.candidate = {"h264_nvenc", ""};
    } else if (name == "vaapi" || name == "h264_vaapi") {
        std::string device = DefaultVaapiRenderNode;
        const std::vector<std::string> nodes = EnumerateVaapiRenderNodes();
        if (!nodes.empty()) {
            device = nodes.front();
        }
        result.candidate = {"h264_vaapi", device};
    } else if (name == "qsv" || name == "h264_qsv") {
        result.candidate = {"h264_qsv", ""};
    } else if (name == "amf" || name == "h264_amf") {
        result.candidate = {"h264_amf", ""};
    } else if (name == "libx264" || name == "x264") {
        result.candidate = {"libx264", ""};
    } else {
        result.error =
                "expected auto, nvenc, vaapi, qsv, amf, or libx264";
        return result;
    }
    return result;
}

std::vector<std::string> SplitExtraArguments(const std::string &value) {
    std::vector<std::string> arguments;
    std::istringstream stream(value);
    std::string item;
    while (stream >> item) {
        arguments.push_back(item);
    }
    return arguments;
}

} // namespace encoder
} // namespace foreverviewer
