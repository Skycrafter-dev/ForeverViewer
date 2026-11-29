#pragma once

namespace foreverviewer {

struct NativeDirectionalPresentation {
    bool flare = false;
    bool body = false;
};

constexpr NativeDirectionalPresentation NativeDirectionalPresentationFor(
        unsigned phase, bool moonDominant, bool hasSunBitmap, bool hasMoonBitmap) {
    // CMotionManagerWeathers::UpdateAsync, light flags 0x10 and 0x20.
    return {phase != 0u && !moonDominant && hasSunBitmap,
            phase == 0u && moonDominant && hasMoonBitmap};
}

} // namespace foreverviewer
