#include "app/viewer/native_gl_tga_image.h"
#include "app/viewer/native_gl_jpeg_image.h"
#include "native_bitmap_upload_test_support.h"
#ifdef BITMAP_UPLOAD_BASELINE
#include "legacy_tga_upload.h"
#endif

namespace {
void Selection(Row &row) {
    const auto flags4c = row.Word(), flags50 = row.Word(), imageFlags = row.Word(), depth = row.Word();
    std::set<unsigned> removed; for (auto count = row.Word(); count; --count) removed.insert(row.Word());
    const auto expected = row.Word(); const PlugImageLayout layout{4u, 4u, 1u, imageFlags};
    Check(unsigned(NativeBitmapSurface::Select(layout, flags4c, flags50, depth, [&](F format) { return !removed.count(unsigned(format)); })) == expected, "original format selection");
    Check(row.Word() == 1u && row.Word() == 0u && row.Word() == 1u, "native static selection precondition");
    Check(NativeBitmapSurface::Select(layout, flags4c, flags50, depth, [](F) { return false; }) == F::Unknown, "unsupported format accepted");
}
void Surface(Row &row) {
    const auto format = row.Word(), usage = row.Word(), flags = row.Word(), width = row.Word(), height = row.Word();
    const auto source = row.Blob(); Check(row.Word() == flags && row.Word() == 1u, "raw image contract");
    Check(row.Word() == width && row.Word() == height, "raw surface contract");
    const auto pitch = row.Word(); const auto expected = row.Blob(); Bytes output(expected.size(), 0xcdu);
    const PlugImageLayout layout{width, height, 1u, flags};
    Require(NativeBitmapSurface::Convert(F(format), usage, layout, source.data(), source.size(), output.data(), output.size(), pitch), "surface conversion rejected");
    Equal(output, expected);
    if (NativeGlFormatSupported(F(format))) {
        GLuint texture; glGenTextures(1, &texture); glBindTexture(GL_TEXTURE_2D, texture); glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        Require(UploadNativeBitmapLevel(F(format), usage, layout, source.data(), source.size(), 0), "raw GL upload rejected");
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        Gpu(texture, format, 0u, width, height, pitch, expected, format == 63u && layout.Components() == 3u && layout.Format() == 6u);
        glDeleteTextures(1, &texture);
    }
}
void Pipeline(Row &row, bool jpeg) {
    NativeBitmapMips::Policy policy{}; policy.flags4c = row.Word(); policy.flags50 = row.Word(); policy.flags54 = 0x03000a00u;
    const auto request = row.Word(); const auto source = row.Blob(); const bool mips = (policy.flags4c & 0x100000u) != 0u;
    if (!jpeg) {
        const auto flags4c = row.Word(), flags50 = row.Word();
#ifndef BITMAP_UPLOAD_BASELINE
        CPlugBitmap bitmap; Require(PrepareNativeTga(bitmap, source, policy, mips), "TGA preparation rejected");
        Check(bitmap.NativeFlags()[0] == flags4c && bitmap.NativeFlags()[1] == flags50, "resolved bitmap flags");
#else
        (void)flags4c; (void)flags50;
#endif
    }
    const auto format = row.Word(), skip = row.Word(); (void)skip; row.Word(); const auto levels = row.Word();
    GLuint texture = 0u; glPixelStorei(GL_UNPACK_ALIGNMENT, 8); glPixelStorei(GL_UNPACK_SWAP_BYTES, GL_TRUE); bool uploaded;
    if (jpeg) uploaded = UploadNativeJpeg(source, policy.flags4c, policy.flags50, mips, request, &texture);
#ifdef BITMAP_UPLOAD_BASELINE
    else { glPixelStorei(GL_UNPACK_ALIGNMENT, 1); uploaded = UploadTgaBytes(source, false, &texture, request, nullptr, &policy, mips); }
#else
    else uploaded = UploadNativeTga(source, policy, mips, request, &texture);
#endif
    Check(uploaded, "native pipeline rejected");
    if (uploaded) {
        GLint maximum = -1, alignment = -1; glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &maximum); glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
        Check(maximum == int(levels) - 1, "GPU mip count");
#ifndef BITMAP_UPLOAD_BASELINE
        Check(alignment == 8, "unpack alignment leak");
        GLint swapBytes = GL_FALSE; glGetIntegerv(GL_UNPACK_SWAP_BYTES, &swapBytes);
        Check(swapBytes == GL_TRUE, "unpack byte-swap leak");
#endif
    }
    for (unsigned level = 0; level < levels; ++level) {
        const auto width = row.Word(), height = row.Word(), pitch = row.Word(); const auto expected = row.Blob();
        if (uploaded) Gpu(texture, format, level, width, height, pitch, expected);
    }
    if (uploaded) glDeleteTextures(1, &texture);
}
void Guards() {
    record = "guards"; Bytes bytes(64u, 128u), output(128u, 0xcdu);
    for (unsigned format : {20u,21u,22u,23u,24u,25u,26u,28u,31u,34u,50u,51u,60u,63u,64u,67u,81u}) {
        const PlugImageLayout image{2u, 2u, 1u, 0x8011u};
        for (auto size : {0u, 1u, 15u}) Check(!NativeBitmapSurface::Convert(F(format), 0u, image, bytes.data(), size, output.data(), output.size(), 16u), "truncated source accepted");
        Check(!NativeBitmapSurface::Convert(F(format), 0u, image, bytes.data(), bytes.size(), output.data(), 1u, 16u), "truncated surface accepted");
        Check(!NativeBitmapSurface::Convert(F(format), 0u, image, bytes.data(), bytes.size(), output.data(), output.size(), 1u), "short pitch accepted");
    }
    Check(!NativeBitmapSurface::Convert(F::Argb1555, 0u, {1u,1u,1u,0x800du}, bytes.data(), bytes.size(), output.data(), output.size(), 8u), "cross-pixel native read accepted");
    Check(!NativeBitmapSurface::Convert(F::Argb8, 0u, {UINT32_MAX,UINT32_MAX,1u,0x80d1u}, bytes.data(), SIZE_MAX, output.data(), SIZE_MAX, SIZE_MAX), "overflowing byte extent accepted");
    Check(NativeBitmapSurface::Select({1u,1u,1u,0x802du}, 0u, 0u, 32u, [](F) { return true; }) == F::Unknown, "compressed image accepted");
    Check(!NativeBitmapSurface::StaticUsage(5u) && !NativeBitmapSurface::StaticUsage(19u) && !NativeBitmapSurface::StaticUsage(26u), "height converter bypassed");
}
} // namespace

int main(int argc, char **argv) {
    try {
        Require(argc == 2, "expected native fixture");
        const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Require(display != EGL_NO_DISPLAY && eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3, EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Require(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "GL context");
        std::cout << "GL renderer: " << glGetString(GL_RENDERER) << '\n'; Setup();
        std::ifstream input(argv[1]); Require(bool(input), "fixture open"); std::string line;
        while (std::getline(input, line)) {
            Row row(line); std::string tag; row.stream >> tag;
            if (tag == "D") { std::string id, hex; row.stream >> id >> hex; blobs.emplace(id, Decode(hex)); continue; }
            record = tag + std::to_string(cases); ++cases;
            if (tag == "F") Selection(row); else if (tag == "S") Surface(row); else if (tag == "T" || tag == "J") Pipeline(row, tag == "J"); else Require(false, "fixture tag");
            std::string tail; Require(!(row.stream >> tail), "unused fixture tokens");
            Require(glGetError() == GL_NO_ERROR, "GL error");
        }
        Check(cases == 7056u, "fixture coverage"); Guards();
        glDeleteProgram(program); glDeleteTextures(1, &target); glDeleteVertexArrays(1, &vao); glDeleteFramebuffers(1, &framebuffer);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); eglDestroyContext(display, context); eglTerminate(display);
        std::cout << "Native bitmap upload: " << cases << " cases, " << cpuBytes << " CPU bytes, " << gpuChannels << " GPU channels, " << checks << " checks, " << failures << " mismatches\n";
        for (const auto &[field, count] : failedFields) std::cerr << field << ": " << count << '\n';
        return failures ? 1 : 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
