#pragma once

// What uploading a scene carries from one of its stages to the next: the
// caller's request, the system's display settings and the mood's lighting,
// sky and images the materials read.

#include "app/assets/game_files.h"
#include "app/vk/load_profile.h"
#include "engine/game/game_skin_image_remap.h"
#include "engine/game/material_render_definition.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/config/light_map_mood_gbx_reader.h"
#include "format/config/system_config_display_gbx_reader.h"
#include "format/config/weather_light_gbx_reader.h"
#include "format/pack/block_info_catalog/decoration_mood_lighting.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace foreverviewer {

struct SceneUpload {
    // The request (Renderer::UploadScene's arguments).
    forevervalidator::experimental::PhysicsSandboxRenderSceneHandle &scene;
    const assets::Provider &files;
    const std::string &environment;
    const std::string &vehicleEnvironment;
    const std::string &mood;
    const std::string &mapName;
    const std::string &mapAuthor;
    const std::string &challengeUid;
    const std::string &vehicleSkinPath;
    const std::string &ghostVehicleSkinPath;
    const std::string &avatarPath;
    std::string *error;
    LoadMarks &loadMarks;

    // The scene's mood and the game's data.
    std::string moodName{};
    assets::GameFile gameData{};
    std::shared_ptr<forevervalidator::experimental::PhysicsSandboxRenderScene> configuredScene{};
    // The SystemConfig's display settings and the light map's size.
    forevervalidator::config::SystemConfigDisplay systemDisplay{};
    std::uint32_t lightMapAtlasSize = 0u;
    bool forceStandaloneLightMap = false;
    std::uint32_t lightMapMipSkip = 0u;
    // The mood: its environment, directory, decoration mood and lighting,
    // image remaps and references, weather images and clouds, light map.
    const std::string *moodEnvironment = nullptr;
    assets::GameFile moodDirectory{};
    std::string decorationMoodPath{};
    std::vector<unsigned char> decorationMoodBytes{};
    DecorationMoodLighting decorationMood{};
    DecorationMoodDirectionalState directionalState{};
    std::vector<GameSkinImageRemap> moodImageRemaps{};
    GbxBodyReferenceTable moodReferences{};
    bool speedWeatherFamily = false;
    forevervalidator::config::WeatherLightImages weatherImages{};
    std::optional<MaterialRenderBitmapDefinition> moodCloudBitmap{};
    std::vector<unsigned char> defaultFlareBytes{};
    forevervalidator::config::LightMapMood lightMapMood{};
    assets::GameFile interfaceDirectory{};
};

}  // namespace foreverviewer
