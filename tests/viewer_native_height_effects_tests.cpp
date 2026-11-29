#include "app/viewer/native_gl_height_effects.h"
#include "native_bitmap_upload_test_support.h"
#ifdef HEIGHT_EFFECTS_BASELINE
#include "legacy_effects_upload.h"
#endif

namespace {
struct TestImage : CPlugFileImg { using CPlugFileImg::AssignNativePixels; using CPlugFileImg::SetNativeLayout; };
std::size_t selectionCases = 0u, kernelCases = 0u, pipelineCases = 0u, unwrittenCases = 0u;
float Real(std::uint32_t bits) { float value; std::memcpy(&value, &bits, sizeof value); return value; }
NativeHeightEffects::Image Image(Row &row) {
    NativeHeightEffects::Image result;
    result.layout.width = row.Word(); result.layout.height = row.Word(); result.layout.depth = 1u;
    result.layout.flags = row.Word(); result.pixels = row.Blob(); return result;
}
void EqualImage(const NativeHeightEffects::Image &actual, const NativeHeightEffects::Image &expected) {
    Check(actual.layout.width == expected.layout.width && actual.layout.height == expected.layout.height &&
          actual.layout.flags == expected.layout.flags, "original producer layout");
    Equal(actual.pixels, expected.pixels);
}
void Selection(Row &row) {
    const auto f0 = row.Word(), f1 = row.Word(), flags = row.Word(), depth = row.Word();
    std::set<unsigned> removed; for (auto n = row.Word(); n; --n) removed.insert(row.Word());
    const auto expected = row.Word(); const PlugImageLayout image{4u, 4u, 1u, flags};
    Check(unsigned(NativeBitmapSurface::Select(image, f0, f1, depth, [&](F f) { return !removed.count(unsigned(f)); })) == expected, "native effect format selection");
    Check(row.Word() == 1u && row.Word() == 0u && row.Word() == 1u, "static native format contract");
    Check(NativeBitmapSurface::Select(image, f0, f1, depth, [](F) { return false; }) == F::Unknown, "unsupported effect format");
    ++selectionCases;
}
void Kernel(Row &row) {
    const auto flags = row.Word(); const auto scale = Real(row.Word()), decay = Real(row.Word());
    auto image = Image(row); TestImage source; source.AssignNativePixels(image.layout, std::move(image.pixels));
    for (auto count = row.Word(); count; --count) {
        const auto kind = row.Word(), extra = row.Word(), wide = row.Word(); const auto expected = Image(row);
        NativeHeightEffects::Image actual;
        Require(NativeHeightEffects::Build(source, flags, scale, decay, kind == 8u, extra != 0u, wide != 0u, actual), "height effects kernel rejected");
        EqualImage(actual, expected);
    }
    ++kernelCases;
}
void Unwritten(Row &row) {
    const auto format = row.Word(), components = row.Word(), wide = row.Word(), flags = row.Word();
    Check(row.Word() == 1u && row.Word() == 3u && row.Word() == 3u, "unwritten surface extent");
    const auto pitch = row.Word(); const auto expected = row.Blob();
    for (auto byte : expected) Check(byte == 0xcdu, "native unexpectedly wrote unsupported keeper");
    Check(!NativeGlFormatSupported(F(format)), "uninitialized native keeper advertised");
    const PlugImageLayout layout{3u, 3u, 1u, flags}; Bytes source(9u * components * (wide ? 2u : 1u), 127u), output(expected.size(), 0xcdu);
    Check(!NativeBitmapSurface::Convert(F(format), 4u, layout, source.data(), source.size(), output.data(), output.size(), pitch), "uninitialized native keeper converted");
    ++unwrittenCases;
}
void Pipeline(Row &row) {
    NativeBitmapMips::Policy policy; policy.flags4c = row.Word(); policy.flags50 = row.Word(); policy.flags54 = 0x03000a00u;
    const auto scale = Real(row.Word()), decay = Real(row.Word()); const auto requested = row.Word(); const auto bytes = row.Blob();
    const bool mips = (policy.flags4c & 0x100000u) != 0u;
    CPlugBitmap bitmap; Require(PrepareNativeTga(bitmap, bytes, policy, mips, true), "effects preparation rejected");
    const auto flags = bitmap.NativeFlags(); for (auto f : flags) Check(f == row.Word(), "effect bitmap flags");
    const auto expectedSource = Image(row); const auto &source = *bitmap.Image();
    EqualImage({source.NativeLayout(), source.PixelBytes()}, expectedSource);
    const auto format = row.Word(), skip = row.Word(), converted = row.Word(); const auto expectedImage = Image(row);
    record += " usage=" + std::to_string(flags[0] & 255u) + " format=" + std::to_string(format);
    Check(unsigned(NativeGlStaticFormat(source.NativeLayout(), flags[0], flags[1])) == format, "native effect keeper format");
    NativeHeightEffects::Image image;
    if (converted) {
        bool displacement = false, extra = false, wide = false;
        Require(NativeHeightEffects::Encoding(flags[0] & 255u, F(format), displacement, extra, wide), "effect dispatch rejected");
        Require(NativeHeightEffects::Build(source, flags[0], scale, decay, displacement, extra, wide, image), "effect upload producer rejected");
    } else image = {source.NativeLayout(), source.PixelBytes()};
    EqualImage(image, expectedImage);
    Check(image.layout.flags == row.Word(), "uploaded producer layout"); const auto levels = row.Word(); GLuint texture = 0u;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 8); glPixelStorei(GL_UNPACK_SWAP_BYTES, GL_TRUE);
#ifdef HEIGHT_EFFECTS_BASELINE
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1); glPixelStorei(GL_UNPACK_SWAP_BYTES, GL_FALSE);
    const bool uploaded = UploadTgaBytes(bytes, false, &texture, requested, nullptr, &policy, mips);
#else
    const bool uploaded = UploadNativeHeightEffects(bytes, policy, scale, decay, mips, requested, &texture);
#endif
    Check(uploaded, "effect upload rejected");
    if (uploaded) {
        GLint maximum; glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &maximum);
        Check(maximum == int(levels) - 1, "effect mip count");
#ifndef HEIGHT_EFFECTS_BASELINE
        GLint alignment, swap; glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment); glGetIntegerv(GL_UNPACK_SWAP_BYTES, &swap);
        Check(alignment == 8 && swap == GL_TRUE, "effect unpack state leak");
#endif
    }
    auto description = image.layout; std::size_t offset = 0u;
    for (unsigned level = 0u; level < skip; ++level) {
        offset += std::size_t(description.width) * description.height * description.Components() * description.ComponentByteCount();
        description.width = std::max(description.width / 2u, 1u); description.height = std::max(description.height / 2u, 1u);
    }
    for (unsigned level = 0u; level < levels; ++level) {
        const auto width = row.Word(), height = row.Word(), pitch = row.Word(); const auto expected = row.Blob();
        Check(width == description.width && height == description.height, "effect level extent");
        Bytes surface(expected.size(), 0xcdu);
        const auto size = std::size_t(width) * height * description.Components() * description.ComponentByteCount();
        Require(NativeBitmapSurface::Convert(F(format), flags[0], description, image.pixels.data() + offset, size, surface.data(), surface.size(), pitch), "effect surface conversion");
        Equal(surface, expected);
        if (uploaded) Gpu(texture, format, level, width, height, pitch, expected);
        offset += size;
        description.width = std::max(description.width / 2u, 1u); description.height = std::max(description.height / 2u, 1u);
    }
    if (uploaded) glDeleteTextures(1, &texture);
    ++pipelineCases;
}
void Guards() {
    record = "guards";
    const Bytes bytes{0,0,3,0,0,0,0,0,0,0,0,0,2,0,2,0,8,0,0,255,64,192};
    NativeBitmapMips::Policy policy; policy.flags4c = 2u;
    CPlugBitmap bitmap; Require(PrepareNativeTga(bitmap, bytes, policy, false, true), "guard source");
    NativeHeightEffects::Image output; output.pixels = {17u};
    for (float scale : {std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        GLuint sentinel = 1234u;
        Check(!UploadNativeHeightEffects(bytes, policy, scale, 0.5f, false, 0u, &sentinel) && sentinel == 1234u, "invalid effect scale accepted");
        Check(!NativeHeightEffects::Build(*bitmap.Image(), 2u, scale, 0.5f, false, false, false, output) && output.pixels == Bytes{17u}, "invalid producer scale changed output");
    }
    Check(!UploadNativeHeightEffects(bytes, policy, 1.0f, 0.5f, false, 0u, nullptr), "null texture output accepted");
    GLuint sentinel = 1234u;
    Check(!UploadNativeHeightNormal(bytes, policy, 1.0f, 0.5f, false, 0u, &sentinel), "normal uploader accepted DuDv");
    const auto key = NativeHeightEffectsKey(policy, 1.0f, 0.5f);
    Check(key != NativeHeightEffectsKey(policy, 2.0f, 0.5f) && key != NativeHeightEffectsKey(policy, 1.0f, 0.25f), "effect scales absent from cache key");
    policy.flags4c |= 1u << 25u; Check(key != NativeHeightEffectsKey(policy, 1.0f, 0.5f), "effect addressing absent from cache key");
    policy.flags4c = 5u; Check(!UploadNativeHeightEffects(bytes, policy, 1.0f, 0.5f, false, 0u, &sentinel), "effects uploader accepted normals");
    std::uint32_t encoded = 17u;
    Check(!NativeHeightEffects::Encode(1e30f, true, encoded) && encoded == 17u, "undefined CRT overflow accepted");
    for (const auto layout : {PlugImageLayout{1u,1u,1u,0x80c5u}, PlugImageLayout{2u,2u,1u,0x8005u}}) {
        TestImage shortImage; shortImage.SetNativeLayout(layout);
        Check(!NativeHeightEffects::Build(shortImage, 2u, 1.0f, 0.5f, false, false, false, output), "invalid source accepted");
    }
    bool displacement = false, extra = false, wide = false;
    for (auto format : {F::Lvu655, F::Xlvu8888, F::Awvu2101010})
        Check(!NativeHeightEffects::Encoding(2u, format, displacement, extra, wide), "undefined DuDv surface route accepted");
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
            if (tag == "F") Selection(row); else if (tag == "K") Kernel(row); else if (tag == "P") Pipeline(row); else if (tag == "U") Unwritten(row); else Require(false, "fixture tag");
            std::string tail; Require(!(row.stream >> tail), "unused fixture tokens"); Require(glGetError() == GL_NO_ERROR, "GL error");
        }
        Check(selectionCases == 532u && kernelCases == 2048u && pipelineCases == 1944u && unwrittenCases == 12u, "height effects fixture coverage"); Guards();
        std::ifstream rendererFile(argv[2]); const std::string renderer((std::istreambuf_iterator<char>(rendererFile)), {});
        for (const auto *binding : {"NativeHeightEffects::Usage(bitmap.archivedFlags4c & 255u)", "NativeHeightEffectsKey(bitmapPolicy, bitmap.archivedBumpScale, bitmap.archivedBumpMipScale)", "const bool derivedFromHeight = normalFromHeight || effectsFromHeight;"})
            Check(renderer.find(binding) != std::string::npos, "effect renderer binding");
        std::size_t calls = 0u, position = 0u;
        while ((position = renderer.find("UploadNativeHeightEffects(", position)) != std::string::npos) { ++calls; ++position; }
        Check(calls == 3u, "missing installed/replacement/archive effect route");
        glDeleteProgram(program); glDeleteTextures(1, &target); glDeleteVertexArrays(1, &vao); glDeleteFramebuffers(1, &framebuffer);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); eglDestroyContext(display, context); eglTerminate(display);
        std::cout << "Native height effects: " << cases << " cases, " << cpuBytes << " CPU bytes, " << gpuChannels << " GPU channels, " << checks << " checks, " << failures << " mismatches\n";
        for (const auto &[field, count] : failedFields) std::cerr << field << ": " << count << '\n';
        return failures ? 1 : 0;
    } catch (const std::exception &error) { std::cerr << record << ": " << error.what() << '\n'; return 1; }
}
