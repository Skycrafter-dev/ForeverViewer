#include "app/viewer/native_gl_texture_post.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <fstream>
#include <iostream>

namespace {
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
std::vector<unsigned char> Read(const char *path) {
    std::ifstream input(path, std::ios::binary); Check(bool(input), "missing native postprocess image");
    std::vector<unsigned char> data{std::istreambuf_iterator<char>(input), {}};
    Check(data.size() == 256u * 256u * 4u, "native postprocess image extent"); return data;
}
}

int main(int argc, char **argv) {
    if (argc != 5 && argc != 6) return 2;
    const bool requireNativePixels = argc == 6 && std::string(argv[5]) == "--exact-native";
    if (argc == 6 && !requireNativePixels) return 2;
    try {
        using namespace foreverviewer;
        const std::array<std::vector<unsigned char>, 4> expected{{Read(argv[1]), Read(argv[2]), Read(argv[3]), Read(argv[4])}};
        const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5,
                EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "EGL context");
        GLuint texture = 0, independent = 0, array = 0, buffer = 0, framebuffers[2]{}, samplers[2]{};
        glGenTextures(1, &texture); glGenTextures(1, &independent);
        glGenVertexArrays(1, &array); glGenBuffers(1, &buffer); glGenFramebuffers(2, framebuffers); glGenSamplers(2, samplers);
        {
            NativeGlTexturePost post;
            for (unsigned repetition = 0; repetition < 2; ++repetition) for (unsigned kind = 0; kind < 5; ++kind) {
                const auto &input = expected[kind == 4 ? 2 : 0];
                glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, texture);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 256, 0, GL_BGRA, GL_UNSIGNED_BYTE, input.data());
                glBindSampler(0, samplers[0]); glActiveTexture(GL_TEXTURE3); glBindTexture(GL_TEXTURE_2D, independent); glBindSampler(3, samplers[1]);
                glBindVertexArray(array); glBindBuffer(GL_ARRAY_BUFFER, buffer);
                glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffers[0]); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[1]);
                glClipControl(GL_UPPER_LEFT, GL_NEGATIVE_ONE_TO_ONE); glViewportIndexedf(0, 1.25f, 3.5f, 15, 19);
                glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_FALSE); glDepthMask(GL_TRUE);
                glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
                glBlendEquationSeparate(GL_FUNC_REVERSE_SUBTRACT, GL_FUNC_SUBTRACT);
                constexpr std::array<GLenum, 16> capabilities{{GL_DEPTH_TEST, GL_STENCIL_TEST, GL_CULL_FACE, GL_BLEND,
                        GL_SCISSOR_TEST, GL_DITHER, GL_FRAMEBUFFER_SRGB, GL_RASTERIZER_DISCARD,
                        GL_CLIP_DISTANCE0, GL_CLIP_DISTANCE1, GL_CLIP_DISTANCE2, GL_CLIP_DISTANCE3, GL_CLIP_DISTANCE4, GL_CLIP_DISTANCE5,
                        GL_CLIP_DISTANCE6, GL_CLIP_DISTANCE7}};
                for (auto cap : capabilities) if (repetition == 0) glEnable(cap); else glDisable(cap);
                glColorMaski(1, GL_FALSE, GL_TRUE, GL_FALSE, GL_TRUE);
                glBlendFuncSeparatei(1, GL_ONE_MINUS_DST_COLOR, GL_DST_ALPHA, GL_ONE, GL_ZERO);
                glBlendEquationSeparatei(1, GL_MAX, GL_MIN);
                glEnablei(GL_BLEND, 1); glEnablei(GL_SCISSOR_TEST, 1);
                glViewportIndexedf(1, 3.25f, 5.5f, 17, 23);
                glScissor(0, 0, 0, 0);
                const unsigned gutter = kind < 3 ? kind : kind == 3 ? 2 : 0;
                post.Apply(texture, 256, 256, {kind >= 3 ? 31u << 14u : 0u, gutter | (8u << 11u)}, true);
                for (auto cap : capabilities) Check(bool(glIsEnabled(cap)) == (repetition == 0), "postprocess capability restoration");
                GLint value = 0;
                const auto state = [&](GLenum name, GLint expectedValue) {
                    glGetIntegerv(name, &value); Check(value == expectedValue, "postprocess integer state restoration");
                };
                state(GL_ACTIVE_TEXTURE, GL_TEXTURE3); state(GL_TEXTURE_BINDING_2D, independent);
                state(GL_VERTEX_ARRAY_BINDING, array); state(GL_ARRAY_BUFFER_BINDING, buffer);
                state(GL_READ_FRAMEBUFFER_BINDING, framebuffers[0]); state(GL_DRAW_FRAMEBUFFER_BINDING, framebuffers[1]);
                state(GL_CLIP_ORIGIN, GL_UPPER_LEFT); state(GL_CLIP_DEPTH_MODE, GL_NEGATIVE_ONE_TO_ONE);
                state(GL_BLEND_SRC_RGB, GL_SRC_ALPHA); state(GL_BLEND_DST_RGB, GL_ONE_MINUS_SRC_ALPHA);
                state(GL_BLEND_SRC_ALPHA, GL_ZERO); state(GL_BLEND_DST_ALPHA, GL_ONE);
                state(GL_BLEND_EQUATION_RGB, GL_FUNC_REVERSE_SUBTRACT); state(GL_BLEND_EQUATION_ALPHA, GL_FUNC_SUBTRACT);
                std::array<float, 4> viewport{}; glGetFloatv(GL_VIEWPORT, viewport.data());
                Check(viewport == std::array<float, 4>{1.25f, 3.5f, 15, 19}, "postprocess viewport restoration");
                std::array<GLboolean, 4> mask{}; glGetBooleanv(GL_COLOR_WRITEMASK, mask.data());
                Check(mask == std::array<GLboolean, 4>{GL_TRUE, GL_FALSE, GL_TRUE, GL_FALSE}, "postprocess color mask restoration");
                glGetBooleani_v(GL_COLOR_WRITEMASK, 1, mask.data());
                Check(mask == std::array<GLboolean, 4>{GL_FALSE, GL_TRUE, GL_FALSE, GL_TRUE}, "other target color mask unchanged");
                Check(glIsEnabledi(GL_BLEND, 1) && glIsEnabledi(GL_SCISSOR_TEST, 1), "other indexed capabilities unchanged");
                constexpr std::array<GLenum, 6> names{{GL_BLEND_SRC_RGB, GL_BLEND_DST_RGB, GL_BLEND_SRC_ALPHA,
                        GL_BLEND_DST_ALPHA, GL_BLEND_EQUATION_RGB, GL_BLEND_EQUATION_ALPHA}};
                constexpr std::array<GLint, 6> wanted{{GL_ONE_MINUS_DST_COLOR, GL_DST_ALPHA, GL_ONE, GL_ZERO, GL_MAX, GL_MIN}};
                for (unsigned index = 0; index < names.size(); ++index) {
                    glGetIntegeri_v(names[index], 1, &value); Check(value == wanted[index], "other target blend unchanged");
                }
                glGetFloati_v(GL_VIEWPORT, 1, viewport.data());
                Check(viewport == std::array<float, 4>{3.25f, 5.5f, 17, 23}, "other viewport unchanged");
                GLboolean depthMask = GL_FALSE; glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask); Check(depthMask, "postprocess depth mask restoration");
                glGetIntegeri_v(GL_SAMPLER_BINDING, 0, &value); Check(GLuint(value) == samplers[0], "unit-zero sampler restoration");
                glGetIntegeri_v(GL_SAMPLER_BINDING, 3, &value); Check(GLuint(value) == samplers[1], "other sampler unchanged");
                glActiveTexture(GL_TEXTURE0); state(GL_TEXTURE_BINDING_2D, texture);
                std::vector<unsigned char> pixels(input.size()); glGetTexImage(GL_TEXTURE_2D, 0, GL_BGRA, GL_UNSIGNED_BYTE, pixels.data());
                const unsigned expectedIndex = std::min(kind, 3u);
                // Linear texture filtering is implementation-dependent. The
                // exact native RGBA8 oracle is qualified separately on the
                // captured GPU; portable tests retain exact gutter, channel
                // preservation and state/lifecycle checks, not a fitted error
                // tolerance for another driver's sampler.
                if ((kind < 3 || requireNativePixels) && pixels != expected[expectedIndex]) {
                    unsigned differences = 0, maximum = 0;
                    for (std::size_t i = 0; i < pixels.size(); ++i) {
                        const unsigned delta = static_cast<unsigned>(std::abs(int(pixels[i]) - int(expected[expectedIndex][i])));
                        differences += delta != 0u; maximum = std::max(maximum, delta);
                    }
                    std::cerr << "postprocess case " << kind << ": " << differences << " differing bytes, maximum " << maximum << '\n';
                    throw std::runtime_error("native water postprocess pixels");
                }
                if (kind >= 3) {
                    bool alphaChanged = false;
                    for (std::size_t i = 0; i < pixels.size(); ++i) {
                        if (i % 4u != 3u) Check(pixels[i] == expected[2][i], "alpha-only blur must retain gutter RGB");
                        else alphaChanged |= pixels[i] != expected[2][i];
                    }
                    Check(alphaChanged, "native blur must update alpha");
                }
                Check(glGetError() == GL_NO_ERROR, "postprocess GL error");
            }
        }
        glDeleteTextures(1, &texture); glDeleteTextures(1, &independent); glDeleteBuffers(1, &buffer);
        glDeleteVertexArrays(1, &array); glDeleteFramebuffers(2, framebuffers); glDeleteSamplers(2, samplers);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        std::cout << (requireNativePixels ? "10 exact native image chains" : "6 exact gutter images and 4 alpha-only blur chains")
                  << "; cached targets and GL state restored\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
