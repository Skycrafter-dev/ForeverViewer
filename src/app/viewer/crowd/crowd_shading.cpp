// The crowd drawn with the ghost car's own programs (crowd.h, step 4).
//
// In each pass where the ghost car draws, every part of it is drawn once
// with a capture set (crowd_capture.h): its draws are kept, batched, with
// what their pose-dependent built-ins were made from. A compute pass then
// makes those built-ins for every listed car's part that draws clusters (a
// block each, crowd_glsl.h's ValuesKernel), in the CPU's arithmetic; each
// kept draw draws its part's visible clusters for every car that shows
// them, through a variant of its program (GameBatchCrowd) that reads its
// car's block for those registers and the kept draw's slot for the others:
// a crowd car's registers are the ghost car's at its pose.

#include "app/viewer/crowd/crowd.h"

#include "app/viewer/crowd/crowd_capture.h"
#include "app/viewer/crowd/crowd_glsl.h"
#include "app/viewer/game_batch.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "engine/core/native_float.h"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace foreverviewer {

namespace {

using namespace crowd_glsl;

// A register the car's program makes per car (crowd_glsl.h's CarKind).
enum class CarRegister : std::uint8_t {
    Clip, ModelView, World, Eye, LightDirection, Fog, Mask, OwnShadow, Clouds, LightFromMap, BallPosition,
    SpotPosition, SpotDirection, CameraRow, CameraZ, GameUnder, ProjectorAdd, Ambient, TexGen, FogHeight, Skin,
    LightCount, BallColor, SpotColor, HemiRow, HemiPlace,
};
static_assert(static_cast<unsigned>(CarRegister::Skin) == KindSkin);
static_assert(static_cast<unsigned>(CarRegister::HemiPlace) == KindHemiPlace);

struct CarUnit {
    std::uint32_t unit = 0u;
    bool pixel = false;
    CarRegister kind = CarRegister::Clip;
    std::uint32_t index = 0u;  // the row, or the light's slot
    // (A generated coordinate's generation and half transform; a skin
    // unit's words holding the index; a local light's register's slots.)
    std::uint32_t generation = 0u;
    bool half = false;
};

// Texture coordinate generations made per car (as TextureProjection makes
// them from the visual's pose; 17 from the sun's, when it lights); the
// other posed ones are not.
bool CarGeneration(std::uint8_t generation) {
    return generation == 3u || generation == 4u || generation == 7u || generation == 9u || generation == 12u ||
           generation == 17u;
}

// Texture coordinate generations whose rows the visual's pose makes
// (NativeWorldShaderConstants::TextureProjection).
bool PosedGeneration(std::uint8_t generation) {
    switch (generation) {
    case 3u: case 4u: case 7u: case 9u: case 12u: case 16u: case 17u: case 21u: case 22u: return true;
    default: return false;
    }
}

// The registers of a captured draw its program makes per car; false (and
// why) when it loads a pose-dependent built-in the crowd does not make.
bool PlanCarUnits(const CrowdCapturedDraw &draw, std::uint8_t environment, bool hemi, std::vector<CarUnit> *units,
                  float *ambientDefault, std::string *why) {
    units->clear();
    const CrowdDrawValues &values = draw.values;
    const auto &registry = NativeAuthoredBuiltinRegistry();
    for (const CrowdCapturedDraw::Load &load : draw.loads) {
        const std::uint32_t definition = load.definition, usage = load.usage;
        // An underground part's parameters the car's underground blend sets
        // (as DrawGameWorld's value provider sets the ghost car's).
        if (definition == UINT32_MAX) {
            if (environment == 2u && load.count != 0u && load.name == "ProjectorAdd")
                units->push_back({load.unit, load.stage == 1u, CarRegister::ProjectorAdd, 0u});
            if (environment == 2u && load.count != 0u && load.name == "Ambient") {
                units->push_back({load.unit, load.stage == 1u, CarRegister::Ambient, 0u});
                *ambientDefault = load.programDefault;
            }
            continue;
        }
        const auto add = [&](std::uint32_t row, CarRegister kind, std::uint32_t index) {
            if (row < load.count) units->push_back({load.unit + row, load.stage == 1u, kind, index});
        };
        const auto rows = [&](CarRegister kind) {
            for (std::uint32_t row = 0u; row < load.count; ++row) add(row, kind, row);
        };
        const auto refuse = [&] {
            *why = "the car's program loads " + std::string(registry[definition].name) +
                    ", which crowd cars do not make";
            return false;
        };
        const auto generation = [&]() -> std::uint8_t {
            return usage < draw.uvGenerations.size() ? draw.uvGenerations[usage] : 0xffu;
        };
        switch (definition) {
        case 0u: rows(CarRegister::Clip); break;
        case 4u: rows(CarRegister::ModelView); break;
        case 5u: rows(CarRegister::World); break;
        case 7u: add(0u, CarRegister::CameraRow, 0u); break;
        case 111u:
            if (!values.fogHeight) return refuse();
            add(0u, CarRegister::FogHeight, 0u);
            break;
        case 173u: add(0u, CarRegister::GameUnder, 0u); break;
        case 174u: add(0u, CarRegister::GameUnder, 1u); break;
        case 9u: add(0u, CarRegister::CameraZ, 0u); break;
        case 35u: add(0u, CarRegister::Eye, 0u); break;
        case 51u:
            if (usage == 0u && values.sun) add(0u, CarRegister::LightDirection, 0u);
            break;
        case 137u:
            if (values.fog.enabled) {
                if (values.fog.mode != 1u && values.fog.mode != 2u && values.fog.mode != 3u) return refuse();
                add(0u, CarRegister::Fog, 0u);
            }
            break;
        case 118u:
            if (usage == 0u && values.maskSize) rows(CarRegister::Mask);
            else if (usage == 0u && values.ownShadow) rows(CarRegister::OwnShadow);
            break;
        case 152u: case 153u: case 156u: case 157u:
            if (definition == 152u && usage < draw.cloudUsages.size() && draw.cloudUsages[usage]) {
                rows(CarRegister::Clouds);
                break;
            }
            // (Generation 17 without the sun: the identity, the same for every car.)
            if (generation() == 17u && !values.sun) break;
            if (CarGeneration(generation())) {
                const bool half = usage < draw.uvHalves.size() && draw.uvHalves[usage];
                for (std::uint32_t row = 0u; row < load.count; ++row)
                    units->push_back({load.unit + row, load.stage == 1u, CarRegister::TexGen, row, generation(), half});
                break;
            }
            if (PosedGeneration(generation())) {
                *why = "the car's program loads " + std::string(registry[definition].name) + " of a layer of generation " +
                        std::to_string(generation()) + ", which crowd cars do not make";
                return false;
            }
            break;
        case 191u:
            if (values.lightFromMap) rows(CarRegister::LightFromMap);
            break;
        // The car's own hemisphere (crowd_hemi.cpp), when made: its basis
        // and its block's place.
        case 168u:
            if (hemi) rows(CarRegister::HemiRow);
            break;
        case 169u:
            if (hemi) add(0u, CarRegister::HemiPlace, 0u);
            break;
        case 25u: case 28u: case 55u: case 119u: case 177u: case 179u: case 194u:
            return refuse();
        default:
            // The local lights (LocalLights), each car's own (the values
            // kernel selects them): the counts (83-85 balls, 95-97 spots),
            // per slot the colour, position and direction (86-94 balls,
            // 98-109 spots: whole, then each alone), for the program's 2,
            // 4 or 8 slots. (A draw made without lights keeps its own.)
            if (!values.localLights || definition < 83u || definition > 109u) break;
            if ((definition >= 83u && definition <= 85u) || (definition >= 95u && definition <= 97u)) {
                const bool spot = definition >= 95u;
                if (load.count != 0u)
                    units->push_back({load.unit, load.stage == 1u, CarRegister::LightCount, spot ? 1u : 0u,
                                      2u << (definition - (spot ? 95u : 83u))});
                break;
            }
            {
                const bool spot = definition >= 98u;
                const std::uint32_t first = spot ? 98u : 86u;
                const std::uint32_t group = (definition - first) / 3u;  // whole, colour, position[, direction]
                const std::uint32_t slots = 2u << ((definition - first) % 3u);
                const std::uint32_t perLight = group == 0u ? (spot ? 3u : 2u) : 1u;
                for (std::uint32_t row = 0u; row < load.count; ++row) {
                    const std::uint32_t slot = row / perLight;
                    const std::uint32_t part = group == 0u ? row % perLight + 1u : group;
                    if (slot >= slots) return refuse();
                    const CarRegister kind = part == 1u ? (spot ? CarRegister::SpotColor : CarRegister::BallColor)
                            : part == 2u ? (spot ? CarRegister::SpotPosition : CarRegister::BallPosition)
                                         : CarRegister::SpotDirection;
                    units->push_back({load.unit + row, load.stage == 1u, kind, slot, slots});
                }
            }
            break;
        }
    }
    // The units holding the skin's texture index: their template (skin 0's)
    // the constants' SkinUnit on.
    std::vector<std::uint32_t> skinUnits;
    for (const std::uint32_t word : draw.skinWords)
        if (std::find(skinUnits.begin(), skinUnits.end(), word / 4u) == skinUnits.end()) skinUnits.push_back(word / 4u);
    if (skinUnits.size() > SkinUnits) {
        *why = "the car's program samples its skin in more than " + std::to_string(SkinUnits) + " units";
        return false;
    }
    for (std::uint32_t k = 0u; k < skinUnits.size(); ++k) {
        std::uint32_t mask = 0u;
        for (const std::uint32_t word : draw.skinWords)
            if (word / 4u == skinUnits[k]) mask |= 1u << (word % 4u);
        units->push_back({skinUnits[k], true, CarRegister::Skin, k, mask});
    }
    std::sort(units->begin(), units->end(), [](const CarUnit &a, const CarUnit &b) { return a.unit < b.unit; });
    units->erase(std::unique(units->begin(), units->end(), [](const CarUnit &a, const CarUnit &b) { return a.unit == b.unit; }),
                 units->end());
    return true;
}

// The constants (the values kernel's) of a captured draw of a part.
std::array<float, ConstantUnits * 4u> DrawConstants(const CrowdDrawValues &values, const glm::mat4 &rest, float ambient,
                                                    float ambientDefault) {
    using namespace NativeFloat;
    std::array<float, ConstantUnits * 4u> c{};
    const auto at = [&](unsigned unit, unsigned component) -> float & { return c[unit * 4u + component]; };
    std::memcpy(&c[RestUnit * 4u], glm::value_ptr(rest), 64u);
    std::copy(values.view.begin(), values.view.end(), &c[ViewUnit * 4u]);
    std::copy(values.projection.begin(), values.projection.end(), &c[ProjectionUnit * 4u]);
    std::copy(values.eye.begin(), values.eye.end(), &c[EyeUnit * 4u]);
    if (values.sun) std::copy(values.sun->begin(), values.sun->end(), &c[SunUnit * 4u]);
    if (values.fog.enabled) {
        at(FogUnit, 0u) = static_cast<float>(values.fog.mode);
        if (values.fog.mode == 3u) {
            at(FogUnit, 1u) = values.fog.inverseSpan;
            at(FogUnit, 2u) = values.fog.end;
        } else {
            // (NativeWorldShaderConstants case 137: the scale, as made there.)
            const float logTwo = static_cast<float>(std::log(2.0));
            const float inverseLogTwo = static_cast<float>(Divide(1.0, logTwo));
            at(FogUnit, 1u) = static_cast<float>(Multiply(-values.fog.density, inverseLogTwo));
        }
    }
    if (values.screenProjection) {
        std::copy(values.screenProjection->begin(), values.screenProjection->end(), &c[ScreenUnit * 4u]);
        at(MaskUnit, 2u) = 1.0f;
    }
    if (values.maskSize)
        for (unsigned row = 0u; row < 2u; ++row) {
            const std::uint32_t size = (*values.maskSize)[row];
            const double unsignedSize = size <= 0x7fffffffu ? size : Add(static_cast<double>(size) - 4294967296.0, 4294967296.0);
            at(MaskUnit, row) = static_cast<float>(Add(Divide(1.0, unsignedSize), 1.0));
        }
    if (values.ownShadowCamera) std::copy(values.ownShadowCamera->begin(), values.ownShadowCamera->end(), &c[OwnShadowUnit * 4u]);
    if (values.cloudUv) std::copy(values.cloudUv->begin(), values.cloudUv->end(), &c[CloudUnit * 4u]);
    if (values.lightFromMap)
        for (unsigned row = 0u; row < 2u; ++row)
            std::copy((*values.lightFromMap)[row].begin(), (*values.lightFromMap)[row].end(), &c[(LightFromMapUnit + row) * 4u]);
    std::copy(values.cameraZ01Custom.begin(), values.cameraZ01Custom.end(), &c[CameraZUnit * 4u]);
    at(UndergroundUnit, 0u) = ambient;
    at(UndergroundUnit, 1u) = ambientDefault;
    std::copy(values.worldToClouds.begin(), values.worldToClouds.end(), &c[CloudsPoseUnit * 4u]);
    if (values.fogHeight) {
        at(FogHeightUnit, 0u) = (*values.fogHeight)[0];
        at(FogHeightUnit, 1u) = (*values.fogHeight)[1];
    }
    return c;
}

}  // namespace

// A part of the ghost car drawn once and captured, its draws kept with the
// crowd's program for each (`glass`: the glass variant's), the part's
// culling checked (cull: whether its visibility culls back faces; none:
// unchecked); false (said once) when the car cannot be drawn so.
bool Renderer::CrowdKeepPart(vk::DrawState &ds, const FrameContext &frame, std::uint32_t instanceIndex, const glm::mat4 &rest,
                             std::uint8_t environment, std::optional<bool> cull, bool glass,
                             std::vector<Crowd::PartDraw> &draws, std::uint32_t part) {
    Crowd &c = *crowd_;
    const auto &instance = scene_->instances[instanceIndex];
    CrowdCapture capture;
    capture.skinnable = materials_.usesVehicleSkin[instance.materialIndex];
    CrowdCapturing() = &capture;
    DrawInstance(instance, ds, frame);
    CrowdCapturing() = nullptr;
    if (!capture.failed && capture.draws.empty()) capture.Fail("a part of the car drew nothing");
    for (const CrowdCapturedDraw &draw : capture.draws) {
        if (draw.vertexOffset != 0) capture.Fail("a part of the car draws at a vertex offset");
        // (The visibility culls the faces the part's draws cull.)
        const bool culled = draw.state->cullEnabled && draw.state->cullFace != VK_CULL_MODE_NONE;
        if (cull && (culled != *cull || (culled && (draw.state->cullFace != VK_CULL_MODE_BACK_BIT ||
                                                    draw.state->desc.frontFace != VK_FRONT_FACE_COUNTER_CLOCKWISE))))
            capture.Fail("a part of the car culls faces other than its visibility does");
    }
    const auto refuse = [&](const std::string &why) {
        if (!c.shadingSaid)
            std::fprintf(stderr, "crowd: not drawn: %s (%s)\n", why.c_str(), scene_->materials[instance.materialIndex].sourcePath.c_str());
        c.shadingSaid = true;
        return false;
    };
    if (capture.failed) return refuse(capture.why);
    draws.clear();
    std::uint32_t offset = 0u;
    for (CrowdCapturedDraw &draw : capture.draws) {
        std::vector<CarUnit> units;
        std::string why;
        float ambientDefault = 0.0f;
        const bool hemi = c.hemi && c.hemi->ready;
        if (!PlanCarUnits(draw, environment, hemi, &units, &ambientDefault, &why)) return refuse(why);
        // (A part's draws in a pass share its block.)
        if (offset + units.size() > BlockUnits)
            return refuse("a part's programs read more than " + std::to_string(BlockUnits) + " registers per car");
        if (!c.valueStrides.Request(glass, offset + static_cast<std::uint32_t>(units.size()))) {
            std::fprintf(stderr, "crowd: frames drawn incompletely: %s pass deferred at GPU frame %llu for material stride growth\n",
                         glass ? "glass" : "opaque", static_cast<unsigned long long>(gpu_->CurrentFrame()->Number()));
            return false;
        }
        std::string signature = glass ? "glass:" : "";
        for (const CarUnit &unit : units)
            signature += std::to_string(unit.unit) + ",";
        auto &program = c.programs[{draw.program, signature}];
        if (!program) {
            GameBatchCrowd crowd;
            crowd.declarations = Declarations;
            crowd.library = glass ? GlassLoader : Loader;
            for (const CarUnit &unit : units) crowd.carUnits.push_back(unit.unit);
            std::string error;
            program = GameBatchProgram::Create(*gpu_, *draw.shaders, &error, &crowd);
            if (!program) return refuse("the car's program: " + error);
        }
        Crowd::PartDraw kept;
        kept.constants = DrawConstants(draw.values, rest, mood_.ambientColor[0], ambientDefault);
        // Each car's own light from the map, when made (crowd_light.cpp):
        // the rows in the car's frame (the values kernel poses them), the
        // texture of the cars' blocks.
        if (c.light && c.light->ready && !draw.lightFromMapWords.empty()) {
            if (const auto rows = VehicleLightFromMapLocalRows(frame))
                for (std::uint32_t row = 0u; row < 2u; ++row)
                    std::memcpy(&kept.constants[(LightFromMapUnit + row) * 4u], glm::value_ptr((*rows)[row]), 16u);
            const std::uint32_t index = CrowdLightIndex(ds);
            for (const std::uint32_t word : draw.lightFromMapWords) draw.words[word] = index;
        }
        // Each car's own hemisphere, when drawn (crowd_hemi.cpp).
        if (c.hemi && c.hemi->ready && !draw.hemiWords.empty()) {
            const std::uint32_t index = CrowdHemiIndex(ds);
            for (const std::uint32_t word : draw.hemiWords) draw.words[word] = index;
        }
        // (An animated part's: its animation and its target's transforms.)
        if (part < c.animations.size() && c.animations[part].kind != 0u) {
            const Crowd::PartAnimation &animation = c.animations[part];
            kept.constants[AnimationUnit * 4u] = static_cast<float>(animation.kind);
            kept.constants[AnimationUnit * 4u + 1u] = static_cast<float>(animation.wheel);
            kept.constants[AnimationUnit * 4u + 2u] = animation.follows ? 1.0f : 0.0f;
            std::memcpy(&kept.constants[ParentUnit * 4u], glm::value_ptr(animation.parent), 64u);
            std::memcpy(&kept.constants[LocalUnit * 4u], glm::value_ptr(animation.local), 64u);
            std::memcpy(&kept.constants[InverseLocalUnit * 4u], glm::value_ptr(animation.inverseLocal), 64u);
            std::memcpy(&kept.constants[InverseParentUnit * 4u], glm::value_ptr(animation.inverseParent), 64u);
        }
        for (const CarUnit &unit : units)
            if (unit.kind == CarRegister::Skin)
                std::memcpy(&kept.constants[(SkinUnit + unit.index) * 4u], &draw.words[unit.unit * 4u], 16u);
        for (const CarUnit &unit : units)
            kept.plan.push_back(static_cast<std::uint32_t>(unit.kind) | unit.index << 8u | unit.generation << 16u |
                                (unit.half ? 1u : 0u) << 24u);
        kept.offset = offset;
        offset += static_cast<std::uint32_t>(units.size());
        kept.program = program.get();
        kept.signature = signature;
        kept.captured = std::move(draw);
        draws.push_back(std::move(kept));
    }
    return true;
}

// The ghost car's draws in this pass (each part drawn once, captured),
// with the crowd's program for each; false (said once) when the car cannot
// be drawn so.
bool Renderer::CrowdCaptureParts(vk::DrawState &ds, const FrameContext &frame) {
    Crowd &c = *crowd_;
    CrowdLocalLightsActive(frame);
    c.captured.assign(c.partInstances.size(), {});
    for (std::size_t part = 0u; part < c.partInstances.size(); ++part)
        if (!CrowdKeepPart(ds, frame, c.partInstances[part], c.partRests[part], c.mesh.parts[part].environment,
                           c.mesh.parts[part].cullBack, false, c.captured[part], static_cast<std::uint32_t>(part)))
            return false;
    static int said = 0;
    if (std::getenv("FOREVERVIEWER_CROWD_MEMORY") != nullptr && said++ < 6) {
        std::string list;
        std::uint32_t most = 0u;
        for (const auto &draws : c.captured) {
            std::uint32_t units = 0u;
            for (const auto &draw : draws) units = std::max<std::uint32_t>(units, draw.offset + static_cast<std::uint32_t>(draw.plan.size()));
            most = std::max(most, units);
            list += std::to_string(units) + " ";
        }
        std::fprintf(stderr, "crowd: registers per part (most %u): %s\n", most, list.c_str());
    }
    return true;
}

// A pass's table (crowd_glsl.h's ValuesKernel) for parts' kept draws, the
// skins' texture indices (as this pass's draws bind them) and the local
// lights active this frame (bits) after it, and
// the draws' slots: streamed through the pass's draw state's ring.
Renderer::CrowdTable Renderer::CrowdPassTable(vk::DrawState &ds, const std::vector<std::vector<Crowd::PartDraw>> &parts) {
    Crowd &c = *crowd_;
    CrowdTable made;
    made.parts = static_cast<std::uint32_t>(parts.size());
    std::uint32_t entries = 0u, planWords = 0u;
    for (const auto &draws : parts)
        for (const Crowd::PartDraw &draw : draws) {
            ++entries;
            planWords += static_cast<std::uint32_t>(draw.plan.size());
        }
    if (entries == 0u) return made;
    const std::vector<std::uint32_t> &active = c.localLights.active;
    std::vector<std::uint32_t> table(
            made.parts * 2u + entries * 4u + entries * ConstantUnits * 4u + planWords + c.skins.size() + active.size(), 0u);
    made.activeWord = static_cast<std::uint32_t>(table.size() - active.size());
    std::copy(active.begin(), active.end(), &table[made.activeWord]);
    made.skinWord = made.activeWord - static_cast<std::uint32_t>(c.skins.size());
    for (std::size_t skin = 0u; skin < c.skins.size(); ++skin)
        table[made.skinWord + skin] = ds.BindlessIndex(c.skins[skin], nullptr, 0u);
    std::uint32_t entry = 0u, constantWord = made.parts * 2u + entries * 4u, planWord = constantWord + entries * ConstantUnits * 4u;
    std::vector<std::uint32_t> slots;
    for (std::uint32_t part = 0u; part < made.parts; ++part) {
        table[part * 2u] = static_cast<std::uint32_t>(parts[part].size());
        table[part * 2u + 1u] = entry;
        for (const Crowd::PartDraw &draw : parts[part]) {
            std::uint32_t *row = &table[made.parts * 2u + entry * 4u];
            row[0] = constantWord;
            row[1] = static_cast<std::uint32_t>(draw.plan.size());
            row[2] = planWord;
            row[3] = draw.offset;
            made.valueUnits = std::max(made.valueUnits, row[1] + row[3]);
            std::memcpy(&table[constantWord], draw.constants.data(), sizeof draw.constants);
            std::copy(draw.plan.begin(), draw.plan.end(), &table[planWord]);
            constantWord += ConstantUnits * 4u;
            planWord += static_cast<std::uint32_t>(draw.plan.size());
            ++entry;
            made.slotBases.push_back(static_cast<std::uint32_t>(slots.size() / 4u));
            slots.insert(slots.end(), draw.captured.words.begin(), draw.captured.words.end());
        }
    }
    made.words = static_cast<std::uint32_t>(table.size());
    made.slotWords = static_cast<std::uint32_t>(slots.size());
    made.table = ds.Stream(table.data(), table.size() * sizeof(std::uint32_t));
    made.slots = ds.Stream(slots.data(), slots.size() * sizeof(std::uint32_t));
    return made;
}

// The blocks' values for a pass (outside it; it resumes with the draws):
// the blocks' owners in `owners` from `ownerWord`, as many as its word
// `countWord` says (0: the work's blocks), made from register `firstUnit`
// on, `stride` registers a block.
bool Renderer::CrowdBlockValues(const CrowdTable &table, vk::BufferId owners, std::uint32_t ownerWord,
                                std::uint32_t blocks, std::uint32_t countWord, std::uint32_t firstUnit, std::uint32_t stride) {
    Crowd &c = *crowd_;
    const std::uint64_t bytes = c.values != 0u ? gpu_->Buf(c.values).buffer.Size() : 0u;
    const std::uint64_t ownerWords = owners != 0u ? gpu_->Buf(owners).buffer.Size() / 4u : 0u;
    if (owners == 0u || c.values == 0u || table.valueUnits > stride || ownerWord > ownerWords ||
        blocks > ownerWords - ownerWord || countWord >= ownerWords ||
        !crowd::ValueRangeFits(firstUnit, blocks, stride, bytes)) {
        if (!c.valuesSaid) std::fprintf(stderr,
            "crowd: frames drawn incompletely: rejected %s material writes (first %u, blocks %u, stride %u, needs %u, buffer %llu bytes)\n",
            countWord == 0u ? "opaque" : "glass", firstUnit, blocks, stride, table.valueUnits,
            static_cast<unsigned long long>(bytes));
        c.valuesSaid = true;
        return false;
    }
    vk::DrawState &values = *c.kernels->values;
    const vk::Program &program = *c.kernels->blockValues;
    values.UseProgram(&program);
    values.StorageBuffer(1u, c.work);
    values.StorageBuffer(2u, c.values);
    values.StorageBuffer(3u, table.table.buffer, table.table.offset, table.words * sizeof(std::uint32_t));
    values.StorageBuffer(4u, c.bits);
    values.StorageBuffer(7u, owners);
    values.Set(program.Uniform("uValues"), static_cast<int>(ownerWord), static_cast<int>(blocks),
               static_cast<int>(table.parts), static_cast<int>(c.undergroundWord));
    values.Set(program.Uniform("uSkins"), static_cast<int>(table.skinWord), static_cast<int>(c.skins.size()), 0, 0);
    values.Set(program.Uniform("uWheels"), static_cast<int>(c.wheelWord), 0, 0, 0);
    // (Each car's light from the map, when made: crowd_light.cpp.)
    const bool light = c.light && c.light->ready;
    values.StorageBuffer(5u, light ? c.light->words : c.work);
    if (light) {
        const Crowd::Light &l = *c.light;
        const float side = static_cast<float>(l.blocks * (l.texels + 2u));
        values.Set(program.Uniform("uLight"), 1, static_cast<int>(l.slotWord), static_cast<int>(l.blocks), 0);
        values.Set(program.Uniform("uLightBlock"), static_cast<float>(2u * l.texels), static_cast<float>(l.texels + 2u),
                   1.0f / side, static_cast<float>(l.texels));
    } else {
        values.Set(program.Uniform("uLight"), 0, 0, 1, 0);
    }
    // (Each car's local lights: crowd_local_lights.cpp.)
    const Crowd::LocalLights &local = c.localLights;
    const bool lights = local.words != 0u && local.active.size() == (local.lights.size() + 31u) / 32u;
    values.StorageBuffer(6u, lights ? local.words : c.work);
    values.Set(program.Uniform("uLocalLights"), lights ? static_cast<int>(local.lights.size()) : 0,
               static_cast<int>(local.gridWord), static_cast<int>(local.entryWord), static_cast<int>(table.activeWord));
    values.Set(program.Uniform("uLocalGrid"), static_cast<int>(local.columns), static_cast<int>(local.rows), 0, 0);
    values.Set(program.Uniform("uLocalGridFrame"), local.origin.x, local.origin.y, local.inverseCell, 0.0f);
    values.Set(program.Uniform("uLocalBox"), local.center.x, local.center.y, local.center.z, local.radius);
    values.Set(program.Uniform("uLocalHalf"), local.half.x, local.half.y, local.half.z, 0.0f);
    // (Each car's hemisphere: crowd_hemi.cpp.)
    const bool hemi = c.hemi && c.hemi->ready;
    values.StorageBuffer(0u, hemi ? c.hemi->words : c.work);
    values.Set(program.Uniform("uHemi"), hemi ? static_cast<int>(c.hemi->mapWord) : 0, static_cast<int>(HemiFirstCarWord),
               hemi ? static_cast<int>(c.hemi->columns) : 1,
               hemi ? static_cast<int>(c.hemi->room) : 0);
    values.Set(program.Uniform("uHemiAtlas"), hemi ? static_cast<float>(c.hemi->cell) : 0.0f,
               hemi ? static_cast<float>(c.hemi->width) : 1.0f, hemi ? static_cast<float>(c.hemi->height) : 1.0f, 0.0f);
    // In ranges of blocks (crowd_slices.h), each submitted on its own and
    // timed; the blocks made read back (the passes' from the work's word
    // 46, the glass's from its own words).
    const bool glass = countWord != 0u;
    const std::uint32_t stage = glass ? CrowdSliceGlass : CrowdSliceBlocks;
    CrowdSlicing &slicing = glass ? c.glassValuesSlicing : c.valuesSlicing;
    vk::Frame &frame = *gpu_->CurrentFrame();
    const auto *counts = reinterpret_cast<const std::uint32_t *>(gpu_->Buf(c.sliceCounts).buffer.Mapped());
    slicing.Measure(gpu_->Vulkan(), frame.Number(), gpu_->GetDevice().Capabilities().timestampPeriodNs,
                    counts != nullptr ? counts + stage * CrowdSliceCounts : nullptr, blocks);
    std::uint32_t each = 0u;
    const std::uint32_t ranges = slicing.Ranges(blocks, &each);
    CrowdSlicing::Pending measured;
    measured.frame = frame.Number();
    measured.cars = each;
    measured.countWord = slicing.nextCount;
    slicing.nextCount = (slicing.nextCount + 1u) % CrowdSliceCounts;
    VkCommandBuffer commands = gpu_->Outside();
    // (The last pass's draws read the blocks.)
    crowd::Barrier(commands, crowd::DrawStages, crowd::DrawAccess, crowd::ComputeStages | VK_PIPELINE_STAGE_TRANSFER_BIT,
                   crowd::ComputeAccess | VK_ACCESS_TRANSFER_READ_BIT);
    const VkBufferCopy count{(glass ? countWord : 46u) * 4u, (stage * CrowdSliceCounts + measured.countWord) * 4u, 4u};
    vkCmdCopyBuffer(commands, gpu_->Handle(glass ? owners : c.work), gpu_->Handle(c.sliceCounts), 1u, &count);
    for (std::uint32_t range = 0u; range < ranges; ++range) {
        const std::uint32_t first = range * each;
        if (first >= blocks) break;
        const std::uint32_t threads = range + 1u == ranges ? blocks - first : std::min(each, blocks - first);
        commands = gpu_->Outside();
        std::array<std::uint32_t, 2> queries{frame.SpareTimestamp(), ~0u};
        if (queries[0] != ~0u) frame.WriteTimestamp(queries[0], VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
        values.Set(program.Uniform("uBlocks"), static_cast<int>(countWord), static_cast<int>(firstUnit),
                   static_cast<int>(first), static_cast<int>(stride));
        const std::uint32_t groups = std::max(1u, (threads + 63u) / 64u);
        const std::uint32_t groupsX = std::min<std::uint32_t>(groups, 65535u);
        gpu_->Dispatch(program, values, {}, groupsX, (groups + groupsX - 1u) / groupsX);
        crowd::Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                       crowd::DrawStages | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, crowd::DrawAccess);
        if (queries[0] != ~0u) {
            queries[1] = frame.SpareTimestamp();
            if (queries[1] != ~0u) {
                frame.WriteTimestamp(queries[1], VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
                measured.queries.push_back(queries);
            }
        }
        CrowdSubmit();
    }
    if (slicing.pending.size() < 32u) slicing.pending.push_back(std::move(measured));
    return true;
}

// The visible clusters drawn: the cars' blocks made for this pass's draws,
// then per part and draw one indirect draw of the part's clusters, each
// cluster's cars its instances.
void Renderer::CrowdShade(vk::DrawState &ds) {
    Crowd &c = *crowd_;
    const CrowdTable table = CrowdPassTable(ds, c.captured);
    if (table.words == 0u) return;
    if (!CrowdBlockValues(table, c.shade, c.ownerWord, c.blockLimit, 0u, 0u, c.valueStrides.active.opaque)) return;
    const std::vector<std::uint32_t> &slotBases = table.slotBases;
    const vk::RingSpan &slotSpan = table.slots;
    std::size_t index = 0u;
    for (std::size_t part = 0u; part < c.captured.size(); ++part) {
        const CrowdMesh::Part &meshPart = c.mesh.parts[part];
        for (const Crowd::PartDraw &draw : c.captured[part]) {
            const std::uint32_t slotBase = slotBases[index++];
            if (meshPart.commands == 0u) continue;
            const GameBatchProgram &program = *draw.program;
            ds.Restore(*draw.captured.state);
            ds.UseProgram(program.Program());
            vk::VertexInputState &vertices = ds.Vertices();
            vertices.Clear();
            vertices.indexBuffer = gpu_->Handle(c.drawIndices);
            vertices.indexOffset = 0u;
            vertices.indexType = VK_INDEX_TYPE_UINT32;
            ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
            if (program.DsySign().Valid()) {
                const float sign = ds.IsTopOrigin() ? 1.0f : -1.0f;
                ds.SetFloats(program.DsySign(), &sign, 1u, 1);
            }
            if (program.TableBinding() >= 0)
                ds.StorageBuffer(static_cast<std::uint32_t>(program.TableBinding()), program.Table(), 0u, program.TableBytes());
            ds.StorageBuffer(static_cast<std::uint32_t>(program.SlotBinding()), slotSpan.buffer, slotSpan.offset,
                             table.slotWords * sizeof(std::uint32_t));
            if (program.CrowdWorkBinding() >= 0)
                ds.StorageBuffer(static_cast<std::uint32_t>(program.CrowdWorkBinding()), c.work);
            ds.StorageBuffer(static_cast<std::uint32_t>(program.CrowdListsBinding()), c.shade);
            ds.StorageBuffer(static_cast<std::uint32_t>(program.CrowdValuesBinding()), c.values);
            // (w: the part's first register, a block's registers above.)
            ds.Set(program.CrowdPart(), static_cast<int>(slotBase), static_cast<int>(c.listWord), static_cast<int>(part),
                   static_cast<int>(draw.offset | c.valueStrides.active.opaque << 16u));
            ds.DrawIndexedIndirect(gpu_->Handle(c.shade), (3ull * c.mesh.clusterCount + meshPart.firstCommand * 5ull) * 4u,
                                   meshPart.commands, 20u);
        }
    }
    CrowdSubmit();
}

}  // namespace foreverviewer
