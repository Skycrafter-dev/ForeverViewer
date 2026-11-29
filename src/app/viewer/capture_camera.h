#pragma once

#include "app/viewer/render_camera.h"
#include <algorithm>
#include <cmath>
#include <istream>

namespace foreverviewer {

// Diagnostic-only transport of native camera telemetry. Never adjusts the
// simulation, camera controller history, particles or ordinary playback.
inline std::optional<std::array<float,13>> ReadCaptureCamera(std::istream &stream) {
    std::array<float,13> values;
    for (auto &value : values) if (!(stream >> value) || !std::isfinite(value)) return {};
    stream >> std::ws;
    if (!stream.eof() || values[12] <= 0 || values[12] >= 180) return {};
    return values;
}

inline void ApplyCaptureCamera(RenderCameraOutput &camera, const std::array<float,13> &values) {
    camera.transform.position = {values[0],values[1],values[2]};
    std::array<float,9> basis;
    std::copy_n(values.begin()+3,9,basis.begin());
    camera.nativeBasis = basis;
    camera.lens.fieldOfViewDegrees = values[12];
}

} // namespace foreverviewer
