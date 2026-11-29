#include "app/viewer/native_gl_render_target_stack.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace foreverviewer;
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
GLuint Texture(GLint internal, GLenum format, GLenum type, int width, int height) {
    GLuint texture = 0;
    glGenTextures(1, &texture); glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, internal, width, height, 0, format, type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return texture;
}
std::vector<std::uint32_t> Read(int width, int height, GLenum format, GLenum type) {
    std::vector<std::uint32_t> result(static_cast<std::size_t>(width * height));
    glReadPixels(0, 0, width, height, format, type, result.data());
    return result;
}
void FullClear(float depth, GLint stencil, const std::array<float, 4> &color) {
    glDisable(GL_FRAMEBUFFER_SRGB); glDisable(GL_DITHER); glDisable(GL_RASTERIZER_DISCARD);
    glDisable(GL_SCISSOR_TEST); glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE); glStencilMask(~0u);
    glClearBufferfv(GL_COLOR, 0, color.data());
    glClearBufferfi(GL_DEPTH_STENCIL, 0, depth, stencil);
}

unsigned Verify(GLint depthStorage, GLenum depthTransfer) {
    constexpr int width = 8, height = 6;
    const std::array<float, 4> poison{26.0f / 255.0f, 51.0f / 255.0f, 77.0f / 255.0f, 1.0f};
    std::array<GLuint, 8> textures{
        Texture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, width, height),
        Texture(depthStorage, GL_DEPTH_STENCIL, depthTransfer, width, height),
        Texture(GL_R32F, GL_RED, GL_FLOAT, width, height),
        Texture(GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, width, height),
        Texture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, width, height),
        Texture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, width + 3, height + 2),
        Texture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, width - 2, height - 1),
        Texture(GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, width, height)};
    GLuint root = 0; glGenFramebuffers(1, &root); glBindFramebuffer(GL_FRAMEBUFFER, root);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[0], 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, textures[1], 0);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Root target incomplete");
    unsigned cases = 0;
    GLuint pooledTexture = 0;
    {
        NativeGlRenderTargetStack targets({{75, depthStorage, GL_DEPTH_STENCIL, depthTransfer, GL_DEPTH_STENCIL_ATTACHMENT}});
        const auto color = targets.RegisterSurface(textures[0], 21, 4, GL_COLOR_ATTACHMENT0);
        const auto depth = targets.RegisterSurface(textures[1], 75, 4, GL_DEPTH_STENCIL_ATTACHMENT);
        const auto linear = targets.RegisterSurface(textures[2], 114, 4, GL_COLOR_ATTACHMENT0);
        const auto normal = targets.RegisterSurface(textures[3], 35, 4, GL_COLOR_ATTACHMENT0);
        const auto mask = targets.RegisterSurface(textures[4], 21, 4, GL_COLOR_ATTACHMENT0);
        const auto large = targets.RegisterSurface(textures[5], 21, 4, GL_COLOR_ATTACHMENT0);
        const auto small = targets.RegisterSurface(textures[6], 21, 4, GL_COLOR_ATTACHMENT0);
        const auto srgb = targets.RegisterSurface(textures[7], 21, 4, GL_COLOR_ATTACHMENT0);
        bool rejected = false;
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
        try { targets.Seed(color, depth, root); } catch (const std::invalid_argument &) { rejected = true; }
        Check(rejected, "Mismatched stencil attachment accepted");
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_TEXTURE_2D, textures[1], 0);
        rejected = false;
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, textures[4], 0);
        try { targets.Seed(color, depth, root); } catch (const std::invalid_argument &) { rejected = true; }
        Check(rejected, "Extra color attachment accepted by single-color backend");
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, 0, 0);
        targets.Seed(color, depth, root);
        rejected = false;
        try { targets.Seed(color, depth, root); } catch (const std::logic_error &) { rejected = true; }
        Check(rejected, "Duplicate root adoption accepted");
        FullClear(0.75f, 37, poison);
        const auto newDepth = Read(width, height, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8)[0] & 0xffffff00u;
        FullClear(0.25f, 173, poison);
        const auto oldDepth = Read(width, height, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8)[0] & 0xffffff00u;
        for (unsigned flags = 0; flags < 8; ++flags) for (unsigned state = 0; state < 64; ++state) {
            FullClear(0.25f, 173, poison);
            const std::array<GLboolean, 4> colorMask{bool(state & 1), bool(state & 2), bool(state & 4), bool(state & 8)};
            const GLboolean depthMask = (state & 16u) != 0;
            const GLuint front = state * 13u & 255u, back = state * 29u & 255u;
            glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]); glDepthMask(depthMask);
            glStencilMaskSeparate(GL_FRONT, front); glStencilMaskSeparate(GL_BACK, back);
            glScissor(2, 1, 3, 2); if (state & 32u) glEnable(GL_SCISSOR_TEST);
            if (state & 1u) glEnable(GL_FRAMEBUFFER_SRGB);
            if (state & 2u) glEnable(GL_DITHER);
            if (state & 4u) glEnable(GL_RASTERIZER_DISCARD);
            Check(targets.Clear(flags, 0x6680ff00u, 0.75f, 37), "Valid clear rejected");
            std::array<GLboolean, 4> actualMask{}; GLboolean actualDepth = GL_FALSE;
            GLint actualFront = 0, actualBack = 0; std::array<GLint, 4> box{};
            glGetBooleanv(GL_COLOR_WRITEMASK, actualMask.data()); glGetBooleanv(GL_DEPTH_WRITEMASK, &actualDepth);
            glGetIntegerv(GL_STENCIL_WRITEMASK, &actualFront); glGetIntegerv(GL_STENCIL_BACK_WRITEMASK, &actualBack);
            glGetIntegerv(GL_SCISSOR_BOX, box.data());
            Check(actualMask == colorMask && actualDepth == depthMask && static_cast<GLuint>(actualFront) == front &&
                static_cast<GLuint>(actualBack) == back && bool(glIsEnabled(GL_SCISSOR_TEST)) == bool(state & 32u) &&
                box == std::array<GLint, 4>{2,1,3,2}, "Clear changed draw state");
            Check(bool(glIsEnabled(GL_FRAMEBUFFER_SRGB)) == bool(state & 1u) &&
                bool(glIsEnabled(GL_DITHER)) == bool(state & 2u) &&
                bool(glIsEnabled(GL_RASTERIZER_DISCARD)) == bool(state & 4u), "Clear changed GL-only draw state");
            const auto rgba = Read(width, height, GL_RGBA, GL_UNSIGNED_BYTE);
            const auto ds = Read(width, height, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8);
            for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
                const bool hit = !(state & 32u) || (x >= 2 && x < 5 && y >= 1 && y < 3);
                const auto pixel = static_cast<std::size_t>(y * width + x);
                const auto wantedDepth = hit && (flags & 2u) ? newDepth : oldDepth;
                const auto wantedStencil = hit && (flags & 4u) ? 37u : 173u;
                Check(rgba[pixel] == (hit && (flags & 1u) ? 0x6600ff80u : 0xff4d331au), "Color clear flags/region differ");
                Check(ds[pixel] == (wantedDepth | wantedStencil), "Depth/stencil clear flags/region differ");
            }
            ++cases;
        }
        Check(!targets.FindDepthSurface(0, height, 75, 0) &&
            !targets.FindDepthSurface(~0u, height, 75, 0) && !targets.FindDepthSurface(width, height, 75, 1) &&
            !targets.FindDepthSurface(width, height, 80, 0), "Invalid depth pool request accepted");

        struct RegionFixture {
            NativeRenderTargetViewport viewport;
            std::array<GLint, 4> scissor, expected;
            bool enabled;
        };
        // Complete pinned DXVK Clear executions, not geometric intersection.
        const std::array<RegionFixture, 5> regions{{
            {{1,1,4,3,0,1}, {0,0,8,6}, {1,1,4,3}, false},
            {{1,1,4,3,0,1}, {2,2,3,3}, {2,2,3,3}, true},
            {{1,1,4,3,0,1}, {0,0,0,0}, {1,1,4,3}, true},
            {{1,1,4,3,0,1}, {6,0,2,6}, {6,1,2,3}, true},
            {{0,0,8,6,0,1}, {8,6,0,0}, {0,0,0,0}, true}}};
        for (const auto &fixture : regions) {
            FullClear(0.25f, 173, poison);
            targets.SetView({false, fixture.viewport});
            const auto &s = fixture.scissor;
            glScissor(s[0], s[1], s[2], s[3]); if (fixture.enabled) glEnable(GL_SCISSOR_TEST);
            Check(targets.Clear(7, 0x6680ff00u, 0.75f, 37), "Prepared viewport clear failed");
            const auto rgba = Read(width, height, GL_RGBA, GL_UNSIGNED_BYTE);
            const auto ds = Read(width, height, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8);
            const auto &r = fixture.expected;
            for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
                const bool hit = x >= r[0] && x < r[0] + r[2] && y >= r[1] && y < r[1] + r[3];
                const auto pixel = static_cast<std::size_t>(y * width + x);
                Check(rgba[pixel] == (hit ? 0x6600ff80u : 0xff4d331au) &&
                    ds[pixel] == (hit ? (newDepth | 37u) : (oldDepth | 173u)), "Pinned clear-region fixture differs");
            }
            ++cases;
        }
        targets.SetView({});

        FullClear(0.25f, 173, poison);
        const auto originalDepth = Read(width, height, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8);
        const auto originalColor = Read(width, height, GL_RGBA, GL_UNSIGNED_BYTE);
        Check(targets.Push(), "Target push failed");
        std::uint32_t flags = 1;
        glEnable(GL_SCISSOR_TEST); glScissor(1, 1, 0, 0);
        Check(targets.Set(linear, true, &flags) && flags == 1, "Shared depth was incorrectly invalidated");
        std::array<GLint, 4> scissor{}; glGetIntegerv(GL_SCISSOR_BOX, scissor.data());
        Check(glIsEnabled(GL_SCISSOR_TEST) && scissor == std::array<GLint, 4>{0,0,width,height}, "RT0 scissor reset differs");
        Check(targets.Clear(flags, 0xffffffffu), "Linear clear failed");
        for (const auto value : Read(width, height, GL_RED, GL_FLOAT)) Check(value == 0x3f800000u, "Native R32F clear differs");
        Check(Read(width, height, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8) == originalDepth, "Linear pass lost shared depth");
        Check(targets.Set(normal, true, &flags) && flags == 1 && targets.Clear(flags, 0x007f7f00u), "Normal clear failed");
        // Uniform initial normal target in the retained original RACE capture.
        for (const auto value : Read(width, height, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV))
            Check(value == 0x0007f5fdu, "Native packed normal clear differs");
        Check(Read(width, height, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8) == originalDepth, "Normal pass lost shared depth");
        Check(targets.Set(mask, true, &flags) && flags == 1 && targets.Clear(flags, 0xffffffffu), "Mask clear failed");
        for (const auto value : Read(width, height, GL_RGBA, GL_UNSIGNED_BYTE)) Check(value == 0xffffffffu, "Native mask clear differs");
        targets.Pop();
        Check(targets.Clear(flags & ~1u, 0) && Read(width, height, GL_RGBA, GL_UNSIGNED_BYTE) == originalColor,
            "Post-pop clear damaged scene color");
        Check(Read(width, height, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8) == originalDepth, "Unnecessary post-pop depth clear");

        std::uint32_t pooledDepth = 0;
        for (unsigned repeat = 0; repeat < 3; ++repeat) {
            Check(targets.Push(), "Resize push failed"); flags = 1;
            Check(targets.Set(large, true, &flags) && flags == 7, "Replacement depth feedback differs");
            const auto selected = targets.State().targets.back().depthStencil;
            Check(selected != depth && (!pooledDepth || pooledDepth == selected), "Depth pool identity differs");
            pooledDepth = selected;
            pooledTexture = targets.Texture(selected);
            Check(targets.Clear(flags, 0xffffffffu), "Replacement depth clear failed");
            for (const auto value : Read(width + 3, height + 2, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8))
                Check(value == 0xffffff00u, "Replacement depth/stencil not cleared");
            targets.Pop();
            Check(targets.Clear(flags & ~1u, 0), "Restored target clear failed");
            for (const auto value : Read(width, height, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8))
                Check(value == 0xffffff00u, "Restored depth/stencil feedback lost");
            Check(Read(width, height, GL_RGBA, GL_UNSIGNED_BYTE) == originalColor, "Resize cleanup changed scene color");
        }

        Check(targets.Push(), "Detached push failed"); flags = 1;
        Check(targets.Set(mask, false, &flags) && flags == 7 && targets.State().stencilBits == 8,
            "Detached depth did not retain native stencil history");
        Check(!targets.Clear(flags, 0), "D3D invalid clear without depth was accepted");
        for (const auto value : Read(width, height, GL_RGBA, GL_UNSIGNED_BYTE)) Check(value == 0xffffffffu, "Rejected clear wrote color");
        glScissor(1, 1, 2, 2);
        flags = 1;
        Check(targets.Set(mask, false, &flags), "Identity target set failed");
        glGetIntegerv(GL_SCISSOR_BOX, scissor.data());
        Check(scissor == std::array<GLint, 4>{1,1,2,2}, "Identity fast path reset scissor");
        targets.Pop();

        FullClear(0.25f, 173, poison);
        Check(targets.Push(), "Small push failed"); flags = 1;
        Check(targets.Set(small, true, &flags) && flags == 1, "Smaller target lost base depth");
        Check(targets.Clear(6, 0), "Smaller viewport depth clear failed"); targets.Pop();
        const auto partial = Read(width, height, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8);
        for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x)
            Check(partial[static_cast<std::size_t>(y * width + x)] ==
                (x < width - 2 && y < height - 1 ? 0xffffff00u : (oldDepth | 173u)), "Shared depth extent/row origin differs");

        FullClear(0.25f, 173, poison);
        Check(targets.Push() && targets.Set(small, true), "Small target lenient clear failed");
        Check(targets.Clear(6, 0, 1.0f, 0, true), "Lenient shared-depth clear failed");
        targets.Pop();
        for (const auto value : Read(width, height, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8))
            Check(value == 0xffffff00u, "Color attachment truncated independent depth clear");

        Check(targets.Push() && targets.Set(srgb, true), "sRGB-view target failed");
        glEnable(GL_FRAMEBUFFER_SRGB); glEnable(GL_DITHER); glEnable(GL_RASTERIZER_DISCARD);
        Check(targets.Clear(1, 0x664d331au), "Encoded color clear failed");
        for (const auto value : Read(width, height, GL_RGBA, GL_UNSIGNED_BYTE))
            Check(value == 0x661a334du, "Draw encoding/discard changed native clear payload");
        Check(glIsEnabled(GL_FRAMEBUFFER_SRGB) && glIsEnabled(GL_DITHER) && glIsEnabled(GL_RASTERIZER_DISCARD),
            "Encoded clear did not restore draw state");
        glDisable(GL_FRAMEBUFFER_SRGB); glDisable(GL_DITHER); glDisable(GL_RASTERIZER_DISCARD);
        targets.Pop();
        GLint bound = 0; glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &bound);
        Check(static_cast<GLuint>(bound) == root && glGetError() == GL_NO_ERROR, "Root restoration or GL error");
    }
    Check(glIsFramebuffer(root) && !glIsTexture(pooledTexture), "Target pool/adopted framebuffer ownership differs");
    for (const auto texture : textures) Check(glIsTexture(texture), "Target stack deleted an external texture");
    glDeleteFramebuffers(1, &root); glDeleteTextures(textures.size(), textures.data());
    return cases;
}
void VerifyDepthOnly() {
    const std::array<GLuint, 2> textures{
        Texture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, 2, 2),
        Texture(GL_DEPTH_COMPONENT16, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, 2, 2)};
    GLuint root = 0; glGenFramebuffers(1, &root); glBindFramebuffer(GL_FRAMEBUFFER, root);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[0], 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, textures[1], 0);
    {
        NativeGlRenderTargetStack targets({});
        const auto color = targets.RegisterSurface(textures[0], 21, 4, GL_COLOR_ATTACHMENT0);
        const auto depth = targets.RegisterSurface(textures[1], 80, 2, GL_DEPTH_ATTACHMENT);
        targets.Seed(color, depth, root);
        Check(targets.State().stencilBits == 0 && targets.Clear(7, 0xffffffffu), "D16 clear rejected");
        const auto rgba = Read(2, 2, GL_RGBA, GL_UNSIGNED_BYTE);
        const auto z = Read(2, 2, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT);
        for (unsigned i = 0; i < 4; ++i) Check(rgba[i] == ~0u && z[i] == ~0u, "D16 clear differs");
        Check(targets.Clear(4, 0) && Read(2, 2, GL_RGBA, GL_UNSIGNED_BYTE) == rgba &&
            Read(2, 2, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT) == z, "Absent stencil changed D16/color");
        Check(glGetError() == GL_NO_ERROR, "Depth-only target GL error");
    }
    glDeleteFramebuffers(1, &root); glDeleteTextures(textures.size(), textures.data());
}
} // namespace

int main() {
    try {
        const EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "GL initialization failed");
        std::cout << "GL renderer: " << glGetString(GL_RENDERER) << '\n';
        glDisable(GL_DITHER); glDisable(GL_FRAMEBUFFER_SRGB);
        const auto cases = Verify(GL_DEPTH24_STENCIL8, GL_UNSIGNED_INT_24_8) +
            Verify(GL_DEPTH32F_STENCIL8, GL_FLOAT_32_UNSIGNED_INT_24_8_REV);
        VerifyDepthOnly();
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        std::cout << cases << " native masked/region clears, both physical depth formats, shared prepass/mask targets and pool lifetimes verified.\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
