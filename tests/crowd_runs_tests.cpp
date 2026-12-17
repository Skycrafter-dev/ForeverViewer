// The crowd's packed runs (app/viewer/crowd/crowd_runs.h): every pose
// packed comes back within the format's steps, runs share the base run's
// samples up to where they differ, a file reads back as written, and
// malformed runs are refused.

#include "app/viewer/crowd/crowd_runs.h"

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

namespace {

int failures = 0;

void Check(bool condition, const std::string &what) {
    if (condition) return;
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    ++failures;
}

using foreverviewer::CrowdRunPoses;
using foreverviewer::CrowdRuns;

// The decoded pose of run r, sample i.
void Decoded(const CrowdRuns &pack, std::uint32_t run, std::uint32_t i, glm::vec3 *position, glm::quat *rotation,
             float *brake) {
    const std::uint32_t first = pack.words[pack.tableWord + run * 2u];
    const std::uint32_t at = i < first ? i * 4u : pack.words[pack.tableWord + run * 2u + 1u] + (i - first) * 4u;
    foreverviewer::CrowdRunsDecode(pack, &pack.words[at], position, rotation, brake);
}

}  // namespace

int main() {
    std::mt19937 random(12345u);
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
    // Runs: the base, then runs that follow it for a while and then wander
    // (some far: hundreds of metres below the track), one shorter run.
    const std::uint32_t samples = 200u;
    std::vector<CrowdRunPoses> runs(40u);
    for (std::uint32_t i = 0u; i < samples; ++i) {
        const float t = static_cast<float>(i) * 0.1f;
        runs[0].push_back({glm::vec3(100.0f + 30.0f * t, 20.0f + std::sin(t), 300.0f - 10.0f * t),
                           glm::angleAxis(0.3f * t, glm::normalize(glm::vec3(0.1f, 1.0f, 0.2f))), (i / 7u) % 2u == 0u ? 0.0f : 1.0f});
    }
    for (std::size_t r = 1u; r < runs.size(); ++r) {
        const std::uint32_t split = static_cast<std::uint32_t>(r * 4u) % samples;
        const std::uint32_t length = r == 7u ? samples / 2u : samples;
        for (std::uint32_t i = 0u; i < length; ++i) {
            auto pose = runs[0][i];
            if (i >= split) {
                pose.position += glm::vec3(unit(random), unit(random), unit(random)) * static_cast<float>(i - split);
                if (r % 5u == 0u) pose.position.y -= 3.0f * static_cast<float>(i - split);
                pose.rotation = glm::normalize(glm::quat(unit(random), unit(random), unit(random), unit(random)));
                pose.brake = 0.5f * (unit(random) + 1.0f);
            }
            runs[r].push_back(pose);
        }
    }
    const CrowdRuns pack = foreverviewer::CrowdRunsPack(runs, 100u);
    std::string error;
    Check(foreverviewer::CrowdRunsValid(pack, &error), "packed runs are valid: " + error);
    Check(pack.runs == runs.size() && pack.samples == samples && pack.stepMs == 100u, "the header");
    // Within half a position step per axis (and the frame holding every
    // pose), rotations within the 20-bit steps (as an angle).
    float worstPosition = 0.0f, worstAngle = 0.0f, worstBrake = 0.0f;
    for (std::uint32_t r = 0u; r < pack.runs; ++r)
        for (std::uint32_t i = 0u; i < pack.samples; ++i) {
            const auto &truth = runs[r][std::min<std::size_t>(i, runs[r].size() - 1u)];
            glm::vec3 position;
            glm::quat rotation;
            float brake = 0.0f;
            Decoded(pack, r, i, &position, &rotation, &brake);
            worstBrake = std::max(worstBrake, std::abs(brake - truth.brake));
            const glm::vec3 error3 = glm::abs(position - truth.position);
            worstPosition = std::max({worstPosition, error3.x, error3.y, error3.z});
            // (The angle between them, in double: acos near 1 is too coarse in float.)
            const glm::dquat a = glm::normalize(glm::dquat(truth.rotation)), b = glm::normalize(glm::dquat(rotation));
            const glm::dquat d = glm::conjugate(a) * b;
            const double angle = 2.0 * std::atan2(glm::length(glm::dvec3(d.x, d.y, d.z)), std::abs(d.w));
            worstAngle = std::max(worstAngle, static_cast<float>(angle));
        }
    // (Float rounding of origin + n * scale adds a little to half a step.)
    Check(worstPosition <= pack.scale * 0.5f + 1.0e-4f,
          "positions within half a step (" + std::to_string(worstPosition) + " m, step " + std::to_string(pack.scale) + ")");
    Check(worstAngle < 1.0e-5f, "rotations within the steps (" + std::to_string(worstAngle) + " rad)");
    Check(worstBrake <= 0.5f / 7.0f + 1.0e-6f, "brake inputs within half a seventh (" + std::to_string(worstBrake) + ")");
    // Run 0 is stored whole; a run starts its own samples where it differs.
    Check(pack.words[pack.tableWord] == pack.samples, "the base run has no own samples");
    for (std::uint32_t r = 1u; r < pack.runs; ++r) {
        const std::uint32_t split = (r * 4u) % samples;
        const std::uint32_t first = pack.words[pack.tableWord + r * 2u];
        Check(first == split, "run " + std::to_string(r) + " shares the base up to where it differs");
    }
    // A file reads back as written.
    const std::string path = (std::filesystem::temp_directory_path() / "crowd_runs_tests.fvcp").string();
    Check(foreverviewer::CrowdRunsWrite(path, pack, &error), "written: " + error);
    CrowdRuns read;
    Check(foreverviewer::CrowdRunsRead(path, &read, &error), "read: " + error);
    Check(read.words == pack.words && read.runs == pack.runs && read.samples == pack.samples &&
                  read.tableWord == pack.tableWord && read.origin == pack.origin && read.scale == pack.scale,
          "read back as written");
    // A truncated file is refused.
    std::filesystem::resize_file(path, std::filesystem::file_size(path) - 4u);
    Check(!foreverviewer::CrowdRunsRead(path, &read, &error), "a truncated file is refused");
    std::filesystem::remove(path);
    // Malformed runs are refused.
    CrowdRuns bad = pack;
    bad.words[bad.tableWord + 3u] = static_cast<std::uint32_t>(bad.words.size());
    Check(!foreverviewer::CrowdRunsValid(bad), "a run's samples past the words are refused");
    bad = pack;
    bad.words[bad.tableWord + 2u] = bad.samples + 1u;
    Check(!foreverviewer::CrowdRunsValid(bad), "a run starting past its samples is refused");
    bad = pack;
    bad.stepMs = 15u;
    Check(!foreverviewer::CrowdRunsValid(bad), "a step that is not a multiple of 10 ms is refused");
    bad = pack;
    bad.words.resize(bad.tableWord);
    Check(!foreverviewer::CrowdRunsValid(bad), "a missing run table is refused");
    Check(!foreverviewer::CrowdRunsValid(CrowdRuns{}), "no runs are refused");
    if (failures == 0) std::printf("crowd runs: ok (positions within %.3f mm, rotations within %.2g rad)\n",
                                   worstPosition * 1000.0f, worstAngle);
    return failures == 0 ? 0 : 1;
}
