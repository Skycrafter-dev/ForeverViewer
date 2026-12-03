#pragma once

// What the renderer reads from the installed game besides the scene itself:
// files inside its packs, the SceneFx Colors effect, the race HUD's control
// layout, the light-map mood and directional light, projector and mood
// light colors, the cached light maps, and the game's videos.

#include "app/assets/game_files.h"
#include "app/viewer/renderer.h"
#include "app/viewer/video_playback.h"
#include "format/effects/colors_gbx_reader.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace foreverviewer {

// How a scene's blocks pack into its light-map atlas, which a cached light
// map must match.
struct LightMapPackingFingerprint {
    std::uint32_t columns = 0u;
    std::uint32_t rows = 0u;
    std::uint32_t ordinaryBlocks = 0u;
    std::uint32_t packedWidth = 0u;
    std::uint32_t packedHeight = 0u;
};

std::uint32_t VideoClockMilliseconds();
// A game file's video: streamed from disk when the provider has it there,
// else decoded from its bytes.
std::shared_ptr<VideoPlayback> OpenGameVideo(const assets::GameFile &file, std::string *error);
bool ExtractInstalledPackFile(const assets::Provider &files,
                              const char *packName,
                              const char *plainPath,
                              std::vector<unsigned char> *output);
bool LoadInstalledColorsEffect(
        const assets::Provider &files,
        forevervalidator::effects::GameInterfaceSceneFxArchive *sceneFx,
        forevervalidator::effects::ColorsConfig *colors,
        std::optional<std::vector<std::uint32_t>> *materialDeviceWords,
        std::string *error);
bool LoadInstalledRaceHudControlModel(
        const assets::Provider &files,
        StaticSolidArchiveControlModel *output,
        std::array<float, 2> *masterTextScaleOut,
        std::string *error);
bool ExtractInstalledLightMapMood(
        const assets::Provider &files,
        const std::string &packName,
        const std::string &mood,
        std::vector<unsigned char> *output);
bool ExtractInstalledDirectionalSceneLight(
        const assets::Provider &files,
        const std::string &environment,
        const std::string &mood,
        std::vector<unsigned char> *output);
void ApplyInstalledProjectorLightColors(
        vk::Gpu &gpu,
        forevervalidator::experimental::PhysicsSandboxRenderScene *scene,
        const assets::Provider &files,
        const std::string &environment,
        const assets::GameFile &moodDirectory,
        const std::vector<GameSkinImageRemap> &moodImageRemaps);
void ApplyInstalledMoodLightRemapping(
        forevervalidator::experimental::PhysicsSandboxRenderScene *scene,
        const assets::Provider &files,
        const std::string &packName,
        const std::string &environment,
        const std::string &mood);
std::string DecodeUrlFileComponent(const std::string &encoded);
std::string LowerAscii(std::string value);
std::uint32_t LightMapQualitySize(std::uint32_t quality);
LightMapPackingFingerprint SceneLightMapPackingFingerprint(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene);
bool LightMapCacheMatches(
        const assets::GameFile &archive,
        const LightMapPackingFingerprint &fingerprint,
        const std::string &challengeUid,
        const std::string &mood,
        std::uint32_t atlasSize);
std::string SpecializedBaseMapName(const std::string &mapName);
assets::GameFile FindInstalledLightMap(
        const assets::Provider &files,
        const std::string &mapName,
        const std::string &mapAuthor,
        const std::string &challengeUid,
        const std::string &mood,
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        std::uint32_t atlasSize);
assets::GameFile InstalledPath(const assets::Provider &files,
                               const std::string &logicalPath);

}  // namespace foreverviewer
