#include "app/viewer/native_gl_shadow_texture_pool.h"
#include "app/viewer/native_shadow_group.h"
#include "app/viewer/native_shadow_location.h"
#include "app/viewer/native_world_shadow_projection.h"
#include "app/viewer/native_world_shadow_schedule.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <algorithm>
#include <iostream>
#include <set>

namespace {
using namespace foreverviewer;
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
GLuint Texture(GLenum format, int width, int height) {
    GLuint texture = 0; glCreateTextures(GL_TEXTURE_2D, 1, &texture);
    glTextureStorage2D(texture, 1, format, width, height); return texture;
}

struct Backend {
    NativeGlRenderTargetStack &targets;
    NativeGlShadowTexturePool textures;
    NativeShadowDeviceSettings device;
    std::vector<NativeShadowGroupSettings> groups;
    std::vector<NativeShadowVolumeGroup> retiredGroups;
    std::vector<NativeShadowVolumeLifetime> volumes{NativeShadowVolumeLifetime{}};
    std::vector<NativeShadowLocation::State> locations{NativeShadowLocation::State{}};
    NativeShadowVolumeLists lists;
    std::vector<NativeWorldShadowCasterCategory> categories{NativeWorldShadowCasterCategory{}};
    std::vector<unsigned> lights{17};
    std::vector<unsigned> refreshOrder;
    std::uint32_t flag10Count = 0, renders = 0, projections = 0, fits = 0;
    unsigned failingFrustumLight = 0, failingTargetLight = 0;
    float marker = 0.25f;
    explicit Backend(NativeGlRenderTargetStack &stack) : targets(stack), textures(stack) {
        device.renderShadows = device.maximumRenderShadows = 4; device.textureRender = 2;
        device.supportedDevice = 0x30010u; device.maximumTextureWidth = 16; device.maximumTextureHeight = 12;
        std::int32_t projectors = 0;
        Check(InitializeNativeShadowGroups(*this, projectors, device, 0x1002u, 2047, false) == 1 && projectors == 2,
              "Default world group failed");
        retiredGroups.resize(groups.size()); categories[0].maximumUpdates = 1;
        categories[0].bounds = {{1, 2, 3, 4, 5, 6}};
    }
    unsigned GroupCount() const { return static_cast<unsigned>(groups.size()); }
    void SetGroupCount(unsigned count) { groups.resize(count); }
    NativeShadowGroupSettings &ShadowGroup(unsigned index) { return groups.at(index); }
    unsigned GroupId(unsigned index) const { return index+1u; }
    unsigned GroupFlags(unsigned id) const { return groups.at(id-1u).flags; }
    int RefreshShadows(bool flag) { Check(!flag, "Wrong refresh argument"); return 1; }
    NativeShadowVolumeLifetime &Volume(unsigned id) { return volumes.at(id); }
    unsigned CreateVolume() {
        volumes.emplace_back(); locations.emplace_back(); return static_cast<unsigned>(volumes.size()-1u);
    }
    void FreeBitmap(unsigned &bitmap) { textures.Free(bitmap); }
    void ReleaseBitmap(unsigned) { throw std::runtime_error("External mask entered floating world test"); }
    unsigned LightGeneratorFlags(unsigned) const { return 4; }
    unsigned LightFlags(unsigned) const { return 0; }
    bool LightIsPoint(unsigned) const { return false; }
    bool LightHasPosition(unsigned) const { return false; }
    bool HasFloatingShadowFormat() const {
        GLint support = GL_NONE;
        glGetInternalformativ(GL_TEXTURE_2D, GL_R32F, GL_FRAMEBUFFER_RENDERABLE, 1, &support);
        return support == GL_FULL_SUPPORT || support == GL_CAVEAT_SUPPORT;
    }
    bool BitmapHasKeeper(unsigned) const { throw std::runtime_error("Unexpected external keeper"); }
    bool ValidateBitmap(unsigned) const { throw std::runtime_error("Unexpected external validation"); }
    unsigned BitmapUsage(unsigned) const { throw std::runtime_error("Unexpected external usage"); }
    void AddRefBitmap(unsigned) const { throw std::runtime_error("Unexpected external retention"); }
    void InitializeVolume(unsigned id, unsigned group, unsigned light) {
        InitializeNativeShadowVolume(Volume(id), *this, device, group, light);
    }
    int AllocateShadow(NativeShadowVolumeLifetime &volume) {
        auto &group = groups.at(volume.groupIndex);
        const auto request = BuildNativeFloatingShadowTextureRequest(
                {group.width, group.height, group.pssm.textureSize, group.flags}, volume.cascadeIndex, volume.flags);
        return request && textures.Allocate(*request, volume.bitmaps[0], group.flags);
    }
    bool CreateTextures(NativeShadowVolumeLifetime &volume) { return CreateNativeShadowTextures(volume, *this); }
    bool ComputeFrustumLocation(unsigned id) {
        struct Queries {
            bool LightPosition(NativeShadowFrame::Vector &) const { return false; }
            bool LightDirection(NativeShadowFrame::Vector &direction) const { direction = {{-1, -3, 4}}; return true; }
            unsigned LightType() const { throw std::runtime_error("Unexpected positional light query"); }
            NativeShadowFrame::Pose LightWorldPose() const { throw std::runtime_error("Unexpected positional light pose"); }
        } queries;
        const auto &volume = Volume(id);
        NativeShadowLocation::Light light;
        light.shadowIntensity = volume.light == failingFrustumLight ? 0.0f : 1.0f;
        ++fits;
        return NativeShadowLocation::ComputeWorld({{volume.casterBounds[0], volume.casterBounds[1], volume.casterBounds[2]}},
                groups.at(volume.groupIndex).flags, volume.flags, light, locations.at(id), queries);
    }
    bool SetShadowTarget(unsigned id, unsigned &clear) {
        if (Volume(id).light == failingTargetLight) { clear = 0; return false; }
        Check(targets.Push(), "World target push failed");
        if (textures.Bind(Volume(id).bitmaps[0], clear)) return true;
        targets.Pop(); return false;
    }
    void PrepareWorldReceiverBounds() {}
    void ComputeWorldProjection(unsigned id, bool point, unsigned light) {
        Check(!point && light == Volume(id).light && !(groups[1].flags & 0x20000u) &&
                  groups[1].baseVolume != 0 && lists.active.back() == id,
              "World projection ran before dirty clearing or active/base publication");
        NativeWorldShadowProjection::Input input;
        input.view = locations.at(id).view; input.casters = Volume(id).casterBounds;
        input.groupFlags = groups[1].flags; input.groupBias = groups[1].depthBiasConst;
        input.cascadeIndex = Volume(id).cascadeIndex;
        input.colorTarget = NativeWorldShadowProjection::Target{groups[1].width, groups[1].height, 0};
        NativeWorldShadowProjection::State state; state.flags = Volume(id).flags;
        Check(NativeWorldShadowProjection::ComputeDirectional(input, state), "World projection has no target");
        Check(std::all_of(state.receiver.begin(), state.receiver.end(), [](float value) { return std::isfinite(value); }),
              "Scheduler did not transport a usable fitted light view into projection");
        Check(state.cameraDepthPlane[2] > 0.0f, "Floating world map did not produce its own RedAsZ depth plane");
        ++projections;
    }
    void RenderCaster(unsigned id, unsigned category, unsigned clear) {
        Check(category == 0 && lists.active.back() == id && !(groups[1].flags & 0x20000u), "Caster submission order differs");
        Check(targets.Clear(clear, 0xffffffffu), "World target clear failed");
        // A diagnostic content marker replaces geometry in this lifecycle
        // test. It checks cache retention, not native caster pixel fidelity.
        glClearTexImage(textures.Texture(Volume(id).bitmaps[0]), 0, GL_RED, GL_FLOAT, &marker);
        targets.Pop(); ++renders;
    }
    bool ValidateEmptyShadowTarget(unsigned) const { throw std::runtime_error("Unexpected empty external target"); }
    void SetEmptyShadowTarget(unsigned) const { throw std::runtime_error("Unexpected external target"); }
    void ClearEmptyShadowTarget() const { throw std::runtime_error("Unexpected external clear"); }
    void Schedule() { CreateNativeWorldShadowVolumes(categories, lights, lists, flag10Count, *this); }
    unsigned VisibleZoneCount() const { return 1; }
    void EndZoneShadowVolumes(unsigned index) {
        Check(index == 0, "Wrong visible zone"); EndNativeShadowVolumeFrame(lists, retiredGroups, *this);
    }
    void ClearGroupCascades(unsigned index) { retiredGroups.at(index).cascades.clear(); }
    void Retire() { CleanNativeShadowAndProjectors(*this); flag10Count = 0; }
    void CleanShadowAndProjectors() {
        Check((groups[1].flags & 0x20000u) != 0, "Invalidation ran cleanup before dirtying");
        refreshOrder.push_back(1); CleanNativeShadowAndProjectors(*this);
    }
    void PrepareShadowAndProjectors() { refreshOrder.push_back(2); Schedule(); }
    unsigned UpdateLightDependentTextures() { refreshOrder.push_back(3); return 7; }
    GLuint ActiveTexture(unsigned index) { return textures.Texture(Volume(lists.active.at(index)).bitmaps[0]); }
    void CheckMarker(GLuint texture, float expected) const {
        std::array<float, 16*12> pixels{};
        glGetTextureImage(texture, 0, GL_RED, GL_FLOAT, sizeof pixels, pixels.data());
        Check(std::all_of(pixels.begin(), pixels.end(), [&](float value) { return value == expected; }), "Cached GPU content changed");
    }
};

unsigned Verify(GLenum depthStorage, GLenum depthTransfer) {
    const GLuint color = Texture(GL_RGBA8, 8, 6), depth = Texture(depthStorage, 8, 6);
    GLuint framebuffer = 0; glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Root framebuffer failed");
    unsigned renders = 0;
    {
        NativeGlRenderTargetStack targets({
            {75, static_cast<GLint>(depthStorage), GL_DEPTH_STENCIL, depthTransfer, GL_DEPTH_STENCIL_ATTACHMENT},
            {80, GL_DEPTH_COMPONENT16, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, GL_DEPTH_ATTACHMENT}});
        const auto rootColor = targets.RegisterSurface(color, 21, 4, GL_COLOR_ATTACHMENT0);
        const auto rootDepth = targets.RegisterSurface(depth, 75, 4, GL_DEPTH_STENCIL_ATTACHMENT);
        targets.Seed(rootColor, rootDepth, framebuffer); Backend backend(targets);
        backend.Schedule(); Check(backend.renders == 1 && backend.projections == 1 && backend.fits == 1 && backend.lists.active.size() == 1,
                                  "Cold world frame was not rendered exactly once");
        const auto texture = backend.ActiveTexture(0); backend.CheckMarker(texture, 0.25f);
        backend.Retire(); backend.marker = 0.75f; backend.Schedule();
        Check(backend.renders == 1 && backend.projections == 1 && backend.fits == 1 && backend.ActiveTexture(0) == texture,
              "Valid cached frame was fitted, drawn or replaced");
        backend.CheckMarker(texture, 0.25f);
        Check(ForceNativeShadowVolumeUpdate(backend) == 7 && backend.refreshOrder == std::vector<unsigned>{1, 2, 3} &&
                  backend.renders == 2 && backend.projections == 2 && backend.fits == 2 && backend.ActiveTexture(0) == texture,
              "Forced refresh did not redraw exactly once into retained storage");
        backend.CheckMarker(texture, 0.75f);
        backend.Retire(); backend.categories[0].maximumUpdates = 3; backend.lights = {17, 18, 19};
        backend.marker = 0.5f; backend.Schedule();
        Check(backend.lists.active.size() == 3 && backend.renders == 4, "Mixed cached/new light scheduling differs");
        backend.Retire(); backend.categories[0].maximumUpdates = 1; backend.lights.push_back(20); backend.Schedule();
        Check(backend.lists.active.size() == 4 && backend.renders == 5 && backend.flag10Count == 4,
              "Cached volumes incorrectly consumed the new-render budget");
        std::set<GLuint> storage;
        for (unsigned i = 0; i < backend.lists.active.size(); ++i) storage.insert(backend.ActiveTexture(i));
        Check(storage.size() == 4, "Live world maps alias");
        backend.Retire(); backend.groups[1].flags |= 0x20000u; backend.lights = {17}; backend.failingFrustumLight = 17;
        backend.Schedule();
        Check(backend.lists.active.empty() && backend.renders == 5 && backend.lists.unused.size() == 1 &&
                  (backend.groups[1].flags & 0x20000u), "Failed fit consumed budget, retained an active map or cleaned dirty state");
        const auto failed = backend.lists.unused.back();
        Check(backend.Volume(failed).light == 17 && backend.Volume(failed).bitmaps == std::array<unsigned, 3>{},
              "Failure recycling cleared keys or retained bitmap ownership");
        backend.lights = {17, 18}; backend.Schedule();
        Check(backend.lists.active.size() == 1 && backend.Volume(backend.lists.active[0]).light == 18 && backend.renders == 6,
              "Failed first light prevented the next light from using the update budget");
        backend.Retire(); backend.failingFrustumLight = 0; backend.failingTargetLight = 18;
        backend.lights = {18}; backend.groups[1].flags |= 0x20000u; backend.Schedule();
        Check(backend.lists.active.empty() && backend.renders == 6 && (backend.groups[1].flags & 0x20000u),
              "Failed bind left an active shadow or cleared dirty state");
        GLint binding = 0; glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &binding);
        Check(binding == static_cast<GLint>(framebuffer), "World scheduling left a target pushed");
        backend.textures.ReleaseUnused();
        for (auto id : storage) Check(!glIsTexture(id), "World color storage survived pool cleanup");
        renders = backend.renders;
        Check(glGetError() == GL_NO_ERROR, "World scheduling leaked a GL error");
    }
    glDeleteFramebuffers(1, &framebuffer); glDeleteTextures(1, &color); glDeleteTextures(1, &depth);
    return renders;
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
        const auto writes = Verify(GL_DEPTH24_STENCIL8, GL_UNSIGNED_INT_24_8) + Verify(GL_DEPTH32F_STENCIL8, GL_FLOAT_32_UNSIGNED_INT_24_8_REV);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        std::cout << "World cache, invalidation, budget and failed-fit/bind lifetimes passed; " << writes << " GPU marker writes\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
