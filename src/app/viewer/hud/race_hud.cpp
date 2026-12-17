#include "app/viewer/draw/glsl_program.h"
#include "app/viewer/frame/frame_clock.h"
#include "app/viewer/hud_layout.h"
#include "app/viewer/hud_speed_distance.h"
#include "app/viewer/hud_stunt.h"
#include "app/viewer/hud_timer.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer.h"
#include "format/archive/archive_class_ids.h"
#include "hud_frag.h"
#include "hud_vert.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <utility>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

namespace {

using u32 = std::uint32_t;

struct HudVertex {
    float position[2];
    float uv[2];
};

constexpr bool RaceHudCheckpointSplitRemainsVisible(
        std::uint64_t checkpointTimeMs, std::uint64_t currentTimeMs) {
    return currentTimeMs >= checkpointTimeMs &&
            currentTimeMs - checkpointTimeMs <= 2000u;
}

constexpr float StyledHudQuadExtent(float halfExtent) {
    return 2.0f * (halfExtent + 0.005f);
}

// CPlugFontBitmap's six-entry table is these three normal width modes and
// the same entries multiplied by 1.3 when style bit 1 ($o) is active.
constexpr float RaceHudNarrowMetricScale = 0.6499999761581421f;
constexpr float RaceHudWideMetricScale = 1.6499999761581421f;
constexpr float RaceHudBoldMetricScale = 1.2999999523162842f;

static_assert(StyledHudQuadExtent(0.203125f) == 0.41625f);
static_assert(StyledHudQuadExtent(0.125f) == 0.26f);
static_assert(StyledHudQuadExtent(0.15625f) == 0.3225f);
static_assert(StyledHudQuadExtent(0.0625f) == 0.135f);
static_assert(StyledHudQuadExtent(0.0546875f) == 0.119375f);
// Native captures at 1280x960 and 1920x1080 prove AdaptFrameToRatio keeps
// these plate widths at a constant fraction of the viewport. The authored
// vertical scale remains height-based.
static_assert(RaceHudAdaptedWidth(0.41625f, 1280, 960) > 266.399f &&
              RaceHudAdaptedWidth(0.41625f, 1280, 960) < 266.401f);
static_assert(RaceHudAdaptedWidth(0.41625f, 1920, 1080) > 399.599f &&
              RaceHudAdaptedWidth(0.41625f, 1920, 1080) < 399.601f);
static_assert(RaceHudAdaptedWidth(0.3225f, 1280, 960) > 206.399f &&
              RaceHudAdaptedWidth(0.3225f, 1280, 960) < 206.401f);
static_assert(RaceHudAdaptedWidth(0.3225f, 1920, 1080) > 309.599f &&
              RaceHudAdaptedWidth(0.3225f, 1920, 1080) < 309.601f);
// The same captures establish that AdaptFrameToRatio never scales plate Y.
// Timer, speed, and challenge remain 166.4, 86.4, and 76.4 pixels tall at
// 1280x960, then follow only the framebuffer height at other resolutions.
static_assert(RaceHudAuthoredHeight(0.26f, 960) > 166.399f &&
              RaceHudAuthoredHeight(0.26f, 960) < 166.401f);
static_assert(RaceHudAuthoredHeight(0.135f, 960) > 86.399f &&
              RaceHudAuthoredHeight(0.135f, 960) < 86.401f);
static_assert(RaceHudAuthoredHeight(0.119375f, 960) > 76.399f &&
              RaceHudAuthoredHeight(0.119375f, 960) < 76.401f);
static_assert(RaceHudAuthoredHeight(0.26f, 1080) > 187.199f &&
              RaceHudAuthoredHeight(0.26f, 1080) < 187.201f);
static_assert(RaceHudAuthoredHeight(0.135f, 1080) > 97.199f &&
              RaceHudAuthoredHeight(0.135f, 1080) < 97.201f);
static_assert(RaceHudAuthoredHeight(0.119375f, 1080) > 85.949f &&
              RaceHudAuthoredHeight(0.119375f, 1080) < 85.951f);
// RenderDoc post-VS coordinates prove the complete native raster rectangles,
// not just their dimensions. At 1280x960 the timer is centered on/below the
// bottom edge, speed is centered at (63/64 W, 23/24 H), and challenge info is
// centered at (59/64 W, 3/64 H). AdaptFrameToRatio preserves those viewport
// fractions at 1920x1080.
constexpr RaceHudRasterRect TimerPlate1280 = RaceHudPlateRasterRect(
        0.41625f, 0.26f, RaceHudInterfaceUnit(960),
        RaceHudInterfaceHalfWidth(1280, 960), 640.0f, 960.0f);
static_assert(TimerPlate1280.left > 507.299f &&
              TimerPlate1280.left < 507.301f &&
              TimerPlate1280.top > 877.299f &&
              TimerPlate1280.top < 877.301f);
constexpr RaceHudRasterRect SpeedPlate1280 = RaceHudPlateRasterRect(
        0.3225f, 0.135f, RaceHudInterfaceUnit(960),
        RaceHudInterfaceHalfWidth(1280, 960), 1260.0f, 920.0f);
static_assert(SpeedPlate1280.left > 1157.299f &&
              SpeedPlate1280.left < 1157.301f &&
              SpeedPlate1280.top > 877.299f &&
              SpeedPlate1280.top < 877.301f);
constexpr RaceHudRasterRect ChallengePlate1280 = RaceHudPlateRasterRect(
        0.3225f, 0.119375f, RaceHudInterfaceUnit(960),
        RaceHudInterfaceHalfWidth(1280, 960), 1180.0f, 45.0f);
static_assert(ChallengePlate1280.left > 1077.299f &&
              ChallengePlate1280.left < 1077.301f &&
              ChallengePlate1280.top > 7.299f &&
              ChallengePlate1280.top < 7.301f);
constexpr RaceHudRasterRect TimerPlate1920 = RaceHudPlateRasterRect(
        0.41625f, 0.26f, RaceHudInterfaceUnit(1080),
        RaceHudInterfaceHalfWidth(1920, 1080), 960.0f, 1080.0f);
static_assert(TimerPlate1920.left > 760.699f &&
              TimerPlate1920.left < 760.701f &&
              TimerPlate1920.top > 986.899f &&
              TimerPlate1920.top < 986.901f);
constexpr RaceHudRasterRect SpeedPlate1920 = RaceHudPlateRasterRect(
        0.3225f, 0.135f, RaceHudInterfaceUnit(1080),
        RaceHudInterfaceHalfWidth(1920, 1080), 1890.0f, 1035.0f);
static_assert(SpeedPlate1920.left > 1735.699f &&
              SpeedPlate1920.left < 1735.701f &&
              SpeedPlate1920.top > 986.899f &&
              SpeedPlate1920.top < 986.901f);
constexpr RaceHudRasterRect ChallengePlate1920 = RaceHudPlateRasterRect(
        0.3225f, 0.119375f, RaceHudInterfaceUnit(1080),
        RaceHudInterfaceHalfWidth(1920, 1080), 1770.0f, 50.625f);
static_assert(ChallengePlate1920.left > 1615.699f &&
              ChallengePlate1920.left < 1615.701f &&
              ChallengePlate1920.top > 8.149f &&
              ChallengePlate1920.top < 8.151f);
// A native fullscreen 2560x1080 capture proves the same adaptation extends
// beyond 16:9: the timer remains centered on the bottom edge, while speed and
// challenge retain their 63/64 and 59/64 right-side anchors respectively.
constexpr RaceHudRasterRect TimerPlate2560 = RaceHudPlateRasterRect(
        0.41625f, 0.26f, RaceHudInterfaceUnit(1080),
        RaceHudInterfaceHalfWidth(2560, 1080), 1280.0f, 1080.0f);
static_assert(TimerPlate2560.left > 1014.099f &&
              TimerPlate2560.left < 1014.101f &&
              TimerPlate2560.top > 986.899f &&
              TimerPlate2560.top < 986.901f);
constexpr RaceHudRasterRect SpeedPlate2560 = RaceHudPlateRasterRect(
        0.3225f, 0.135f, RaceHudInterfaceUnit(1080),
        RaceHudInterfaceHalfWidth(2560, 1080), 2520.0f, 1035.0f);
static_assert(SpeedPlate2560.left > 2314.099f &&
              SpeedPlate2560.left < 2314.101f &&
              SpeedPlate2560.top > 986.899f &&
              SpeedPlate2560.top < 986.901f);
constexpr RaceHudRasterRect ChallengePlate2560 = RaceHudPlateRasterRect(
        0.3225f, 0.119375f, RaceHudInterfaceUnit(1080),
        RaceHudInterfaceHalfWidth(2560, 1080), 2360.0f, 50.625f);
static_assert(ChallengePlate2560.left > 2154.099f &&
              ChallengePlate2560.left < 2154.101f &&
              ChallengePlate2560.top > 8.149f &&
              ChallengePlate2560.top < 8.151f);

static_assert(NativeStadiumStartLightPhase(-2601) == 0.0f);
static_assert(NativeStadiumStartLightPhase(-2600) == 0.0f);
static_assert(NativeStadiumStartLightPhase(-2591) == 0.0f);
static_assert(NativeStadiumStartLightPhase(-2590) == 1.0f);
static_assert(NativeStadiumStartLightPhase(-801) == 1.0f);
static_assert(NativeStadiumStartLightPhase(-800) == 0.5f);
static_assert(NativeStadiumStartLightPhase(-1) == 0.5f);
static_assert(NativeStadiumStartLightPhase(0) == 0.5f);
static_assert(NativeStadiumStartLightPhase(1) == 0.5f);
static_assert(NativeStadiumStartLightPhase(9) == 0.5f);
static_assert(NativeStadiumStartLightPhase(10) == 0.0f);
static_assert(NativeLocalRaceCountdownIndex(-2600) == -1);
static_assert(NativeLocalRaceCountdownIndex(-2598) == 0);
static_assert(NativeLocalRaceCountdownIndex(-1733) == 0);
static_assert(NativeLocalRaceCountdownIndex(-1732) == 1);
static_assert(NativeLocalRaceCountdownIndex(-867) == 1);
static_assert(NativeLocalRaceCountdownIndex(-866) == 2);
static_assert(NativeLocalRaceCountdownIndex(0) == 3);
static_assert(NativeLocalRaceCountdownIndex(500) == -1);
static_assert(RaceHudCheckpointSplitRemainsVisible(5000u, 5000u));
static_assert(RaceHudCheckpointSplitRemainsVisible(5000u, 6999u));
static_assert(RaceHudCheckpointSplitRemainsVisible(5000u, 7000u));
static_assert(!RaceHudCheckpointSplitRemainsVisible(5000u, 7001u));

std::vector<u32> Utf8CodePoints(const std::string &text) {
    std::vector<u32> result;
    result.reserve(text.size());
    for (std::size_t offset = 0u; offset < text.size();) {
        const unsigned char lead =
                static_cast<unsigned char>(text[offset++]);
        if (lead < 0x80u) {
            result.push_back(lead);
            continue;
        }
        u32 value = 0xfffdu;
        u32 continuationCount = 0u;
        if ((lead & 0xe0u) == 0xc0u) {
            value = lead & 0x1fu;
            continuationCount = 1u;
        } else if ((lead & 0xf0u) == 0xe0u) {
            value = lead & 0x0fu;
            continuationCount = 2u;
        } else if ((lead & 0xf8u) == 0xf0u) {
            value = lead & 0x07u;
            continuationCount = 3u;
        }
        bool valid = continuationCount != 0u &&
                offset + continuationCount <= text.size();
        for (u32 index = 0u; valid && index < continuationCount; ++index) {
            const unsigned char next =
                    static_cast<unsigned char>(text[offset + index]);
            valid = (next & 0xc0u) == 0x80u;
            value = (value << 6u) | (next & 0x3fu);
        }
        if (valid) offset += continuationCount;
        result.push_back(valid ? value : 0xfffdu);
    }
    return result;
}

}  // namespace

bool Renderer::BuildHudProgram(std::string *error) {
    hudProgram_.program = BuildGlslProgram(*gpu_, HudVertexShader, HudFragmentShader, "hud", error);
    if (!hudProgram_.program) return false;
    hudProgram_.textureSlot = hudProgram_.program->Uniform("uTexture");
    hudProgram_.hasTextureSlot = hudProgram_.program->Uniform("uHasTexture");
    hudProgram_.fontSupersampleSlot = hudProgram_.program->Uniform("uFontSupersample");
    hudProgram_.colorSlot = hudProgram_.program->Uniform("uColor");
    hudProgram_.sizeSlot = hudProgram_.program->Uniform("uSize");
    hudProgram_.radiusSlot = hudProgram_.program->Uniform("uRadius");
    // HUD quads stream from the frame ring (see DrawHudQuad).
    hud_.vertexInput.Clear();
    hud_.vertexInput.Binding(0u, VK_NULL_HANDLE, 0u, sizeof(HudVertex));
    hud_.vertexInput.Attribute(0u, 0u, VK_FORMAT_R32G32_SFLOAT, 0u);
    hud_.vertexInput.Attribute(1u, 0u, VK_FORMAT_R32G32_SFLOAT, 2u * sizeof(float));
    return true;
}

Renderer::RaceHudState Renderer::SaveRaceHudState() const {
    return {clock_.observedFinish, clock_.observedRespawnCount, hud_.distance,
            hud_.inputSpeed, hud_.displayedDistanceSpeedTime,
            hud_.displayedSpeed, hud_.checkpointValueLatchMs, hud_.split};
}

void Renderer::RestoreRaceHudState(const RaceHudState &state) {
    clock_.observedFinish = state.observedFinish;
    clock_.observedRespawnCount = state.observedRespawnCount;
    hud_.distance = state.distance;
    hud_.inputSpeed = state.inputSpeed;
    hud_.displayedDistanceSpeedTime = state.displayedDistanceSpeedTime;
    hud_.displayedSpeed = state.displayedSpeed;
    hud_.checkpointValueLatchMs = state.checkpointValueLatchMs;
    hud_.split = state.split;
}

void Renderer::ObserveRaceHudPresentation(
        std::int32_t racePresentationTimeMs,
        std::int64_t interfaceTimeMs) {
    if (racePresentationTimeMs < 0) {
        if (!vehicle_.prestartFlareFirstInterfaceTimeMs.has_value() ||
            (vehicle_.prestartFlareLastInterfaceTimeMs.has_value() &&
             interfaceTimeMs < *vehicle_.prestartFlareLastInterfaceTimeMs)) {
            vehicle_.prestartFlareFirstInterfaceTimeMs = interfaceTimeMs;
        }
        vehicle_.prestartFlareLastInterfaceTimeMs = interfaceTimeMs;
        vehicle_.prestartFlareHistoryPending = true;
    }
    ObserveRaceCountdownPresentation(racePresentationTimeMs, interfaceTimeMs);
}

void Renderer::ObserveRaceCountdownPresentation(
        std::int32_t raceAdapterTimeMs, std::int64_t interfaceTimeMs) {
    hud_.countdownCueState.Observe(raceAdapterTimeMs, interfaceTimeMs);
    hud_.countdownHistoryObserved = true;
}

void Renderer::SetStuntsTimeLimitMs(std::uint32_t timeLimitMs) {
    clock_.stuntsTimeLimitMs = timeLimitMs;
}

void Renderer::SetRaceComparison(std::optional<RaceHudComparison> comparison) {
    hud_.comparison = std::move(comparison);
}

void Renderer::DrawHudQuad(
        float x, float y, float width, float height,
        float u0, float v0, float u1, float v1,
        const float *color, std::uint32_t texture, float radius,
        int framebufferWidth, int framebufferHeight, float topShear) {
    const float left = 2.0f * x / framebufferWidth - 1.0f;
    const float topLeft = 2.0f * (x + topShear) / framebufferWidth - 1.0f;
    const float right = 2.0f * (x + width) / framebufferWidth - 1.0f;
    const float topRight = 2.0f * (x + width + topShear) /
            framebufferWidth - 1.0f;
    const float top = 1.0f - 2.0f * y / framebufferHeight;
    const float bottom = 1.0f - 2.0f * (y + height) / framebufferHeight;
    const std::array<HudVertex, 6> vertices{{
            {{topLeft, top}, {u0, v0}},
            {{left, bottom}, {u0, v1}},
            {{right, bottom}, {u1, v1}},
            {{topLeft, top}, {u0, v0}},
            {{right, bottom}, {u1, v1}},
            {{topRight, top}, {u1, v0}},
    }};
    vk::DrawState &ds = MainState();
    const vk::RingSpan stream = ds.Stream(vertices.data(), sizeof(vertices));
    ds.Vertices() = hud_.vertexInput;
    ds.Vertices().Binding(0u, stream.buffer, stream.offset, sizeof(HudVertex));
    ds.SetFloats(hudProgram_.colorSlot, color, 4u, 1);
    ds.Set(hudProgram_.sizeSlot, width, height);
    ds.Set(hudProgram_.radiusSlot, radius);
    ds.Set(hudProgram_.hasTextureSlot, texture != 0u ? true : false);
    const bool supersampleFont = texture == sceneTextures_.ledFontTexture ||
            std::find(sceneTextures_.unitedFontTextures.begin(), sceneTextures_.unitedFontTextures.end(),
                      texture) != sceneTextures_.unitedFontTextures.end();
    ds.Set(hudProgram_.fontSupersampleSlot, supersampleFont);
    ds.SetTexture(hudProgram_.textureSlot, texture);
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    ds.Draw(6u);
}

void Renderer::DrawHudText(
        const std::string &text, float x, float y, float height,
        const float *color, int framebufferWidth, int framebufferHeight,
        const char *styleId, float horizontalScale,
        const StaticSolidArchiveControlNode *styleOverride, bool bold,
        float widthScale, bool italic, bool shadowToggle,
        float advanceScale,
        std::optional<std::uint32_t> verticalAlignment,
        const float *shadowBasisColor) {
    const StaticSolidArchiveControlNode *style = styleOverride != nullptr
            ? styleOverride : raceHudControlModel_.FindById(styleId);
    // Inline race-entry styles reference node 6, the Led.Font descriptor.
    // Named stylesheet text normally inherits United.Font; the player-card
    // score is the one named style that also selects Led.Font explicitly.
    const bool useLedFont =
            (styleOverride != nullptr && styleOverride->styleFont.IsValid() &&
             styleOverride->styleFont.Index() == 6u) ||
            (styleOverride == nullptr && styleId != nullptr &&
             std::strcmp(styleId, "TextPlayerCardScore") == 0);
    if (useLedFont && styleOverride != nullptr) {
        // The DX9 control renderer places inline entry text on D3D9's pixel
        // center. Keep this physical-pixel correction out of named styles,
        // whose parent control path already supplies its own alignment.
        x += RaceHudBitmapTextRasterOffset;
        y += RaceHudBitmapTextRasterOffset;
    } else if (!useLedFont) {
        x += RaceHudBitmapTextRasterOffset;
        y += RaceHudBitmapTextRasterOffset;
    }
    const StaticSolidArchiveControlNode *font = nullptr;
    for (const StaticSolidArchiveControlNode &candidate :
         raceHudControlModel_.Nodes()) {
        if (candidate.classId == TMNF_CLASS_CPlugFontBitmap &&
            candidate.hasFontMetrics &&
            ((candidate.fontGlyphs.size() < 1000u) == useLedFont)) {
            font = &candidate;
            break;
        }
    }
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr,
                     "HUD font request text=%s style=%d settings=%d font=%d base=%u glyphs=%zu\n",
                     text.c_str(), style != nullptr,
                     style != nullptr && style->hasStyleTextSettings,
                     font != nullptr, font != nullptr ? font->fontBase : 0u,
                     font != nullptr ? font->fontGlyphs.size() : 0u);
    }
    if (style != nullptr && style->hasStyleTextSettings && font != nullptr &&
        font->fontBase != 0u) {
        const float verticalMetricScale = style->styleTextScale[0] *
                raceHudMasterTextScale_[0] *
                height / static_cast<float>(font->fontBase);
        // TextPlayerCardScore names Led.Font explicitly. Unlike inherited
        // United text it does not receive MasterStyle's 0.8 horizontal
        // correction; CPlugFontBitmap::CreateVisual uses the LED style's
        // authored aspect directly.
        const float horizontalMetricScale = verticalMetricScale *
                style->styleTextScale[1] *
                (useLedFont ? 1.0f : raceHudMasterTextScale_[1]) *
                horizontalScale * widthScale *
                (bold ? RaceHudBoldMetricScale : 1.0f);
        const float shadowOffset = RaceHudTextShadowOffset(
                style->styleTextScale[0] * raceHudMasterTextScale_[0],
                height);
        const float horizontalShadowOffset =
                shadowOffset * horizontalScale;
        // CPlugFontBitmap::CreateVisual gives bold precedence over shadow:
        // style bit 1 allocates three face quads, while bit 2 only allocates
        // the second shadow quad when bold is clear.
        const bool styleHasShadow =
                style->styleTextCharacters[0].find("$s") !=
                        std::string::npos;
        const bool hasShadow = !bold &&
                (styleHasShadow != shadowToggle);
        // CPlugFontBitmap::CreateVisual chooses a contrasting shadow: black
        // for any light text color, white when all three components are
        // below 0.5. Player-card scores therefore use a white shadow around
        // their black LED glyphs. It reads the label's own color, not the
        // $RGB codes in its text: a dark-coded name keeps a black shadow.
        const float *basis = shadowBasisColor != nullptr ? shadowBasisColor : color;
        const float shadowValue = basis[0] >= 0.5f || basis[1] >= 0.5f ||
                basis[2] >= 0.5f ? 0.0f : 1.0f;
        const float shadowColor[4]{shadowValue, shadowValue, shadowValue,
                                   color[3]};
        std::int16_t textBottom =
                std::numeric_limits<std::int16_t>::max();
        std::int16_t textTop =
                std::numeric_limits<std::int16_t>::min();
        for (u32 character : Utf8CodePoints(text)) {
            for (const StaticSolidArchiveFontGlyph &glyph :
                 font->fontGlyphs) {
                if (glyph.character != character) continue;
                textBottom = std::min(textBottom, glyph.metrics[3]);
                textTop = std::max(textTop, glyph.metrics[4]);
                break;
            }
        }
        if (verticalAlignment.has_value()) {
            // CControlEntry serializes its own text alignment. Native aligns
            // the face visual first and creates the offset shadow quad
            // afterwards; including the shadow in the centered bounds raises
            // the visible face by half the shadow displacement.
            const float faceOffset = RaceHudTextVerticalMetricOffset(
                    *verticalAlignment,
                    static_cast<float>(font->fontAscent),
                    static_cast<float>(textBottom),
                    static_cast<float>(textTop), verticalMetricScale,
                    font->hasFontAlignmentRect &&
                            font->fontAlignmentRect[2] >=
                                    font->fontAlignmentRect[0] &&
                            font->fontAlignmentRect[3] >=
                                    font->fontAlignmentRect[1],
                    font->fontAlignmentRect[1],
                    font->fontAlignmentRect[3],
                    style->styleTextScale[0] *
                            raceHudMasterTextScale_[0] * height);
            y += RaceHudShadowedVerticalAlignmentOffset(
                    *verticalAlignment, faceOffset, hasShadow, shadowOffset);
        } else if (font->hasFontAlignmentRect &&
                   font->fontAlignmentRect[2] >=
                           font->fontAlignmentRect[0] &&
                   font->fontAlignmentRect[3] >=
                           font->fontAlignmentRect[1]) {
            // Named stylesheet text follows its existing centered-text path.
            y += 0.5f * (font->fontAlignmentRect[1] +
                         font->fontAlignmentRect[3]) *
                    style->styleTextScale[0] *
                    raceHudMasterTextScale_[0] * height;
        } else if (textBottom <= textTop) {
            y += 0.5f * (textTop + textBottom) * verticalMetricScale -
                    (hasShadow ? 0.5f * shadowOffset : 0.0f);
        }
        std::optional<u32> previousGlyph;
        for (u32 character : Utf8CodePoints(text)) {
            const StaticSolidArchiveFontGlyph *glyph = nullptr;
            u32 glyphIndex = 0u;
            for (u32 index = 0u; index < font->fontGlyphs.size(); ++index) {
                if (font->fontGlyphs[index].character == character) {
                    glyph = &font->fontGlyphs[index];
                    glyphIndex = index;
                    break;
                }
            }
            if (glyph == nullptr) continue;
            if (previousGlyph) {
                const u32 pair = (*previousGlyph << 16u) | glyphIndex;
                for (const StaticSolidArchiveFontKerning &entry :
                     font->fontKerning) {
                    if (entry.pair == pair) {
                        x += entry.adjustment * horizontalMetricScale *
                                advanceScale;
                        break;
                    }
                }
            }
            const float glyphLeft = glyph->metrics[1] * horizontalMetricScale;
            const float glyphRight = glyph->metrics[2] * horizontalMetricScale;
            const float glyphBottom = glyph->metrics[3] * verticalMetricScale;
            const float glyphTop = glyph->metrics[4] * verticalMetricScale;
            if (character != ' ' && glyphRight > glyphLeft &&
                glyphTop > glyphBottom) {
                if (RenderDiagnostics::Get().diagnostics) {
                    std::fprintf(stderr,
                                 "HUD font draw char=%u x=%g y=%g w=%g h=%g uv=%g,%g,%g,%g\n",
                                 character, x + glyphLeft, y - glyphTop,
                                 glyphRight - glyphLeft,
                                 glyphTop - glyphBottom,
                                 glyph->textureRect[0],
                                 1.0f - glyph->textureRect[1],
                                 glyph->textureRect[2],
                                 1.0f - glyph->textureRect[3]);
                }
                const std::uint32_t glyphTexture = useLedFont
                        ? sceneTextures_.ledFontTexture
                        : (glyph->page < sceneTextures_.unitedFontTextures.size()
                                ? sceneTextures_.unitedFontTextures[glyph->page]
                                : 0u);
                const float fontHeight = style->styleTextScale[0] *
                        raceHudMasterTextScale_[0] * height;
                // Style bit 0 moves both top vertices by 0.2 font units.
                // The parent control's X adaptation applies afterwards.
                const float italicShear = italic
                        ? 0.2000000029802322f * fontHeight * horizontalScale
                        : 0.0f;
                if (bold) {
                    // Native style bit 1 expands every glyph face by 7.5%
                    // around its horizontal center, then emits an equilateral
                    // three-sample outline. These constants and ordering are
                    // from CPlugFontBitmap::CreateVisual at 0x008cf140.
                    constexpr float BoldWidthScale = 1.075000047683716f;
                    constexpr float BoldSideOffset =
                            0.01515544435873817f;
                    constexpr float BoldTopOffset =
                            0.01750000007450581f;
                    constexpr float BoldBottomOffset =
                            0.008750000037252903f;
                    const float fontAspect = style->styleTextScale[1] *
                            raceHudMasterTextScale_[1] * horizontalScale;
                    const float expandedWidth =
                            (glyphRight - glyphLeft) * BoldWidthScale;
                    // CreateVisual computes the expansion center from the
                    // sheared top-left and unsheared bottom-right corners.
                    const float expandedLeft = x + glyphLeft -
                            0.5f * (BoldWidthScale - 1.0f) *
                                    (glyphRight - glyphLeft) +
                            0.5f * (1.0f - BoldWidthScale) * italicShear;
                    const float top = y - glyphTop;
                    const std::array<std::array<float, 2>, 3> offsets{{
                            {{0.0f, -BoldTopOffset * fontHeight}},
                            {{-BoldSideOffset * fontHeight * fontAspect,
                              BoldBottomOffset * fontHeight}},
                            {{BoldSideOffset * fontHeight * fontAspect,
                              BoldBottomOffset * fontHeight}},
                    }};
                    for (const std::array<float, 2> &offset : offsets) {
                        DrawHudQuad(expandedLeft + offset[0],
                                    top + offset[1], expandedWidth,
                                    glyphTop - glyphBottom,
                                    glyph->textureRect[0],
                                    1.0f - glyph->textureRect[1],
                                    glyph->textureRect[2],
                                    1.0f - glyph->textureRect[3], color,
                                    glyphTexture, 0.0f,
                                    framebufferWidth, framebufferHeight,
                                    BoldWidthScale * italicShear);
                    }
                } else if (hasShadow) {
                    DrawHudQuad(x + glyphLeft + horizontalShadowOffset,
                                y - glyphTop + shadowOffset,
                                glyphRight - glyphLeft,
                                glyphTop - glyphBottom,
                                glyph->textureRect[0],
                                1.0f - glyph->textureRect[1],
                                glyph->textureRect[2],
                                1.0f - glyph->textureRect[3],
                                shadowColor,
                                glyphTexture,
                                0.0f,
                                framebufferWidth, framebufferHeight,
                                italicShear);
                }
                if (!bold) {
                    DrawHudQuad(x + glyphLeft, y - glyphTop,
                                glyphRight - glyphLeft,
                                glyphTop - glyphBottom,
                                glyph->textureRect[0],
                                1.0f - glyph->textureRect[1],
                                glyph->textureRect[2],
                                1.0f - glyph->textureRect[3], color,
                                glyphTexture, 0.0f,
                                framebufferWidth, framebufferHeight,
                                italicShear);
                }
            }
            x += glyph->metrics[0] * horizontalMetricScale * advanceScale;
            previousGlyph = glyphIndex;
        }
        return;
    }
}

float Renderer::MeasureHudText(
        const std::string &text, float interfaceUnit,
        const char *styleId, float horizontalScale,
        const StaticSolidArchiveControlNode *styleOverride, bool bold,
        float widthScale, const std::string *precedingText,
        float advanceScale) const {
    const StaticSolidArchiveControlNode *style = styleOverride != nullptr
            ? styleOverride : raceHudControlModel_.FindById(styleId);
    const bool useLedFont =
            styleOverride != nullptr && styleOverride->styleFont.IsValid() &&
            styleOverride->styleFont.Index() == 6u;
    const StaticSolidArchiveControlNode *font = nullptr;
    for (const StaticSolidArchiveControlNode &candidate :
         raceHudControlModel_.Nodes()) {
        if (candidate.classId == TMNF_CLASS_CPlugFontBitmap &&
            candidate.hasFontMetrics &&
            ((candidate.fontGlyphs.size() < 1000u) == useLedFont)) {
            font = &candidate;
            break;
        }
    }
    if (style == nullptr || !style->hasStyleTextSettings || font == nullptr ||
        font->fontBase == 0u) {
        return 0.0f;
    }
    const float horizontalMetricScale = style->styleTextScale[0] *
            raceHudMasterTextScale_[0] *
            style->styleTextScale[1] *
            (useLedFont ? 1.0f : raceHudMasterTextScale_[1]) *
            interfaceUnit * horizontalScale * widthScale *
            (bold ? RaceHudBoldMetricScale : 1.0f) /
            static_cast<float>(font->fontBase);
    float width = 0.0f;
    std::optional<u32> previousGlyph;
    if (precedingText != nullptr) {
        for (u32 character : Utf8CodePoints(*precedingText)) {
            for (u32 index = 0u; index < font->fontGlyphs.size(); ++index) {
                if (font->fontGlyphs[index].character == character) {
                    previousGlyph = index;
                    break;
                }
            }
        }
    }
    for (u32 character : Utf8CodePoints(text)) {
        std::optional<u32> glyphIndex;
        for (u32 index = 0u; index < font->fontGlyphs.size(); ++index) {
            if (font->fontGlyphs[index].character == character) {
                glyphIndex = index;
                break;
            }
        }
        if (!glyphIndex) continue;
        if (previousGlyph) {
            const u32 pair = (*previousGlyph << 16u) | *glyphIndex;
            for (const StaticSolidArchiveFontKerning &entry :
                 font->fontKerning) {
                if (entry.pair == pair) {
                    width += entry.adjustment * horizontalMetricScale *
                            advanceScale;
                    break;
                }
            }
        }
        width += font->fontGlyphs[*glyphIndex].metrics[0] *
                horizontalMetricScale * advanceScale;
        previousGlyph = glyphIndex;
    }
    const bool hasShadow = !bold && useLedFont &&
            style->styleTextCharacters[0].find("$s") != std::string::npos;
    return hasShadow
            ? RaceHudShadowedTextWidth(
                      width, RaceHudTextShadowOffset(
                                     style->styleTextScale[0] *
                                             raceHudMasterTextScale_[0],
                                     interfaceUnit) * horizontalScale)
            : width;
}

float Renderer::MeasureHudLedText(
        const std::string &text, float interfaceUnit,
        float horizontalScale) const {
    const StaticSolidArchiveControlNode *style =
            raceHudControlModel_.FindById("TextRaceChrono");
    const StaticSolidArchiveControlNode *font = nullptr;
    for (const StaticSolidArchiveControlNode &candidate :
         raceHudControlModel_.Nodes()) {
        if (candidate.classId == TMNF_CLASS_CPlugFontBitmap &&
            candidate.hasFontMetrics && candidate.fontGlyphs.size() < 1000u) {
            font = &candidate;
            break;
        }
    }
    if (style == nullptr || !style->hasStyleTextSettings || font == nullptr ||
        font->fontBase == 0u) return 0.0f;
    const float scale = style->styleTextScale[0] * interfaceUnit *
            horizontalScale /
            static_cast<float>(font->fontBase);
    float width = 0.0f;
    std::optional<u32> previousGlyph;
    for (unsigned char character : text) {
        std::optional<u32> glyphIndex;
        for (u32 index = 0u; index < font->fontGlyphs.size(); ++index) {
            if (font->fontGlyphs[index].character == character) {
                glyphIndex = index;
                break;
            }
        }
        if (!glyphIndex) continue;
        if (previousGlyph) {
            const u32 pair = (*previousGlyph << 16u) | *glyphIndex;
            for (const StaticSolidArchiveFontKerning &entry :
                 font->fontKerning) {
                if (entry.pair == pair) {
                    width += entry.adjustment * scale;
                    break;
                }
            }
        }
        width += font->fontGlyphs[*glyphIndex].metrics[0] * scale;
        previousGlyph = glyphIndex;
    }
    return RaceHudShadowedTextWidth(width, RaceHudTextShadowOffset(
            style->styleTextScale[0], interfaceUnit) * horizontalScale);
}

void Renderer::DrawLedText(
        const std::string &text, float x, float y, float interfaceUnit,
        std::uint32_t verticalAlignment,
        const float *color, int framebufferWidth, int framebufferHeight,
        float horizontalScale) {
    const StaticSolidArchiveControlNode *style =
            raceHudControlModel_.FindById("TextRaceChrono");
    const StaticSolidArchiveControlNode *font = nullptr;
    for (const StaticSolidArchiveControlNode &candidate :
         raceHudControlModel_.Nodes()) {
        if (candidate.classId == TMNF_CLASS_CPlugFontBitmap &&
            candidate.hasFontMetrics && candidate.fontGlyphs.size() < 1000u) {
            font = &candidate;
            break;
        }
    }
    if (style == nullptr || !style->hasStyleTextSettings || font == nullptr ||
        font->fontBase == 0u) return;
    const float verticalScale = style->styleTextScale[0] * interfaceUnit /
            static_cast<float>(font->fontBase);
    const float horizontalMetricScale = verticalScale * horizontalScale;
    const float shadowOffset = RaceHudTextShadowOffset(
            style->styleTextScale[0], interfaceUnit);
    const float horizontalShadowOffset = shadowOffset * horizontalScale;
    if (RenderDiagnostics::Get().diagnostics) {
        static bool reportedLedMetrics = false;
        if (!reportedLedMetrics) {
            reportedLedMetrics = true;
            std::fprintf(stderr,
                         "HUD LED base=%u alignment=%d rect=%g,%g,%g,%g "
                         "styleScale=%g,%g interface=%g scale=%g\n",
                         font->fontBase,
                         font->hasFontAlignmentRect ? 1 : 0,
                         font->fontAlignmentRect[0],
                         font->fontAlignmentRect[1],
                         font->fontAlignmentRect[2],
                         font->fontAlignmentRect[3],
                         style->styleTextScale[0],
                         style->styleTextScale[1], interfaceUnit,
                         verticalScale);
        }
    }
    std::int16_t textBottom = std::numeric_limits<std::int16_t>::max();
    std::int16_t textTop = std::numeric_limits<std::int16_t>::min();
    for (unsigned char character : text) {
        for (const StaticSolidArchiveFontGlyph &glyph : font->fontGlyphs) {
            if (glyph.character != character) continue;
            textBottom = std::min(textBottom, glyph.metrics[3]);
            textTop = std::max(textTop, glyph.metrics[4]);
            break;
        }
    }
    if (verticalAlignment == 1u) {
        // Native GenerateTreeMonoLine alignment 1 uses precisely half of
        // CPlugFontBitmap::GetAscent(), where GetAscent is ascent / base.
        y += 0.5f * static_cast<float>(font->fontAscent) * verticalScale;
    } else if (textBottom <= textTop) {
        if (verticalAlignment == 0u) {
            y += static_cast<float>(textTop) * verticalScale;
        } else if (verticalAlignment == 2u) {
            y += static_cast<float>(textBottom) * verticalScale;
        } else if (verticalAlignment == 4u &&
                   font->hasFontAlignmentRect &&
                   font->fontAlignmentRect[2] >= font->fontAlignmentRect[0] &&
                   font->fontAlignmentRect[3] >= font->fontAlignmentRect[1]) {
            y += 0.5f * (font->fontAlignmentRect[1] +
                         font->fontAlignmentRect[3]) *
                    style->styleTextScale[0] * interfaceUnit;
        } else {
            y += RaceHudShadowedTextCenterOffset(
                    textBottom, textTop, verticalScale, shadowOffset);
        }
    }
    // Match the D3D9 bitmap-font visual's half-pixel viewport correction;
    // this is separate from the projection used by authored quad controls.
    x += RaceHudBitmapTextRasterOffset;
    y += RaceHudBitmapTextRasterOffset;
    const float shadowColor[4]{0.0f, 0.0f, 0.0f, color[3]};
    std::optional<u32> previousGlyph;
    for (unsigned char character : text) {
        const StaticSolidArchiveFontGlyph *glyph = nullptr;
        u32 glyphIndex = 0u;
        for (u32 index = 0u; index < font->fontGlyphs.size(); ++index) {
            if (font->fontGlyphs[index].character == character) {
                glyph = &font->fontGlyphs[index];
                glyphIndex = index;
                break;
            }
        }
        if (glyph == nullptr) continue;
        if (previousGlyph) {
            const u32 pair = (*previousGlyph << 16u) | glyphIndex;
            for (const StaticSolidArchiveFontKerning &entry :
                 font->fontKerning) {
                if (entry.pair == pair) {
                    x += entry.adjustment * horizontalMetricScale;
                    break;
                }
            }
        }
        const float left = glyph->metrics[1] * horizontalMetricScale;
        const float right = glyph->metrics[2] * horizontalMetricScale;
        const float bottom = glyph->metrics[3] * verticalScale;
        const float top = glyph->metrics[4] * verticalScale;
        if (character != ' ' && right > left && top > bottom) {
            // Native timer/speed event 2650/2656 emits a black offset quad
            // before every white LED face. The post-VS displacement is the
            // same CreateVisual shadow rule used by styled bitmap text.
            DrawHudQuad(x + left + horizontalShadowOffset,
                        y - top + shadowOffset, right - left, top - bottom,
                        glyph->textureRect[0],
                        1.0f - glyph->textureRect[1],
                        glyph->textureRect[2],
                        1.0f - glyph->textureRect[3],
                        shadowColor, sceneTextures_.ledFontTexture, 0.0f,
                        framebufferWidth, framebufferHeight);
            DrawHudQuad(x + left, y - top, right - left, top - bottom,
                        glyph->textureRect[0],
                        1.0f - glyph->textureRect[1],
                        glyph->textureRect[2],
                        1.0f - glyph->textureRect[3],
                        color, sceneTextures_.ledFontTexture, 0.0f,
                        framebufferWidth, framebufferHeight);
        }
        x += glyph->metrics[0] * horizontalMetricScale;
        previousGlyph = glyphIndex;
    }
}

void Renderer::SetTrackMusic(const assets::Provider &files, const std::string &customMusicPath) {
    hud_.musicInfo = !customMusicPath.empty() &&
            assets::GameFile(files, assets::Area::Downloads, customMusicPath).Exists();
}

void Renderer::DrawHud(
        const sandbox::PhysicsSandboxStateView &state,
        int width, int height) {
    if (!hudProgram_.program || width <= 0 || height <= 0) {
        return;
    }
    vk::DrawState &ds = MainState();
    // The native race interface spans [-1, 1] horizontally and [-.75, .75]
    // vertically at 4:3. Its vertical scale stays fixed at wider aspects.
    const float interfaceUnit = RaceHudInterfaceUnit(height);
    const float interfaceHalfWidth =
            RaceHudInterfaceHalfWidth(width, height);
    // InterfaceRoot moves FrameRaceCommon with the dynamic left edge. Native
    // layout then cancels that movement for centered descendants. Keep this
    // explicit: applying the raw root translation made 321Go and checkpoint
    // splits drift by one quarter of the screen at 16:9 and farther at wider
    // aspects.
    const float dynamicRootOffset = interfaceHalfWidth - 1.0f;
    const auto screenX = [&](float interfaceX) {
        return static_cast<float>(width) * 0.5f -
                interfaceX * interfaceUnit;
    };
    const auto screenY = [&](float interfaceY) {
        return static_cast<float>(height) * 0.5f -
                interfaceY * interfaceUnit;
    };
    struct AuthoredControlRect {
        float x = 0.0f;
        float y = 0.0f;
        float halfWidth = 0.0f;
        float halfHeight = 0.0f;
        float drawWidth = 0.0f;
        float drawHeight = 0.0f;
        bool valid = false;
    };
    const auto authoredRect = [&](const char *id) {
        AuthoredControlRect result;
        const StaticSolidArchiveControlNode *node =
                raceHudControlModel_.FindById(id);
        if (node == nullptr || !node->hasBounds) return result;
        // UiDriving2RootCommon places FrameRaceCommon 5/64 from the dynamic
        // left interface edge and 1/64 below its fixed .75 top edge.
        result.x = interfaceHalfWidth - 5.0f / 64.0f +
                node->bounds[0];
        result.y = 3.0f / 4.0f - 1.0f / 64.0f +
                node->bounds[1];
        // GmBoxAligned stores center.xyz followed by half-extent.xyz.
        result.halfWidth = node->bounds[3];
        result.halfHeight = node->bounds[4];
        StaticSolidArchiveControlNodeKey child = node->key;
        for (u32 depth = 0u; depth < 64u; ++depth) {
            const StaticSolidArchiveControlChild *parentLink = nullptr;
            for (const StaticSolidArchiveControlChild &link :
                 raceHudControlModel_.Children()) {
                if (link.child.Matches(child)) {
                    parentLink = &link;
                    break;
                }
            }
            if (parentLink == nullptr) break;
            if (parentLink->hasArchiveTransform) {
                result.x += parentLink->archiveTransform[9];
                result.y += parentLink->archiveTransform[10];
            }
            if (parentLink->hasFrameTransform) {
                result.x += parentLink->frameTransform[9];
                result.y += parentLink->frameTransform[10];
            }
            child = parentLink->parent;
        }
        if (!node->styleId.empty()) {
            // CControlQuad's styled visual expands GmBoxAligned by the
            // native 0.005-unit style border on every edge. RenderDoc proves
            // these exact extents at 1280x960: QuadBottom is .41625 x .26,
            // while QuadSpeed and QuadChallengeName are .3225 x .135 and
            // .3225 x .119375. The control's serialized size is a layout
            // request and is not the submitted visual geometry.
            result.drawWidth = StyledHudQuadExtent(node->bounds[3]);
            result.drawHeight = StyledHudQuadExtent(node->bounds[4]);
        } else {
            result.drawWidth = node->hasSize && node->size[0] > 0.0f
                    ? node->size[0]
                    : node->bounds[3] * 2.0f;
            result.drawHeight = node->hasSize && node->size[1] > 0.0f
                    ? node->size[1]
                    : node->bounds[4] * 2.0f;
        }
        result.valid = true;
        return result;
    };
    const auto drawAuthoredQuadScaledX = [&] (
            const AuthoredControlRect &rect, std::uint32_t texture,
            float horizontalScale, float baseAnchorX,
            float targetAnchorX) {
        if (!rect.valid) return;
        const float baseCenterX = screenX(rect.x);
        const float centerX = targetAnchorX +
                (baseCenterX - baseAnchorX) * horizontalScale;
        const RaceHudRasterRect raster = RaceHudPlateRasterRect(
                rect.drawWidth, rect.drawHeight, interfaceUnit,
                horizontalScale, centerX, screenY(rect.y));
        const float quadColor[4]{1.0f, 1.0f, 1.0f, 1.0f};
        // DXVK replays the D3D9 interface with a viewport origin of
        // (0.5, 960.5). OpenGL's viewport origin is integral, so carry that
        // half-pixel into the authored quad geometry. Bitmap-font visuals
        // have their own GenerateTreeMonoLine correction and do not use this
        // path.
        DrawHudQuad(raster.left, raster.top, raster.width, raster.height,
                    0, 0, 1, 1, quadColor, texture,
                    0.0f, width, height);
    };
    const auto authoredTextOrigin = [&](const char *id) {
        AuthoredControlRect result = authoredRect(id);
        const StaticSolidArchiveControlNode *node =
                raceHudControlModel_.FindById(id);
        if (result.valid && node != nullptr && node->hasBounds) {
            // Entry/label text is positioned from CControlBase's authored
            // transform. Its bounds are used for alignment and clipping, not
            // as a second translation of the text origin.
            result.x -= node->bounds[0];
            result.y -= node->bounds[1];
            result.halfWidth = 0.0f;
            result.halfHeight = 0.0f;
        }
        return result;
    };
    const auto authoredTextStyle = [&](const char *id) {
        const StaticSolidArchiveControlNode *node =
                raceHudControlModel_.FindById(id);
        if (node == nullptr) {
            return static_cast<const StaticSolidArchiveControlNode *>(
                    nullptr);
        }
        if (!node->styleId.empty()) {
            return raceHudControlModel_.FindById(node->styleId.c_str());
        }
        return node->hasStyle
                ? raceHudControlModel_.Find(node->style)
                : nullptr;
    };
    ds.DepthTest(false);
    ds.CullEnable(false);
    ds.BlendEnable(true);
    ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
    ds.UseProgram(hudProgram_.program.get());

    const float white[4]{1.0f, 1.0f, 1.0f, 1.0f};

    // FrameTimers is anchored by UiDriving2RootCommon at the dynamic left
    // interface edge. Its installed parent and card archives provide the
    // 0.28125 root offset, 0.109375 row pitch, and all card-local geometry.
    const float cardUnit = interfaceUnit;
    const float cardHalfWidth = interfaceHalfWidth;
    const auto cardScreenX = [&](float interfaceX) {
        return static_cast<float>(width) * 0.5f - interfaceX * cardUnit;
    };
    const auto cardScreenY = [&](float interfaceY) {
        return static_cast<float>(height) * 0.5f - interfaceY * cardUnit;
    };
    struct CardControlRect {
        float centerX = 0.0f;
        float centerY = 0.0f;
        float width = 0.0f;
        float height = 0.0f;
        bool valid = false;
    };
    const StaticSolidArchiveControlNode *cardTemplate =
            raceHudControlModel_.FindById("CardPosition");
    const auto cardControlRect = [&](const char *id) {
        CardControlRect result;
        const StaticSolidArchiveControlNode *target =
                raceHudControlModel_.FindById(id);
        if (cardTemplate == nullptr || target == nullptr ||
            !target->hasBounds) {
            return result;
        }
        std::function<bool(StaticSolidArchiveControlNodeKey, float *, float *)>
                findTransform;
        findTransform = [&](StaticSolidArchiveControlNodeKey parent,
                            float *x, float *y) {
            if (parent.Matches(target->key)) return true;
            for (const StaticSolidArchiveControlChild &child :
                 raceHudControlModel_.Children()) {
                if (!child.parent.Matches(parent) ||
                    !child.hasArchiveTransform) {
                    continue;
                }
                const float savedX = *x;
                const float savedY = *y;
                *x += child.archiveTransform[9];
                *y += child.archiveTransform[10];
                if (findTransform(child.child, x, y)) return true;
                *x = savedX;
                *y = savedY;
            }
            return false;
        };
        float x = 0.0f;
        float y = 0.0f;
        if (!findTransform(cardTemplate->key, &x, &y)) return result;
        result.centerX = x + target->bounds[0];
        result.centerY = y + target->bounds[1];
        result.width = target->bounds[3] * 2.0f;
        result.height = target->bounds[4] * 2.0f;
        result.valid = result.width > 0.0f && result.height > 0.0f;
        return result;
    };
    const CardControlRect cardBackground = cardControlRect("QuadBg");
    const CardControlRect nameBackground = cardControlRect("QuadBgLine1");
    const CardControlRect scoreBackground = cardControlRect("QuadBgLine2");
    const CardControlRect portraitControl = cardControlRect("BaseNod1");
    const CardControlRect stopwatchControl = cardControlRect("BaseNod2");
    const StaticSolidArchiveControlNode *positionsGrid =
            raceHudControlModel_.FindById("GridPositions");
    const float cardRowPitch = positionsGrid != nullptr &&
            positionsGrid->hasBounds &&
            positionsGrid->hasGameGridPageLayout &&
            positionsGrid->gameGridPageLayout[0] != 0u
            ? positionsGrid->bounds[4] * 2.0f /
                    static_cast<float>(positionsGrid->gameGridPageLayout[0])
            : 1.0f / 8.0f;
    // FramePositions is left/top anchored. Its authored transform is
    // (-1.0625, -.75); converting from the control tree's screen axes puts
    // the CardPosition origin one sixty-fourth of the interface height past
    // the virtual left edge and exactly at the virtual top edge.
    const float cardRootX = cardHalfWidth + 1.0f / 16.0f;
    const float cardRootY = 3.0f / 4.0f;
    struct TrackManiaTextRun {
        std::string text;
        std::array<float, 4> color{{1.0f, 1.0f, 1.0f, 1.0f}};
        bool bold = false;
        float widthScale = 1.0f;
        bool italic = false;
        bool shadowToggle = false;
        bool uppercase = false;
    };
    // The label's own color: a run's before any $ code.
    const std::array<float, 4> labelColor = TrackManiaTextRun{}.color;
    const auto trackManiaTextRuns = [](const std::string &text) {
        std::vector<TrackManiaTextRun> runs(1u);
        const auto beginRun = [&runs]() {
            if (runs.back().text.empty()) return;
            TrackManiaTextRun next = runs.back();
            next.text.clear();
            runs.push_back(std::move(next));
        };
        for (std::size_t index = 0u; index < text.size();) {
            if (text[index] != '$' || index + 1u >= text.size()) {
                unsigned char character = static_cast<unsigned char>(
                        text[index++]);
                if (runs.back().uppercase && character < 0x80u) {
                    character = static_cast<unsigned char>(
                            std::toupper(character));
                }
                runs.back().text.push_back(static_cast<char>(character));
                continue;
            }
            if (text[index + 1u] == '$') {
                runs.back().text.push_back('$');
                index += 2u;
                continue;
            }
            if (index + 3u < text.size() &&
                std::isxdigit(static_cast<unsigned char>(text[index + 1u])) &&
                std::isxdigit(static_cast<unsigned char>(text[index + 2u])) &&
                std::isxdigit(static_cast<unsigned char>(text[index + 3u]))) {
                const auto nibble = [](unsigned char value) {
                    value = static_cast<unsigned char>(std::tolower(value));
                    return static_cast<float>(value <= '9'
                            ? value - '0' : value - 'a' + 10u) / 15.0f;
                };
                TrackManiaTextRun next = runs.back();
                next.text.clear();
                next.color = {{
                        nibble(static_cast<unsigned char>(text[index + 1u])),
                        nibble(static_cast<unsigned char>(text[index + 2u])),
                        nibble(static_cast<unsigned char>(text[index + 3u])),
                        1.0f}};
                if (runs.back().text.empty()) {
                    runs.back().color = next.color;
                } else {
                    runs.push_back(std::move(next));
                }
                index += 4u;
                continue;
            }
            const char control = static_cast<char>(std::tolower(
                    static_cast<unsigned char>(text[index + 1u])));
            index += 2u;
            if (control == 'g') {
                beginRun();
                runs.back().color = {{1.0f, 1.0f, 1.0f, 1.0f}};
            } else if (control == 'z') {
                beginRun();
                runs.back() = TrackManiaTextRun{};
            } else if (control == 'o') {
                beginRun();
                runs.back().bold = !runs.back().bold;
            } else if (control == 'i') {
                beginRun();
                runs.back().italic = !runs.back().italic;
            } else if (control == 'n') {
                beginRun();
                runs.back().widthScale = RaceHudNarrowMetricScale;
            } else if (control == 'm') {
                beginRun();
                runs.back().widthScale = 1.0f;
            } else if (control == 'w') {
                beginRun();
                runs.back().widthScale = RaceHudWideMetricScale;
            } else if (control == 's') {
                beginRun();
                runs.back().shadowToggle = !runs.back().shadowToggle;
            } else if (control == 't') {
                beginRun();
                runs.back().uppercase = !runs.back().uppercase;
            } else if (control == 'l' && index < text.size() &&
                       text[index] == '[') {
                const std::size_t close = text.find(']', index + 1u);
                index = close == std::string::npos
                        ? text.size() : close + 1u;
            }
        }
        if (runs.size() > 1u && runs.back().text.empty()) runs.pop_back();
        return runs;
    };
    const auto drawPlayerCard = [&](u32 row, const std::string &name,
                                    const std::string &score,
                                    std::uint32_t portraitTexture) {
        const bool active = row == 0u;
        const float rootY = cardRootY -
                static_cast<float>(row) * cardRowPitch;
        const auto atlasQuad = [&](float centerX, float centerY,
                                   float quadWidth, float quadHeight,
                                   u32 iconIndex, const char *iconId) {
            const float pixelWidth = quadWidth * cardUnit;
            const float pixelHeight = quadHeight * cardUnit;
            const float pixelLeft =
                    cardScreenX(centerX) - pixelWidth * 0.5f;
            const float pixelTop =
                    cardScreenY(centerY) - pixelHeight * 0.5f;
            const float cellU0 =
                    static_cast<float>(iconIndex % 4u) * 0.25f +
                    0.5f / 512.0f;
            const float cellV0 =
                    static_cast<float>(iconIndex / 4u) * 0.25f +
                    0.5f / 512.0f;
            const float cellU1 = cellU0 + 0.25f - 1.0f / 512.0f;
            const float cellV1 = cellV0 + 0.25f - 1.0f / 512.0f;
            const StaticSolidArchiveControlNode *icon =
                    raceHudControlModel_.FindById(iconId);
            if (icon == nullptr || !icon->hasControlIconIndex ||
                (icon->controlIconTextureRect[0] == 0.0f &&
                 icon->controlIconTextureRect[1] == 0.0f)) {
                DrawHudQuad(pixelLeft, pixelTop, pixelWidth, pixelHeight,
                            cellU0, cellV0, cellU1, cellV1, white,
                            hud_.playerCardTexture, 0.0f, width, height);
                return;
            }

            // CPlugSolidTools::CreateOrUpdateQuad2D builds a 4x4 vertex
            // lattice. The two naturals select how much of the atlas cell is
            // consumed by its borders; the two reals are the fixed border
            // widths in interface coordinates.
            const float sourceCenterX = std::clamp(
                    (100.0f - icon->controlIconTextureRect[0]) / 100.0f,
                    0.0f, 1.0f);
            const float sourceCenterY = std::clamp(
                    (100.0f - icon->controlIconTextureRect[1]) / 100.0f,
                    0.0f, 1.0f);
            const float sourceBorderX = (1.0f - sourceCenterX) * 0.5f;
            const float sourceBorderY = (1.0f - sourceCenterY) * 0.5f;
            const float geometryBorderX = std::clamp(
                    icon->controlIconTextureRect[2] * cardUnit,
                    0.0f, pixelWidth * 0.5f);
            const float geometryBorderY = std::clamp(
                    icon->controlIconTextureRect[3] * cardUnit,
                    0.0f, pixelHeight * 0.5f);
            const std::array<float, 4> xs{{
                    pixelLeft,
                    pixelLeft + geometryBorderX,
                    pixelLeft + pixelWidth - geometryBorderX,
                    pixelLeft + pixelWidth}};
            const std::array<float, 4> ys{{
                    pixelTop,
                    pixelTop + geometryBorderY,
                    pixelTop + pixelHeight - geometryBorderY,
                    pixelTop + pixelHeight}};
            const float cellWidth = cellU1 - cellU0;
            const float cellHeight = cellV1 - cellV0;
            const std::array<float, 4> us{{
                    cellU0,
                    cellU0 + sourceBorderX * cellWidth,
                    cellU1 - sourceBorderX * cellWidth,
                    cellU1}};
            const std::array<float, 4> vs{{
                    cellV0,
                    cellV0 + sourceBorderY * cellHeight,
                    cellV1 - sourceBorderY * cellHeight,
                    cellV1}};
            for (u32 ySlice = 0u; ySlice < 3u; ++ySlice) {
                for (u32 xSlice = 0u; xSlice < 3u; ++xSlice) {
                    DrawHudQuad(xs[xSlice], ys[ySlice],
                                xs[xSlice + 1u] - xs[xSlice],
                                ys[ySlice + 1u] - ys[ySlice],
                                us[xSlice], vs[ySlice], us[xSlice + 1u],
                                vs[ySlice + 1u], white,
                                hud_.playerCardTexture, 0.0f, width, height);
                }
            }
        };
        // CGameControlCard::UpdateChildsFocus sets visual-focus-forced for
        // the active player without setting selection. Native
        // StateIndexGetFromFlags and the installed active-card icon record
        // resolve the main plate to atlas cell 12.
        const CardControlRect mainRect = cardBackground.valid
                ? cardBackground
                : CardControlRect{-17.0f / 64.0f, -4.0f / 64.0f,
                                  34.0f / 64.0f, 8.0f / 64.0f, true};
        const CardControlRect nameRect = nameBackground.valid
                ? nameBackground
                : CardControlRect{-22.0f / 64.0f, -2.5f / 64.0f,
                                  18.0f / 64.0f, 3.0f / 64.0f, true};
        const CardControlRect scoreRect = scoreBackground.valid
                ? scoreBackground
                : CardControlRect{-21.0f / 64.0f, -5.5f / 64.0f,
                                  18.0f / 64.0f, 3.0f / 64.0f, true};
        atlasQuad(cardRootX + mainRect.centerX,
                  rootY + mainRect.centerY,
                  mainRect.width, mainRect.height, active ? 12u : 0u,
                  active ? "BgActivePlayerCard" : "BgPlayerCard");
        atlasQuad(cardRootX + nameRect.centerX,
                  rootY + nameRect.centerY,
                  nameRect.width, nameRect.height, active ? 14u : 8u,
                  active ? "BgActivePlayerName" : "BgPlayerName");
        atlasQuad(cardRootX + scoreRect.centerX,
                  rootY + scoreRect.centerY,
                  scoreRect.width, scoreRect.height, active ? 15u : 9u,
                  active ? "BgActivePlayerScore" : "BgPlayerScore");

        // CardPosition's best-score line carries the stopwatch from the
        // second installed player-card atlas. It is a 128x128 cell in the
        // 4x8 sheet, drawn at the line's authored 3/64 square extent.
        if (active && hud_.playerCardSecondaryTexture != 0u) {
            const CardControlRect iconRect = stopwatchControl.valid
                    ? stopwatchControl
                    : CardControlRect{-27.5f / 64.0f, -5.5f / 64.0f,
                                      3.0f / 64.0f, 3.0f / 64.0f, true};
            const float iconSize = iconRect.width * cardUnit;
            DrawHudQuad(
                    cardScreenX(cardRootX + iconRect.centerX) -
                            iconSize * 0.5f,
                    cardScreenY(rootY + iconRect.centerY) -
                            iconSize * 0.5f,
                    iconSize, iconSize,
                    0.25f, 0.25f, 0.5f, 0.375f,
                    white, hud_.playerCardSecondaryTexture, 0.0f,
                    width, height);
        }

        const CardControlRect avatarRect = portraitControl.valid
                ? portraitControl
                : CardControlRect{-8.0f / 64.0f, -4.0f / 64.0f,
                                  6.0f / 64.0f, 6.0f / 64.0f, true};
        const float portraitSize = avatarRect.width * cardUnit;
        DrawHudQuad(cardScreenX(cardRootX + avatarRect.centerX) -
                            portraitSize * 0.5f,
                    cardScreenY(rootY + avatarRect.centerY) -
                            portraitSize * 0.5f,
                    portraitSize, portraitSize, 0, 0, 1, 1, white,
                    portraitTexture, portraitSize * 0.5f, width, height);

        const char *nameStyle = "TextPlayerCardName";
        const char *scoreStyle = "TextPlayerCardScore";
        float nameX = cardScreenX(cardRootX - 14.0f / 64.0f);
        std::string namePrefix;
        for (const TrackManiaTextRun &run : trackManiaTextRuns(name)) {
            const float isolatedWidth = MeasureHudText(
                    run.text, cardUnit, nameStyle, 1.0f, nullptr,
                    run.bold, run.widthScale);
            const float connectedWidth = MeasureHudText(
                    run.text, cardUnit, nameStyle, 1.0f, nullptr,
                    run.bold, run.widthScale,
                    namePrefix.empty() ? nullptr : &namePrefix);
            nameX += connectedWidth - isolatedWidth;
            DrawHudText(run.text, nameX,
                        cardScreenY(rootY - 2.5f / 64.0f), cardUnit,
                        run.color.data(), width, height, nameStyle, 1.0f,
                        nullptr, run.bold, run.widthScale, run.italic,
                        run.shadowToggle, 1.0f, std::nullopt, labelColor.data());
            nameX += isolatedWidth;
            namePrefix += run.text;
        }
        const float black[4]{0.0f, 0.0f, 0.0f, 1.0f};
        DrawHudText(score,
                    cardScreenX(cardRootX - 13.0f / 64.0f),
                    cardScreenY(rootY - 5.0f / 64.0f), cardUnit,
                    black, width, height, scoreStyle);
    };
    (void)drawPlayerCard;
    const std::string mapName = state.mapName.empty()
            ? std::string("Track") : state.mapName;
    const std::string authorName = state.mapAuthor.empty()
            ? std::string("Nadeo") : state.mapAuthor;
    // FrameChallengeInfo / QuadChallengeName is the clipped right-hand half
    // of the native rounded gray race-information plate.
    // AdaptFrameToRatio scales this right-edge frame on X with the viewport
    // width while preserving its authored Y scale. Its styled visual uses the
    // expanded GmBoxAligned extent decoded above, then clips at the viewport's
    // right edge exactly as it does in the native interface.
    const float challengeHorizontalScale = interfaceHalfWidth;
    const AuthoredControlRect challengeQuad =
            authoredRect("QuadChallengeName");
    const float virtualRight = 2.0f * interfaceUnit;
    if (hudParts_.challengeInfo) drawAuthoredQuadScaledX(challengeQuad, hud_.challengeTexture,
                            challengeHorizontalScale, virtualRight,
                            static_cast<float>(width));
    const float challengeRight = static_cast<float>(width) -
            challengeHorizontalScale * interfaceUnit / 64.0f;
    // EntryChallengeName / EntryChallengeAuthor fit their text to the
    // entry's width: a longer name is squeezed on X to that width.
    const auto entryWidth = [&](const char *id) {
        const StaticSolidArchiveControlNode *node = raceHudControlModel_.FindById(id);
        return node != nullptr && node->hasBounds
                ? 2.0f * node->bounds[3] * challengeHorizontalScale * interfaceUnit
                : 0.0f;
    };
    const auto drawFormattedChallengeText = [&] (
            const std::string &formatted, float y, float maxWidth) {
        const std::vector<TrackManiaTextRun> runs =
                trackManiaTextRuns(formatted);
        std::vector<float> offsets;
        offsets.reserve(runs.size());
        std::string prefix;
        float totalWidth = 0.0f;
        for (const TrackManiaTextRun &run : runs) {
            const float isolatedWidth = MeasureHudText(
                    run.text, interfaceUnit, "TextRaceStaticSmall",
                    challengeHorizontalScale, nullptr, run.bold,
                    run.widthScale);
            const float connectedWidth = MeasureHudText(
                    run.text, interfaceUnit, "TextRaceStaticSmall",
                    challengeHorizontalScale, nullptr, run.bold,
                    run.widthScale,
                    prefix.empty() ? nullptr : &prefix);
            const float crossKerning = connectedWidth - isolatedWidth;
            offsets.push_back(totalWidth + crossKerning);
            totalWidth += connectedWidth;
            prefix += run.text;
        }
        const float squeeze = maxWidth > 0.0f && totalWidth > maxWidth
                ? maxWidth / totalWidth : 1.0f;
        const float left = challengeRight - totalWidth * squeeze;
        for (std::size_t index = 0u; index < runs.size(); ++index) {
            const TrackManiaTextRun &run = runs[index];
            if (run.text.empty()) continue;
            DrawHudText(run.text, left + offsets[index] * squeeze, y, interfaceUnit,
                        run.color.data(), width, height,
                        "TextRaceStaticSmall", challengeHorizontalScale * squeeze,
                        nullptr, run.bold, run.widthScale, run.italic,
                        run.shadowToggle, 1.0f, std::nullopt, labelColor.data());
        }
    };
    if (hudParts_.challengeInfo) {
        drawFormattedChallengeText(
                mapName, 3.0f * interfaceUnit / 64.0f, entryWidth("EntryChallengeName"));
        drawFormattedChallengeText(
                authorName, 3.0f * interfaceUnit / 32.0f, entryWidth("EntryChallengeAuthor"));
    }

    // FramePackDescInfo / FrameMusicInfo: the custom music's panel at the
    // top center, shown for 10 s of the game's clock once the music plays
    // (here: until 7.4 s of race time, the countdown's 2.6 s before it).
    // Its entries take the music file's tags; none are shown here.
    if (hudParts_.music && hud_.musicInfo && hud_.bgs1Texture != 0u && hud_.iconsTexture != 0u &&
        state.racePresentationTimeMs < 7400) {
        const float white[4]{1.0f, 1.0f, 1.0f, 1.0f};
        // The interface program's clip: x mirrors the frame's own x, y is
        // 4/3 of it from the top edge; D3D9 pixel centers.
        const auto pixelX = [&](float local) { return (1.0f - local) * 0.5f * width - 0.5f; };
        const auto pixelY = [&](float local) { return (1.0f - (1.0f + 4.0f / 3.0f * local)) * 0.5f * height - 0.5f; };
        // QuadBg (Bgs1InRace, BgList): a nine-slice of the 128x128 atlas
        // cell at u .875..1, v .25..5 (D3D's rows; ours run the other
        // way), corners 0.0225 wide.
        const float xs[4]{0.328125f, 0.305625f, -0.305625f, -0.328125f};
        const float us[4]{0.875977f, 0.9375f, 0.9375f, 0.999023f};
        const float ys[4]{0.0f, -0.0225f, -0.118125f, -0.140625f};
        const float vs[4]{1.0f - 0.499023f, 1.0f - 0.375f, 1.0f - 0.375f, 1.0f - 0.250977f};
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 3; ++column) {
                const float left = pixelX(xs[column]), right = pixelX(xs[column + 1]);
                const float top = pixelY(ys[row]), bottom = pixelY(ys[row + 1]);
                DrawHudQuad(left, top, right - left, bottom - top, us[column], vs[row], us[column + 1],
                            vs[row + 1], white, hud_.bgs1Texture, 0.0f, width, height);
            }
        }
        // Icons64x64_1 cells (16 x 8): Music 61, NotBuddy 109.
        const auto drawIcon = [&](int cell, float centerX, float centerY, float half) {
            const float u0 = static_cast<float>(cell % 16) / 16.0f, v0 = static_cast<float>(cell / 16) / 8.0f;
            const float left = pixelX(centerX + half), right = pixelX(centerX - half);
            const float top = pixelY(centerY + half), bottom = pixelY(centerY - half);
            DrawHudQuad(left, top, right - left, bottom - top, u0, v0, u0 + 1.0f / 16.0f, v0 + 1.0f / 8.0f,
                        white, hud_.iconsTexture, 0.0f, width, height);
        };
        drawIcon(61, 0.304688f, -0.0390625f, 0.0234375f);
        drawIcon(109, -0.289062f, -0.0390625f, 0.0234375f);
        drawIcon(61, -0.296875f, -0.046875f, 0.015625f);
    }

    // Frame321go selects all four children from the race adapter. Their show
    // effects run on the independent interface clock, even while paused.
    // Captures can replay that history; playback and video advance it here.
    std::int64_t hudInterfaceTimeMs = 0;
    if (hud_.countdownHistoryObserved) {
        hudInterfaceTimeMs = hud_.countdownCueState.LastInterfaceTimeMs();
    } else if (clock_.animationClockSeconds) {
        hudInterfaceTimeMs = static_cast<std::int64_t>(
                std::floor(*clock_.animationClockSeconds * 1000.0));
        hud_.countdownCueState.Observe(
                state.racePresentationTimeMs, hudInterfaceTimeMs);
    } else {
        hudInterfaceTimeMs = std::chrono::duration_cast<
                std::chrono::milliseconds>(ProcessUptime()).count();
        hud_.countdownCueState.Observe(
                state.racePresentationTimeMs, hudInterfaceTimeMs);
    }
    NativeLocalRaceCountdownCueVisual countdownVisualState =
            hud_.countdownCueState.Visual(hudInterfaceTimeMs);
    const int countdownVisual = countdownVisualState.index;
    if (hudParts_.countdown && countdownVisual >= 0 && hud_.countdownTexture != 0u) {
        constexpr const char *CountdownIds[4]{
                "Quad3", "Quad2", "Quad1", "QuadGo"};
        const AuthoredControlRect countdown = authoredRect(
                CountdownIds[countdownVisual]);
        if (countdown.valid) {
            // Native event 3724 retains the source atlas half-texel inset
            // through texture-quality materialization.
            constexpr float countdownUvInset = 0.5f / 1024.0f;
            const float u0 = static_cast<float>(countdownVisual) * 0.25f +
                    countdownUvInset;
            const float u1 = static_cast<float>(countdownVisual + 1) *
                    0.25f - countdownUvInset;
            const std::array<float, 4u> countdownColor{
                    1.0f, 1.0f, 1.0f, countdownVisualState.opacity};
            // The fixed-function D3D9 viewport contributes (+0.5, +0.5).
            const float centerX = static_cast<float>(width) * 0.5f;
            const float anchorX = centerX +
                    (screenX(countdown.x - dynamicRootOffset) - centerX) *
                            interfaceHalfWidth;
            const RaceHudRasterRect rect = RaceHudPlateRasterRect(
                    countdown.drawWidth, countdown.drawHeight, interfaceUnit,
                    interfaceHalfWidth, anchorX, screenY(countdown.y));
            DrawHudQuad(rect.left, rect.top, rect.width, rect.height,
                        u0, countdownUvInset, u1,
                        1.0f - countdownUvInset,
                        countdownColor.data(), hud_.countdownTexture, 0.0f,
                        width, height);
        }
    }

    const std::string currentTime = FormatEntryRaceTime(
            state, clock_.stuntsTimeLimitMs);
    // FrameRaceTime / QuadBottom. The frame deliberately extends below the
    // viewport; the installed texture supplies the native clipped blue panel.
    if (hudParts_.raceTime) {
    AuthoredControlRect timerBackground = authoredRect("QuadBottom");
    timerBackground.x -= dynamicRootOffset;
    drawAuthoredQuadScaledX(timerBackground, hud_.raceTimerTexture,
                            interfaceHalfWidth,
                            static_cast<float>(width) * 0.5f,
                            static_cast<float>(width) * 0.5f);
    const AuthoredControlRect raceTime = authoredRect("EntryRaceTime");
    const float timerTextWidth = MeasureHudLedText(
            currentTime, interfaceUnit, interfaceHalfWidth);
    DrawLedText(currentTime,
                static_cast<float>(width) * 0.5f - timerTextWidth * 0.5f,
                screenY(raceTime.y), interfaceUnit, 4u,
                white, width, height, interfaceHalfWidth);

    }
    // FrameSpeed / QuadSpeed.
    // QuadSpeed resolves UiDriving_BgCard -> UIBgCard.Material.Gbx ->
    // UiBgCard.Texture.gbx. UiBgBottom is not part of this control's style.
    if (hudParts_.speed) {
    const auto speedScreenX = [&](float interfaceX) {
        const float baseX = screenX(interfaceX);
        return static_cast<float>(width) -
                (virtualRight - baseX) * interfaceHalfWidth;
    };
    drawAuthoredQuadScaledX(authoredRect("QuadSpeed"),
                            hud_.challengeTexture, interfaceHalfWidth,
                            virtualRight, static_cast<float>(width));
    // CTrackManiaRace::UpdateAsync converts abs(CSceneVehicle::GetSpeed())
    // with x87 RC=truncate before publishing Race.CarSpeedDisplay.
    const unsigned speed = static_cast<unsigned>(std::max(
            0.0f, hud_.displayedSpeed));
    char speedText[16]{};
    std::snprintf(speedText, sizeof(speedText), "%u", speed);
    const AuthoredControlRect speedEntry = authoredTextOrigin("EntrySpeed");
    const float speedWidth = MeasureHudLedText(
            speedText, interfaceUnit, interfaceHalfWidth);
    DrawLedText(speedText,
                speedScreenX(speedEntry.x - speedEntry.halfWidth) -
                        speedWidth,
                screenY(speedEntry.y), interfaceUnit, 4u,
                white, width, height, interfaceHalfWidth);
    const unsigned distance = RaceHudDistanceMeters(
            hud_.displayedDistanceSpeedTime);
    char distanceText[16]{};
    std::snprintf(distanceText, sizeof(distanceText), "%u", distance);
    const AuthoredControlRect distanceEntry =
            authoredTextOrigin("EntryDistance");
    const StaticSolidArchiveControlNode *distanceStyle =
            authoredTextStyle("EntryDistance");
    DrawHudText(distanceText,
                speedScreenX(distanceEntry.x - distanceEntry.halfWidth) -
                        MeasureHudText(
                                distanceText, interfaceUnit, nullptr,
                                interfaceHalfWidth, distanceStyle),
                screenY(distanceEntry.y), interfaceUnit,
                white, width, height, nullptr, interfaceHalfWidth,
                distanceStyle);
    const AuthoredControlRect metersLabel = authoredTextOrigin("LabelMeters");
    DrawHudText("m",
                speedScreenX(metersLabel.x - metersLabel.halfWidth) -
                        MeasureHudText(
                                "m", interfaceUnit,
                                "TextRaceStaticSmall", interfaceHalfWidth),
                screenY(metersLabel.y), interfaceUnit,
                white, width, height, "TextRaceStaticSmall",
                interfaceHalfWidth);

    }
    // FrameCheckPointInfo is another center-anchored FrameRaceCommon child.
    // Like FrameRaceTime, AdaptFrameToRatio scales it on X around the screen
    // center at wider aspects, its text included; at 4:3 the scale is one.
    // The local saved-best ghost supplies the comparison independently of
    // the replay driving the car. No reference means an empty delta entry.
    // UpdateCheckpointInfo hides the four checkpoint controls only when the
    // interface clock is strictly greater than PlayerOnCheckPoint's captured
    // clock plus 2000 ms. Finished/retired player state bypasses that hide.
    if (CACHED_GETENV("FOREVERVIEWER_TRACE_STUNTS") != nullptr && state.stuntMessage) {
        const auto &message = *state.stuntMessage;
        const auto text = RaceHudStuntMessageText(message.figure, message.degree, message.straightLanding,
                                                  message.reverseLanding, message.masterJump, message.chain);
        std::fprintf(stderr, "stunt-message t=%llu at=%u figure=%u degree=%u chain=%u text=%s\n",
                     static_cast<unsigned long long>(state.timeMs), message.raceTimeMs, message.figure,
                     message.degree, message.chain, text ? text->c_str() : "-");
    }
    const bool showSplit = hudParts_.checkpoints && hud_.split.timeMs.has_value() &&
            (hud_.split.isFinish ||
             RaceHudCheckpointSplitRemainsVisible(
                     hud_.split.observedAtMs, state.timeMs));
    if (showSplit) {
        const auto drawSplitEntry = [&](const char *entryId,
                                       const std::string &splitText,
                                       const float *textColor) {
            const StaticSolidArchiveControlNode *splitNode =
                    raceHudControlModel_.FindById(entryId);
            const AuthoredControlRect splitEntry = authoredTextOrigin(entryId);
            const StaticSolidArchiveControlNode *splitStyle =
                    authoredTextStyle(entryId);
            if (splitNode != nullptr && splitNode->hasAlignment &&
                splitEntry.valid && splitStyle != nullptr) {
                const float splitWidth = MeasureHudText(
                        splitText, interfaceUnit, nullptr,
                        interfaceHalfWidth, splitStyle);
                const float centerX = static_cast<float>(width) * 0.5f;
                const float splitAnchorX = centerX +
                        (screenX(splitEntry.x - dynamicRootOffset) -
                         centerX) * interfaceHalfWidth;
                const float splitX = RaceHudAlignedTextStart(
                        splitAnchorX, splitWidth, splitNode->horizontalAlign);
                if (RenderDiagnostics::Get().diagnostics) {
                    std::fprintf(
                            stderr,
                            "HUD split layout anchor=%g,%g width=%g align=%u,%u "
                            "start=%g finish=%d\n",
                            splitAnchorX, screenY(splitEntry.y), splitWidth,
                            splitNode->verticalAlign, splitNode->horizontalAlign,
                            splitX, hud_.split.isFinish ? 1 : 0);
                }
                DrawHudText(
                        splitText, splitX, screenY(splitEntry.y), interfaceUnit,
                        textColor, width, height, nullptr, interfaceHalfWidth,
                        splitStyle, false, 1.0f, false, false, 1.0f,
                        splitNode->verticalAlign);
            }
        };
        drawSplitEntry("EntryCheckPointTime", FormatRaceTime(*hud_.split.timeMs),
                       white);
        if (hud_.split.deltaMs) {
            const std::int32_t delta = *hud_.split.deltaMs;
            const std::string text = RaceHudCheckpointDeltaColor(delta) +
                    std::string(delta > 0 ? "+" : "") +
                    FormatRacePresentationTime(delta);
            for (const auto &run : trackManiaTextRuns(text)) {
                drawSplitEntry("EntryCheckPointDeltaTime", run.text,
                               run.color.data());
            }
        }
    }
    // FrameStuntsInfo / LabelCurrentStuntName: the race's latest figure
    // message (CTrackManiaRaceInterface 0x4c3090 sets it and shows the
    // label; 0x4bebd0 hides it once the interface clock reaches the message
    // time plus the race's combo window). A figure without a message
    // empties the label.
    if (hudParts_.stunts && state.stuntMessage) {
        const auto &message = *state.stuntMessage;
        const auto text = RaceHudStuntMessageText(message.figure, message.degree, message.straightLanding,
                                                  message.reverseLanding, message.masterJump, message.chain);
        const StaticSolidArchiveControlNode *labelNode = raceHudControlModel_.FindById("LabelCurrentStuntName");
        const AuthoredControlRect label = authoredTextOrigin("LabelCurrentStuntName");
        const StaticSolidArchiveControlNode *labelStyle = authoredTextStyle("LabelCurrentStuntName");
        if (text && RaceHudStuntMessageVisible(state.timeMs, message.raceTimeMs, message.comboWindowMs) &&
            labelNode != nullptr && labelNode->hasAlignment && label.valid && labelStyle != nullptr) {
            const float textWidth = MeasureHudText(*text, interfaceUnit, nullptr, interfaceHalfWidth, labelStyle);
            const float centerX = static_cast<float>(width) * 0.5f;
            const float anchorX = centerX + (screenX(label.x - dynamicRootOffset) - centerX) * interfaceHalfWidth;
            DrawHudText(*text, RaceHudAlignedTextStart(anchorX, textWidth, labelNode->horizontalAlign),
                        screenY(label.y), interfaceUnit, white, width, height, nullptr, interfaceHalfWidth,
                        labelStyle, false, 1.0f, false, false, 1.0f, labelNode->verticalAlign);
        }
    }
    ds.CullEnable(true);
    ds.DepthTest(true);
}

// --- host text over the race ------------------------------------------------

namespace {

// One run of a TrackMania-formatted string: characters sharing a style.
struct FormattedRun {
    std::vector<u32> characters;
    std::array<float, 3> color{{1.0f, 1.0f, 1.0f}};
    bool colored = false, bold = false, italic = false, shadow = false;
    float width = 1.0f;  // narrow / normal / wide metric scale
};

int HexDigit(u32 c) {
    if (c >= '0' && c <= '9') return static_cast<int>(c - '0');
    if (c >= 'a' && c <= 'f') return static_cast<int>(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return static_cast<int>(c - 'A' + 10);
    return -1;
}

// $RGB colours, $o bold, $i italic, $w wide, $n narrow, $m normal width,
// $s shadow, $t upper case, $g default colour, $z reset, $< $> push/pop,
// $$ a dollar, $l[...] / $h / $p links (their address is not shown).
std::vector<FormattedRun> ParseTrackManiaText(const std::string &text) {
    std::vector<FormattedRun> runs(1);
    std::vector<FormattedRun> stack;
    bool upper = false;
    const std::vector<u32> cps = Utf8CodePoints(text);
    auto style = [&]() -> FormattedRun & {
        if (!runs.back().characters.empty()) {
            FormattedRun next = runs.back();
            next.characters.clear();
            runs.push_back(next);
        }
        return runs.back();
    };
    for (std::size_t i = 0; i < cps.size(); ++i) {
        u32 c = cps[i];
        if (c != '$' || i + 1 >= cps.size()) {
            if (upper && c < 0x80u) c = static_cast<u32>(std::toupper(static_cast<int>(c)));
            runs.back().characters.push_back(c);
            continue;
        }
        const u32 code = cps[++i];
        if (code == '$') { runs.back().characters.push_back('$'); continue; }
        if (HexDigit(code) >= 0) {
            int digits[3] = {HexDigit(code), 0, 0};
            for (int k = 1; k < 3; ++k) {
                const int d = i + 1 < cps.size() ? HexDigit(cps[i + 1]) : -1;
                if (d < 0) break;
                digits[k] = d;
                ++i;
            }
            FormattedRun &r = style();
            for (int k = 0; k < 3; ++k) r.color[static_cast<std::size_t>(k)] = static_cast<float>(digits[k]) / 15.0f;
            r.colored = true;
            continue;
        }
        switch (std::tolower(static_cast<int>(code))) {
        case 'o': style().bold = true; break;
        case 'i': style().italic = true; break;
        case 's': style().shadow = true; break;
        case 'w': style().width = RaceHudWideMetricScale; break;
        case 'n': style().width = RaceHudNarrowMetricScale; break;
        case 'm': style().width = 1.0f; break;
        case 't': upper = true; break;
        case 'g': style().colored = false; break;
        case 'z': { FormattedRun &r = style(); r = FormattedRun{}; upper = false; break; }
        case '<': stack.push_back(runs.back()); break;
        case '>':
            if (!stack.empty()) { FormattedRun saved = stack.back(); stack.pop_back(); FormattedRun &r = style(); saved.characters.clear(); r = saved; }
            break;
        case 'l': case 'h': case 'p':
            // [address] after the code is not shown.
            if (i + 1 < cps.size() && cps[i + 1] == '[')
                while (i + 1 < cps.size() && cps[++i] != ']') {}
            break;
        default: break;
        }
    }
    return runs;
}

}  // namespace

void Renderer::DrawHudQuadCorners(const std::array<std::array<float, 2>, 4> &corners,
                                  float u0, float v0, float u1, float v1,
                                  const float *color, std::uint32_t texture, bool font,
                                  int framebufferWidth, int framebufferHeight) {
    // corners: top left, bottom left, bottom right, top right, in pixels.
    auto ndc = [&](const std::array<float, 2> &p) {
        return std::array<float, 2>{{2.0f * p[0] / framebufferWidth - 1.0f,
                                     1.0f - 2.0f * p[1] / framebufferHeight}};
    };
    const auto tl = ndc(corners[0]), bl = ndc(corners[1]), br = ndc(corners[2]), tr = ndc(corners[3]);
    const std::array<HudVertex, 6> vertices{{
            {{tl[0], tl[1]}, {u0, v0}}, {{bl[0], bl[1]}, {u0, v1}}, {{br[0], br[1]}, {u1, v1}},
            {{tl[0], tl[1]}, {u0, v0}}, {{br[0], br[1]}, {u1, v1}}, {{tr[0], tr[1]}, {u1, v0}},
    }};
    vk::DrawState &ds = MainState();
    const vk::RingSpan stream = ds.Stream(vertices.data(), sizeof(vertices));
    ds.Vertices() = hud_.vertexInput;
    ds.Vertices().Binding(0u, stream.buffer, stream.offset, sizeof(HudVertex));
    ds.SetFloats(hudProgram_.colorSlot, color, 4u, 1);
    ds.Set(hudProgram_.sizeSlot, 1.0f, 1.0f);
    ds.Set(hudProgram_.radiusSlot, 0.0f);
    ds.Set(hudProgram_.hasTextureSlot, texture != 0u ? true : false);
    ds.Set(hudProgram_.fontSupersampleSlot, font);
    ds.SetTexture(hudProgram_.textureSlot, texture);
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    ds.Draw(6u);
}

void Renderer::DrawOverlays(int width, int height) {
    if (overlays_.empty() || !hudProgram_.program || width <= 0 || height <= 0) return;
    const StaticSolidArchiveControlNode *font = nullptr;
    for (const StaticSolidArchiveControlNode &candidate : raceHudControlModel_.Nodes())
        if (candidate.classId == TMNF_CLASS_CPlugFontBitmap && candidate.hasFontMetrics &&
            candidate.fontGlyphs.size() >= 1000u && candidate.fontBase != 0u) {
            font = &candidate;
            break;
        }
    vk::DrawState &ds = MainState();
    ds.DepthTest(false);
    ds.CullEnable(false);
    ds.BlendEnable(true);
    ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
    ds.UseProgram(hudProgram_.program.get());
    const float unit = RaceHudInterfaceUnit(height);
    for (const Overlay &given : overlays_) {
        if (given.color[3] <= 0.0f) continue;
        Overlay t = given;
        if (t.anchor != 0) {
            // Where its point shows in this frame (the camera just drawn), in interface units.
            if (t.anchor == 2 && !overlayCar_) continue;
            const glm::vec3 point = t.anchor == 2 ? *overlayCar_ + t.world : t.world;
            const auto pixel = ProjectToLastFrame(point);
            if (!pixel) continue;
            t.x += (0.5f * static_cast<float>(width) - pixel->x) / unit;
            t.y += (0.5f * static_cast<float>(height) - pixel->y) / unit;
        }
        const float c = std::cos(t.rotation), s = std::sin(t.rotation);
        // The control's 2D simi (CControlEffectSimi 0x78bf40) turns, then
        // scales along the interface axes, then moves:
        //   x' = sx (cos r x - sin r y) + tx,  y' = sy (sin r x + cos r y) + ty.
        auto toScreen = [&](float lx, float ly) {
            const float ix = t.scaleX * (c * lx - s * ly) + t.x;
            const float iy = t.scaleY * (s * lx + c * ly) + t.y;
            return std::array<float, 2>{{0.5f * width - ix * unit, 0.5f * height - iy * unit}};
        };
        if (t.image != 0u) {
            // CControlQuad 0x76a060 with no authored size: the bitmap's
            // longest side is 0.5 units, the other in proportion, centred.
            const auto found = overlayImages_.find(t.image);
            if (found == overlayImages_.end()) continue;
            const OverlayImage &im = found->second;
            const float longest = static_cast<float>(std::max(im.width, im.height));
            const float hw = 0.25f * static_cast<float>(im.width) / longest;
            const float hh = 0.25f * static_cast<float>(im.height) / longest;
            const float ax = t.centered ? 0.0f : -hw;
            // Interface x points left: the picture's left edge is at +hw.
            DrawHudQuadCorners({toScreen(hw - ax, hh), toScreen(hw - ax, -hh), toScreen(-hw - ax, -hh),
                                toScreen(-hw - ax, hh)},
                               0.0f, 0.0f, 1.0f, 1.0f, t.color.data(), im.texture, false, width, height);
            continue;
        }
        if (font == nullptr) continue;
        const float px = t.height * unit;                       // font height in pixels
        const float sy = px / static_cast<float>(font->fontBase);
        const auto runs = ParseTrackManiaText(t.text);
        // Lay the line out in text space (x right, y down from the baseline's top).
        struct Placed { const StaticSolidArchiveFontGlyph *g; float x0, x1, y0, y1; float shear; const FormattedRun *run; };
        std::vector<Placed> placed;
        float pen = 0.0f, top = 0.0f, bottom = 0.0f;
        for (const FormattedRun &run : runs) {
            const float sx = sy * t.widthRatio * run.width * (run.bold ? RaceHudBoldMetricScale : 1.0f);
            std::optional<u32> previous;
            for (u32 ch : run.characters) {
                const StaticSolidArchiveFontGlyph *glyph = nullptr;
                u32 index = 0u;
                for (u32 k = 0; k < font->fontGlyphs.size(); ++k)
                    if (font->fontGlyphs[k].character == ch) { glyph = &font->fontGlyphs[k]; index = k; break; }
                if (glyph == nullptr) continue;
                if (previous) {
                    const u32 pair = (*previous << 16u) | index;
                    for (const auto &kern : font->fontKerning)
                        if (kern.pair == pair) { pen += kern.adjustment * sx; break; }
                }
                previous = index;
                const float x0 = pen + glyph->metrics[1] * sx, x1 = pen + glyph->metrics[2] * sx;
                const float y0 = -glyph->metrics[4] * sy, y1 = -glyph->metrics[3] * sy;
                if (ch != ' ' && x1 > x0 && y1 > y0)
                    placed.push_back({glyph, x0, x1, y0, y1, run.italic ? 0.2f * px : 0.0f, &run});
                top = std::min(top, y0);
                bottom = std::max(bottom, y1);
                pen += glyph->metrics[0] * sx;
            }
        }
        // Anchor: the line's centre (centered) or its left middle. The text
        // runs toward the interface's -x (its x axis points left, y up).
        const float ox = t.centered ? 0.5f * pen : 0.0f, oy = 0.5f * (top + bottom);
        auto place = [&](float x, float y) { return toScreen(-(x - ox) / unit, -(y - oy) / unit); };
        const float shadowOffset = RaceHudTextShadowOffset(t.height, unit);
        for (const Placed &q : placed) {
            const float *rgb = q.run->colored ? q.run->color.data() : t.color.data();
            const float color[4]{rgb[0], rgb[1], rgb[2], t.color[3]};
            const std::uint32_t texture = q.g->page < sceneTextures_.unitedFontTextures.size()
                    ? sceneTextures_.unitedFontTextures[q.g->page] : 0u;
            const float u0 = q.g->textureRect[0], v0 = 1.0f - q.g->textureRect[1];
            const float u1 = q.g->textureRect[2], v1 = 1.0f - q.g->textureRect[3];
            if (q.run->shadow) {
                const float shade = (rgb[0] >= 0.5f || rgb[1] >= 0.5f || rgb[2] >= 0.5f) ? 0.0f : 1.0f;
                const float shadowColor[4]{shade, shade, shade, t.color[3]};
                const float d = shadowOffset;
                DrawHudQuadCorners({place(q.x0 + q.shear + d, q.y0 + d), place(q.x0 + d, q.y1 + d),
                                    place(q.x1 + d, q.y1 + d), place(q.x1 + q.shear + d, q.y0 + d)},
                                   u0, v0, u1, v1, shadowColor, texture, true, width, height);
            }
            DrawHudQuadCorners({place(q.x0 + q.shear, q.y0), place(q.x0, q.y1), place(q.x1, q.y1),
                                place(q.x1 + q.shear, q.y0)},
                               u0, v0, u1, v1, color, texture, true, width, height);
        }
    }
}

std::uint32_t Renderer::AddOverlayImage(const std::uint8_t *rgba, std::uint32_t width, std::uint32_t height) {
    if (rgba == nullptr || width == 0u || height == 0u || !gpu_) return 0u;
    vk::ImageDesc desc;
    desc.width = width;
    desc.height = height;
    desc.mipLevels = 1u;
    for (std::uint32_t side = std::max(width, height); side > 1u; side >>= 1u) ++desc.mipLevels;
    const vk::TextureId texture = gpu_->CreateTexture(desc, "overlay image");
    gpu_->Upload(texture, 0u, 0u, 0u, 0u, width, height, rgba, static_cast<std::size_t>(width) * height * 4u);
    gpu_->GenerateMipmaps(texture);
    const std::uint32_t id = nextOverlayImage_++;
    overlayImages_[id] = {texture, width, height};
    return id;
}

void Renderer::RemoveOverlayImage(std::uint32_t image) {
    const auto found = overlayImages_.find(image);
    if (found == overlayImages_.end()) return;
    gpu_->DestroyTexture(found->second.texture);
    overlayImages_.erase(found);
}

}  // namespace foreverviewer
