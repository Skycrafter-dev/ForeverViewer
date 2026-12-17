#pragma once

// A crowd of ghost cars, drawn by the GPU (crowd.cpp).
//
// Per frame, before the frame's passes:
//  1. every car's pose at the race time is sampled from its run (packed:
//     crowd_runs.h); the cars in view are listed, but for those whose pose
//     and skin a lower numbered car has exactly (they would draw the same
//     pixels), each with the level of detail it draws at (crowd_mesh.h);
//  2. the listed cars' visible clusters are found exactly, by one of:
//     - rays (crowd_rays.cpp, where the GPU has ray queries): a top level of
//       one instance per listed car is built; after the scene's opaque
//       world a ray per pixel, bounded by the world's depth, meets the
//       nearest car surface at the finest level and marks its cluster;
//     - the raster (crowd_raster.cpp): the clusters each listed car showed
//       last frame are drawn (depth and cluster) over the world's depth, a
//       depth pyramid of that is built, and the other clusters not wholly
//       behind it are drawn; every pixel then marks the cluster it shows;
//  3. per cluster of the car, the listed cars that draw it (visible, or
//     next to a visible one of the same car) are listed;
//  4. the car's parts draw those clusters with the ghost car's own programs
//     (crowd_shading.cpp), one indirect draw per part and program, each
//     cluster's cars its instances.

#include "app/viewer/crowd/crowd_capture.h"
#include "app/viewer/crowd/crowd_glsl.h"
#include "app/viewer/crowd/crowd_mesh.h"
#include "app/viewer/crowd/crowd_runs.h"
#include "app/viewer/crowd/crowd_slices.h"
#include "app/viewer/crowd/crowd_value_bounds.h"
#include "app/viewer/game_batch.h"
#include "app/viewer/renderer.h"
#include "app/vk/cull.h"
#include "app/vk/gpu.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace foreverviewer {

// A draw of a part of the ghost car kept for a crowd's pass: the captured
// draw, the crowd's program for it (and the signature it was found by),
// its per-car registers' constants and plan (kind | index << 8 ...), and
// their first register in the part's block.
struct CrowdPartDraw {
    CrowdCapturedDraw captured;
    const GameBatchProgram *program = nullptr;
    std::string signature;
    std::array<float, crowd_glsl::ConstantUnits * 4u> constants{};
    std::vector<std::uint32_t> plan;
    std::uint32_t offset = 0u;
};

struct Renderer::Crowd {
    // SetCrowd's runs and cars, until the GPU has them.
    CrowdRuns runs;
    std::vector<std::uint32_t> uploadCars;
    // Its skins' car images (Diffuse.dds) and, on the GPU, their textures
    // in the game's rows (skin k: index k - 1).
    std::vector<std::vector<std::uint8_t>> skinImages;
    std::vector<vk::TextureId> skins;
    bool pending = false;
    std::uint32_t carCount = 0u;
    // The cars listed a few frames ago (the counters read back).
    std::uint32_t listedSeen = 0u;
    // The scene the car was made from.
    const void *scene = nullptr;
    // The car (made once the crowd and the scene are in): its mesh, and per
    // part its scene instance (the ghost car's) and rest transform.
    CrowdMesh mesh;
    std::vector<std::uint32_t> partInstances;
    std::vector<glm::mat4> partRests;
    // The ghost car's draws this frame, per part, each with the crowd's
    // program for it and its constants (crowd_shading.cpp); the programs,
    // by the ghost car's program and the registers made per car.
    using PartDraw = CrowdPartDraw;
    std::vector<std::vector<PartDraw>> captured;
    std::map<std::pair<const GameBatchProgram *, std::string>, std::unique_ptr<GameBatchProgram>> programs;
    bool shadingSaid = false;
    // Buffers: the runs' words, the cars (4 words each: run, start ms,
    // skin, 0), the work (counters, arguments, listed cars, records), the
    // bits (visible, early and seen marks), the pose table, the mesh, the
    // draw lists (per cluster: count, list start, cursor, its command; then
    // the lists), the draws' indices.
    vk::BufferId samples = 0u, cars = 0u, work = 0u, bits = 0u, table = 0u, meshWords = 0u, shade = 0u, drawIndices = 0u;
    std::uint32_t tableSlots = 1u;
    // Work: listed cars' room, records per phase and triangles (raster).
    std::uint32_t recordLimit = 0u, triangleLimit = 0u, recordWord = 0u;
    // Bits: visible (per listed car), early (per listed car), seen (per
    // car); words per car; the cars' underground state (2 words each).
    std::uint32_t visibleWord = 0u, earlyWord = 0u, seenWord = 0u, bitWords = 0u, undergroundWord = 0u;
    // The map's underground probe's word in the mesh's words (0: none).
    std::uint32_t probeWord = 0u;
    // Draw lists: their room (entries) and first word; the blocks (a listed
    // car's part's per-car registers, crowd_shading.cpp): their room, their
    // owners' first word (in the draw lists' buffer), their values.
    std::uint32_t listLimit = 0u, listWord = 0u, blockLimit = 0u, ownerWord = 0u, carSlotWord = 0u, poseWord = 0u;
    // The packed runs' table and the base run's rolled distances (CrowdRunsCompact).
    std::uint32_t runTableWord = 0u, baseRolledWord = 0u;
    // A block's register strides, active until a replacement allocation
    // succeeds at the next frame boundary. Captures only request growth.
    crowd::ValueStrides valueStrides;
    std::uint64_t valuesRetryAt = 0u;
    bool valuesSaid = false;
    vk::BufferId values = 0u;
    // A frame's overflow, read back a few frames later: the buffers grow.
    std::array<vk::BufferId, 3> readback{};
    std::uint32_t readbackSlot = 0u, frames = 0u;
    // (The slot this frame's counters went to: CrowdOverflowBack.)
    std::uint32_t readbackFrameSlot = 0u;
    bool overflowSaid = false;
    // The programs.
    struct Kernels {
        std::unique_ptr<vk::Program> reset, clearTable, insert, listCars, listedArgs, clearVisible, shadeCount,
                shadeLists, shadeCommands, blockValues, underground, casterList, casterArgs, glassList, sortCount,
                sortPlaces, sortMove, glassDraws, glassRangeCounts, flareStep, flareFinish, wheelStates;
        // (Rays only: crowd_rays.cpp.)
        std::unique_ptr<vk::Program> clearInstances;
        // (The casters' second, occlusion-tested list: crowd_shadows.cpp.)
        std::unique_ptr<vk::Program> casterListOccluded, casterLate;
        // (The casters' rays: crowd_rays.cpp.)
        std::unique_ptr<vk::Program> casterLightPlace, casterLightClear, casterCompact, casterClusterCount, casterClusterList,
                casterClusterCommands, casterSampleStart, casterProject, casterSelect;
        // Their values: the frame thread's, and the shadow casters' (which
        // the off-scene passes record, maybe on their own thread meanwhile).
        std::unique_ptr<vk::DrawState> values, casterValues;
    };
    std::shared_ptr<Kernels> kernels;
    // As shadow casters (crowd_shadows.cpp): the parts that cast, the
    // caster programs (alpha tested, opaque) and the game's caster programs
    // they were made with; the casters buffer (crowd_kernels.h's
    // CasterList).
    bool casterPartsMade = false, casterSaid = false, casterFailed = false;
    std::vector<std::uint32_t> casterParts;
    std::array<std::unique_ptr<vk::Program>, 2> casterPrograms;
    // The cars' shadow depth from the light's rays (CrowdOptions::
    // shadowDepthFromRays): a full-screen pass writing each texel's.
    std::unique_ptr<vk::Program> rayDepthProgram;
    std::array<std::string, 2> casterGame;
    vk::BufferId casters = 0u;
    // A cascade's projection rows and surviving triangles, reused by the next.
    vk::BufferId casterSamples = 0u;
    std::uint32_t casterTransformWord = 0u, casterSlots = 0u, casterSampleWord = 0u, casterSampleRoom = 0u;
    std::unique_ptr<vk::Program> casterSampleProgram;
    // The casters cut into ranges (crowd_slices.h), per cascade: its
    // slicing, the ranges' draws (per range, per part: 5 words), the
    // cascades' counts read back (CrowdSliceCounts words each).
    std::array<CrowdSlicing, 8> casterSlicing;
    vk::BufferId casterRanges = 0u, sliceCounts = 0u;
    // The casters' occlusion in the light's view (crowd_shadows.cpp), per
    // cascade: last frame's final max-depth pyramid and its clip matrix,
    // the pyramid of this frame's depth after its first casters; the cars
    // the first test left for the second (count, cars).
    struct CasterOcclusion {
        std::unique_ptr<vk::HiZ> previous, current;
        glm::mat4 previousClip{1.0f};
        bool valid = false;
    };
    std::array<CasterOcclusion, 8> casterOcclusion;
    vk::BufferId casterDeferred = 0u;
    // The casters' clusters the rays met (crowd_shadows.cpp): per car its
    // finest clusters' words and its groups' word; in `casters` after the
    // records, per cluster count, offset and cursor (from casterClusterWord)
    // then the list of records drawn per cluster (casterListWord, room
    // casterListRoom).
    vk::BufferId casterLightBits = 0u, casterModeCounts = 0u;
    std::uint32_t casterBitWords = 0u, casterClusterWord = 0u, casterListWord = 0u, casterListRoom = 0u;
    // (The clusters' commands in casterRanges, after the ranges'.)
    std::uint32_t casterCommandWord = 0u;
    // The blocks' values (the passes' blocks, the glass's) and the glass's
    // draws in ranges too; the glass's ranges this frame (their counts in
    // glassRangeCounts).
    CrowdSlicing valuesSlicing, glassValuesSlicing, glassSlicing;
    vk::BufferId glassRangeCounts = 0u;
    std::uint32_t glassRanges = 0u, glassRangeEntries = 0u;
    // The car's glass (crowd_glass.cpp): its parts (the ghost car's
    // transparent parts of the visual: scene instance, rest, environment,
    // centre in the car's frame, triangles in drawIndices), their draws
    // this frame; the glass buffer (crowd_kernels.h's GlassList) and its
    // words, its entries' room, the values' blocks after the others'.
    struct GlassPart {
        std::uint32_t instance = 0u;
        glm::mat4 rest{1.0f};
        std::uint8_t environment = 0u;
        glm::vec3 center{0.0f};
        // Its box in the car's frame (its vertices' bounds at rest).
        glm::vec3 boxCenter{0.0f}, boxHalf{0.0f};
        std::uint32_t firstIndex = 0u, indexCount = 0u;
        // Its group: the parts of one environment (drawn alike).
        std::uint32_t group = 0u;
    };
    std::vector<GlassPart> glass;
    // The opaque depth's Hi-Z the glass parts are tested against (CrowdGlass).
    std::unique_ptr<vk::HiZ> glassHiz;
    // The car's animated parts (crowd_wheels.cpp): per part its animation
    // (0 none; 1 a wheel's: its spin and, following its surface, the front
    // wheels' steering; 2 a guard's: that steering), its wheel, its target's
    // parent and local rest transforms and their inverses (VehiclePartModel
    // composes them); per group (crowd_mesh.h's, its number - 1) its box
    // (car frame: centre, half extent); per wheel its radius; the axles'
    // distance. In the bits, per car its wheels' spins and steering (8
    // floats from wheelWord) and per listed car its groups found shown (a
    // word from groupWord); in the samples, the runs' rolled distances (as
    // the samples: from distanceWord, the runs' own from distanceTableWord).
    struct PartAnimation {
        std::uint8_t kind = 0u;
        std::uint32_t wheel = 0u;
        bool follows = false;
        glm::mat4 parent{1.0f}, local{1.0f}, inverseLocal{1.0f}, inverseParent{1.0f};
    };
    std::vector<PartAnimation> animations;
    struct GroupBox {
        glm::vec3 center{0.0f};
        float half = 0.0f;
    };
    std::vector<GroupBox> groups;
    std::array<float, 4> wheelRadius{};
    float wheelBase = 0.0f;
    std::uint32_t wheelWord = 0u, groupWord = 0u, distanceWord = 0u, distanceTableWord = 0u;
    std::uint32_t glassGroups = 0u;
    std::vector<std::vector<PartDraw>> glassDraws;
    vk::BufferId glassWords = 0u;
    std::uint32_t glassLimit = 0u, glassEntryWord = 0u, glassSortWord = 0u, glassDrawWord = 0u, glassOwnerWord = 0u;
    bool glassListed = false, glassSaid = false;
    // The cars' lens flares (crowd_flares.cpp): the ghost car's flared
    // lights this frame (scene lights), their flare buffer (crowd_kernels.h's
    // FlareCommon) for the cars and lights it was made for, its words, the
    // flare frames run, the query and paint programs, the paint's camera.
    std::vector<std::uint32_t> flareLights;
    vk::BufferId flareWords = 0u;
    std::uint32_t flareEntries = 0u, flareQueryWord = 0u, flarePaintWord = 0u, flareResultWord = 0u, flareFrames = 0u;
    std::unique_ptr<vk::Program> flareQuery, flarePaint;
    bool flarePainted = false, flareSaid = false;
    glm::mat4 flarePaintClip{1.0f};
    glm::vec3 flarePaintRight{0.0f}, flarePaintUp{0.0f};
    // The cars' light from the map (crowd_light.cpp), when the car's
    // programs sample the LightFromMap atlas: each listed car's own capture
    // (as the local car's: the map's instances below it, lit by their
    // prelight) in a cell of `cell` pixels of the atlas (`columns` cells a
    // row), reduced as the local car's atlas is to the level `level` its
    // programs sample; that level of a 128-texel atlas whose first cell is
    // the car's (the others white) is the car's block (`texels` square,
    // a texel more on each side as the clamp reads it) in the sampled
    // texture (`blocks` a row). Block 0 is white (no capture). The scene's
    // candidates (its instances that may draw: model rows, prelight
    // mapping, shared geometry, box) and a grid of them over X/Z are on the
    // GPU; per frame the words hold the counters, each listed car's capture,
    // the captures' listed cars, the pairs (capture, candidate) and per
    // vertex layout their draw commands.
    struct Light {
        const void *scene = nullptr;
        bool made = false, said = false;
        // Which of the car's draws sample it: opaque parts, glass.
        bool opaque = false, glass = false;
        std::uint32_t level = 5u, cellLevel = 2u, texels = 2u, cell = 16u, columns = 0u, blocks = 0u;
        std::uint32_t captureLimit = 0u, captureCap = 0u, pairLimit = 0u;
        // (The atlas's rows of cells: a batch's.)
        std::uint32_t batchRows = 1u;
        std::uint32_t candidates = 0u, gridColumns = 0u, gridRows = 0u, gridWord = 0u, movingWord = 0u, moving = 0u;
        glm::vec3 gridOrigin{0.0f};
        float gridCell = 32.0f;
        std::vector<std::uint32_t> instances;       // per candidate its scene instance
        std::vector<std::uint32_t> movingCandidates; // candidates without a static box
        vk::BufferId table = 0u, words = 0u, staging = 0u;
        std::uint32_t slotWord = 4u, captureWord = 0u, pairWord = 0u, activeWord = 0u;
        std::array<std::uint32_t, 2> commandWord{};
        vk::TextureId atlas = 0u, depth = 0u, sampled = 0u;
        std::unique_ptr<vk::Program> capture, list, pairs, reduce;
        // Its kernels' values (not the crowd's: the off-scene passes, which
        // the crowd's casters are part of, may be recording on their thread
        // meanwhile).
        std::unique_ptr<vk::DrawState> values;
        // What overflowed (CrowdCull's readback: 32 captures, 64 pairs).
        std::uint32_t overflow = 0u;
        // This frame's: made (the cars' blocks hold their captures).
        bool ready = false;
    };
    std::shared_ptr<Light> light;
    // This frame's off-scene values the light from the map's captures take
    // (made after the visibility: only the cars seen are captured).
    const OffSceneFrame *lightFrame = nullptr;
    // The hemispheres' values, made after the visibility (CrowdHemiLater).
    const OffSceneFrame *hemiFrame = nullptr;
    glm::vec3 hemiCamera{0.0f}, hemiUp{0.0f}, hemiSun{0.0f};
    // The crowd's shadows drawn after the camera's rays (CrowdShadowsLate),
    // their casters' rays only where the visible surfaces read; the frame's
    // off-scene values; the pass they draw in (the off-scene's draws none).
    // The drawn water captures' views (their surfaces read the base
    // cascade; the main view's read every cascade): CasterViews. More than
    // three: every car cast.
    std::vector<glm::mat4> captureViews;
    bool captureViewsKnown = false;
    bool sunLate = false;
    // With water: the base cascade's casters drawn with the cascade's pass,
    // before the water's captures, whose receivers read the base cascade
    // (every receiver in a capture: instance_draw.cpp's ownReceiver); the
    // other cascades, read by the main view's receivers only, late.
    bool sunLateBaseEarly = false;
    const OffSceneFrame *sunFrame = nullptr;
    const void *sunLatePass = nullptr;
    // The off-scene recording the late shadows wait for (the frame's
    // OffSceneRun, joined just before CrowdShadowsLate) and its profile.
    OffSceneRun *sunLateOffScene = nullptr;
    DrawProfile *sunLateProfile = nullptr;
    // The cars' hemisphere specular (crowd_hemi.cpp), as the local car's
    // (RenderVehicleHemisphere): per listed car its own, in a block of the
    // crowd's texture (its cell, `cell` texels a side, with a texel of
    // black around it, as the local car's texture holds around its cell;
    // `columns` blocks a row). The scene's hemisphere lights are on the
    // GPU (per light: position, specular radius squared, direction, spot,
    // cone cosines and falloff, specular colour); per frame the words hold
    // the most lights a car took, a draw command per pass (the sun's, then
    // each light's) and per listed car its basis (right, up, forward) and
    // lights (packed colour and attenuation, direction).
    struct Hemi {
        const void *scene = nullptr;
        std::size_t sceneLights = 0u;
        bool night = false, made = false, said = false;
        std::vector<std::uint32_t> lights;
        // Blocks for `room` listed cars (block 0: the local car's), at most
        // `roomCap` (what the texture's bytes hold).
        std::uint32_t cell = 0u, columns = 0u, room = 0u, roomCap = 0u, width = 0u, height = 0u;
        // The listed cars' blocks (their numbers at mapWord: only the cars
        // the camera's rays met have one), the blocks given read back.
        std::uint32_t mapWord = 0u, mapRoom = 0u, seenNext = 0u;
        vk::BufferId seenBack = 0u;
        bool fullSaid = false;
        vk::BufferId table = 0u, words = 0u;
        vk::TextureId atlas = 0u;
        std::unique_ptr<vk::Program> list, commands, draw;
        std::unique_ptr<vk::DrawState> values;
        // This frame's: drawn (the cars' blocks hold their hemispheres).
        bool ready = false;
    };
    std::shared_ptr<Hemi> hemi;
    // The scene's local lights as each car selects its own
    // (crowd_local_lights.cpp): those any car may be lit by (lit, with a
    // radius, night-only ones only at night, not a car's own), in scene
    // order, each with what the selection and the registers read; a grid
    // of them over X/Z (each cell lists, in order, the lights whose radius
    // and the car's light box's reach take in a point of it); this frame's
    // lights whose mip bindings are active (bits). Made again when the
    // scene, the night or the car's light box changes.
    struct LocalLights {
        const void *scene = nullptr;
        std::size_t sceneLights = 0u;
        bool night = false;
        glm::vec3 center{0.0f}, half{0.0f};
        float radius = 0.0f, spread = 0.0f;
        std::vector<std::uint32_t> lights;
        vk::BufferId words = 0u;
        std::uint32_t gridWord = 0u, entryWord = 0u, columns = 0u, rows = 0u;
        glm::vec2 origin{0.0f};
        float inverseCell = 0.0f;
        std::vector<std::uint32_t> active;
    } localLights;
    bool failed = false;
    bool rays = false;
    // This frame's view and time.
    glm::mat4 viewProjection{1.0f};
    glm::vec3 eye{0.0f};
    double timeMs = 0.0;
    float pixelScale = 1.0f;
    std::array<float, 8> lodFrom{};
    // This frame's cars listed (culled), their visible clusters listed (visible).
    bool culled = false, visible = false;
    // The rays' state (crowd_rays.cpp).
    struct Rays;
    std::shared_ptr<Rays> rayState;
    // The raster's state (crowd_raster.cpp).
    struct Raster;
    std::shared_ptr<Raster> rasterState;
};

namespace crowd {

void Barrier(VkCommandBuffer commands, VkPipelineStageFlags from, VkAccessFlags fromAccess, VkPipelineStageFlags to,
             VkAccessFlags toAccess);

constexpr VkPipelineStageFlags DrawStages = VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT |
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
constexpr VkAccessFlags DrawAccess = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_INDEX_READ_BIT |
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
constexpr VkAccessFlags ShaderAccess = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
constexpr VkPipelineStageFlags ComputeStages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
constexpr VkAccessFlags ComputeAccess = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
        VK_ACCESS_INDIRECT_COMMAND_READ_BIT;

// A kernel: the common part (crowd_kernels.h) and its body, with defines.
std::unique_ptr<vk::Program> BuildKernel(vk::Gpu &gpu, const char *name, const char *body, const char *defines = "");

}  // namespace crowd

}  // namespace foreverviewer
