#include <cstdlib>
#include <foreverviewer/embed.h>

#include <forevervalidator/camera.h>
#include <forevervalidator/experimental/physics_sandbox.h>
#include <forevervalidator/native.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <utility>

#include "app/embed/embed_internal.h"
#include "app/viewer/renderer.h"
#include "app/viewer/parity_display.h"
#include "app/viewer/installed_user_content.h"
#include "app/viewer/render_camera.h"
#include "app/viewer/standalone_lightmap_cache.h"
#include "format/config/system_config_display_gbx_reader.h"
#include "platform/native/native_system_file_operations.h"

namespace foreverviewer::embed {

namespace detail {

fv::MapEnvironment ToMapEnvironment(Environment environment) {
    switch (environment) {
    case Environment::Alpine: return fv::MapEnvironment::Alpine;
    case Environment::Speed: return fv::MapEnvironment::Speed;
    case Environment::Rally: return fv::MapEnvironment::Rally;
    case Environment::Island: return fv::MapEnvironment::Island;
    case Environment::Coast: return fv::MapEnvironment::Coast;
    case Environment::Bay: return fv::MapEnvironment::Bay;
    case Environment::Stadium: return fv::MapEnvironment::Stadium;
    }
    return fv::MapEnvironment::Unknown;
}

fv::VehicleModel ToVehicleModel(Vehicle vehicle) {
    switch (vehicle) {
    case Vehicle::SnowCar: return fv::VehicleModel::SnowCar;
    case Vehicle::DesertCar: return fv::VehicleModel::DesertCar;
    case Vehicle::RallyCar: return fv::VehicleModel::RallyCar;
    case Vehicle::IslandCar: return fv::VehicleModel::IslandCar;
    case Vehicle::CoastCar: return fv::VehicleModel::CoastCar;
    case Vehicle::BayCar: return fv::VehicleModel::BayCar;
    case Vehicle::StadiumCar: return fv::VehicleModel::StadiumCar;
    }
    return fv::VehicleModel::Unknown;
}

std::optional<Environment> FromMapEnvironment(
        fv::MapEnvironment environment) {
    switch (environment) {
    case fv::MapEnvironment::Alpine: return Environment::Alpine;
    case fv::MapEnvironment::Speed: return Environment::Speed;
    case fv::MapEnvironment::Rally: return Environment::Rally;
    case fv::MapEnvironment::Island: return Environment::Island;
    case fv::MapEnvironment::Coast: return Environment::Coast;
    case fv::MapEnvironment::Bay: return Environment::Bay;
    case fv::MapEnvironment::Stadium: return Environment::Stadium;
    default: return std::nullopt;
    }
}

std::optional<Vehicle> FromVehicleModel(fv::VehicleModel vehicle) {
    switch (vehicle) {
    case fv::VehicleModel::SnowCar: return Vehicle::SnowCar;
    case fv::VehicleModel::DesertCar: return Vehicle::DesertCar;
    case fv::VehicleModel::RallyCar: return Vehicle::RallyCar;
    case fv::VehicleModel::IslandCar: return Vehicle::IslandCar;
    case fv::VehicleModel::CoastCar: return Vehicle::CoastCar;
    case fv::VehicleModel::BayCar: return Vehicle::BayCar;
    case fv::VehicleModel::StadiumCar: return Vehicle::StadiumCar;
    default: return std::nullopt;
    }
}

const char *EnvironmentPackName(Environment environment) {
    switch (environment) {
    case Environment::Alpine: return "Alpine";
    case Environment::Speed: return "Speed";
    case Environment::Rally: return "Rally";
    case Environment::Island: return "Island";
    case Environment::Coast: return "Coast";
    case Environment::Bay: return "Bay";
    case Environment::Stadium: return "Stadium";
    }
    return "";
}

const char *VehiclePackName(Vehicle vehicle) {
    switch (vehicle) {
    case Vehicle::SnowCar: return "Alpine";
    case Vehicle::DesertCar: return "Speed";
    case Vehicle::RallyCar: return "Rally";
    case Vehicle::IslandCar: return "Island";
    case Vehicle::CoastCar: return "Coast";
    case Vehicle::BayCar: return "Bay";
    case Vehicle::StadiumCar: return "Stadium";
    }
    return "";
}

bool ReadFileBytes(const std::filesystem::path &path,
                   std::vector<std::uint8_t> *bytes) {
    if (path.empty()) return false;
    // Through the path, so Windows opens Unicode names.
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    bytes->assign(std::istreambuf_iterator<char>(input),
                  std::istreambuf_iterator<char>());
    return !input.bad();
}

void CacheKey::Bytes(const void *data, std::size_t size) {
    const auto *bytes = static_cast<const std::uint8_t *>(data);
    for (std::size_t index = 0u; index < size; ++index) {
        hash_ = (hash_ ^ bytes[index]) * 0x100000001b3ull;
    }
}

void CacheKey::Text(const std::string &text) {
    U64(text.size());
    Bytes(text.data(), text.size());
}

void CacheKey::U64(std::uint64_t value) { Bytes(&value, sizeof value); }

std::string CacheKey::FileName() const {
    char name[32];
    std::snprintf(name, sizeof name, "%016llx.fvlm",
                  static_cast<unsigned long long>(hash_));
    return name;
}

void AddPackIdentity(CacheKey &key, const assets::Provider &files) {
    for (const assets::FileInfo &pack : assets::PackIdentity(files)) {
        key.Text(pack.path);
        key.U64(pack.size);
        key.U64(pack.stamp);
    }
}

namespace {

std::optional<fv::config::SystemConfigDisplay> DecodeSystemDisplay(
        const std::vector<std::uint8_t> &bytes) {
    fv::config::SystemConfigDisplay display;
    std::string error;
    if (!fv::config::DecodeSystemConfigDisplayGbx(
                bytes.data(), bytes.size(), &display, &error)) {
        return std::nullopt;
    }
    return display;
}

}  // namespace

bool OpenGameFiles(const Options &options, std::shared_ptr<const assets::Provider> *files,
                   std::string *gameData, std::string *error) {
    *files = options.assets;
    gameData->clear();
    if (!*files) {
        assets::Install overrides;
        overrides.gameData = std::filesystem::u8path(options.gameDataDirectory);
        std::string findError;
        const std::optional<assets::Install> install = assets::FindInstall(
                std::filesystem::u8path(options.packDirectory), &findError,
                &overrides);
        if (!install) {
            if (error != nullptr) *error = findError;
            return false;
        }
        *gameData = install->gameData.u8string();
        *files = assets::OpenInstall(*install);
        if (!options.downloadDirectory.empty()) {
            assets::Install downloads;
            downloads.downloads =
                    std::filesystem::u8path(options.downloadDirectory);
            *files = assets::Layer({assets::OpenInstall(downloads), *files});
        }
    } else if (!options.gameDataDirectory.empty()) {
        *gameData = options.gameDataDirectory;
    }
    return true;
}

bool OpenInstallation(const Options &options, Installation *installation,
                      std::string *error) {
    const auto fail = [error](std::string message) {
        if (error != nullptr) *error = std::move(message);
        return false;
    };
    std::shared_ptr<const assets::Provider> files;
    std::string gameData;
    if (!OpenGameFiles(options, &files, &gameData, error)) return false;
    fv::Result<fv::AssetSource> packs = assets::PackAssetSource(files);
    if (!packs) {
        return fail("installed packs could not be opened: " +
                    packs.Error().diagnostic);
    }
    // The player's profile; an install without one (never started) gets
    // the parity target's settings, which pin everything that renders.
    std::vector<std::uint8_t> displayConfig;
    std::optional<fv::config::SystemConfigDisplay> display;
    if (::foreverviewer::ReadFileBytes(ResolveUserContent(
                              *files, "Config\\Default.SystemConfig.Gbx"),
                      &displayConfig)) {
        display = DecodeSystemDisplay(displayConfig);
        if (!display) {
            return fail("the player's display config could not be decoded");
        }
    } else {
        display.emplace();
    }
    ApplyParityDisplayTarget(*display);
    // FOREVERVIEWER_TREE_ALWAYS_HQ=0|1 (measurements): the TreeAlwaysHq a
    // reference game ran with.
    if (const char *treeHq = std::getenv("FOREVERVIEWER_TREE_ALWAYS_HQ"))
        display->treeAlwaysHighQuality = std::atoi(treeHq) != 0;
    tmnf::platform::InstallNativeSystemFileOperations();
    installation->assets.emplace(std::move(packs).Value());
    installation->files = files;
    installation->gameDataDirectory = gameData;
    installation->displayConfig = std::move(displayConfig);
    installation->renderDevice = NativeConfiguredRenderDevice(display->shaderQuality);
    sandbox::PhysicsSandboxOptions &sandboxOptions =
            installation->sandboxOptions;
    sandboxOptions = {};
    sandboxOptions.backend = fv::SimulationBackend::Reference;
    sandboxOptions.gameDataDirectory = gameData;
    sandboxOptions.readGameData = assets::GameDataReaderOf(files);
    sandboxOptions.treeAlwaysHighQuality = display->treeAlwaysHighQuality;
    // The race HUD shows the race's figure messages.
    sandboxOptions.stuntFigureMessages = true;
    sandboxOptions.fixedAdvertisingEnabled = display->AdvertisingEnabled();
    // Vulkan devices support the occlusion queries this gates.
    sandboxOptions.advertisingOcclusionQueriesSupported = true;
    return true;
}

std::string SandboxErrorText(const sandbox::PhysicsSandboxError &error) {
    std::string text = error.diagnostic;
    if (!error.validationError.diagnostic.empty()) {
        text += ": " + error.validationError.diagnostic;
    }
    return text;
}

namespace {

Vec3 Subtract(const Vec3 &a, const Vec3 &b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

Vec3 Cross(const Vec3 &a, const Vec3 &b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z,
            a.x * b.y - a.y * b.x};
}

Vec3 Normalize(const Vec3 &v) {
    const float length = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return length > 0.0f ? Vec3{v.x / length, v.y / length, v.z / length}
                         : v;
}

}  // namespace

// Native camera poses keep a camera-to-world basis whose columns are
// right, up, and forward (TMUF's camera looks down +Z), stored row-major.
RenderCameraOutput ToRenderCamera(const Camera &camera) {
    const Vec3 forward = Normalize(Subtract(camera.target, camera.position));
    const Vec3 right = Normalize(Cross(camera.up, forward));
    const Vec3 up = Cross(forward, right);
    RenderCameraOutput output;
    output.transform.position = {camera.position.x, camera.position.y,
                                 camera.position.z};
    output.nativeBasis = {{right.x, up.x, forward.x,
                           right.y, up.y, forward.y,
                           right.z, up.z, forward.z}};
    // Quaternion of the same rotation, for consumers of the public form.
    const float m00 = right.x, m01 = up.x, m02 = forward.x;
    const float m10 = right.y, m11 = up.y, m12 = forward.y;
    const float m20 = right.z, m21 = up.z, m22 = forward.z;
    fv::camera::Quaternion q;
    const float trace = m00 + m11 + m22;
    if (trace > 0.0f) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        q = {0.25f * s, (m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s};
    } else if (m00 > m11 && m00 > m22) {
        const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        q = {(m21 - m12) / s, 0.25f * s, (m01 + m10) / s, (m02 + m20) / s};
    } else if (m11 > m22) {
        const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        q = {(m02 - m20) / s, (m01 + m10) / s, 0.25f * s, (m12 + m21) / s};
    } else {
        const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        q = {(m10 - m01) / s, (m02 + m20) / s, (m12 + m21) / s, 0.25f * s};
    }
    output.transform.rotation = q;
    output.lens.fieldOfViewDegrees = camera.verticalFovDegrees;
    output.lens.nearClipDistance = camera.nearClip;
    output.lens.farClipDistance = camera.farClip;
    return output;
}

}  // namespace detail

using namespace detail;

namespace {

bool SameScene(const Scene &a, const Scene &b) {
    const auto sameBlock = [](const Block &x, const Block &y) {
        return x.name == y.name && x.x == y.x && x.y == y.y && x.z == y.z &&
               x.direction == y.direction && x.variant == y.variant &&
               x.ground == y.ground;
    };
    return a.name == b.name && a.environment == b.environment &&
           a.vehicle == b.vehicle && a.mood == b.mood && a.size == b.size &&
           a.decoration == b.decoration &&
           a.lightMapAtlasLimit == b.lightMapAtlasLimit &&
           a.lightMapShadowScale == b.lightMapShadowScale &&
           std::equal(a.blocks.begin(), a.blocks.end(), b.blocks.begin(),
                      b.blocks.end(), sameBlock);
}

}  // namespace

std::filesystem::path Renderer::Impl::LightMapCachePath(
        const Scene &scene) const {
    if (options.cacheDirectory.empty()) return {};
    CacheKey key;
    key.U64(StandaloneLightMapCacheVersion);
    key.Text(scene.name);
    key.U64(static_cast<std::uint64_t>(scene.environment));
    key.U64(static_cast<std::uint64_t>(scene.vehicle));
    key.Text(scene.mood);
    key.U64(scene.decoration ? 1u : 0u);
    for (const std::uint32_t extent : scene.size) key.U64(extent);
    for (const Block &block : scene.blocks) {
        key.Text(block.name);
        key.U64(block.x);
        key.U64(block.y);
        key.U64(block.z);
        key.U64(block.direction);
        key.U64(block.variant);
        key.U64(block.ground ? 1u : 0u);
    }
    key.U64(scene.lightMapAtlasLimit);
    key.Bytes(&scene.lightMapShadowScale, sizeof scene.lightMapShadowScale);
    key.Bytes(displayConfigBytes.data(), displayConfigBytes.size());
    key.Text("parity-pc3-high-no-aa-no-motion-blur-v1");
    AddPackIdentity(key, *files);
    return std::filesystem::path(options.cacheDirectory) / key.FileName();
}

Renderer::Renderer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Renderer::~Renderer() = default;

std::unique_ptr<Renderer> Renderer::Create(const Options &options,
                                           std::string *error) {
    Installation installation;
    if (!OpenInstallation(options, &installation, error)) return nullptr;
    const CPlugMaterial::DeviceScope deviceScope(installation.renderDevice);
    sandbox::PhysicsSandboxResult<sandbox::MapSceneLoader> created =
            sandbox::MapSceneLoader::Create(std::move(*installation.assets),
                                            installation.sandboxOptions);
    if (!created) {
        if (error != nullptr) {
            *error = "scene builder could not be created: " +
                     created.Error().diagnostic;
        }
        return nullptr;
    }
    return std::unique_ptr<Renderer>(new Renderer(std::make_unique<Impl>(
            std::move(created).Value(), options,
            std::move(installation.files),
            std::move(installation.displayConfig), installation.renderDevice)));
}

void Renderer::SetGpu(vk::Gpu &gpu) { impl_->options.gpu = &gpu; }

bool Renderer::PrepareScene(const Scene &scene, std::string *error) {
    const CPlugMaterial::DeviceScope deviceScope(impl_->renderDevice);
    impl_->prepared.reset();
    sandbox::PhysicsSandboxAuthoredScene authored;
    authored.name = scene.name;
    authored.environment = ToMapEnvironment(scene.environment);
    authored.vehicle = ToVehicleModel(scene.vehicle);
    authored.mood = scene.mood;
    authored.size = scene.size;
    authored.decoration = scene.decoration;
    authored.blocks.reserve(scene.blocks.size());
    for (const Block &block : scene.blocks) {
        authored.blocks.push_back({block.name, block.x, block.y, block.z,
                                   block.direction, block.variant,
                                   block.ground});
    }
    sandbox::PhysicsSandboxResult<sandbox::MapSceneView> loaded =
            impl_->scenes.LoadAuthored(authored);
    if (!loaded) {
        if (error != nullptr) {
            *error = loaded.Error().diagnostic;
            if (!loaded.Error().validationError.diagnostic.empty()) {
                *error += ": " + loaded.Error().validationError.diagnostic;
            }
        }
        return false;
    }
    // The renderer adjusts the scene for the mood as it uploads; the loader
    // keeps no reference, which spares a copy of its decoded textures.
    sandbox::MapSceneView view = std::move(loaded).Value();
    sandbox::PhysicsSandboxStateView state = sandbox::RestingStateView(view);
    impl_->prepared = Impl::Prepared{scene, std::move(state),
                                     std::move(view.renderScene),
                                     std::move(view.collisionTriangles)};
    return true;
}

bool Renderer::LoadScene(const Scene &scene, std::string *error) {
    const CPlugMaterial::DeviceScope deviceScope(impl_->renderDevice);
    if (!impl_->prepared || !SameScene(impl_->prepared->scene, scene)) {
        if (!PrepareScene(scene, error)) return false;
    }
    Impl::Prepared prepared = std::move(*impl_->prepared);
    impl_->prepared.reset();
    // A renderer uploads one scene for its lifetime; a new scene starts from
    // a fresh renderer on the same device.
    impl_->race.reset();
    impl_->renderer.reset();
    auto renderer = std::make_unique<::foreverviewer::Renderer>();
    renderer->SetParityDisplayTarget();
    renderer->SetHudEnabled(false);
    renderer->SetLocalVehicleVisible(true);
    renderer->SetScenePrestartDurationMs(0u);
    renderer->SetLightMapCachePath(impl_->LightMapCachePath(scene));
    renderer->SetLightMapBakeThreadCount(impl_->options.lightingThreads);
    renderer->SetLightMapBakeInBackground(impl_->options.lightingInBackground);
    renderer->SetLightMapAtlasLimit(scene.lightMapAtlasLimit);
    renderer->SetLightMapShadowExtentScale(scene.lightMapShadowScale);
    UseGpuCaches(impl_->options.gpu, impl_->options.cacheDirectory);
    std::string rendererError = "no device (Options::gpu)";
    if (impl_->options.gpu == nullptr ||
        !renderer->OpenExternal(*impl_->options.gpu, &rendererError) ||
        !renderer->UploadScene(std::move(prepared.renderScene),
                               *impl_->files,
                               EnvironmentPackName(scene.environment),
                               VehiclePackName(scene.vehicle),
                               prepared.state.mapMood, scene.name,
                               std::string(), std::string(), std::string(),
                               std::string(), std::string(), &rendererError)) {
        if (error != nullptr) *error = rendererError;
        return false;
    }
    impl_->options.gpu->Vulkan().SaveCaches();
    impl_->renderer = std::move(renderer);
    impl_->state = std::move(prepared.state);
    impl_->collision = std::move(prepared.collision);
    impl_->previousTimeSeconds.reset();
    return true;
}

bool Renderer::HasCachedLighting(const Scene &scene) const {
    const std::filesystem::path path = impl_->LightMapCachePath(scene);
    std::error_code error;
    return !path.empty() && std::filesystem::is_regular_file(path, error);
}

bool Renderer::LightingPending() const {
    return impl_->renderer && impl_->renderer->LightMapBakePending();
}

void Renderer::SetVehiclePose(const Vec3 &position, const Quat &rotation) {
    auto &car = impl_->state.car;
    car.position = {position.x, position.y, position.z};
    car.rotationW = rotation.w;
    car.rotationX = rotation.x;
    car.rotationY = rotation.y;
    car.rotationZ = rotation.z;
    car.corpusRotation.reset();
}

void Renderer::SetVehicleVisible(bool visible) {
    if (impl_->renderer) impl_->renderer->SetLocalVehicleVisible(visible);
}

bool Renderer::SurfaceHeight(float x, float z, float fromY,
                             float *height) const {
    bool found = false;
    float best = 0.0f;
    for (const auto &triangle : impl_->collision) {
        const auto &a = triangle.a;
        const auto &b = triangle.b;
        const auto &c = triangle.c;
        // Barycentric coordinates of (x, z) in the triangle's ground plan.
        const float denominator =
                (b.z - c.z) * (a.x - c.x) + (c.x - b.x) * (a.z - c.z);
        if (denominator == 0.0f) continue;
        const float u =
                ((b.z - c.z) * (x - c.x) + (c.x - b.x) * (z - c.z)) /
                denominator;
        const float v =
                ((c.z - a.z) * (x - c.x) + (a.x - c.x) * (z - c.z)) /
                denominator;
        const float w = 1.0f - u - v;
        if (u < 0.0f || v < 0.0f || w < 0.0f) continue;
        const float y = u * a.y + v * b.y + w * c.y;
        if (y <= fromY && (!found || y > best)) {
            best = y;
            found = true;
        }
    }
    if (found && height != nullptr) *height = best;
    return found;
}

void Renderer::Render(const Camera &camera, const Target &target,
                      double timeSeconds) {
    if (!impl_->renderer || target.width <= 0 || target.height <= 0) {
        return;
    }
    ::foreverviewer::Renderer &renderer = *impl_->renderer;
    const double clampedTime = std::max(0.0, timeSeconds);
    const auto timeMs = static_cast<std::uint64_t>(std::min(
            clampedTime * 1000.0,
            static_cast<double>(std::numeric_limits<std::int32_t>::max())));
    sandbox::PhysicsSandboxStateView &state = impl_->state;
    state.timeMs = timeMs;
    state.racePresentationTimeMs = static_cast<std::int32_t>(timeMs);
    const float frameDelta = impl_->previousTimeSeconds
            ? static_cast<float>(std::max(
                      0.0, clampedTime - *impl_->previousTimeSeconds))
            : 0.0f;
    impl_->previousTimeSeconds = clampedTime;

    const RenderCameraOutput renderCamera = ToRenderCamera(camera);
    renderer.SetExternalTarget(target.image, target.width,
                               target.height);
    renderer.SetAnimationClock(clampedTime);
    renderer.SetPresentationFrameDeltaSeconds(frameDelta);
    renderer.SetRaceHudPresentationTimeMs(
            static_cast<std::uint32_t>(timeMs));
    renderer.ObserveState(state);
    renderer.PublishFlarePresentation(renderCamera, state,
                                      static_cast<double>(timeMs));
    renderer.UpdateShaderFunctions(static_cast<std::uint32_t>(timeMs));
    renderer.Draw(renderCamera, state, nullptr, &state, true, true, &state);
}

bool Renderer::ReadPixels(std::vector<unsigned char> *rgbTopDown, int *width,
                          int *height, std::string *error) const {
    if (!impl_->renderer) {
        if (error != nullptr) *error = "no scene is loaded";
        return false;
    }
    return impl_->renderer->ReadFramePixels(rgbTopDown, width, height, error);
}

}  // namespace foreverviewer::embed
