#pragma once

#include <foreverviewer/assets.h>
#include "engine/rendering/plug_material.h"
#include "engine/resources/plug_gpu_compile_policy.h"
#include "engine/rendering/world_shader_shadow_cache.h"

#include <memory>
#include <filesystem>
#include <string_view>

struct CPlugFilePack;
class CWorldShaderSamplerCache;

namespace foreverviewer {

// A scene owns its canonical FIDs, mounted packs, material/GPU graph and
// viewport-local sampler cache together. No flattened shader reconstruction.
class AuthoredShaderGpu;

class NativeWorldResources {
    struct State;
public:
    struct Options {
        PlugGpuCompileCapabilities capabilities;
        PlugGpuParameterContext parameters;
        UPlugRenderDevice supportedDevice;
        u32 shadowQuality = 0u;
        std::filesystem::path installationDirectory;
    };
    struct Mount {
        std::shared_ptr<const CPlugFilePack> pack;
        bool resourceDrive = false;
    };
    class Scope {
    public:
        ~Scope();
        Scope(Scope &&) noexcept;
        Scope(const Scope &) = delete;
        Scope &operator=(const Scope &) = delete;
    private:
        friend class NativeWorldResources;
        struct Impl;
        explicit Scope(std::shared_ptr<State> state);
        // (A scope entered while this thread is already in one of the same
        // resources does nothing: impl_ stays null.)
        std::unique_ptr<Impl> impl_;
        const State *previous_ = nullptr;
    };
    class Material {
    public:
        Material() = default;
        Material(const Material &) = default;
        Material(Material &&) noexcept = default;
        Material &operator=(Material other) noexcept;
        CPlugMaterial *Get() const { return material_; }
        CPlugShader *Shader() const;
        explicit operator bool() const { return bool(material_); }
        Scope Enter() const;
    private:
        friend class NativeWorldResources;
        Material(std::shared_ptr<State> owner, CPlugMaterial *material);
        std::shared_ptr<State> owner_;
        CMwNodRef<CPlugMaterial> material_;
    };

    NativeWorldResources(std::vector<Mount> mounts, Options options);
    static std::unique_ptr<NativeWorldResources> OpenInstalled(
            const assets::Provider &files, const std::vector<std::string> &collections,
            Options options, std::string *error);
    Scope Enter() const;
    // Resolve the selected shader before the caller's parameter scope expires.
    Material LoadMaterial(std::string_view path, std::string *error = nullptr) const;
    Material LoadShaderMaterial(std::string_view path, std::string *error = nullptr) const;
    // A material around a shader these resources made (a shadow variant).
    Material WrapShader(CPlugShader &shader) const;
    // The shader loaded again from its FID with one parameter set (a copy:
    // the source keeps its programs), around a material of its own.
    Material ReloadWithParameter(CPlugShader &source, const char *parameter, u32 value) const;
    // A program from generated source (the engine's fixed-function vertex
    // text, or the fixed-function pixel stages), compiled as the installed
    // programs are: same capabilities, native policy and system includes.
    std::unique_ptr<AuthoredShaderGpu> CreateGeneratedGpu(bool pixel, std::string text) const;
    // Source compatibility only: parameterized nodes retain distinct identities.
    bool IsSource(CSystemFid *fid, std::string_view path) const;
    // Flattened bitmap metadata carries a selected pack entry, not a logical FID.
    bool IsSelectedSource(CSystemFid *fid, std::string_view path) const;
    // Use inside Enter(); source graphs remain retained until owner teardown.
    CWorldShaderSamplerCache &SamplerCache() const;
    CWorldShaderShadowCache &ShadowCache() const;
    // The owner supplies real parameterized FID loading and compile globals;
    // viewport image allocation and shared targets remain explicit inputs.
    CPlugShaderApply *CreateShadowShader(CPlugShader &owner, u32 context, CPlugShader &source,
            const CWorldShaderShadowCache::SVolume &volume,
            const CWorldShaderShadowCache::SViewport &viewport) const;

private:
    std::shared_ptr<State> state_;
};

} // namespace foreverviewer
