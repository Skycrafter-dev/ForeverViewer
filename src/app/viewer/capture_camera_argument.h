#pragma once

#include "app/viewer/render_camera.h"
#include "app/viewer/capture_camera.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <locale>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace foreverviewer {

// Native telemetry order: FOV, position, then the three retained basis vectors.
// Keep raw matrix words: a quaternion round trip would alter the reference.
inline std::optional<RenderCameraOutput> ParseCaptureCameraArgument(const std::string &text) {
    std::istringstream input(text);
    input.imbue(std::locale::classic());
    std::array<float, 13> values;
    for (auto &value : values) if (!(input >> value) || !std::isfinite(value)) return {};
    input >> std::ws;
    if (!input.eof() || values[0] < 15.0f || values[0] > 150.0f) return {};
    RenderCameraOutput result;
    result.lens.fieldOfViewDegrees = values[0];
    result.transform.position = {values[1], values[2], values[3]};
    result.nativeBasis.emplace();
    std::copy(values.begin() + 4, values.end(), result.nativeBasis->begin());
    return result;
}

// Keep both historical transports: inline FOV-first, file FOV-last. A valid
// inline pose wins; the explicit file option also handles numeric filenames.
inline std::optional<RenderCameraOutput> ReadCaptureCameraArgument(
        const std::string &text, bool fileOnly = false) {
    if (!fileOnly) {
        if (auto camera = ParseCaptureCameraArgument(text)) return camera;
    }
    std::ifstream input(text);
    input.imbue(std::locale::classic());
    const auto values = ReadCaptureCamera(input);
    if (!values) return {};
    RenderCameraOutput camera;
    ApplyCaptureCamera(camera, *values);
    return camera;
}

inline void ApplyCaptureCamera(RenderCameraOutput &camera, const RenderCameraOutput &pose) {
    camera.transform.position = pose.transform.position;
    camera.nativeBasis = pose.nativeBasis;
    camera.lens.fieldOfViewDegrees = pose.lens.fieldOfViewDegrees;
}

using CaptureCameraHistory = std::vector<std::pair<std::int64_t, RenderCameraOutput>>;

// Diagnostic transport: one race-clock sample per line, followed by the
// existing FOV-first pose format. Do not invent interpolated native samples.
inline std::optional<CaptureCameraHistory> ReadCaptureCameraHistory(std::istream &input) {
    CaptureCameraHistory history;
    for (std::string line; std::getline(input, line);) {
        std::istringstream row(line);
        row.imbue(std::locale::classic());
        row >> std::ws;
        if (row.eof()) continue;
        std::int64_t time;
        if (!(row >> time) || (!history.empty() && time < history.back().first)) return {};
        std::string pose;
        std::getline(row, pose);
        const auto camera = ParseCaptureCameraArgument(pose);
        if (!camera) return {};
        history.emplace_back(time, *camera);
    }
    if (input.bad() || history.empty()) return {};
    return history;
}

// The latest sample at or before raceTime holds until the next one; with
// exact, a sample only applies at its own time (other frames keep their own
// camera, as a capture that switched cameras for those frames only).
inline void ApplyCaptureCameraHistory(RenderCameraOutput &camera,
        const CaptureCameraHistory &history, std::int64_t raceTime, bool exact = false) {
    const auto sample = std::upper_bound(history.begin(), history.end(), raceTime,
            [](std::int64_t time, const auto &entry) { return time < entry.first; });
    if (sample == history.begin()) return;
    if (exact && std::prev(sample)->first != raceTime) return;
    ApplyCaptureCamera(camera, std::prev(sample)->second);
}

} // namespace foreverviewer
