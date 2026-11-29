#include "app/viewer/native_gl_height_normal.h"
#include "native_bitmap_upload_test_support.h"
#include <cstdlib>
#ifdef HEIGHT_NORMAL_BASELINE
#include "legacy_height_upload.h"
#endif

namespace {
std::size_t vectorChannels = 0u, normalCases = 0u, pipelineCases = 0u, selectionCases = 0u, resolvedCases = 0u;
float Real(std::uint32_t bits) { float value; std::memcpy(&value, &bits, sizeof value); return value; }
void Selection(Row &row) {
    const auto f0 = row.Word(), f1 = row.Word(), flags = row.Word(), depth = row.Word();
    std::set<unsigned> removed; for (auto n = row.Word(); n; --n) removed.insert(row.Word());
    const auto expected = row.Word(); const PlugImageLayout image{4u, 4u, 1u, flags};
    Check(unsigned(NativeBitmapSurface::Select(image, f0, f1, depth, [&](F f) { return !removed.count(unsigned(f)); })) == expected, "native normal format selection");
    Check(row.Word() == 1u && row.Word() == 0u && row.Word() == 1u, "static native format contract");
    Check(NativeBitmapSurface::Select(image, f0, f1, depth, [](F) { return false; }) == F::Unknown, "unsupported normal format");
    ++selectionCases;
}
void Normal(Row &row, bool pipeline, bool resolved) {
    NativeBitmapMips::Policy policy;
    policy.flags4c = row.Word(); policy.flags50 = row.Word(); policy.flags54 = row.Word();
    const auto scale = Real(row.Word()), decay = Real(row.Word());
    const auto start = row.Word(), all = row.Word(); const auto bytes = row.Blob();
    const bool mips = (policy.flags4c & 0x100000u) != 0u;
    CPlugBitmap bitmap;
    Require(PrepareNativeTga(bitmap, bytes, policy, mips || (!pipeline && start != 0u), true), "height preparation rejected");
    const auto flags = bitmap.NativeFlags();
    for (auto f : flags) Check(f == row.Word(), "height bitmap flags");
    const auto &source = *bitmap.Image();
    Check(source.NativeLayout().flags == row.Word(), "height image flags");
    Equal(source.PixelBytes(), row.Blob());
    if (!pipeline) {
        const auto expectedVectors = row.Blob();
        const auto count = row.Word();
        for (unsigned encoding = 0u; encoding < count; ++encoding) {
            const auto usage = row.Word(), format = row.Word(), width = row.Word(), height = row.Word(), imageFlags = row.Word();
            const auto pixels = row.Blob(); NativeHeightNormal::Image output; std::vector<std::array<float, 3>> vectors;
            Require(NativeHeightNormal::Build(source, flags[0], flags[2], scale, decay, usage, format, start, all != 0u, output, &vectors), "height producer rejected");
            Check(output.layout.width == width && output.layout.height == height && output.layout.flags == imageFlags, "native normal layout");
            Equal(output.pixels, pixels);
            if (encoding == 0u) {
                Require(vectors.size() * 12u == expectedVectors.size(), "native vector extent");
                for (std::size_t i = 0u; i < vectors.size(); ++i) for (unsigned c = 0u; c < 3u; ++c) {
                    float expected; std::memcpy(&expected, expectedVectors.data() + i * 12u + c * 4u, 4u);
                    Check(std::memcmp(&expected, &vectors[i][c], 4u) == 0, "original vector bits"); ++vectorChannels;
                }
            }
        }
        ++normalCases; return;
    }
    const auto format = row.Word(), skip = row.Word(), convertedFlags = row.Word();
    record += " format=" + std::to_string(format);
    Check(unsigned(NativeGlStaticFormat(source.NativeLayout(), flags[0], flags[1])) == format, "native keeper format");
    unsigned usage = 0u, componentFormat = 0u;
    NativeHeightNormal::Image output;
    if (resolved) { output.layout = source.NativeLayout(); output.pixels = source.PixelBytes(); }
    else {
        const auto converted = row.Blob();
        Require(NativeHeightNormal::Encoding(flags[0] & 255u, F(format), usage, componentFormat), "native dispatch rejected");
        Require(NativeHeightNormal::Build(source, flags[0], flags[2], scale, decay, usage, componentFormat, 0u, true, output), "native upload producer rejected");
        Equal(output.pixels, converted);
    }
    Check(output.layout.flags == convertedFlags, "converted keeper layout");
    const auto levels = row.Word(); GLuint texture = 0u;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 8); glPixelStorei(GL_UNPACK_SWAP_BYTES, GL_TRUE);
#ifdef HEIGHT_NORMAL_BASELINE
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1); glPixelStorei(GL_UNPACK_SWAP_BYTES, GL_FALSE);
    const bool uploaded = (flags[0] & 255u) == 5u
            ? UploadHeightNormalTgaBytes(bytes, scale, decay, std::getenv("FV_BASELINE_SIGNED") != nullptr, &texture)
            : UploadNativeHeightNormal(bytes, policy, scale, decay, mips, start, &texture);
#else
    const bool uploaded = UploadNativeHeightNormal(bytes, policy, scale, decay, mips, start, &texture);
#endif
    Check(uploaded, "height upload rejected");
    if (uploaded) {
        GLint maximum; glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &maximum);
        Check(maximum == int(levels) - 1, "height mip count");
#ifndef HEIGHT_NORMAL_BASELINE
        GLint alignment, swap; glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment); glGetIntegerv(GL_UNPACK_SWAP_BYTES, &swap);
        Check(alignment == 8 && swap == GL_TRUE, "height unpack state leak");
#endif
    }
    auto description = output.layout; std::size_t offset = 0u;
    for (unsigned level = 0u; level < skip; ++level) {
        offset += std::size_t(description.width) * description.height * description.Components() * description.ComponentByteCount();
        description.width = std::max(description.width / 2u, 1u); description.height = std::max(description.height / 2u, 1u);
    }
    for (unsigned level = 0u; level < levels; ++level) {
        const auto width = row.Word(), height = row.Word(), pitch = row.Word(); const auto expected = row.Blob();
        Check(width == description.width && height == description.height, "native level extent");
        Bytes surface(expected.size(), 0xcdu);
        const auto size = std::size_t(width) * height * description.Components() * description.ComponentByteCount();
        Require(NativeBitmapSurface::Convert(F(format), flags[0], description, output.pixels.data() + offset, size, surface.data(), surface.size(), pitch), "normal surface conversion");
        Equal(surface, expected);
        if (uploaded) Gpu(texture, format, level, width, height, pitch, expected, format == 63u && componentFormat == 6u);
        offset += size;
        description.width = std::max(description.width / 2u, 1u); description.height = std::max(description.height / 2u, 1u);
    }
    if (uploaded) glDeleteTextures(1, &texture);
    if (resolved) ++resolvedCases; else ++pipelineCases;
}
void Guards() {
    record = "guards";
    const Bytes bytes{0,0,3,0,0,0,0,0,0,0,0,0,1,0,1,0,8,0,128};
    NativeBitmapMips::Policy policy; policy.flags4c = 5; policy.flags54 = 1;
    CPlugBitmap bitmap; Require(PrepareNativeTga(bitmap, bytes, policy, false, true), "guard source");
    NativeHeightNormal::Image output;
    for (float scale : {std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        GLuint sentinel = 1234u;
        Check(!UploadNativeHeightNormal(bytes, policy, scale, 0.5f, false, 0u, &sentinel) && sentinel == 1234u, "invalid height scale accepted");
        Check(!NativeHeightNormal::Build(*bitmap.Image(), 5u, 1u, scale, 0.5f, 10u, 0u, 0u, true, output), "invalid producer scale accepted");
    }
    Check(!NativeHeightNormal::Build(*bitmap.Image(), 5u, 1u, 1.0f, 0.5f, 10u, 0u, 32u, true, output), "invalid mip shift accepted");
    Check(!UploadNativeHeightNormal(bytes, policy, 1.0f, 0.5f, false, 0u, nullptr), "null texture output accepted");
    const auto key = NativeHeightNormalKey(policy, 1.0f, 0.5f);
    Check(key != NativeHeightNormalKey(policy, 2.0f, 0.5f) && key != NativeHeightNormalKey(policy, 1.0f, 0.25f), "height scales absent from cache key");
    policy.flags54 = 0; Check(key != NativeHeightNormalKey(policy, 1.0f, 0.5f), "height orientation absent from cache key");
}
}

int main(int argc, char **argv) {
    try {
        Require(argc == 3, "expected fixture and renderer");
        const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Require(display != EGL_NO_DISPLAY && eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
        const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Require(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "GL context");
        std::cout << "GL renderer: " << glGetString(GL_RENDERER) << '\n'; Setup();
        std::ifstream input(argv[1]); Require(bool(input), "fixture open"); std::string line;
        while (std::getline(input, line)) {
            Row row(line); std::string tag; row.stream >> tag;
            if (tag == "D") { std::string id, hex; row.stream >> id >> hex; blobs.emplace(id, Decode(hex)); continue; }
            record = tag + std::to_string(cases++);
            if (tag == "F") Selection(row); else if (tag == "N" || tag == "P" || tag == "R") Normal(row, tag != "N", tag == "R"); else Require(false, "fixture tag");
            std::string tail; Require(!(row.stream >> tail), "unused fixture tokens"); Require(glGetError() == GL_NO_ERROR, "GL error");
        }
        Check(selectionCases == 4576u && normalCases == 243u && pipelineCases == 540u && resolvedCases == 138u, "height fixture coverage"); Guards();
        std::ifstream rendererFile(argv[2]); const std::string renderer((std::istreambuf_iterator<char>(rendererFile)), {});
        for (const auto *binding : {"NativeHeightNormal::Usage(bitmap.archivedFlags4c & 255u)", "NativeHeightNormalKey(bitmapPolicy, bitmap.archivedBumpScale, bitmap.archivedBumpMipScale)", "bitmap.archivedBumpMipScale, mipmapped, installedMipSkip, &texture.name)"})
            Check(renderer.find(binding) != std::string::npos, "height renderer binding");
        Check(renderer.find("UploadHeightNormalTgaBytes(") == std::string::npos, "approximate height uploader remains");
        glDeleteProgram(program); glDeleteTextures(1, &target); glDeleteVertexArrays(1, &vao); glDeleteFramebuffers(1, &framebuffer);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); eglDestroyContext(display, context); eglTerminate(display);
        std::cout << "Native height normals: " << cases << " cases, " << cpuBytes << " CPU bytes, " << vectorChannels << " exact vector channels, " << gpuChannels << " GPU channels, " << checks << " checks, " << failures << " mismatches\n";
        for (const auto &[field, count] : failedFields) std::cerr << field << ": " << count << '\n';
        return failures ? 1 : 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
