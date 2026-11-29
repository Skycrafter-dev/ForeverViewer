#include "app/viewer/native_gl_bink_image.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
using namespace foreverviewer;
void Require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

void CheckTexture(unsigned width, unsigned height, bool mipmapped, std::uint16_t value) {
    GLint maximum = -1;
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &maximum);
    for (GLint level = 0; level <= maximum; ++level) {
        GLint w = 0, h = 0, format = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_WIDTH, &w);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_HEIGHT, &h);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_INTERNAL_FORMAT, &format);
        Require(w == static_cast<GLint>(width) && h == static_cast<GLint>(height) && format == GL_RGB565,
                "Native video storage, mip dimensions or quality skip differs");
        std::vector<std::uint16_t> words(width * height);
        glGetTexImage(GL_TEXTURE_2D, level, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, words.data());
        for (const auto word : words) Require(word == value, "Stale or incorrectly converted video mip");
        std::vector<std::uint8_t> rgba(width * height * 4u);
        glGetTexImage(GL_TEXTURE_2D, level, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        for (std::size_t a = 3u; a < rgba.size(); a += 4u)
            Require(rgba[a] == 255u, "RGB565 video acquired transparency");
        if (level == maximum) Require(!mipmapped || (width == 1u && height == 1u), "Incomplete native video mip chain");
        width = std::max(width / 2u, 1u); height = std::max(height / 2u, 1u);
    }
    Require(mipmapped || maximum == 0, "Single-level video acquired mips");
}

void TestUploads() {
    GLuint texture = 0u;
    Require(!UploadNativeBinkFrame(0, 1, {}, false, &texture) &&
            !UploadNativeBinkFrame(1, 0, {}, false, &texture) &&
            !UploadNativeBinkFrame(1, 1, {}, false, &texture) &&
            !UploadNativeBinkFrame(1, 1, {0}, false, nullptr) && !texture,
            "Invalid video buffer allocated a texture");
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    for (unsigned width : {1u, 3u, 9u, 16u}) {
        for (unsigned height : {1u, 7u, 16u}) {
            for (bool mipmapped : {false, true}) {
                std::vector<std::uint16_t> pixels(width * height, 0xffffu);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
                Require(UploadNativeBinkFrame(width, height, pixels, mipmapped, &texture), "Native video upload failed");
                CheckTexture(width, height, mipmapped, 0xffffu);
                for (auto value : {0xf800u, 0x07e0u, 0x001fu, 0u}) {
                    std::fill(pixels.begin(), pixels.end(), value);
                    WriteNativeBinkFrame(width, height, pixels.data(), mipmapped, false);
                    CheckTexture(width, height, mipmapped, value);
                }
                for (std::size_t i = 0; i < pixels.size(); ++i) pixels[i] = static_cast<std::uint16_t>(i * 3217u);
                WriteNativeBinkFrame(width, height, pixels.data(), mipmapped, false);
                std::vector<std::uint16_t> words(pixels.size());
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, words.data());
                Require(words == pixels, "Packed native video words or odd-width rows changed");
                GLint alignment = 0;
                glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
                Require(alignment == 8, "Video upload changed unpack alignment");
                glDeleteTextures(1, &texture);
            }
        }
    }
}

void TestProduction(const std::string &source) {
    Require(source.find("const bool directVideo = !normalFromHeight && extension == \".bik\" &&") != std::string::npos &&
            source.find("bitmap.replacementImage->archiveEntry.empty());\n            if (directVideo)") != std::string::npos &&
            source.find("UploadNativeBinkFrame(texture.video->Width(), texture.video->Height(),") != std::string::npos &&
            source.find("texture.nativeBlendFromOpacityEligible = false;", source.find("if (directVideo)")) != std::string::npos,
            "Installed or replacement native Bink upload dispatch changed");
    Require(source.find("if (texture.nativeVideoRgb565)") != std::string::npos &&
            source.find("pixels->data(), texture.videoMipmapped, false);") != std::string::npos,
            "Bink update lost packed storage or native automatic mips");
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
        TestProduction(source); TestUploads();
        Require(glGetError() == GL_NO_ERROR, "Native video upload GL error");
        std::cout << "Native Bink GPU: 24 storage layouts, 96 mip updates, signed packed words and alignment verified\n";
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
