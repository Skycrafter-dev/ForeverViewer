#include "app/viewer/camera_profile_argument.h"
#include "app/viewer/parity_display.h"
#include "app/viewer/capture_camera_argument.h"
#include "app/viewer/capture_presentation_history.h"
#include "app/viewer/encoder/encoder_args.h"
#include "app/viewer/renderer.h"
#include "app/vk/device.h"
#include "app/viewer/installed_user_content.h"
#include "app/viewer/presentation_state.h"
#include "app/viewer/scene_adapter_time.h"
#include "app/viewer/starting_vehicle_pose.h"
#include "app/viewer/video_capture.h"
#include "app/viewer/vehicle_particle_emitter_state.h"
#include "app/viewer/vehicle_particle_random.h"
#include "app/viewer/vehicle_particle_timeline.h"
#include "app/viewer/vehicle_particle_presentation_history.h"
#include "platform/native/native_system_file_operations.h"

#include <forevervalidator/camera.h>
#include <forevervalidator/experimental/physics_sandbox.h>
#include <forevervalidator/native.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "format/config/player_profile_gbx_reader.h"
#include "format/config/system_config_display_gbx_reader.h"
#include "app/viewer/native_render_device.h"
#include "format/replay/replay_file.h"
#include "engine/core/gm_types.h"

namespace fv = forevervalidator;
namespace camera = forevervalidator::camera;
namespace sandbox = forevervalidator::experimental;
namespace encoder = foreverviewer::encoder;

using foreverviewer::CameraVehicle;
using foreverviewer::CountdownCameraVehicle;
using foreverviewer::PresentedCameraVehicle;
using foreverviewer::InterpolatePresentationState;
using foreverviewer::IntersectScene;
using foreverviewer::LocalSceneAdapterTimeMs;
using foreverviewer::SynchronizeVehiclePresentation;
using foreverviewer::SynchronizeVehicleWheelAnimation;

namespace {

// Compiled programs and pipelines persist here across runs:
// FOREVERVIEWER_GPU_CACHE, else the user's cache folder.
std::string GpuCacheDirectory() {
    if (const char *directory = std::getenv("FOREVERVIEWER_GPU_CACHE")) return directory;
#ifdef _WIN32
    if (const char *local = std::getenv("LOCALAPPDATA")) {
        return (std::filesystem::path(local) / "ForeverViewer" / "vulkan").string();
    }
#else
    if (const char *cache = std::getenv("XDG_CACHE_HOME"); cache != nullptr && *cache != '\0') {
        return (std::filesystem::path(cache) / "foreverviewer" / "vulkan").string();
    }
    if (const char *home = std::getenv("HOME")) {
        return (std::filesystem::path(home) / ".cache" / "foreverviewer" / "vulkan").string();
    }
#endif
    return {};
}

struct Arguments {
    std::string replayPath;
    // Empty: the first install assets::FindDefaultInstall finds.
    std::string pakDirectory;
    std::string downloadDirectory;
    std::optional<camera::RaceCameraProfile> cameraProfile;
    std::optional<std::uint32_t> cameraModeIndex;
    std::string capturePath;
    std::optional<foreverviewer::RenderCameraOutput> captureCamera;
    std::optional<foreverviewer::CaptureCameraHistory> captureCameraHistory;
    std::int64_t captureTimeMs = 5000;
    std::optional<int> width;
    std::optional<int> height;
    std::string videoPath;
    std::string videoFramesDir;
    int videoFps = 60;
    bool videoWebm = false;
    std::string videoEncoder;   // empty = auto (probe GPU, fall back to CPU)
    std::optional<std::uint32_t> particleRandomStateBeforeFirstBirth;
    std::optional<std::vector<foreverviewer::VehicleParticleRandomBirthState>>
            particleRandomStatesBeforeBirth;
    std::optional<std::vector<std::pair<std::uint64_t, std::uint32_t>>>
            particleRandomBirthStateOverrides;
    std::optional<foreverviewer::VehicleParticleLightFromMapColors>
            particleLightFromMapColors;
    std::vector<std::uint64_t> particlePresentationTimesMs;
    std::optional<std::vector<foreverviewer::VehicleParticlePresentationSample>>
            particlePresentationHistory;
    std::vector<std::pair<std::uint64_t, float>> presentationFrameDeltasSeconds;
    std::vector<foreverviewer::CapturePresentationVehicleStateClock>
            presentationVehicleStateTimesMs;
    std::vector<foreverviewer::CapturePresentationPause> presentationPauses;
    std::vector<std::pair<std::uint64_t, std::uint64_t>>
            particlePresentationEngineTimesMs;
    std::optional<std::uint32_t> particlePresentationEnginePhaseMs;
    bool hudEnabled = true;
    bool overlay = false;
    bool vsync = true;
    bool diagnostics = false;
};

void PrintUsage(const char *program) {
    std::cerr << "Usage: " << program
              << " [--pak-dir PATH] [--downloads PATH] [--camera 1|2|3|race|race2|race3|internal]"
                 " [--capture PATH] [--capture-ms TIME]"
                 " [--capture-camera 'FOV X Y Z BASIS9'|NATIVE_POSE_FILE]"
                 " [--capture-camera-file NATIVE_POSE_FILE]"
                 " [--capture-camera-history NATIVE_HISTORY_FILE]"
                 " [--video PATH] [--video-fps N]"
                 " [--video-codec mp4|webm] [--video-frames-dir DIR]"
                 " [--video-encoder auto|nvenc|vaapi|qsv|amf|libx264]"
                 " [--particle-random-state-before-first-birth 0x12345678]"
                 " [--particle-random-state-at-call CALL:0x12345678]"
                 " [--particle-random-states-before-birth STREAM]"
                 " [--particle-random-birth-state-overrides STREAM]"
                 " [--particle-light-from-map-colors 0x112233,...]"
                 " [--particle-presentation-ms TIME]..."
                 " [--presentation-frame-delta-seconds RACE:SECONDS]..."
                 " [--presentation-vehicle-state-ms RACE:STATE]..."
                 " [--presentation-paused RACE:INDEX]..."
                 " [--particle-presentation-engine-ms RACE:ENGINE]..."
                 " [--particle-presentation-engine-phase-ms PHASE]"
                 " [--no-hud] [--overlay] [--no-vsync]"
                 " [--width PIXELS --height PIXELS] REPLAY\n";
}

std::optional<Arguments> ParseArguments(int argc, char **argv) {
    Arguments result;
    bool videoOptionsUsed = false;
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        if (argument == "--pak-dir" && index + 1 < argc) {
            result.pakDirectory = argv[++index];
        } else if (argument == "--downloads" && index + 1 < argc) {
            result.downloadDirectory = argv[++index];
        } else if (argument == "--camera" && index + 1 < argc) {
            const std::string_view value = argv[++index];
            result.cameraModeIndex =
                    foreverviewer::ParseRaceCameraModeArgument(value);
            if (result.cameraModeIndex) {
                result.cameraProfile.reset();
            } else {
                result.cameraProfile =
                        foreverviewer::ParseRaceCameraProfileArgument(value);
                if (!result.cameraProfile) return std::nullopt;
            }
        } else if (argument == "--capture" && index + 1 < argc) {
            result.capturePath = argv[++index];
        } else if ((argument == "--capture-camera" || argument == "--capture-camera-file") && index + 1 < argc) {
            if (result.captureCamera) return std::nullopt;
            result.captureCamera = foreverviewer::ReadCaptureCameraArgument(
                    argv[++index], argument == "--capture-camera-file");
            if (!result.captureCamera) return std::nullopt;
        } else if (argument == "--capture-camera-history" && index + 1 < argc) {
            if (result.captureCameraHistory) return std::nullopt;
            std::ifstream history(argv[++index]);
            result.captureCameraHistory = foreverviewer::ReadCaptureCameraHistory(history);
            if (!result.captureCameraHistory) return std::nullopt;
        } else if (argument == "--capture-ms" && index + 1 < argc) {
            try {
                std::size_t consumed = 0u;
                const std::string value = argv[++index];
                result.captureTimeMs = std::stoll(value, &consumed, 10);
                if (consumed != value.size()) {
                    return std::nullopt;
                }
            } catch (...) {
                return std::nullopt;
            }
        } else if (argument == "--no-hud") {
            result.hudEnabled = false;
        } else if (argument == "--overlay") {
            result.overlay = true;
        } else if (argument == "--no-vsync") {
            result.vsync = false;
        } else if ((argument == "--width" || argument == "--height") &&
                   index + 1 < argc) {
            try {
                std::size_t consumed = 0u;
                const std::string value = argv[++index];
                const long parsed = std::stol(value, &consumed, 10);
                if (consumed != value.size() || parsed <= 0 ||
                    parsed > std::numeric_limits<int>::max()) {
                    return std::nullopt;
                }
                (argument == "--width" ? result.width : result.height) =
                        static_cast<int>(parsed);
            } catch (...) {
                return std::nullopt;
            }
        } else if (argument == "--video" && index + 1 < argc) {
            result.videoPath = argv[++index];
        } else if (argument == "--video-fps" && index + 1 < argc) {
            videoOptionsUsed = true;
            try {
                std::size_t consumed = 0u;
                const std::string value = argv[++index];
                const long parsed = std::stol(value, &consumed, 10);
                if (consumed != value.size() || parsed < 1 || parsed > 1000) {
                    return std::nullopt;
                }
                result.videoFps = static_cast<int>(parsed);
            } catch (...) {
                return std::nullopt;
            }
        } else if (argument == "--video-codec" && index + 1 < argc) {
            videoOptionsUsed = true;
            const std::string value = argv[++index];
            if (value == "mp4") {
                result.videoWebm = false;
            } else if (value == "webm") {
                result.videoWebm = true;
            } else {
                return std::nullopt;
            }
        } else if (argument == "--video-frames-dir" && index + 1 < argc) {
            videoOptionsUsed = true;
            result.videoFramesDir = argv[++index];
        } else if (argument == "--video-encoder" && index + 1 < argc) {
            videoOptionsUsed = true;
            result.videoEncoder = argv[++index];
        } else if (argument ==
                           "--particle-random-state-before-first-birth" &&
                   index + 1 < argc) {
            if (result.particleRandomStateBeforeFirstBirth.has_value()) {
                return std::nullopt;
            }
            result.particleRandomStateBeforeFirstBirth =
                    foreverviewer::ParseVehicleParticleRandomState(
                            argv[++index]);
            if (!result.particleRandomStateBeforeFirstBirth.has_value()) {
                return std::nullopt;
            }
        } else if (argument == "--particle-random-state-at-call" &&
                   index + 1 < argc) {
            if (result.particleRandomStateBeforeFirstBirth.has_value()) {
                return std::nullopt;
            }
            result.particleRandomStateBeforeFirstBirth =
                    foreverviewer::ParseVehicleParticleRandomCheckpoint(
                            argv[++index]);
            if (!result.particleRandomStateBeforeFirstBirth.has_value()) {
                return std::nullopt;
            }
        } else if (argument == "--particle-random-states-before-birth" &&
                   index + 1 < argc) {
            if (result.particleRandomStatesBeforeBirth.has_value()) {
                return std::nullopt;
            }
            result.particleRandomStatesBeforeBirth =
                    foreverviewer::ParseVehicleParticleRandomBirthStates(
                            argv[++index]);
            if (!result.particleRandomStatesBeforeBirth.has_value()) {
                return std::nullopt;
            }
        } else if (argument ==
                           "--particle-random-birth-state-overrides" &&
                   index + 1 < argc) {
            if (result.particleRandomBirthStateOverrides.has_value()) {
                return std::nullopt;
            }
            result.particleRandomBirthStateOverrides = foreverviewer::
                    ParseVehicleParticleRandomBirthStateOverrides(
                            argv[++index]);
            if (!result.particleRandomBirthStateOverrides.has_value()) {
                return std::nullopt;
            }
        } else if (argument == "--particle-light-from-map-colors" &&
                   index + 1 < argc) {
            result.particleLightFromMapColors =
                    foreverviewer::ParseVehicleParticleLightFromMapColors(
                            argv[++index]);
            if (!result.particleLightFromMapColors.has_value()) {
                return std::nullopt;
            }
        } else if (argument == "--particle-presentation-history" && index + 1 < argc) {
            if (result.particlePresentationHistory) return std::nullopt;
            std::ifstream input(argv[++index]);
            result.particlePresentationHistory = foreverviewer::
                    ReadVehicleParticlePresentationHistory(input);
            if (!result.particlePresentationHistory) return std::nullopt;
        } else if (argument == "--particle-presentation-ms" &&
                   index + 1 < argc) {
            try {
                std::size_t consumed = 0u;
                const std::string value = argv[++index];
                const unsigned long long parsed = std::stoull(
                        value, &consumed, 10);
                if (consumed != value.size()) return std::nullopt;
                result.particlePresentationTimesMs.push_back(
                        static_cast<std::uint64_t>(parsed));
            } catch (...) {
                return std::nullopt;
            }
        } else if (argument == "--presentation-frame-delta-seconds" &&
                   index + 1 < argc) {
            try {
                const std::string value = argv[++index];
                const std::size_t separator = value.find(':');
                if (separator == std::string::npos ||
                    value.find(':', separator + 1u) != std::string::npos) {
                    return std::nullopt;
                }
                const std::string raceText = value.substr(0u, separator);
                const std::string deltaText = value.substr(separator + 1u);
                if (raceText.empty() || raceText.front() == '-') {
                    return std::nullopt;
                }
                std::size_t raceConsumed = 0u;
                std::size_t deltaConsumed = 0u;
                const std::uint64_t race = std::stoull(
                        raceText, &raceConsumed, 10);
                const float delta = std::stof(deltaText, &deltaConsumed);
                if (raceConsumed != raceText.size() ||
                    deltaConsumed != deltaText.size()) return std::nullopt;
                result.presentationFrameDeltasSeconds.emplace_back(race, delta);
            } catch (...) {
                return std::nullopt;
            }
        } else if (argument == "--presentation-vehicle-state-ms" && index + 1 < argc) {
            const auto clock = foreverviewer::ParseCapturePresentationVehicleStateClock(
                    argv[++index]);
            if (!clock) return std::nullopt;
            result.presentationVehicleStateTimesMs.push_back(*clock);
        } else if (argument == "--presentation-paused" && index + 1 < argc) {
            const auto pause = foreverviewer::ParseCapturePresentationPause(
                    argv[++index]);
            if (!pause) return std::nullopt;
            result.presentationPauses.push_back(*pause);
        } else if (argument == "--particle-presentation-engine-ms" &&
                   index + 1 < argc) {
            try {
                const std::string value = argv[++index];
                const std::size_t separator = value.find(':');
                if (separator == std::string::npos ||
                    value.find(':', separator + 1u) != std::string::npos) {
                    return std::nullopt;
                }
                std::size_t raceConsumed = 0u;
                std::size_t engineConsumed = 0u;
                const std::string raceText = value.substr(0u, separator);
                const std::string engineText = value.substr(separator + 1u);
                const unsigned long long race = std::stoull(
                        raceText, &raceConsumed, 10);
                const unsigned long long engine = std::stoull(
                        engineText, &engineConsumed, 10);
                if (raceConsumed != raceText.size() ||
                    engineConsumed != engineText.size()) {
                    return std::nullopt;
                }
                result.particlePresentationEngineTimesMs.emplace_back(
                        static_cast<std::uint64_t>(race),
                        static_cast<std::uint64_t>(engine));
            } catch (...) {
                return std::nullopt;
            }
        } else if (argument == "--particle-presentation-engine-phase-ms" &&
                   index + 1 < argc) {
            try {
                std::size_t consumed = 0u;
                const std::string value = argv[++index];
                const unsigned long parsed = std::stoul(
                        value, &consumed, 10);
                if (consumed != value.size() || parsed >= 10u) {
                    return std::nullopt;
                }
                result.particlePresentationEnginePhaseMs =
                        static_cast<std::uint32_t>(parsed);
            } catch (...) {
                return std::nullopt;
            }
        } else if (argument == "--diagnostics") {
            result.diagnostics = true;
        } else if (!argument.empty() && argument[0] == '-') {
            return std::nullopt;
        } else if (result.replayPath.empty()) {
            result.replayPath = argument;
        } else {
            return std::nullopt;
        }
    }
    if (result.width.has_value() != result.height.has_value()) {
        return std::nullopt;
    }
    if (result.captureCamera && result.capturePath.empty()) return std::nullopt;
    if (result.particlePresentationHistory &&
        (result.capturePath.empty() || result.captureTimeMs < 0 ||
         result.particlePresentationHistory->back().publishTimeMs >
                static_cast<std::uint64_t>(result.captureTimeMs))) return std::nullopt;
    if (result.captureCameraHistory && result.capturePath.empty() && result.videoPath.empty()) return std::nullopt;
    if (!result.videoPath.empty() && !result.capturePath.empty()) {
        return std::nullopt;
    }
    if (!result.particlePresentationTimesMs.empty() &&
        (result.capturePath.empty() ||
         !std::is_sorted(result.particlePresentationTimesMs.begin(),
                         result.particlePresentationTimesMs.end()) ||
         result.particlePresentationTimesMs.back() >
                 static_cast<std::uint64_t>(std::max<std::int64_t>(
                         result.captureTimeMs, 0)))) {
        return std::nullopt;
    }
    if (!foreverviewer::CapturePresentationPausesMatchHistory(
                result.presentationPauses, result.particlePresentationTimesMs)) {
        return std::nullopt;
    }
    if (!result.presentationVehicleStateTimesMs.empty() &&
        (result.captureTimeMs < 0 ||
         !foreverviewer::CapturePresentationVehicleStateClocksMatchHistory(
                 result.presentationVehicleStateTimesMs,
                 result.particlePresentationTimesMs,
                 static_cast<std::uint64_t>(result.captureTimeMs)))) {
        return std::nullopt;
    }
    if (!result.presentationFrameDeltasSeconds.empty() &&
        (result.captureTimeMs < 0 ||
         !foreverviewer::CapturePresentationFrameDeltasMatchHistory(
                 result.presentationFrameDeltasSeconds,
                 result.particlePresentationTimesMs,
                 static_cast<std::uint64_t>(result.captureTimeMs)))) {
        return std::nullopt;
    }
    if (!std::is_sorted(
                result.particlePresentationEngineTimesMs.begin(),
                result.particlePresentationEngineTimesMs.end()) ||
        std::adjacent_find(
                result.particlePresentationEngineTimesMs.begin(),
                result.particlePresentationEngineTimesMs.end(),
                [](const auto &lhs, const auto &rhs) {
                    return lhs.first == rhs.first;
                }) != result.particlePresentationEngineTimesMs.end() ||
        std::any_of(
                result.particlePresentationEngineTimesMs.begin(),
                result.particlePresentationEngineTimesMs.end(),
                [&result](const auto &value) {
                    return !std::binary_search(
                            result.particlePresentationTimesMs.begin(),
                            result.particlePresentationTimesMs.end(),
                            value.first);
                })) {
        return std::nullopt;
    }
    if (result.videoPath.empty() && videoOptionsUsed) {
        return std::nullopt;
    }
    if (!result.videoPath.empty()) {
        const std::string extension = std::filesystem::path(
                result.videoPath).extension().string();
        if (extension == ".webm" && !result.videoWebm) {
            return std::nullopt;
        }
        if (extension == ".mp4" && result.videoWebm) {
            return std::nullopt;
        }
    }
    return result.replayPath.empty() ? std::nullopt
                                     : std::optional<Arguments>(result);
}

const char *PackName(fv::MapEnvironment environment) {
    switch (environment) {
    case fv::MapEnvironment::Alpine: return "Alpine";
    case fv::MapEnvironment::Speed: return "Speed";
    case fv::MapEnvironment::Rally: return "Rally";
    case fv::MapEnvironment::Island: return "Island";
    case fv::MapEnvironment::Coast: return "Coast";
    case fv::MapEnvironment::Bay: return "Bay";
    case fv::MapEnvironment::Stadium: return "Stadium";
    case fv::MapEnvironment::Unknown: break;
    }
    return nullptr;
}

const char *VehicleProfileModelName(ReplayVehicleModel vehicle) {
    switch (vehicle) {
    case ReplayVehicleModel::SnowCar: return "SnowCar";
    case ReplayVehicleModel::DesertCar: return "American";
    case ReplayVehicleModel::RallyCar: return "Rally";
    case ReplayVehicleModel::IslandCar: return "SportCar";
    case ReplayVehicleModel::CoastCar: return "CoastCar";
    case ReplayVehicleModel::BayCar: return "BayCar";
    case ReplayVehicleModel::StadiumCar: return "StadiumCar";
    case ReplayVehicleModel::Unknown: break;
    }
    return nullptr;
}

const char *VehiclePackName(fv::VehicleModel vehicle) {
    switch (vehicle) {
    case fv::VehicleModel::SnowCar: return "Alpine";
    case fv::VehicleModel::DesertCar: return "Speed";
    case fv::VehicleModel::RallyCar: return "Rally";
    case fv::VehicleModel::IslandCar: return "Island";
    case fv::VehicleModel::CoastCar: return "Coast";
    case fv::VehicleModel::BayCar: return "Bay";
    case fv::VehicleModel::StadiumCar: return "Stadium";
    case fv::VehicleModel::Unknown: break;
    }
    return nullptr;
}

bool ReadFile(const std::filesystem::path &path,
              std::vector<std::uint8_t> *bytes) {
    if (bytes == nullptr) {
        return false;
    }
    std::FILE *file = std::fopen(path.string().c_str(), "rb");
    if (file == nullptr || std::fseek(file, 0, SEEK_END) != 0) {
        if (file != nullptr) std::fclose(file);
        return false;
    }
    const long size = std::ftell(file);
    if (size < 0 || std::fseek(file, 0, SEEK_SET) != 0) {
        std::fclose(file);
        return false;
    }
    try {
        bytes->resize(static_cast<std::size_t>(size));
    } catch (...) {
        std::fclose(file);
        return false;
    }
    const bool read = bytes->empty() ||
            std::fread(bytes->data(), 1u, bytes->size(), file) ==
                    bytes->size();
    std::fclose(file);
    return read;
}

std::optional<forevervalidator::config::SystemConfigDisplay>
LoadSystemDisplay(const foreverviewer::assets::Provider &files) {
    const char *overridePath = std::getenv("FOREVERVIEWER_SYSTEM_CONFIG");
    std::vector<std::uint8_t> bytes;
    const bool read = overridePath != nullptr
            ? ReadFile(std::filesystem::path(overridePath), &bytes)
            : foreverviewer::ReadFileBytes(
                      foreverviewer::ResolveUserContent(
                              files, "Config\\Default.SystemConfig.Gbx"),
                      &bytes);
    forevervalidator::config::SystemConfigDisplay display;
    std::string error;
    // Without a profile (the game never ran) the parity target still pins
    // everything that renders.
    if ((overridePath != nullptr || read) &&
        (!read || !forevervalidator::config::DecodeSystemConfigDisplayGbx(
                          bytes.data(), bytes.size(), &display, &error))) {
        return std::nullopt;
    }
    if (overridePath == nullptr) foreverviewer::ApplyParityDisplayTarget(display);
    return display;
}

struct ActiveProfileVehicleSettings {
    std::string login;
    std::string skinPath;
    std::optional<std::uint32_t> cameraIndex;
};

ActiveProfileVehicleSettings ActiveProfileVehicle(
        const foreverviewer::assets::Provider &files,
        const forevervalidator::config::SystemConfigDisplay &config,
        ReplayVehicleModel replayVehicleModel,
        bool diagnostics) {
    const char *vehicleModel = VehicleProfileModelName(replayVehicleModel);
    if (vehicleModel == nullptr) {
        return {};
    }

    std::string decodeError;
    if (config.activeProfileName.empty()) {
        return {};
    }
    std::string profileName = config.activeProfileName;
    if (const char *forcedProfile =
                std::getenv("FOREVERVIEWER_PROFILE")) {
        profileName = forcedProfile;
    }
    const foreverviewer::assets::GameFile profile =
            foreverviewer::ResolveUserContent(
                    files, "Profiles\\" + profileName +
                                      ".Profile.Gbx");
    std::vector<std::uint8_t> bytes;
    std::vector<forevervalidator::config::PlayerVehicleProfile> vehicles;
    if (profile.empty() || !profile.Read(&bytes)) {
        return {};
    }
    ActiveProfileVehicleSettings settings;
    (void)forevervalidator::config::DecodePlayerProfileLoginGbx(
            bytes.data(), bytes.size(), &settings.login, &decodeError);
    if (!forevervalidator::config::DecodePlayerVehicleProfilesGbx(
                bytes.data(), bytes.size(), &vehicles, &decodeError)) {
        return settings;
    }
    const auto selected = std::find_if(
            vehicles.begin(), vehicles.end(),
            [vehicleModel](const auto &vehicle) {
                return vehicle.vehicleModel == vehicleModel;
            });
    if (selected == vehicles.end()) {
        return settings;
    }
    settings.skinPath = selected->skinPath;
    if (selected->cameraIndex !=
            std::numeric_limits<std::uint32_t>::max()) {
        settings.cameraIndex = selected->cameraIndex;
    }
    if (diagnostics) {
        std::cerr << "active profile vehicle settings profile="
                  << profile.Text() << " model=" << vehicleModel
                  << " skin=" << selected->skinPath << " camera=";
        if (settings.cameraIndex) {
            std::cerr << *settings.cameraIndex;
        } else {
            std::cerr << "default";
        }
        std::cerr << '\n';
    }
    return settings;
}

std::optional<ReplayFile> LoadBestRaceGhost(
        const foreverviewer::assets::Provider &files,
        const std::string &profileLogin,
        const ReplayFile &replay,
        bool diagnostics) {
    const auto &challenge = replay.ChallengeMetadata();
    if (profileLogin.empty() || challenge.mapIdentifier.id.empty() ||
        challenge.playMode == EChallengePlayMode::Shortcut) {
        return std::nullopt;
    }
    const auto path = foreverviewer::ResolveUserContent(
            files, "Tracks\\Replays\\Autosaves\\" +
                    foreverviewer::RaceBestReplayFileName(
                            profileLogin, challenge.mapName));
    std::vector<std::uint8_t> bytes;
    ReplayFile best;
    if (path.empty() || !path.Read(&bytes) ||
        ReadReplayBytes(bytes.data(), bytes.size(), &best) !=
                ReplayFileReadError::Success ||
        !best.CompatibilityMetadata().IsCompatible()) {
        return std::nullopt;
    }
    const auto &identifier = best.ChallengeMetadata().mapIdentifier;
    const auto raceTime = best.InputTimeline().Metadata().raceTimeMs;
    // GhostQuickLoad rejects another map even when its display name collides.
    if (identifier.id != challenge.mapIdentifier.id ||
        identifier.collection != challenge.mapIdentifier.collection ||
        !raceTime || *raceTime <= 0) {
        return std::nullopt;
    }
    foreverviewer::RaceHudComparison comparison{
            static_cast<std::uint32_t>(*raceTime),
            best.GhostArchiveMetadata().checkpointTimesMs};
    if (diagnostics) {
        std::cerr << "race comparison replay=" << path.Text()
                  << " time=" << comparison.raceTimeMs << " checkpoints=";
        for (const auto time : comparison.checkpointTimesMs) {
            std::cerr << time << ',';
        }
        std::cerr << '\n';
    }
    return std::move(best);
}

std::optional<camera::RaceCameraResourceSelection> SelectCamera(
        const camera::RaceCameraEnvironment &environment,
        const std::optional<camera::RaceCameraProfile> &requested,
        const std::optional<std::uint32_t> &requestedModeIndex,
        const std::optional<std::uint32_t> &configuredCollectorIndex) {
    if (requestedModeIndex) {
        return environment.ResourceForCollectorIndex(*requestedModeIndex);
    }
    if (requested) {
        return foreverviewer::SelectExplicitRaceCameraProfile(
                environment, *requested);
    }
    if (configuredCollectorIndex) {
        const auto configured = environment.ResourceForCollectorIndex(
                *configuredCollectorIndex);
        if (configured) {
            return *configured;
        }
    }
    if (const auto installedDefault = environment.DefaultResource()) {
        return *installedDefault;
    }
    if (const auto first = environment.ResourceForCollectorIndex(0u)) {
        return *first;
    }
    for (camera::RaceCameraProfile candidate : {
                 camera::RaceCameraProfile::Race2,
                 camera::RaceCameraProfile::Race3,
                 camera::RaceCameraProfile::Race,
                 camera::RaceCameraProfile::Internal}) {
        if (environment.HasProfile(candidate)) {
            return camera::RaceCameraResourceSelection{
                candidate, environment.ResourceCount(candidate) - 1u,
                0xffffffffu};
        }
    }
    return std::nullopt;
}

void PrintError(const char *stage, const fv::ValidationError &error) {
    std::cerr << stage << ": "
              << (error.diagnostic.empty() ? "operation failed"
                                           : error.diagnostic);
    if (!error.relatedAsset.empty()) {
        std::cerr << " [" << error.relatedAsset << ']';
    }
    std::cerr << '\n';
}

void PrintError(const char *stage, const sandbox::PhysicsSandboxError &error) {
    std::cerr << stage << ": "
              << (error.diagnostic.empty() ? "operation failed"
                                           : error.diagnostic) << '\n';
}

bool ApplyRaceHudPresentationHistoryFromEnvironment(
        foreverviewer::Renderer *renderer) {
    const char *encoded = std::getenv(
            "FOREVERVIEWER_RACE_HUD_PRESENTATION_HISTORY");
    if (encoded == nullptr || *encoded == '\0') return true;
    std::string_view remaining(encoded);
    while (!remaining.empty()) {
        const std::size_t comma = remaining.find(',');
        const std::string_view entry = remaining.substr(0u, comma);
        const std::size_t separator = entry.find(':');
        if (separator == std::string_view::npos || separator == 0u ||
            separator + 1u >= entry.size()) return false;
        try {
            std::size_t raceConsumed = 0u;
            std::size_t clockConsumed = 0u;
            const std::string raceText(entry.substr(0u, separator));
            const std::string clockText(entry.substr(separator + 1u));
            const long raceTime = std::stol(
                    raceText, &raceConsumed, 10);
            const long long interfaceTime = std::stoll(
                    clockText, &clockConsumed, 10);
            if (raceConsumed != raceText.size() ||
                clockConsumed != clockText.size() ||
                raceTime < std::numeric_limits<std::int32_t>::min() ||
                raceTime > std::numeric_limits<std::int32_t>::max()) {
                return false;
            }
            renderer->ObserveRaceHudPresentation(
                    static_cast<std::int32_t>(raceTime), interfaceTime);
        } catch (...) {
            return false;
        }
        if (comma == std::string_view::npos) break;
        remaining.remove_prefix(comma + 1u);
    }
    return true;
}

std::string WindowTitle(
        const std::string &mapName,
        const sandbox::PhysicsSandboxStateView &state) {
    const std::uint64_t minutes = state.timeMs / 60000u;
    const std::uint64_t seconds = (state.timeMs / 1000u) % 60u;
    const std::uint64_t milliseconds = state.timeMs % 1000u;
    char time[32]{};
    std::snprintf(time, sizeof(time), "%02llu:%02llu.%03llu",
                  static_cast<unsigned long long>(minutes),
                  static_cast<unsigned long long>(seconds),
                  static_cast<unsigned long long>(milliseconds));
    return "ForeverViewer - " + mapName + " - " + time;
}

} // namespace

namespace {
int Run(int argc, char **argv);
}  // namespace

int main(int argc, char **argv) {
    // A device lost outside the playback loop (captures, video): reported,
    // with the race benchmark's status.
    try {
        return Run(argc, argv);
    } catch (const foreverviewer::vk::DeviceLost &lost) {
        std::cerr << lost.what() << '\n';
        return 4;
    }
}

namespace {

int Run(int argc, char **argv) {
    const std::optional<Arguments> parsed = ParseArguments(argc, argv);
    if (!parsed) {
        PrintUsage(argv[0]);
        return 2;
    }
    const Arguments &arguments = *parsed;
    // The explicit flag wins over $FOREVERVIEWER_VIDEO_ENCODER; the env
    // value is only consulted for an actual video export.
    std::string videoEncoderChoice = arguments.videoEncoder;
    if (videoEncoderChoice.empty() && !arguments.videoPath.empty()) {
        if (const char *env = std::getenv("FOREVERVIEWER_VIDEO_ENCODER")) {
            videoEncoderChoice = env;
        }
    }
    if (!videoEncoderChoice.empty()) {
        const encoder::ForcedEncoderResolution resolved =
                encoder::ResolveForcedEncoder(videoEncoderChoice);
        if (!resolved.error.empty()) {
            std::cerr << "unknown --video-encoder value '"
                      << videoEncoderChoice << "': " << resolved.error
                      << '\n';
            PrintUsage(argv[0]);
            return 2;
        }
    }
    if (arguments.diagnostics) {
#if defined(_WIN32)
        _putenv_s("FOREVERVIEWER_DIAGNOSTICS", "1");
#else
        setenv("FOREVERVIEWER_DIAGNOSTICS", "1", 1);
#endif
    }
    const fv::ReplayIdentity identity{
            std::filesystem::path(arguments.replayPath).filename().string()};

    fv::Result<fv::AssetBytes> replay =
            fv::ReadNativeReplayFile(arguments.replayPath, identity);
    if (!replay) {
        PrintError("replay loading failed", replay.Error());
        return 3;
    }
    fv::AssetBytes replayBytes = std::move(replay).Value();
    std::string installError;
    const std::optional<foreverviewer::assets::Install> install =
            arguments.pakDirectory.empty()
            ? foreverviewer::assets::FindDefaultInstall(&installError)
            : foreverviewer::assets::FindInstall(
                      std::filesystem::u8path(arguments.pakDirectory), &installError);
    if (!install) {
        std::cerr << installError << '\n';
        return 4;
    }
    std::shared_ptr<const foreverviewer::assets::Provider> gameFiles =
            foreverviewer::assets::OpenInstall(*install);
    if (!arguments.downloadDirectory.empty()) {
        foreverviewer::assets::Install downloads;
        downloads.downloads = std::filesystem::u8path(arguments.downloadDirectory);
        gameFiles = foreverviewer::assets::Layer(
                {foreverviewer::assets::OpenInstall(downloads), gameFiles});
    }
    tmnf::platform::InstallNativeSystemFileOperations();
    fv::Result<fv::AssetSource> assets =
            foreverviewer::assets::PackAssetSource(gameFiles);
    if (!assets) {
        PrintError("pack loading failed", assets.Error());
        return 4;
    }
    sandbox::PhysicsSandboxOptions options;
    options.backend = fv::SimulationBackend::Reference;
    // The race HUD shows the race's figure messages.
    options.stuntFigureMessages = true;
    options.gameDataDirectory = install->gameData.u8string();
    ReplayFile replayMetadata;
    ReplayFileReadError replayMetadataError = ReadReplayBytes(
                        reinterpret_cast<const std::uint8_t *>(
                                replayBytes.data()),
                        replayBytes.size(),
                        &replayMetadata);
    // A track without a replay: the car waits at the start.
    bool trackOnly = false;
    if (replayMetadataError != ReplayFileReadError::Success) {
        ReplayFile track;
        if (ReadChallengeBytes(reinterpret_cast<const std::uint8_t *>(replayBytes.data()),
                               replayBytes.size(), &track) == ReplayFileReadError::Success) {
            replayMetadata = std::move(track);
            replayMetadataError = ReplayFileReadError::Success;
            trackOnly = true;
        }
    }
    if (replayMetadataError != ReplayFileReadError::Success) {
        std::cerr << "replay metadata could not be decoded";
        if (arguments.diagnostics) {
            std::cerr << ": "
                      << ReplayFileReadErrorName(replayMetadataError);
        }
        std::cerr << '\n';
        return 5;
    }
    if (arguments.diagnostics) {
        std::cerr << "replay metadata environment="
                  << ReplayMapEnvironmentName(
                             replayMetadata.MapEnvironment())
                  << " vehicle="
                  << ReplayVehicleModelName(replayMetadata.VehicleModel())
                  << " player="
                  << replayMetadata.GhostArchiveMetadata().playerNickname
                  << " skin="
                  << replayMetadata.GhostArchiveMetadata().vehicleSkinPath
                  << '\n';
        const ReplayGhostTrajectory &trajectory =
                replayMetadata.GhostTrajectory();
        std::cerr << "replay ghost trajectory samples="
                  << trajectory.SampleCount() << " step="
                  << trajectory.FixedStepMs();
        if (!trajectory.Empty()) {
            const GmVec3 &first = trajectory.PositionAt(0u);
            const GmVec3 &last = trajectory.PositionAt(
                    trajectory.SampleCount() - 1u);
            std::cerr << " first=" << first.x << ',' << first.y << ','
                      << first.z << " last=" << last.x << ',' << last.y
                      << ',' << last.z;
        }
        std::cerr << '\n';
    }
    // A track with a mod shows its textures, as the game does.
    gameFiles = foreverviewer::assets::WithTrackMod(
            gameFiles, ReplayMapEnvironmentName(replayMetadata.MapEnvironment()),
            replayMetadata.ChallengeMetadata().modPackPath);
    const foreverviewer::assets::Provider &files = *gameFiles;
    options.readGameData = foreverviewer::assets::GameDataReaderOf(gameFiles);
    const auto systemDisplay = LoadSystemDisplay(files);
    std::optional<CPlugMaterial::DeviceScope> renderDeviceScope;
    if (systemDisplay)
        renderDeviceScope.emplace(foreverviewer::NativeConfiguredRenderDevice(systemDisplay->shaderQuality));
    if (!systemDisplay ||
        systemDisplay->screenWidth >
                static_cast<std::uint32_t>(std::numeric_limits<int>::max()) ||
        systemDisplay->screenHeight >
                static_cast<std::uint32_t>(std::numeric_limits<int>::max())) {
        std::cerr << "active TMUF system display config could not be decoded\n";
        return 10;
    }
    options.treeAlwaysHighQuality = systemDisplay->treeAlwaysHighQuality;
    if (const char *treeHq = std::getenv("FOREVERVIEWER_TREE_ALWAYS_HQ"))
        options.treeAlwaysHighQuality = std::atoi(treeHq) != 0;
    options.fixedAdvertisingEnabled = systemDisplay->AdvertisingEnabled();
    // The required OpenGL core context supports occlusion queries. Native
    // CheckSupportedFormats (0095d6a0) maps this capability to viewport +784.
    options.advertisingOcclusionQueriesSupported = true;
    const ActiveProfileVehicleSettings activeVehicle = ActiveProfileVehicle(
            files, *systemDisplay, replayMetadata.VehicleModel(),
            arguments.diagnostics);
    const auto bestRaceGhost = LoadBestRaceGhost(
            files, activeVehicle.login, replayMetadata,
            arguments.diagnostics);
    // Playing a replay drives the local player's car from the recorded
    // inputs; the replay skin is only used when the profile has no choice.
    std::string vehicleSkinPath = activeVehicle.skinPath;
    if (vehicleSkinPath.empty()) {
        vehicleSkinPath =
                replayMetadata.GhostArchiveMetadata().vehicleSkinPath;
    }
    const foreverviewer::assets::GameFile vehicleSkinArchive =
            foreverviewer::ResolveUserContent(files, vehicleSkinPath);
    for (const char *solidName : {
                 "MainBodyHigh.Solid.Gbx", "MainBody.Solid.Gbx"}) {
        if (!vehicleSkinArchive.empty() &&
            foreverviewer::ExtractZipFile(
                    vehicleSkinArchive, solidName,
                    &options.vehicleVisualOverride)) {
            options.vehicleVisualOverrideName = solidName;
            if (arguments.diagnostics) {
                std::cerr << "installed vehicle visual selected archive="
                          << vehicleSkinArchive.Text() << " member=" << solidName
                          << " bytes=" << options.vehicleVisualOverride.size()
                          << '\n';
            }
            break;
        }
    }
    const std::string ghostVehicleSkinPath =
            bestRaceGhost ? bestRaceGhost->GhostArchiveMetadata().vehicleSkinPath
                          : std::string{};
    // A replay supplies the local race car's inputs and presentation state;
    // it does not implicitly put the race into Play Against mode. Native race
    // captures contain one textured vehicle even though the replay archive
    // also carries a sampled ghost trajectory.
    options.enableGhostVehicleVisual = false;
    const foreverviewer::assets::GameFile ghostVehicleSkinArchive =
            foreverviewer::ResolveUserContent(files, ghostVehicleSkinPath);
    for (const char *solidName : {
                 "MainBodyHigh.Solid.Gbx", "MainBody.Solid.Gbx"}) {
        if (!ghostVehicleSkinArchive.empty() &&
            foreverviewer::ExtractZipFile(
                    ghostVehicleSkinArchive, solidName,
                    &options.ghostVehicleVisualOverride)) {
            options.ghostVehicleVisualOverrideName = solidName;
            if (arguments.diagnostics) {
                std::cerr << "replay ghost visual selected archive="
                          << ghostVehicleSkinArchive.Text() << " member="
                          << solidName << " bytes="
                          << options.ghostVehicleVisualOverride.size()
                          << '\n';
            }
            break;
        }
    }
    if (trackOnly) {
        options.timelineMode = sandbox::PhysicsSandboxTimelineMode::Canonical;
        options.simulationHorizonMs = 10000u;
    }
    sandbox::PhysicsSandboxResult<sandbox::PhysicsSandbox> created =
            sandbox::CreatePhysicsSandbox(
                    std::move(assets).Value(), options);
    if (!created) {
        PrintError("viewer session creation failed", created.Error());
        return 5;
    }
    sandbox::PhysicsSandbox session = std::move(created).Value();
    sandbox::PhysicsSandboxResult<sandbox::PhysicsSandboxStateView> loaded =
            trackOnly ? session.LoadScenario({replayBytes.data(), replayBytes.size()}, identity)
                      : session.LoadReplay({replayBytes.data(), replayBytes.size()}, identity);
    if (!loaded) {
        PrintError("replay preparation failed", loaded.Error());
        return 6;
    }
    sandbox::PhysicsSandboxStateView state = loaded.Value();
    if (arguments.diagnostics) {
        const auto inputs = session.ReadInputs();
        if (inputs) {
            for (const auto &event : inputs.Value()) {
                std::cerr << "replay input time=" << event.timeMs
                          << " action="
                          << static_cast<unsigned>(event.action)
                          << " kind="
                          << static_cast<unsigned>(event.value.kind)
                          << " switch="
                          << static_cast<unsigned>(event.value.switchState)
                          << " analog=" << event.value.analog << '\n';
            }
        }
    }
    sandbox::PhysicsSandboxResult<std::string> mapNameResult =
            session.ReadMapName();
    const std::string mapName = mapNameResult ? mapNameResult.Value()
                                               : identity.name;
    sandbox::PhysicsSandboxResult<
            sandbox::PhysicsSandboxRenderSceneHandle> sceneResult =
                    session.ReadRenderScene();
    if (!sceneResult) {
        std::cerr << "replay scene could not be prepared\n";
        return 7;
    }
    if (arguments.diagnostics) {
        std::cerr << "mood=" << state.mapMood << " medals=";
        for (const auto value : {state.bronzeTimeMs, state.silverTimeMs,
                                 state.goldTimeMs, state.authorTimeMs}) {
            if (value) std::cerr << *value;
            else std::cerr << "none";
            std::cerr << ' ';
        }
        std::cerr << '\n';
        const auto &scene = *sceneResult.Value();
        std::cerr << "render scene: " << scene.meshes.size() << " meshes, "
                  << scene.textures.size() << " textures, "
                  << scene.materials.size() << " materials, "
                  << scene.instances.size() << " instances, "
                  << scene.lights.size() << " lights, "
                  << scene.diagnostics.size() << " diagnostics\n";
        for (const auto &light : scene.lights) {
            const float dx = light.position.x - state.car.position.x;
            const float dy = light.position.y - state.car.position.y;
            const float dz = light.position.z - state.car.position.z;
            if (dx * dx + dy * dy + dz * dz <= 2000.0f * 2000.0f) {
                std::cerr << "render light source=" << light.sourcePath
                          << " position=" << light.position.x << ','
                          << light.position.y << ',' << light.position.z
                          << " direction=" << light.direction.x << ','
                          << light.direction.y << ',' << light.direction.z
                          << " radius=" << light.radius
                          << " lod=" << light.lodLevel << " mips=";
                for (const auto &binding : light.mipBindings) {
                    std::cerr << binding.selectorIndex << ':'
                              << binding.level << ',';
                }
                std::cerr << '\n';
            }
        }
        for (const auto &diagnostic : scene.diagnostics) {
            std::cerr << "render diagnostic block="
                      << diagnostic.provenance.blockName << " descriptor="
                      << diagnostic.provenance.descriptorPath
                      << " object=" << diagnostic.provenance.sceneObjectId
                      << " component="
                      << diagnostic.provenance.componentIndex << " code="
                      << static_cast<unsigned>(diagnostic.code) << " "
                      << diagnostic.message << '\n';
        }
        for (std::size_t materialIndex = 0u;
             materialIndex < scene.materials.size(); ++materialIndex) {
            const auto &material = scene.materials[materialIndex];
            if (materialIndex >= 127u && materialIndex <= 144u) {
                std::cerr << "material[" << materialIndex << "] source="
                          << material.sourcePath << " model="
                          << material.modelPath << " shader="
                          << material.shaderPath << " flags="
                          << material.shaderFlags << " surface="
                          << static_cast<unsigned>(material.surfaceMaterialId)
                          << " transparent="
                          << material.transparent << '\n';
            }
            for (const auto &bitmap : material.bitmaps) {
                std::cerr << "material[" << materialIndex << "] sampler="
                          << bitmap.samplerName << " bitmap="
                          << bitmap.sourcePath << " image="
                          << bitmap.imageSourcePath << " texture=";
                if (bitmap.textureIndex) {
                    std::cerr << *bitmap.textureIndex;
                } else {
                    std::cerr << "none";
                }
                std::cerr << '\n';
            }
        }
        unsigned startDiagnostics = 0u;
        unsigned nearbyDiagnostics = 0u;
        std::array<bool, 16> cloudDiagnostics{};
        for (std::size_t instanceIndex = 0u;
             instanceIndex < scene.instances.size(); ++instanceIndex) {
            const auto &instance = scene.instances[instanceIndex];
            if (instanceIndex >= 5760u && instanceIndex < 5806u) {
                const auto &mesh = scene.meshes[instance.meshIndex];
                sandbox::PhysicsSandboxVector2 uvMin{
                        std::numeric_limits<float>::max(),
                        std::numeric_limits<float>::max()};
                sandbox::PhysicsSandboxVector2 uvMax{
                        std::numeric_limits<float>::lowest(),
                        std::numeric_limits<float>::lowest()};
                for (const auto &vertex : mesh.vertices) {
                    uvMin.x = std::min(uvMin.x, vertex.uv0.x);
                    uvMin.y = std::min(uvMin.y, vertex.uv0.y);
                    uvMax.x = std::max(uvMax.x, vertex.uv0.x);
                    uvMax.y = std::max(uvMax.y, vertex.uv0.y);
                }
                std::cerr << "prestart instance[" << instanceIndex
                          << "] block=" << instance.provenance.blockName
                          << " object=" << instance.provenance.sceneObjectId
                          << " position="
                          << instance.worldTransform.translation.x << ','
                          << instance.worldTransform.translation.y << ','
                          << instance.worldTransform.translation.z
                          << " material=" << instance.materialIndex
                          << " mesh=" << instance.meshIndex
                          << " visible=" << instance.visible
                          << " lod=" << instance.lodLevel
                          << " uv=" << uvMin.x << ',' << uvMin.y << ':'
                          << uvMax.x << ',' << uvMax.y << '\n';
            }
            if (instance.dynamicCloud &&
                instance.cloudSolidIndex < cloudDiagnostics.size() &&
                !cloudDiagnostics[instance.cloudSolidIndex] &&
                instance.meshIndex < scene.meshes.size()) {
                cloudDiagnostics[instance.cloudSolidIndex] = true;
                const auto &mesh = scene.meshes[instance.meshIndex];
                float spriteSizeMin = std::numeric_limits<float>::max();
                float spriteSizeMax = std::numeric_limits<float>::lowest();
                for (const auto &vertex : mesh.vertices) {
                    spriteSizeMin = std::min(spriteSizeMin, vertex.normal.x);
                    spriteSizeMax = std::max(spriteSizeMax, vertex.normal.x);
                }
                std::cerr << "cloud solid[" << instance.cloudSolidIndex
                          << "] mesh=" << instance.meshIndex
                          << " material=" << instance.materialIndex
                          << " vertices=" << mesh.vertices.size()
                          << " spriteSize=" << spriteSizeMin << ':'
                          << spriteSizeMax
                          << " bounds=" << mesh.boundsMin.x << ','
                          << mesh.boundsMin.y << ',' << mesh.boundsMin.z << ':'
                          << mesh.boundsMax.x << ',' << mesh.boundsMax.y << ','
                          << mesh.boundsMax.z << '\n';
            }
            if (startDiagnostics < 16u &&
                instance.provenance.blockName.find("Start") !=
                        std::string::npos) {
                std::cerr << "start instance[" << instanceIndex << "] block="
                          << instance.provenance.blockName << " position="
                          << instance.worldTransform.translation.x << ','
                          << instance.worldTransform.translation.y << ','
                          << instance.worldTransform.translation.z << '\n';
                ++startDiagnostics;
            }
            const float dx = instance.worldTransform.translation.x -
                    state.car.position.x;
            const float dy = instance.worldTransform.translation.y -
                    state.car.position.y;
            const float dz = instance.worldTransform.translation.z -
                    state.car.position.z;
            if (!instance.dynamicVehicle && nearbyDiagnostics < 128u &&
                dx * dx + dy * dy + dz * dz < 3600.0f) {
                const auto &mesh = scene.meshes[instance.meshIndex];
                sandbox::PhysicsSandboxVector2 uvMin{
                        std::numeric_limits<float>::max(),
                        std::numeric_limits<float>::max()};
                sandbox::PhysicsSandboxVector2 uvMax{
                        std::numeric_limits<float>::lowest(),
                        std::numeric_limits<float>::lowest()};
                sandbox::PhysicsSandboxVector2 uv1Min = uvMin;
                sandbox::PhysicsSandboxVector2 uv1Max = uvMax;
                for (const auto &vertex : mesh.vertices) {
                    uvMin.x = std::min(uvMin.x, vertex.uv0.x);
                    uvMin.y = std::min(uvMin.y, vertex.uv0.y);
                    uvMax.x = std::max(uvMax.x, vertex.uv0.x);
                    uvMax.y = std::max(uvMax.y, vertex.uv0.y);
                    uv1Min.x = std::min(uv1Min.x, vertex.uv1.x);
                    uv1Min.y = std::min(uv1Min.y, vertex.uv1.y);
                    uv1Max.x = std::max(uv1Max.x, vertex.uv1.x);
                    uv1Max.y = std::max(uv1Max.y, vertex.uv1.y);
                }
                std::cerr << "nearby instance[" << instanceIndex << "] block="
                          << instance.provenance.blockName << " object="
                          << instance.provenance.sceneObjectId << " position="
                          << instance.worldTransform.translation.x << ','
                          << instance.worldTransform.translation.y << ','
                          << instance.worldTransform.translation.z
                          << " material=" << instance.materialIndex
                          << " mesh=" << instance.meshIndex
                          << " purpose="
                          << static_cast<unsigned>(instance.purpose)
                          << " component="
                          << instance.provenance.componentIndex
                          << " basisX="
                          << instance.worldTransform.basisX.x << ','
                          << instance.worldTransform.basisX.y << ','
                          << instance.worldTransform.basisX.z
                          << " basisY="
                          << instance.worldTransform.basisY.x << ','
                          << instance.worldTransform.basisY.y << ','
                          << instance.worldTransform.basisY.z
                          << " basisZ="
                          << instance.worldTransform.basisZ.x << ','
                          << instance.worldTransform.basisZ.y << ','
                          << instance.worldTransform.basisZ.z
                          << " bounds="
                          << mesh.boundsMin.x << ',' << mesh.boundsMin.y << ','
                          << mesh.boundsMin.z << ':'
                          << mesh.boundsMax.x << ',' << mesh.boundsMax.y << ','
                          << mesh.boundsMax.z << " corpusBounds="
                          << instance.corpusBoundsMin.x << ','
                          << instance.corpusBoundsMin.y << ','
                          << instance.corpusBoundsMin.z << ':'
                          << instance.corpusBoundsMax.x << ','
                          << instance.corpusBoundsMax.y << ','
                          << instance.corpusBoundsMax.z << " uv="
                          << uvMin.x << ',' << uvMin.y << ':'
                          << uvMax.x << ',' << uvMax.y << " uv1="
                          << uv1Min.x << ',' << uv1Min.y << ':'
                          << uv1Max.x << ',' << uv1Max.y << '\n';
                ++nearbyDiagnostics;
            }
            if (!instance.dynamicVehicle ||
                instance.meshIndex >= scene.meshes.size()) {
                continue;
            }
            const auto &mesh = scene.meshes[instance.meshIndex];
            std::cerr << "vehicle instance[" << instanceIndex << "] mesh="
                      << instance.meshIndex << " material="
                      << instance.materialIndex << " position="
                      << instance.worldTransform.translation.x << ','
                      << instance.worldTransform.translation.y << ','
                      << instance.worldTransform.translation.z << " bounds="
                      << mesh.boundsMin.x << ',' << mesh.boundsMin.y << ','
                      << mesh.boundsMin.z << ':' << mesh.boundsMax.x << ','
                      << mesh.boundsMax.y << ',' << mesh.boundsMax.z
                      << " vertices=" << mesh.vertices.size()
                      << " triangles=" << mesh.indices.size() / 3u
                      << " lod=" << instance.lodLevel
                      << " visible=" << instance.visible << '\n';
        }
    }

    const char *mapPackName = PackName(state.mapEnvironment);
    if (mapPackName == nullptr) {
        std::cerr << "replay has an unknown map environment\n";
        return 8;
    }
    const char *vehiclePackName = VehiclePackName(state.vehicleModel);
    if (vehiclePackName == nullptr) {
        std::cerr << "replay has an unknown vehicle model\n";
        return 8;
    }
    fv::Result<camera::RaceCameraEnvironment> cameraEnvironment =
            fv::LoadRaceCameraEnvironment(
                    foreverviewer::assets::PackReader(gameFiles), vehiclePackName);
    if (!cameraEnvironment) {
        PrintError("race camera loading failed", cameraEnvironment.Error());
        return 9;
    }
    if (arguments.diagnostics) {
        for (camera::RaceCameraProfile profile : {
                     camera::RaceCameraProfile::Race,
                     camera::RaceCameraProfile::Race2,
                     camera::RaceCameraProfile::Race3,
                     camera::RaceCameraProfile::Internal}) {
            const auto &info = camera::ProfileInfo(profile);
            for (std::size_t index = 0u;
                 index < cameraEnvironment.Value().ResourceCount(profile);
                 ++index) {
                std::cerr << "race camera resource class="
                          << info.className << " index=" << index
                          << " path="
                          << cameraEnvironment.Value().ResourceName(
                                     profile, index)
                          << '\n';
            }
        }
    }
    std::optional<camera::RaceCameraResourceSelection>
            cameraSelection = SelectCamera(
                    cameraEnvironment.Value(), arguments.cameraProfile,
                    arguments.cameraModeIndex,
                    activeVehicle.cameraIndex);
    if (!cameraSelection) {
        if (arguments.cameraProfile || arguments.cameraModeIndex) {
            std::cerr << "requested camera is unavailable in "
                      << cameraEnvironment.Value().SourceName() << ": "
                      << (arguments.cameraModeIndex
                                  ? std::to_string(*arguments.cameraModeIndex + 1u)
                                  : std::string(camera::ProfileInfo(
                                            *arguments.cameraProfile).className))
                      << '\n';
        } else {
            std::cerr << "no supported race camera resource is available in "
                      << cameraEnvironment.Value().SourceName() << '\n';
        }
        return 10;
    }
    if (arguments.diagnostics) {
        std::cerr << "selected race camera class="
                  << camera::ProfileInfo(cameraSelection->profile).className
                  << " resource=" << cameraSelection->resourceIndex
                  << " collector=" << cameraSelection->collectorIndex
                  << " path="
                  << cameraEnvironment.Value().ResourceName(
                             cameraSelection->profile,
                             cameraSelection->resourceIndex)
                  << '\n';
    }
    camera::RaceCameraSession raceCamera(
            cameraEnvironment.Value(), cameraSelection->profile,
            cameraSelection->resourceIndex);
    foreverviewer::RaceCameraPresentation cameraPresentation(raceCamera);

    const auto particleRandomState =
            foreverviewer::ResolveVehicleParticleRandomState(
                    arguments.particleRandomStateBeforeFirstBirth,
                    std::getenv(
                            "FOREVERVIEWER_PARTICLE_RANDOM_STATE_BEFORE_FIRST_BIRTH"),
                    std::getenv(
                            "FOREVERVIEWER_PARTICLE_RANDOM_STATE_AT_CALL"));
    // A seed/checkpoint establishes the fallback CRT stream. Captured native
    // birth boundaries are more specific and must remain able to replace it;
    // this is especially important after non-particle CRT consumers diverge.
    auto capturedBirthStates = arguments.particleRandomStatesBeforeBirth;
    if (!capturedBirthStates.has_value()) {
        if (const char *environmentBirthStates = std::getenv(
                    "FOREVERVIEWER_PARTICLE_RANDOM_STATES_BEFORE_BIRTH")) {
            capturedBirthStates =
                    foreverviewer::ParseVehicleParticleRandomBirthStates(
                            environmentBirthStates);
            if (!capturedBirthStates.has_value()) {
                std::cerr << "invalid captured particle birth-state stream\n";
                return 2;
            }
        }
    }
    auto capturedBirthStateOverrides =
            arguments.particleRandomBirthStateOverrides;
    if (!capturedBirthStateOverrides.has_value()) {
        if (const char *environmentOverrides = std::getenv(
                    "FOREVERVIEWER_PARTICLE_RANDOM_BIRTH_STATE_OVERRIDES")) {
            capturedBirthStateOverrides = foreverviewer::
                    ParseVehicleParticleRandomBirthStateOverrides(
                            environmentOverrides);
            if (!capturedBirthStateOverrides.has_value()) {
                std::cerr << "invalid sparse particle birth-state stream\n";
                return 2;
            }
        }
    }
    if (capturedBirthStateOverrides.has_value()) {
        foreverviewer::CompleteAdjacentVehicleParticleRandomBirthBoundary(
                capturedBirthStates.has_value()
                        ? capturedBirthStates->size() : 0u,
                *capturedBirthStateOverrides);
    }
    // The renderer, set up for the map (again after a lost GPU device:
    // see the loop). 0, or the exit status with the error printed.
    // (Held so that a lost device's renderer can be replaced in place.)
    std::optional<foreverviewer::Renderer> rendererHolder;
    rendererHolder.emplace();
    foreverviewer::Renderer &renderer = *rendererHolder;
    std::string rendererError;
    const auto setUpRenderer = [&]() -> int {
    renderer.SetVehicleWaterQuery(
            [&session](const std::array<float, 12> &frame,
                       const forevervalidator::Vector3 &speed) {
                return session.EvaluateContinuousWaterSplash(frame, speed);
            });
    renderer.SetLocalVehicleVisible(
            cameraSelection->profile != camera::RaceCameraProfile::Internal);
    renderer.SetHudEnabled(arguments.hudEnabled);
    renderer.SetScenePrestartDurationMs(options.prestartDurationMs);
    if (particleRandomState.has_value()) {
        renderer.SetVehicleParticleRandomStateBeforeFirstBirth(
                *particleRandomState);
    }
    if (capturedBirthStates.has_value()) {
        renderer.SetVehicleParticleRandomStatesBeforeBirth(
                *capturedBirthStates);
    }
    if (capturedBirthStateOverrides.has_value()) {
        renderer.SetVehicleParticleRandomBirthStateOverrides(
                *capturedBirthStateOverrides);
    }
    if (arguments.particleLightFromMapColors.has_value()) {
        renderer.SetVehicleParticleLightFromMapColors(
                *arguments.particleLightFromMapColors);
    }
    std::vector<std::array<float, 3u>> ghostTrajectoryPositions;
    std::vector<std::array<float, 4u>> ghostTrajectoryRotations;
    std::vector<float> ghostTrajectoryBrakeInputs;
    // GhostQuickLoad supplies the saved-best opponent independently of the
    // replay used to drive local inputs. Its lights retain its own visual state.
    const ReplayGhostTrajectory emptyGhostTrajectory;
    const auto &ghostTrajectory = bestRaceGhost
            ? bestRaceGhost->GhostTrajectory() : emptyGhostTrajectory;
    ghostTrajectoryPositions.reserve(
            ghostTrajectory.SampleCount());
    ghostTrajectoryRotations.reserve(
            ghostTrajectory.SampleCount());
    ghostTrajectoryBrakeInputs.reserve(ghostTrajectory.SampleCount());
    for (std::size_t index = 0u;
         index < ghostTrajectory.SampleCount(); ++index) {
        const GmVec3 &position =
                ghostTrajectory.PositionAt(index);
        ghostTrajectoryPositions.push_back(
                {position.x, position.y, position.z});
        const GmQuat &rotation =
                ghostTrajectory.RotationAt(index);
        ghostTrajectoryRotations.push_back(
                {rotation.w, rotation.x, rotation.y, rotation.z});
        ghostTrajectoryBrakeInputs.push_back(ghostTrajectory.HasWheelStates()
                ? ghostTrajectory.WheelStateAt(index).brakeInput : 0.0f);
    }
    renderer.ConfigureGhostTrajectory(
            std::move(ghostTrajectoryPositions),
            std::move(ghostTrajectoryRotations),
            ghostTrajectory.FixedStepMs(), std::move(ghostTrajectoryBrakeInputs));
    const int outputWidth = arguments.width.value_or(
            static_cast<int>(systemDisplay->screenWidth));
    const int outputHeight = arguments.height.value_or(
            static_cast<int>(systemDisplay->screenHeight));
    renderer.SetGpuCacheDirectory(GpuCacheDirectory());
    const bool rendererOpened =
            arguments.videoPath.empty()
            ? renderer.Open(outputWidth, outputHeight, "ForeverViewer",
                            &rendererError)
            : renderer.OpenHeadless(outputWidth, outputHeight,
                                    &rendererError);
    if (!rendererOpened ||
        !renderer.UploadScene(sceneResult.Value(), files,
                              mapPackName, vehiclePackName, state.mapMood,
                              mapName, state.mapAuthor,
                              replayMetadata.ChallengeMetadata().mapIdentifier.id,
                              vehicleSkinPath,
                              ghostVehicleSkinPath,
                              state.avatarPath,
                              &rendererError)) {
        std::cerr << "renderer initialization failed: "
                  << rendererError << '\n';
        return 10;
    }
    renderer.SetTrackMusic(files, replayMetadata.ChallengeMetadata().customMusicPath);
    renderer.Gpu().Vulkan().SaveCaches();
    if (arguments.overlay &&
        renderer.DebugOverlayMode() == foreverviewer::DebugOverlay::Mode::Off) {
        renderer.SetDebugOverlayMode(foreverviewer::DebugOverlay::Mode::Timing);
    }
    renderer.SetVsync(arguments.vsync);
    renderer.SetStuntsTimeLimitMs(
            replayMetadata.ChallengeMetadata().stuntsTimeLimitMs.value_or(
                    DefaultChallengeStuntsTimeLimitMs));
    if (bestRaceGhost) {
        renderer.SetRaceComparison(foreverviewer::RaceHudComparison{
                static_cast<std::uint32_t>(
                        *bestRaceGhost->InputTimeline().Metadata().raceTimeMs),
                bestRaceGhost->GhostArchiveMetadata().checkpointTimesMs});
    }
    if (!ApplyRaceHudPresentationHistoryFromEnvironment(&renderer)) {
        std::cerr << "invalid RACE HUD presentation history\n";
        return 2;
    }
    return 0;
    };
    if (const int status = setUpRenderer(); status != 0) return status;

    const auto collisionQuery = [&session](
            const camera::SegmentQuery &query) {
        return IntersectScene(session, query);
    };
    // The local race car is already resting on its contact solver when the
    // visible countdown begins. The validator timeline intentionally freezes
    // its prestart phase, so evaluate a neutral presentation copy long enough
    // to reach the stable pose without disturbing replay playback.
    constexpr std::uint32_t CountdownVehicleSettleMs = 7000u;
    auto settledCountdown = session.EvaluateUncontrolledState(
            CountdownVehicleSettleMs);
    if (!settledCountdown) {
        PrintError("countdown vehicle settling failed",
                   settledCountdown.Error());
        return 11;
    }
    sandbox::PhysicsSandboxStateView countdownState =
            settledCountdown.Value();
    auto startingWheelContact = session.EvaluateUncontrolledState(
            foreverviewer::StartingWheelContactSettleMs);
    if (!startingWheelContact) {
        PrintError("starting wheel contact settling failed",
                   startingWheelContact.Error());
        return 11;
    }
    const sandbox::PhysicsSandboxStateView countdownCameraTargetState = state;
    state.car.wheelCorpusOffsetY = countdownState.car.wheelCorpusOffsetY;
    // Contact settling affects the wheel suspensions, not the mobil transform
    // used to draw the chassis. Native constants place both the camera target
    // and vehicle root at the exact authored spawn pose throughout prestart.
    const std::array<bool, 4> countdownWheelHasSurface =
            foreverviewer::CountdownWheelHasSurface(state, countdownState);
    countdownState.car.position = state.car.position;
    countdownState.car.rotationW = state.car.rotationW;
    countdownState.car.rotationX = state.car.rotationX;
    countdownState.car.rotationY = state.car.rotationY;
    countdownState.car.rotationZ = state.car.rotationZ;
    countdownState.car.corpusRotation = state.car.corpusRotation;
    countdownState.car.linearSpeed = {};
    countdownState.car.angularSpeed = {};
    countdownState.car.signedSpeed = 0.0f;
    countdownState.car.turbo = 0.0f;
    countdownState.car.turboProgressRatio = 0.0f;
    countdownState.car.dirtIntensity = 0.0f;
    countdownState.car.cameraFlightTransition = 0.0f;
    countdownState.car.pilotHeadRotateX = 0.0f;
    countdownState.car.pilotHeadRotateZ = 0.0f;
    countdownState.car.burning = false;
    countdownState.car.gearChanged = false;
    countdownState.car.wheelContact.fill(true);
    countdownState.car.wheelHasSurface = countdownWheelHasSurface;
    for (std::size_t wheelIndex = 0u;
         wheelIndex < countdownState.car.wheelVisuals.size(); ++wheelIndex) {
        sandbox::PhysicsSandboxWheelVisualState &wheel =
                countdownState.car.wheelVisuals[wheelIndex];
        wheel.spinAngle = 0.0f;
        // VehicleInitFromSolid resets CurrentPoint.y to RestPoint.y minus the
        // installed WheelRestDamperAbsorb while the start countdown is
        // frozen. Stadium's value is 0.2 m, but every legacy vehicle has its
        // own value. Preserve the replay's authoritative reset state rather
        // than applying Stadium's wheel transform to all seven cars.
        wheel.suspensionOffsetY =
                state.car.wheelVisuals[wheelIndex].suspensionOffsetY;
        wheel.surfaceRotation.basisX = {1.0f, 0.0f, 0.0f};
        wheel.surfaceRotation.basisY = {0.0f, 1.0f, 0.0f};
        wheel.surfaceRotation.basisZ = {0.0f, 0.0f, 1.0f};
        wheel.surfaceRotation.translation = {};
        wheel.sliding = false;
    }
    countdownState.accelerate = 0.0f;
    countdownState.brake = 0.0f;
    countdownState.steering = 0.0f;
    camera::RaceCameraQuery prestartSeedQuery;
    prestartSeedQuery.vehicle = CountdownCameraVehicle(
            countdownState, countdownCameraTargetState, 0u);
    prestartSeedQuery.segmentCollision = collisionQuery;
    const foreverviewer::RenderCameraOutput prestartSeedOutput =
            cameraPresentation.Evaluate(prestartSeedQuery);
    if (!arguments.videoPath.empty()) {
        foreverviewer::VideoCaptureSettings settings;
        settings.outputPath = arguments.videoPath;
        settings.framesDir = arguments.videoFramesDir;
        settings.fps = arguments.videoFps;
        settings.webm = arguments.videoWebm;
        settings.encoder = videoEncoderChoice;
        if (arguments.captureCameraHistory) settings.cameraHistory = &*arguments.captureCameraHistory;
        return foreverviewer::RunVideoCapture(
                settings, session, state, countdownState,
                countdownCameraTargetState,
                startingWheelContact.Value(),
                raceCamera,
                options.prestartDurationMs, renderer);
    }
    if (!arguments.capturePath.empty()) {
        foreverviewer::RenderCameraOutput cameraOutput = prestartSeedOutput;
        float peakDirtIntensity = state.car.dirtIntensity;
        sandbox::PhysicsSandboxStateView synchronizedCaptureState = state;
        sandbox::PhysicsSandboxStateView previousCaptureState = state;
        const std::uint64_t captureRaceTimeMs =
                arguments.captureTimeMs >= 0
                ? static_cast<std::uint64_t>(arguments.captureTimeMs) : 0u;
        std::size_t particlePresentationIndex = 0u;
        std::size_t particleManagerIndex = 0u;
        std::vector<sandbox::PhysicsSandboxStateView> particlePhysicsHistory;
        renderer.SetExplicitParticlePresentationHistory(
                arguments.particlePresentationHistory.has_value());
        const auto particleEnginePhase = foreverviewer::
                NativeVehicleParticleCaptureEnginePhase(
                        !arguments.particlePresentationTimesMs.empty(),
                        arguments.particlePresentationEnginePhaseMs);
        const auto observeParticlePresentations = [&]() {
            std::size_t observed = 0u;
            if (arguments.particlePresentationHistory) {
                particlePhysicsHistory.push_back(state);
                const auto &history = *arguments.particlePresentationHistory;
                const auto sourceState = [&](std::uint64_t time) -> const auto & {
                    const auto index = time / options.tickDurationMs;
                    if (time % options.tickDurationMs != 0u ||
                        index >= particlePhysicsHistory.size() ||
                        particlePhysicsHistory[index].timeMs != time) {
                        throw std::runtime_error("particle source window is not a recorded physics boundary");
                    }
                    return particlePhysicsHistory[index];
                };
                while (particleManagerIndex < history.size() &&
                       history[particleManagerIndex].publishTimeMs <= state.timeMs) {
                    const auto &sample = history[particleManagerIndex++];
                    const auto source = foreverviewer::InterpolateVehicleParticleSourceWindow(
                            sourceState(sample.sourceFromTimeMs),
                            sourceState(sample.sourceToTimeMs), sample.sourceBlend, sample.stateBlend,
                            sample.managerTimeMs);
                    renderer.ObserveParticlePresentationState(source, &source, false, 0u,
                            sample.geometryTimeMs);
                }
                while (particlePresentationIndex < arguments.particlePresentationTimesMs.size() &&
                       arguments.particlePresentationTimesMs[particlePresentationIndex] == state.timeMs) {
                    ++particlePresentationIndex;
                    ++observed;
                }
                return observed;
            }
            if (foreverviewer::
                        QueueImplicitVehicleParticleCapturePresentation(
                                !arguments.particlePresentationTimesMs.empty())) {
                const sandbox::PhysicsSandboxStateView particleEmitterState =
                        foreverviewer::
                                InterpolateVehicleParticleEmitterPresentationState(
                                        previousCaptureState, state);
                renderer.ObserveParticlePresentationState(
                        state, &particleEmitterState);
                return std::size_t{1u};
            }
            while (particlePresentationIndex <
                           arguments.particlePresentationTimesMs.size() &&
                   arguments.particlePresentationTimesMs[
                           particlePresentationIndex] == state.timeMs) {
                const bool previousPaintHasSameRaceTime =
                        particlePresentationIndex != 0u &&
                        arguments.particlePresentationTimesMs[
                                particlePresentationIndex - 1u] == state.timeMs;
                const bool nextPaintHasSameRaceTime =
                        particlePresentationIndex + 1u <
                                arguments.particlePresentationTimesMs.size() &&
                        arguments.particlePresentationTimesMs[
                                particlePresentationIndex + 1u] == state.timeMs;
                const bool pairedPresentation = foreverviewer::
                        NativeVehicleParticlePresentationPublishesCurrentBoundary(
                                previousPaintHasSameRaceTime,
                                nextPaintHasSameRaceTime);
                const bool previousGateSample = foreverviewer::
                        NativeVehicleParticlePresentationUsesPreviousGateSample(
                                previousPaintHasSameRaceTime,
                                nextPaintHasSameRaceTime);
                const bool previousEmitterBoundary = foreverviewer::
                        NativeVehicleParticlePresentationUsesPreviousEmitterBoundary(
                                previousPaintHasSameRaceTime,
                                nextPaintHasSameRaceTime);
                const bool finalPaint = particlePresentationIndex + 1u ==
                        arguments.particlePresentationTimesMs.size();
                std::size_t paintGroupCount = 1u;
                while (particlePresentationIndex + paintGroupCount <
                               arguments.particlePresentationTimesMs.size() &&
                       arguments.particlePresentationTimesMs[
                               particlePresentationIndex + paintGroupCount] ==
                               state.timeMs) {
                    ++paintGroupCount;
                }
                const auto engineTime = std::find_if(
                        arguments.particlePresentationEngineTimesMs.begin(),
                        arguments.particlePresentationEngineTimesMs.end(),
                        [&state](const auto &value) {
                            return value.first == state.timeMs;
                        });
                const bool hasExplicitEngineTime = engineTime !=
                        arguments.particlePresentationEngineTimesMs.end();
                const bool terminalPreviousClock = foreverviewer::
                        NativeVehicleParticleTerminalPresentationRetainsPreviousClock(
                                finalPaint, hasExplicitEngineTime,
                                arguments.particlePresentationEnginePhaseMs.
                                        has_value());
                const auto particleEmitterState = foreverviewer::
                        SelectVehicleParticleCaptureEmitterPresentationState(
                                previousCaptureState, state,
                                previousEmitterBoundary,
                                pairedPresentation);
                auto particleState = foreverviewer::
                        SelectVehicleParticleCapturePresentationState(
                                previousCaptureState, state,
                                previousGateSample,
                                hasExplicitEngineTime
                                        ? std::optional<std::uint64_t>(
                                                  engineTime->second)
                                        : std::nullopt,
                                particleEnginePhase,
                                terminalPreviousClock);
                if (!hasExplicitEngineTime) {
                    particleState = foreverviewer::
                            AdvanceVehicleParticlePresentationClock(
                                    particleState,
                                    foreverviewer::
                                            NativeVehicleParticlePresentationClockAdvanceMs(
                                                    previousPaintHasSameRaceTime,
                                                    nextPaintHasSameRaceTime,
                                                    options.tickDurationMs));
                }
                if (foreverviewer::
                            NativeVehicleParticlePresentationRunsManagerUpdate(
                                    previousPaintHasSameRaceTime)) {
                    renderer.ObserveParticlePresentationState(
                            particleState, &particleEmitterState,
                            foreverviewer::
                                    NativeVehicleParticlePresentationDefersDistanceReactivation(
                                            previousPaintHasSameRaceTime,
                                            nextPaintHasSameRaceTime),
                            paintGroupCount);
                }
                ++particlePresentationIndex;
                ++observed;
            }
            return observed;
        };
        const auto setCaptureHudFrameTime = [&](std::uint64_t tickTimeMs) {
            const auto nextPaint = std::lower_bound(
                    arguments.particlePresentationTimesMs.begin(),
                    arguments.particlePresentationTimesMs.end(), tickTimeMs);
            const auto paintTime = nextPaint ==
                            arguments.particlePresentationTimesMs.end()
                    ? tickTimeMs : *nextPaint;
            const auto engineTime = std::find_if(
                    arguments.particlePresentationEngineTimesMs.begin(),
                    arguments.particlePresentationEngineTimesMs.end(),
                    [paintTime](const auto &sample) {
                        return sample.first == paintTime;
                    });
            renderer.SetRaceHudPresentationTimeMs(static_cast<std::uint32_t>(
                    engineTime != arguments.particlePresentationEngineTimesMs.end()
                            ? engineTime->second
                            : options.prestartDurationMs + paintTime));
        };
        setCaptureHudFrameTime(state.timeMs);
        renderer.ObserveState(state);
        renderer.ObservePresentationState(state);
        std::size_t pendingCapturePresentations =
                observeParticlePresentations();
        const auto setPresentationFrameDelta = [&](std::size_t offset) {
            std::optional<float> delta;
            if (!arguments.presentationFrameDeltasSeconds.empty()) {
                const std::size_t index = particlePresentationIndex -
                        pendingCapturePresentations + offset;
                delta = arguments.presentationFrameDeltasSeconds.at(index).second;
            }
            renderer.SetPresentationFrameDeltaSeconds(delta);
            std::optional<double> vehicleStateTime;
            if (!arguments.presentationVehicleStateTimesMs.empty()) {
                const std::size_t index = particlePresentationIndex -
                        pendingCapturePresentations + offset;
                vehicleStateTime = static_cast<double>(
                        arguments.presentationVehicleStateTimesMs.at(index).second);
            }
            renderer.SetPresentationVehicleStateTimeMs(vehicleStateTime);
        };
        const std::uint32_t prestartTarget = static_cast<std::uint32_t>(
                std::clamp<std::int64_t>(
                        static_cast<std::int64_t>(options.prestartDurationMs) +
                                std::min<std::int64_t>(
                                        arguments.captureTimeMs, 0),
                        0, options.prestartDurationMs));
        const char *declaredInterfaceHistory = std::getenv(
                "FOREVERVIEWER_RACE_HUD_PRESENTATION_HISTORY");
        const bool implicitPrestartHistory = declaredInterfaceHistory == nullptr ||
                *declaredInterfaceHistory == '\0';
        const auto drawPrestartHistory = [&](std::uint32_t presentationTime) {
            // The motion-shader scheme updates independently of whether this
            // discarded presentation needs a viewport render.
            renderer.UpdateShaderFunctions(presentationTime);
            // Explicit interface history already supplies retained flare time.
            if (!implicitPrestartHistory) return;
            sandbox::PhysicsSandboxStateView presentation = countdownState;
            presentation.racePresentationTimeMs = static_cast<std::int32_t>(
                    static_cast<std::int64_t>(presentationTime) -
                    options.prestartDurationMs);
            renderer.SetAnimationClock(
                    static_cast<double>(presentation.racePresentationTimeMs) /
                    1000.0);
            renderer.SetPresentationFrameDeltaSeconds(
                    presentationTime == 0u ? std::optional<float>(0.0f)
                                           : std::nullopt);
            renderer.PublishFlarePresentation(
                    cameraOutput, presentation,
                    presentation.racePresentationTimeMs);
            renderer.Draw(cameraOutput, presentation, nullptr, nullptr,
                          true, false);
        };
        // Capturing a later frame must retain the countdown's depth queries
        // and flare fades, just as playback and video do. Keep the target
        // paint itself in the normal capture path below.
        // These discarded viewport paints do not supply interface-clock
        // history; the HUD retains its separately declared presentation data.
        renderer.SetHudEnabled(false);
        if (prestartTarget > 0u) {
            drawPrestartHistory(0u);
        } else {
            // Synthetic captures before the native post-reset sequence clamp
            // the viewer's local scene clock to zero.
            renderer.UpdateShaderFunctions(0u);
        }
        for (std::uint32_t presentationTime = 10u;
             presentationTime < prestartTarget;
             presentationTime += 10u) {
            camera::RaceCameraQuery prestartQuery;
            prestartQuery.vehicle = CountdownCameraVehicle(
                    countdownState, countdownCameraTargetState,
                    presentationTime);
            prestartQuery.segmentCollision = collisionQuery;
            cameraOutput = cameraPresentation.Evaluate(prestartQuery);
            drawPrestartHistory(presentationTime);
        }
        if (prestartTarget > 0u) {
            camera::RaceCameraQuery prestartQuery;
            prestartQuery.vehicle = CountdownCameraVehicle(
                    countdownState, countdownCameraTargetState,
                    prestartTarget);
            prestartQuery.segmentCollision = collisionQuery;
            cameraOutput = cameraPresentation.Evaluate(prestartQuery);
        }
        renderer.SetHudEnabled(arguments.hudEnabled);
        if (arguments.captureTimeMs > 0) {
            renderer.UpdateShaderFunctions(LocalSceneAdapterTimeMs(
                    static_cast<std::int64_t>(state.timeMs),
                    options.prestartDurationMs));
        }
        while (arguments.captureTimeMs >= 0) {
            if (state.timeMs >= captureRaceTimeMs ||
                captureRaceTimeMs - state.timeMs < options.tickDurationMs ||
                state.raceCompleted) {
                break;
            }
            camera::RaceCameraQuery cameraQuery;
            const auto cameraVehicleSamples =
                    foreverviewer::EvaluateVehiclePresentationSamples(
                            synchronizedCaptureState, previousCaptureState,
                            state, 0.0f, state.timeMs);
            cameraQuery.vehicle = PresentedCameraVehicle(
                    state, cameraVehicleSamples.visible,
                    static_cast<std::uint32_t>(std::min<std::uint64_t>(
                            options.prestartDurationMs + state.timeMs,
                            std::numeric_limits<std::uint32_t>::max())));
            cameraQuery.segmentCollision = collisionQuery;
            cameraOutput = cameraPresentation.Evaluate(
                    cameraQuery, state.respawnCount);
            renderer.ObserveDirectionalFlareCameraPosition(
                    state.timeMs, cameraOutput);
            if (pendingCapturePresentations != 0u) {
                const auto warmup =
                        foreverviewer::CapturePresentationWarmup(
                                pendingCapturePresentations, false);
                sandbox::PhysicsSandboxStateView warmupState = state;
                const auto warmupSamples =
                        foreverviewer::EvaluateVehiclePresentationSamples(
                                synchronizedCaptureState, previousCaptureState,
                                state, 0.0f, state.timeMs);
                SynchronizeVehiclePresentation(
                        warmupState, warmupSamples.visible);
                foreverviewer::ApplyStartingWheelCorpusPose(
                        warmupState, startingWheelContact.Value());
                auto warmupEffectsState = warmupSamples.effects;
                SynchronizeVehicleWheelAnimation(warmupEffectsState, warmupState);
                foreverviewer::ApplyStartingWheelCorpusPose(
                        warmupEffectsState, startingWheelContact.Value());
                renderer.SetAnimationClock(
                        static_cast<double>(state.timeMs) / 1000.0);
                renderer.SetPresentationAdapterTimeMs(LocalSceneAdapterTimeMs(
                        state.timeMs, options.prestartDurationMs));
                for (std::size_t presentation = 0u;
                     presentation < warmup.drawCount;
                     ++presentation) {
                    const bool paused = foreverviewer::CapturePresentationIsPaused(
                            arguments.presentationPauses, state.timeMs, presentation);
                    const float vehicleBlend =
                            foreverviewer::CapturePresentationVehicleBlend(paused);
                    const auto paintSamples =
                            foreverviewer::EvaluateVehiclePresentationSamples(
                                    synchronizedCaptureState, previousCaptureState,
                                    state, vehicleBlend, state.timeMs);
                    SynchronizeVehiclePresentation(warmupState, paintSamples.visible);
                    foreverviewer::ApplyStartingWheelCorpusPose(
                            warmupState, startingWheelContact.Value());
                    cameraQuery.vehicle = PresentedCameraVehicle(
                            state, warmupState, cameraQuery.vehicle.timeMs);
                    cameraOutput = cameraPresentation.Evaluate(
                            cameraQuery, state.respawnCount);
                    if (arguments.captureCameraHistory)
                        foreverviewer::ApplyCaptureCameraHistory(cameraOutput,
                                *arguments.captureCameraHistory, static_cast<std::int64_t>(state.timeMs));
                    // Reproduce the native query generations owned by these
                    // discarded presentations without direct-capture bootstrap.
                    setPresentationFrameDelta(presentation);
                    renderer.PublishFlarePresentation(
                            cameraOutput, warmupState,
                            foreverviewer::NativeVehicleFlareGhostPresentationTime(
                                    previousCaptureState.timeMs, state.timeMs,
                                    vehicleBlend));
                    renderer.Draw(cameraOutput, warmupState,
                                  nullptr, nullptr,
                                  warmup.advanceFlareQueries,
                                  warmup.synchronizeInitialFlareQuery,
                                  &warmupEffectsState);
                    renderer.ObserveDirectionalFlarePresentationTime(
                            state.timeMs);
                }
                pendingCapturePresentations = 0u;
                renderer.SetPresentationAdapterTimeMs(std::nullopt);
            } else {
                renderer.ObserveDirectionalFlarePresentationTime(
                        state.timeMs);
            }
            if (std::getenv("FOREVERVIEWER_CAMERA_TRACE") != nullptr) {
                std::cerr << std::setprecision(9) << "camera trace t=" << state.timeMs
                          << " car=" << state.car.position.x << ','
                          << state.car.position.y << ','
                          << state.car.position.z << " camera="
                          << cameraOutput.transform.position.x << ','
                          << cameraOutput.transform.position.y << ','
                          << cameraOutput.transform.position.z
                          << " controls=" << state.accelerate << ','
                          << state.brake << ',' << state.steering
                          << " pilot=" << state.car.pilotHeadRotateX << ','
                          << state.car.pilotHeadRotateZ << " fov="
                          << cameraOutput.lens.fieldOfViewDegrees << '\n';
            }
            auto next = state.timeMs >= state.durationMs
                    ? session.AdvanceHeldInputTicks(1u)
                    : session.AdvanceTicks(1u);
            if (!next) {
                PrintError("replay capture simulation failed", next.Error());
                return 11;
            }
            foreverviewer::AdvanceVehiclePresentationStateHistory(
                    synchronizedCaptureState, previousCaptureState, state,
                    next.Value());
            if (state.timeMs <= captureRaceTimeMs) {
                peakDirtIntensity = std::max(
                        peakDirtIntensity, state.car.dirtIntensity);
                setCaptureHudFrameTime(state.timeMs);
                renderer.ObserveState(state);
                pendingCapturePresentations +=
                        observeParticlePresentations();
                if (state.timeMs < captureRaceTimeMs) {
                    renderer.UpdateShaderFunctions(LocalSceneAdapterTimeMs(
                            static_cast<std::int64_t>(state.timeMs),
                            options.prestartDurationMs));
                }
            }
        }
        std::optional<foreverviewer::RenderCameraOutput> finishCamera;
        if (state.raceCompleted && captureRaceTimeMs > state.timeMs) {
            const auto visible = foreverviewer::EvaluateVehiclePresentationSamples(
                    synchronizedCaptureState, previousCaptureState, state,
                    0.0f, state.timeMs).visible;
            finishCamera = cameraPresentation.Evaluate(
                    {PresentedCameraVehicle(state, visible,
                             static_cast<std::uint32_t>(std::min<std::uint64_t>(
                                     options.prestartDurationMs + state.timeMs,
                                     std::numeric_limits<std::uint32_t>::max()))),
                     collisionQuery}, state.respawnCount);
            while (captureRaceTimeMs - state.timeMs >= options.tickDurationMs) {
                auto next = session.AdvanceFinishedTicks(1u);
                if (!next) {
                    PrintError("finished race capture failed", next.Error());
                    return 11;
                }
                foreverviewer::AdvanceVehiclePresentationStateHistory(
                        synchronizedCaptureState, previousCaptureState, state,
                        next.Value());
                setCaptureHudFrameTime(state.timeMs);
                renderer.ObserveState(state);
                if (state.timeMs < captureRaceTimeMs) {
                    renderer.UpdateShaderFunctions(LocalSceneAdapterTimeMs(
                            static_cast<std::int64_t>(state.timeMs),
                            options.prestartDurationMs));
                }
                if (std::getenv("FOREVERVIEWER_CAMERA_TRACE") != nullptr) {
                    std::cerr << std::setprecision(9)
                              << "finish trace t=" << state.timeMs
                              << " car=" << state.car.position.x << ','
                              << state.car.position.y << ',' << state.car.position.z
                              << " velocity=" << state.car.linearSpeed.x << ','
                              << state.car.linearSpeed.y << ',' << state.car.linearSpeed.z
                              << " controls=" << state.accelerate << ',' << state.brake
                              << ',' << state.steering << " finish="
                              << state.raceFinishTimeMs.value_or(0u) << '\n';
                }
            }
        }
        if (particlePresentationIndex !=
            arguments.particlePresentationTimesMs.size()) {
            std::cerr << "particle presentation history did not align with "
                         "the replay simulation\n";
            return 11;
        }
        if (arguments.particlePresentationHistory && particleManagerIndex !=
                arguments.particlePresentationHistory->size()) {
            std::cerr << "particle manager history was not fully consumed\n";
            return 11;
        }
        state.racePresentationTimeMs = arguments.captureTimeMs < 0
                ? static_cast<std::int32_t>(std::max<std::int64_t>(
                          arguments.captureTimeMs,
                          std::numeric_limits<std::int32_t>::min()))
                : static_cast<std::int32_t>(std::min<std::uint64_t>(
                          state.timeMs,
                          static_cast<std::uint64_t>(
                                  std::numeric_limits<std::int32_t>::max())));
        sandbox::PhysicsSandboxStateView captureState =
                arguments.captureTimeMs < 0
                ? [&state, &countdownState]() {
                      sandbox::PhysicsSandboxStateView presentation =
                              countdownState;
                      presentation.racePresentationTimeMs =
                              state.racePresentationTimeMs;
                      return presentation;
                  }()
                : state;
        sandbox::PhysicsSandboxStateView captureEffectsState = captureState;
        const float captureBlend = arguments.captureTimeMs < 0 ? 0.0f :
                std::clamp(static_cast<float>(captureRaceTimeMs - state.timeMs) /
                                   static_cast<float>(options.tickDurationMs),
                           0.0f, 1.0f);
        const auto publishCaptureFlares = [&]() {
            renderer.PublishFlarePresentation(
                    cameraOutput, captureState,
                    arguments.captureTimeMs < 0
                            ? captureState.racePresentationTimeMs
                            : foreverviewer::NativeVehicleFlareGhostPresentationTime(
                                      previousCaptureState.timeMs, state.timeMs,
                                      captureBlend));
        };
        if (arguments.captureTimeMs >= 0) {
            const auto vehicleSamples =
                    foreverviewer::EvaluateVehiclePresentationSamples(
                            synchronizedCaptureState, previousCaptureState,
                            state, captureBlend, captureRaceTimeMs);
            captureState.timeMs = captureRaceTimeMs;
            captureState.racePresentationTimeMs = static_cast<std::int32_t>(
                    std::min<std::uint64_t>(captureRaceTimeMs,
                            std::numeric_limits<std::int32_t>::max()));
            SynchronizeVehiclePresentation(
                    captureState, vehicleSamples.visible);
            SynchronizeVehiclePresentation(
                    captureEffectsState, vehicleSamples.effects);
            captureEffectsState.timeMs = captureState.timeMs;
            captureEffectsState.racePresentationTimeMs =
                    captureState.racePresentationTimeMs;
            // EvaluateVehiclePresentationSamples already supplies the local
            // car's full-precision async wheel state. Packed ghost samples
            // quantize that phase and do not own local RACE animation.
            foreverviewer::ApplyStartingWheelCorpusPose(
                    captureState, startingWheelContact.Value());
            SynchronizeVehicleWheelAnimation(captureEffectsState, captureState);
            foreverviewer::ApplyStartingWheelCorpusPose(
                    captureEffectsState, startingWheelContact.Value());
        }
        if (arguments.captureTimeMs >= 0) {
            if (finishCamera) {
                cameraOutput = foreverviewer::EvaluateDefaultFinishCamera(
                        *finishCamera,
                        captureRaceTimeMs - state.raceFinishTimeMs.value());
            } else {
                camera::RaceCameraQuery captureCameraQuery;
                captureCameraQuery.vehicle = PresentedCameraVehicle(
                        state, captureState,
                        static_cast<std::uint32_t>(std::min<std::uint64_t>(
                                options.prestartDurationMs + captureState.timeMs,
                                std::numeric_limits<std::uint32_t>::max())));
                captureCameraQuery.segmentCollision = collisionQuery;
                cameraOutput = cameraPresentation.Evaluate(
                        captureCameraQuery, state.respawnCount);
            }
            if (arguments.captureCamera) foreverviewer::ApplyCaptureCamera(cameraOutput, *arguments.captureCamera);
            const auto warmup =
                    foreverviewer::CapturePresentationWarmup(
                            pendingCapturePresentations, true);
            renderer.SetAnimationClock(
                    static_cast<double>(arguments.captureTimeMs) / 1000.0);
            publishCaptureFlares();
            for (std::size_t presentation = 0u;
                 presentation < warmup.drawCount; ++presentation) {
                setPresentationFrameDelta(presentation);
                renderer.Draw(cameraOutput, captureState,
                              nullptr, nullptr,
                              warmup.advanceFlareQueries,
                              warmup.synchronizeInitialFlareQuery,
                              &captureEffectsState);
                renderer.ObserveDirectionalFlarePresentationTime(
                        captureState.timeMs);
            }
            pendingCapturePresentations -= warmup.drawCount;
        }
        // Derive the animation clocks from the requested capture time so the
        // output does not depend on asset-load wall time.
        renderer.SetAnimationClock(
                static_cast<double>(arguments.captureTimeMs) / 1000.0);
        setPresentationFrameDelta(0u);
        if (arguments.captureCamera) foreverviewer::ApplyCaptureCamera(cameraOutput, *arguments.captureCamera);
        if (arguments.captureCamera && arguments.diagnostics) {
            std::cerr << std::setprecision(9) << "capture native camera fov="
                      << cameraOutput.lens.fieldOfViewDegrees << " position="
                      << cameraOutput.transform.position.x << ','
                      << cameraOutput.transform.position.y << ','
                      << cameraOutput.transform.position.z << " basis=";
            for (float word : *cameraOutput.nativeBasis) std::cerr << word << ',';
            std::cerr << '\n';
        }
        publishCaptureFlares();
        renderer.Draw(cameraOutput, captureState,
                      nullptr,
                      nullptr, true, true, &captureEffectsState);
        if (arguments.diagnostics) {
            std::cerr << std::setprecision(9) << "capture state position="
                      << captureState.car.position.x << ','
                      << captureState.car.position.y << ','
                      << captureState.car.position.z << " rotation="
                      << captureState.car.rotationW << ','
                      << captureState.car.rotationX << ','
                      << captureState.car.rotationY << ','
                      << captureState.car.rotationZ << " speed="
                      << captureState.car.signedSpeed << " controls="
                      << captureState.accelerate << ',' << captureState.brake
                      << ',' << captureState.steering << " turbo="
                      << captureState.car.turbo
                      << " dirt=" << captureState.car.dirtIntensity
                      << " peakDirt=" << peakDirtIntensity
                      << " gearChanged=" << state.car.gearChanged
                      << " wheelSurface="
                      << state.car.wheelHasSurface[0] << ','
                      << state.car.wheelHasSurface[1] << ','
                      << state.car.wheelHasSurface[2] << ','
                      << state.car.wheelHasSurface[3] << " checkpoints="
                      << state.checkpointsCollected << '/'
                      << state.checkpointsTotal << " checkpointTime=";
            if (state.lastCheckpointTimeMs.has_value()) {
                std::cerr << *state.lastCheckpointTimeMs;
            } else {
                std::cerr << "none";
            }
            std::cerr << " finish="
                      << (state.finishTimeMs
                                  ? std::to_string(*state.finishTimeMs)
                                  : std::string("none"))
                      << " camera="
                      << cameraOutput.transform.position.x << ','
                      << cameraOutput.transform.position.y << ','
                      << cameraOutput.transform.position.z << " cameraRotation="
                      << cameraOutput.transform.rotation.w << ','
                      << cameraOutput.transform.rotation.x << ','
                      << cameraOutput.transform.rotation.y << ','
                      << cameraOutput.transform.rotation.z << " fov="
                      << cameraOutput.lens.fieldOfViewDegrees
                      << " lens=" << cameraOutput.lens.parameter1 << ','
                      << cameraOutput.lens.parameter2 << ','
                      << cameraOutput.lens.nearClipDistance << ','
                      << cameraOutput.lens.farClipDistance << " support="
                      << state.car.cameraSupportUp.x << ','
                      << state.car.cameraSupportUp.y << ','
                      << state.car.cameraSupportUp.z << '\n';
            for (std::size_t wheelIndex = 0u;
                 wheelIndex < captureState.car.wheelVisuals.size();
                 ++wheelIndex) {
                const auto &wheel = captureState.car.wheelVisuals[wheelIndex];
                std::cerr << "wheel visual[" << wheelIndex << "] spin="
                          << wheel.spinAngle << " suspension="
                          << wheel.suspensionOffsetY << " contact="
                          << wheel.groundContactPosition.x << ','
                          << wheel.groundContactPosition.y << ','
                          << wheel.groundContactPosition.z << " rotation="
                          << wheel.surfaceRotation.basisX.x << ','
                          << wheel.surfaceRotation.basisX.y << ','
                          << wheel.surfaceRotation.basisX.z << ' '
                          << wheel.surfaceRotation.basisY.x << ','
                          << wheel.surfaceRotation.basisY.y << ','
                          << wheel.surfaceRotation.basisY.z << ' '
                          << wheel.surfaceRotation.basisZ.x << ','
                          << wheel.surfaceRotation.basisZ.y << ','
                          << wheel.surfaceRotation.basisZ.z << '\n';
            }
        }
        if (!renderer.CaptureFrame(arguments.capturePath, &rendererError)) {
            std::cerr << "frame capture failed: " << rendererError << '\n';
            return 12;
        }
        return 0;
    }
    const auto countdownStart = std::chrono::steady_clock::now();
    const auto raceStart = countdownStart +
            std::chrono::milliseconds(options.prestartDurationMs);
    auto nextTick = raceStart + std::chrono::milliseconds(10);
    sandbox::PhysicsSandboxStateView precedingSynchronizedState = state;
    sandbox::PhysicsSandboxStateView previousState = state;
    renderer.ObserveState(state);
    std::optional<std::chrono::steady_clock::time_point> finalFrameDeadline;
    std::optional<foreverviewer::RenderCameraOutput> finishCamera;
    std::optional<std::chrono::steady_clock::time_point> finishPresentationStart;
    bool captured = false;
    std::uint64_t previousTitleSecond = std::numeric_limits<std::uint64_t>::max();
    while (!renderer.ShouldClose()) {
        try {
            const auto now = std::chrono::steady_clock::now();
            const auto interfaceTimeMs = std::chrono::duration_cast<
                    std::chrono::milliseconds>(now - countdownStart).count();
            renderer.ObserveRaceCountdownPresentation(
                    static_cast<std::int32_t>(std::clamp<std::int64_t>(
                            interfaceTimeMs - options.prestartDurationMs,
                            std::numeric_limits<std::int32_t>::min(),
                            std::numeric_limits<std::int32_t>::max())),
                    interfaceTimeMs);
            renderer.SetRaceHudPresentationTimeMs(static_cast<std::uint32_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                            now - countdownStart).count()));
            if (now < raceStart) {
                state.racePresentationTimeMs = -static_cast<std::int32_t>(
                        std::chrono::duration_cast<std::chrono::milliseconds>(
                                raceStart - now).count());
            } else {
                state.racePresentationTimeMs = static_cast<std::int32_t>(std::min<
                        std::uint64_t>(state.timeMs,
                        static_cast<std::uint64_t>(
                                std::numeric_limits<std::int32_t>::max())));
            }
            unsigned advanced = 0u;
            while (now >= nextTick && advanced < 20u) {
                sandbox::PhysicsSandboxResult<sandbox::PhysicsSandboxStateView>
                        next = state.raceCompleted
                                ? session.AdvanceFinishedTicks(1u)
                                : state.timeMs >= state.durationMs
                                ? session.AdvanceHeldInputTicks(1u)
                                : session.AdvanceTicks(1u);
                if (!next) {
                    PrintError("replay playback failed", next.Error());
                    return 11;
                }
                foreverviewer::AdvanceVehiclePresentationStateHistory(
                        precedingSynchronizedState, previousState, state,
                        next.Value());
                renderer.ObserveState(state);
                nextTick += std::chrono::milliseconds(10);
                ++advanced;
                if (!finalFrameDeadline &&
                    (state.raceCompleted || state.timeMs >= state.durationMs)) {
                    finalFrameDeadline = now + std::chrono::milliseconds(
                            state.raceCompleted
                                    ? foreverviewer::DefaultFinishCameraDurationMs
                                    : 1500u);
                }
            }
            const std::uint64_t titleSecond = state.timeMs / 1000u;
            if (titleSecond != previousTitleSecond) {
                renderer.SetTitle(WindowTitle(mapName, state));
                previousTitleSecond = titleSecond;
            }
            const std::uint64_t presentationElapsedMs =
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                            now - countdownStart).count();
            sandbox::PhysicsSandboxStateView presentationState = state;
            sandbox::PhysicsSandboxStateView particleEmitterState = state;
            sandbox::PhysicsSandboxStateView vehicleEffectsState = state;
            float presentationBlend = 0.0f;
            std::uint64_t raceElapsedMs = 0u;
            if (now < raceStart) {
                presentationState = countdownState;
                presentationState.racePresentationTimeMs =
                        state.racePresentationTimeMs;
            } else {
                const auto tickStart = nextTick - std::chrono::milliseconds(10);
                presentationBlend = foreverviewer::NativeTickBlend(static_cast<float>(
                        std::chrono::duration_cast<std::chrono::microseconds>(
                                now - tickStart).count()) / 10000.0f);
                raceElapsedMs = static_cast<std::uint64_t>(
                        std::chrono::duration_cast<std::chrono::milliseconds>(
                                now - raceStart).count());
                const auto vehicleSamples =
                        foreverviewer::EvaluateVehiclePresentationSamples(
                                previousState, state,
                                presentationBlend,
                                raceElapsedMs);
                presentationState = vehicleSamples.visible;
                particleEmitterState = vehicleSamples.particleEmitter;
                vehicleEffectsState = vehicleSamples.effects;
                foreverviewer::ApplyStartingWheelCorpusPose(
                        presentationState, startingWheelContact.Value());
                SynchronizeVehicleWheelAnimation(vehicleEffectsState, presentationState);
                foreverviewer::ApplyStartingWheelCorpusPose(
                        vehicleEffectsState, startingWheelContact.Value());
            }
            camera::RaceCameraQuery cameraQuery;
            const std::uint32_t cameraPresentationTime =
                    static_cast<std::uint32_t>(std::min<std::uint64_t>(
                            presentationElapsedMs,
                            std::numeric_limits<std::uint32_t>::max()));
            cameraQuery.vehicle = now < raceStart
                    ? CountdownCameraVehicle(
                              presentationState, countdownCameraTargetState,
                              cameraPresentationTime)
                    : PresentedCameraVehicle(
                              state, presentationState,
                              cameraPresentationTime);
            cameraQuery.segmentCollision = collisionQuery;
            foreverviewer::RenderCameraOutput cameraOutput;
            if (finishCamera) {
                cameraOutput = foreverviewer::EvaluateDefaultFinishCamera(
                        *finishCamera,
                        std::chrono::duration_cast<std::chrono::milliseconds>(
                                now - *finishPresentationStart).count());
            } else {
                cameraOutput = cameraPresentation.Evaluate(
                        cameraQuery, state.respawnCount);
                if (now >= raceStart && state.raceCompleted) {
                    finishCamera = cameraOutput;
                    finishPresentationStart = now;
                    finalFrameDeadline = now + std::chrono::milliseconds(
                            foreverviewer::DefaultFinishCameraDurationMs);
                }
            }
            renderer.PublishFlarePresentation(
                    cameraOutput, presentationState,
                    now < raceStart
                            ? presentationState.racePresentationTimeMs
                            : foreverviewer::NativeVehicleFlareGhostPresentationTime(
                                      previousState.timeMs, state.timeMs,
                                      presentationBlend));
            renderer.UpdateShaderFunctions(LocalSceneAdapterTimeMs(
                    presentationState.racePresentationTimeMs,
                    options.prestartDurationMs));
            renderer.Draw(
                    cameraOutput, presentationState,
                    nullptr,
                    &particleEmitterState, true, true,
                    now < raceStart ? nullptr : &vehicleEffectsState);
            if (!captured && !arguments.capturePath.empty() &&
                arguments.captureTimeMs >= 0 &&
                state.timeMs >= static_cast<std::uint64_t>(
                        arguments.captureTimeMs)) {
                if (!renderer.CaptureFrame(arguments.capturePath,
                                           &rendererError)) {
                    std::cerr << "frame capture failed: "
                              << rendererError << '\n';
                    return 12;
                }
                captured = true;
            }
            renderer.PollEvents();
            if (const auto requested = renderer.ConsumeCameraSelection()) {
                const auto selected = cameraEnvironment.Value().
                        ResourceForCollectorIndex(*requested);
                if (selected &&
                    (selected->profile != cameraSelection->profile ||
                     selected->resourceIndex != cameraSelection->resourceIndex)) {
                    if (arguments.diagnostics) {
                        std::cerr << "switched race camera mode="
                                  << (*requested + 1u) << " class="
                                  << camera::ProfileInfo(selected->profile).className
                                  << '\n';
                    }
                    cameraSelection = selected;
                    raceCamera = camera::RaceCameraSession(
                            cameraEnvironment.Value(), selected->profile,
                            selected->resourceIndex);
                    cameraPresentation.Reset();
                    renderer.SetLocalVehicleVisible(
                            selected->profile != camera::RaceCameraProfile::Internal);
                }
            }
            if (finalFrameDeadline && now >= *finalFrameDeadline) {
                break;
            }
        } catch (const foreverviewer::vk::DeviceLost &lost) {
            // The GPU device was lost: a new renderer on a new device, set
            // up as before, carries on from the race's current state.
            std::cerr << lost.what() << "; starting the renderer again\n";
            rendererHolder.reset();
            rendererHolder.emplace();
            if (const int status = setUpRenderer(); status != 0) return status;
            renderer.ObserveState(state);
        }
    }
    return 0;
}

}  // namespace
