// A crowd's runs (embed.h): packing, files and checks, on the renderer's
// packed runs (app/viewer/crowd/crowd_runs.h).

#include <foreverviewer/embed.h>

#include "app/embed/embed_internal.h"
#include "app/viewer/crowd/crowd_runs.h"

#include <utility>

namespace foreverviewer::embed {

namespace {

CrowdRuns FromRenderer(::foreverviewer::CrowdRuns runs) {
    CrowdRuns result;
    result.runs = runs.runs;
    result.samples = runs.samples;
    result.stepMs = runs.stepMs;
    result.tableWord = runs.tableWord;
    result.origin = {runs.origin.x, runs.origin.y, runs.origin.z};
    result.scale = runs.scale;
    result.words = std::move(runs.words);
    return result;
}

}  // namespace

::foreverviewer::CrowdRuns CrowdRunsToRenderer(CrowdRuns runs) {
    ::foreverviewer::CrowdRuns result;
    result.runs = runs.runs;
    result.samples = runs.samples;
    result.stepMs = runs.stepMs;
    result.tableWord = runs.tableWord;
    result.origin = glm::vec3(runs.origin.x, runs.origin.y, runs.origin.z);
    result.scale = runs.scale;
    result.words = std::move(runs.words);
    return result;
}

CrowdRuns PackCrowdRuns(const std::vector<std::vector<GhostPose>> &runs, std::uint32_t stepMs) {
    std::vector<::foreverviewer::CrowdRunPoses> poses(runs.size());
    for (std::size_t run = 0u; run < runs.size(); ++run) {
        poses[run].reserve(runs[run].size());
        for (const GhostPose &pose : runs[run])
            poses[run].push_back({glm::vec3(pose.position.x, pose.position.y, pose.position.z),
                                  glm::quat(pose.rotation.w, pose.rotation.x, pose.rotation.y, pose.rotation.z), pose.brake});
    }
    return FromRenderer(::foreverviewer::CrowdRunsPack(poses, stepMs));
}

bool ValidCrowdRuns(const CrowdRuns &runs, std::string *error) {
    return ::foreverviewer::CrowdRunsValid(runs, error);
}

bool ReadCrowdRuns(const std::string &path, CrowdRuns *runs, std::string *error) {
    ::foreverviewer::CrowdRuns read;
    if (!::foreverviewer::CrowdRunsRead(path, &read, error)) return false;
    *runs = FromRenderer(std::move(read));
    return true;
}

bool WriteCrowdRuns(const std::string &path, const CrowdRuns &runs, std::string *error) {
    return ::foreverviewer::CrowdRunsValid(runs, error) && ::foreverviewer::CrowdRunsWrite(path, runs, error);
}

}  // namespace foreverviewer::embed
