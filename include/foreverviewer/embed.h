#ifndef FOREVERVIEWER_EMBED_H
#define FOREVERVIEWER_EMBED_H

// Embeddable ForeverViewer renderer.
//
// A host application (a game, an editor, a tool) owns the window, the
// Vulkan device (a ForeverViewer vk::Gpu), input, and its own frame loop. It composes scenes from
// installed TMUF blocks and asks ForeverViewer to draw them with the same
// renderer, materials, baked lighting, shadows, sky, and post effects that
// replay playback uses.
//
// It can also drive a track: a Race simulates a Challenge.Gbx tick by tick
// from the host's controls, and a Renderer presents it as TMUF does, with
// the countdown, race cameras, and HUD.
//
// This header is the whole contract: it depends on nothing else from
// ForeverViewer, so hosts can track newer ForeverViewer revisions without
// following internal changes.

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <foreverviewer/assets.h>
#include <foreverviewer/export.h>

namespace foreverviewer::vk {
class Gpu;
class Image;
}  // namespace foreverviewer::vk

namespace foreverviewer::embed {

enum class Environment : std::uint8_t {
    Alpine,
    Speed,
    Rally,
    Island,
    Coast,
    Bay,
    Stadium,
};

enum class Vehicle : std::uint8_t {
    SnowCar,
    DesertCar,
    RallyCar,
    IslandCar,
    CoastCar,
    BayCar,
    StadiumCar,
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct Quat {
    float w = 1.0f;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

// One block on the environment's grid, using the values TMUF archives in a
// Challenge.Gbx: block name, grid coordinate, direction (0-3), and variant.
// World position of a grid cell is (x, y, z) times the block size, which is
// 32 x 8 x 32 metres in Stadium.
struct Block {
    std::string name;
    std::uint32_t x = 0u;
    std::uint32_t y = 0u;
    std::uint32_t z = 0u;
    std::uint32_t direction = 0u;
    std::uint32_t variant = 0u;
    // Ground placements use the block's terrain-resting form.
    bool ground = false;
};

struct Scene {
    std::string name;
    Environment environment = Environment::Stadium;
    Vehicle vehicle = Vehicle::StadiumCar;
    // Decoration mood: Sunrise, Day, Sunset, or Night.
    std::string mood = "Day";
    // Grid size; it must match the environment's decoration (32^3 Stadium).
    std::array<std::uint32_t, 3u> size{{32u, 32u, 32u}};
    std::vector<Block> blocks;
    // False shows only the blocks above: no environment decoration (stands,
    // terrain) or clouds, which also makes loads much lighter. The mood
    // still lights the scene.
    bool decoration = true;

    // Light-map bake detail. The game bakes a scene into an atlas sized by
    // its display settings (2048 square at the highest), with 2048-square
    // shadow maps framed on the scene, so a scene of a few blocks gets
    // centimetre texels at the cost of a full stadium. The defaults match
    // the game.
    //
    // Caps the atlas: a power of two, or 0 for the display settings' size.
    std::uint32_t lightMapAtlasLimit = 0u;
    // Above 1, each shadow map frames that many times the scene's width:
    // coarser shadow texels, and up to its square fewer of them to render.
    float lightMapShadowScale = 1.0f;
};

struct Camera {
    Vec3 position;
    Vec3 target{0.0f, 0.0f, 1.0f};
    Vec3 up{0.0f, 1.0f, 0.0f};
    float verticalFovDegrees = 60.0f;
    float nearClip = 0.2f;
    float farClip = 50000.0f;
};

// Where a frame is composited: a color image of the host's device (8-bit
// UNORM RGBA or BGRA, rows bottom-up as ForeverViewer keeps them) and the
// size drawn in pixels.
struct Target {
    vk::Image *image = nullptr;
    int width = 0;
    int height = 0;
};

struct Options {
    // An installed TMUF or TMNF: its folder, or its Packs or GameData folder.
    // The player's folder (skins, profile) and the game's download cache are
    // found from it (assets::FindInstall). Rendering uses the fixed PC3 High
    // parity target, with anti-aliasing and motion blur disabled.
    std::string packDirectory;
    // Optional; defaults to the GameData folder next to the Packs folder.
    std::string gameDataDirectory;
    // Optional folder of the files tracks name with a download address
    // (custom signs, skins, mods, videos), stored by their game path
    // (Skins/Any/Advertisement/X.zip). Read before the game's own cache.
    std::string downloadDirectory;
    // Optional: where every game file comes from instead of the folders
    // above (a host's own files or bytes, see foreverviewer/assets.h).
    std::shared_ptr<const assets::Provider> assets;
    // Optional writable directory for baked light maps. A scene whose blocks,
    // installed packs, and display profile are unchanged then skips its
    // light-map bake (a few seconds on the GPU for a full Stadium) on later
    // loads.
    std::string cacheDirectory;
    // CPU threads a light-map bake's setup may use (the bake runs on the
    // GPU); 0 uses every hardware thread. Hosts baking in the background can
    // leave cores to their frame loop.
    std::uint32_t lightingThreads = 0u;
    // Bake light maps in the background: LoadScene and LoadRace return
    // before the bake, frames show a neutral light map, then a quick coarse
    // bake, then the full one (LightingPending until then). False: the
    // loads wait for the bake and every frame shows the final light map.
    bool lightingInBackground = false;
    // A Race detects the car's figures for the race HUD's figure messages
    // ("Chained Master Flip 360!!"), as replays always do. Outside Stadium
    // each tick then takes about a third longer (no change in Stadium);
    // false: the live race shows no figure messages.
    bool raceFigureMessages = false;
    // The host's device. Frames draw into the frame the host has begun on
    // it (vk::Gpu::BeginFrame) and the host ends it. Needed by every call
    // but Create and PrepareScene.
    vk::Gpu *gpu = nullptr;
};

enum class PlayMode : std::uint8_t {
    Race,
    Platform,
    Puzzle,
    Stunts,
    Other,
};

// What a Challenge.Gbx says about itself.
struct TrackInfo {
    std::string uid;
    // As stored, with TMUF's formatting codes ($o, $fff, ...).
    std::string name;
    std::string author;
    Environment environment = Environment::Stadium;
    Vehicle vehicle = Vehicle::StadiumCar;
    // Decoration mood: Sunrise, Day, Sunset, or Night.
    std::string mood;
    PlayMode mode = PlayMode::Race;
    // Laps the race runs; 1 for a point-to-point track.
    std::uint32_t laps = 1u;
    std::optional<std::uint32_t> authorTimeMs;
    std::optional<std::uint32_t> goldTimeMs;
    std::optional<std::uint32_t> silverTimeMs;
    std::optional<std::uint32_t> bronzeTimeMs;
    // The track's thumbnail as TMUF stores it: a JPEG whose rows run bottom
    // to top. Empty when the track has none.
    std::vector<std::uint8_t> thumbnailJpeg;
    // The track's mod, a zip of environment textures, by its game path
    // (Skins\\Stadium\\Mod\\X.zip); empty without one.
    std::string modPath;
    // Files the track names with a download address (mod, custom signs and
    // skins, videos, music): a host fetches them into
    // Options::downloadDirectory by their game path to show the track as
    // the game does.
    struct Download {
        std::string path;
        std::string url;
    };
    std::vector<Download> downloads;
};

// Reads a Challenge.Gbx's description without loading the track. It only
// parses the file, so any thread may call it, even while a scene loads.
bool ReadTrackInfo(const std::vector<std::uint8_t> &challenge,
                   TrackInfo *info, std::string *error);

// The controls a TMUF player has. Switches are pressed (1) or released (0).
// Steer is analog, from -65536 (full left) to 65536 (full right); analog
// Gas runs from -65536 to 65536 too.
enum class Control : std::uint8_t {
    Accelerate,
    Brake,
    SteerLeft,
    SteerRight,
    Steer,
    Gas,
    Respawn,
};

struct ControlEvent {
    // Race time it takes effect at: milliseconds after the start, a multiple
    // of the 10 ms tick.
    std::int32_t timeMs = 0;
    Control control = Control::Accelerate;
    std::int32_t value = 0;
};

// A replay's run: the track it was driven on, who drove it, its finish as
// the replay recorded it, and its controls on a race's timeline, as
// Race::SetControls takes them.
struct ReplayRun {
    std::string trackUid;
    std::string trackName;
    std::string player;
    std::optional<std::uint32_t> finishMs;
    std::vector<ControlEvent> controls;
};

// Who a replay says drove it, as TMUF shows it.
struct ReplayDriver {
    std::string nickname;
    std::string login;
};

// Reads a TMUF replay (a .Replay.Gbx's bytes) with the installation's
// packs. It touches no race, so any thread may call it.
bool ReadReplay(const Options &options, const std::vector<std::uint8_t> &replay,
                ReplayRun *run, std::string *error);

// The skin the player's TrackMania profile picks for a car: a skin zip's
// game path ("Skins\\Vehicles\\StadiumCar\\Red.zip"), empty when the
// profile picks none or the game never ran. Any thread may call it.
bool ProfileVehicleSkin(const Options &options, Vehicle vehicle, std::string *skin,
                        std::string *error);
// The skins installed for a car (in GameData, the player's folder and the
// downloads), as game paths, sorted. Any thread may call it.
bool InstalledVehicleSkins(const Options &options, Vehicle vehicle,
                           std::vector<std::string> *skins, std::string *error);

struct RaceState {
    // Race time reached by the last tick, in milliseconds.
    std::uint32_t timeMs = 0u;
    Vec3 position;
    Quat rotation;
    // World velocity in metres per second.
    Vec3 velocity;
    // Speed along and across the car's heading, in metres per second.
    float forwardSpeed = 0.0f;
    float sideSpeed = 0.0f;
    // The controls the car applied on this tick: steer from -1 to 1,
    // gas and brake from 0 to 1.
    float steer = 0.0f;
    float gas = 0.0f;
    float brake = 0.0f;
    // Front left, front right, rear left, rear right.
    std::array<bool, 4u> wheelContact{{true, true, true, true}};
    std::array<bool, 4u> wheelSliding{{false, false, false, false}};
    // The car rubs a wall or another side obstacle, which slows it.
    bool wallContact = false;
    // Where the car meets what it stands on: the mean contact point of its
    // wheels that touch something, or its position when none does.
    Vec3 groundPoint;
    float turbo = 0.0f;
    std::uint32_t checkpoints = 0u;
    std::uint32_t checkpointsTotal = 0u;
    std::uint32_t lapsCompleted = 0u;
    std::uint32_t laps = 1u;
    std::uint32_t respawns = 0u;
    bool finished = false;
    std::uint32_t finishTimeMs = 0u;

    // What a search reads of the car beyond the above, as the physics has it
    // at the end of the tick (ForeverTAS's condition state).
    // Velocity in the car's own frame, and angular velocity.
    Vec3 localVelocity;
    Vec3 angularVelocity;
    bool freeWheeling = false;
    // Any wheel slips on the ground.
    bool sliding = false;
    // -1 in reverse.
    int gear = 0;
    float rpm = 0.0f;
    float turningRate = 0.0f;
    std::uint32_t turboType = 0u;
    float turboBoostFactor = 0.0f;
    // The physics' own wheel contact and slip, which can differ for a tick
    // from wheelContact and wheelSliding above (those follow presentation).
    std::array<bool, 4u> wheelGrounded{{false, false, false, false}};
    std::array<bool, 4u> wheelSlipping{{false, false, false, false}};
    // The surface each wheel touches, or 0xffff for none.
    std::array<std::uint16_t, 4u> wheelSurface{{0xffffu, 0xffffu, 0xffffu,
                                                0xffffu}};
    // Once finished: the finish happened in (finishLowerNs, finishUpperNs]
    // of race time, the upper bound being TMUF's precise estimate.
    std::uint64_t finishLowerNs = 0u;
    std::uint64_t finishUpperNs = 0u;
    // Stunt points on a stunts track.
    std::uint32_t stunts = 0u;
    // When the last checkpoint was taken, if one was.
    std::optional<std::uint32_t> lastCheckpointTimeMs;
    // Each wheel's collision shape sits this far along the car's up axis
    // from where CarShapes puts it, with the suspension.
    std::array<float, 4u> wheelOffsetY{{0.0f, 0.0f, 0.0f, 0.0f}};
};

// One of the car's collision shapes: an ellipsoid in the car's own frame,
// which moves with RaceState::position and rotation.
struct CarShape {
    Vec3 center;
    Quat rotation;
    Vec3 radii;
    // The wheel it is (0 front left, 1 front right, 2 rear left, 3 rear
    // right), or -1 for the body.
    int wheel = -1;
};

// A checkpoint's or the finish's trigger: a box in the world.
struct RaceGate {
    Vec3 min;
    Vec3 max;
    enum class Kind : std::uint8_t { Checkpoint, Finish, StartFinish };
    Kind kind = Kind::Checkpoint;
    // The block it belongs to, as the track names it.
    std::string block;
};

// A track being driven: TMUF's physics, advanced tick by tick from the
// host's controls. It starts at race time 0, the end of the countdown, with
// no control held. Create needs no OpenGL context; a Renderer shows the race
// after LoadRace. Calls must not overlap.
class FOREVERVIEWER_API Race {
public:
    // Loads a Challenge.Gbx and builds the scene a Renderer draws it with.
    // A Stadium track takes about a second.
    static std::unique_ptr<Race> Create(
            const Options &options, const std::vector<std::uint8_t> &challenge,
            std::string *error);
    ~Race();
    Race(const Race &) = delete;
    Race &operator=(const Race &) = delete;

    const TrackInfo &Info() const;
    const RaceState &State() const;

    // Replaces the whole control timeline. Events after the current race
    // time steer the coming ticks; earlier ones only matter again after a
    // Restore to an earlier time.
    bool SetControls(std::vector<ControlEvent> events, std::string *error);
    const std::vector<ControlEvent> &Controls() const;

    // Advances by the given number of 10 ms ticks. After the finish, the car
    // brakes to a stop by itself, as in TMUF.
    bool Step(std::uint32_t ticks, std::string *error);

    // An exact state of the race, cheap to keep: a host can save one every
    // tick. Restoring keeps the current control timeline. A renderer starts
    // the car's effects afresh after a restore, and its camera too unless
    // the frame is rewinding (see RaceFrame::rewinding).
    class FOREVERVIEWER_API Snapshot {
    public:
        Snapshot();
        ~Snapshot();
        Snapshot(const Snapshot &);
        Snapshot &operator=(const Snapshot &);
        std::uint32_t TimeMs() const;
        bool Valid() const;

    private:
        friend class Race;
        friend class RacePredictor;
        friend class RaceSimulation;
        struct Impl;
        std::shared_ptr<const Impl> impl_;
    };
    Snapshot Save() const;
    bool Restore(const Snapshot &snapshot, std::string *error);
    // Restores a snapshot taken under other controls, such as another
    // line's, and makes those the race's control timeline.
    bool Restore(const Snapshot &snapshot, std::vector<ControlEvent> events,
                 std::string *error);

    // How far along a segment it first meets the track's surfaces, from 0
    // at its start to 1 at its end; nothing when it meets none.
    std::optional<float> CastSegment(const Vec3 &from, const Vec3 &to) const;
    // The track's block grid: a block's width (and depth) and height in metres (Stadium 32 x 8).
    std::array<float, 2> BlockGrid() const;

    // Ghost-driven races, for measuring what a race costs to show anywhere
    // along a long replay without simulating up to there: the car follows
    // the ghost recorded in a replay of this track (LoadGhost) instead of
    // its physics. FollowGhost puts the race at timeMs, as Step and Restore
    // would, with the car where the ghost is: pose, wheels, steering, brake
    // and pilot head from the samples, speeds from their differences, wheel
    // contact assumed. jump: the race jumps there (the renderer starts its
    // camera and effects afresh); otherwise timeMs follows the last tick.
    // Step must not be mixed in. Not exact against the physics: surfaces,
    // slides, turbo, water and collisions are not in the samples.
    bool LoadGhost(const std::vector<std::uint8_t> &replay, std::string *error);
    bool FollowGhost(std::uint32_t timeMs, bool jump, std::string *error);
    // On: the followed ghost's car moves along a curve through its samples
    // (Catmull-Rom; straight at a jump) instead of holding each one until
    // the next, as the game's own state does (a 10 Hz step a viewer shows).
    void SetGhostSmoothing(bool on);
    // The loaded ghost's length (0 without one).
    std::uint32_t GhostDurationMs() const;

    // The car's collision shapes, in its own frame.
    const std::vector<CarShape> &CarShapes() const;
    // The track's checkpoint and finish triggers.
    const std::vector<RaceGate> &Gates() const;

private:
    friend class Renderer;
    friend class RacePredictor;
    friend class RaceSimulation;
    friend struct RaceTestAccess;
    struct Impl;
    explicit Race(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

// Plays a race ahead from one of its snapshots under other controls, apart
// from the race itself, so that a host can show where the car would go.
// Create copies the race, which nothing else may use meanwhile; Predict may
// then run on another thread while the race goes on.
class FOREVERVIEWER_API RacePredictor {
public:
    static std::unique_ptr<RacePredictor> Create(const Race &race,
                                                 std::string *error);
    ~RacePredictor();
    RacePredictor(const RacePredictor &) = delete;
    RacePredictor &operator=(const RacePredictor &) = delete;

    // Plays up to the given number of ticks from the snapshot with the
    // whole control timeline, as Race::SetControls takes it, calling tick
    // with the race after each; tick returning false stops it there.
    bool Predict(const Race::Snapshot &from,
                 const std::vector<ControlEvent> &controls,
                 std::uint32_t ticks,
                 const std::function<bool(const RaceState &)> &tick,
                 std::string *error);

private:
    struct Impl;
    explicit RacePredictor(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

// A copy of a race that a host steps on its own, as a search does on its
// threads: restore one of the race's snapshots, give it controls, and step
// it tick by tick, saving and restoring states along the way. Create copies
// the race, which nothing else may use meanwhile; after that the copy is
// independent, and calls on one copy must not overlap.
class FOREVERVIEWER_API RaceSimulation {
public:
    static std::unique_ptr<RaceSimulation> Create(const Race &race,
                                                  std::string *error);
    ~RaceSimulation();
    RaceSimulation(const RaceSimulation &) = delete;
    RaceSimulation &operator=(const RaceSimulation &) = delete;

    // Puts the copy in a snapshot's state (the race's own or one it saved)
    // with the controls it had then.
    bool Restore(const Race::Snapshot &snapshot, std::string *error);
    // Replaces the whole control timeline. Events before the current time
    // must be those it already has: only the coming ticks can change.
    bool SetControls(const std::vector<ControlEvent> &events,
                     std::string *error);
    // One 10 ms tick. After the finish, the car brakes to a stop by itself.
    bool Step(std::string *error);
    const RaceState &State() const;
    Race::Snapshot Save() const;
    // Another copy as this one stands, which any thread may make while
    // nothing else uses this one, so that a host's search threads can copy
    // the race without holding up the thread it lives on.
    std::unique_ptr<RaceSimulation> Clone(std::string *error) const;

    // Plays controls from a snapshot of the race's start and writes the run
    // as a TMUF replay (a .Replay.Gbx's bytes) as TMUF records one: the
    // track's Challenge.Gbx embedded, and a ghost of the car every 100 ms
    // with its validation inputs, time, checkpoint times, respawns and stunt
    // score. A run that finishes is recorded to three seconds past its
    // finish, one that does not to three seconds past its last input. The
    // copy is left where the run ends.
    bool RecordReplay(const Race::Snapshot &start,
                      const std::vector<std::uint8_t> &challenge,
                      const std::vector<ControlEvent> &controls,
                      const ReplayDriver &driver,
                      std::vector<std::uint8_t> *replay, std::string *error);

private:
    struct Impl;
    explicit RaceSimulation(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

// A pose of a ghost car.
struct GhostPose {
    Vec3 position;
    Quat rotation;
    // Lights the brake lights, from 0 to 1.
    float brake = 0.0f;
};

// A crowd's runs: the poses of many runs of one track, every `stepMs`
// from each run's start, packed for the GPU (about 16 bytes a pose; see
// docs/crowds.md). The first run is the base: every other run is stored
// from the first pose where it differs from it.
struct CrowdRuns {
    std::uint32_t runs = 0u, samples = 0u, stepMs = 100u;
    // Where the run table starts in `words` (after the base run's poses).
    std::uint32_t tableWord = 0u;
    // Positions: origin + n * scale per axis (n 21 bits).
    Vec3 origin;
    float scale = 0.0f;
    std::vector<std::uint32_t> words;
};

// Packs runs of poses (each taken every stepMs from its start, a multiple
// of 10 ms); poses past a run's end repeat its last one. Empty runs are
// left out. Brake values are not kept.
FOREVERVIEWER_API CrowdRuns PackCrowdRuns(const std::vector<std::vector<GhostPose>> &runs, std::uint32_t stepMs);
// A crowd's runs as a file (.fvcp); false (and `error`) when it is not one.
FOREVERVIEWER_API bool ReadCrowdRuns(const std::string &path, CrowdRuns *runs, std::string *error = nullptr);
FOREVERVIEWER_API bool WriteCrowdRuns(const std::string &path, const CrowdRuns &runs, std::string *error = nullptr);
// Whether runs are well formed (every run's poses within `words`); `error`
// says why not.
FOREVERVIEWER_API bool ValidCrowdRuns(const CrowdRuns &runs, std::string *error = nullptr);

// A car of a crowd: the run it follows, the race time its run starts at
// (negative: it is that far along its run when the race starts) and its
// skin (0: the car's Default.zip; k: the crowd's skins[k - 1]).
struct CrowdCar {
    std::uint32_t run = 0u;
    std::int32_t startMs = 0;
    std::uint32_t skin = 0u;
};

// A crowd's fidelity against its cost. By default each is as the game draws
// its ghosts.
struct CrowdOptions {
    // The cars cast shadows (the crowd's largest GPU cost).
    bool shadows = true;
    // Each car's own hemisphere specular (its reflections of the sun and the
    // lights near it), else the local car's for all (up to 256 MB of GPU
    // memory and ~1 ms at 100k cars saved).
    bool ownReflections = true;
    // Each car's own light from the map (Stadium), else the local car's for
    // all (up to 768 MB of GPU memory and the captures' time saved).
    bool ownLightFromMap = true;
    // The cars' lens flares, and their glass.
    bool flares = true;
    bool glass = true;
    // The wheels spin and steer with each car's motion, else stay at rest
    // (the car is made again when this changes).
    bool wheels = true;
    // A coarser level of detail stands in where its measured deviation from
    // the car projects below this many pixels (shadow casters: texels).
    float detailPixels = 0.5f;
    // Rays find the visible cars where the device has ray queries, else the
    // raster (both exact; the car is made again when this changes).
    bool rays = true;
    // With rays: the cars' depth in the sun's shadow maps written from the
    // rays the light casts (each texel's first surface, its depth and the
    // casters' depth bias computed from its triangle) instead of drawn by
    // the ghost car's caster programs: faster, a depth step apart at times.
    bool shadowDepthFromRays = false;
};

// One point of a route drawn over a race, one per 10 ms tick, such as a
// RacePredictor gives.
struct RacePathPoint {
    // On the road under the car (RaceState::groundPoint), or where it
    // would be under a car in the air.
    Vec3 position;
    Quat rotation;
    // How the car moves there, which colors the route.
    enum class Motion : std::uint8_t { Ground, Sliding, Air, Wall };
    Motion motion = Motion::Ground;
    // A checkpoint or the finish is crossed on this tick.
    bool gate = false;
    // A ring on the road at this tick, marking a moment for the host.
    bool ring = false;
};

// A route drawn over a race.
struct RaceRoute {
    std::vector<RacePathPoint> points;
    // Live: the route a player follows, as a full band. Best: a route
    // proposed in its place, in gold. Faint: a hair-thin trace, such as a
    // variant tried. Thin: a line of its own color, as another line a
    // player can watch.
    enum class Style : std::uint8_t { Live, Best, Faint, Thin };
    Style style = Style::Live;
    // A thin route's color, linear RGB.
    std::array<float, 3u> color{{1.0f, 1.0f, 1.0f}};
};

// A mesh a host makes to show as holograms: triangles with normals, and
// coordinates some looks read (a panel's spans its face from 0 to 1).
struct HologramVertex {
    Vec3 position;
    Vec3 normal{0.0f, 1.0f, 0.0f};
    float u = 0.0f;
    float v = 0.0f;
};

struct HologramMesh {
    std::vector<HologramVertex> vertices;
    // Triangles, three indices each.
    std::vector<std::uint32_t> indices;
};

// Light standing in a race's world: a host's mesh, or a copy of the car.
struct Hologram {
    // A mesh from Renderer::CreateHologramMesh, or 0 for the race's car.
    std::uint32_t mesh = 0u;
    Vec3 position;
    Quat rotation;
    Vec3 scale{1.0f, 1.0f, 1.0f};
    // Linear RGB and opacity.
    std::array<float, 4u> color{{1.0f, 1.0f, 1.0f, 1.0f}};
    enum class Look : std::uint8_t {
        // A light shell, bright at its rim.
        Shell,
        // A solid object, lit, as opaque as its color says. Only the faces
        // whose normals turn towards the eye show, so a closed mesh needs
        // outward normals.
        Solid,
        // An energy panel: a frame, posts every 2 m and drifting stripes,
        // sized by the scale (x wide, y high) over coordinates from 0 to 1.
        Panel,
        // A car of light with scan lines; it hides what lies behind it, as
        // a car does.
        Car,
        // A beam fading along v.
        Glow,
    };
    Look look = Look::Shell;
    // From 0 to 1: brighter, with a breathing rim, as when picked.
    float emphasis = 0.0f;
    // Drawn over everything and never hidden, as handles a player grabs.
    bool onTop = false;
};

// A ray in the world.
struct Ray {
    Vec3 origin;
    // Of unit length.
    Vec3 direction;
};

// How the host shows a race this frame.
struct RaceFrame {
    // TMUF's race camera, as its keys 1, 2, and 3 select it.
    int camera = 1;
    // The host's presentation clock in milliseconds since the countdown
    // began; the race starts once it reaches the 2.6 s countdown. It may run
    // slower or faster than real time, or stop, and scene animations follow it.
    double clockMs = 0.0;
    // How far the race is between its last tick and the next, from 0 to 1,
    // so that motion stays smooth between 10 ms ticks.
    float tickBlend = 0.0f;
    // True: only moves the race cameras on to this frame (as drawing it
    // would), without drawing it; the target is not used.
    bool cameraOnly = false;
    // True: tickBlend as given, not in whole milliseconds (the game's clock).
    bool exactBlend = false;
    bool hud = true;
    // False leaves the race's car out of the frame, for hosts that draw
    // their own.
    bool vehicle = true;
    // True draws the race at clockMs and tickBlend as given. False (the
    // game's way) counts whole milliseconds, as TmForever's race clock does:
    // a host that draws its own camera or runs between ticks from its exact
    // time wants true, or the car is up to a millisecond away from them.
    bool exactClock = false;
    // True while the host shows an earlier moment of the race than it last
    // played forward to, as it rewinds, steps back, or returns to a saved
    // state. The camera then retraces the path it took through that moment
    // when the race played forward, instead of starting afresh behind the
    // car; when frames stop rewinding, the race carries on with the camera
    // and HUD it had at that moment. Moments the renderer did not show
    // forward with the current controls fall back to the camera at rest.
    bool rewinding = false;
    // Shows the race from this camera instead of its race camera, as for a
    // host's own view over it. The race camera keeps its state and carries
    // on when frames stop setting this.
    std::optional<Camera> viewCamera;
    // Native UI effects use an independent, unpaused interface clock. Omit
    // this for a live host (monotonic wall time); supply milliseconds from a
    // monotonic UI clock for deterministic recording. Do not freeze it when
    // clockMs pauses: the current countdown cue continues to fade in TMUF.
    std::optional<std::int64_t> interfaceTimeMs;
};

class FOREVERVIEWER_API Renderer {
public:
    // Create and PrepareScene need no device. Every other call draws on
    // Options::gpu, inside a frame the host began. Calls on one Renderer must not overlap. Create returns nullptr
    // and fills error on failure.
    static std::unique_ptr<Renderer> Create(const Options &options,
                                            std::string *error);
    ~Renderer();
    Renderer(const Renderer &) = delete;
    Renderer &operator=(const Renderer &) = delete;

    // The device for later calls, when Options::gpu was not known at
    // Create (a host building on another thread before its window exists).
    void SetGpu(vk::Gpu &gpu);

    // Builds a scene from installed assets on the CPU, so a host can start
    // before its window and device exist. LoadScene then only uploads it.
    bool PrepareScene(const Scene &scene, std::string *error);

    // Uploads the scene, after building it unless PrepareScene just did,
    // and bakes its light map unless cached. Replaces any previous scene.
    // A Stadium scene takes well under a second, plus the bake.
    bool LoadScene(const Scene &scene, std::string *error);

    // Whether the cache directory holds this scene's baked light map, so
    // that LoadScene skips the bake. Always false without a cache directory.
    bool HasCachedLighting(const Scene &scene) const;

    // The vehicle's world pose. A newly loaded scene starts with the vehicle
    // at the origin, wheels resting on their suspension.
    void SetVehiclePose(const Vec3 &position, const Quat &rotation);
    void SetVehicleVisible(bool visible);

    // Height of the highest collision surface at (x, z) that is at or below
    // fromY, for resting the vehicle on the scene. The StadiumCar's origin
    // rests 0.21 m above the surface it stands on.
    bool SurfaceHeight(float x, float z, float fromY, float *height) const;

    // Draws one frame. timeSeconds is the host's scene clock; it drives
    // animated materials, water, clouds, and flares, and should increase.
    // Leaves the device's draw state modified; hosts set their own after.
    void Render(const Camera &camera, const Target &target,
                double timeSeconds);

    // Uploads a race's track and bakes its light map unless cached, then
    // shows that race: RenderRace draws it until another LoadRace or
    // LoadScene. The race must outlive its use here. A full Stadium track
    // bakes for several seconds the first time.
    // A previously hidden race primes only its trailing 30-60 seconds.
    // Older presented history is disk-backed with a bounded memory cache;
    // uncovered seeks use the ordinary reset/evaluate camera fallback.
    // See docs/presentation-history.md for storage and rewind semantics.
    bool LoadRace(Race &race, std::string *error);
    // As LoadRace, with the car's skin: a game path of a skin zip in the
    // player's folder or the downloads ("Skins\\Vehicles\\StadiumCar\\Red.zip").
    bool LoadRace(Race &race, const std::string &vehicleSkin, std::string *error);
    // The car's skin from now on, on the loaded scene or race: a skin zip
    // by game path (as LoadRace takes it), a zip file on the local disk, or
    // empty for the car's own material. Takes effect from the next frame.
    bool SetVehicleSkin(const std::string &skin, std::string *error);
    // As SetVehicleSkin, from a skin zip's bytes (empty: the car's own
    // material).
    bool SetVehicleSkinBytes(const std::vector<std::uint8_t> &zip, std::string *error);
    // As SetVehicleSkin, for the ghost car.
    bool SetGhostSkin(const std::string &skin, std::string *error);
    // Whether LoadRace bakes nothing for this race: the cache directory holds
    // its light map, or TMUF's installed cache for the track serves it.
    bool HasCachedLighting(const Race &race) const;

    // True while a background light-map bake (Options::lightingInBackground)
    // has not delivered the loaded scene's or race's full light map.
    bool LightingPending() const;

    // Draws the loaded race as it stands, with its countdown, race camera,
    // and HUD.
    void RenderRace(const RaceFrame &frame, const Target &target);

    // Call when the race jumps (a Restore, a restart), so that the camera
    // and car effects start afresh instead of sweeping across the jump.
    void ResetRacePresentation();

    // The race cameras' state (all three: where they stand, their springs
    // and timers), to carry on from later. After RestoreRaceCameras the
    // next RenderRace keeps them through a jump instead of starting them
    // afresh: a host that ran the cameras along its timeline before shows,
    // after a jump, what playing up to there would have shown.
    struct RaceCameras;
    std::shared_ptr<const RaceCameras> SaveRaceCameras() const;
    void RestoreRaceCameras(const RaceCameras &cameras);

    // A ghost car following poses taken every 10 ms from race time 0, as
    // Race::State gives them; empty hides it.
    void SetRaceGhost(std::vector<GhostPose> poses);
    // Holds the ghost car at a pose instead, as when pointing at a moment
    // of a route; nothing lets it follow its poses again.
    void HoldRaceGhost(std::optional<GhostPose> pose);
    // Opt in, after loading a race, to selecting local lights around the
    // ghost's pose rather than the player's. Off by default.
    void SetRaceGhostOwnLighting(bool enabled);
    // A crowd of ghost cars, each following its run of `runs` (see
    // CrowdCar), drawn as the ghost car is; no cars remove it. `skins` are
    // the crowd's skins, as SetVehicleSkin takes one (a game path or a zip
    // on the local disk): a car's skin k > 0 is skins[k - 1]; skin 0 is the
    // car's Default.zip, as TMUF dresses a ghost that names no skin (the
    // car's own image where the installation has none). False (and
    // `error`) when the runs are not well formed, a car's run or skin is
    // not one of them or a skin cannot be read: the crowd is then left as
    // it was.
    bool SetRaceCrowd(CrowdRuns runs, std::vector<CrowdCar> cars, std::vector<std::string> skins = {},
                      std::string *error = nullptr);
    // Live cars: after SetRaceCrowd with one single-pose run per car (car k
    // following run k), each frame's poses and rolled distances (metres
    // each car's wheels have rolled, for their turn), in the same order;
    // the crowd is not made again. False when there is no such crowd.
    bool MoveRaceCrowd(const std::vector<GhostPose> &poses, const std::vector<float> &rolled);
    // The crowd's fidelity against its cost, for whatever crowd is set (see
    // CrowdOptions).
    void SetRaceCrowdOptions(const CrowdOptions &options);
    // Whether the cars' glass hides the lens flares behind it: a car's rear
    // lights seen through another car's window. By default it does not
    // (the flares' depth-tested points see through glass, which writes no
    // depth); TMUF hides them. Hiding them costs a copy of the depth and
    // the cars' glass drawn again, depth only.
    void SetRaceFlaresHiddenByCarGlass(bool hidden);

    // A route drawn on the race from the car on: a band the car's width
    // under it, marked every 0.1 s, colored by its motion, with light at
    // checkpoints and rings where points ask for one. The scene hides it
    // where it passes behind, leaving those parts faint. Fewer than two
    // points hide it.
    void SetRacePath(std::vector<RacePathPoint> points);
    // Several routes at once in place of the one route, faint ones first
    // and the best last; empty hides them all.
    void SetRaceRoutes(std::vector<RaceRoute> routes);
    // Meshes for holograms; destroying one removes its holograms.
    std::uint32_t CreateHologramMesh(const HologramMesh &mesh);
    void DestroyHologramMesh(std::uint32_t mesh);
    // Holograms standing in the race's world, drawn with its routes: faint
    // where the track hides them, hidden behind cars. Empty hides them all.
    void SetRaceHolograms(std::vector<Hologram> holograms);
    // Text and pictures over the race frame, in drawing order, as
    // MediaTracker text and image blocks show them. Text: the game's United
    // font with TrackMania formatting codes ($fff, $o, $i, $w, $n, $s, $t,
    // $z...), `height` tall. Image: a picture from AddRaceImage, its longest
    // side 0.5 units. x and y are interface units (the game's interface: x
    // points left, y up, the frame 1.5 tall); scale, then rotation (radians).
    struct Overlay {
        std::string text;
        std::uint32_t image = 0;  // AddRaceImage id; 0: text
        float x = 0.0f, y = 0.0f, height = 0.1f;
        float scaleX = 1.0f, scaleY = 1.0f, rotation = 0.0f;
        float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        bool centered = true;
        // 1: x, y offset from where `world` shows in this frame; 2: from the race car's drawn position + `world`.
        int anchor = 0;
        float world[3] = {0.0f, 0.0f, 0.0f};
    };
    void SetRaceOverlays(std::vector<Overlay> overlays);
    // An RGBA8 picture (rows top first) for overlays; 0 when it is empty.
    std::uint32_t AddRaceImage(const std::uint8_t *rgba, std::uint32_t width, std::uint32_t height);
    void RemoveRaceImage(std::uint32_t image);
    // MediaTracker scene effects (nullptr: none). Each turns the game's own
    // effect on as the clip player does: bloom; colours (near parameters
    // scaled by intensity, far ones blended in by farIntensity * intensity
    // from distance to farDistance; parameters: inverse, hue, saturation,
    // brightness, contrast, modulate rgb, blend rgb, blend alpha); depth of
    // field (lens size, and focusZ when forceFocus).
    struct MediaEffects {
        bool bloom = false;
        bool colors = false;
        float colorsIntensity = 1.0f, colorsFarIntensity = 0.0f;
        float colorsDistance = 100.0f, colorsFarDistance = 1000.0f;
        float colorsNear[12] = {0, 0, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0};
        float colorsFar[12] = {0, 0, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0};
        bool depthOfField = false;
        float lensSize = 3.0f;
        bool forceFocus = false;
        float focusZ = 10.0f;
        bool lightTrails = false;  // trails: the race's car draws light trails
    };
    void SetRaceMediaEffects(const MediaEffects *effects);
    // Coloured triangles over the race, as MediaTracker Triangles blocks show them: each batch in
    // the world (hidden behind the scene) or on the screen (-1..1, x to the left, y up), each vertex
    // with its own colour and opacity, three indices a triangle.
    struct TriangleVertex { float position[3]; float color[4]; };
    struct Triangles {
        bool screen = false;
        std::vector<TriangleVertex> vertices;
        std::vector<std::uint32_t> indices;
    };
    void SetRaceTriangles(std::vector<Triangles> batches);
    // Which parts of the race HUD show when it does (all by default).
    struct HudParts {
        bool challengeInfo = true, music = true, countdown = true, raceTime = true, speed = true;
        bool checkpoints = true, stunts = true;
    };
    void SetRaceHudParts(const HudParts &parts);
    // Where a world point showed in the last race frame, in pixels from the
    // target's top left; nothing when it was behind the camera.
    // The last race frame's view-projection (column-major), eye and size in pixels: a host projects and casts
    // rays with it on its own thread. Nothing before a first frame.
    struct FrameView { std::array<float, 16> viewProjection{}; Vec3 eye; float width = 0, height = 0; };
    std::optional<FrameView> LastRaceFrameView() const;
    std::optional<std::array<float, 2u>> ProjectRacePoint(
            const Vec3 &point) const;
    // The ray from the eye through a pixel of the last race frame, given
    // from the target's top left; nothing before a first frame.
    std::optional<Ray> RaceRay(float x, float y) const;
    // The camera the last race frame was shown from, such as a host's view
    // starts from; nothing before a first frame.
    std::optional<Camera> LastRaceCamera() const;

    // Reads the target's pixels as top-down RGB rows.
    bool ReadPixels(std::vector<unsigned char> *rgbTopDown, int *width,
                    int *height, std::string *error) const;

private:
    struct Impl;
    explicit Renderer(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
    friend struct RaceTestAccess;
};

}  // namespace foreverviewer::embed

#endif
