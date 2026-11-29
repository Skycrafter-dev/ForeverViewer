#pragma once

namespace foreverviewer {

constexpr float RaceHudInterfaceUnit(int height) {
    return static_cast<float>(height) * (2.0f / 3.0f);
}

constexpr float RaceHudInterfaceHalfWidth(int width, int height) {
    return static_cast<float>(width) /
            (2.0f * RaceHudInterfaceUnit(height));
}

constexpr float RaceHudAdaptedWidth(float authoredWidth,
                                    int width, int height) {
    return authoredWidth * RaceHudInterfaceUnit(height) *
            RaceHudInterfaceHalfWidth(width, height);
}

constexpr float RaceHudAuthoredHeight(float authoredHeight, int height) {
    return authoredHeight * RaceHudInterfaceUnit(height);
}

constexpr float RaceHudTextShadowOffset(float authoredTextScale,
                                        float interfaceUnit) {
    // CPlugFontBitmap::CreateVisual scales its shadow displacement by this
    // authored font-height fraction. Native timer event 2650 resolves it to
    // 2.1312 physical pixels at 960p (0.1 * 640 * 0.033300001...).
    return authoredTextScale * interfaceUnit * 0.0333000011742115f;
}

// Native United-font events 2659 and 2665 retain the D3D9 interface
// viewport's (+0.5,+0.5) physical-pixel origin after their decoded control
// transforms. GL uses an integral viewport, so bitmap text carries it in the
// submitted geometry just like authored plate quads.
inline constexpr float RaceHudBitmapTextRasterOffset = 0.5f;

constexpr float RaceHudShadowedTextWidth(float faceWidth, float shadowOffset) {
    // Named TextRaceChrono visuals align the whole run, including the final
    // shadow extension, rather than adding a shadow margin to every glyph.
    return faceWidth > 0.0f ? faceWidth + shadowOffset : 0.0f;
}

constexpr float RaceHudShadowedTextCenterOffset(
        float textBottom, float textTop, float metricScale, float shadowOffset) {
    return (textBottom + textTop) * metricScale * 0.5f - shadowOffset * 0.5f;
}

constexpr float RaceHudShadowedVerticalAlignmentOffset(
        unsigned verticalAlignment, float faceOffset,
        bool hasShadow, float shadowOffset) {
    // VCenter2 centers the complete generated visual. The shadow extends the
    // face downward, so the face origin moves upward by half its displacement.
    return verticalAlignment == 4u && hasShadow
            ? faceOffset - shadowOffset * 0.5f : faceOffset;
}

constexpr float RaceHudAlignedTextStart(
        float anchor, float textWidth, unsigned horizontalAlignment) {
    // CControlBase horizontal alignment enum recovered from the installed
    // race HUD: 0=left, 1=HCenter, 2=right. The serialized anchor is the
    // control transform; text width is applied afterwards by
    // CPlugTreeGenText::GenerateTreeMonoLine.
    switch (horizontalAlignment) {
    case 0u: return anchor;
    case 1u: return anchor - textWidth * 0.5f;
    case 2u: return anchor - textWidth;
    default: return anchor;
    }
}

constexpr float RaceHudTextVerticalMetricOffset(
        unsigned verticalAlignment, float fontAscent,
        float textBottom, float textTop, float metricScale,
        bool hasAlignmentRect, float alignmentBottom, float alignmentTop,
        float authoredFontHeight) {
    // CPlugTreeGenText::GenerateTreeMonoLine vertical alignment enum:
    // 0=top, 1=half ascent, 2=bottom, 4=VCenter2. VCenter2 uses the
    // font alignment rectangle when present and otherwise the glyph bounds.
    if (verticalAlignment == 1u) {
        return fontAscent * metricScale * 0.5f;
    }
    if (textBottom > textTop) return 0.0f;
    if (verticalAlignment == 0u) return textTop * metricScale;
    if (verticalAlignment == 2u) return textBottom * metricScale;
    if (verticalAlignment == 4u && hasAlignmentRect &&
        alignmentTop >= alignmentBottom) {
        return (alignmentBottom + alignmentTop) * authoredFontHeight * 0.5f;
    }
    return (textBottom + textTop) * metricScale * 0.5f;
}

constexpr float NativeRaceHudFontAnisotropy(
        unsigned configuredSamples, float maximumSamples) {
    return static_cast<float>(configuredSamples) < maximumSamples
            ? static_cast<float>(configuredSamples) : maximumSamples;
}

struct RaceHudRasterRect {
    float left;
    float top;
    float width;
    float height;
};

constexpr RaceHudRasterRect RaceHudPlateRasterRect(
        float authoredWidth, float authoredHeight, float interfaceUnit,
        float horizontalScale, float centerX, float centerY) {
    const float width = authoredWidth * interfaceUnit * horizontalScale;
    const float height = authoredHeight * interfaceUnit;
    // Native D3D9 UI vertices are rasterized through DXVK's half-pixel
    // viewport origin. OpenGL uses an integral viewport origin.
    return {centerX - width * 0.5f + 0.5f,
            centerY - height * 0.5f + 0.5f,
            width, height};
}

} // namespace foreverviewer
