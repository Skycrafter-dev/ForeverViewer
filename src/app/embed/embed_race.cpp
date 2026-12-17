// Driving a track: the Race half of the embed API, and its presentation.

#include <foreverviewer/embed.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "format/pack/installed/installed_pack_session.h"
#include "app/assets/game_files.h"
#include "app/embed/embed_internal.h"
#include "app/viewer/presentation_state.h"
#include "app/viewer/replay_ghost_wheel_pose.h"
#include "app/viewer/scene_adapter_time.h"
#include "app/viewer/standalone_lightmap_cache.h"
#include "app/viewer/starting_vehicle_pose.h"
#include "app/viewer/vehicle_flare_composition.h"
#include "app/viewer/vehicle_particle_presentation_history.h"
#include "app/viewer/crowd/crowd_runs.h"
#include "app/vk/load_profile.h"
#include "format/archive/mw_deprecated.h"
#include "format/replay/replay_file.h"
#include "engine/game/game_random_sequence.h"

namespace foreverviewer::embed {

using namespace detail;

namespace {

// Long enough for most base runs; Step doubles it as a race goes on, since
// every control change rebuilds the plan over the whole horizon.
constexpr std::uint32_t InitialHorizonMs = 60000u;
constexpr std::uint32_t TickMs = 10u;
// The validator timeline freezes its countdown, so the countdown pose comes
// from a neutral evaluation long enough to settle the car on its wheels.
constexpr std::uint32_t CountdownVehicleSettleMs = 7000u;

constexpr std::uint32_t ChallengeThumbnailChunk = 0x03043007u;

std::optional<Environment> FromReplayEnvironment(
        ReplayMapEnvironment environment) {
    switch (environment) {
    case ReplayMapEnvironment::Alpine: return Environment::Alpine;
    case ReplayMapEnvironment::Speed: return Environment::Speed;
    case ReplayMapEnvironment::Rally: return Environment::Rally;
    case ReplayMapEnvironment::Island: return Environment::Island;
    case ReplayMapEnvironment::Coast: return Environment::Coast;
    case ReplayMapEnvironment::Bay: return Environment::Bay;
    case ReplayMapEnvironment::Stadium: return Environment::Stadium;
    case ReplayMapEnvironment::Unknown: break;
    }
    return std::nullopt;
}

std::optional<Vehicle> FromReplayVehicle(ReplayVehicleModel vehicle) {
    switch (vehicle) {
    case ReplayVehicleModel::SnowCar: return Vehicle::SnowCar;
    case ReplayVehicleModel::DesertCar: return Vehicle::DesertCar;
    case ReplayVehicleModel::RallyCar: return Vehicle::RallyCar;
    case ReplayVehicleModel::IslandCar: return Vehicle::IslandCar;
    case ReplayVehicleModel::CoastCar: return Vehicle::CoastCar;
    case ReplayVehicleModel::BayCar: return Vehicle::BayCar;
    case ReplayVehicleModel::StadiumCar: return Vehicle::StadiumCar;
    case ReplayVehicleModel::Unknown: break;
    }
    return std::nullopt;
}

PlayMode ToPlayMode(std::optional<EChallengePlayMode> mode) {
    switch (mode.value_or(EChallengePlayMode::Race)) {
    case EChallengePlayMode::Race: return PlayMode::Race;
    case EChallengePlayMode::Platform: return PlayMode::Platform;
    case EChallengePlayMode::Puzzle: return PlayMode::Puzzle;
    case EChallengePlayMode::Stunts: return PlayMode::Stunts;
    default: return PlayMode::Other;
    }
}

std::uint32_t ReadU32(const std::uint8_t *bytes) {
    return static_cast<std::uint32_t>(bytes[0]) |
           static_cast<std::uint32_t>(bytes[1]) << 8u |
           static_cast<std::uint32_t>(bytes[2]) << 16u |
           static_cast<std::uint32_t>(bytes[3]) << 24u;
}

// The JPEG in the header's thumbnail chunk: a version, the image size, the
// image between <Thumbnail.jpg> tags, then the comments.
std::vector<std::uint8_t> ReadThumbnail(
        const std::vector<std::uint8_t> &challenge) {
    const std::size_t size = challenge.size();
    if (size < 21u || std::memcmp(challenge.data(), "GBX", 3u) != 0) {
        return {};
    }
    const std::uint32_t headerSize = ReadU32(challenge.data() + 13u);
    const std::uint32_t chunkCount = ReadU32(challenge.data() + 17u);
    const std::size_t headerEnd = 17u + static_cast<std::size_t>(headerSize);
    std::size_t data = 21u + static_cast<std::size_t>(chunkCount) * 8u;
    if (headerEnd > size || chunkCount > 0x1000u || data > headerEnd) {
        return {};
    }
    for (std::uint32_t index = 0u; index < chunkCount; ++index) {
        const std::uint8_t *entry = challenge.data() + 21u + index * 8u;
        // Older tracks name the challenge class by its deprecated id
        // (0x24003000); the game wraps it as it does every class id.
        const std::uint32_t raw = ReadU32(entry);
        const std::uint32_t id = CMwDeprecated::WrapClassId(raw & 0xfffff000u) | (raw & 0x00000fffu);
        const std::size_t chunkSize = ReadU32(entry + 4u) & 0x7fffffffu;
        if (chunkSize > headerEnd - data) return {};
        if (id == ChallengeThumbnailChunk && chunkSize >= 8u) {
            const std::uint8_t *chunk = challenge.data() + data;
            const std::uint32_t version = ReadU32(chunk);
            const std::size_t imageSize = ReadU32(chunk + 4u);
            constexpr std::size_t OpeningTag = 15u;  // <Thumbnail.jpg>
            if (version == 0u || imageSize == 0u ||
                imageSize > chunkSize - 8u - std::min(chunkSize - 8u,
                                                      OpeningTag)) {
                return {};
            }
            const std::uint8_t *image = chunk + 8u + OpeningTag;
            return {image, image + imageSize};
        }
        data += chunkSize;
    }
    return {};
}

sandbox::PhysicsSandboxInputEvent ToSandboxInput(const ControlEvent &event) {
    using Action = sandbox::PhysicsSandboxInputAction;
    using Kind = sandbox::PhysicsSandboxInputValueKind;
    using Switch = sandbox::PhysicsSandboxSwitchState;
    sandbox::PhysicsSandboxInputEvent input;
    input.timeMs = event.timeMs;
    const auto switchValue = [&]() {
        return sandbox::PhysicsSandboxInputValue{
                Kind::Switch,
                event.value != 0 ? Switch::Pressed : Switch::Released, 0};
    };
    const auto analogValue = [&]() {
        return sandbox::PhysicsSandboxInputValue{
                Kind::Analog, Switch::Released,
                static_cast<fv::AnalogInputState>(event.value)};
    };
    switch (event.control) {
    case Control::Accelerate:
        input.action = Action::Accelerate;
        input.value = switchValue();
        break;
    case Control::Brake:
        input.action = Action::Brake;
        input.value = switchValue();
        break;
    case Control::SteerLeft:
        input.action = Action::SteerLeft;
        input.value = switchValue();
        break;
    case Control::SteerRight:
        input.action = Action::SteerRight;
        input.value = switchValue();
        break;
    case Control::Steer:
        input.action = Action::Steer;
        input.value = analogValue();
        break;
    case Control::Gas:
        input.action = Action::Gas;
        input.value = analogValue();
        break;
    case Control::Respawn:
        input.action = Action::Respawn;
        input.value = switchValue();
        break;
    }
    return input;
}

bool IsAnalog(Control control) {
    return control == Control::Steer || control == Control::Gas;
}

// Every event on the tick grid with a value its control takes.
bool ValidControls(const std::vector<ControlEvent> &events,
                   std::string *error) {
    for (const ControlEvent &event : events) {
        const bool inRange = IsAnalog(event.control)
                ? event.value >= -65536 && event.value <= 65536
                : event.value == 0 || event.value == 1;
        if (event.timeMs < 0 || event.timeMs % TickMs != 0 || !inRange) {
            if (error != nullptr) {
                *error = "a control event is off the tick grid or out of "
                         "range";
            }
            return false;
        }
    }
    return true;
}

// The canonical timeline's own events with the host's controls, in time
// order.
std::vector<sandbox::PhysicsSandboxInputEvent> SandboxInputs(
        const std::vector<sandbox::PhysicsSandboxInputEvent> &base,
        const std::vector<ControlEvent> &controls) {
    std::vector<sandbox::PhysicsSandboxInputEvent> inputs = base;
    inputs.reserve(base.size() + controls.size());
    for (const ControlEvent &event : controls) {
        inputs.push_back(ToSandboxInput(event));
    }
    std::stable_sort(inputs.begin(), inputs.end(),
                     [](const auto &a, const auto &b) {
                         return a.timeMs < b.timeMs;
                     });
    return inputs;
}

RaceState ToRaceState(const sandbox::PhysicsSandboxStateView &view) {
    RaceState out;
    const auto &car = view.car;
    out.timeMs = static_cast<std::uint32_t>(view.timeMs);
    out.position = {car.position.x, car.position.y, car.position.z};
    out.rotation = {car.rotationW, car.rotationX, car.rotationY,
                    car.rotationZ};
    out.velocity = {car.linearSpeed.x, car.linearSpeed.y,
                    car.linearSpeed.z};
    out.forwardSpeed = car.signedSpeed;
    out.sideSpeed = car.sideSpeed;
    out.steer = view.steering;
    out.gas = view.accelerate;
    out.brake = view.brake;
    out.wheelContact = car.wheelContact;
    for (std::size_t index = 0u; index < out.wheelSliding.size(); ++index) {
        out.wheelSliding[index] = car.wheelVisuals[index].sliding;
    }
    out.wallContact = car.lateralContact;
    out.groundPoint = out.position;
    int grounded = 0;
    Vec3 sum;
    for (std::size_t index = 0u; index < car.wheelContact.size(); ++index) {
        if (!car.wheelContact[index]) continue;
        const auto &point = car.wheelVisuals[index].groundContactPosition;
        sum = {sum.x + point.x, sum.y + point.y, sum.z + point.z};
        ++grounded;
    }
    if (grounded > 0) {
        const float share = 1.0f / static_cast<float>(grounded);
        out.groundPoint = {sum.x * share, sum.y * share, sum.z * share};
    }
    out.turbo = car.turbo;
    out.checkpoints = view.checkpointsCollected;
    out.checkpointsTotal = view.checkpointsTotal;
    out.lapsCompleted = view.completedLaps;
    out.laps = view.totalLaps;
    out.respawns = view.respawnCount;
    out.finished = view.raceCompleted;
    out.finishTimeMs = view.finishTimeMs.value_or(0u);
    const auto &condition = car.condition;
    {
        // The world velocity in the car's frame: the inverse rotation.
        const float qw = car.rotationW, qx = -car.rotationX,
                    qy = -car.rotationY, qz = -car.rotationZ;
        const float vx = car.linearSpeed.x, vy = car.linearSpeed.y,
                    vz = car.linearSpeed.z;
        const float tx = 2.0f * (qy * vz - qz * vy);
        const float ty = 2.0f * (qz * vx - qx * vz);
        const float tz = 2.0f * (qx * vy - qy * vx);
        out.localVelocity = {vx + qw * tx + (qy * tz - qz * ty),
                             vy + qw * ty + (qz * tx - qx * tz),
                             vz + qw * tz + (qx * ty - qy * tx)};
    }
    out.angularVelocity = {car.angularSpeed.x, car.angularSpeed.y,
                           car.angularSpeed.z};
    out.freeWheeling = condition.freeWheeling;
    out.sliding = condition.sliding;
    out.gear = condition.gear;
    out.rpm = condition.rpm;
    out.turningRate = condition.turningRate;
    out.turboType = condition.turboType;
    out.turboBoostFactor = condition.turboBoostFactor;
    out.wheelGrounded = condition.wheelGroundContact;
    out.wheelSlipping = condition.wheelSliding;
    out.wheelSurface = condition.wheelSurface;
    if (view.finishTime) {
        out.finishLowerNs = view.finishTime->lowerBoundNs;
        out.finishUpperNs = view.finishTime->upperBoundNs;
    }
    out.stunts = view.stuntsScore.value_or(0u);
    out.lastCheckpointTimeMs = view.lastCheckpointTimeMs;
    out.wheelOffsetY = car.wheelCorpusOffsetY;
    return out;
}

// The car's collision shapes, in its own frame.
std::vector<CarShape> ReadCarShapes(const sandbox::PhysicsSandbox &sandbox) {
    std::vector<CarShape> shapes;
    auto scene = sandbox.ReadScene();
    if (!scene) return shapes;
    for (const auto &ellipsoid : scene.Value().carEllipsoids) {
        CarShape shape;
        shape.center = {ellipsoid.position.x, ellipsoid.position.y,
                        ellipsoid.position.z};
        shape.rotation = {ellipsoid.rotationW, ellipsoid.rotationX,
                          ellipsoid.rotationY, ellipsoid.rotationZ};
        shape.radii = {ellipsoid.radii.x, ellipsoid.radii.y,
                       ellipsoid.radii.z};
        shape.wheel = ellipsoid.wheel;
        shapes.push_back(shape);
    }
    return shapes;
}

// The track's checkpoint and finish triggers.
std::vector<RaceGate> ReadGates(const sandbox::PhysicsSandbox &sandbox) {
    std::vector<RaceGate> gates;
    auto scene = sandbox.ReadScene();
    if (!scene) return gates;
    for (const auto &trigger : scene.Value().checkpointTriggers) {
        RaceGate gate;
        gate.min = {trigger.min.x, trigger.min.y, trigger.min.z};
        gate.max = {trigger.max.x, trigger.max.y, trigger.max.z};
        gate.block = trigger.blockName;
        const std::string &name = trigger.blockName;
        if (name.find("StartFinish") != std::string::npos ||
            name.find("Multilap") != std::string::npos) {
            gate.kind = RaceGate::Kind::StartFinish;
        } else if (name.find("Finish") != std::string::npos) {
            gate.kind = RaceGate::Kind::Finish;
        }
        gates.push_back(std::move(gate));
    }
    return gates;
}

// When two time-sorted control timelines first differ, if they do.
std::optional<std::uint32_t> FirstDifferenceMs(
        const std::vector<ControlEvent> &a,
        const std::vector<ControlEvent> &b) {
    const std::size_t common = std::min(a.size(), b.size());
    for (std::size_t index = 0u; index < common; ++index) {
        if (a[index].timeMs != b[index].timeMs ||
            a[index].control != b[index].control ||
            a[index].value != b[index].value) {
            return static_cast<std::uint32_t>(
                    std::min(a[index].timeMs, b[index].timeMs));
        }
    }
    if (a.size() > common) {
        return static_cast<std::uint32_t>(a[common].timeMs);
    }
    if (b.size() > common) {
        return static_cast<std::uint32_t>(b[common].timeMs);
    }
    return std::nullopt;
}

// The car as TMUF shows it while the countdown runs: settled on its
// wheels at the exact spawn pose, everything else at rest.
sandbox::PhysicsSandboxStateView CountdownPose(
        sandbox::PhysicsSandboxStateView settled,
        const sandbox::PhysicsSandboxStateView &start) {
    const std::array<bool, 4> wheelHasSurface = CountdownWheelHasSurface(start, settled);
    settled.car.position = start.car.position;
    settled.car.rotationW = start.car.rotationW;
    settled.car.rotationX = start.car.rotationX;
    settled.car.rotationY = start.car.rotationY;
    settled.car.rotationZ = start.car.rotationZ;
    settled.car.corpusRotation = start.car.corpusRotation;
    settled.car.linearSpeed = {};
    settled.car.angularSpeed = {};
    settled.car.signedSpeed = 0.0f;
    settled.car.turbo = 0.0f;
    settled.car.turboProgressRatio = 0.0f;
    settled.car.dirtIntensity = 0.0f;
    settled.car.cameraFlightTransition = 0.0f;
    settled.car.pilotHeadRotateX = 0.0f;
    settled.car.pilotHeadRotateZ = 0.0f;
    settled.car.burning = false;
    settled.car.gearChanged = false;
    settled.car.wheelContact.fill(true);
    settled.car.wheelHasSurface = wheelHasSurface;
    for (std::size_t index = 0u; index < settled.car.wheelVisuals.size();
         ++index) {
        sandbox::PhysicsSandboxWheelVisualState &wheel =
                settled.car.wheelVisuals[index];
        wheel.spinAngle = 0.0f;
        // Every vehicle keeps its own reset suspension while the countdown
        // is frozen.
        wheel.suspensionOffsetY =
                start.car.wheelVisuals[index].suspensionOffsetY;
        wheel.surfaceRotation.basisX = {1.0f, 0.0f, 0.0f};
        wheel.surfaceRotation.basisY = {0.0f, 1.0f, 0.0f};
        wheel.surfaceRotation.basisZ = {0.0f, 0.0f, 1.0f};
        wheel.surfaceRotation.translation = {};
        wheel.sliding = false;
    }
    settled.accelerate = 0.0f;
    settled.brake = 0.0f;
    settled.steering = 0.0f;
    return settled;
}

}  // namespace

namespace {

// The header's <deps> list: <dep file="..." url="..."/>, entities as the
// game writes them.
std::vector<TrackInfo::Download> ReadTrackDownloads(
        const std::vector<std::uint8_t> &challenge) {
    std::vector<TrackInfo::Download> downloads;
    const std::string_view text(
            reinterpret_cast<const char *>(challenge.data()),
            std::min<std::size_t>(challenge.size(), 1u << 20));
    const auto attribute = [](std::string_view tag, std::string_view name) {
        const std::string key = " " + std::string(name) + "=\"";
        const std::size_t begin = tag.find(key);
        if (begin == std::string_view::npos) return std::string{};
        const std::size_t valueBegin = begin + key.size();
        const std::size_t end = tag.find('"', valueBegin);
        if (end == std::string_view::npos) return std::string{};
        std::string value(tag.substr(valueBegin, end - valueBegin));
        for (const auto &[entity, character] :
             {std::pair{"&amp;", '&'}, std::pair{"&quot;", '"'},
              std::pair{"&lt;", '<'}, std::pair{"&gt;", '>'},
              std::pair{"&apos;", '\''}}) {
            for (std::size_t at = value.find(entity); at != std::string::npos;
                 at = value.find(entity, at + 1u)) {
                value.replace(at, std::strlen(entity), 1u, character);
            }
        }
        return value;
    };
    const std::size_t depsBegin = text.find("<deps>");
    const std::size_t depsEnd = text.find("</deps>", depsBegin);
    if (depsBegin == std::string_view::npos || depsEnd == std::string_view::npos) {
        return downloads;
    }
    const std::string_view deps = text.substr(depsBegin, depsEnd - depsBegin);
    for (std::size_t at = deps.find("<dep "); at != std::string_view::npos;
         at = deps.find("<dep ", at + 1u)) {
        const std::size_t close = deps.find('>', at);
        if (close == std::string_view::npos) break;
        const std::string_view tag = deps.substr(at, close - at);
        TrackInfo::Download download{attribute(tag, "file"), attribute(tag, "url")};
        if (!download.path.empty() && !download.url.empty()) {
            downloads.push_back(std::move(download));
        }
    }
    return downloads;
}

}  // namespace

bool ReadTrackInfo(const std::vector<std::uint8_t> &challenge,
                   TrackInfo *info, std::string *error) {
    if (info == nullptr) return false;
    ReplayFile file;
    const ReplayFileReadError result = challenge.empty()
            ? ReplayFileReadError::InvalidRequest
            : ReadChallengeBytes(challenge.data(), challenge.size(), &file);
    if (result != ReplayFileReadError::Success) {
        if (error != nullptr) {
            *error = std::string("not a readable Challenge.Gbx (") +
                     ReplayFileReadErrorName(result) + ")";
        }
        return false;
    }
    const std::optional<Environment> environment =
            FromReplayEnvironment(file.MapEnvironment());
    const std::optional<Vehicle> vehicle =
            FromReplayVehicle(file.VehicleModel());
    if (!environment || !vehicle) {
        if (error != nullptr) {
            *error = "the track's environment or car is not TMUF's";
        }
        return false;
    }
    const ReplayChallengeMetadata &metadata = file.ChallengeMetadata();
    TrackInfo read;
    read.uid = metadata.mapIdentifier.id;
    read.name = metadata.mapName;
    read.author = metadata.mapAuthor.empty() ? metadata.mapIdentifier.author
                                             : metadata.mapAuthor;
    read.environment = *environment;
    read.vehicle = *vehicle;
    read.mood = file.MapInput().DecorationMood().Name();
    read.mode = ToPlayMode(metadata.playMode);
    read.laps = metadata.isLapRace ? std::max(1u, metadata.lapCount) : 1u;
    read.authorTimeMs = metadata.authorTimeMs;
    read.goldTimeMs = metadata.goldTimeMs;
    read.silverTimeMs = metadata.silverTimeMs;
    read.bronzeTimeMs = metadata.bronzeTimeMs;
    read.thumbnailJpeg = ReadThumbnail(challenge);
    read.modPath = metadata.modPackPath;
    read.downloads = ReadTrackDownloads(challenge);
    *info = std::move(read);
    return true;
}

Race::Snapshot::Snapshot() = default;
Race::Snapshot::~Snapshot() = default;
Race::Snapshot::Snapshot(const Snapshot &) = default;
Race::Snapshot &Race::Snapshot::operator=(const Snapshot &) = default;

std::uint32_t Race::Snapshot::TimeMs() const {
    return impl_ ? impl_->timeMs : 0u;
}

bool Race::Snapshot::Valid() const { return impl_ != nullptr; }

Race::Race(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Race::~Race() = default;

namespace {

// A recorded input time on the race's timeline: from when the race runs,
// moved to the next tick (recorded times fall between ticks).
std::int32_t RaceTimeOfInput(std::int64_t sinceStart) {
    return sinceStart <= 0
            ? static_cast<std::int32_t>(sinceStart)
            : static_cast<std::int32_t>((sinceStart + static_cast<std::int64_t>(TickMs) - 1) /
                                        static_cast<std::int64_t>(TickMs) * static_cast<std::int64_t>(TickMs));
}

// The replay's inputs on the race's timeline, read from the file.
void ControlsOfFile(const ReplayFile &file, std::vector<ControlEvent> *controls) {
    const std::vector<ReplayInputEvent> &events = file.InputTimeline().Events();
    // Without a "race running" input the timeline starts at the sandbox's base.
    std::int64_t startMs = 100000;
    for (const ReplayInputEvent &input : events) {
        if (input.action == ReplayInputActionKind::RaceRunning) {
            startMs = input.timeMs;
            break;
        }
    }
    for (const ReplayInputEvent &input : events) {
        ControlEvent event;
        event.timeMs = RaceTimeOfInput(static_cast<std::int64_t>(input.timeMs) - startMs);
        switch (input.action) {
        case ReplayInputActionKind::Accelerate: event.control = Control::Accelerate; break;
        case ReplayInputActionKind::Brake: event.control = Control::Brake; break;
        case ReplayInputActionKind::SteerLeft: event.control = Control::SteerLeft; break;
        case ReplayInputActionKind::SteerRight: event.control = Control::SteerRight; break;
        case ReplayInputActionKind::Steer: event.control = Control::Steer; break;
        case ReplayInputActionKind::Gas: event.control = Control::Gas; break;
        case ReplayInputActionKind::Respawn: event.control = Control::Respawn; break;
        case ReplayInputActionKind::Unmapped:
        case ReplayInputActionKind::RaceRunning:
        case ReplayInputActionKind::FinishLine: continue;
        }
        if (event.timeMs < 0) continue;
        event.value = input.value.Kind() == ReplayInputActionValueKind::Analog
                ? static_cast<std::int32_t>(input.value.AnalogValue())
                : (input.value.IsActive() ? 1 : 0);
        controls->push_back(event);
    }
}

// The same through a physics sandbox that loads the replay's map
// (FOREVERVIEWER_REPLAY_READ_CHECK compares the two).
bool ControlsOfSandbox(const Options &options, const std::vector<std::uint8_t> &replay, const std::string &trackUid,
                       std::vector<ControlEvent> *controls, std::string *error) {
    const auto fail = [error](std::string message) {
        if (error != nullptr) *error = std::move(message);
        return false;
    };
    // The replay's inputs on its recorded timeline, then moved to the
    // race's: from when the race runs.
    Installation installation;
    if (!OpenInstallation(options, &installation, error)) return false;
    const CPlugMaterial::DeviceScope deviceScope(installation.renderDevice);
    sandbox::PhysicsSandboxOptions sandboxOptions =
            installation.sandboxOptions;
    sandboxOptions.timelineMode =
            sandbox::PhysicsSandboxTimelineMode::RecordedReplay;
    sandboxOptions.simulationHorizonMs.reset();
    sandbox::PhysicsSandboxResult<sandbox::PhysicsSandbox> created =
            sandbox::CreatePhysicsSandbox(std::move(*installation.assets),
                                          sandboxOptions);
    if (!created) {
        return fail("the replay could not be opened: " +
                    SandboxErrorText(created.Error()));
    }
    sandbox::PhysicsSandbox reader = std::move(created).Value();
    auto loaded = reader.LoadReplay(
            {reinterpret_cast<const std::byte *>(replay.data()),
             replay.size()},
            fv::ReplayIdentity{trackUid + ".Replay.Gbx"});
    if (!loaded) {
        return fail("the replay could not be loaded: " +
                    SandboxErrorText(loaded.Error()));
    }
    auto inputs = reader.ReadInputs();
    if (!inputs) {
        return fail("the replay's inputs could not be read: " +
                    SandboxErrorText(inputs.Error()));
    }
    using Action = sandbox::PhysicsSandboxInputAction;
    using Kind = sandbox::PhysicsSandboxInputValueKind;
    std::int32_t startMs = 0;
    for (const sandbox::PhysicsSandboxInputEvent &input : inputs.Value()) {
        if (input.action == Action::RaceRunning) {
            startMs = input.timeMs;
            break;
        }
    }
    for (const sandbox::PhysicsSandboxInputEvent &input : inputs.Value()) {
        ControlEvent event;
        // Recorded times fall between ticks: an input counts from the next.
        const std::int32_t sinceStart = input.timeMs - startMs;
        event.timeMs = sinceStart <= 0
                ? sinceStart
                : (sinceStart + static_cast<std::int32_t>(TickMs) - 1) /
                          static_cast<std::int32_t>(TickMs) *
                          static_cast<std::int32_t>(TickMs);
        switch (input.action) {
        case Action::Accelerate: event.control = Control::Accelerate; break;
        case Action::Brake: event.control = Control::Brake; break;
        case Action::SteerLeft: event.control = Control::SteerLeft; break;
        case Action::SteerRight: event.control = Control::SteerRight; break;
        case Action::Steer: event.control = Control::Steer; break;
        case Action::Gas: event.control = Control::Gas; break;
        case Action::Respawn: event.control = Control::Respawn; break;
        case Action::Unmapped:
        case Action::RaceRunning:
        case Action::FinishLine: continue;
        }
        if (event.timeMs < 0) continue;
        if (input.value.kind == Kind::Analog) {
            event.value = static_cast<std::int32_t>(input.value.analog);
        } else {
            event.value = input.value.switchState ==
                                  sandbox::PhysicsSandboxSwitchState::Released
                    ? 0
                    : 1;
        }
        controls->push_back(event);
    }
    return true;
}

}  // namespace

bool ReadReplay(const Options &options, const std::vector<std::uint8_t> &replay,
                ReplayRun *run, std::string *error) {
    const auto fail = [error](std::string message) {
        if (error != nullptr) *error = std::move(message);
        return false;
    };
    if (run == nullptr) return false;
    ReplayFile file;
    const ReplayFileReadError result = replay.empty()
            ? ReplayFileReadError::InvalidRequest
            : ReadReplayBytes(replay.data(), replay.size(), &file);
    if (result != ReplayFileReadError::Success) {
        return fail(std::string("not a readable Replay.Gbx (") +
                    ReplayFileReadErrorName(result) + ")");
    }
    ReplayRun read;
    read.trackUid = file.ChallengeMetadata().mapIdentifier.id;
    read.trackName = file.ChallengeMetadata().mapName;
    read.player = file.GhostArchiveMetadata().playerNickname;
    const std::vector<std::uint32_t> &crossings =
            file.GhostArchiveMetadata().checkpointTimesMs;
    if (!crossings.empty()) read.finishMs = crossings.back();
    if (!file.HasValidationInput()) return fail("the replay has no playable input");
    ControlsOfFile(file, &read.controls);
    if (std::getenv("FOREVERVIEWER_REPLAY_READ_CHECK") != nullptr) {
        std::vector<ControlEvent> checked;
        std::string checkError;
        if (!ControlsOfSandbox(options, replay, read.trackUid, &checked, &checkError)) {
            std::fprintf(stderr, "replay read check: the sandbox failed: %s\n", checkError.c_str());
        } else {
            bool same = checked.size() == read.controls.size();
            for (std::size_t index = 0u; same && index < checked.size(); ++index) {
                same = checked[index].timeMs == read.controls[index].timeMs &&
                       checked[index].control == read.controls[index].control &&
                       checked[index].value == read.controls[index].value;
            }
            std::fprintf(stderr, "replay read check: %s (%zu inputs)\n", same ? "same" : "DIFFERENT", checked.size());
        }
    }
    *run = std::move(read);
    return true;
}

std::unique_ptr<Race> Race::Create(const Options &options,
                                   const std::vector<std::uint8_t> &challenge,
                                   std::string *error) {
    const auto fail = [error](std::string message) {
        if (error != nullptr) *error = std::move(message);
        return std::unique_ptr<Race>();
    };
    LoadMarks marks("race");
    TrackInfo info;
    if (!ReadTrackInfo(challenge, &info, error)) return nullptr;
    Installation installation;
    if (!OpenInstallation(options, &installation, error)) return nullptr;
    marks.Next("installation");
    const CPlugMaterial::DeviceScope deviceScope(installation.renderDevice);
    // A track with a mod shows its textures, as the game does.
    std::shared_ptr<const assets::Provider> trackFiles = assets::WithTrackMod(
            installation.files, EnvironmentPackName(info.environment),
            info.modPath);
    sandbox::PhysicsSandboxOptions sandboxOptions =
            installation.sandboxOptions;
    sandboxOptions.readGameData = assets::GameDataReaderOf(trackFiles);
    sandboxOptions.timelineMode = sandbox::PhysicsSandboxTimelineMode::Canonical;
    // The optimized simulation matches the reference one tick for tick and
    // can be copied, which a RacePredictor needs.
    sandboxOptions.backend = fv::SimulationBackend::OptimizedCpu;
    sandboxOptions.simulationHorizonMs = InitialHorizonMs;
    // Figure messages keep the race's figure events (Options::raceFigureMessages).
    sandboxOptions.retainStuntEvents = options.raceFigureMessages;
    sandboxOptions.stuntFigureMessages = options.raceFigureMessages;
    // Lets a renderer show a ghost car next to the driven one.
    sandboxOptions.enableGhostVehicleVisual = true;
    sandbox::PhysicsSandboxResult<sandbox::PhysicsSandbox> created =
            sandbox::CreatePhysicsSandbox(std::move(*installation.assets),
                                          sandboxOptions);
    if (!created) {
        return fail("the race could not be created: " +
                    SandboxErrorText(created.Error()));
    }
    auto impl = std::make_unique<Impl>(std::move(created).Value());
    marks.Next("sandbox");
    sandbox::PhysicsSandboxResult<sandbox::PhysicsSandboxStateView> loaded =
            impl->sandbox.LoadScenario(
                    {reinterpret_cast<const std::byte *>(challenge.data()),
                     challenge.size()},
                    fv::ReplayIdentity{info.uid + ".Challenge.Gbx"});
    if (!loaded) {
        return fail("the track could not be loaded: " +
                    SandboxErrorText(loaded.Error()));
    }
    marks.Next("load-scenario");
    auto inputs = impl->sandbox.ReadInputs();
    auto settled = impl->sandbox.EvaluateUncontrolledState(
            CountdownVehicleSettleMs);
    auto wheelContact = impl->sandbox.EvaluateUncontrolledState(
            StartingWheelContactSettleMs);
    marks.Next("settle");
    auto renderScene = impl->sandbox.TakeRenderScene();
    marks.Next("render-scene");
    if (!inputs || !settled || !wheelContact || !renderScene) {
        return fail("the track's start could not be prepared");
    }
    impl->options = options;
    impl->files = std::move(trackFiles);
    impl->displayConfig = std::move(installation.displayConfig);
    CacheKey key;
    key.Bytes(challenge.data(), challenge.size());
    impl->challengeHash = key.Value();
    impl->info = std::move(info);
    impl->baseInputs = std::move(inputs).Value();
    impl->horizonMs = InitialHorizonMs;
    impl->start = std::move(loaded).Value();
    impl->countdown = CountdownPose(std::move(settled).Value(), impl->start);
    // Contact settling moves the wheel corpus, not the car, from the start.
    impl->start.car.wheelCorpusOffsetY =
            impl->countdown.car.wheelCorpusOffsetY;
    impl->startingWheelContact = std::move(wheelContact).Value();
    impl->preceding = impl->start;
    impl->previous = impl->start;
    impl->current = impl->start;
    impl->renderScene = std::move(renderScene).Value();
    impl->carShapes = ReadCarShapes(impl->sandbox);
    impl->gates = ReadGates(impl->sandbox);
    impl->Publish(impl->current);
    marks.Next("rest");
    return std::unique_ptr<Race>(new Race(std::move(impl)));
}

const TrackInfo &Race::Info() const { return impl_->info; }

const RaceState &Race::State() const { return impl_->state; }

const std::vector<ControlEvent> &Race::Controls() const {
    return impl_->controls;
}

std::array<float, 2> Race::BlockGrid() const {
    if (impl_->renderScene && *impl_->renderScene)
        return {(*impl_->renderScene)->collectionSquareSize, (*impl_->renderScene)->collectionSquareHeight};
    return {32.0f, 8.0f};
}

std::optional<float> Race::CastSegment(const Vec3 &from,
                                       const Vec3 &to) const {
    return impl_->sandbox.IntersectStaticSegment({from.x, from.y, from.z},
                                                 {to.x, to.y, to.z});
}

const std::vector<CarShape> &Race::CarShapes() const {
    return impl_->carShapes;
}

const std::vector<RaceGate> &Race::Gates() const { return impl_->gates; }

bool Race::Impl::ApplyControls(std::string *error) {
    auto replaced = sandbox.ReplaceInputs(SandboxInputs(baseInputs, controls));
    if (!replaced) {
        if (error != nullptr) {
            *error = "controls were refused: " +
                     SandboxErrorText(replaced.Error());
        }
        return false;
    }
    return true;
}

bool Race::SetControls(std::vector<ControlEvent> events,
                       std::string *error) {
    if (!ValidControls(events, error)) return false;
    std::stable_sort(events.begin(), events.end(),
                     [](const ControlEvent &a, const ControlEvent &b) {
                         return a.timeMs < b.timeMs;
                     });
    if (const auto changed = FirstDifferenceMs(impl_->controls, events)) {
        impl_->changedFromMs = std::min(
                impl_->changedFromMs.value_or(*changed), *changed);
    }
    impl_->controls = std::move(events);
    return impl_->ApplyControls(error);
}

void Race::Impl::Publish(const sandbox::PhysicsSandboxStateView &view) {
    state = ToRaceState(view);
}

bool Race::Step(std::uint32_t ticks, std::string *error) {
    const auto fail = [error](std::string message) {
        if (error != nullptr) *error = std::move(message);
        return false;
    };
    Impl &impl = *impl_;
    for (std::uint32_t tick = 0u; tick < ticks; ++tick) {
        if (impl.unobservedTicks == 0u) {
            auto captured = impl.sandbox.CaptureState();
            if (!captured) return fail("the presentation boundary could not be captured");
            impl.unobservedStart = std::move(captured).Value();
        }
        if (impl.current.timeMs + TickMs >= impl.horizonMs) {
            const std::uint32_t longer = impl.horizonMs * 2u;
            auto extended = impl.sandbox.SetSimulationHorizonMs(longer);
            if (!extended) {
                return fail("the race could not run longer: " +
                            SandboxErrorText(extended.Error()));
            }
            impl.horizonMs = longer;
        }
        auto next = impl.current.raceCompleted
                ? impl.sandbox.AdvanceFinishedTicks(1u)
                : impl.sandbox.AdvanceTicks(1u);
        if (!next) {
            return fail("the race could not advance: " +
                        SandboxErrorText(next.Error()));
        }
        AdvanceVehiclePresentationStateHistory(
                impl.preceding, impl.previous, impl.current, next.Value());
        ++impl.unobservedTicks;
        if (impl.unobservedTicks <= 64u) impl.unobserved.push_back(impl.current);
        if (impl.unobservedTicks % 3000u == 0u) {
            auto captured = impl.sandbox.CaptureState();
            if (!captured) return fail("the recent presentation boundary could not be captured");
            impl.presentationStart = std::move(impl.presentationNextStart);
            impl.presentationStartTick = impl.presentationNextTick;
            impl.presentationNextStart = std::move(captured).Value();
            impl.presentationNextTick = impl.unobservedTicks;
        }
    }
    impl.Publish(impl.current);
    return true;
}


namespace {

using GhostVector = decltype(sandbox::PhysicsSandboxCarState::position);

// q * v * q^-1.
GhostVector RotateByQuaternion(float w, float x, float y, float z, const GhostVector &v) {
    const float tx = 2.0f * (y * v.z - z * v.y);
    const float ty = 2.0f * (z * v.x - x * v.z);
    const float tz = 2.0f * (x * v.y - y * v.x);
    return {v.x + w * tx + (y * tz - z * ty), v.y + w * ty + (z * tx - x * tz), v.z + w * tz + (x * ty - y * tx)};
}

float Dot(const GhostVector &a, const GhostVector &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

// The race at timeMs as the ghost shows it (see Race::FollowGhost).
sandbox::PhysicsSandboxStateView GhostState(const sandbox::PhysicsSandboxStateView &base,
                                            const ReplayGhostTrajectory &trajectory, std::uint32_t timeMs,
                                            bool smooth = false) {
    sandbox::PhysicsSandboxStateView view = base;
    view.timeMs = timeMs;
    view.tick = timeMs / TickMs;
    view.racePresentationTimeMs = static_cast<std::int32_t>(timeMs);
    view.raceCompleted = false;
    view.finishTimeMs.reset();
    ApplyReplayGhostVehiclePose(view, trajectory, timeMs);
    if (smooth && trajectory.SampleCount() > 1u) {
        // Between the samples around timeMs (sample n at n steps): the position on a Catmull-Rom curve through
        // the four around (straight lines next to a jump: 30 m between samples), the rotation blended.
        const std::uint32_t step = trajectory.FixedStepMs();
        const std::size_t last = trajectory.SampleCount() - 1u;
        const std::size_t i = std::min<std::size_t>(timeMs / step, last), j = std::min(i + 1u, last);
        const float k = i == j ? 0.0f : static_cast<float>(timeMs - i * step) / static_cast<float>(step);
        const GmVec3 &a = trajectory.PositionAt(i > 0u ? i - 1u : i), &b = trajectory.PositionAt(i),
                     &c = trajectory.PositionAt(j), &d = trajectory.PositionAt(std::min(j + 1u, last));
        const auto apart = [](const GmVec3 &x, const GmVec3 &y) {
            return std::sqrt((x.x - y.x) * (x.x - y.x) + (x.y - y.y) * (x.y - y.y) + (x.z - y.z) * (x.z - y.z));
        };
        const bool jumpNear = apart(a, b) > 30.0f || apart(b, c) > 30.0f || apart(c, d) > 30.0f;
        const auto curve = [&](float pa, float pb, float pc, float pd) {
            if (jumpNear) return pb + (pc - pb) * k;
            const float k2 = k * k, k3 = k2 * k;
            return 0.5f * (2 * pb + (pc - pa) * k + (2 * pa - 5 * pb + 4 * pc - pd) * k2 + (3 * pb - pa - 3 * pc + pd) * k3);
        };
        view.car.position = {curve(a.x, b.x, c.x, d.x), curve(a.y, b.y, c.y, d.y), curve(a.z, b.z, c.z, d.z)};
        const GmQuat &qa = trajectory.RotationAt(i), &qb = trajectory.RotationAt(j);
        const float sign = qa.w * qb.w + qa.x * qb.x + qa.y * qb.y + qa.z * qb.z < 0.0f ? -1.0f : 1.0f;
        float w = qa.w + (sign * qb.w - qa.w) * k, x = qa.x + (sign * qb.x - qa.x) * k;
        float y = qa.y + (sign * qb.y - qa.y) * k, z = qa.z + (sign * qb.z - qa.z) * k;
        const float n = std::sqrt(w * w + x * x + y * y + z * z);
        if (n > 0.0f) { w /= n; x /= n; y /= n; z /= n; }
        view.car.rotationW = w;
        view.car.rotationX = x;
        view.car.rotationY = y;
        view.car.rotationZ = z;
    }
    // Speeds from the samples around: one step either side.
    const std::uint32_t step = trajectory.FixedStepMs();
    const auto positionAt = [&](std::uint32_t at) {
        const std::size_t index = std::min<std::size_t>(at / step, trajectory.SampleCount() - 1u);
        const GmVec3 &p = trajectory.PositionAt(index);
        return GhostVector{p.x, p.y, p.z};
    };
    const std::uint32_t before = timeMs >= step ? timeMs - step : 0u;
    const std::uint32_t after = timeMs + step;
    const GhostVector from = positionAt(before), to = positionAt(after);
    const float seconds = static_cast<float>(after - before) / 1000.0f;
    const GhostVector speed{(to.x - from.x) / seconds, (to.y - from.y) / seconds, (to.z - from.z) / seconds};
    sandbox::PhysicsSandboxCarState &car = view.car;
    const float w = car.rotationW, x = car.rotationX, y = car.rotationY, z = car.rotationZ;
    const GhostVector side = RotateByQuaternion(w, x, y, z, {1.0f, 0.0f, 0.0f});
    const GhostVector up = RotateByQuaternion(w, x, y, z, {0.0f, 1.0f, 0.0f});
    const GhostVector forward = RotateByQuaternion(w, x, y, z, {0.0f, 0.0f, 1.0f});
    car.linearSpeed = speed;
    car.visualLocalLinearSpeed = {Dot(speed, side), Dot(speed, up), Dot(speed, forward)};
    car.condition.localSpeed = car.visualLocalLinearSpeed;
    car.signedSpeed = Dot(speed, forward);
    car.sideSpeed = Dot(speed, side);
    car.angularSpeed = {};
    car.wheelContact = {{true, true, true, true}};
    car.wheelHasSurface = {{true, true, true, true}};
    car.cameraSupportUp = up;
    view.raceHudLinearSpeed = speed;
    view.raceHudSignedSpeed = car.signedSpeed;
    if (trajectory.HasWheelStates()) {
        const std::size_t index = std::min<std::size_t>(timeMs / step, trajectory.SampleCount() - 1u);
        view.brake = trajectory.WheelStateAt(index).brakeInput;
    }
    return view;
}

}  // namespace

bool Race::LoadGhost(const std::vector<std::uint8_t> &replay, std::string *error) {
    auto file = std::make_shared<ReplayFile>();
    if (ReadReplayGhostBytes(replay.data(), replay.size(), file.get()) != ReplayFileReadError::Success ||
        file->GhostTrajectory().Empty() || file->GhostTrajectory().FixedStepMs() == 0u) {
        if (error != nullptr) *error = "the replay has no ghost to follow";
        return false;
    }
    impl_->ghost = std::move(file);
    return true;
}

void Race::SetGhostSmoothing(bool on) { impl_->smoothGhost = on; }

std::uint32_t Race::GhostDurationMs() const {
    if (!impl_->ghost) return 0u;
    const ReplayGhostTrajectory &trajectory = impl_->ghost->GhostTrajectory();
    return static_cast<std::uint32_t>((trajectory.SampleCount() - 1u) * trajectory.FixedStepMs());
}

bool Race::FollowGhost(std::uint32_t timeMs, bool jump, std::string *error) {
    Impl &impl = *impl_;
    if (!impl.ghost) {
        if (error != nullptr) *error = "no ghost loaded";
        return false;
    }
    const ReplayGhostTrajectory &trajectory = impl.ghost->GhostTrajectory();
    timeMs = timeMs / TickMs * TickMs;
    if (jump) {
        impl.preceding = GhostState(impl.start, trajectory, timeMs >= 2u * TickMs ? timeMs - 2u * TickMs : 0u, impl.smoothGhost);
        impl.previous = GhostState(impl.start, trajectory, timeMs >= TickMs ? timeMs - TickMs : 0u, impl.smoothGhost);
        impl.current = GhostState(impl.start, trajectory, timeMs, impl.smoothGhost);
        impl.jumped = true;
        impl.unobserved.clear();
        impl.unobserved.push_back(impl.current);
        impl.unobservedTicks = 1u;
    } else {
        // Every tick up to timeMs, as Step would show them.
        for (std::uint32_t at = static_cast<std::uint32_t>(impl.current.timeMs) + TickMs; at <= timeMs; at += TickMs) {
            AdvanceVehiclePresentationStateHistory(impl.preceding, impl.previous, impl.current,
                                                   GhostState(impl.start, trajectory, at, impl.smoothGhost));
            if (impl.unobserved.size() < 64u) {
                impl.unobserved.push_back(impl.current);
                ++impl.unobservedTicks;
            }
        }
    }
    impl.Publish(impl.current);
    return true;
}

bool Race::Impl::ObservePending(const std::function<void(
        const sandbox::PhysicsSandboxStateView &)> &observe, bool recentOnly) {
    if (unobservedTicks <= unobserved.size()) {
        for (const auto &view : unobserved) observe(view);
    } else {
        // A hidden race retains one boundary, not one full state per tick.
        // Replay missed presentation samples lazily without touching the live race.
        struct RestoreRandomState {
            std::uint32_t saved = tmnf::simulation::CaptureGameRandomState();
            ~RestoreRandomState() {
                tmnf::simulation::RestoreGameRandomState(saved);
            }
        } restoreRandomState;
        auto cloned = sandbox::ClonePhysicsSandbox(sandbox);
        if (!cloned) return false;
        auto replay = std::move(cloned).Value();
        const bool recent = recentOnly && presentationStart.has_value();
        auto restored = replay.RestoreState(
                recent ? *presentationStart : *unobservedStart);
        if (!restored || !replay.ReplaceInputs(SandboxInputs(baseInputs, controls))) return false;
        auto view = std::move(restored).Value();
        for (std::uint32_t index = recent ? presentationStartTick : 0u;
             index < unobservedTicks; ++index) {
            auto next = view.raceCompleted ? replay.AdvanceFinishedTicks(1u) : replay.AdvanceTicks(1u);
            if (!next) return false;
            view = std::move(next).Value();
            observe(view);
        }
    }
    unobserved.clear();
    unobservedStart.reset();
    unobservedTicks = 0u;
    presentationStart.reset();
    presentationNextStart.reset();
    presentationStartTick = presentationNextTick = 0u;
    return true;
}

Race::Snapshot Race::Save() const {
    Snapshot snapshot;
    auto captured = impl_->sandbox.CaptureState();
    if (captured) {
        snapshot.impl_ = std::make_shared<const Snapshot::Impl>(
                Snapshot::Impl{std::move(captured).Value(),
                               impl_->state.timeMs});
    }
    return snapshot;
}

bool Race::Restore(const Snapshot &snapshot, std::vector<ControlEvent> events,
                   std::string *error) {
    if (!ValidControls(events, error)) return false;
    std::stable_sort(events.begin(), events.end(),
                     [](const ControlEvent &a, const ControlEvent &b) {
                         return a.timeMs < b.timeMs;
                     });
    if (const auto changed = FirstDifferenceMs(impl_->controls, events)) {
        impl_->changedFromMs = std::min(
                impl_->changedFromMs.value_or(*changed), *changed);
    }
    impl_->controls = std::move(events);
    return Restore(snapshot, error);
}

bool Race::Restore(const Snapshot &snapshot, std::string *error) {
    if (!snapshot.impl_) {
        if (error != nullptr) *error = "the snapshot holds no race state";
        return false;
    }
    Impl &impl = *impl_;
    auto restored = impl.sandbox.RestoreState(snapshot.impl_->state);
    if (!restored) {
        if (error != nullptr) {
            *error = "the snapshot could not be restored: " +
                     SandboxErrorText(restored.Error());
        }
        return false;
    }
    // The sandbox restores the inputs of the moment the snapshot was taken.
    if (!impl.ApplyControls(error)) return false;
    auto view = impl.sandbox.ReadState();
    if (!view) {
        if (error != nullptr) *error = SandboxErrorText(view.Error());
        return false;
    }
    impl.current = std::move(view).Value();
    impl.horizonMs = static_cast<std::uint32_t>(impl.current.durationMs);
    impl.previous = impl.current;
    impl.preceding = impl.current;
    impl.unobserved.clear();
    impl.unobservedStart.reset();
    impl.unobservedTicks = 0u;
    impl.presentationStart.reset();
    impl.presentationNextStart.reset();
    impl.presentationStartTick = impl.presentationNextTick = 0u;
    impl.jumped = true;
    impl.Publish(impl.current);
    return true;
}

struct RacePredictor::Impl {
    explicit Impl(sandbox::PhysicsSandbox value) : sandbox(std::move(value)) {}

    sandbox::PhysicsSandbox sandbox;
    std::vector<sandbox::PhysicsSandboxInputEvent> baseInputs;
    std::uint32_t horizonMs = 0u;
};

RacePredictor::RacePredictor(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}

RacePredictor::~RacePredictor() = default;

std::unique_ptr<RacePredictor> RacePredictor::Create(const Race &race,
                                                     std::string *error) {
    auto cloned = sandbox::ClonePhysicsSandbox(race.impl_->sandbox);
    if (!cloned) {
        if (error != nullptr) {
            *error = "the race could not be copied: " +
                     SandboxErrorText(cloned.Error());
        }
        return nullptr;
    }
    auto impl = std::make_unique<Impl>(std::move(cloned).Value());
    impl->baseInputs = race.impl_->baseInputs;
    impl->horizonMs = race.impl_->horizonMs;
    return std::unique_ptr<RacePredictor>(new RacePredictor(std::move(impl)));
}

bool RacePredictor::Predict(const Race::Snapshot &from,
                            const std::vector<ControlEvent> &controls,
                            std::uint32_t ticks,
                            const std::function<bool(const RaceState &)> &tick,
                            std::string *error) {
    const auto fail = [error](std::string message) {
        if (error != nullptr) *error = std::move(message);
        return false;
    };
    if (!from.impl_) return fail("the snapshot holds no race state");
    if (!ValidControls(controls, error)) return false;
    std::vector<ControlEvent> sorted = controls;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const ControlEvent &a, const ControlEvent &b) {
                         return a.timeMs < b.timeMs;
                     });
    Impl &impl = *impl_;
    auto restored = impl.sandbox.RestoreState(from.impl_->state);
    if (!restored) {
        return fail("the snapshot could not be restored: " +
                    SandboxErrorText(restored.Error()));
    }
    auto replaced = impl.sandbox.ReplaceInputs(
            SandboxInputs(impl.baseInputs, sorted));
    if (!replaced) {
        return fail("controls were refused: " +
                    SandboxErrorText(replaced.Error()));
    }
    sandbox::PhysicsSandboxStateView current = std::move(restored).Value();
    impl.horizonMs = static_cast<std::uint32_t>(current.durationMs);
    for (std::uint32_t index = 0u; index < ticks; ++index) {
        // As Race::Step runs it.
        while (current.timeMs + TickMs >= impl.horizonMs) {
            const std::uint32_t longer = impl.horizonMs * 2u;
            auto extended = impl.sandbox.SetSimulationHorizonMs(longer);
            if (!extended) {
                return fail("the race could not run longer: " +
                            SandboxErrorText(extended.Error()));
            }
            impl.horizonMs = longer;
        }
        auto next = current.raceCompleted
                ? impl.sandbox.AdvanceFinishedTicks(1u)
                : impl.sandbox.AdvanceTicks(1u);
        if (!next) {
            return fail("the race could not advance: " +
                        SandboxErrorText(next.Error()));
        }
        current = std::move(next).Value();
        if (!tick(ToRaceState(current))) break;
    }
    return true;
}

struct RaceSimulation::Impl {
    explicit Impl(sandbox::PhysicsSandbox value) : sandbox(std::move(value)) {}

    sandbox::PhysicsSandbox sandbox;
    std::vector<sandbox::PhysicsSandboxInputEvent> baseInputs;
    std::uint32_t horizonMs = 0u;
    bool completed = false;
    std::uint32_t timeMs = 0u;
    RaceState state;
};

RaceSimulation::RaceSimulation(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}

RaceSimulation::~RaceSimulation() = default;

std::unique_ptr<RaceSimulation> RaceSimulation::Create(const Race &race,
                                                       std::string *error) {
    auto cloned = sandbox::ClonePhysicsSandbox(race.impl_->sandbox);
    if (!cloned) {
        if (error != nullptr) {
            *error = "the race could not be copied: " +
                     SandboxErrorText(cloned.Error());
        }
        return nullptr;
    }
    auto impl = std::make_unique<Impl>(std::move(cloned).Value());
    impl->baseInputs = race.impl_->baseInputs;
    impl->horizonMs = race.impl_->horizonMs;
    impl->state = race.impl_->state;
    impl->timeMs = impl->state.timeMs;
    impl->completed = race.impl_->current.raceCompleted;
    return std::unique_ptr<RaceSimulation>(
            new RaceSimulation(std::move(impl)));
}

bool RaceSimulation::Restore(const Race::Snapshot &snapshot,
                             std::string *error) {
    if (!snapshot.impl_) {
        if (error != nullptr) *error = "the snapshot holds no race state";
        return false;
    }
    auto restored = impl_->sandbox.RestoreState(snapshot.impl_->state);
    if (!restored) {
        if (error != nullptr) {
            *error = "the snapshot could not be restored: " +
                     SandboxErrorText(restored.Error());
        }
        return false;
    }
    const auto &view = restored.Value();
    impl_->horizonMs = static_cast<std::uint32_t>(view.durationMs);
    impl_->state = ToRaceState(view);
    impl_->timeMs = static_cast<std::uint32_t>(view.timeMs);
    impl_->completed = view.raceCompleted;
    return true;
}

bool RaceSimulation::SetControls(const std::vector<ControlEvent> &events,
                                 std::string *error) {
    if (!ValidControls(events, error)) return false;
    std::vector<ControlEvent> sorted = events;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const ControlEvent &a, const ControlEvent &b) {
                         return a.timeMs < b.timeMs;
                     });
    auto replaced = impl_->sandbox.ReplaceInputs(
            SandboxInputs(impl_->baseInputs, sorted));
    if (!replaced) {
        if (error != nullptr) {
            *error = "controls were refused: " +
                     SandboxErrorText(replaced.Error());
        }
        return false;
    }
    return true;
}

bool RaceSimulation::Step(std::string *error) {
    Impl &impl = *impl_;
    // As Race::Step runs it.
    while (impl.timeMs + TickMs >= impl.horizonMs) {
        const std::uint32_t longer = impl.horizonMs * 2u;
        auto extended = impl.sandbox.SetSimulationHorizonMs(longer);
        if (!extended) {
            if (error != nullptr) {
                *error = "the race could not run longer: " +
                         SandboxErrorText(extended.Error());
            }
            return false;
        }
        impl.horizonMs = longer;
    }
    auto next = impl.completed ? impl.sandbox.AdvanceFinishedTicks(1u)
                               : impl.sandbox.AdvanceTicks(1u);
    if (!next) {
        if (error != nullptr) {
            *error = "the race could not advance: " +
                     SandboxErrorText(next.Error());
        }
        return false;
    }
    const auto &view = next.Value();
    impl.state = ToRaceState(view);
    impl.timeMs = static_cast<std::uint32_t>(view.timeMs);
    impl.completed = view.raceCompleted;
    return true;
}

const RaceState &RaceSimulation::State() const { return impl_->state; }

bool RaceSimulation::RecordReplay(const Race::Snapshot &start,
                                  const std::vector<std::uint8_t> &challenge,
                                  const std::vector<ControlEvent> &controls,
                                  const ReplayDriver &driver,
                                  std::vector<std::uint8_t> *replay,
                                  std::string *error) {
    const auto fail = [error](std::string message) {
        if (error != nullptr) *error = std::move(message);
        return false;
    };
    if (replay == nullptr) return false;
    if (!start.impl_) return fail("the snapshot holds no race state");
    if (start.impl_->timeMs != 0u) {
        return fail("a replay starts from the race's start");
    }
    if (!ValidControls(controls, error)) return false;
    std::vector<ControlEvent> sorted = controls;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const ControlEvent &a, const ControlEvent &b) {
                         return a.timeMs < b.timeMs;
                     });
    Impl &impl = *impl_;
    auto restored = impl.sandbox.RestoreState(start.impl_->state);
    if (!restored) {
        return fail("the snapshot could not be restored: " +
                    SandboxErrorText(restored.Error()));
    }
    auto replaced = impl.sandbox.ReplaceInputs(
            SandboxInputs(impl.baseInputs, sorted));
    if (!replaced) {
        return fail("controls were refused: " +
                    SandboxErrorText(replaced.Error()));
    }
    sandbox::PhysicsSandboxStateView view = std::move(restored).Value();
    impl.horizonMs = static_cast<std::uint32_t>(view.durationMs);
    GhostRecord ghost;
    AppendGhostSample(view, true, false, &ghost.samples);
    const std::uint32_t lastInputMs = sorted.empty()
            ? 0u
            : static_cast<std::uint32_t>(sorted.back().timeMs);
    std::uint32_t crossed = view.checkpointsCollected;
    // A tenth of a second after each sample, one tick short of the next.
    for (;;) {
        const std::uint32_t timeMs = static_cast<std::uint32_t>(view.timeMs);
        const std::uint32_t endMs = ghost.finishMs ? *ghost.finishMs + 3000u
                                                   : lastInputMs + 3000u;
        if (timeMs >= endMs) {
            ghost.endMs = timeMs;
            break;
        }
        while (timeMs + TickMs >= impl.horizonMs) {
            const std::uint32_t longer = impl.horizonMs * 2u;
            auto extended = impl.sandbox.SetSimulationHorizonMs(longer);
            if (!extended) {
                return fail("the race could not run longer: " +
                            SandboxErrorText(extended.Error()));
            }
            impl.horizonMs = longer;
        }
        auto next = view.raceCompleted ? impl.sandbox.AdvanceFinishedTicks(1u)
                                       : impl.sandbox.AdvanceTicks(1u);
        if (!next) {
            return fail("the race could not advance: " +
                        SandboxErrorText(next.Error()));
        }
        view = std::move(next).Value();
        const std::uint32_t now = static_cast<std::uint32_t>(view.timeMs);
        const std::uint32_t stunts = view.stuntsScore.value_or(0u);
        if (view.raceCompleted && !ghost.finishMs) {
            // TMUF keeps race times in hundredths.
            ghost.finishMs = view.finishTimeMs.value_or(now) / 10u * 10u;
            ghost.checkpoints.emplace_back(*ghost.finishMs, stunts);
        } else if (view.checkpointsCollected > crossed && !view.raceCompleted) {
            ghost.checkpoints.emplace_back(now, stunts);
        }
        crossed = view.checkpointsCollected;
        if ((now + TickMs) % 100u == 0u) {
            AppendGhostSample(view, false, ghost.finishMs.has_value(), &ghost.samples);
        }
        ghost.respawns = view.respawnCount;
        ghost.stunts = stunts;
    }
    impl.state = ToRaceState(view);
    impl.timeMs = static_cast<std::uint32_t>(view.timeMs);
    impl.completed = view.raceCompleted;
    return WriteReplayFile(challenge, ghost, sorted, driver, replay, error);
}

std::unique_ptr<RaceSimulation> RaceSimulation::Clone(std::string *error) const {
    auto cloned = sandbox::ClonePhysicsSandbox(impl_->sandbox);
    if (!cloned) {
        if (error != nullptr) {
            *error = "the race could not be copied: " + SandboxErrorText(cloned.Error());
        }
        return nullptr;
    }
    auto impl = std::make_unique<Impl>(std::move(cloned).Value());
    impl->baseInputs = impl_->baseInputs;
    impl->horizonMs = impl_->horizonMs;
    impl->completed = impl_->completed;
    impl->timeMs = impl_->timeMs;
    impl->state = impl_->state;
    return std::unique_ptr<RaceSimulation>(new RaceSimulation(std::move(impl)));
}

Race::Snapshot RaceSimulation::Save() const {
    Race::Snapshot snapshot;
    auto captured = impl_->sandbox.CaptureState();
    if (captured) {
        snapshot.impl_ = std::make_shared<const Race::Snapshot::Impl>(
                Race::Snapshot::Impl{std::move(captured).Value(),
                                     impl_->timeMs});
    }
    return snapshot;
}

std::filesystem::path Renderer::Impl::TrackLightMapCachePath(
        std::uint64_t challengeHash) const {
    if (options.cacheDirectory.empty()) return {};
    CacheKey key;
    key.U64(StandaloneLightMapCacheVersion);
    key.Text("race");
    key.U64(challengeHash);
    key.Bytes(displayConfigBytes.data(), displayConfigBytes.size());
    key.Text("parity-pc3-high-no-aa-no-motion-blur-v1");
    AddPackIdentity(key, *files);
    return std::filesystem::path(options.cacheDirectory) / key.FileName();
}

bool Renderer::HasCachedLighting(const Race &race) const {
    const Race::Impl &raceImpl = *race.impl_;
    const std::filesystem::path path =
            impl_->TrackLightMapCachePath(raceImpl.challengeHash);
    std::error_code error;
    if (!path.empty() && std::filesystem::is_regular_file(path, error)) {
        return true;
    }
    // Campaign tracks ship with TMUF's own light maps, which loading uses
    // as they are.
    return raceImpl.renderScene && *raceImpl.renderScene &&
           ::foreverviewer::Renderer::HasInstalledLightMap(
                   **raceImpl.renderScene, *raceImpl.files,
                   raceImpl.start.mapMood, raceImpl.start.mapName,
                   raceImpl.start.mapAuthor, raceImpl.info.uid);
}

namespace {

// A camera's recorded path keeps a sample every 2 ms of presentation at
// most; samples further apart than 50 ms (a part of the race not shown
// forward) are not interpolated across.
constexpr double HistorySpacingMs = 2.0;
constexpr double HistoryGapMs = 50.0;

std::array<float, 3u> Normalized(std::array<float, 3u> v) {
    const float length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (length > 0.0f) {
        for (float &component : v) component /= length;
    }
    return v;
}

float Dot(const std::array<float, 3u> &a, const std::array<float, 3u> &b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// Between two nearby cameras of a recorded path.
RenderCameraOutput InterpolateCamera(const RenderCameraOutput &from,
                                     const RenderCameraOutput &to,
                                     float blend) {
    const auto mix = [blend](float a, float b) { return a + (b - a) * blend; };
    RenderCameraOutput result = to;
    auto &position = result.transform.position;
    position.x = mix(from.transform.position.x, to.transform.position.x);
    position.y = mix(from.transform.position.y, to.transform.position.y);
    position.z = mix(from.transform.position.z, to.transform.position.z);
    const auto &a = from.transform.rotation;
    auto b = to.transform.rotation;
    if (a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z < 0.0f) {
        b = {-b.w, -b.x, -b.y, -b.z};
    }
    auto &rotation = result.transform.rotation;
    rotation = {mix(a.w, b.w), mix(a.x, b.x), mix(a.y, b.y), mix(a.z, b.z)};
    const float length = std::sqrt(rotation.w * rotation.w +
                                   rotation.x * rotation.x +
                                   rotation.y * rotation.y +
                                   rotation.z * rotation.z);
    if (length > 0.0f) {
        rotation = {rotation.w / length, rotation.x / length,
                    rotation.y / length, rotation.z / length};
    }
    auto &lens = result.lens;
    lens.fieldOfViewDegrees = mix(from.lens.fieldOfViewDegrees,
                                  to.lens.fieldOfViewDegrees);
    lens.parameter1 = mix(from.lens.parameter1, to.lens.parameter1);
    lens.parameter2 = mix(from.lens.parameter2, to.lens.parameter2);
    lens.nearClipDistance = mix(from.lens.nearClipDistance,
                                to.lens.nearClipDistance);
    lens.farClipDistance = mix(from.lens.farClipDistance,
                               to.lens.farClipDistance);
    if (from.nativeBasis && to.nativeBasis) {
        // Blended rows made orthonormal again, in their order.
        std::array<std::array<float, 3u>, 3u> rows;
        for (std::size_t row = 0u; row < 3u; ++row) {
            for (std::size_t column = 0u; column < 3u; ++column) {
                rows[row][column] = mix((*from.nativeBasis)[row * 3u + column],
                                        (*to.nativeBasis)[row * 3u + column]);
            }
        }
        rows[0] = Normalized(rows[0]);
        for (std::size_t row = 1u; row < 3u; ++row) {
            for (std::size_t earlier = 0u; earlier < row; ++earlier) {
                const float along = Dot(rows[row], rows[earlier]);
                for (std::size_t column = 0u; column < 3u; ++column) {
                    rows[row][column] -= along * rows[earlier][column];
                }
            }
            rows[row] = Normalized(rows[row]);
        }
        auto &basis = *result.nativeBasis;
        for (std::size_t row = 0u; row < 3u; ++row) {
            for (std::size_t column = 0u; column < 3u; ++column) {
                basis[row * 3u + column] = rows[row][column];
            }
        }
    }
    return result;
}

// The recorded camera at a moment, if the path covers it: never past its
// ends or across a gap, where the camera would only stand still while the
// race moves on.
std::optional<RenderCameraOutput> RecordedCamera(
        const RaceHistory::CameraPath &path, double clockMs) {
    const auto &cameras = path.cameras;
    const auto afterIndex = cameras.Bound([&](const auto &sample) {
        return sample.clockMs < clockMs;
    });
    const auto *after = cameras.Find(afterIndex);
    if (!after) return std::nullopt;
    if (after->clockMs == clockMs) return after->camera;
    const auto beforeIndex = cameras.Previous(afterIndex);
    if (!beforeIndex || *beforeIndex + 1u != afterIndex) return std::nullopt;
    const auto *before = cameras.Find(*beforeIndex);
    if (!before) return std::nullopt;
    const double span = after->clockMs - before->clockMs;
    if (span > HistoryGapMs) return std::nullopt;
    return InterpolateCamera(
            before->camera, after->camera,
            static_cast<float>((clockMs - before->clockMs) / span));
}

// Forgets a camera's path and states from a moment on.
void ForgetCamera(RaceHistory::CameraPath &path, double fromClockMs) {
    path.cameras.resize(path.cameras.Bound([&](const auto &sample) {
        return sample.clockMs < fromClockMs;
    }));
    path.states.resize(path.states.Bound([&](const auto &sample) {
        return sample.clockMs < fromClockMs;
    }));
}

// Puts a camera back in the state it had when the race last played this
// moment forward, or at rest behind the car without one close enough.
void ResumeCamera(RaceCamera &camera, double clockMs) {
    const auto &states = camera.path.states;
    const auto after = states.Bound([&](const auto &sample) {
        return sample.clockMs <= clockMs;
    });
    const auto before = states.Previous(after);
    const auto *saved = before ? states.Find(*before) : nullptr;
    if (saved && clockMs - saved->clockMs <= HistoryGapMs) {
        camera.controller->Restore(saved->state);
    } else {
        camera.controller->Reset();
    }
}

// Builds TMUF's camera for key 1, 2 or 3, or the environment's default
// camera when the track has none for the key.
bool MakeRaceCamera(const fv::camera::RaceCameraEnvironment &environment,
                    int key, RaceCamera *camera) {
    std::optional<fv::camera::RaceCameraResourceSelection> selection =
            environment.ResourceForCollectorIndex(
                    static_cast<std::uint32_t>(key - 1));
    if (!selection) selection = environment.DefaultResource();
    if (!selection) return false;
    camera->session = std::make_unique<fv::camera::RaceCameraSession>(
            environment, selection->profile, selection->resourceIndex);
    camera->controller =
            std::make_unique<RaceCameraPresentation>(*camera->session);
    camera->internal =
            selection->profile == fv::camera::RaceCameraProfile::Internal;
    return true;
}

}  // namespace

bool Renderer::LoadRace(Race &race, std::string *error) {
    return LoadRace(race, std::string(), error);
}

bool Renderer::LoadRace(Race &race, const std::string &vehicleSkin, std::string *error) {
    const CPlugMaterial::DeviceScope deviceScope(impl_->renderDevice);
    Race::Impl &raceImpl = *race.impl_;
    if (!raceImpl.renderScene) {
        if (error != nullptr) *error = "this race was already loaded";
        return false;
    }
    impl_->prepared.reset();
    impl_->race.reset();
    impl_->renderer.reset();
    LoadMarks marks("load-race");
    const TrackInfo &info = raceImpl.info;
    impl_->vehicle = info.vehicle;
    const char *vehiclePack = VehiclePackName(info.vehicle);
    // The race cameras load from the packs while the scene uploads.
    auto camerasLoad = std::async(std::launch::async, [files = raceImpl.files, vehiclePack] {
        return fv::LoadRaceCameraEnvironment(assets::PackReader(files), vehiclePack);
    });
    auto renderer = std::make_unique<::foreverviewer::Renderer>();
    renderer->SetHudEnabled(true);
    renderer->SetLocalVehicleVisible(true);
    renderer->SetScenePrestartDurationMs(
            sandbox::PhysicsSandboxOptions{}.prestartDurationMs);
    renderer->SetVehicleWaterQuery(
            [session = &raceImpl.sandbox](const std::array<float, 12> &frame,
                                          const fv::Vector3 &speed) {
                return session->EvaluateContinuousWaterSplash(frame, speed);
            });
    renderer->SetLightMapCachePath(
            impl_->TrackLightMapCachePath(raceImpl.challengeHash));
    renderer->SetLightMapBakeThreadCount(impl_->options.lightingThreads);
    renderer->SetLightMapBakeInBackground(impl_->options.lightingInBackground);
    renderer->SetParityDisplayTarget();
    UseGpuCaches(impl_->options.gpu, impl_->options.cacheDirectory);
    std::string rendererError = "no device (Options::gpu)";
    if (impl_->options.gpu == nullptr ||
        !renderer->OpenExternal(*impl_->options.gpu, &rendererError) ||
        !renderer->UploadScene(std::move(*raceImpl.renderScene),
                               *raceImpl.files,
                               EnvironmentPackName(info.environment),
                               vehiclePack, raceImpl.start.mapMood,
                               raceImpl.start.mapName,
                               raceImpl.start.mapAuthor, info.uid, vehicleSkin,
                               std::string(), std::string(),
                               &rendererError)) {
        raceImpl.renderScene.reset();
        if (error != nullptr) *error = rendererError;
        return false;
    }
    raceImpl.renderScene.reset();
    // The track's custom music (its information panel).
    for (const TrackInfo::Download &download : info.downloads) {
        if (download.path.rfind("ChallengeMusics\\", 0) == 0) {
            renderer->SetTrackMusic(*raceImpl.files, download.path);
            break;
        }
    }
    marks.Next("open+upload");
    if (impl_->options.gpu != nullptr) impl_->options.gpu->Vulkan().SaveCaches();
    marks.Next("save-caches");
    fv::Result<fv::camera::RaceCameraEnvironment> cameras = camerasLoad.get();
    if (!cameras) {
        if (error != nullptr) {
            *error = "race cameras could not be loaded: " +
                     cameras.Error().diagnostic;
        }
        return false;
    }
    marks.Next("cameras (wait)");
    // The sandbox's load caches (the packs, which the scene's upload and the
    // cameras shared): a loaded race needs none of them
    // (FOREVERVIEWER_KEEP_LOAD_CACHES=1 keeps them).
    if (std::getenv("FOREVERVIEWER_KEEP_LOAD_CACHES") == nullptr) raceImpl.sandbox.ReleaseLoadCaches();
    if (std::getenv("FVW_MEMORY_LOG") != nullptr) {
        std::fprintf(stderr, "packs held after the race load: %s\n", LiveInstalledPackFiles().c_str());
    }
    RacePresentation presentation;
    presentation.race = &race;
    presentation.cameraEnvironment.emplace(std::move(cameras).Value());
    for (int key = 1; key <= 3; ++key) {
        if (!MakeRaceCamera(*presentation.cameraEnvironment, key,
                            &presentation.cameras[key - 1])) {
            if (error != nullptr) *error = "the track has no race camera";
            return false;
        }
    }
    presentation.cameraKey = 1;
    presentation.history.hud.SetDirectory(impl_->options.cacheDirectory);
    for (auto &camera : presentation.cameras) {
        camera.path.cameras.SetDirectory(impl_->options.cacheDirectory);
        camera.path.states.SetDirectory(impl_->options.cacheDirectory);
    }
    renderer->SetLocalVehicleVisible(!presentation.cameras[0].internal);
    // Prime only the most recent 30-60 seconds of a hidden run. Camera/HUD
    // history before this boundary was never presented; it uses the same
    // uncovered-seek fallback as other unshown regions.
    if (raceImpl.unobservedTicks == 0u) {
        renderer->ObserveState(raceImpl.current);
    } else {
        RaceHistory &history = presentation.history;
        const sandbox::PhysicsSandbox &session = raceImpl.sandbox;
        const std::uint32_t prestartMs =
                sandbox::PhysicsSandboxOptions{}.prestartDurationMs;
        if (!raceImpl.ObservePending([&](const auto &observed) {
            renderer->ObserveState(observed);
            const std::size_t tick = observed.timeMs / TickMs;
            if (history.hud.size() <= tick) history.hud.resize(tick + 1u);
            history.hud[tick] = renderer->SaveRaceHudState();
            // The clock at which a frame shows this tick fully.
            const double clockMs = static_cast<double>(prestartMs) +
                    static_cast<double>(observed.timeMs) + TickMs;
            fv::camera::RaceCameraQuery query;
            query.vehicle = PresentedCameraVehicle(
                    observed, observed, static_cast<std::uint32_t>(clockMs));
            query.segmentCollision =
                    [&session](const fv::camera::SegmentQuery &segment) {
                        return IntersectScene(session, segment);
                    };
            for (RaceCamera &camera : presentation.cameras) {
                const RenderCameraOutput output = camera.controller->Evaluate(
                        query, observed.respawnCount);
                camera.path.cameras.push_back({clockMs, output});
                camera.path.states.push_back(
                        {clockMs, camera.controller->Save()});
                camera.evaluatedClockMs = clockMs;
                camera.evaluated = output;
            }
            presentation.lastCamera = presentation.cameras[0].path.cameras.back().camera;
        }, true)) {
            if (error != nullptr) *error = "the unseen race presentation could not be replayed";
            return false;
        }
    }
    raceImpl.unobserved.clear();
    raceImpl.jumped = false;
    // What was played already follows the race's current controls.
    raceImpl.changedFromMs.reset();
    impl_->renderer = std::move(renderer);
    impl_->race = std::move(presentation);
    return true;
}

void Renderer::ResetRacePresentation() {
    if (impl_->race) impl_->race->race->impl_->jumped = true;
}

struct Renderer::RaceCameras {
    struct One {
        RaceCameraPresentation::State state;
        std::optional<RenderCameraOutput> finish;
        double finishClockMs = 0.0;
        std::optional<double> evaluatedClockMs;
        RenderCameraOutput evaluated;
    };
    std::array<One, 3u> cameras;
    int cameraKey = 1;
    std::optional<double> previousClockMs;
    std::optional<RenderCameraOutput> lastCamera;
};

std::shared_ptr<const Renderer::RaceCameras> Renderer::SaveRaceCameras() const {
    if (!impl_->race) return nullptr;
    const RacePresentation &presentation = *impl_->race;
    auto saved = std::make_shared<RaceCameras>();
    for (std::size_t i = 0; i < presentation.cameras.size(); ++i) {
        const RaceCamera &camera = presentation.cameras[i];
        RaceCameras::One &one = saved->cameras[i];
        one.state = camera.controller->Save();
        one.finish = camera.finish;
        one.finishClockMs = camera.finishClockMs;
        one.evaluatedClockMs = camera.evaluatedClockMs;
        one.evaluated = camera.evaluated;
    }
    saved->cameraKey = presentation.cameraKey;
    saved->previousClockMs = presentation.previousClockMs;
    saved->lastCamera = presentation.lastCamera;
    return saved;
}

void Renderer::RestoreRaceCameras(const RaceCameras &saved) {
    if (!impl_->race) return;
    RacePresentation &presentation = *impl_->race;
    for (std::size_t i = 0; i < presentation.cameras.size(); ++i) {
        RaceCamera &camera = presentation.cameras[i];
        const RaceCameras::One &one = saved.cameras[i];
        camera.controller->Restore(one.state);
        camera.finish = one.finish;
        camera.finishClockMs = one.finishClockMs;
        camera.evaluatedClockMs = one.evaluatedClockMs;
        camera.evaluated = one.evaluated;
    }
    presentation.cameraKey = saved.cameraKey;
    presentation.previousClockMs = saved.previousClockMs;
    presentation.lastCamera = saved.lastCamera;
    presentation.rewound = false;
    presentation.camerasRestored = true;
}

namespace {

std::vector<RacePathOverlay::Point> ConvertRacePath(
        const std::vector<RacePathPoint> &points) {
    std::vector<RacePathOverlay::Point> converted;
    converted.reserve(points.size());
    for (const RacePathPoint &point : points) {
        RacePathOverlay::Point out;
        out.position = {point.position.x, point.position.y, point.position.z};
        out.rotation = glm::quat(point.rotation.w, point.rotation.x,
                                 point.rotation.y, point.rotation.z);
        out.motion = static_cast<RacePathOverlay::Motion>(point.motion);
        out.gate = point.gate;
        out.ring = point.ring;
        converted.push_back(out);
    }
    return converted;
}

}  // namespace

void Renderer::SetRacePath(std::vector<RacePathPoint> points) {
    if (!impl_->renderer) return;
    std::vector<RacePathOverlay::Route> routes(1u);
    routes[0].points = ConvertRacePath(points);
    impl_->renderer->SetRaceRoutes(std::move(routes));
}

void Renderer::SetRaceRoutes(std::vector<RaceRoute> routes) {
    if (!impl_->renderer) return;
    std::vector<RacePathOverlay::Route> converted;
    converted.reserve(routes.size());
    for (const RaceRoute &route : routes) {
        RacePathOverlay::Route out;
        out.points = ConvertRacePath(route.points);
        out.style = static_cast<RacePathOverlay::Style>(route.style);
        out.color = {route.color[0], route.color[1], route.color[2]};
        converted.push_back(std::move(out));
    }
    impl_->renderer->SetRaceRoutes(std::move(converted));
}

std::uint32_t Renderer::CreateHologramMesh(const HologramMesh &mesh) {
    if (!impl_->renderer) return 0u;
    std::vector<RaceHologramOverlay::Vertex> vertices;
    vertices.reserve(mesh.vertices.size());
    for (const HologramVertex &vertex : mesh.vertices) {
        vertices.push_back({{vertex.position.x, vertex.position.y,
                             vertex.position.z},
                            {vertex.normal.x, vertex.normal.y, vertex.normal.z},
                            {vertex.u, vertex.v}});
    }
    std::vector<std::uint32_t> indices;
    indices.reserve(mesh.indices.size());
    for (const std::uint32_t index : mesh.indices) {
        if (index < vertices.size()) indices.push_back(index);
    }
    indices.resize(indices.size() - indices.size() % 3u);
    return impl_->renderer->CreateHologramMesh(vertices, indices);
}

void Renderer::DestroyHologramMesh(std::uint32_t mesh) {
    if (impl_->renderer && mesh != 0u) impl_->renderer->DestroyHologramMesh(mesh);
}

void Renderer::SetRaceOverlays(std::vector<Overlay> overlays) {
    if (!impl_->renderer) return;
    std::vector<foreverviewer::Renderer::Overlay> converted;
    converted.reserve(overlays.size());
    for (const Overlay &t : overlays) {
        foreverviewer::Renderer::Overlay out;
        out.text = t.text;
        out.image = t.image;
        out.x = t.x;
        out.y = t.y;
        out.height = t.height;
        out.scaleX = t.scaleX;
        out.scaleY = t.scaleY;
        out.rotation = t.rotation;
        out.color = {{t.color[0], t.color[1], t.color[2], t.color[3]}};
        out.centered = t.centered;
        out.anchor = t.anchor;
        out.world = {t.world[0], t.world[1], t.world[2]};
        converted.push_back(std::move(out));
    }
    impl_->renderer->SetOverlays(std::move(converted));
}

std::uint32_t Renderer::AddRaceImage(const std::uint8_t *rgba, std::uint32_t width, std::uint32_t height) {
    return impl_->renderer ? impl_->renderer->AddOverlayImage(rgba, width, height) : 0u;
}

void Renderer::SetRaceHudParts(const HudParts &parts) {
    if (!impl_->renderer) return;
    foreverviewer::Renderer::HudParts out;
    out.challengeInfo = parts.challengeInfo;
    out.music = parts.music;
    out.countdown = parts.countdown;
    out.raceTime = parts.raceTime;
    out.speed = parts.speed;
    out.checkpoints = parts.checkpoints;
    out.stunts = parts.stunts;
    impl_->renderer->SetHudParts(out);
}

void Renderer::SetRaceTriangles(std::vector<Triangles> batches) {
    if (!impl_->renderer) return;
    std::vector<foreverviewer::MediaTriangles::Batch> out;
    out.reserve(batches.size());
    for (Triangles &b : batches) {
        foreverviewer::MediaTriangles::Batch batch;
        batch.screen = b.screen;
        batch.vertices.reserve(b.vertices.size());
        for (const TriangleVertex &v : b.vertices)
            batch.vertices.push_back({{v.position[0], v.position[1], v.position[2]}, {v.color[0], v.color[1], v.color[2], v.color[3]}});
        batch.indices = std::move(b.indices);
        out.push_back(std::move(batch));
    }
    impl_->renderer->SetTriangles(std::move(out));
}

void Renderer::SetRaceMediaEffects(const MediaEffects *effects) {
    if (!impl_->renderer) return;
    if (effects == nullptr) {
        impl_->renderer->SetMediaEffects(std::nullopt);
        return;
    }
    foreverviewer::Renderer::MediaEffects out;
    out.bloom = effects->bloom;
    out.colors = effects->colors;
    out.colorsIntensity = effects->colorsIntensity;
    out.colorsFarIntensity = effects->colorsFarIntensity;
    out.colorsDistance = effects->colorsDistance;
    out.colorsFarDistance = effects->colorsFarDistance;
    for (std::size_t i = 0; i < 12u; ++i) {
        out.colorsNear[i] = effects->colorsNear[i];
        out.colorsFar[i] = effects->colorsFar[i];
    }
    out.depthOfField = effects->depthOfField;
    out.lensSize = effects->lensSize;
    out.forceFocus = effects->forceFocus;
    out.focusZ = effects->focusZ;
    out.lightTrails = effects->lightTrails;
    impl_->renderer->SetMediaEffects(out);
}

void Renderer::RemoveRaceImage(std::uint32_t image) {
    if (impl_->renderer) impl_->renderer->RemoveOverlayImage(image);
}

void Renderer::SetRaceHolograms(std::vector<Hologram> holograms) {
    if (!impl_->renderer) return;
    std::vector<RaceHologramOverlay::Instance> converted;
    converted.reserve(holograms.size());
    for (const Hologram &hologram : holograms) {
        RaceHologramOverlay::Instance out;
        out.mesh = hologram.mesh;
        out.position = {hologram.position.x, hologram.position.y,
                        hologram.position.z};
        out.rotation = glm::quat(hologram.rotation.w, hologram.rotation.x,
                                 hologram.rotation.y, hologram.rotation.z);
        out.scale = {hologram.scale.x, hologram.scale.y, hologram.scale.z};
        out.color = {hologram.color[0], hologram.color[1], hologram.color[2],
                     hologram.color[3]};
        out.look = static_cast<RaceHologramOverlay::Look>(hologram.look);
        out.emphasis = hologram.emphasis;
        out.onTop = hologram.onTop;
        converted.push_back(out);
    }
    impl_->renderer->SetRaceHolograms(std::move(converted));
}

std::optional<Renderer::FrameView> Renderer::LastRaceFrameView() const {
    if (!impl_->renderer) return std::nullopt;
    const auto last = impl_->renderer->LastFrameCamera();
    if (!last) return std::nullopt;
    FrameView v;
    const float *m = &last->viewProjection[0][0];
    for (int i = 0; i < 16; ++i) v.viewProjection[static_cast<std::size_t>(i)] = m[i];
    v.eye = {last->eye.x, last->eye.y, last->eye.z};
    v.width = last->size.x;
    v.height = last->size.y;
    return v;
}

std::optional<std::array<float, 2u>> Renderer::ProjectRacePoint(
        const Vec3 &point) const {
    if (!impl_->renderer) return std::nullopt;
    const auto projected = impl_->renderer->ProjectToLastFrame(
            {point.x, point.y, point.z});
    if (!projected) return std::nullopt;
    return std::array<float, 2u>{projected->x, projected->y};
}

std::optional<Ray> Renderer::RaceRay(float x, float y) const {
    if (!impl_->renderer) return std::nullopt;
    const auto ray = impl_->renderer->RayThroughLastFrame({x, y});
    if (!ray) return std::nullopt;
    return Ray{{ray->first.x, ray->first.y, ray->first.z},
               {ray->second.x, ray->second.y, ray->second.z}};
}

std::optional<Camera> Renderer::LastRaceCamera() const {
    if (!impl_->race || !impl_->race->lastCamera ||
        !impl_->race->lastCamera->nativeBasis) {
        return std::nullopt;
    }
    // The inverse of ToRenderCamera: the basis holds right, up, and
    // forward as its columns.
    const RenderCameraOutput &last = *impl_->race->lastCamera;
    const auto &r = *last.nativeBasis;
    Camera camera;
    camera.position = {last.transform.position.x, last.transform.position.y,
                       last.transform.position.z};
    camera.target = {camera.position.x + r[2], camera.position.y + r[5],
                     camera.position.z + r[8]};
    camera.up = {r[1], r[4], r[7]};
    camera.verticalFovDegrees = last.lens.fieldOfViewDegrees;
    if (last.lens.nearClipDistance > 0.0f) {
        camera.nearClip = last.lens.nearClipDistance;
    }
    if (last.lens.farClipDistance > camera.nearClip) {
        camera.farClip = last.lens.farClipDistance;
    }
    return camera;
}

void Renderer::HoldRaceGhost(std::optional<GhostPose> pose) {
    if (!impl_->renderer) return;
    if (!pose) {
        impl_->renderer->HoldGhost(std::nullopt);
        return;
    }
    ::foreverviewer::Renderer::GhostPose held;
    held.position = {pose->position.x, pose->position.y, pose->position.z};
    held.rotation = glm::quat(pose->rotation.w, pose->rotation.x,
                              pose->rotation.y, pose->rotation.z);
    held.brake = pose->brake;
    impl_->renderer->HoldGhost(held);
}

bool Renderer::SetRaceCrowd(CrowdRuns runs, std::vector<CrowdCar> cars, std::vector<std::string> skins,
                            std::string *error) {
    if (!impl_->renderer) {
        if (error) *error = "no renderer";
        return false;
    }
    if (!cars.empty()) {
        if (!ValidCrowdRuns(runs, error)) return false;
        if (cars.size() > 0xffffffu) {
            if (error) *error = "more than 16777215 cars";
            return false;
        }
        for (std::size_t car = 0u; car < cars.size(); ++car)
            if (cars[car].run >= runs.runs || cars[car].skin > skins.size()) {
                if (error)
                    *error = "car " + std::to_string(car) +
                            (cars[car].run >= runs.runs
                                     ? " follows run " + std::to_string(cars[car].run) + " of " + std::to_string(runs.runs)
                                     : " has skin " + std::to_string(cars[car].skin) + " of " + std::to_string(skins.size()));
                return false;
            }
    }
    // The skins' car images (each skin zip's Diffuse.dds).
    std::vector<std::vector<std::uint8_t>> images(cars.empty() ? 0u : skins.size());
    for (std::size_t skin = 0u; skin < images.size(); ++skin) {
        std::vector<std::uint8_t> zip;
        if (!ReadSkinZip(impl_->files.get(), skins[skin], &zip, error)) return false;
        if (!assets::ExtractZipEntry(zip, "Diffuse.dds", &images[skin])) {
            if (error) *error = "the skin " + skins[skin] + " has no car image (Diffuse.dds)";
            return false;
        }
    }
    // Skin 0: the car's Default.zip, as TMUF dresses a ghost that names no
    // skin (else, where the installation has none, the car's own image).
    std::uint32_t shift = 0u;
    if (!cars.empty() && impl_->vehicle) {
        std::vector<std::uint8_t> zip, image;
        std::string ignored;
        if (ReadSkinZip(impl_->files.get(), DefaultSkinPath(*impl_->vehicle), &zip, &ignored) &&
            assets::ExtractZipEntry(zip, "Diffuse.dds", &image)) {
            images.insert(images.begin(), std::move(image));
            shift = 1u;
        }
    }
    std::vector<std::uint32_t> words;
    words.reserve(cars.size() * 4u);
    for (const CrowdCar &car : cars)
        words.insert(words.end(), {car.run, static_cast<std::uint32_t>(car.startMs), car.skin + shift, 0u});
    impl_->renderer->SetCrowd(CrowdRunsToRenderer(std::move(runs)), std::move(words), std::move(images));
    return true;
}

bool Renderer::MoveRaceCrowd(const std::vector<GhostPose> &poses, const std::vector<float> &rolled) {
    if (!impl_->renderer || poses.empty() || poses.size() != rolled.size()) return false;
    std::vector<std::vector<GhostPose>> runs;
    runs.reserve(poses.size());
    for (const GhostPose &pose : poses) runs.push_back({pose});
    return impl_->renderer->MoveCrowd(CrowdRunsToRenderer(PackCrowdRuns(runs, 10u)), rolled);
}

void Renderer::SetRaceCrowdOptions(const CrowdOptions &options) {
    if (!impl_->renderer) return;
    foreverviewer::Renderer::CrowdOptions made;
    made.shadows = options.shadows;
    made.ownReflections = options.ownReflections;
    made.ownLightFromMap = options.ownLightFromMap;
    made.flares = options.flares;
    made.glass = options.glass;
    made.wheels = options.wheels;
    made.detailPixels = std::max(options.detailPixels, 0.01f);
    made.rays = options.rays;
    made.shadowDepthFromRays = options.shadowDepthFromRays;
    impl_->renderer->SetCrowdOptions(made);
}

void Renderer::SetRaceFlaresHiddenByCarGlass(bool hidden) {
    if (impl_->renderer) impl_->renderer->SetFlaresHiddenByCarGlass(hidden);
}

void Renderer::SetRaceGhostOwnLighting(bool enabled) {
    if (impl_->renderer) impl_->renderer->SetGhostOwnLighting(enabled);
}

void Renderer::SetRaceGhost(std::vector<GhostPose> poses) {
    if (!impl_->renderer) return;
    std::vector<std::array<float, 3u>> positions;
    std::vector<std::array<float, 4u>> rotations;
    std::vector<float> brakes;
    positions.reserve(poses.size());
    rotations.reserve(poses.size());
    brakes.reserve(poses.size());
    for (const GhostPose &pose : poses) {
        positions.push_back({pose.position.x, pose.position.y,
                             pose.position.z});
        rotations.push_back({pose.rotation.w, pose.rotation.x,
                             pose.rotation.y, pose.rotation.z});
        brakes.push_back(pose.brake);
    }
    impl_->renderer->ConfigureGhostTrajectory(
            std::move(positions), std::move(rotations), TickMs,
            std::move(brakes));
}

void Renderer::RenderRace(const RaceFrame &frame, const Target &target) {
    if (!impl_->renderer || !impl_->race ||
        (!frame.cameraOnly && (target.width <= 0 || target.height <= 0))) {
        return;
    }
    ::foreverviewer::Renderer &renderer = *impl_->renderer;
    RacePresentation &presentation = *impl_->race;
    Race::Impl &race = *presentation.race->impl_;
    RaceHistory &history = presentation.history;
    const std::uint32_t prestartMs =
            sandbox::PhysicsSandboxOptions{}.prestartDurationMs;
    // The game's clock counts whole milliseconds (NativeRaceClockUs), unless
    // the host asks for its own exact time.
    const double clockMs = frame.exactClock ? std::max(0.0, frame.clockMs)
                                            : std::floor(std::max(0.0, frame.clockMs));
    // Every camera ran all along: switching only changes the one shown.
    presentation.cameraKey = std::clamp(frame.camera, 1, 3);
    RaceCamera &shown = presentation.cameras[presentation.cameraKey - 1];
    if (race.changedFromMs) {
        // The race runs differently from then on.
        for (RaceCamera &camera : presentation.cameras) {
            ForgetCamera(camera.path, prestartMs +
                                 static_cast<double>(*race.changedFromMs));
        }
        const std::size_t lastTick = *race.changedFromMs / TickMs;
        if (history.hud.size() > lastTick + 1u) {
            history.hud.resize(lastTick + 1u);
        }
        race.changedFromMs.reset();
    }
    if (presentation.rewound && !frame.rewinding && !presentation.camerasRestored) {
        for (RaceCamera &camera : presentation.cameras) {
            ResumeCamera(camera, clockMs);
            camera.evaluatedClockMs.reset();
            if (!race.current.raceCompleted) camera.finish.reset();
        }
        presentation.rewound = false;
    }
    if (race.jumped) {
        renderer.ResetRacePresentation();
        // A rewind keeps the cameras on their recorded paths; cameras just
        // restored stay as they were put.
        if (!frame.rewinding && !presentation.camerasRestored) {
            for (RaceCamera &camera : presentation.cameras) {
                camera.controller->Reset();
                camera.evaluatedClockMs.reset();
                camera.finish.reset();
            }
        }
        race.jumped = false;
        // The HUD shows the moment jumped to at once, not only once the
        // race moves on from it (a restart waits through the countdown).
        if (race.unobservedTicks == 0u) {
            race.unobserved.push_back(race.current);
            race.unobservedTicks = 1u;
        }
    }
    presentation.camerasRestored = false;
    if (!race.ObservePending([&](const auto &observed) {
        renderer.ObserveState(observed);
        // A tick seen before shows the HUD it had then; a new one is kept.
        const std::size_t tick = observed.timeMs / TickMs;
        const auto *saved = history.hud.Find(tick);
        if (saved && *saved) {
            renderer.RestoreRaceHudState(**saved);
        } else {
            if (history.hud.size() <= tick) history.hud.resize(tick + 1u);
            history.hud[tick] = renderer.SaveRaceHudState();
        }
    }, true)) return;
    race.unobserved.clear();

    // The countdown plays only from the race start; a race rewound there
    // later waits at the line instead.
    const bool countdown = clockMs < prestartMs && race.current.timeMs == 0u;
    // Time passes for flares and the like while a rewind runs the clock
    // backwards.
    const double clockStepMs = presentation.previousClockMs
            ? clockMs - *presentation.previousClockMs
            : 0.0;
    const float frameSeconds = static_cast<float>(
            (frame.rewinding ? std::abs(clockStepMs)
                             : std::max(0.0, clockStepMs)) /
            1000.0);
    presentation.previousClockMs = clockMs;
    const float blend = frame.exactBlend || frame.exactClock ? std::clamp(frame.tickBlend, 0.0f, 1.0f)
                                                             : NativeTickBlend(frame.tickBlend);

    sandbox::PhysicsSandboxStateView visible;
    sandbox::PhysicsSandboxStateView particleEmitter;
    sandbox::PhysicsSandboxStateView effects;
    if (countdown) {
        visible = race.countdown;
        visible.racePresentationTimeMs =
                static_cast<std::int32_t>(clockMs) -
                static_cast<std::int32_t>(prestartMs);
        particleEmitter = race.current;
        effects = race.current;
    } else {
        const double raceMs = static_cast<double>(race.previous.timeMs) +
                (static_cast<double>(race.current.timeMs) -
                 static_cast<double>(race.previous.timeMs)) * blend;
        const auto samples = EvaluateVehiclePresentationSamples(
                race.preceding, race.previous, race.current, blend,
                static_cast<std::uint64_t>(raceMs));
        visible = samples.visible;
        particleEmitter = samples.particleEmitter;
        effects = samples.effects;
        ApplyStartingWheelCorpusPose(visible, race.startingWheelContact);
        SynchronizeVehicleWheelAnimation(effects, visible);
        ApplyStartingWheelCorpusPose(effects, race.startingWheelContact);
    }
    // The manager advances with the presented adapter clock, independently
    // of the interpolation window the host supplies for the vehicle source.
    effects.timeMs = VehicleParticleManagerRaceTime(clockMs, prestartMs);

    fv::camera::RaceCameraQuery query;
    const auto cameraTimeMs = static_cast<std::uint32_t>(std::min(
            clockMs,
            static_cast<double>(std::numeric_limits<std::uint32_t>::max())));
    query.vehicle = countdown
            ? CountdownCameraVehicle(visible, race.start, cameraTimeMs)
            : PresentedCameraVehicle(race.current, visible, cameraTimeMs);
    const sandbox::PhysicsSandbox &session = race.sandbox;
    query.segmentCollision = [&session](
                                     const fv::camera::SegmentQuery &segment) {
        return IntersectScene(session, segment);
    };
    // The race cameras run on behind a host's own view and behind each
    // other, so that each stands where it should whenever it is shown.
    RenderCameraOutput camera;
    if (frame.rewinding) {
        // A rewind retraces the path the camera shown took forward. Where
        // the race was not shown forward, the camera carries on from its
        // nearest earlier state instead of standing still.
        presentation.rewound = true;
        if (const auto recorded = RecordedCamera(shown.path, clockMs)) {
            camera = *recorded;
        } else {
            ResumeCamera(shown, clockMs);
            shown.evaluatedClockMs.reset();
            camera = shown.controller->Evaluate(query,
                                                race.current.respawnCount);
        }
    } else {
        for (RaceCamera &each : presentation.cameras) {
            RenderCameraOutput output;
            bool evaluated = false;
            if (each.finish) {
                output = EvaluateDefaultFinishCamera(
                        *each.finish,
                        static_cast<std::uint64_t>(clockMs -
                                                   each.finishClockMs));
            } else if (each.evaluatedClockMs == clockMs) {
                // A still race: the camera stays as it was, rather than
                // being stepped again over no time.
                output = each.evaluated;
            } else {
                output = each.controller->Evaluate(query,
                                                   race.current.respawnCount);
                evaluated = true;
                each.evaluatedClockMs = clockMs;
                each.evaluated = output;
                if (!countdown && race.current.raceCompleted) {
                    each.finish = output;
                    each.finishClockMs = clockMs;
                }
            }
            // Played forward from here: what was recorded later is
            // replaced.
            RaceHistory::CameraPath &path = each.path;
            ForgetCamera(path, clockMs);
            const auto *lastCamera = path.cameras.Last();
            if (!lastCamera || clockMs >= lastCamera->clockMs + HistorySpacingMs) {
                path.cameras.push_back({clockMs, output});
            }
            // The camera's state once per tick, to carry on from.
            const auto tick = [](double time) {
                return std::floor(time / static_cast<double>(TickMs));
            };
            const auto *lastState = path.states.Last();
            if (evaluated && (!lastState ||
                              tick(lastState->clockMs) <
                                      tick(clockMs))) {
                path.states.push_back({clockMs, each.controller->Save()});
            }
            if (&each == &shown) camera = output;
        }
    }
    presentation.lastCamera = camera;
    if (frame.cameraOnly) return;
    // The host's own view shows the race from elsewhere, the car always in
    // it.
    if (frame.viewCamera) camera = ToRenderCamera(*frame.viewCamera);
    renderer.SetLocalVehicleVisible(frame.vehicle &&
                                    (frame.viewCamera.has_value() ||
                                     !shown.internal));
    // A race without its car (the host shows none): no shadow of it either.
    renderer.SetLocalVehicleShadowVisible(frame.vehicle);

    renderer.SetExternalTarget(target.image, target.width,
                               target.height);
    renderer.SetHudEnabled(frame.hud);
    renderer.SetRaceHudPresentationTimeMs(cameraTimeMs);
    renderer.ObserveRaceCountdownPresentation(
            static_cast<std::int32_t>(std::clamp(
                    std::floor(clockMs) - prestartMs,
                    static_cast<double>(std::numeric_limits<std::int32_t>::min()),
                    static_cast<double>(std::numeric_limits<std::int32_t>::max()))),
            frame.interfaceTimeMs.value_or(std::chrono::duration_cast<
                    std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count()));
    renderer.SetOverlayClock(frame.interfaceTimeMs
            ? std::optional<double>(static_cast<double>(*frame.interfaceTimeMs) / 1000.0)
            : std::nullopt);
    renderer.SetAnimationClock((clockMs - prestartMs) / 1000.0);
    renderer.SetPresentationFrameDeltaSeconds(frameSeconds);
    renderer.PublishFlarePresentation(
            camera, visible,
            countdown ? static_cast<double>(visible.racePresentationTimeMs)
                      : NativeVehicleFlareGhostPresentationTime(
                                static_cast<double>(race.previous.timeMs),
                                static_cast<double>(race.current.timeMs),
                                blend));
    renderer.UpdateShaderFunctions(LocalSceneAdapterTimeMs(
            visible.racePresentationTimeMs, prestartMs));
    renderer.Draw(camera, visible, nullptr, &particleEmitter, true, true,
                  countdown ? nullptr : &effects);
}

}  // namespace foreverviewer::embed
