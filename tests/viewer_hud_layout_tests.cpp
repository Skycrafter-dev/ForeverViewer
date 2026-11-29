#include "app/viewer/hud_layout.h"

#include <cmath>
#include <iostream>
#include <utility>

namespace {

bool Near(float actual, float expected, float tolerance = 0.001f) {
    return std::fabs(actual - expected) <= tolerance;
}

bool Check(bool condition, const char *message) {
    if (!condition) {
        std::cerr << message << '\n';
    }
    return condition;
}

bool CheckRect(const foreverviewer::RaceHudRasterRect &rect,
               float left, float top, float width, float height,
               const char *message) {
    return Check(Near(rect.left, left) && Near(rect.top, top) &&
                         Near(rect.width, width) &&
                         Near(rect.height, height),
                 message);
}

bool TestRaceHudNativeAnchorsAcrossAspects() {
    using foreverviewer::RaceHudInterfaceHalfWidth;
    using foreverviewer::RaceHudInterfaceUnit;
    using foreverviewer::RaceHudPlateRasterRect;

    const auto timer1280 = RaceHudPlateRasterRect(
            0.41625f, 0.26f, RaceHudInterfaceUnit(960),
            RaceHudInterfaceHalfWidth(1280, 960), 640.0f, 960.0f);
    const auto speed1280 = RaceHudPlateRasterRect(
            0.3225f, 0.135f, RaceHudInterfaceUnit(960),
            RaceHudInterfaceHalfWidth(1280, 960), 1260.0f, 920.0f);
    const auto challenge1280 = RaceHudPlateRasterRect(
            0.3225f, 0.119375f, RaceHudInterfaceUnit(960),
            RaceHudInterfaceHalfWidth(1280, 960), 1180.0f, 45.0f);

    const auto timer1920 = RaceHudPlateRasterRect(
            0.41625f, 0.26f, RaceHudInterfaceUnit(1080),
            RaceHudInterfaceHalfWidth(1920, 1080), 960.0f, 1080.0f);
    const auto speed1920 = RaceHudPlateRasterRect(
            0.3225f, 0.135f, RaceHudInterfaceUnit(1080),
            RaceHudInterfaceHalfWidth(1920, 1080), 1890.0f, 1035.0f);
    const auto challenge1920 = RaceHudPlateRasterRect(
            0.3225f, 0.119375f, RaceHudInterfaceUnit(1080),
            RaceHudInterfaceHalfWidth(1920, 1080), 1770.0f, 50.625f);

    const auto timer2560 = RaceHudPlateRasterRect(
            0.41625f, 0.26f, RaceHudInterfaceUnit(1080),
            RaceHudInterfaceHalfWidth(2560, 1080), 1280.0f, 1080.0f);
    const auto speed2560 = RaceHudPlateRasterRect(
            0.3225f, 0.135f, RaceHudInterfaceUnit(1080),
            RaceHudInterfaceHalfWidth(2560, 1080), 2520.0f, 1035.0f);
    const auto challenge2560 = RaceHudPlateRasterRect(
            0.3225f, 0.119375f, RaceHudInterfaceUnit(1080),
            RaceHudInterfaceHalfWidth(2560, 1080), 2360.0f, 50.625f);

    bool okay = true;
    okay &= CheckRect(timer1280, 507.3f, 877.3f, 266.4f, 166.4f,
                      "1280 timer plate anchor changed");
    okay &= CheckRect(speed1280, 1157.3f, 877.3f, 206.4f, 86.4f,
                      "1280 speed plate anchor changed");
    okay &= CheckRect(challenge1280, 1077.3f, 7.3f, 206.4f, 76.4f,
                      "1280 challenge plate anchor changed");
    okay &= CheckRect(timer1920, 760.7f, 986.9f, 399.6f, 187.2f,
                      "1920 timer plate anchor changed");
    okay &= CheckRect(speed1920, 1735.7f, 986.9f, 309.6f, 97.2f,
                      "1920 speed plate anchor changed");
    okay &= CheckRect(challenge1920, 1615.7f, 8.15f, 309.6f, 85.95f,
                      "1920 challenge plate anchor changed");
    okay &= CheckRect(timer2560, 1014.1f, 986.9f, 532.8f, 187.2f,
                      "2560 timer plate anchor changed");
    okay &= CheckRect(speed2560, 2314.1f, 986.9f, 412.8f, 97.2f,
                      "2560 speed plate anchor changed");
    okay &= CheckRect(challenge2560, 2154.1f, 8.15f, 412.8f, 85.95f,
                      "2560 challenge plate anchor changed");
    return okay;
}

bool TestRaceHudNativeTextShadowScale() {
    using foreverviewer::RaceHudInterfaceHalfWidth;
    using foreverviewer::RaceHudInterfaceUnit;
    using foreverviewer::RaceHudTextShadowOffset;

    const float offset960 = RaceHudTextShadowOffset(
            0.1f, RaceHudInterfaceUnit(960));
    const float offset1080 = RaceHudTextShadowOffset(
            0.1f, RaceHudInterfaceUnit(1080));
    return Check(Near(offset960, 2.1312f, 0.0001f),
                 "960p LED shadow displacement changed") &&
            Check(Near(offset1080, 2.3976f, 0.0001f),
                  "1080p LED shadow displacement changed") &&
            Check(Near(offset1080 * RaceHudInterfaceHalfWidth(1920, 1080),
                       3.1968f, 0.0001f),
                  "widescreen LED shadow X adaptation changed");
}

bool TestCountdownAtlasGeometryAcrossAspects() {
    using namespace foreverviewer;
    // Game.pak Quad3/2/1/Go bounds and their shared world-space center.
    constexpr float authoredWidth = 14.0f / 64.0f;
    constexpr float authoredHeight = 15.0f / 64.0f;
    const auto rect = [](int width, int height) {
        const float unit = RaceHudInterfaceUnit(height);
        return RaceHudPlateRasterRect(
                authoredWidth, authoredHeight, unit,
                RaceHudInterfaceHalfWidth(width, height), width * 0.5f,
                height * 0.5f - 7.0f / 128.0f * unit);
    };
    return CheckRect(rect(1280, 960), 570.5f, 370.5f, 140.0f, 150.0f,
                     "4:3 countdown atlas quad changed") &&
            CheckRect(rect(1920, 1080), 855.5f, 416.75f, 210.0f, 168.75f,
                      "16:9 countdown lost native horizontal adaptation") &&
            CheckRect(rect(2560, 1080), 1140.5f, 416.75f, 280.0f, 168.75f,
                      "ultrawide countdown changed its authored Y scale");
}

bool TestRaceHudNativeBitmapTextRasterOrigin() {
    return Check(Near(foreverviewer::RaceHudBitmapTextRasterOffset, 0.5f,
                      1.0e-7f),
                 "United bitmap text lost the native viewport origin");
}

bool TestRaceHudShadowedLedVisualBounds() {
    using namespace foreverviewer;
    // B05 local RACE 0 ms, native draws 6040/6046: decoded LED metrics
    // projected through the captured control matrices and D3D9 viewport.
    const float scale = 0.1f * RaceHudInterfaceUnit(960) / 4325.0f;
    const float shadow = RaceHudTextShadowOffset(0.1f, RaceHudInterfaceUnit(960));
    const float speedWidth = RaceHudShadowedTextWidth(1920.0f * scale, shadow);
    const float timerWidth = RaceHudShadowedTextWidth(11136.0f * scale, shadow);
    bool okay = Check(Near(RaceHudAlignedTextStart(1270.0f, speedWidth, 2u) +
                                  RaceHudBitmapTextRasterOffset, 1239.957245f),
                      "speed face does not match the native shadowed visual") &&
            Check(Near(RaceHudAlignedTextStart(640.0f, timerWidth, 1u) +
                               RaceHudBitmapTextRasterOffset, 557.040871f),
                  "timer run does not match the native shadowed visual") &&
            Check(Near(940.0f + RaceHudShadowedTextCenterOffset(
                               0.0f, 3968.0f, scale, shadow) - 3968.0f * scale +
                               RaceHudBitmapTextRasterOffset, 910.075815f),
                  "LED face vertical bounds omit the native shadow") &&
            Check(Near(RaceHudShadowedTextWidth(0.0f, shadow), 0.0f),
                  "empty LED run gained a shadow margin");
    for (const int height : {720, 960, 1080}) {
        const float unit = RaceHudInterfaceUnit(height);
        const float metricScale = 0.1f * unit / 4325.0f;
        const float offset = RaceHudTextShadowOffset(0.1f, unit);
        for (const float horizontalScale : {1.0f, 1.5f, 2.0f}) {
            const float faceWidth = 11136.0f * metricScale * horizontalScale;
            const float width = RaceHudShadowedTextWidth(
                    faceWidth, offset * horizontalScale);
            okay &= Check(Near(width - faceWidth, offset * horizontalScale),
                          "LED run gained more than one shadow extension");
            const float top = RaceHudShadowedTextCenterOffset(
                    -100.0f, 3868.0f, metricScale, offset) - 3868.0f * metricScale;
            okay &= Check(Near(top + (3968.0f * metricScale + offset) * 0.5f,
                               0.0f),
                          "combined LED face and shadow lost vertical centering");
        }
    }
    return okay;
}

bool TestRaceHudSerializedTextAlignment() {
    using foreverviewer::RaceHudAlignedTextStart;
    using foreverviewer::RaceHudShadowedVerticalAlignmentOffset;
    using foreverviewer::RaceHudTextVerticalMetricOffset;

    bool okay = true;
    okay &= Check(Near(RaceHudAlignedTextStart(635.0f, 98.8722f, 0u),
                       635.0f),
                    "left-aligned entry moved away from its anchor");
    okay &= Check(Near(RaceHudAlignedTextStart(635.0f, 98.8722f, 1u),
                       585.5639f),
                    "HCenter entry did not subtract half its glyph run");
    okay &= Check(Near(RaceHudAlignedTextStart(635.0f, 98.8722f, 2u),
                       536.1278f),
                    "right-aligned entry did not subtract its glyph run");

    constexpr float Scale = 0.01f;
    okay &= Check(Near(RaceHudTextVerticalMetricOffset(
                               0u, 3418.0f, -832.0f, 3136.0f, Scale,
                               false, 0.0f, 0.0f, 38.4f),
                       31.36f),
                    "top vertical alignment changed");
    okay &= Check(Near(RaceHudTextVerticalMetricOffset(
                               1u, 3418.0f, -832.0f, 3136.0f, Scale,
                               false, 0.0f, 0.0f, 38.4f),
                       17.09f),
                    "half-ascent vertical alignment changed");
    okay &= Check(Near(RaceHudTextVerticalMetricOffset(
                               2u, 3418.0f, -832.0f, 3136.0f, Scale,
                               false, 0.0f, 0.0f, 38.4f),
                       -8.32f),
                    "bottom vertical alignment changed");
    okay &= Check(Near(RaceHudTextVerticalMetricOffset(
                               4u, 3418.0f, -832.0f, 3136.0f, Scale,
                               false, 0.0f, 0.0f, 38.4f),
                       11.52f),
                    "VCenter2 fallback did not center the face glyph bounds");
    okay &= Check(Near(RaceHudTextVerticalMetricOffset(
                               4u, 3418.0f, -832.0f, 3136.0f, Scale,
                               true, -0.2f, 0.6f, 38.4f),
                       7.68f),
                    "VCenter2 ignored the authored font alignment rectangle");
    okay &= Check(Near(RaceHudShadowedVerticalAlignmentOffset(
                               4u, 7.68f, true, 1.27872f),
                       7.04064f),
                    "VCenter2 did not center the complete shadowed visual");
    okay &= Check(Near(RaceHudShadowedVerticalAlignmentOffset(
                               0u, 31.36f, true, 1.27872f),
                       31.36f),
                    "top alignment incorrectly included the shadow");
    okay &= Check(Near(RaceHudShadowedVerticalAlignmentOffset(
                               4u, 7.68f, false, 1.27872f),
                       7.68f),
                    "unshadowed VCenter2 text moved");
    return okay;
}

bool TestCheckpointAlignmentAcrossResolutions() {
    using foreverviewer::RaceHudAlignedTextStart;
    using foreverviewer::RaceHudInterfaceUnit;
    using foreverviewer::RaceHudShadowedTextWidth;
    using foreverviewer::RaceHudTextShadowOffset;

    // EntryCheckPointTime resolves to interface X 1/128 after cancelling the
    // dynamic InterfaceRoot translation. Its installed horizontal alignment
    // is HCenter, and the captured native visual includes the final shadow
    // extension in that centered width.
    constexpr float InterfaceAnchor = 1.0f / 128.0f;
    constexpr float FaceWidthAt960 = 98.8722f;
    const auto anchor = [](int width, int height) {
        return static_cast<float>(width) * 0.5f -
                InterfaceAnchor * RaceHudInterfaceUnit(height);
    };
    const auto visualWidth = [](int height) {
        const float interfaceUnit = RaceHudInterfaceUnit(height);
        const float faceWidth = FaceWidthAt960 * interfaceUnit /
                RaceHudInterfaceUnit(960);
        return RaceHudShadowedTextWidth(
                faceWidth, RaceHudTextShadowOffset(0.06f, interfaceUnit));
    };

    bool okay = true;
    for (const auto resolution : {
                 std::pair<int, int>{1280, 960},
                 std::pair<int, int>{1920, 1080},
                 std::pair<int, int>{2560, 1080}}) {
        const float controlAnchor = anchor(resolution.first, resolution.second);
        const float width = visualWidth(resolution.second);
        const float centered = RaceHudAlignedTextStart(
                controlAnchor, width, 1u);
        const float oldRightAligned = RaceHudAlignedTextStart(
                controlAnchor, width, 2u);
        okay &= Check(Near(centered - oldRightAligned, width * 0.5f),
                       "checkpoint alignment error stopped scaling with the "
                       "glyph run");
        okay &= Check(Near(centered + width * 0.5f, controlAnchor),
                       "checkpoint shadowed visual is not centered on its "
                       "archive anchor");
    }
    const float nativeFaceStart = RaceHudAlignedTextStart(
            anchor(1280, 960), visualWidth(960), 1u) +
            foreverviewer::RaceHudBitmapTextRasterOffset;
    okay &= Check(Near(nativeFaceStart, 585.42454f),
                   "checkpoint face does not match captured native geometry");
    return okay;
}

bool TestRaceHudNativeFontAnisotropy() {
    return Check(Near(foreverviewer::NativeRaceHudFontAnisotropy(4u, 16.0f),
                      4.0f, 1.0e-7f),
                 "HUD font lost the installed 4x sampler") &&
            Check(Near(foreverviewer::NativeRaceHudFontAnisotropy(16u, 8.0f),
                       8.0f, 1.0e-7f),
                  "HUD font anisotropy exceeded the device limit");
}

} // namespace

int main() {
    return TestRaceHudNativeAnchorsAcrossAspects() &&
                    TestCountdownAtlasGeometryAcrossAspects() &&
                    TestRaceHudNativeTextShadowScale() &&
                    TestRaceHudNativeBitmapTextRasterOrigin() &&
                    TestRaceHudShadowedLedVisualBounds() &&
                    TestRaceHudSerializedTextAlignment() &&
                    TestCheckpointAlignmentAcrossResolutions() &&
                    TestRaceHudNativeFontAnisotropy()
            ? 0 : 1;
}
