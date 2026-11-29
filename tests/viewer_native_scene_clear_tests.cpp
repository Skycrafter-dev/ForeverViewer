#include "app/viewer/native_gl_scene_target.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace foreverviewer;
void Check(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}
constexpr int Width = 8, Height = 6;

struct Clear {
    std::uint32_t flags, color;
};
std::vector<Clear> ReadFixture(const char *path) {
    std::ifstream file(path);
    Check(bool(file), "Native clear fixture missing");
    std::vector<Clear> result;
    std::string line;
    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream row(line);
        std::array<std::uint32_t, 9> values{};
        for (auto &value : values) Check(bool(row >> std::hex >> value), "Truncated native clear fixture");
        row >> std::ws;
        Check(row.eof(), "Trailing native clear words");
        Check(values[2] == (values[0] != 0u) && values[3] == 0u && values[4] == 0u,
                "Native clear call count/rectangles differ");
        if (values[2]) Check(values[5] == values[0] && values[6] == values[1] &&
                values[7] == 0x3f800000u && values[8] == 0u, "Native clear payload differs");
        result.push_back({values[0], values[1]});
    }
    Check(result.size() == 128u, "Incomplete native clear fixture");
    return result;
}

void ProductionBindings() {
    std::ifstream file(FOREVERVIEWER_RENDERER_SOURCE);
    const std::string source{std::istreambuf_iterator<char>(file), {}};
    const auto start = source.find("    const auto drawWaterCapture =");
    const auto end = source.find("    if (!water.empty()", start);
    Check(start != std::string::npos && end != std::string::npos, "Water capture not found");
    const auto water = source.substr(start, end - start);
    Check(water.find("planarClear ? planarClear->clearMask : 3u, clearColor);") != std::string::npos &&
            water.find("if (!environmentCapture && capture.bitmap != nullptr)") != std::string::npos &&
            water.find("PreparePlanarClear(context, reflection)") != std::string::npos &&
            water.find("context.imageSampleU = waterFogDayTime_;") != std::string::npos &&
            water.find("context.renderQuality = PlugRenderQuality_High;") != std::string::npos &&
            water.find("packedFogColor = savedFogColor;") != std::string::npos &&
            water.find("nativeWorldFogEnabled = savedWorldFogEnabled;") != std::string::npos &&
            water.find("ClearNativeSceneBuffers(waterCaptureWidth, waterCaptureHeight, 2u);") != std::string::npos &&
            water.find("glClear(") == std::string::npos, "Production water clear bypasses native semantics");
}

struct Region {
    std::array<GLint, 4> viewport, scissor, expected;
    bool scissorEnabled;
};
// Top-down coordinates from complete pinned DXVK Clear executions in the
// target-stack corpus. The renderer's GL inputs and readback are bottom-up.
constexpr std::array<Region, 6> Regions{{
    {{0,0,8,6}, {2,1,3,2}, {0,0,8,6}, false},
    {{0,0,8,6}, {2,1,3,2}, {2,1,3,2}, true},
    {{1,1,4,3}, {2,2,3,3}, {2,2,3,3}, true},
    {{1,1,4,3}, {0,0,0,0}, {1,1,4,3}, true},
    {{1,1,4,3}, {6,0,2,6}, {6,1,2,3}, true},
    {{0,0,8,6}, {8,6,0,0}, {0,0,0,0}, true}}};

void Poison(bool stencil) {
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_FRAMEBUFFER_SRGB);
    glDisable(GL_DITHER);
    glDisable(GL_RASTERIZER_DISCARD);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glStencilMask(~0u);
    constexpr std::array<GLfloat, 4> color{0,0,0,1};
    glClearBufferfv(GL_COLOR, 0, color.data());
    if (stencil) glClearBufferfi(GL_DEPTH_STENCIL, 0, 0.25f, 173);
    else {
        constexpr GLfloat depth = 0.25f;
        glClearBufferfv(GL_DEPTH, 0, &depth);
    }
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    try {
        const auto fixture = ReadFixture(argv[1]);
        ProductionBindings();
        const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context),
                "GL initialization failed");
        GLuint framebuffer = 0;
        std::array<GLuint, 2> textures{};
        glGenFramebuffers(1, &framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glGenTextures(textures.size(), textures.data());
        glBindTexture(GL_TEXTURE_2D, textures[0]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[0], 0);
        unsigned cases = 0, pixels = 0;
        for (const auto colorFormat : {GL_RGBA8, GL_SRGB8_ALPHA8}) for (const bool stencil : {false, true}) {
            glBindTexture(GL_TEXTURE_2D, textures[0]);
            glTexImage2D(GL_TEXTURE_2D, 0, colorFormat, Width, Height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
            glBindTexture(GL_TEXTURE_2D, textures[1]);
            if (stencil) AllocateNativeSceneDepthTexture(Width, Height);
            else glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, Width, Height, 0,
                    GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
            glFramebufferTexture2D(GL_FRAMEBUFFER, stencil ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT,
                    GL_TEXTURE_2D, textures[1], 0);
            Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Clear FBO incomplete");
            for (const auto &clear : fixture) {
                for (unsigned state = 0; state < 32; ++state) for (const auto &region : Regions) {
                    Poison(stencil);
                    std::array<GLuint, Width * Height> before{}, rgba{}, depth{};
                    glReadPixels(0, 0, Width, Height, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, before.data());
                    const std::array<GLboolean, 4> mask{bool(state&1),bool(state&2),bool(state&4),bool(state&8)};
                    glColorMask(mask[0],mask[1],mask[2],mask[3]);
                    glDepthMask((state & 16u) != 0u);
                    glStencilMaskSeparate(GL_FRONT, state * 7u);
                    glStencilMaskSeparate(GL_BACK, state * 5u);
                    if (state & 1u) glEnable(GL_FRAMEBUFFER_SRGB);
                    if (state & 2u) glEnable(GL_DITHER);
                    if (state & 4u) glEnable(GL_RASTERIZER_DISCARD);
                    const auto &v = region.viewport, &s = region.scissor;
                    glViewport(v[0], Height-v[1]-v[3], v[2], v[3]);
                    glScissor(s[0], Height-s[1]-s[3], s[2], s[3]);
                    if (region.scissorEnabled) glEnable(GL_SCISSOR_TEST);
                    constexpr std::array<GLfloat, 4> clearColor{0.25f,0.5f,0.75f,1.0f};
                    glClearColor(clearColor[0],clearColor[1],clearColor[2],clearColor[3]);
                    glClearDepth(0.125);
                    glClearStencil(92);
                    ClearNativeSceneBuffers(Width, Height, clear.flags, clear.color);
                    std::array<GLboolean, 4> actualMask{};
                    GLboolean actualDepth = 0;
                    std::array<GLint, 4> actualScissor{}, actualViewport{};
                    GLint front = 0, back = 0, draw = 0;
                    std::array<GLfloat, 4> actualClearColor{};
                    GLdouble actualClearDepth = 0.0;
                    GLint actualClearStencil = 0;
                    glGetBooleanv(GL_COLOR_WRITEMASK, actualMask.data());
                    glGetBooleanv(GL_DEPTH_WRITEMASK, &actualDepth);
                    glGetIntegerv(GL_STENCIL_WRITEMASK, &front);
                    glGetIntegerv(GL_STENCIL_BACK_WRITEMASK, &back);
                    glGetIntegerv(GL_SCISSOR_BOX, actualScissor.data());
                    glGetIntegerv(GL_VIEWPORT, actualViewport.data());
                    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
                    glGetFloatv(GL_COLOR_CLEAR_VALUE, actualClearColor.data());
                    glGetDoublev(GL_DEPTH_CLEAR_VALUE, &actualClearDepth);
                    glGetIntegerv(GL_STENCIL_CLEAR_VALUE, &actualClearStencil);
                    Check(actualClearColor == clearColor && actualClearDepth == 0.125 && actualClearStencil == 92,
                            "Native clear changed cached GL clear values");
                    Check(actualMask == mask && bool(actualDepth) == bool(state&16) &&
                            front == GLint(state*7u) && back == GLint(state*5u) && draw == GLint(framebuffer) &&
                            bool(glIsEnabled(GL_SCISSOR_TEST)) == region.scissorEnabled &&
                            actualScissor == std::array<GLint,4>{s[0],Height-s[1]-s[3],s[2],s[3]} &&
                            actualViewport == std::array<GLint,4>{v[0],Height-v[1]-v[3],v[2],v[3]},
                            "Clear changed viewport/scissor/write state");
                    Check(bool(glIsEnabled(GL_FRAMEBUFFER_SRGB)) == bool(state&1) &&
                            bool(glIsEnabled(GL_DITHER)) == bool(state&2) &&
                            bool(glIsEnabled(GL_RASTERIZER_DISCARD)) == bool(state&4), "Clear changed encoding/raster state");
                    glReadPixels(0,0,Width,Height,GL_RGBA,GL_UNSIGNED_BYTE,rgba.data());
                    glReadPixels(0,0,Width,Height,GL_DEPTH_COMPONENT,GL_UNSIGNED_INT,depth.data());
                    std::array<GLubyte, Width * Height> stencilValues{};
                    if (stencil) glReadPixels(0,0,Width,Height,GL_STENCIL_INDEX,GL_UNSIGNED_BYTE,stencilValues.data());
                    const auto &r = region.expected;
                    for (int y=0;y<Height;++y) for (int x=0;x<Width;++x) {
                        const bool hit = x>=r[0] && x<r[0]+r[2] && Height-1-y>=r[1] && Height-1-y<r[1]+r[3];
                        const unsigned i = y*Width+x;
                        const auto color = (clear.color & 0xff00ff00u) | ((clear.color & 255u)<<16u) | ((clear.color>>16u)&255u);
                        Check(rgba[i] == (hit && (clear.flags&1u) ? color : 0xff000000u), "Native color clear differs");
                        Check(depth[i] == (hit && (clear.flags&2u) ? ~0u : before[i]), "Native depth clear differs");
                        if (stencil) Check(stencilValues[i] == (hit && (clear.flags&4u) ? 0u : 173u), "Native stencil clear differs");
                        ++pixels;
                    }
                    Check(glGetError() == GL_NO_ERROR, "Native scene clear GL error");
                    ++cases;
                }
            }
        }
        glDeleteTextures(textures.size(), textures.data());
        glDeleteFramebuffers(1, &framebuffer);
        eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
        eglDestroyContext(display,context);
        eglTerminate(display);
        std::cout << cases << " native scene/water clears; " << pixels << " exact pixels; state preserved.\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
