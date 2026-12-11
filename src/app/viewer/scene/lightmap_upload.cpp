#include "app/viewer/installed_user_content.h"
#include "app/viewer/native_lightmap_layout.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/scene/installed_assets.h"
#include "app/viewer/scene/scene_upload.h"
#include "app/viewer/standalone_lightmap_baker.h"
#include "format/config/directional_scene_light_gbx_reader.h"
#include "format/config/light_map_mood_gbx_reader.h"
#include "format/config/points_in_sphere_gbx_reader.h"
#include "format/config/system_config_display_gbx_reader.h"
#include "format/materials/dds_image.h"
#include "format/materials/tga_image.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string_view>
#include <utility>

namespace foreverviewer {


bool Renderer::SceneHasLightMap(const SceneUpload &upload) const {
    const bool standaloneLightMapEnabled =
            upload.systemDisplay.lightMapCompute != 0u || upload.forceStandaloneLightMap;
    return lightMap_.texture != 0u ||
            (upload.lightMapAtlasSize != 0u && standaloneLightMapEnabled && !scene_->preLightCorpuses.empty());
}

// The light map: the installed one for the scene, else baked.
bool Renderer::UploadSceneLightMap(SceneUpload &upload) {
    preLightMappings_ = BuildPreLightMappings(*scene_, upload.lightMapAtlasSize);
    if (lightMap_.texture == 0u && SceneHasLightMap(upload)) {
        StandaloneLightMapBakeOptions bakeOptions;
        bakeOptions.atlasSize = upload.lightMapAtlasSize;
        bakeOptions.shadowMapSize = upload.lightMapAtlasSize;
        bakeOptions.lightMapCompute = upload.systemDisplay.lightMapCompute;
        bakeOptions.sunDirection = {
            mood_.sunDirection[0], mood_.sunDirection[1], mood_.sunDirection[2]};
        bakeOptions.directionalColor = {
            mood_.sunColor[0], mood_.sunColor[1], mood_.sunColor[2]};
        bakeOptions.ambientDirectionalAsRedGreen = !mood_.isNight;
        if (mood_.isNight) {
            // ApplyFidParameters(IsNight) selects RGB, replaces the sampled
            // ambient dome with the mood cube base pass, and changes both
            // direct-light sample requests to 25.
            bakeOptions.ambientSampleCount = 1u;
            bakeOptions.directionalSampleCount = 25u;
            bakeOptions.pointLightSampleCount = 25u;
            std::vector<unsigned char> ambientCubeBytes;
            const assets::GameFile ambientCubePath =
                    upload.moodDirectory / "AmbCubeP.dds";
            bool loadedAmbientCube =
                    ReadFileBytes(ambientCubePath, &ambientCubeBytes);
            if (!loadedAmbientCube) {
                loadedAmbientCube = ReadFileBytes(
                        upload.moodDirectory / "AmbCube.dds", &ambientCubeBytes);
            }
            auto decodedAmbientCube = loadedAmbientCube
                    ? DdsFormat::DecodeRgbaCubeMipChains(
                              ambientCubeBytes.data(), ambientCubeBytes.size())
                    : std::nullopt;
            if (!decodedAmbientCube) {
                if (upload.error != nullptr) {
                    *upload.error = "standalone RGB ambient cube could not be decoded from " +
                            upload.moodDirectory.string();
                }
                return false;
            }
            for (std::size_t face = 0u;
                 face < decodedAmbientCube->size(); ++face) {
                auto &destination = bakeOptions.rgbAmbientCubeFaces[face];
                destination.reserve((*decodedAmbientCube)[face].size());
                for (auto &level : (*decodedAmbientCube)[face]) {
                    destination.push_back({
                            level.width, level.height,
                            std::move(level.pixels)});
                }
            }
        }
        bakeOptions.ambientPower = upload.lightMapMood.ambientRenderScale;
        bakeOptions.directionalPower = upload.lightMapMood.directionalRenderScale;
        std::vector<unsigned char> directionalLightBytes;
        forevervalidator::config::DirectionalSceneLight directionalLight;
        std::string directionalLightError;
        const bool extractedDirectionalLight =
                ExtractInstalledDirectionalSceneLight(
                        upload.files, upload.environment, upload.moodName,
                        &directionalLightBytes);
        const bool decodedDirectionalLight = extractedDirectionalLight &&
                forevervalidator::config::DecodeDirectionalSceneLightGbx(
                        directionalLightBytes.data(), directionalLightBytes.size(),
                        &directionalLight, &directionalLightError);
        if (!decodedDirectionalLight && upload.environment == "Stadium") {
            if (upload.error != nullptr) {
                *upload.error = "native directional-light asset could not be decoded";
                if (!directionalLightError.empty()) {
                    *upload.error += ": " + directionalLightError;
                }
            }
            return false;
        }
        if (decodedDirectionalLight) {
            bakeOptions.directionalHalfAngleDegrees =
                    directionalLight.halfAngleDegrees;
        }
        std::vector<unsigned char> pointsInSphereBytes;
        forevervalidator::config::PointsInSphereSampleSet ambientSampleSet;
        std::string pointsInSphereError;
        const bool extractedPointsInSphere = ExtractInstalledPackFile(
                upload.files, upload.environment.c_str(),
                "Techno\\Media\\PointsInSphere\\Std.PointsInSphere.Gbx",
                &pointsInSphereBytes);
        const bool decodedPointsInSphere = extractedPointsInSphere &&
                forevervalidator::config::DecodePointsInSphereGbx(
                        pointsInSphereBytes.data(), pointsInSphereBytes.size(),
                        bakeOptions.ambientSampleCount, 1u,
                        &ambientSampleSet, &pointsInSphereError);
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr,
                         "standalone ambient sphere source pack=%s "
                         "extract=%u bytes=%zu decode=%u error=%s\n",
                         upload.environment.c_str(),
                         extractedPointsInSphere ? 1u : 0u,
                         pointsInSphereBytes.size(),
                         decodedPointsInSphere ? 1u : 0u,
                         pointsInSphereError.c_str());
        }
        if (decodedPointsInSphere) {
            bakeOptions.ambientSamples = std::move(ambientSampleSet.points);
            if (RenderDiagnostics::Get().diagnostics) {
                std::fprintf(stderr,
                             "standalone ambient sphere requested=%u actual=%zu\n",
                             bakeOptions.ambientSampleCount,
                             bakeOptions.ambientSamples.size());
            }
        } else if (upload.environment == "Stadium") {
            if (upload.error != nullptr) {
                *upload.error = "native Stadium ambient sample set could not be decoded";
                if (!pointsInSphereError.empty()) {
                    *upload.error += ": " + pointsInSphereError;
                }
            }
            return false;
        }
        constexpr float Pi = 3.14159265358979323846f;
        const float directionalRadians =
                bakeOptions.directionalHalfAngleDegrees * Pi / 180.0f;
        const float capFraction =
                (1.0f - std::cos(directionalRadians)) * 0.5f;
        if (bakeOptions.directionalHalfAngleDegrees > 19.5f &&
            capFraction > 0.0f) {
            const std::uint32_t requestedSphereCount =
                    static_cast<std::uint32_t>(
                            static_cast<float>(
                                    bakeOptions.directionalSampleCount) /
                            capFraction);
            forevervalidator::config::PointsInSphereSampleSet directionalSet;
            std::string directionalPointsError;
            if (forevervalidator::config::DecodePointsInSphereGbx(
                        pointsInSphereBytes.data(), pointsInSphereBytes.size(),
                        requestedSphereCount, 1u, &directionalSet,
                        &directionalPointsError)) {
                bakeOptions.directionalSphereMaximumCount =
                        directionalSet.maximumCount;
                bakeOptions.directionalSphereSamples =
                        std::move(directionalSet.points);
            } else if (upload.environment == "Stadium") {
                if (upload.error != nullptr) {
                    *upload.error = "native Stadium directional sample set could not "
                            "be decoded";
                    if (!directionalPointsError.empty()) {
                        *upload.error += ": " + directionalPointsError;
                    }
                }
                return false;
            }
        }
        bakeOptions.threadCount = lightMap_.bakeThreadCount;
        bakeOptions.shadowExtentScale = lightMap_.shadowExtentScale;
        if (const char *threads = CACHED_GETENV(
                    "FOREVERVIEWER_STANDALONE_LIGHTMAP_THREADS")) {
            char *end = nullptr;
            const unsigned long parsed = std::strtoul(threads, &end, 10);
            if (end != threads && *end == '\0' && parsed > 0u) {
                bakeOptions.threadCount = static_cast<std::uint32_t>(
                        std::min<unsigned long>(parsed, 64u));
            }
        }
        if (const char *gutterTexels = CACHED_GETENV(
                    "FOREVERVIEWER_STANDALONE_LIGHTMAP_GUTTER_TEXELS")) {
            char *end = nullptr;
            const unsigned long parsed =
                    std::strtoul(gutterTexels, &end, 10);
            if (end != gutterTexels && *end == '\0') {
                bakeOptions.gutterTexelCount = static_cast<std::uint32_t>(
                        std::min<unsigned long>(parsed, 64u));
            }
        }
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr,
                         "standalone light map computation started "
                         "atlas=%u compute=%u directionalAngle=%g "
                         "directionalSphere=%zu\n",
                         upload.lightMapAtlasSize, upload.systemDisplay.lightMapCompute,
                         bakeOptions.directionalHalfAngleDegrees,
                         bakeOptions.directionalSphereSamples.size());
        }
        const std::uint32_t lightMapLevelCount = NativeLightMapMipLevelCount(upload.lightMapAtlasSize);
        const bool packedLightMap = bakeOptions.ambientDirectionalAsRedGreen;
        LightMapBakeRequest bakeRequest;
        bakeRequest.scene = scene_;
        bakeRequest.cachePath = lightMap_.cachePath;
        // Timed runs: a light map missing from the cache fails the load.
        bakeRequest.cacheOnly = CACHED_GETENV("FOREVERVIEWER_LIGHTMAP_NO_BAKE") != nullptr;
        if (const char *capture = CACHED_GETENV("FOREVERVIEWER_STANDALONE_LIGHTMAP_CAPTURE")) {
            bakeRequest.capturePath = capture;
        }
        bakeOptions.gpuChunkMs = lightMap_.bakeInBackground ? 2.0f : 0.0f;
        bakeRequest.options = std::move(bakeOptions);
        UseRuntimeLightMapBake(gpu_->GetDevice(), &bakeRequest);
        const char *background = CACHED_GETENV("FOREVERVIEWER_LIGHTMAP_BACKGROUND");
        const bool bakeInBackground = background != nullptr
                ? std::strcmp(background, "0") != 0 : lightMap_.bakeInBackground;
        std::string bakeDiagnostic;
        std::vector<std::vector<std::uint8_t>> compressedLightMapLevels;
        std::array<int, 3u> constantTexel{};
        const char *constant = CACHED_GETENV("FOREVERVIEWER_LIGHTMAP_CONSTANT");
        if (constant != nullptr && std::strcmp(constant, "neutral") == 0) {
            // The background bake's placeholder: full ambient and sun (packed masks), mid grey (RGB).
            constantTexel = packedLightMap ? std::array<int, 3u>{255, 255, 0} : std::array<int, 3u>{128, 128, 128};
        }
        if (constant != nullptr && (std::strcmp(constant, "neutral") == 0 ||
                                    std::sscanf(constant, "%d,%d,%d", &constantTexel[0], &constantTexel[1],
                                                &constantTexel[2]) == 3)) {
            // Diagnostics: one texel value everywhere ("R,G,B" or "neutral": no baked lighting), nothing baked.
            std::array<std::uint8_t, 3u> texel{};
            for (std::size_t i = 0u; i < 3u; ++i) texel[i] = static_cast<std::uint8_t>(std::clamp(constantTexel[i], 0, 255));
            compressedLightMapLevels = ConstantLightMapLevels(upload.lightMapAtlasSize, texel);
            bakeDiagnostic = "constant light map";
        } else if (bakeInBackground) {
            // Neutral until the bake arrives: full ambient and sun for the
            // packed masks, mid grey for RGB.
            compressedLightMapLevels = ConstantLightMapLevels(upload.lightMapAtlasSize,
                    packedLightMap ? std::array<std::uint8_t, 3u>{255u, 255u, 0u}
                                   : std::array<std::uint8_t, 3u>{128u, 128u, 128u});
            bakeRequest.progressive = true;
            bakeDiagnostic = "standalone light map baking in the background";
            // The job starts with the first frame, once the scene is uploaded.
            pendingLightMapBake_ = std::move(bakeRequest);
        } else {
            LightMapBakeOutput baked;
            if (!RunLightMapBake(bakeRequest, &baked, &bakeDiagnostic)) {
                if (upload.error != nullptr) {
                    *upload.error = "standalone light-map computation failed: " + bakeDiagnostic;
                }
                return false;
            }
            bakeDiagnostic = baked.fromCache ? "standalone light map read from cache"
                                             : "standalone light map baked";
            if (RenderDiagnostics::Get().diagnostics && !baked.fromCache) {
                std::fprintf(stderr, "standalone light map bake wall=%.6fs compress=%.6fs backend=%s\n",
                             baked.bakeSeconds, baked.compressSeconds, baked.backend.c_str());
            }
            preLightMappings_ = std::move(baked.instanceMappings);
            compressedLightMapLevels = std::move(baked.levels);
        }
        if (compressedLightMapLevels.size() != lightMapLevelCount) {
            if (upload.error != nullptr) *upload.error = "standalone light map has the wrong level count";
            return false;
        }
        vk::ImageDesc lightMapDesc;
        lightMapDesc.format = VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        lightMapDesc.width = lightMapDesc.height = upload.lightMapAtlasSize;
        lightMapDesc.mipLevels = lightMapLevelCount;
        lightMap_.texture = gpu_->CreateTexture(lightMapDesc, "light map");
        for (std::size_t level = 0u; level < compressedLightMapLevels.size(); ++level) {
            const auto size = std::max(upload.lightMapAtlasSize >> level, 1u);
            const auto &bytes = compressedLightMapLevels[level];
            gpu_->Upload(lightMap_.texture, static_cast<std::uint32_t>(level), 0u, 0u, 0u, size, size, bytes.data(),
                         bytes.size());
        }
        gpu_->Sampling(lightMap_.texture).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(lightMap_.texture).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        gpu_->Sampling(lightMap_.texture).minFilter = VK_FILTER_LINEAR; gpu_->Sampling(lightMap_.texture).mipmaps = true; gpu_->Sampling(lightMap_.texture).mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        gpu_->Sampling(lightMap_.texture).magFilter = VK_FILTER_LINEAR;
        gpu_->Tex(lightMap_.texture).baseLevel = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::min(upload.lightMapMipSkip,
                                lightMapLevelCount - 1u)));
        gpu_->Tex(lightMap_.texture).maxLevel = lightMapLevelCount - 1u;
        lightMap_.texturePackedAd = packedLightMap;
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr, "%s encoding=%s DXT1 levels=%zu\n",
                         bakeDiagnostic.c_str(),
                         lightMap_.texturePackedAd ? "packed-AD" : "RGB",
                         compressedLightMapLevels.size());
        }
    }
    return true;
}

}  // namespace foreverviewer
