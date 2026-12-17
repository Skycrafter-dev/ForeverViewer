// A crowd's cars as shadow casters (see crowd.h): in each directional
// cascade, after its own casters, every car whose box the cascade's light
// volume holds casts with the ghost car's caster programs (the shadow
// pass's, FV_CROWD: each instance a car, its part's model made as the
// ghost car's: InstancePoses, NativeDirectionalShadowCasterModel), each
// part at the coarsest of the car's caster levels (crowd_mesh.h) whose
// measured deviation stays below half a texel of the cascade (an alpha
// tested part: of its shading levels, which keep texture coordinates).

#include "app/viewer/crowd/crowd.h"
#include "app/viewer/crowd/crowd_kernels.h"
#include "app/viewer/crowd/crowd_caster_filter.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/draw/glsl_program.h"
#include "app/viewer/native_directional_shadow.h"
#include "app/viewer/shadows/shadow_cascade_pass.h"
#include "engine/core/native_float.h"
#include "shadow_frag.h"
#include "shadow_opaque_frag.h"
#include "shadow_vert.h"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>

namespace foreverviewer {

using namespace crowd;
namespace K = crowd_kernels;

namespace {

static_assert(K::CasterRecordWord == 328u, "CasterList writes its records from word 328");

// The crowd caster program's library: a car's part's model from its
// record (position, rotation) and the part's rest, offset as a delayed
// caster's (NativeDirectionalShadowCasterModel).
constexpr const char *CasterLibrary = R"glsl(
layout(std430) readonly buffer FvCrowdCasters { uint fvCrowdCasters[]; };
layout(std430) readonly buffer FvCrowdBits { uint fvCrowdBits[]; };
uniform mat4 fvCrowdRest;
uniform uvec4 fvCrowdCaster;  // the caster flags (16: the image's native DXT rows), delayed, the cars' wheels' word, the list's word (0: none)
uniform vec4 fvCrowdShift;    // a delayed caster's world offset
// An animated part's (crowd_wheels.cpp): kind, wheel, following its surface; its target's transforms.
uniform vec4 fvCrowdAnimation;
uniform mat4 fvCrowdParent;
uniform mat4 fvCrowdLocal;
uniform mat4 fvCrowdInverseLocal;
uniform mat4 fvCrowdInverseParent;
mat4 fvCrowdCasterModel() {
    // (Through the clusters' list of records where drawn per cluster.)
    uint index = uint(gl_BaseInstanceARB + gl_InstanceID);
    if (fvCrowdCaster.w != 0u) index = fvCrowdCasters[fvCrowdCaster.w + index];
    uint o = 328u + index * 8u;
    vec3 position = vec3(uintBitsToFloat(fvCrowdCasters[o]), uintBitsToFloat(fvCrowdCasters[o + 1u]),
                         uintBitsToFloat(fvCrowdCasters[o + 2u]));
    vec4 rotation = vec4(uintBitsToFloat(fvCrowdCasters[o + 3u]), uintBitsToFloat(fvCrowdCasters[o + 4u]),
                         uintBitsToFloat(fvCrowdCasters[o + 5u]), uintBitsToFloat(fvCrowdCasters[o + 6u]));
    mat4 rest = fvCrowdRest;
    if (fvCrowdAnimation.x != 0.0) {
        uint car = fvCrowdCasters[o + 7u], wheel = uint(fvCrowdAnimation.y);
        rest = fvAnimatedRest(rest, uint(fvCrowdAnimation.x), wheel, fvCrowdAnimation.z != 0.0,
                              uintBitsToFloat(fvCrowdBits[fvCrowdCaster.z + car * 8u + wheel]),
                              uintBitsToFloat(fvCrowdBits[fvCrowdCaster.z + car * 8u + 4u]), fvCrowdParent, fvCrowdLocal,
                              fvCrowdInverseLocal, fvCrowdInverseParent);
    }
    mat4 model = fvCarModel(position, rotation, rest);
    if (fvCrowdCaster.y != 0u) {
        for (int axis = 0; axis < 3; ++axis) {
            precise float moved = fvCrowdShift[axis] + model[3][axis];
            model[3][axis] = moved;
        }
    }
    return model;
}
uint fvCrowdCasterFlags() { return fvCrowdCaster.x; }
)glsl";

// The cars' shadow depth from the light's rays: per texel of the cascade's
// viewport its depth (the rays' rows as the framebuffer's), none: 1.
constexpr const char *RayDepthVertex = R"glsl(#version 450
void main() {
    gl_Position = vec4(gl_VertexIndex == 1 ? 3.0 : -1.0, gl_VertexIndex == 2 ? 3.0 : -1.0, 0.0, 1.0);
}
)glsl";
constexpr const char *RayDepthFragment = R"glsl(#version 450
layout(std430) readonly buffer FvRayDepth { uint fvRayDepth[]; };
uniform vec4 uRayDepth;  // the viewport: x, y, width, height
uniform vec4 uRayDepthRows;  // x: rows the other way
void main() {
    ivec2 p = ivec2(floor(gl_FragCoord.xy - uRayDepth.xy));
    if (uRayDepthRows.x != 0.0) p.y = int(uRayDepth.w) - 1 - p.y;
    if (p.x < 0 || p.y < 0 || p.x >= int(uRayDepth.z) || p.y >= int(uRayDepth.w)) discard;
    float depth = uintBitsToFloat(fvRayDepth[uint(p.y) * uint(uRayDepth.z) + uint(p.x)]);
    if (depth >= 1.0) discard;
    gl_FragDepth = depth;
}
)glsl";

}  // namespace

// The parts that cast (as the shadow pass's candidates).
bool Renderer::CrowdCasterParts() {
    Crowd &c = *crowd_;
    if (c.casterPartsMade) return !c.casterParts.empty();
    c.casterPartsMade = true;
    c.casterParts.clear();
    for (std::uint32_t part = 0u; part < c.partInstances.size(); ++part)
        if (std::find(shadow_.casterCandidates.begin(), shadow_.casterCandidates.end(), c.partInstances[part]) !=
            shadow_.casterCandidates.end())
            c.casterParts.push_back(part);
    return !c.casterParts.empty();
}

// The programs: the shadow pass's caster programs (alpha tested, opaque),
// made on the frame thread before the off-scene passes start (which may
// record on their own thread), again when the game's caster programs
// change.
// FOREVERVIEWER_CROWD_CASTER_OCCLUSION=0: the casters drawn without their
// occlusion test in the light's view.
static int CasterOcclusionMode() {
    static const int mode = [] {
        const char *value = std::getenv("FOREVERVIEWER_CROWD_CASTER_OCCLUSION");
        return value == nullptr ? 1 : std::atoi(value);
    }();
    return mode;
}
static bool CasterOcclusionOn() { return CasterOcclusionMode() != 0; }

void Renderer::CrowdCasterPrograms() {
    if (!crowd_ || crowd_->failed || crowd_->work == 0u) return;
    Crowd &c = *crowd_;
    // The cascades' pyramids made here, on the frame thread (the off-scene
    // passes, which may record on their own thread, make no GPU objects).
    if (CasterOcclusionOn())
        for (std::size_t cascade = 0u; cascade < std::min<std::size_t>(c.casterOcclusion.size(), shadow_.depthTextures.size());
             ++cascade) {
            const vk::TextureId depth = shadow_.depthTextures[cascade];
            if (depth == 0u) continue;
            Crowd::CasterOcclusion &occlusion = c.casterOcclusion[cascade];
            if (!occlusion.previous) occlusion.previous = std::make_unique<vk::HiZ>(*gpu_);
            if (!occlusion.current) occlusion.current = std::make_unique<vk::HiZ>(*gpu_);
            if (!occlusion.previous->Fits(depth)) occlusion.valid = false;
            occlusion.previous->Reserve(depth);
            occlusion.current->Reserve(depth);
        }
    if (crowdOptions_.shadowDepthFromRays && !c.rayDepthProgram) {
        std::string error;
        c.rayDepthProgram = BuildGlslProgram(*gpu_, RayDepthVertex, RayDepthFragment, "crowd ray depth", &error);
        if (!c.rayDepthProgram) std::fprintf(stderr, "crowd: shadow depth from rays: %s\n", error.c_str());
    }
    if (c.casterPrograms[0] && c.casterGame == shadowPrograms_.gameVertex) return;
    if (c.casterFailed) return;
    c.casterGame = shadowPrograms_.gameVertex;
    if (c.casterSamples != 0u) {
        const std::string &game = shadowPrograms_.gameVertex[1];
        const std::string vertex = std::string("#version 450\n") +
                 (game.empty() ? std::string() : "#define FV_GAME_PROGRAM\n" + game + "\n") + crowd_caster_filter::Vertex;
        std::string error;
        c.casterSampleProgram = BuildGlslProgram(*gpu_, vertex, ShadowOpaqueFragmentShader, "crowd filtered casters", &error);
        if (!c.casterSampleProgram) std::fprintf(stderr, "crowd: filtered casters: %s\n", error.c_str());
    }
    for (std::size_t opaque = 0u; opaque < 2u; ++opaque) {
        std::string vertex = ShadowVertexShader;
        const std::string &game = shadowPrograms_.gameVertex[opaque];
        const auto main = vertex.rfind("\nvoid main()");
        vertex.insert(main + 1u, (game.empty() ? std::string() : "#define FV_GAME_PROGRAM\n" + game + "\n") +
                                         crowd_glsl::Math + CasterLibrary);
        vertex.insert(vertex.find('\n', vertex.find("#version")) + 1u,
                      "#define FV_CROWD\n#extension GL_ARB_gpu_shader5 : enable\n");
        std::string error;
        c.casterPrograms[opaque] = BuildGlslProgram(*gpu_, vertex, opaque ? ShadowOpaqueFragmentShader : ShadowFragmentShader,
                                                    opaque ? "crowd caster opaque" : "crowd caster", &error);
        if (!c.casterPrograms[opaque]) {
            std::fprintf(stderr, "crowd: casts no shadow: %s\n", error.c_str());
            c.casterPrograms = {};
            c.casterFailed = true;
            return;
        }
    }
}

// Whether this frame's crowd shadows wait for the camera's rays: where the
// shadow maps' first readers come after them (the pre-pass's mask resolved
// from its depth, as main_pass.cpp's deferredMask; no water captures,
// which read them before). FOREVERVIEWER_CROWD_SUN_NEEDED=0: never.
// Whether the frame's surfaces read the crowd's shadows: CrowdOptions::
// shadows, but for a mood lit by a light-map pack in its RGB context
// (Sunset, Night), whose world permutations have no shadow stage (the light
// map holds the shadows) and whose cars take their light from the map:
// there no surface reads the cascades the crowd would cast into.
bool Renderer::CrowdShadowsRead() const {
    return crowdOptions_.shadows && !(mood_.vehicleRgbLightFromMap && !mood_.ambientSettings.lightMapPackPath.empty());
}

bool Renderer::CrowdSunLatePlanned() {
    static const bool off = [] {
        const char *value = std::getenv("FOREVERVIEWER_CROWD_SUN_NEEDED");
        return value != nullptr && std::atoi(value) == 0;
    }();
    if (off || !crowd_ || !crowd_->rayState || !CrowdShadowsRead()) return false;
    static const bool gpuCull = [] {
        const char *value = std::getenv("FOREVERVIEWER_GPU_CULL");
        return value != nullptr && std::strcmp(value, "0") != 0;
    }();
    const bool deferredShadows = deferred_.imageSpace && !gpuCull && deferred_.depthTexture != 0u &&
            options_.worldShadowMapsEnabled && mood_.directionalLightCastsShadows && !lowSunWithoutWorldShadows_;
    const bool mask = deferredShadows && options_.particleViewportShadowQuality >= 4u &&
            !(mood_.vehicleRgbLightFromMap && !mood_.ambientSettings.lightMapPackPath.empty());
    return mask && std::all_of(deferred_.stdGpu.begin(), deferred_.stdGpu.end(), [](const auto &p) { return p != nullptr; });
}

// After the camera's rays (CrowdVisibility, in the pre-pass): each active
// cascade's crowd casters drawn over its world casters, as the cascade's
// pass would have (its state, the caster viewport, its matrix).
void Renderer::CrowdShadowsLate(vk::DrawState &ds) {
    Crowd &c = *crowd_;
    if (c.sunFrame == nullptr) return;
    const OffSceneFrame &frame = *c.sunFrame;
    const vk::PassTarget scene = gpu_->CurrentTarget();
    const auto viewport = ds.CurrentViewport();
    ShadowCascadePass pass{ds, nullptr, frame};
    pass.nativeShadowBiasUnits = NativeDirectionalShadowD16BiasUnits(frame.vendorId);
    pass.shadowStaticCacheEnabled = std::getenv("FOREVERVIEWER_NO_SHADOW_CACHE") == nullptr;
    ds.UseProgram(shadowPrograms_.program.get());
    ds.CullFace(VK_CULL_MODE_FRONT_BIT);
    ds.DepthCompare(VK_COMPARE_OP_LESS);
    ds.DepthClamp(false);
    ds.DepthTest(true);
    ds.DepthWrite(true);
    ds.BlendEnable(false);
    ds.Scissor(false);
    ds.PolygonOffsetEnable(true);
    ds.PolygonOffsetValues(directionalShadowBias_.slope, pass.nativeShadowBiasUnits.value_or(0.32768f));
    c.sunLatePass = &pass;
    for (std::size_t cascade = 0u; cascade < frame.shadows.active.size() && cascade < shadow_.depthTextures.size(); ++cascade) {
        if (!frame.shadows.active[cascade] || shadow_.depthTextures[cascade] == 0u) continue;
        if (cascade == 0u && c.sunLateBaseEarly) continue;
        const std::int32_t size = static_cast<std::int32_t>(cascade == 0u ? baseWorldShadowMapSize_ : 1280u);
        gpu_->SetTarget(TextureTarget(*gpu_, 0u, shadow_.depthTextures[cascade]));
        ds.Viewport(1.0f, 1.0f, static_cast<float>(size - 2), static_cast<float>(size - 2));
        CrowdShadows(pass, cascade, size,
                     NativeDirectionalShadowRasterProjection(frame.shadows.lightViewProjections[cascade], static_cast<float>(size)));
    }
    c.sunLatePass = nullptr;
    ds.PolygonOffsetEnable(false);
    gpu_->SetTarget(scene);
    ds.Viewport(viewport.x, viewport.y, viewport.width, viewport.height);
}

void Renderer::CrowdShadows(ShadowCascadePass &pass, std::size_t cascade, std::int32_t shadowSize,
                            const glm::mat4 &lightViewProjection) {
    // (Drawn after the camera's rays this frame: CrowdShadowsLate.)
    // (But the base cascade where the water's captures read it first:
    // sunLateBaseEarly.)
    if (crowd_ && crowd_->sunLate && crowd_->sunLatePass != &pass && !(cascade == 0u && crowd_->sunLateBaseEarly)) return;
    if (!CrowdShadowsRead() || !crowd_ || !crowd_->culled || crowd_->failed || crowd_->work == 0u ||
        !shadow_.casterCandidatesReady)
        return;
    Crowd &c = *crowd_;
    if (!c.casterPrograms[0] || !c.casterPrograms[1] || !CrowdCasterParts()) return;
    // The deviation allowed: half a texel (the light's raster is
    // orthographic; else none).
    float allowed = 0.0f;
    const glm::mat4 &m = lightViewProjection;
    if (m[0][3] == 0.0f && m[1][3] == 0.0f && m[2][3] == 0.0f && m[3][3] == 1.0f && shadowSize > 2) {
        const float scale = std::max(glm::length(glm::vec3(m[0][0], m[1][0], m[2][0])),
                                     glm::length(glm::vec3(m[0][1], m[1][1], m[2][1])));
        allowed = 1.0f / (static_cast<float>(shadowSize - 2) * scale) * (crowdOptions_.detailPixels / 0.5f);
    }
    const bool opaqueAvailable = shadowPrograms_.opaqueProgram != nullptr;
    // The parts' casters as the shadow pass builds them, and the delayed
    // casters' offset (NativeDirectionalShadowCasterModel).
    struct Part {
        std::uint32_t part = 0u;
        ShadowCaster caster;
        ShadowCasterMaterial material;
        bool delayed = false;
        std::int32_t vertexOffset = 0;
        std::array<std::uint32_t, 2> range{};
    };
    std::vector<Part> parts;
    const CrowdMesh::SampleBlocks *blocks = nullptr;
    bool regular = allowed > 0.0f && shadowSize % 2 == 0;
    bool twoSided = false;
    for (const std::uint32_t part : c.casterParts) {
        Part made;
        made.part = part;
        if (!BuildShadowCaster(pass, false, c.partInstances[part], made.caster)) continue;
        made.material = ResolveShadowCasterMaterial(made.caster);
        const bool alphaTested = !(opaqueAvailable && made.caster.opaque);
        std::size_t level = 0u;
        for (std::size_t next = 1u; next < c.mesh.casterLevels.size(); ++next) {
            const CrowdMesh::CasterLevel &candidate = c.mesh.casterLevels[next];
            if (candidate.error >= allowed) break;
            if (!alphaTested || candidate.shading) level = next;
        }
        made.range = c.mesh.casterLevels[level].ranges[part];
        if (made.range[1] == 0u) continue;
        const auto &instance = scene_->instances[c.partInstances[part]];
        const auto [baseVertex, weight] =
                MeshDrawFrame(geometry_.meshes[instance.meshIndex], instance.materialIndex, true, pass.frame.subVisualTimeSeconds);
        if (weight != 0.0f) {
            if (!c.casterSaid) std::fprintf(stderr, "crowd: a part of the car casts no shadow: it blends two frames\n");
            c.casterSaid = true;
            continue;
        }
        const Mesh &mesh = geometry_.meshes[instance.meshIndex];
        made.vertexOffset = baseVertex + static_cast<std::int32_t>(mesh.shared ? mesh.sharedFirstVertex : 0u);
        made.delayed = (made.caster.sourceShaderFlags & 0x10000u) != 0u;
        regular &= baseVertex == 0 && !alphaTested && (!blocks || blocks == &c.mesh.casterLevels[level].samples);
        blocks = &c.mesh.casterLevels[level].samples;
        twoSided |= made.caster.cullDisabled;
        parts.push_back(std::move(made));
    }
    if (parts.empty()) return;
    if (std::getenv("FOREVERVIEWER_CROWD_CASTER_OCCLUSION_SAY") != nullptr && c.frames < 2u && cascade == 1u) {
        std::size_t delayedParts = 0u, alphaParts = 0u, cullMismatch = 0u;
        for (const Part &part : parts) {
            delayedParts += part.delayed ? 1u : 0u;
            alphaParts += (opaqueAvailable && part.caster.opaque) ? 0u : 1u;
            cullMismatch += (part.caster.cullDisabled == c.mesh.parts[part.part].cullBack) ? 1u : 0u;
        }
        std::fprintf(stderr, "crowd: casters: %zu parts, %zu delayed, %zu alpha tested, %zu whose cull differs from the draws'\n",
                     parts.size(), delayedParts, alphaParts, cullMismatch);
    }
    glm::vec3 shift(0.0f);
    for (std::size_t axis = 0u; axis < 3u; ++axis)
        shift[static_cast<int>(axis)] = static_cast<float>(NativeFloat::Multiply(
                directionalShadowBias_.extra, -static_cast<double>(mood_.sunDirection[axis])));
    const bool delayed = std::any_of(parts.begin(), parts.end(), [](const Part &part) { return part.delayed; });
    // The casters' occlusion in the light's view (crowd_kernels.h's
    // CasterOcclusion): the cars last frame's final pyramid hides are left
    // for a second test against this frame's pyramid after the others drew.
    const vk::TextureId depthTexture = cascade < shadow_.depthTextures.size() ? shadow_.depthTextures[cascade] : 0u;
    const auto viewport = pass.ds.CurrentViewport();
    const bool topOrigin = pass.ds.IsTopOrigin(), zeroToOne = pass.ds.ZeroToOne();
    // Or the casters' rays (crowd_rays.cpp's CrowdRaysLightCasters), where
    // the cascade is not too large and every part is opaque and in place:
    // only the cars whose surface the cascade's raster keeps first at some
    // texel draw.
    const bool lightRays = CrowdRaysLightTakes(cascade, lightViewProjection) &&
            !delayed &&
            std::all_of(parts.begin(), parts.end(), [&](const Part &part) { return opaqueAvailable && part.caster.opaque; });
    // (The rays mark the finest clusters they meet (and the groups met).
    // Then either only those clusters draw, at the finest level (or next to
    // them, or of a group met), each its listed casters, or the cars met
    // whole at their caster levels: per cascade whichever draws fewer
    // triangles by its counts three frames ago (casterModeCounts: the cars
    // met, the clusters' triangles). FOREVERVIEWER_CROWD_CASTER_CLUSTERS:
    // 1 always the clusters, 0 always the cars.)
    static const int clustersMode = [] {
        const char *value = std::getenv("FOREVERVIEWER_CROWD_CASTER_CLUSTERS");
        return value == nullptr ? -1 : std::atoi(value);
    }();
    const bool clusterBits = lightRays && c.casterLightBits != 0u && c.kernels->casterClusterCount &&
            c.kernels->casterClusterList && c.kernels->casterClusterCommands && c.casterModeCounts != 0u;
    const std::uint64_t frameNumber = gpu_->CurrentFrame()->Number();
    bool pickClusters = clustersMode != 0;
    if (clustersMode < 0 && clusterBits && c.frames >= 4u && cascade < 8u) {
        const auto *counts = reinterpret_cast<const std::uint32_t *>(gpu_->Buf(c.casterModeCounts).buffer.Mapped());
        const std::uint32_t *seen = counts + (cascade * 4u + (frameNumber + 1u) % 4u) * 2u;
        std::uint64_t carTriangles = 0u;
        for (const Part &part : parts) carTriangles += part.range[1] / 3u;
        pickClusters = static_cast<std::uint64_t>(seen[1]) <= static_cast<std::uint64_t>(seen[0]) * carTriangles;
    }
    const bool clusterDraws = clusterBits && pickClusters;
    // (Or the cars' depth from the rays themselves: CrowdOptions::shadowDepthFromRays.)
    const bool depthRays = clusterBits && crowdOptions_.shadowDepthFromRays && c.rayDepthProgram && CrowdRaysLightDepth() != 0u;
    // (One range of the casters whole: where the light's instances had no room.)
    const bool singleRange = clusterDraws || depthRays;
    // The outer four cascades have many subtexel triangles. Near the
    // camera most of the geometry survives and the ordinary path is faster;
    // it also keeps the exact vertex arithmetic for close self-shadow edges.
    if (clusterDraws) blocks = &c.mesh.clusterSamples;
    const bool filter = c.sunLate && lightRays && !depthRays && cascade < 4u && regular && blocks && blocks->groups != 0u &&
            c.casterSampleProgram && c.kernels->casterSampleStart && c.kernels->casterProject && c.kernels->casterSelect;
    const std::uint32_t lists = twoSided ? 2u : 1u, sampleRoom = c.casterSampleRoom / lists;
    const bool occluded = !lightRays && CasterOcclusionOn() && cascade < c.casterOcclusion.size() && depthTexture != 0u &&
            c.casterOcclusion[cascade].previous && c.casterOcclusion[cascade].previous->Fits(depthTexture) &&
            c.casterOcclusion[cascade].current && c.casterOcclusion[cascade].current->Fits(depthTexture) &&
            c.kernels->casterListOccluded && c.kernels->casterLate;
    if (occluded && std::getenv("FOREVERVIEWER_CROWD_CASTER_OCCLUSION_SAY") != nullptr && c.frames < 3u)
        std::fprintf(stderr, "crowd: casters' occlusion: cascade %zu viewport %.1f %.1f %.1f %.1f top origin %d zero to one %d depth %ux%u\n",
                     cascade, viewport.x, viewport.y, viewport.width, viewport.height, topOrigin ? 1 : 0, zeroToOne ? 1 : 0,
                     gpu_->ImageOf(depthTexture).Width(), gpu_->ImageOf(depthTexture).Height());
    const auto occlusionValues = [&](vk::Program &program, const vk::HiZ &hiz, const glm::mat4 &clip, bool test) {
        vk::DrawState &values = *c.kernels->casterValues;
        vk::SamplerDesc point;
        point.magFilter = point.minFilter = VK_FILTER_NEAREST;
        point.compare = false;
        values.SetTexture(program.Sampler("uHiz"), hiz.Texture(), point);
        values.Set(program.Uniform("uHizInfo"), static_cast<int>(hiz.SourceWidth()), static_cast<int>(hiz.SourceHeight()),
                   static_cast<int>(hiz.Levels()), test && CasterOcclusionMode() != 2 ? 1 : 0);
        values.Set(program.Uniform("uViewport"), viewport.x, viewport.y, viewport.width, viewport.height);
        // (The cascades' rows run against the pass's origin: frames match
        // the casters drawn without the test (FOREVERVIEWER_CROWD_CASTER_
        // OCCLUSION=0) within run-to-run noise; the other way they do not.
        // FOREVERVIEWER_CROWD_CASTER_ROWS: 0 the pass's, 2 hidden either way.)
        static const float rows = [] {
            const char *value = std::getenv("FOREVERVIEWER_CROWD_CASTER_ROWS");
            return value != nullptr ? static_cast<float>(std::atoi(value)) : 1.0f;
        }();
        values.Set(program.Uniform("uDepth"), hiz.DepthMargin(), topOrigin ? 1.0f : 0.0f, 0.0f, rows);
        values.SetMatrix4(program.Uniform("uTestClip"), glm::value_ptr(clip));
        values.StorageBuffer(7u, c.casterDeferred);
    };
    // The cascade's casters in ranges (crowd_slices.h): the frames measured
    // since, then this frame's ranges.
    CrowdSlicing &slicing = c.casterSlicing[std::min<std::size_t>(cascade, c.casterSlicing.size() - 1u)];
    const auto *counts = reinterpret_cast<const std::uint32_t *>(gpu_->Buf(c.sliceCounts).buffer.Mapped());
    const std::size_t countBase = std::min<std::size_t>(cascade, c.casterSlicing.size() - 1u) * CrowdSliceCounts;
    vk::Frame &frame = *gpu_->CurrentFrame();
    slicing.Measure(gpu_->Vulkan(), frame.Number(), gpu_->GetDevice().Capabilities().timestampPeriodNs,
                    counts != nullptr ? counts + countBase : nullptr, c.carCount);
    std::uint32_t sampleBegin = ~0u;
    std::uint32_t rangeCars = 0u;
    const std::uint32_t rangeCount = slicing.Ranges(c.carCount, &rangeCars);
    CrowdSlicing::Pending measured;
    measured.frame = frame.Number();
    measured.cars = rangeCars;
    measured.countWord = slicing.nextCount;
    slicing.nextCount = (slicing.nextCount + 1u) % CrowdSliceCounts;
    // The cascade's cars, their count read back, then the ranges' draws
    // (outside the pass).
    {
        VkCommandBuffer commands = gpu_->Outside();
        // The previous draws and the readback copy may still read this count.
        Barrier(commands, DrawStages | VK_PIPELINE_STAGE_TRANSFER_BIT, DrawAccess | VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        vkCmdFillBuffer(commands, gpu_->Handle(c.casters), 0u, 28u, 0u);
        vkCmdFillBuffer(commands, gpu_->Handle(c.casterDeferred), 0u,
                        lightRays && !clusterBits ? (1u + static_cast<VkDeviceSize>(c.carCount)) * 4u : 4u, 0u);
        if (clusterBits && !depthRays) vkCmdFillBuffer(commands, gpu_->Handle(c.casterLightBits), 0u, VK_WHOLE_SIZE, 0u);
        Barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, ComputeStages, ComputeAccess);
        // (Their own values: the off-scene passes may record on their own
        // thread while the frame thread's crowd kernels use the crowd's.)
        vk::DrawState &values = *c.kernels->casterValues;
        vk::Program &list = occluded ? *c.kernels->casterListOccluded : *c.kernels->casterList;
        CrowdValues(list, 0u, &values);
        values.SetMatrix4(list.Uniform("uClip"), glm::value_ptr(lightViewProjection));
        values.Set(list.Uniform("uShift"), shift.x, shift.y, shift.z, delayed ? 1.0f : 0.0f);
        // (Only the cars whose shadow can fall in a view whose surfaces read
        // the cascades: the main view, the drawn water captures. Reach:
        // eight texels of the cascade, far past its lookups' filter.)
        {
            std::array<float, 24u * 4u> planes{};
            glm::vec4 away(0.0f);
            std::uint32_t views = 0u;
            const glm::vec3 sun = glm::make_vec3(mood_.sunDirection);
            if (c.captureViewsKnown && c.captureViews.size() <= 3u && glm::length(sun) > 0.0f && shadowSize > 2) {
                const auto addView = [&](const glm::mat4 &v) {
                    const glm::vec4 r0(v[0][0], v[1][0], v[2][0], v[3][0]), r1(v[0][1], v[1][1], v[2][1], v[3][1]),
                            r2(v[0][2], v[1][2], v[2][2], v[3][2]), r3(v[0][3], v[1][3], v[2][3], v[3][3]);
                    const std::array<glm::vec4, 6> sides{r3 + r0, r3 - r0, r3 + r1, r3 - r1, r3 + r2, r3 - r2};
                    for (std::size_t i = 0u; i < 6u; ++i) std::memcpy(&planes[(views * 6u + i) * 4u], glm::value_ptr(sides[i]), 16u);
                    ++views;
                };
                addView(c.viewProjection);
                for (const glm::mat4 &view : c.captureViews) addView(view);
                const glm::mat4 &m = lightViewProjection;
                const float scale = std::min(glm::length(glm::vec3(m[0][0], m[1][0], m[2][0])), glm::length(glm::vec3(m[0][1], m[1][1], m[2][1])));
                const float texel = scale > 0.0f ? 2.0f / scale / static_cast<float>(shadowSize - 2) : 0.0f;
                const glm::vec3 along = -glm::normalize(sun);
                if (std::isfinite(texel) && texel > 0.0f && along.y < -0.01f) away = glm::vec4(along, 8.0f * texel + 0.1f);
            }
            values.SetFloats(list.Uniform("uViews"), planes.data(), 4u, 24u);
            values.Set(list.Uniform("uViewAway"), away.x, away.y, away.z, away.w);
            values.Set(list.Uniform("uViewCount"), static_cast<int>(views), 0, 0, 0);
        }
        values.StorageBuffer(5u, c.casters);
        if (occluded) {
            Crowd::CasterOcclusion &occlusion = c.casterOcclusion[cascade];
            occlusionValues(list, *occlusion.previous, occlusion.previousClip, occlusion.valid);
        }
        CrowdDispatch(list, c.carCount, 0u, true, &values);
        {
            VkCommandBuffer copying = gpu_->Outside();
            Barrier(copying, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_ACCESS_TRANSFER_READ_BIT);
            const VkBufferCopy count{0u, (countBase + measured.countWord) * 4u, 4u};
            vkCmdCopyBuffer(copying, gpu_->Handle(c.casters), gpu_->Handle(c.sliceCounts), 1u, &count);
        }
        if (lightRays) {
            // (The rows as the occlusion test runs them.)
            static const bool rowsFlipped = [] {
                const char *value = std::getenv("FOREVERVIEWER_CROWD_CASTER_ROWS");
                return value == nullptr || std::atoi(value) == 1;
            }();
            if (depthRays)
                CrowdRaysLightCasters(cascade, lightViewProjection, glm::vec4(viewport.x, viewport.y, viewport.width, viewport.height),
                                      topOrigin != rowsFlipped, CrowdRaysLightDepth(), 0u, true,
                                      pass.nativeShadowBiasUnits.value_or(0.32768f), directionalShadowBias_.slope);
            else
                CrowdRaysLightCasters(cascade, lightViewProjection, glm::vec4(viewport.x, viewport.y, viewport.width, viewport.height),
                                      topOrigin != rowsFlipped, clusterBits ? c.casterLightBits : c.casterDeferred,
                                      clusterBits ? c.casterBitWords : 0u);
        }
        std::array<std::int32_t, 64u * 4u> partRanges{};
        for (const Part &part : parts) {
            partRanges[part.part * 4u] = static_cast<std::int32_t>(part.range[1]);
            partRanges[part.part * 4u + 1u] = static_cast<std::int32_t>(part.range[0]);
            partRanges[part.part * 4u + 2u] = part.vertexOffset;
            partRanges[part.part * 4u + 3u] = part.caster.cullDisabled ? 2 : 1;
        }
        const auto clusterValues = [&](vk::Program &program, bool countsOnly) {
            CrowdValues(program, 0u, &values);
            static const int alone = [] {
                const char *value = std::getenv("FOREVERVIEWER_CROWD_CASTER_NEIGHBOURS");
                return value != nullptr && std::atoi(value) == 0 ? 1 : 0;
            }();
            values.Set(program.Uniform("uLightBits"), alone | (countsOnly ? 2 : 0), static_cast<int>(c.casterBitWords),
                       static_cast<int>(c.casterClusterWord), static_cast<int>(c.casterListWord));
            values.StorageBuffer(5u, c.casters);
            values.StorageBuffer(7u, c.casterLightBits);
        };
        if (clusterBits && !depthRays) {
            // Per finest cluster the cascade's casters whose cluster (or one
            // next to it, or its group) the rays met: counted (with the cars
            // met and the clusters' triangles: k[4], k[5]), the commands and
            // lists' offsets, listed; or only the cars' and triangles' counts.
            clusterValues(*c.kernels->casterClusterCount, !clusterDraws);
            CrowdDispatch(*c.kernels->casterClusterCount, c.carCount, 0u, true, &values);
            if (cascade < 8u) {
                VkCommandBuffer copying = gpu_->Outside();
                Barrier(copying, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_ACCESS_TRANSFER_READ_BIT);
                const VkBufferCopy seen{16u, (cascade * 4u + frameNumber % 4u) * 8u, 8u};
                vkCmdCopyBuffer(copying, gpu_->Handle(c.casters), gpu_->Handle(c.casterModeCounts), 1u, &seen);
                Barrier(copying, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, ComputeStages, ComputeAccess);
            }
        }
        if (clusterDraws && !depthRays) {
            vk::Program &commandsProgram = *c.kernels->casterClusterCommands;
            CrowdValues(commandsProgram, 0u, &values);
            values.SetInts(commandsProgram.Uniform("uParts"), partRanges.data(), 4u, 64u);
            values.Set(commandsProgram.Uniform("uLightBits"), static_cast<int>(c.casterCommandWord), static_cast<int>(c.casterListRoom),
                       static_cast<int>(c.casterClusterWord), 0);
            values.StorageBuffer(5u, c.casters);
            values.StorageBuffer(7u, c.casterRanges);
            CrowdDispatch(commandsProgram, 64u, 0u, true, &values);
            clusterValues(*c.kernels->casterClusterList, false);
            values.Set(c.kernels->casterClusterList->Uniform("uSample"), static_cast<int>(c.casterListRoom),
                       filter ? static_cast<int>(c.casterSlots) : 0, 0, 0);
            CrowdDispatch(*c.kernels->casterClusterList, c.carCount, 0u, true, &values);
            Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, DrawStages, DrawAccess);
        }
        if (lightRays) {
            vk::Program &compact = *c.kernels->casterCompact;
            CrowdValues(compact, 0u, &values);
            // (1: only where the light's instances had no room; 2: the cars
            // whose clusters the rays met; 0: the cars marked.)
            const int mode = singleRange ? 1 : (clusterBits ? 2 : 0);
            values.Set(compact.Uniform("uLightRoom"), mode, static_cast<int>(c.casterBitWords), 0, static_cast<int>(1u + c.carCount));
            values.StorageBuffer(5u, c.casters);
            values.StorageBuffer(7u, mode == 0 ? c.casterDeferred : c.casterLightBits);
            CrowdDispatch(compact, c.carCount, 0u, true, &values);
            // Replace the initial count for this slice with the count met by rays.
            VkCommandBuffer copying = gpu_->Outside();
            Barrier(copying, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
            const VkBufferCopy met{8u, (countBase + measured.countWord) * 4u, 4u};
            vkCmdCopyBuffer(copying, gpu_->Handle(c.casters), gpu_->Handle(c.sliceCounts), 1u, &met);
            static const bool say = std::getenv("FOREVERVIEWER_CROWD_REBRAID_STATS") != nullptr;
            if (say) {
                std::fprintf(stderr, "crowd: cascade %zu: the casters' rays met %u cars (a frame ago)\n", cascade, slicing.taken);
                std::fprintf(stderr, "crowd: cascade %zu: caster drawing including filter %.3f ms\n", cascade, slicing.lastMs);
            }
        }
        if (filter) {
            // Include the bounded filter in this range's draw timing.
            sampleBegin = frame.SpareTimestamp();
            if (sampleBegin != ~0u) frame.WriteTimestamp(sampleBegin, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
            vk::Program &start = *c.kernels->casterSampleStart;
            CrowdValues(start, 0u, &values);
            // Limit one selection dispatch to 64M input triangles (an
            // interactive GPU is shared with the desktop; see crowd_slices.h).
            values.Set(start.Uniform("uSample"), static_cast<int>(c.casterSlots), static_cast<int>(c.partInstances.size()),
                       clusterDraws ? 0 : static_cast<int>(blocks->groups), 1000000);
            values.StorageBuffer(5u, c.casters);
            CrowdDispatch(start, 64u, 0u, true, &values);
            const auto dispatch = [&](vk::Program &program, std::uint32_t offset) {
                values.StorageBuffer(5u, c.casters);
                values.StorageBuffer(7u, c.casterSamples);
                gpu_->DispatchIndirect(program, values, gpu_->Handle(c.casters), offset * 4u);
                Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, ShaderAccess, ComputeStages, ComputeAccess);
            };
            vk::Program &project = *c.kernels->casterProject;
            CrowdValues(project, 0u, &values);
            values.SetMatrix4(project.Uniform("uClip"), glm::value_ptr(lightViewProjection));
            values.Set(project.Uniform("uSample"), static_cast<int>(c.casterSlots), static_cast<int>(c.casterTransformWord),
                       clusterDraws ? 1 : 0, 0);
            dispatch(project, 8u);
            vk::Program &select = *c.kernels->casterSelect;
            CrowdValues(select, 0u, &values);
            values.Set(select.Uniform("uSample"), static_cast<int>(c.casterSlots), static_cast<int>(blocks->word),
                       static_cast<int>(c.casterSampleWord), static_cast<int>(sampleRoom));
            // The common pose table (binding 4) isn't needed in this pass.
            // Write packed triangle IDs there, after binding 7's matrix rows.
            values.StorageBuffer(4u, c.casterSamples);
            values.Set(select.Uniform("uCluster"), clusterDraws ? static_cast<int>(c.casterListWord + c.casterListRoom) : 0,
                       0, 0, 0);
            values.Set(select.Uniform("uHalf"), viewport.width * 0.5f, viewport.height * 0.5f, 0.008f, 0.0f);
            values.SetInts(select.Uniform("uParts"), partRanges.data(), 4u, 64u);
            dispatch(select, 12u);
        }
        {
            vk::Program &args = *c.kernels->casterArgs;
            CrowdValues(args, 0u, &values);
            values.SetInts(args.Uniform("uParts"), partRanges.data(), 4u, 64u);
            const bool filterClusters = clusterDraws && filter;
            values.Set(args.Uniform("uLimits"), static_cast<int>(c.partInstances.size()),
                       filterClusters ? static_cast<int>(c.casterCommandWord) : 0, 0, 0);
            // (With the clusters' draws, the casters whole only where the
            // light's instances had no room: one range.)
            const std::uint32_t argRanges = singleRange ? 1u : rangeCount;
            values.Set(args.Uniform("uRanges"), static_cast<int>(argRanges), static_cast<int>(singleRange ? c.carCount : rangeCars),
                       lightRays ? 1 : 0, filter ? static_cast<int>(sampleRoom) : 0);
            values.StorageBuffer(5u, c.casters);
            values.StorageBuffer(7u, c.casterRanges);
            CrowdDispatch(args, std::max(argRanges * 64u, filterClusters ? c.mesh.clusterCount : 0u), 0u, true, &values);
            Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, DrawStages, DrawAccess);
        }
    }
    vk::DrawState &ds = pass.ds;
    const auto drawRanges = [&](bool clusterDraws, bool fallback) {
        // Range by range (a submission each), timed; each range every part.
        for (std::uint32_t range = 0u; range < (clusterDraws || fallback ? 1u : rangeCount); ++range) {
            // (Timestamps outside the pass.)
            gpu_->Outside();
            const bool firstSamples = filter && range == 0u && !fallback;
            std::array<std::uint32_t, 2> queries{firstSamples ? sampleBegin : frame.SpareTimestamp(), ~0u};
            if (!firstSamples && queries[0] != ~0u) frame.WriteTimestamp(queries[0], VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
            if (firstSamples) {
                const vk::Program &program = *c.casterSampleProgram;
                ds.UseProgram(&program);
                ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
                ds.Vertices().Clear();
                ds.StorageBuffer(static_cast<std::uint32_t>(program.BlockBinding("FvCulled")), c.casterSamples);
                ds.StorageBuffer(static_cast<std::uint32_t>(program.BlockBinding("FvSource")), c.meshWords);
                ds.StorageBuffer(static_cast<std::uint32_t>(program.BlockBinding("FvProjected")), c.casterSamples);
                for (std::uint32_t i = 0u; i < lists; ++i) {
                    ds.Set(program.Uniform("uSample"), static_cast<int>(c.casterSlots), static_cast<int>(blocks->word),
                           static_cast<int>(c.casterSampleWord + i * sampleRoom), 0);
                    ds.CullEnable(i == 0u);
                    ds.DrawIndirect(gpu_->Handle(c.casters), (16u + i * 4u) * 4u, 1u, 16u);
                }
            }
            for (const Part &part : parts) {
                const auto &instance = scene_->instances[c.partInstances[part.part]];
                const bool opaque = opaqueAvailable && part.caster.opaque;
                const vk::Program &program = *c.casterPrograms[opaque ? 1u : 0u];
                ds.UseProgram(&program);
                ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
                ds.CullEnable(!part.caster.cullDisabled);
                ds.SetMatrix4(program.Uniform("uLightViewProjection"), glm::value_ptr(lightViewProjection), 1, false);
                ds.SetMatrix4(program.Uniform("fvCrowdRest"), glm::value_ptr(c.partRests[part.part]), 1, false);
                ds.Set(program.Uniform("fvCrowdCaster"), part.material.nativeDxtRows ? 16 : 0, part.delayed ? 1 : 0,
                       static_cast<int>(c.wheelWord), clusterDraws ? static_cast<int>(c.casterListWord) : 0);
                // (An animated part's animation.)
                const Crowd::PartAnimation animation =
                        part.part < c.animations.size() ? c.animations[part.part] : Crowd::PartAnimation{};
                ds.Set(program.Uniform("fvCrowdAnimation"), static_cast<float>(animation.kind), static_cast<float>(animation.wheel),
                       animation.follows ? 1.0f : 0.0f, 0.0f);
                ds.SetMatrix4(program.Uniform("fvCrowdParent"), glm::value_ptr(animation.parent), 1, false);
                ds.SetMatrix4(program.Uniform("fvCrowdLocal"), glm::value_ptr(animation.local), 1, false);
                ds.SetMatrix4(program.Uniform("fvCrowdInverseLocal"), glm::value_ptr(animation.inverseLocal), 1, false);
                ds.SetMatrix4(program.Uniform("fvCrowdInverseParent"), glm::value_ptr(animation.inverseParent), 1, false);
                if (const int bits = program.BlockBinding("FvCrowdBits"); bits >= 0)
                    ds.StorageBuffer(static_cast<std::uint32_t>(bits), c.bits);
                ds.Set(program.Uniform("fvCrowdShift"), shift.x, shift.y, shift.z, 0.0f);
                if (!opaque) {
                    ds.Set(program.Uniform("uAlphaCompare"), part.material.alpha.compare);
                    ds.Set(program.Uniform("uAlphaReference"), part.material.alpha.reference);
                    if (part.material.alpha.compare != 6) {
                        if (part.material.sampler)
                            ds.SetTexture(program.Uniform("uTexture"), part.material.texture, *part.material.sampler);
                        else
                            ds.SetTexture(program.Uniform("uTexture"), part.material.texture);
                    }
                }
                const int binding = program.BlockBinding("FvCrowdCasters");
                if (binding < 0) continue;
                ds.StorageBuffer(static_cast<std::uint32_t>(binding), c.casters);
                const Mesh &mesh = geometry_.meshes[instance.meshIndex];
                vk::VertexInputState vertices = mesh.shared ? geometry_.sharedVertexInputs[0] : mesh.vertexInput;
                vertices.indexBuffer = gpu_->Handle(c.drawIndices);
                vertices.indexOffset = 0u;
                vertices.indexType = VK_INDEX_TYPE_UINT32;
                ds.Vertices() = vertices;
                if (clusterDraws) {
                    // (The part's clusters' commands, each its listed casters.)
                    const CrowdMesh::Part &meshPart = c.mesh.parts[part.part];
                    ds.DrawIndexedIndirect(gpu_->Handle(c.casterRanges), (c.casterCommandWord + meshPart.firstCommand * 5u) * 4u,
                                           meshPart.commands, 20u);
                } else {
                    ds.DrawIndexedIndirect(gpu_->Handle(c.casterRanges), (range * 64u + part.part) * 5u * 4u, 1u, 20u);
                }
            }
            // (The range ends its pass, then goes to the GPU on its own.)
            gpu_->Outside();
            if (queries[0] != ~0u) {
                queries[1] = frame.SpareTimestamp();
                if (queries[1] != ~0u) {
                    frame.WriteTimestamp(queries[1], VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
                    measured.queries.push_back(queries);
                }
            }
            gpu_->Vulkan().Kick();
        }
    };
    if (depthRays) {
        // The cars' depth from the rays: written over the cascade (strict
        // LESS, as its casters), no bias of the pass's own (in the depth).
        const vk::Program &program = *c.rayDepthProgram;
        gpu_->Outside();
        ds.UseProgram(&program);
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        ds.CullEnable(false);
        ds.PolygonOffsetEnable(false);
        ds.Set(program.Uniform("uRayDepth"), viewport.x, viewport.y, viewport.width, viewport.height);
        // (The fragments' rows run against the rays': checked against frames.)
        ds.Set(program.Uniform("uRayDepthRows"), 1.0f, 0.0f, 0.0f, 0.0f);
        ds.StorageBuffer(static_cast<std::uint32_t>(program.BlockBinding("FvRayDepth")), CrowdRaysLightDepth());
        ds.Vertices().Clear();
        ds.Draw(3u);
        gpu_->Outside();
        ds.PolygonOffsetEnable(true);
        gpu_->Vulkan().Kick();
    } else {
        drawRanges(clusterDraws, false);
    }
    // (Where the light's instances had no room, the casters whole.)
    if (singleRange) drawRanges(false, true);
    if (occluded) {
        Crowd::CasterOcclusion &occlusion = c.casterOcclusion[cascade];
        // This frame's pyramid after the first casters; the second test.
        gpu_->Outside();
        occlusion.current->Build(depthTexture);
        Barrier(gpu_->Outside(), ComputeStages, ComputeAccess, ComputeStages, ComputeAccess);
        Barrier(gpu_->Outside(), DrawStages, DrawAccess, ComputeStages, ComputeAccess);
        vk::DrawState &values = *c.kernels->casterValues;
        vk::Program &late = *c.kernels->casterLate;
        CrowdValues(late, 0u, &values);
        values.Set(late.Uniform("uShift"), shift.x, shift.y, shift.z, delayed ? 1.0f : 0.0f);
        values.StorageBuffer(5u, c.casters);
        occlusionValues(late, *occlusion.current, lightViewProjection, CasterOcclusionMode() != 3);
        CrowdDispatch(late, c.carCount, 0u, true, &values);
        vk::Program &args = *c.kernels->casterArgs;
        CrowdValues(args, 0u, &values);
        std::array<std::int32_t, 64u * 4u> ranges{};
        for (const Part &part : parts) {
            ranges[part.part * 4u] = static_cast<std::int32_t>(part.range[1]);
            ranges[part.part * 4u + 1u] = static_cast<std::int32_t>(part.range[0]);
            ranges[part.part * 4u + 2u] = part.vertexOffset;
        }
        values.SetInts(args.Uniform("uParts"), ranges.data(), 4u, 64u);
        values.Set(args.Uniform("uLimits"), static_cast<int>(c.partInstances.size()), 0, 0, 0);
        values.Set(args.Uniform("uRanges"), static_cast<int>(rangeCount), static_cast<int>(rangeCars), 1, 0);
        values.StorageBuffer(5u, c.casters);
        values.StorageBuffer(7u, c.casterRanges);
        CrowdDispatch(args, rangeCount * 64u, 0u, true, &values);
        Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, DrawStages, DrawAccess);
        gpu_->SetTarget(TextureTarget(*gpu_, 0u, depthTexture));
        ds.Viewport(viewport.x, viewport.y, viewport.width, viewport.height);
        drawRanges(false, false);
        // The final pyramid, for next frame's first test.
        gpu_->Outside();
        occlusion.previous->Build(depthTexture);
        occlusion.previousClip = lightViewProjection;
        occlusion.valid = true;
        Barrier(gpu_->Outside(), ComputeStages, ComputeAccess, DrawStages, DrawAccess);
        gpu_->SetTarget(TextureTarget(*gpu_, 0u, depthTexture));
        ds.Viewport(viewport.x, viewport.y, viewport.width, viewport.height);
    }
    if (slicing.pending.size() < 32u) slicing.pending.push_back(std::move(measured));
    // (The pass's casters set their state again.)
    pass.shadowGl = {};
    // A base cascade the crowd drew in is not kept: its next frame
    // restores the whole static copy.
    if (cascade == 0u) shadow_.baseKept = false;
}

}  // namespace foreverviewer
