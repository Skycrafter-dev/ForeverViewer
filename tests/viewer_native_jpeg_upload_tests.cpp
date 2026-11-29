#include "app/viewer/native_gl_jpeg_image.h"
#include "fixtures/native_jpeg_upload_fixtures.h"
#include "native_projector_jpeg_fixtures.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
using namespace foreverviewer;

void Require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

template<std::size_t N>
std::vector<unsigned char> Bytes(const std::array<std::uint8_t, N> &image) {
    return {image.begin(), image.end()};
}

std::vector<unsigned char> Image(unsigned index) {
    using namespace projector_jpeg_fixtures;
    switch (index) {
    case 12u: return Bytes(Image12);
    case 13u: return Bytes(Image13);
    case 14u: return Bytes(Image14);
    case 15u: return Bytes(Image15);
    case 16u: return Bytes(Image16);
    default: return Bytes(Image17);
    }
}

void TestStorage() {
    std::size_t bytes = 0u;
    for (const auto &test : native_jpeg_upload_fixtures::Cases) {
        GLuint texture = 0u;
        Require(UploadNativeJpeg(Image(test.image), test.flags4c, test.flags50,
                                test.mipmapped, test.skip, &texture), "JPEG upload failed");
        GLint maximum = -1;
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &maximum);
        unsigned width = test.width, height = test.height;
        std::uint64_t hash = 14695981039346656037ull;
        for (GLint level = 0; level <= maximum; ++level) {
            GLint actualWidth = 0, actualHeight = 0, format = 0;
            glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_WIDTH, &actualWidth);
            glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_HEIGHT, &actualHeight);
            glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_INTERNAL_FORMAT, &format);
            Require(actualWidth == static_cast<GLint>(width) && actualHeight == static_cast<GLint>(height),
                    "JPEG mip dimensions or physical quality reduction differ");
            Require(format == GL_RGB8, "JPEG color storage changed");
            std::vector<std::uint8_t> pixels(width * height * 4u);
            glGetTexImage(GL_TEXTURE_2D, level, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            for (std::size_t pixel = 0u; pixel < pixels.size(); pixel += 4u) {
                Require(pixels[pixel + 3u] == 255u, "Native unused X byte became transparent alpha");
                for (unsigned c = 0u; c < 3u; ++c) hash = (hash ^ pixels[pixel + c]) * 1099511628211ull;
                bytes += 3u;
            }
            if (level == maximum) Require(!test.mipmapped || (width == 1u && height == 1u), "Incomplete JPEG mip chain");
            width = std::max(width / 2u, 1u); height = std::max(height / 2u, 1u);
        }
        Require(test.mipmapped || maximum == 0, "Single-level JPEG generated unwanted mips");
        Require(hash == test.hash, "JPEG RGB bytes differ from original D3DX and native CPU mips");
        glDeleteTextures(1, &texture);
    }
    std::cout << "Native JPEG GPU storage: " << std::size(native_jpeg_upload_fixtures::Cases)
              << " cases, " << bytes << " RGB bytes exact\n";
}

void TestGuards(const std::string &source) {
    GLuint texture = 0u;
    const auto image = Image(17u);
    Require(!UploadNativeJpeg({}, 0, 0, false, 0, &texture) && texture == 0u,
            "Invalid JPEG allocated a texture");
    Require(!UploadNativeJpeg(image, 0, 0, false, 0, nullptr), "Null JPEG output accepted");
    for (auto flags : {0x100005u, 0x100003u, 0x20100000u, 0x06100000u, 0x02100000u})
        Require(!UploadNativeJpeg(image, flags, 0, true, 0, &texture) && texture == 0u,
                "Unproved JPEG normal, render target, border, address or NPOT mirror accepted");
    Require(!UploadNativeJpeg(image, 0x100000u, 0x80000u, true, 0, &texture),
            "Unproved JPEG mip alpha fade accepted");
    Require(NativeJpegMipSkip(698, 431, 0x4000001, 3) == 2 &&
            NativeJpegMipSkip(698, 431, 0x4000000, 3) == 0 &&
            NativeJpegMipSkip(128, 32, 0xa000001, 3) == 1 &&
            NativeJpegMipSkip(32, 7, 0xa000001, 3) == 1 &&
            NativeJpegMipSkip(7, 32, 0xa000001, 3) == 3 &&
            NativeJpegMipSkip(16, 128, 0xa000001, 3) == 0 &&
            NativeJpegMipSkip(0, 128, 0xa000001, 3) == 0,
            "Native JPEG quality flags or asymmetric mip cap changed");
    const auto key = NativeJpegBitmapKey(0x100000, 0);
    Require(key != NativeJpegBitmapKey(0x14100000, 0) && key != NativeJpegBitmapKey(0x100000, 1),
            "JPEG bitmaps with different CPU mip inputs alias in cache");
    const auto first = source.find("uploaded = UploadNativeJpeg(");
    Require(first != std::string::npos &&
            source.find("uploaded = ReadFileBytes(path, &bytes) && UploadNativeJpeg(", first) != std::string::npos &&
            source.find("jpegImage ? NativeJpegBitmapKey(") != std::string::npos,
            "Installed, archived or bitmap-specific JPEG dispatch is missing");
}
} // namespace

int main(int argc, char **argv) {
    try {
        Require(argc == 2, "Expected renderer source");
        std::ifstream input(argv[1]);
        Require(static_cast<bool>(input), "Cannot read renderer source");
        const std::string source{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Require(display != EGL_NO_DISPLAY && eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API),
                "Cannot initialize headless EGL");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Require(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context),
                "Cannot create headless GL context");
        std::cout << "GL renderer: " << glGetString(GL_RENDERER) << '\n';
        TestGuards(source); TestStorage();
        Require(glGetError() == GL_NO_ERROR, "JPEG upload GL error");
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
