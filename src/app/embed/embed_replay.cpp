// TMUF replays written for a host: a ghost recorded from a race played in
// the sandbox, wrapped as TMUF writes a CGameCtnReplayRecord. The packing of
// the car's state follows TMUF's own replays field for field (checked
// against Nadeo's campaign ghosts): fixed-point values truncate toward zero.

#include <foreverviewer/embed.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <zlib.h>

#include "app/embed/embed_internal.h"
#include "format/compression/lzo1x.h"
#include "format/replay/replay_file.h"

namespace foreverviewer::embed {

using namespace detail;

namespace {

constexpr float Pi = 3.14159265358979323846f;
constexpr float WheelSpinPeriod = 1608.495483398438f;
constexpr std::uint32_t SampleBytes = 61u;
constexpr std::uint32_t SampleStepMs = 100u;
// Ghost input clocks start the race here.
constexpr std::uint32_t InputClockStartMs = 100000u;
constexpr std::uint32_t NoTime = 0xffffffffu;

constexpr std::uint32_t ReplayClass = 0x03093000u;
constexpr std::uint32_t GhostClass = 0x03092000u;
constexpr std::uint32_t VehicleStateClass = 0x0a02b000u;
constexpr std::uint32_t Facade = 0xfacade01u;
constexpr std::uint32_t Skippable = 0x534b4950u;  // "PIKS"
// Archive identifiers: a new string kept for later references.
constexpr std::uint32_t NewIdentifier = 0x40000000u;
constexpr std::uint32_t NewUniqueIdentifier = 0x80000000u;
constexpr std::uint32_t NoIdentifier = 0xffffffffu;

template <typename Integer>
Integer Truncate(double value) {
    const double low = static_cast<double>(std::numeric_limits<Integer>::min());
    const double high = static_cast<double>(std::numeric_limits<Integer>::max());
    if (!std::isfinite(value)) return 0;
    return static_cast<Integer>(std::clamp(std::trunc(value), low, high));
}

// A value in [low, high] as an unsigned fixed-point number of so many bits.
template <typename Integer>
Integer Unit(double value, double low, double high) {
    return Truncate<Integer>((value - low) / (high - low) *
                             static_cast<double>(std::numeric_limits<Integer>::max()));
}

class Bytes {
public:
    void U8(std::uint8_t value) { data_.push_back(value); }
    void U16(std::uint16_t value) {
        U8(static_cast<std::uint8_t>(value));
        U8(static_cast<std::uint8_t>(value >> 8u));
    }
    void I16(std::int16_t value) { U16(static_cast<std::uint16_t>(value)); }
    void I8(std::int8_t value) { U8(static_cast<std::uint8_t>(value)); }
    void U32(std::uint32_t value) {
        U16(static_cast<std::uint16_t>(value));
        U16(static_cast<std::uint16_t>(value >> 16u));
    }
    void F32(float value) {
        std::uint32_t bits = 0u;
        std::memcpy(&bits, &value, sizeof bits);
        U32(bits);
    }
    void String(const std::string &text) {
        U32(static_cast<std::uint32_t>(text.size()));
        Raw(text.data(), text.size());
    }
    void Raw(const void *data, std::size_t size) {
        const auto *bytes = static_cast<const std::uint8_t *>(data);
        data_.insert(data_.end(), bytes, bytes + size);
    }
    void Append(const Bytes &other) { Raw(other.data_.data(), other.data_.size()); }
    // An archive identifier: the table's version before the first, then a
    // new string or, for one written before, its place in the table.
    void Identifier(const std::string &text, std::uint32_t kind = NewIdentifier) {
        if (!identifiersStarted_) {
            U32(3u);
            identifiersStarted_ = true;
        }
        if (text.empty()) {
            U32(NoIdentifier);
            return;
        }
        const auto known = std::find(identifiers_.begin(), identifiers_.end(), text);
        if (known != identifiers_.end()) {
            U32(NewIdentifier | static_cast<std::uint32_t>(known - identifiers_.begin() + 1));
            return;
        }
        identifiers_.push_back(text);
        U32(kind);
        String(text);
    }
    // A chunk old readers may skip: its id, the marker and its size.
    void SkippableChunk(std::uint32_t chunk, const Bytes &payload) {
        U32(chunk);
        U32(Skippable);
        U32(static_cast<std::uint32_t>(payload.data_.size()));
        Append(payload);
    }
    std::size_t Size() const { return data_.size(); }
    const std::vector<std::uint8_t> &Data() const { return data_; }
    std::vector<std::uint8_t> &Data() { return data_; }

private:
    std::vector<std::uint8_t> data_;
    std::vector<std::string> identifiers_;
    bool identifiersStarted_ = false;
};

// A direction as TMUF packs it: the logarithm of its length (thousandths),
// then its heading and pitch, nothing for a zero vector.
void PackDirection(Bytes &out, float x, float y, float z) {
    const double length = std::sqrt(static_cast<double>(x) * x + static_cast<double>(y) * y +
                                    static_cast<double>(z) * z);
    if (!(length > 0.0)) {
        out.I16(std::numeric_limits<std::int16_t>::min());
        out.I8(0);
        out.I8(0);
        return;
    }
    out.I16(Truncate<std::int16_t>(std::log(length) * 1000.0));
    out.I8(Truncate<std::int8_t>(std::atan2(static_cast<double>(y), static_cast<double>(x)) / Pi * 127.0));
    out.I8(Truncate<std::int8_t>(std::asin(std::clamp(z / length, -1.0, 1.0)) / (Pi / 2.0) * 127.0));
}

std::string GhostUid(const std::vector<ControlEvent> &controls, const std::string &trackUid,
                     std::uint32_t timeMs) {
    CacheKey key;
    key.Text(trackUid);
    key.U64(timeMs);
    for (const ControlEvent &event : controls) {
        key.U64((static_cast<std::uint64_t>(static_cast<std::uint32_t>(event.timeMs)) << 32u) ^
                (static_cast<std::uint64_t>(event.control) << 24u) ^
                static_cast<std::uint32_t>(event.value));
    }
    static const char Alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";
    std::string uid;
    std::uint64_t state = key.Value();
    for (int index = 0; index < 27; ++index) {
        state ^= state >> 33u;
        state *= 0xff51afd7ed558ccdull;
        state ^= state >> 29u;
        uid.push_back(Alphabet[state & 63u]);
    }
    return uid;
}

const char *ActionName(Control control) {
    switch (control) {
    case Control::Accelerate: return "Accelerate";
    case Control::Brake: return "Brake";
    case Control::SteerLeft: return "SteerLeft";
    case Control::SteerRight: return "SteerRight";
    case Control::Steer: return "Steer";
    case Control::Gas: return "Gas";
    case Control::Respawn: return "Respawn";
    }
    return "";
}

}  // namespace

namespace detail {

void AppendGhostSample(const sandbox::PhysicsSandboxStateView &view, bool start, bool finished,
                       std::vector<std::uint8_t> *samples) {
    Bytes out;
    const auto &car = view.car;
    out.F32(car.position.x);
    out.F32(car.position.y);
    out.F32(car.position.z);
    // The rotation as an angle and its axis' heading and pitch.
    const double w = std::clamp(static_cast<double>(car.rotationW), -1.0, 1.0);
    const double angle = std::acos(w);
    const double sine = std::sin(angle);
    double axisX = 1.0, axisY = 0.0, axisZ = 0.0;
    if (sine > 1e-9) {
        axisX = car.rotationX / sine;
        axisY = car.rotationY / sine;
        axisZ = car.rotationZ / sine;
    }
    out.U16(Truncate<std::uint16_t>(angle / Pi * 65535.0));
    out.I16(Truncate<std::int16_t>(std::atan2(axisY, axisX) / Pi * 32767.0));
    out.I16(Truncate<std::int16_t>(std::asin(std::clamp(axisZ, -1.0, 1.0)) / (Pi / 2.0) * 32767.0));
    if (start) {
        // The race's start: the car still, its wheels and pilot at rest.
        PackDirection(out, 0.0f, 0.0f, 0.0f);
        PackDirection(out, 0.0f, 0.0f, 0.0f);
        out.U16(Unit<std::uint16_t>(0.0, -1000.0, 10000.0));
        out.U16(Unit<std::uint16_t>(0.0, -1000.0, 1000.0));
        out.U16(0u);
        for (int wheel = 0; wheel < 4; ++wheel) out.U16(0u);
        const std::uint8_t rest[] = {0x7f, 0, 0, 0, 0, 0x7f, 0x7f, 0, 0x7f,
                                     0x7f, 0, 0x7f, 0, 0x7f, 0, 0x7f, 0, 0x28, 0, 0, 0};
        out.Raw(rest, sizeof rest);
    } else {
        PackDirection(out, car.linearSpeed.x, car.linearSpeed.y, car.linearSpeed.z);
        PackDirection(out, car.angularSpeed.x, car.angularSpeed.y, car.angularSpeed.z);
        out.U16(Unit<std::uint16_t>(car.signedSpeed, -1000.0, 10000.0));
        out.U16(Unit<std::uint16_t>(car.sideSpeed, -1000.0, 1000.0));
        out.U16(Unit<std::uint16_t>(car.condition.rpm, 0.0, 30000.0));
        for (const auto &wheel : car.wheelVisuals) {
            float spin = std::fmod(wheel.spinAngle, WheelSpinPeriod);
            if (spin < 0.0f) spin += WheelSpinPeriod;
            out.U16(Unit<std::uint16_t>(spin, 0.0, WheelSpinPeriod));
        }
        out.U8(Unit<std::uint8_t>(view.steering, -1.0, 1.0));
        out.U8(Unit<std::uint8_t>(view.accelerate, 0.0, 1.0));
        out.U8(Unit<std::uint8_t>(view.brake, 0.0, 1.0));
        out.U8(0u);
        out.U8(0u);
        out.U8(Unit<std::uint8_t>(car.pilotHeadRotateX, -1.0, 1.0));
        out.U8(Unit<std::uint8_t>(car.pilotHeadRotateZ, -1.0, 1.0));
        out.U8(0u);
        // The front wheels' steering angle, from the front left's turn.
        const auto &front = car.wheelVisuals[0].surfaceRotation;
        out.U8(Unit<std::uint8_t>(std::atan2(-front.basisX.z, front.basisX.x), -Pi, Pi));
        for (const auto &wheel : car.wheelVisuals) {
            out.U8(Unit<std::uint8_t>(-wheel.suspensionOffsetY, -2.0, 2.0));
            out.U8(wheel.contactMaterialId == 0xffffu ? std::uint8_t{0}
                                                      : static_cast<std::uint8_t>(wheel.contactMaterialId));
        }
        out.U8(static_cast<std::uint8_t>(0x28u | (car.gearChanged ? 1u : 0u)));
        // Each wheel's contact and slip (once finished, the car skids to a
        // stop on all four), and first gear.
        std::uint32_t wheels = car.condition.gear == 1 ? 0x4000u : 0u;
        for (std::size_t wheel = 0u; wheel < 4u; ++wheel) {
            const bool contact = car.condition.wheelGroundContact[wheel];
            const bool sliding = finished || car.condition.wheelSliding[wheel];
            wheels |= ((contact ? 2u : 0u) | (sliding ? 1u : 0u)) << (6u + 2u * wheel);
        }
        out.U16(static_cast<std::uint16_t>(wheels));
        out.U8(0u);
    }
    samples->insert(samples->end(), out.Data().begin(), out.Data().end());
}

bool WriteReplayFile(const std::vector<std::uint8_t> &challenge, const GhostRecord &ghost,
                     const std::vector<ControlEvent> &controls, const ReplayDriver &driver,
                     std::vector<std::uint8_t> *replay, std::string *error) {
    const auto fail = [error](std::string message) {
        if (error != nullptr) *error = std::move(message);
        return false;
    };
    ReplayFile track;
    const ReplayFileReadError read = challenge.empty()
            ? ReplayFileReadError::InvalidRequest
            : ReadChallengeBytes(challenge.data(), challenge.size(), &track);
    if (read != ReplayFileReadError::Success) {
        return fail(std::string("not a readable Challenge.Gbx (") + ReplayFileReadErrorName(read) + ")");
    }
    const ReplayChallengeMetadata &map = track.ChallengeMetadata();
    const std::uint32_t timeMs = ghost.finishMs.value_or(NoTime);
    const std::uint32_t durationMs = ghost.finishMs.value_or(ghost.endMs);

    // The ghost's car, packed then deflated.
    Bytes states;
    states.U32(VehicleStateClass);
    states.U32(1u);
    states.U32(0u);
    states.U32(SampleStepMs);
    states.U32(9u);
    states.U32(static_cast<std::uint32_t>(ghost.samples.size()));
    states.Raw(ghost.samples.data(), ghost.samples.size());
    states.U32(static_cast<std::uint32_t>(ghost.samples.size() / SampleBytes));
    states.U32(0u);
    states.U32(SampleBytes);
    uLongf deflatedSize = compressBound(static_cast<uLong>(states.Size()));
    std::vector<std::uint8_t> deflated(deflatedSize);
    if (compress2(deflated.data(), &deflatedSize, states.Data().data(), static_cast<uLong>(states.Size()),
                  Z_BEST_COMPRESSION) != Z_OK) {
        return fail("the ghost could not be compressed");
    }
    deflated.resize(deflatedSize);

    // The replay's body: the track, then the ghost.
    Bytes body;
    body.U32(0x03093002u);
    body.String(std::string(challenge.begin(), challenge.end()));
    {
        Bytes none;
        none.U32(0xffffffffu);
        body.SkippableChunk(0x03093007u, none);
    }
    body.U32(0x03093014u);
    body.U32(10u);
    body.U32(1u);
    body.U32(1u);
    body.U32(GhostClass);
    body.U32(0x0303f005u);
    body.U32(static_cast<std::uint32_t>(states.Size()));
    body.U32(static_cast<std::uint32_t>(deflated.size()));
    body.Raw(deflated.data(), deflated.size());
    const auto natural = [&](std::uint32_t chunk, std::uint32_t value) {
        Bytes payload;
        payload.U32(value);
        body.SkippableChunk(chunk, payload);
    };
    natural(0x03092005u, timeMs);
    natural(0x03092008u, ghost.respawns);
    {
        // The light trail's color.
        Bytes trail;
        trail.F32(1.0f);
        trail.F32(0.0f);
        trail.F32(0.0f);
        body.SkippableChunk(0x03092009u, trail);
    }
    natural(0x0309200au, ghost.stunts);
    {
        Bytes crossings;
        crossings.U32(static_cast<std::uint32_t>(ghost.checkpoints.size()));
        for (const auto &[crossedMs, stunts] : ghost.checkpoints) {
            crossings.U32(crossedMs);
            crossings.U32(stunts);
        }
        body.SkippableChunk(0x0309200bu, crossings);
    }
    body.U32(0x0309200cu);
    body.U32(0x0012eddcu);
    body.U32(0x0309200eu);
    body.Identifier(GhostUid(controls, map.mapIdentifier.id, timeMs), NewUniqueIdentifier);
    body.U32(0x0309200fu);
    body.String(driver.login);
    body.U32(0x03092010u);
    body.Identifier("");
    body.U32(0x03092012u);
    body.U32(0u);
    for (int index = 0; index < 4; ++index) body.U32(0u);
    {
        Bytes unused;
        unused.U32(0u);
        unused.U32(0u);
        body.SkippableChunk(0x03092013u, unused);
    }
    natural(0x03092014u, 7u);
    body.U32(0x03092015u);
    body.Identifier("Nadeo");
    {
        // The car's skin (the default one: no file, so no address, which a
        // file reference holds only after a path) and the driver's name and
        // avatar.
        Bytes look;
        look.U32(1u);
        look.U8(2u);
        look.String("");
        look.String(driver.nickname);
        look.String("");
        body.SkippableChunk(0x03092017u, look);
    }
    body.U32(0x03092018u);
    {
        // The car: the map's, else its environment's, by the game's own
        // identifier (TMUF knows no "DesertCar").
        const ReplayArchiveIdentifier &vehicle = map.challengeVehicle;
        const ReplayVehicleModel model = track.VehicleModel();
        const char *game = ReplayVehicleGameIdentifier(model != ReplayVehicleModel::Unknown
                                                               ? model
                                                               : DefaultReplayVehicleModel(track.MapEnvironment()));
        if (vehicle.id.empty() && game == nullptr) return fail("the map's car is not known");
        body.Identifier(!vehicle.id.empty() ? vehicle.id : std::string(game));
        body.Identifier(!vehicle.collection.empty() ? vehicle.collection : std::string("Vehicles"));
        body.Identifier(!vehicle.author.empty() ? vehicle.author : std::string("Nadeo"));
    }
    {
        // What validates the run: its inputs on the ghost's clock, from the
        // race running to the finish line.
        struct Input {
            std::uint32_t timeMs = 0u;
            std::string action;
            std::uint32_t value = 0u;
        };
        std::vector<Input> inputs;
        inputs.push_back({InputClockStartMs, "_FakeIsRaceRunning", 1u});
        for (const ControlEvent &event : controls) {
            const bool analog = event.control == Control::Steer || event.control == Control::Gas;
            const std::uint32_t value = analog ? static_cast<std::uint32_t>(-event.value) & 0x00ffffffu
                                               : (event.value != 0 ? 1u : 0u);
            inputs.push_back({InputClockStartMs + static_cast<std::uint32_t>(event.timeMs),
                              ActionName(event.control), value});
        }
        if (ghost.finishMs) inputs.push_back({InputClockStartMs + *ghost.finishMs, "_FakeFinishLine", 1u});
        std::stable_sort(inputs.begin(), inputs.end(),
                         [](const Input &a, const Input &b) { return a.timeMs < b.timeMs; });
        std::vector<std::string> actions;
        for (const Input &input : inputs) {
            if (std::find(actions.begin(), actions.end(), input.action) == actions.end()) {
                actions.push_back(input.action);
            }
        }
        body.U32(0x03092019u);
        body.U32(durationMs);
        body.U32(0u);
        body.U32(static_cast<std::uint32_t>(actions.size()));
        for (const std::string &action : actions) body.Identifier(action);
        body.U32(static_cast<std::uint32_t>(inputs.size()));
        body.U32(0u);
        for (const Input &input : inputs) {
            body.U32(input.timeMs);
            body.U8(static_cast<std::uint8_t>(std::find(actions.begin(), actions.end(), input.action) -
                                              actions.begin()));
            body.U32(input.value);
        }
        body.String("TmForever.2.11.4");
        const std::uint8_t build[] = {0x28, 0xeb, 0xac, 0xf1, 0x07, 0, 0, 0, 0x02, 0, 0, 0};
        body.Raw(build, sizeof build);
        body.String("<id>Unassigned</id><laps>" + std::to_string(map.isLapRace ? std::max(1u, map.lapCount) : 1u) +
                    "</laps><ct>10</ct>");
        body.U32(0u);
    }
    body.U32(Facade);
    body.U32(0u);
    body.U32(0u);
    body.U32(0x03093015u);
    body.U32(0xffffffffu);
    body.U32(Facade);

    // Compressed as TMUF's archives are.
    std::vector<std::uint8_t> packed(body.Size() + body.Size() / 16u + 64u + 3u);
    std::size_t packedSize = packed.size();
    {
        auto dictionary = std::make_unique<Lzo1xDictionary>();
        if (lzo1x_1_compress(body.Data().data(), body.Size(), packed.data(), &packedSize, *dictionary) != LZO_E_OK) {
            return fail("the replay could not be compressed");
        }
    }
    packed.resize(packedSize);

    // The header TMUF lists replays by, then the body.
    Bytes info;
    info.U32(7u);
    info.Identifier(map.mapIdentifier.id, NewUniqueIdentifier);
    info.Identifier(map.mapIdentifier.collection);
    info.Identifier(map.mapIdentifier.author);
    info.U32(timeMs);
    info.String(driver.nickname);
    info.String(driver.login);
    const std::string best = ghost.finishMs ? std::to_string(*ghost.finishMs) : std::string("-1");
    Bytes xml;
    xml.String("<header type=\"replay\" version=\"TMr.7\" exever=\"2.11.4\"><challenge uid=\"" +
               map.mapIdentifier.id + "\"/><times best=\"" + best + "\" respawns=\"" +
               std::to_string(ghost.respawns) + "\" stuntscore=\"" + std::to_string(ghost.stunts) +
               "\" validable=\"0\"/></header>");
    Bytes file;
    file.Raw("GBX", 3u);
    file.U16(6u);
    file.Raw("BUCR", 4u);
    file.U32(ReplayClass);
    file.U32(static_cast<std::uint32_t>(4u + 16u + info.Size() + xml.Size()));
    file.U32(2u);
    file.U32(0x03093000u);
    file.U32(static_cast<std::uint32_t>(info.Size()));
    file.U32(0x03093001u);
    file.U32(static_cast<std::uint32_t>(xml.Size()) | 0x80000000u);
    file.Append(info);
    file.Append(xml);
    // The replay and its ghost.
    file.U32(2u);
    file.U32(0u);
    file.U32(static_cast<std::uint32_t>(body.Size()));
    file.U32(static_cast<std::uint32_t>(packed.size()));
    file.Raw(packed.data(), packed.size());
    *replay = std::move(file.Data());
    return true;
}

}  // namespace detail

}  // namespace foreverviewer::embed
