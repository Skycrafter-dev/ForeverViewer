#include "app/viewer/native_gl_shadow_texture_pool.h"
#include "app/viewer/native_shadow_volume_lifetime.h"
#include "app/viewer/native_shadow_group.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <array>
#include <iostream>

namespace {
using namespace foreverviewer;
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
GLuint Texture(GLenum format, int width, int height) {
    GLuint result = 0;
    glCreateTextures(GL_TEXTURE_2D, 1, &result);
    glTextureStorage2D(result, 1, format, width, height);
    return result;
}

void VerifyInitializedGroupTargets(NativeGlRenderTargetStack &targets) {
    NativeGlShadowTexturePool textures(targets);
    struct Backend {
        NativeGlShadowTexturePool &textures;
        std::vector<NativeShadowGroupSettings> groups;
        unsigned refreshes = 0;
        explicit Backend(NativeGlShadowTexturePool &pool) : textures(pool) {}
        unsigned GroupCount() const { return static_cast<unsigned>(groups.size()); }
        void SetGroupCount(unsigned count) { groups.resize(count); }
        NativeShadowGroupSettings &ShadowGroup(unsigned index) { return groups.at(index); }
        unsigned GroupId(unsigned index) const { return index+1u; }
        int RefreshShadows(bool flag) { Check(!flag, "Unexpected refresh mode"); ++refreshes; return 1; }
        bool HasFloatingShadowFormat() {
            GLint support = GL_NONE;
            glGetInternalformativ(GL_TEXTURE_2D, GL_R32F, GL_FRAMEBUFFER_RENDERABLE, 1, &support);
            return support == GL_FULL_SUPPORT || support == GL_CAVEAT_SUPPORT;
        }
        unsigned LightFlags(unsigned) const { return 0; }
        bool LightHasPosition(unsigned) const { return false; }
        bool BitmapHasKeeper(unsigned) const { throw std::runtime_error("Unexpected external bitmap"); }
        bool ValidateBitmap(unsigned) const { throw std::runtime_error("Unexpected bitmap validation"); }
        unsigned BitmapUsage(unsigned) const { throw std::runtime_error("Unexpected bitmap usage"); }
        void AddRefBitmap(unsigned) const { throw std::runtime_error("Unexpected bitmap retention"); }
        void ReleaseBitmap(unsigned) const { throw std::runtime_error("Unexpected bitmap release"); }
        int AllocateShadow(NativeShadowVolumeLifetime &volume) {
            auto &group = groups.at(volume.groupIndex);
            const auto request = BuildNativeFloatingShadowTextureRequest(
                    {group.width, group.height, group.pssm.textureSize, group.flags},
                    volume.cascadeIndex, volume.flags);
            return request && textures.Allocate(*request, volume.bitmaps[0], group.flags);
        }
    };
    for (unsigned bits = 0; bits < 32; ++bits) {
        Backend backend(textures);
        NativeShadowDeviceSettings device;
        device.renderShadows = bits & 1u ? 4 : 3;
        device.maximumRenderShadows = 4; device.textureRender = 2; device.supportedDevice = 0x30010u;
        device.disableShadowBuffer = (bits & 2u) != 0;
        device.depthFormatCount = device.disableShadowBuffer ? 1u : 0u;
        device.maximumTextureWidth = bits & 4u ? 10u : 4u;
        device.maximumTextureHeight = bits & 4u ? 8u : 4u;
        std::int32_t projectors = 0;
        Check(InitializeNativeShadowGroups(backend, projectors, device,
                bits & 8u ? 0x10deu : 0x1002u, bits & 16u ? 151u : 150u,
                device.disableShadowBuffer) == 1, "Default group initialization failed");
        Check(projectors == 2 && backend.refreshes == 1 && backend.groups.size() == 3,
              "Default groups lost projector/refresh state");
        const auto expectedSize = (bits & 26u) == 24u ? 4096u : 2048u;
        Check(backend.groups[1].width == expectedSize && backend.groups[1].height == expectedSize,
              "Default group chose the wrong adapter/display size");
        NativeShadowVolumeLifetime volume;
        InitializeNativeShadowVolume(volume, backend, device, 1, 17);
        Check(volume.groupIndex == 1 && volume.group == 2 && volume.light == 17 &&
                  volume.flags == (bits & 1u ? 0x4112u : 0x102u) && volume.cascadeIndex == -1,
              "Initialized floating group confused cache, blur or texture kind");
        Check(CreateNativeShadowTextures(volume, backend), "Initialized group could not allocate its color target");
        const GLuint texture = textures.Texture(volume.bitmaps[0]);
        GLint width = 0, height = 0;
        glGetTextureLevelParameteriv(texture, 0, GL_TEXTURE_WIDTH, &width);
        glGetTextureLevelParameteriv(texture, 0, GL_TEXTURE_HEIGHT, &height);
        Check(width == static_cast<int>(device.maximumTextureWidth) &&
                  height == static_cast<int>(device.maximumTextureHeight), "Group capability clamp lost GPU dimensions");
        Check(targets.Push(), "Initialized target push failed");
        unsigned clear = 0;
        Check(textures.Bind(volume.bitmaps[0], clear) && targets.Clear(clear, 0xffffffffu), "Initialized target clear failed");
        std::vector<float> pixels(static_cast<std::size_t>(width) * height);
        glGetTextureImage(texture, 0, GL_RED, GL_FLOAT, static_cast<GLsizei>(pixels.size() * 4u), pixels.data());
        Check(std::all_of(pixels.begin(), pixels.end(), [](float p) { return p == 1.0f; }), "Initialized target clear differs");
        targets.Pop();
        const unsigned old = volume.bitmaps[0];
        textures.Free(volume.bitmaps[0]);
        // This test supplies successful-render feedback; redraw scheduling is
        // not established by allocation or initialization alone.
        backend.groups[1].flags &= ~0x20000u;
        InitializeNativeShadowVolume(volume, backend, device, 1, 17);
        Check(CreateNativeShadowTextures(volume, backend) && volume.bitmaps[0] == old &&
                  textures.Texture(old) == texture && !(backend.groups[1].flags & 0x20000u),
              "Reinitialized group replaced or dirtied retained storage");
        textures.Free(volume.bitmaps[0]); textures.ReleaseUnused();
        Check(!glIsTexture(texture), "Initialized color storage leaked");
    }
}

void VerifyVolumeFrames(NativeGlRenderTargetStack &targets) {
    NativeGlShadowTexturePool textures(targets);
    std::vector<NativeShadowVolumeGroup> groups(1);
    groups[0].flags = 0x10000u;
    struct Backend {
        NativeGlShadowTexturePool &textures;
        std::vector<NativeShadowVolumeGroup> &groups;
        std::vector<NativeShadowVolumeLifetime> volumes{NativeShadowVolumeLifetime{}};
        NativeShadowVolumeLifetime &Volume(unsigned id) { return volumes.at(id); }
        unsigned GroupFlags(unsigned id) { return groups.at(id-1u).flags; }
        unsigned CreateVolume() { volumes.emplace_back(); return static_cast<unsigned>(volumes.size()-1u); }
        void FreeBitmap(unsigned &bitmap) { textures.Free(bitmap); }
        void ReleaseBitmap(unsigned) { throw std::runtime_error("External mask entered floating pool"); }
    } backend{textures, groups, {NativeShadowVolumeLifetime{}}};
    NativeShadowVolumeLists lists;
    std::array<GLuint, 6> initialTextures{};
    for (unsigned frame = 0; frame < 16; ++frame) {
        const auto base = AllocateNativeShadowVolume(lists, backend, 1, 17, 0);
        Check(base == 1, "Cached base volume identity was lost");
        groups[0].cascades.assign(5, 0);
        std::array<GLuint, 6> live{};
        for (unsigned i = 0; i < 6; ++i) {
            const auto id = i ? AllocateNativeDynamicShadowVolume(lists, backend) : base;
            auto &volume = backend.Volume(id);
            volume.groupIndex = volume.group = 1;
            volume.light = 17; volume.corpus = 23; volume.flags = 0x551au;
            volume.cascadeIndex = static_cast<std::int32_t>(i)-1;
            if (i) groups[0].cascades[i-1] = id;
            else lists.active.push_back(id);
            unsigned flags = 0;
            Check(textures.Allocate({10, 8, i ? NativeShadowTexturePrecision::Float : NativeShadowTexturePrecision::Half,
                    i != 0, volume.cascadeIndex}, volume.bitmaps[0], flags), "Frame color allocation failed");
            Check(flags == (frame ? 0u : 0x20000u), "Retired volume failed to reuse its floating texture");
            live[i] = textures.Texture(volume.bitmaps[0]);
            for (unsigned previous = 0; previous < i; ++previous)
                Check(live[i] != live[previous], "Active volume colors alias");
            Check(targets.Push(), "Volume target push failed");
            unsigned clear = 0;
            Check(textures.Bind(volume.bitmaps[0], clear) && targets.Clear(clear, 0xffffffffu), "Volume clear failed");
            targets.Pop();
        }
        if (!frame) initialTextures = live;
        auto sorted = live, expected = initialTextures;
        std::sort(sorted.begin(), sorted.end()); std::sort(expected.begin(), expected.end());
        Check(sorted == expected, "Frame lifecycle allocated replacement colors");
        EndNativeShadowVolumeFrame(lists, groups, backend);
        Check(lists.active.empty() && groups[0].cascades.empty() && lists.cached == std::vector<unsigned>{base} &&
            lists.unused.size() == 5 && backend.volumes.size() == 7, "End-frame volume ownership differs");
        Check(backend.Volume(base).light == 17 && backend.Volume(base).corpus == 23, "Cached keys were reset");
        for (auto id : lists.unused)
            Check(!backend.Volume(id).light && !backend.Volume(id).corpus && backend.Volume(id).flags == 0x551au,
                "Dynamic volume keys or retained state differ");
        for (unsigned id = 1; id < backend.volumes.size(); ++id)
            Check(backend.Volume(id).bitmaps == std::array<unsigned, 3>{}, "A retired volume retained a bitmap reference");
    }
    textures.ReleaseUnused();
    for (auto texture : initialTextures) Check(!glIsTexture(texture), "Retired frame color leaked");
}

unsigned Verify(GLenum depthStorage, GLenum depthTransfer) {
    const GLuint color = Texture(GL_RGBA8, 8, 6), depth = Texture(depthStorage, 8, 6);
    GLuint framebuffer = 0, unpack = 0;
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Root framebuffer failed");
    glGenBuffers(1, &unpack);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpack);
    glBufferData(GL_PIXEL_UNPACK_BUFFER, 1, nullptr, GL_STATIC_DRAW);
    unsigned cases = 0;
    std::vector<GLuint> borrowed;
    {
        NativeGlRenderTargetStack targets({
            {75, static_cast<GLint>(depthStorage), GL_DEPTH_STENCIL, depthTransfer, GL_DEPTH_STENCIL_ATTACHMENT},
            {80, GL_DEPTH_COMPONENT16, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, GL_DEPTH_ATTACHMENT}});
        const auto rootColor = targets.RegisterSurface(color, 21, 4, GL_COLOR_ATTACHMENT0);
        const auto rootDepth = targets.RegisterSurface(depth, 75, 4, GL_DEPTH_STENCIL_ATTACHMENT);
        targets.Seed(rootColor, rootDepth, framebuffer);
        bool rejected = false;
        try { targets.ReleaseColorSurface(rootColor); } catch (const std::invalid_argument &) { rejected = true; }
        Check(rejected && glIsTexture(color), "Unowned caller storage was released");
        NativeGlShadowTexturePool pool(targets);
        for (const auto precision : {NativeShadowTexturePrecision::Half, NativeShadowTexturePrecision::Float}) {
            for (const bool small : {false, true}) for (const bool cached : {false, true}) {
                NativeFloatingShadowTextureRequest request{small ? 4u : 10u, small ? 4u : 8u, precision, cached, -1};
                unsigned bitmap = 0, second = 0, flags = 0;
                GLint binding = 0;
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &binding);
                Check(pool.Allocate(request, bitmap, flags) && bitmap && flags == 0x20000u,
                      "New shadow allocation lost dirty feedback");
                const GLuint texture = pool.Texture(bitmap);
                const auto expected = precision == NativeShadowTexturePrecision::Half
                    ? NativeFloatingShadowTextureFormat::R16Float : NativeFloatingShadowTextureFormat::R32Float;
                Check(pool.Format(bitmap) == expected, "Preferred floating format not selected");
                GLint value = 0;
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &value);
                Check(value == binding, "Shadow allocation changed texture binding");
                glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &value);
                Check(value == static_cast<GLint>(unpack), "Shadow allocation changed unpack binding");
                Check(pool.Allocate(request, second, flags) && pool.Texture(second) != texture,
                      "Live floating cascades incorrectly shared color storage");
                std::uint32_t firstDepth = 0;
                GLint firstFramebuffer = 0;
                for (unsigned repetition = 0; repetition < 3; ++repetition) {
                    Check(targets.Push(), "Shadow target push failed");
                    unsigned clearFlags = 0xa5;
                    Check(pool.Bind(bitmap, clearFlags), "Floating shadow bind failed");
                    const auto &record = targets.State().targets.back();
                    const bool narrow = !small && precision == NativeShadowTexturePrecision::Half;
                    Check(clearFlags == (narrow ? 3u : 7u), "Floating clear flags lost actual stencil state");
                    Check(record.depthFormat == (narrow ? 80u : 75u), "Borrowed depth preference differs");
                    if (small) Check(record.depthStencil == rootDepth, "A fitting target failed to borrow base depth");
                    else Check(record.depthStencil != rootDepth, "Oversized target retained base depth");
                    if (!repetition) {
                        firstDepth = record.depthStencil;
                        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &firstFramebuffer);
                        if (!small) borrowed.push_back(targets.Texture(firstDepth));
                    } else {
                        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &value);
                        Check(record.depthStencil == firstDepth && value == firstFramebuffer,
                              "Stable shadow resources were reallocated");
                    }
                    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE); glDepthMask(GL_FALSE);
                    glStencilMask(0); glDisable(GL_SCISSOR_TEST);
                    Check(targets.Clear(clearFlags, 0xffffffffu), "White/depth shadow clear failed");
                    std::vector<float> pixels(request.width * request.height);
                    glGetTextureImage(texture, 0, GL_RED, GL_FLOAT, static_cast<GLsizei>(pixels.size() * 4u), pixels.data());
                    Check(std::all_of(pixels.begin(), pixels.end(), [](float p) { return p == 1.0f; }),
                          "Shadow border was not cleared to white");
                    targets.SetView({false, {1, 1, request.width - 2, request.height - 2, 0, 1}});
                    std::array<GLint, 4> viewport{};
                    glGetIntegerv(GL_VIEWPORT, viewport.data());
                    Check(viewport == std::array<GLint, 4>{1, 1, static_cast<int>(request.width) - 2,
                              static_cast<int>(request.height) - 2}, "One-pixel shadow viewport border differs");
                    bool rejected = false;
                    try { targets.ReleaseColorSurface(record.color); } catch (const std::logic_error &) { rejected = true; }
                    Check(rejected && glIsTexture(texture), "Active shadow target was destroyed");
                    targets.Pop();
                    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &value);
                    Check(value == static_cast<GLint>(framebuffer), "Shadow target failed to restore caller");
                    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &value);
                    Check(value == static_cast<GLint>(unpack), "Depth allocation changed unpack binding");
                    ++cases;
                }
                const unsigned reused = bitmap;
                pool.Free(bitmap); flags = 0;
                request.cascadeIndex = 4;
                Check(pool.Allocate(request, bitmap, flags) && bitmap == reused && pool.Texture(bitmap) == texture && !flags,
                      "Free bitmap reuse treated cascade index as an identity or dirtied the group");
                pool.Free(bitmap); pool.Free(second);
                pool.ReleaseUnused();
                Check(!glIsTexture(texture) && !glIsFramebuffer(static_cast<GLuint>(firstFramebuffer)),
                      "Unused shadow color storage or framebuffer survived release");
                Check(glIsTexture(targets.Texture(firstDepth)), "Color retirement released shared depth");
            }
        }
        unsigned invalid = 0, flags = 0, clearFlags = 123;
        Check(!pool.Bind(0, clearFlags) && clearFlags == 0, "Missing shadow color was bound");
        Check(!pool.Allocate({0, 16, NativeShadowTexturePrecision::Half, false, -1}, invalid, flags) &&
                  invalid && flags == 0x20000u && pool.Texture(invalid) == 0,
                  "Failed shadow allocation lost the native assigned bitmap/dirty state");
        pool.Free(invalid); pool.ReleaseUnused();
        VerifyVolumeFrames(targets);
        VerifyInitializedGroupTargets(targets);
        Check(glGetError() == GL_NO_ERROR, "Floating shadow pool leaked a GL error");
    }
    for (auto texture : borrowed) Check(!glIsTexture(texture), "Borrowed depth pool survived target-stack destruction");
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0); glDeleteBuffers(1, &unpack);
    glDeleteFramebuffers(1, &framebuffer); glDeleteTextures(1, &color); glDeleteTextures(1, &depth);
    return cases;
}
} // namespace

int main() {
    try {
        EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "EGL context failed");
        const unsigned cases = Verify(GL_DEPTH24_STENCIL8, GL_UNSIGNED_INT_24_8) +
            Verify(GL_DEPTH32F_STENCIL8, GL_FLOAT_32_UNSIGNED_INT_24_8_REV);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        std::cout << cases << " floating shadow target lifecycles, 32 six-volume frames and 64 initialized group targets passed.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
