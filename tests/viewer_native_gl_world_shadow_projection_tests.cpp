#define NATIVE_WORLD_PROJECTION_BULK
#include "viewer_native_world_shadow_projection_tests.cpp"
#include "fixtures/native_world_shadow_projection_fixtures.h"
#include "app/viewer/native_gl_shadow_caster.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <stdexcept>

namespace {
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
GLuint Texture(GLenum format, int width, int height) {
    GLuint id = 0; glCreateTextures(GL_TEXTURE_2D, 1, &id); glTextureStorage2D(id, 1, format, width, height); return id;
}
unsigned Verify() {
    constexpr int width = 16, height = 12;
    const GLuint color = Texture(GL_R32F, width, height), depth = Texture(GL_DEPTH_COMPONENT32F, width, height);
    const GLuint slope = Texture(GL_R32F, 1, 1);
    const float zero = 0.0f; glClearTexImage(slope, 0, GL_RED, GL_FLOAT, &zero);
    GLuint framebuffer = 0, vao = 0, vertices = 0, sampler = 0;
    glCreateFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glNamedFramebufferTexture(framebuffer, GL_COLOR_ATTACHMENT0, color, 0);
    glNamedFramebufferTexture(framebuffer, GL_DEPTH_ATTACHMENT, depth, 0);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Projection test framebuffer failed");
    glGenVertexArrays(1, &vao); glBindVertexArray(vao); glGenBuffers(1, &vertices); glBindBuffer(GL_ARRAY_BUFFER, vertices);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, nullptr);
    glGenSamplers(1, &sampler); glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    unsigned draws = 0, written = 0;
    {
        NativeGlShadowCaster renderer;
        NativeGlDeferredPrepassGeometry geometry{vao, GL_TRIANGLES, 12, 0, 0, 0};
        NativeGlDeferredPrepassRaster raster;
        raster.viewport = {0, 0, width, height}; raster.scissor = {0, 0, width, height};
        raster.cullFace = 0; raster.depthTest = true; raster.depthWrite = true; raster.depthFunction = GL_LESS;
        const NativeGlShadowCasterBias bias{false, 0, 0, 0};
        for (const auto &fixture : NativeWorldShadowProjectionFixtures::Cases) {
            if (!fixture.output[0] || (fixture.input[1] & 11u) != 10u) continue;
            const auto actual = RunCase(fixture.input);
            NativeShadowFrame::Box box; Load(box, fixture.input.data()+40);
            // Two world-space planes spanning the recorded caster bound.
            std::array<float, 36> mesh{};
            const std::array<std::array<unsigned, 2>, 6> corners{{{{0,0}},{{1,0}},{{1,1}},{{0,0}},{{1,1}},{{0,1}}}};
            for (unsigned plane = 0; plane < 2; ++plane) for (unsigned i = 0; i < corners.size(); ++i) {
                const unsigned offset = (plane*6+i)*3;
                mesh[offset] = box[0] + (corners[i][0] ? box[3] : -box[3]);
                mesh[offset+1] = box[1] + (corners[i][1] ? box[4] : -box[4]);
                mesh[offset+2] = box[2] + (plane ? box[5]*0.5f : -box[5]*0.5f);
            }
            glBindBuffer(GL_ARRAY_BUFFER, vertices); glBufferData(GL_ARRAY_BUFFER, sizeof mesh, mesh.data(), GL_STREAM_DRAW);
            std::array<std::uint32_t, width*height> referenceColor{}, referenceDepth{};
            for (unsigned pass = 0; pass < 2; ++pass) {
                NativeGlShadowCasterParameters parameters;
                parameters.slopeTexture = slope; parameters.slopeSampler = sampler;
                if (pass == 0) {
                    std::memcpy(parameters.vertex.data(), fixture.output.data()+50, 64);
                    std::memcpy(parameters.vertex[4].data(), fixture.output.data()+26, 16);
                }
                const float white[]{1,1,1,1}, far = 1.0f;
                glDisable(GL_SCISSOR_TEST); glDepthMask(GL_TRUE); glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
                glClearBufferfv(GL_COLOR, 0, white); glClearBufferfv(GL_DEPTH, 0, &far);
                if (!pass) renderer.Draw(geometry, parameters, raster, bias);
                else {
                    NativeDirectionalShadowCasterPass scene;
                    Load(scene.view, fixture.input.data()+16);
                    scene.projection.flags = actual[1]; scene.projection.orthographic = actual[3] != 0;
                    Load(scene.projection.activeProjection, actual.data()+34);
                    Load(scene.projection.cameraDepthPlane, actual.data()+30);
                    NativeGlShadowCasterResources resources;
                    resources.slopeTexture = slope; resources.slopeSampler = sampler;
                    Check(renderer.DrawScene(geometry, {}, 0, scene, resources, raster, bias),
                          "Derived scene submission was rejected");
                    NativeWorldObjectVisual unsupported;
                    unsupported.localTransforms.emplace_back();
                    GLint program = 0; glGetIntegerv(GL_CURRENT_PROGRAM, &program);
                    Check(!renderer.DrawScene({}, unsupported, 0, scene, {}, {}, {}),
                          "Unlocated tree was submitted");
                    GLint after = 0; glGetIntegerv(GL_CURRENT_PROGRAM, &after);
                    Check(program == after, "Rejected scene submission changed GL state");
                }
                std::array<std::uint32_t, width*height> colors{}, depths{};
                glReadPixels(0,0,width,height,GL_RED,GL_FLOAT,colors.data());
                glReadPixels(0,0,width,height,GL_DEPTH_COMPONENT,GL_FLOAT,depths.data());
                if (!pass) { referenceColor = colors; referenceDepth = depths; }
                else {
                    Check(colors == referenceColor && depths == referenceDepth,
                          "Derived projection/depth planes changed original-producer caster pixels");
                    for (auto value : colors) if (value != 0x3f800000u) ++written;
                }
                ++draws;
            }
        }
    }
    std::cout << draws << " caster draws; " << written << " non-clear pixels; native and derived targets identical\n";
    Check(written != 0 && draws >= 8, "Projection pipeline was blank or lacked native fixtures");
    glDeleteSamplers(1,&sampler); glDeleteBuffers(1,&vertices); glDeleteVertexArrays(1,&vao);
    glDeleteFramebuffers(1,&framebuffer); glDeleteTextures(1,&color); glDeleteTextures(1,&depth); glDeleteTextures(1,&slope);
    Check(glGetError() == GL_NO_ERROR, "Projection pipeline GL error");
    return draws;
}
} // namespace

int main() {
    try {
        EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display,nullptr,nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION,4,EGL_CONTEXT_MINOR_VERSION,5,
            EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
        EGLContext context = eglCreateContext(display,EGL_NO_CONFIG_KHR,EGL_NO_CONTEXT,attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,context), "EGL context failed");
        Verify();
        eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
        eglDestroyContext(display,context); eglTerminate(display); return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
