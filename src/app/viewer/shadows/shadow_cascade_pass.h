#pragma once

// The directional shadow cascades' pass (Renderer::RecordShadowCascades):
// the casters each cascade selects, prepares and draws, and what the pass
// shares between its steps.

#include "app/viewer/draw/material_helpers.h"
#include "app/viewer/native_cloud_visibility.h"
#include "app/viewer/passes/off_scene.h"
#include "app/viewer/renderer.h"
#include "app/viewer/shadows/shadow_cascades.h"
#include "app/viewer/shadows/shadow_caster_record.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <vector>

namespace foreverviewer {

using ShadowCaster = Renderer::ShadowCasterRecord;

// Shadow program state as last set in this pass, so draws skip setting
// the same values again.
struct ShadowDrawState {
    std::optional<bool> cullDisabled;
    std::optional<std::int32_t> alphaCompare;
    std::optional<float> alphaReference;
    std::optional<vk::TextureId> texture;
    std::optional<std::optional<vk::SamplerDesc>> sampler;
    bool opaqueProgram = false;
    bool spriteProgram = false;
};

// A caster's draw inputs computed before it draws: the matrix its
// program reads (the model, or the whole raster projection for
// retained and sprite casters) and a prepared sprite's height and
// width axes, from which the shadow programs expand its quads (see
// ShadowVertexShader).
struct PreparedShadowCaster {
    glm::mat4 matrix{1.0f};
    std::array<float, 6> spriteAxes{};
};

// A caster's alpha test and the texture and sampler it samples.
struct ShadowCasterMaterial {
    NativeAlphaState alpha;
    vk::TextureId texture = 0u;
    std::optional<vk::SamplerDesc> sampler;
    std::int32_t nativeDxtRows = false;
};

// A cascade's casters made ready to draw: each caster's slot (see
// ShadowVertexShader) and indexed indirect command, streamed with the
// prepared sprites' positions.
struct ShadowCasterSet {
    // The casters, in `owned` or in the frame's PSSM casters.
    std::vector<const ShadowCaster *> casters;
    std::vector<ShadowCaster> owned;
    std::vector<PreparedShadowCaster> prepared;
    std::vector<ShadowCasterMaterial> materials;
    // 1 for a caster whose box lies wholly outside the map's clip
    // volume: clipped whole, it draws nothing and is left out.
    std::vector<std::uint8_t> outside;
    glm::mat4 lightViewProjection{1.0f};
    vk::RingSpan slotSpan{}, commandSpan{};
    // Runs of casters drawn by one indirect draw: the first caster and
    // the run's commands (consecutive casters drawing the same
    // elements are instances of one command).
    struct Run {
        std::uint32_t firstCaster = 0u, firstCommand = 0u, commands = 0u;
    };
    std::vector<Run> runs;
};

// The casters a chunk of candidates selects, in order, and the shadow
// state the last of them sets.
struct ShadowSelection {
    std::vector<ShadowCaster> casters;
    // A PSSM cascade's: its casters among the PSSM casters built.
    std::vector<const ShadowCaster *> pssmCasters;
    // In the base cascade: a caster without a rectangle, the rectangles
    // of the casters that came and of the moving ones, and the casters
    // that stay put.
    bool baseUnbounded = false;
    std::vector<std::array<std::int32_t, 4>> baseCame;
    std::vector<std::array<std::int32_t, 4>> baseMoving;
    std::vector<std::uint32_t> baseStable;
};

// Each cascade's casters are selected and prepared first, all cascades
// before any draws; the maps are then drawn in order (see below).
struct ShadowCascadePlan {
    // The base cascade: its map starts from the static casters' copy
    // (staticCopy), which is redrawn first (staticRebuild) from
    // `staticCasters`, and restored whole or in `dirty` rectangles.
    bool clearWhole = false;
    bool staticCopy = false;
    bool staticRebuild = false;
    bool restoreWhole = false;
    std::vector<std::array<std::int32_t, 4>> dirty;
    ShadowCasterSet staticCasters;
    ShadowCasterSet casters;
};

// With the PSSM prefilter (see below), a cascade finds the sources and
// mip levels of the casters it tests only (NativeWorldPlaneSourceLookup,
// pssmKept); else each cascade's sources are made here.
// FOREVERVIEWER_SHADOW_SOURCES_CHECK=1 makes both and aborts where they
// differ.
inline int ShadowPrefilterMode() {
    static const int mode = [] {
        const char *value = std::getenv("FOREVERVIEWER_SHADOW_PREFILTER");
        if (value == nullptr) return 1;
        return std::strcmp(value, "check") == 0 ? 2 : std::atoi(value) != 0 ? 1 : 0;
    }();
    return mode;
}
// FOREVERVIEWER_SHADOW_SOURCES_CHECK=1.
inline bool CheckShadowSources() {
    static const bool check = std::getenv("FOREVERVIEWER_SHADOW_SOURCES_CHECK") != nullptr;
    return check;
}

// Whether a value already set equals `value` bit for bit.
inline bool SameShadowFloat(const std::optional<float> &known, float value) {
    return known && std::memcmp(&*known, &value, sizeof value) == 0;
}

struct ShadowCascadePass {
    vk::DrawState &ds;
    DrawProfile *profile;
    const OffSceneFrame &frame;
    // The pass's switches and state.
    std::optional<float> nativeShadowBiasUnits{};
    bool pssmSkipsOutside = false;
    const std::vector<std::uint8_t> *outsideShadowSources = nullptr;
    bool pssmHasNativeState = false;
    bool pssmUsesStaticTrees = false;
    bool disableShadowCulling = false;
    bool shadowStaticCacheEnabled = false;
    // The casters built this frame, and the base cascade's static ones.
    std::vector<ShadowCaster> shadowCasters{};
    std::vector<const ShadowCaster *> staticShadowCasters{};
    std::array<bool, NativeShadowCascadeCount> cascadeSharesPssmView{};
    std::vector<std::optional<NativeCloudVisibility::Box>> sharedBranchBoxes{};
    ShadowDrawState shadowGl{};
    std::vector<ShadowSelection> shadowSelections{};
    bool pssmCastersBuilt = false;
    std::vector<std::uint8_t> shadowBranchRejected{};
    std::array<bool, NativeShadowCascadeCount> cascadeHasSources{};
    const std::vector<std::uint8_t> *registeredSources = nullptr;
    bool lazyPssm = false;
    std::array<ShadowCascadePlan, NativeShadowCascadeCount> cascadePlans{};
};

}  // namespace foreverviewer
