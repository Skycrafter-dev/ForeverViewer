#include <typeinfo>
#include <cstdio>
#include <cstdlib>
#include "app/viewer/native_world_resources.h"
#include "format/pack/installed/installed_pack_session.h"
#include "app/viewer/authored_shader_gpu.h"
#include "engine/rendering/world_shader_sampler_cache.h"
#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_fid_parameter_types.h"
#include "format/archive/system_archive_nod.h"
#include "format/pack/installed/installed_pack_fid_source.h"
#include "format/pack/installed/plug_file_pack.h"

#include <stdexcept>
#include <set>
#include <unordered_map>

namespace foreverviewer {

struct NativeWorldResources::State : std::enable_shared_from_this<State> {
    CSystemEngine engine;
    Options options;
    std::vector<Mount> mounts;
    std::vector<std::unique_ptr<InstalledPackFidSource>> sources;
    std::array<CMwNodRef<CPlugFileText>, 2> common;
    std::unordered_map<CPlugMaterial *, CMwNodRef<CPlugMaterial>> materials;
    CWorldShaderSamplerCache samplers;
    CWorldShaderShadowCache shadows;

    State(std::vector<Mount> mounted, Options settings)
        : options(std::move(settings)), mounts(std::move(mounted)) {
        shadows.globals = {options.parameters.shadowQuality, options.parameters.shadowDichotomyCount};
        CSystemEngine::Scope scope(engine);
        if (options.installationDirectory.empty()) {
            engine.SetLocationDataShortName(CFastStringInt("Data"));
        } else {
            CSystemFidsDrive *data = nullptr;
            CFastStringInt relative;
            if (!engine.FindDriveAndRelName(CFastStringInt(":data:\\"), data, relative) || !data)
                throw std::logic_error("Missing data drive");
            const auto path = std::filesystem::absolute(options.installationDirectory).u16string();
            CFastStringInt root;
            root.SetString({path.data(), static_cast<u32>(path.size()), 1u});
            // SetDrives (0041dd30) and InitForGbxGame (0041e6d0) retain the physical
            // installation root as well as the logical GameData location.
            data->SetDriveName(root);
            engine.SetLocationDataShortName(CFastStringInt("GameData"));
        }
        // SetDrives (0041dd30) creates resource identities before pack mounting.
        // Eager public pack entries must bind these, not create earlier aliases.
        engine.LoadResourceTable();
        CSystemFidsDrive *resource = nullptr;
        CFastStringInt relative;
        if (!engine.FindDriveAndRelName(CFastStringInt(":resource:\\"), resource, relative) || !resource)
            throw std::logic_error("Missing resource drive");
        for (const auto &mount : mounts) {
            if (!mount.pack) throw std::invalid_argument("Null mounted world pack");
            sources.push_back(std::make_unique<InstalledPackFidSource>(engine, *mount.pack));
            if (mount.resourceDrive)
                sources.push_back(std::make_unique<InstalledPackFidSource>(engine, *mount.pack, resource));
        }
    }
    ~State() {
        CSystemEngine::Scope scope(engine);
        shadows.Clear();
        samplers.Clear();
        materials.clear();
        for (auto &node : common) node = nullptr;
        sources.clear();
    }
    NativeShaderCommonText Common() {
        for (unsigned stage = 0; stage < 2; ++stage) {
            if (common[stage]) continue;
            CMwNod *raw = nullptr;
            CSystemArchiveNod::LoadResource(0x40000021u + stage, raw);
            CMwNodRef<CMwNod> loaded(raw);
            common[stage] = dynamic_cast<CPlugFileText *>(raw);
        }
        return {common[0], common[1]};
    }
    std::unique_ptr<CPlugFileGPU> CreateGpu(u32 type, CSystemFid *origin,
                                         const PlugGpuParameterContext &parameters) {
        AuthoredShaderSource source;
        source.stage = type == 0x09077000u || type == 0x09045000u ? AuthoredShaderStage::Pixel : AuthoredShaderStage::Vertex;
        if (type == 0x09045000u) source.language = AuthoredShaderLanguage::Assembly;
        if (auto *file = dynamic_cast<CSystemFidFile *>(origin)) {
            CFastStringInt fullName; file->GetFullName(fullName, 1, 0);
            CFastString utf8; fullName.GetUtf8(utf8, 0); source.name = utf8.String();
        }
        auto gpu = std::make_unique<AuthoredShaderGpu>(std::move(source), options.capabilities,
            PlugGpuCompileState{0x101u, {}}, parameters);
        const std::weak_ptr<State> owner = shared_from_this();
        const auto commonForAttempt = std::make_shared<NativeShaderCommonText>();
        gpu->SetNativeIncludeResolver([owner, origin, commonForAttempt](NativeShaderIncludeState &state, std::string_view name, bool local) {
            const auto keepAlive = owner.lock();
            if (!keepAlive) return std::optional<std::string>{};
            Scope scope(keepAlive);
            return OpenNativeShaderInclude(state, keepAlive->engine, origin, local ? 0u : 1u, name, *commonForAttempt);
        }, [owner, commonForAttempt] {
            *commonForAttempt = {};
            if (const auto keepAlive = owner.lock()) {
                Scope scope(keepAlive);
                *commonForAttempt = keepAlive->Common();
            }
        });
        return gpu;
    }
    CMwNodRef<CPlugShaderApply> ReloadShadow(CSystemFid *fid,
                                           const CWorldShaderShadowCache::SGlobals &globals) {
        auto parameters = options.parameters;
        parameters.shadowQuality = globals.shadowQuality;
        parameters.shadowDichotomyCount = globals.shadowDichotomyCount;
        CPlugShaderApply::ShadowQualityScope shadow(globals.shadowQuality);
        CPlugFileGPU::FactoryScope factory([this, parameters](u32 type, CSystemFid *origin) {
            return CreateGpu(type, origin, parameters);
        });
        CMwNod *raw = nullptr;
        CSystemArchiveNod::LoadFromFid(raw, fid, CSystemArchiveNod::Archive_Default);
        CMwNodRef<CMwNod> loaded(raw);
        auto *shader = dynamic_cast<CPlugShaderApply *>(raw);
        if (raw && !shader) throw std::runtime_error("Shadow FID did not load a shader apply");
        return CMwNodRef<CPlugShaderApply>(shader);
    }
};

struct NativeWorldResources::Scope::Impl {
    std::shared_ptr<State> owner;
    CSystemEngine::Scope engine;
    CPlugMaterial::DeviceScope device;
    CPlugShaderApply::ShadowQualityScope shadow;
    CPlugFileGPU::FactoryScope factory;
    explicit Impl(std::shared_ptr<State> state)
        : owner(std::move(state)), engine(owner->engine), device(owner->options.supportedDevice),
          shadow(owner->options.shadowQuality), factory([weak = std::weak_ptr<State>(owner)](u32 type, CSystemFid *fid) {
              auto locked = weak.lock();
              return locked ? locked->CreateGpu(type, fid, locked->options.parameters) : nullptr;
          }) {}
};

namespace {
// The resources this thread's outermost scope entered.
thread_local const void *enteredResources = nullptr;
}  // namespace

NativeWorldResources::Scope::Scope(std::shared_ptr<State> state) {
    if (!state) throw std::logic_error("Missing world-resource owner");
    if (enteredResources == state.get()) return;
    previous_ = static_cast<const State *>(enteredResources);
    enteredResources = state.get();
    impl_ = std::make_unique<Impl>(std::move(state));
}
NativeWorldResources::Scope::~Scope() {
    if (!impl_) return;
    impl_.reset();
    enteredResources = previous_;
}
NativeWorldResources::Scope::Scope(Scope &&other) noexcept
    : impl_(std::move(other.impl_)), previous_(other.previous_) {}
NativeWorldResources::NativeWorldResources(std::vector<Mount> mounts, Options options)
    : state_(std::make_shared<State>(std::move(mounts), std::move(options))) {}
std::unique_ptr<NativeWorldResources> NativeWorldResources::OpenInstalled(
        const assets::Provider &files, const std::vector<std::string> &collections,
        Options options, std::string *error) {
    if (error) error->clear();
    try {
        std::vector<std::string> names{"Resource"};
        names.insert(names.end(), collections.begin(), collections.end());
        std::set<std::string> mounted;
        std::vector<Mount> mounts;
        for (const auto &name : names) {
            if (!mounted.insert(name).second) continue;
            auto pack = OpenInstalledPack(files, name, name);
            if (!pack) throw std::runtime_error("Missing or invalid installed pack: " + name);
            mounts.push_back({std::move(pack), name == "Resource"});
        }
        if (options.installationDirectory.empty()) {
            // The engine's data drive is the install folder, when the packs
            // are on disk.
            const auto packList = files.LocalPath(assets::Area::Packs, "packlist.dat");
            if (!packList.empty()) {
                options.installationDirectory =
                        std::filesystem::absolute(packList).lexically_normal().parent_path().parent_path();
            }
        }
        return std::make_unique<NativeWorldResources>(std::move(mounts), std::move(options));
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return {};
    }
}
NativeWorldResources::Scope NativeWorldResources::Enter() const { return Scope(state_); }
NativeWorldResources::Material::Material(std::shared_ptr<State> owner, CPlugMaterial *material)
    : owner_(std::move(owner)), material_(material) {}
NativeWorldResources::Material &NativeWorldResources::Material::operator=(Material other) noexcept {
    owner_.swap(other.owner_);
    std::swap(material_, other.material_);
    return *this;
}
NativeWorldResources::Scope NativeWorldResources::Material::Enter() const { return Scope(owner_); }
CPlugShader *NativeWorldResources::Material::Shader() const {
    if (!material_) return nullptr;
    auto scope = Enter();
    if (auto *shader = material_->GetSupportedShader()) return shader;
    // A material made from a model (a car skin over SportCarSkin) draws the
    // model's shader; its custom material only supplies the bitmaps.
    auto *model = material_->ModelMaterial();
    auto *shader = model ? model->GetSupportedShader() : nullptr;
    if (!shader && std::getenv("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
        std::fprintf(stderr, "material-without-shader model=%p custom=%p modelShader=%p index=%lu modelIndex=%lu modelFid=%p\n",
                static_cast<void *>(model), static_cast<void *>(material_->CustomMaterial()), static_cast<void *>(shader),
                material_->GetSupportedDeviceMatIndex(), model ? model->GetSupportedDeviceMatIndex() : 0ul,
                model ? static_cast<void *>(model->fid) : nullptr);
    return shader;
}
NativeWorldResources::Material NativeWorldResources::LoadMaterial(std::string_view path, std::string *error) const {
    if (error) error->clear();
    try {
        auto scope = Enter();
        auto *fid = state_->engine.GetLocationData()->FindFid(CFastStringInt(SStringParam(path)), 1,
                                                            CSystemFids::FindWay_ChildrenOnly);
        if (!fid) throw std::runtime_error("Missing native world material: " + std::string(path));
        // LoadNode owns parameterized cache selection. A filename alone cannot
        // distinguish the day/night/custom graphs that this owner retains.
        CMwNod *raw = nullptr;
        fid->LoadNode(raw);
        CMwNodRef<CMwNod> loaded(raw);
        auto *material = dynamic_cast<CPlugMaterial *>(raw);
        if (!material) throw std::runtime_error("Native world resource is not a material: " + std::string(path));
        material->GetSupportedShader();
        state_->materials.emplace(material, CMwNodRef<CPlugMaterial>(material));
        return Material(state_, material);
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return {};
    }
}
std::unique_ptr<AuthoredShaderGpu> NativeWorldResources::CreateGeneratedGpu(
        bool pixel, std::string text) const {
    auto scope = Enter();
    auto file = state_->CreateGpu(pixel ? 0x09077000u : 0x09076000u, nullptr, state_->options.parameters);
    std::unique_ptr<AuthoredShaderGpu> gpu(dynamic_cast<AuthoredShaderGpu *>(file.get()));
    if (!gpu) return {};
    file.release();
    gpu->SetSourceText(std::move(text));
    return gpu;
}
NativeWorldResources::Material NativeWorldResources::WrapShader(CPlugShader &shader) const {
    auto scope = Enter();
    CMwNodRef<CPlugMaterial> material(new CPlugMaterial(&shader));
    material->GetSupportedShader();
    state_->materials.emplace(material.Get(), material);
    return Material(state_, material.Get());
}

NativeWorldResources::Material NativeWorldResources::ReloadWithParameter(CPlugShader &source, const char *parameter,
                                                                        u32 value) const {
    auto scope = Enter();
    if (source.fid == nullptr) return {};
    CSystemFidParameters parameters(source.fid->Parameters());
    parameters.AddParam(CSystemFidParameters::SParam_Id(CMwId::CreateFromLocalName(parameter), value,
                                                        AnyAssetAudience(), 0));
    CMwNodRef<CPlugShaderApply> reloaded;
    {
        CSystemFidParameters::Scope parameterScope(parameters, 1);
        reloaded = state_->ReloadShadow(source.fid, state_->shadows.globals);
    }
    if (!reloaded || reloaded.Get() == &source) return {};
    return WrapShader(*reloaded);
}

NativeWorldResources::Material NativeWorldResources::LoadShaderMaterial(
        std::string_view path, std::string *error) const {
    if (error) error->clear();
    try {
        auto scope = Enter();
        auto *fid = state_->engine.GetLocationData()->FindFid(CFastStringInt(SStringParam(path)), 1,
                CSystemFids::FindWay_ChildrenOnly);
        if (!fid) throw std::runtime_error("Missing particle shader: " + std::string(path));
        CMwNod *raw = nullptr;
        fid->LoadNode(raw);
        if (!raw && std::getenv("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr) {
            try {
                CSystemArchiveNod::LoadFromFid(raw, fid, CSystemArchiveNod::Archive_Default);
            } catch (const std::exception &failure) {
                std::fprintf(stderr, "shader-load %s failed: %s\n", std::string(path).c_str(), failure.what());
            }
        }
        CMwNodRef<CMwNod> loaded(raw);
        auto *shader = dynamic_cast<CPlugShader *>(raw);
        if (!shader) throw std::runtime_error("Particle resource is not a shader: " + std::string(path) + " (" +
                (raw ? typeid(*raw).name() : "nothing loaded") + ")");
        CMwNodRef<CPlugMaterial> material(new CPlugMaterial(shader));
        material->GetSupportedShader();
        state_->materials.emplace(material.Get(), material);
        return Material(state_, material.Get());
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return {};
    }
}

bool NativeWorldResources::IsSource(CSystemFid *fid, std::string_view path) const {
    if (!fid || path.empty()) return false;
    auto scope = Enter();
    auto *source = state_->engine.GetLocationData()->FindFid(CFastStringInt(SStringParam(path)), 0,
                                                           CSystemFids::FindWay_ChildrenOnly);
    return source && fid->ParametrizedGetLoadableFid() == source->ParametrizedGetLoadableFid();
}
bool NativeWorldResources::IsSelectedSource(CSystemFid *fid, std::string_view path) const {
    if (!fid || path.empty() || path.find('\0') != std::string_view::npos) return false;
    auto scope = Enter();
    const std::string selected(path);
    auto *source = fid->ParametrizedGetLoadableFid();
    for (const auto &mount : state_->sources)
        if (mount->IsSelectedSource(source, selected.c_str())) return true;
    return false;
}
CWorldShaderSamplerCache &NativeWorldResources::SamplerCache() const { return state_->samplers; }
CWorldShaderShadowCache &NativeWorldResources::ShadowCache() const { return state_->shadows; }
CPlugShaderApply *NativeWorldResources::CreateShadowShader(CPlugShader &owner, u32 context, CPlugShader &source,
        const CWorldShaderShadowCache::SVolume &volume, const CWorldShaderShadowCache::SViewport &viewport) const {
    auto scope = Enter();
    auto loading = viewport;
    loading.reload = [state = state_](CSystemFid *fid, const CWorldShaderShadowCache::SGlobals &globals) {
        return state->ReloadShadow(fid, globals);
    };
    const bool ready = state_->shadows.Create(owner, context, source, volume, loading);
    state_->options.parameters.shadowQuality = state_->shadows.globals.shadowQuality;
    state_->options.parameters.shadowDichotomyCount = state_->shadows.globals.shadowDichotomyCount;
    state_->options.shadowQuality = state_->shadows.globals.shadowQuality;
    return ready ? state_->shadows.Get(owner, context) : nullptr;
}

} // namespace foreverviewer
