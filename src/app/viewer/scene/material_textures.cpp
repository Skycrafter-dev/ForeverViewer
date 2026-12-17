#include "app/viewer/draw/texture_upload.h"
#include "app/viewer/installed_user_content.h"
#include "app/viewer/mood_image_binding.h"
#include "app/viewer/native_bink_texture.h"
#include "app/viewer/native_dxt_texture.h"
#include "app/viewer/native_height_effects_texture.h"
#include "app/viewer/native_height_normal_texture.h"
#include "app/viewer/native_image_load_failure.h"
#include "app/viewer/native_jpeg_texture.h"
#include "app/viewer/native_scene_texture.h"
#include "app/viewer/native_specular_lut_texture.h"
#include "app/viewer/native_tga_texture.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_texture.h"
#include "app/viewer/scene/installed_assets.h"
#include "app/viewer/scene/material_upload.h"
#include "app/viewer/scene/scene_upload.h"
#include "app/viewer/world_light_binding.h"
#include "app/vk/load_profile.h"
#include "engine/resources/plug_file_img.h"
#include "format/config/system_config_display_gbx_reader.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <unordered_map>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

// The scene's own texture at its index: RGBA with GPU mips, made once.
void Renderer::UploadSceneTexture(std::uint32_t index) {
    const sandbox::PhysicsSandboxRenderTexture &source = scene_->textures[index];
    Texture &texture = textures_[index];
    if (texture.name != 0u || !SceneTextureUsable(source)) {
        return;
    }
    texture.name = UploadSceneTextureRgba(*gpu_, source, true, "scene texture");
    if (texture.name != 0u && source.width > 64u && source.height > 64u) {
        gpu_->Tex(texture.name).baseLevel = static_cast<std::uint32_t>(static_cast<std::int32_t>(options_.textureMipSkipCount));
    }
}

int Renderer::UploadEmbeddedTexture(MaterialUpload &materials, std::uint32_t sourceIndex, bool srgb, std::uint32_t mipSkip, bool mipmapped) {
    const LoadPhase loadPhase("materials/embedded textures");
    if (sourceIndex >= scene_->textures.size()) {
        return std::int32_t{-1};
    }
    if (!srgb && mipmapped && sourceIndex < textures_.size()) UploadSceneTexture(sourceIndex);
    if (!srgb && mipmapped && sourceIndex < textures_.size() &&
        textures_[sourceIndex].name != 0u) {
        return static_cast<std::int32_t>(sourceIndex);
    }
    const auto &source = scene_->textures[sourceIndex];
    if (!SceneTextureUsable(source)) {
        return std::int32_t{-1};
    }
    const std::string key = "embedded:" + std::to_string(sourceIndex) +
            (srgb ? "#s" : "#l") + "#m" + std::to_string(mipSkip) +
            (mipmapped ? "#mips" : "#single");
    const auto cached = materials.installedTextures.find(key);
    if (cached != materials.installedTextures.end()) {
        return cached->second;
    }
    Texture texture;
    if (!mipmapped || mipSkip == 0u || source.width <= 64u || source.height <= 64u) {
        texture.nativeBlendFromOpacityEligible = source.nativeBlendFromOpacityEligible;
    }
    texture.name = UploadSceneTextureRgba(*gpu_, source, mipmapped, "scene texture");
    if (texture.name == 0u) return std::int32_t{-1};
    if (mipmapped && source.width > 64u && source.height > 64u) {
        const std::uint32_t maximumSkip = static_cast<std::uint32_t>(
                std::floor(std::log2(static_cast<double>(
                        std::max(source.width, source.height)))));
        gpu_->Tex(texture.name).baseLevel = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::min(
                                mipSkip, maximumSkip)));
    }
    const std::int32_t index =
            static_cast<std::int32_t>(textures_.size());
    textures_.push_back(texture);
    materials.installedTextures.emplace(key, index);
    return index;
}

bool Renderer::ExtractMaterialTexture(MaterialUpload &materials, const std::string &logicalPath, std::vector<unsigned char> *bytes) {
    return ExtractInstalledPackFile(
                   materials.upload.files, materials.upload.vehicleEnvironment.c_str(),
                   logicalPath.c_str(), bytes) ||
            (materials.upload.vehicleEnvironment != materials.upload.environment &&
             ExtractInstalledPackFile(
                     materials.upload.files, materials.upload.environment.c_str(),
                     logicalPath.c_str(), bytes)) ||
            ExtractInstalledPackFile(
                    materials.upload.files, "Game", logicalPath.c_str(), bytes);
}

int Renderer::UploadBitmapResource(MaterialUpload &materials, const sandbox::PhysicsSandboxMaterialBitmap &bitmap, bool srgb, std::uint32_t mipSkip, bool nativeDxtRows) {
    const LoadPhase loadPhase("materials/bitmaps");
    const bool mipmapped = NativeWorldBitmapUsesMipMaps(
            bitmap.bitmapClassId, bitmap.archivedFlags4c);
    const NativeBitmapMips::Policy bitmapPolicy{
            bitmap.archivedFlags4c, bitmap.archivedFlags50,
            bitmap.archivedFlags54.value_or(0x02000a00u),
            bitmap.archivedBitmapBorderColor, bitmap.archivedMipMapLowerAlpha,
            bitmap.archivedMipAlphaFadeFactors};
    const auto *nativeTgaPolicy = bitmap.bitmapClassId != 0u && bitmap.archivedFlags54
            ? &bitmapPolicy : nullptr;
    if (!mipmapped) mipSkip = 0u;
    // The launcher quality is applied while installed bitmap resources
    // are materialized. At quality zero, the native A01 start-sign
    // diffuse is a 256x256 resource rather than its 2048x2048 source.
    // Filter mode 3 selects native anisotropic keepers. Address flags
    // are independent: Fresnel's 0x1655 remains clamped trilinear.
    // CoastRoad is the captured exception: the live D3D9 draw
    // promotes its archived filter-2 sampler to anisotropic min/mag with
    // max anisotropy 4.
    const bool nativeCoastRoadAnisotropy =
            materials.upload.environment == "Coast" &&
            bitmap.imageSourcePath ==
                    "Coast\\Media\\Texture\\Image\\CoastRoad.dds";
    const bool anisotropic =
            (NativeWorldUsesAnisotropicSampler(bitmap.archivedSamplerFlags) ||
             nativeCoastRoadAnisotropy) &&
            options_.anisotropicSampleCount > 1u;
    const bool dx9FilterModeAnisotropic =
            NativeWorldUsesAnisotropicSampler(bitmap.archivedSamplerFlags);
    const bool normalFromHeight = NativeHeightNormal::Usage(bitmap.archivedFlags4c & 255u);
    const bool effectsFromHeight = NativeHeightEffects::Usage(bitmap.archivedFlags4c & 255u);
    const bool derivedFromHeight = normalFromHeight || effectsFromHeight;
    if (bitmap.fileGenKind == 2u && bitmap.fileGenIntegerParameters.size() >= 3u &&
            !bitmap.fileGenVectorParameters.empty()) {
        const auto &p = bitmap.fileGenIntegerParameters;
        const auto &color = bitmap.fileGenVectorParameters[0];
        std::string key = "#plain:" + bitmap.sourcePath + ':' + std::to_string(p[0]) + ':' +
                std::to_string(p[1]) + ':' + std::to_string(p[2]) + ':' + std::to_string(mipmapped);
        for (const auto value : color) {
            u32 bits;
            std::memcpy(&bits, &value, sizeof(bits));
            key += ':' + std::to_string(bits);
        }
        if (const auto cached = materials.installedTextures.find(key); cached != materials.installedTextures.end())
            return cached->second;
        TextureLoadScope profile(TextureProducer::Generated);
        CPlugFileGen image;
        try { image.GenPlain(color, p[0], p[1], p[2]); }
        catch (const std::length_error &) { return std::int32_t{-1}; }
        if (p[2] != 4u) return std::int32_t{-1};
        Texture texture;
        // GenPlain's pixels are B,G,R,A bytes.
        std::vector<std::uint8_t> rgba(std::size_t(p[0]) * p[1] * 4u);
        const auto *bgra = static_cast<const std::uint8_t *>(image.PixelData());
        for (std::size_t texel = 0u; texel < rgba.size(); texel += 4u) {
            rgba[texel] = bgra[texel + 2u];
            rgba[texel + 1u] = bgra[texel + 1u];
            rgba[texel + 2u] = bgra[texel];
            rgba[texel + 3u] = bgra[texel + 3u];
        }
        texture.name = UploadRgbaTexture(*gpu_, p[0], p[1], rgba.data(), mipmapped, "plain texture");
        // GL's default wrap is repeat, as UploadRgbaTexture's.
        const auto index = static_cast<std::int32_t>(textures_.size());
        textures_.push_back(texture);
        materials.installedTextures.emplace(key, index);
        return index;
    }
    if (bitmap.fileGenKind == 0u && !bitmap.fileGenIntegerParameters.empty()) {
        // A checker generated by CPlugFileGen::GenChecker: an image-less
        // bitmap such as CoastAsphalt's Blend3 samples its 4x4 palette.
        const auto checker = bitmap.fileGenIntegerParameters[0];
        const std::string key = "#checker:" + std::to_string(checker) + ':' + std::to_string(mipmapped);
        if (const auto cached = materials.installedTextures.find(key); cached != materials.installedTextures.end())
            return cached->second;
        TextureLoadScope profile(TextureProducer::Generated);
        CPlugFileGen image;
        image.GenChecker(checker);
        const auto width = static_cast<std::uint32_t>(image.Width());
        const auto height = static_cast<std::uint32_t>(image.Height());
        const auto components = static_cast<std::uint32_t>(image.BytesPerPixel());
        const auto *pixels = static_cast<const std::uint8_t *>(image.PixelData());
        if (width == 0u || height == 0u || pixels == nullptr ||
            (components != 1u && components != 3u && components != 4u)) {
            return std::int32_t{-1};
        }
        // Generated pixels are B,G,R(,A) bytes; one component is luminance.
        std::vector<std::uint8_t> rgba(std::size_t(width) * height * 4u);
        for (std::size_t texel = 0u; texel < std::size_t(width) * height; ++texel) {
            const std::uint8_t *source = pixels + texel * components;
            std::uint8_t *target = rgba.data() + texel * 4u;
            target[0] = components == 1u ? source[0] : source[2];
            target[1] = source[components == 1u ? 0u : 1u];
            target[2] = source[0];
            target[3] = components == 4u ? source[3] : 0xffu;
        }
        Texture texture;
        texture.name = UploadRgbaTexture(*gpu_, width, height, rgba.data(), mipmapped, "checker texture");
        const auto index = static_cast<std::int32_t>(textures_.size());
        textures_.push_back(texture);
        materials.installedTextures.emplace(key, index);
        return index;
    }
    if (!bitmap.imageSourcePath.empty()) {
        const bool nativeRaceAdvertisement =
                bitmap.samplerName == "Diffuse" &&
                bitmap.imageSourcePath ==
                        "Interface\\Advertising\\RaceAd8x1A.dds";
        // The race advertising keeper applies quality reduction despite
        // its narrow 64-pixel axis. A clean native A01 draw binds a
        // physical 128x16 texture whose level zero is byte-for-byte mip
        // 2 of the installed 512x64 RaceAd8x1A.dds.
        const bool nativeStartSignGlow =
                bitmap.samplerName == "Glow" &&
                bitmap.imageSourcePath ==
                        "Stadium\\Media\\Texture\\Image\\"
                        "StadiumStartSignGlow.dds";
        const bool nativeSkyHorizon =
                bitmap.samplerName == "HorizonClouds" &&
                bitmap.imageSourcePath ==
                        "Sky\\Media\\Texture\\Image\\"
                        "CloudsHorizonSunny.dds";
        // The same launcher quality keeps the 64-square start-light
        // atlas at mip 2 (16x16); the general small-texture guard would
        // otherwise leave its sharper source level active.
        const assets::GameFile installedPath = InstalledPath(
                materials.upload.files, bitmap.imageSourcePath);
        const std::uint32_t installedMipSkip =
                nativeRaceAdvertisement
                ? std::min(mipSkip, 2u)
                : nativeStartSignGlow
                ? std::min(mipSkip, 2u) : mipSkip;
        // GameSkin image prefixes need not match the source filename:
        // e.g. GrassFresnel.tga is remapped to the mood's Grass image.
        // Retain the existing filename fallback when no alias is present.
        const assets::GameFile path = bitmap.replacementImage
                ? assets::GameFile::FromText(materials.upload.files, bitmap.replacementImage->path)
                : ResolveMoodImagePath(
                bitmap.imageSourcePath, installedPath,
                materials.upload.moodDirectory, materials.upload.moodImageRemaps);
        const bool direct3dCompressedRows = nativeDxtRows ||
                NativeDxtUsesDirect3dRows(bitmap.imageSourcePath);
        std::string extension = (bitmap.replacementImage &&
                !bitmap.replacementImage->archiveEntry.empty()
                ? std::filesystem::path(bitmap.replacementImage->archiveEntry).extension()
                : path.extension()).string();
        std::transform(extension.begin(), extension.end(),
                       extension.begin(), [](unsigned char value) {
                           return static_cast<char>(std::tolower(value));
                       });
        const bool jpegImage = extension == ".jpg" || extension == ".jpeg";
        const std::string cacheKey = path.string() +
                (bitmap.replacementImage
                        ? "#entry:" + bitmap.replacementImage->archiveEntry
                        : "") +
                (normalFromHeight
                 ? NativeHeightNormalKey(bitmapPolicy, bitmap.archivedBumpScale, bitmap.archivedBumpMipScale)
                 : effectsFromHeight
                 ? NativeHeightEffectsKey(bitmapPolicy, bitmap.archivedBumpScale, bitmap.archivedBumpMipScale)
                 : (srgb ? "#s" : "#l")) + "#m" +
                std::to_string(installedMipSkip) +
                (mipmapped ? "#mips" : "#single") +
                (direct3dCompressedRows ? "#d3d-rows" : "") +
                (nativeTgaPolicy && !derivedFromHeight && !jpegImage && extension != ".dds"
                        ? NativeTgaBitmapKey(bitmapPolicy) : "") +
                (jpegImage ? NativeJpegBitmapKey(
                        bitmap.archivedFlags4c, bitmap.archivedFlags50) : "");
        const auto cached = materials.installedTextures.find(cacheKey);
        if (cached != materials.installedTextures.end()) {
            if (cached->second >= 0 && static_cast<std::size_t>(cached->second) < textures_.size() &&
                textures_[cached->second].video) {
                textures_[cached->second].video->CheckNativeClockBinding(bitmap.archivedFlags54);
            }
            if (anisotropic && cached->second >= 0 &&
                static_cast<std::size_t>(cached->second) <
                        textures_.size()) {
                textures_[cached->second].anisotropic = true;
            }
            return cached->second;
        }
        Texture texture;
        std::vector<unsigned char> bytes;
        bool uploaded = false;
        const bool directVideo = !normalFromHeight && extension == ".bik" &&
                (!bitmap.replacementImage || bitmap.replacementImage->archiveEntry.empty());
        if (directVideo) {
            std::string videoError;
            texture.video = OpenGameVideo(path, &videoError);
            if (texture.video) {
                texture.video->InitializeNativeClock(bitmap.archivedFlags54, texture.video->DecodedFrameTimeMs());
            }
            const auto *firstFrame = texture.video
                    ? texture.video->FrameRgb565(0u, &videoError) : nullptr;
            if (firstFrame != nullptr) {
                uploaded = UploadNativeBinkFrame(*gpu_, texture.video->Width(), texture.video->Height(),
                                                *firstFrame, mipmapped, &texture.name);
                texture.nativeVideoRgb565 = uploaded;
                texture.videoMipmapped = mipmapped;
                texture.videoFrame = 0u;
                texture.nativeBlendFromOpacityEligible = false;
            } else if (texture.video && !bitmap.replacementImage) {
                // Preserve the legacy fallback for unproved alpha formats.
                const auto *rgba = texture.video->Frame(0u, &videoError);
                if (rgba != nullptr) {
                    texture.name = UploadRgbaTexture(*gpu_, texture.video->Width(), texture.video->Height(),
                                                     rgba->data(), false, "video");
                    texture.videoFrame = 0u;
                    uploaded = true;
                }
            }
            if (!uploaded) {
                texture.video.reset();
                if (RenderDiagnostics::Get().diagnostics) {
                    std::fprintf(stderr, "video texture decode failed: %s (%s)\n",
                                 path.c_str(), videoError.c_str());
                }
            }
        } else if (bitmap.replacementImage) {
            const auto &replacement = *bitmap.replacementImage;
            const bool read = replacement.archiveEntry.empty()
                    ? ReadFileBytes(path, &bytes)
                    : ExtractZipFile(path, replacement.archiveEntry, &bytes);
            if (read && effectsFromHeight && UploadNativeHeightEffects(*gpu_, 
                        bytes, bitmapPolicy, bitmap.archivedBumpScale,
                        bitmap.archivedBumpMipScale, mipmapped, installedMipSkip, &texture.name)) {
                uploaded = true;
            } else if (read && !normalFromHeight && bytes.size() >= 4u &&
                ReadU32Le(bytes, 0u) == 0x20534444u) {
                uploaded = UploadDdsBytes(*gpu_, 
                        bytes, srgb, &texture.name, installedMipSkip,
                        nativeRaceAdvertisement || nativeStartSignGlow ||
                                nativeSkyHorizon,
                        nativeRaceAdvertisement || nativeSkyHorizon,
                        direct3dCompressedRows,
                        &texture.nativeBlendFromOpacityEligible,
                        &texture.nativeDxtRows);
            } else if (read && normalFromHeight) {
                uploaded = UploadNativeHeightNormal(*gpu_, 
                        bytes, bitmapPolicy, bitmap.archivedBumpScale,
                        bitmap.archivedBumpMipScale, mipmapped, installedMipSkip, &texture.name);
            } else if (read && jpegImage) {
                uploaded = UploadNativeJpeg(*gpu_, 
                        bytes, bitmap.archivedFlags4c, bitmap.archivedFlags50,
                        mipmapped, installedMipSkip, &texture.name);
                if (uploaded) texture.nativeBlendFromOpacityEligible = false;
            } else if (read) {
                uploaded = UploadTgaBytes(*gpu_, 
                        bytes, srgb, &texture.name, installedMipSkip,
                        &texture.nativeBlendFromOpacityEligible, nativeTgaPolicy, mipmapped);
            }
            if (read && !uploaded && !derivedFromHeight) {
                // A skin image that exists but does not decode (a failed
                // download keeps the server's error page) shows the game's
                // load-failure image, not the block's own.
                const auto pixels = NativeImageLoadFailurePixels();
                texture.name = UploadRgbaTexture(*gpu_, NativeImageLoadFailureSize,
                        NativeImageLoadFailureSize, pixels.data(), mipmapped, "image load failure");
                texture.nativeBlendFromOpacityEligible = false;
                uploaded = true;
            }
        } else if (!normalFromHeight && jpegImage) {
            uploaded = ReadFileBytes(path, &bytes) && UploadNativeJpeg(*gpu_, 
                    bytes, bitmap.archivedFlags4c, bitmap.archivedFlags50,
                    mipmapped, installedMipSkip, &texture.name);
            if (uploaded) texture.nativeBlendFromOpacityEligible = false;
        } else {
            uploaded = effectsFromHeight && extension == ".tga" && ReadFileBytes(path, &bytes) &&
                       UploadNativeHeightEffects(*gpu_, 
                               bytes, bitmapPolicy, bitmap.archivedBumpScale,
                               bitmap.archivedBumpMipScale, mipmapped, installedMipSkip, &texture.name)
                    ? true
                    : (direct3dCompressedRows && extension == ".dds") ||
                            nativeRaceAdvertisement || nativeStartSignGlow ||
                            nativeSkyHorizon
                    ? (ReadFileBytes(path, &bytes) &&
                       UploadDdsBytes(*gpu_, bytes, srgb, &texture.name,
                                      installedMipSkip,
                                      nativeRaceAdvertisement || nativeStartSignGlow || nativeSkyHorizon,
                                      nativeRaceAdvertisement || nativeSkyHorizon,
                                      direct3dCompressedRows,
                                      &texture.nativeBlendFromOpacityEligible,
                                      &texture.nativeDxtRows))
                    : normalFromHeight
                    ? (ReadFileBytes(path, &bytes) &&
                       UploadNativeHeightNormal(*gpu_, 
                               bytes, bitmapPolicy, bitmap.archivedBumpScale,
                               bitmap.archivedBumpMipScale, mipmapped, installedMipSkip, &texture.name))
                    : UploadInstalledTexture(*gpu_, 
                              path, srgb, &texture.name,
                              installedMipSkip, &texture.nativeBlendFromOpacityEligible,
                              nativeTgaPolicy, mipmapped);
        }
        if (!uploaded) {
            bytes.clear();
            bool extracted = ExtractMaterialTexture(materials, 
                    bitmap.imageSourcePath, &bytes);
            std::string ddsFallback = bitmap.imageSourcePath;
            if (!extracted && ddsFallback.size() >= 4u) {
                std::string extension = ddsFallback.substr(
                        ddsFallback.size() - 4u);
                std::transform(extension.begin(), extension.end(),
                               extension.begin(), [](unsigned char value) {
                                   return static_cast<char>(
                                           std::tolower(value));
                               });
                if (extension == ".tga") {
                    ddsFallback.replace(
                            ddsFallback.size() - 4u, 4u, ".dds");
                    extracted = ExtractMaterialTexture(materials, 
                            ddsFallback, &bytes);
                }
            }
            if (effectsFromHeight && extracted && UploadNativeHeightEffects(*gpu_, 
                        bytes, bitmapPolicy, bitmap.archivedBumpScale,
                        bitmap.archivedBumpMipScale, mipmapped, installedMipSkip, &texture.name)) {
                uploaded = true;
            } else if (normalFromHeight && extracted) {
                uploaded = UploadNativeHeightNormal(*gpu_, 
                        bytes, bitmapPolicy, bitmap.archivedBumpScale,
                        bitmap.archivedBumpMipScale, mipmapped, installedMipSkip, &texture.name);
            } else if (extracted && bytes.size() >= 4u &&
                ReadU32Le(bytes, 0u) == 0x20534444u) {
                // Some packed CPlugFileDds payloads retain a legacy .tga
                // logical reference.
                uploaded = UploadDdsBytes(*gpu_, 
                        bytes, srgb, &texture.name, mipSkip,
                        nativeSkyHorizon, nativeSkyHorizon,
                        direct3dCompressedRows, &texture.nativeBlendFromOpacityEligible,
                        &texture.nativeDxtRows);
            } else if (extracted) {
                uploaded = UploadTgaBytes(*gpu_, 
                        bytes, srgb, &texture.name, mipSkip,
                        &texture.nativeBlendFromOpacityEligible, nativeTgaPolicy, mipmapped);
            }
        }
        if (uploaded) {
            if (!mipmapped) {
                gpu_->Tex(texture.name).baseLevel = static_cast<std::uint32_t>(0);
                gpu_->Tex(texture.name).maxLevel = static_cast<std::uint32_t>(0);
                gpu_->Sampling(texture.name).minFilter = VK_FILTER_LINEAR; gpu_->Sampling(texture.name).mipmaps = false;
            }
            const bool nativeCloudAtlas =
                    bitmap.imageSourcePath ==
                            "Clouds\\Media\\Texture\\Image\\"
                            "Cumulus02.dds";
            if (nativeCloudAtlas ||
                bitmap.imageSourcePath.find("StadiumCarPilot") !=
                        std::string::npos) {
                // Both the cloud sprite atlas and the pilot/detail tire
                // atlas use ClampEdge in their captured native draws.
                gpu_->Sampling(texture.name).addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                gpu_->Sampling(texture.name).addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            }
            texture.anisotropic = anisotropic;
            texture.dx9FilterModeAnisotropic =
                    dx9FilterModeAnisotropic;
            const std::int32_t index =
                    static_cast<std::int32_t>(textures_.size());
            textures_.push_back(texture);
            materials.installedTextures.emplace(cacheKey, index);
            if (RenderDiagnostics::Get().diagnostics) {
                std::fprintf(stderr, "texture uploaded: %s (%s)\n",
                             path.c_str(), srgb ? "sRGB" : "linear");
            }
            return index;
        }
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr, "texture upload failed: %s\n",
                         path.c_str());
        }
    }
    const std::int32_t embedded = bitmap.textureIndex
            ? UploadEmbeddedTexture(materials, *bitmap.textureIndex, srgb, mipSkip, mipmapped)
            : std::int32_t{-1};
    if (anisotropic && embedded >= 0 &&
        static_cast<std::size_t>(embedded) < textures_.size()) {
        textures_[embedded].anisotropic = true;
        textures_[embedded].dx9FilterModeAnisotropic =
                dx9FilterModeAnisotropic;
    }
    return embedded;
}

int Renderer::UploadMaterialBitmap(MaterialUpload &materials, const sandbox::PhysicsSandboxMaterialBitmap &bitmap, bool srgb, std::uint32_t mipSkip, bool nativeDxtRows) {
    const auto index = UploadBitmapResource(materials, 
            bitmap, srgb, mipSkip, nativeDxtRows);
    if (&bitmap == materials.outputAlphaBitmap) {
        materials.outputAlphaEligibility = index >= 0
                ? textures_[static_cast<std::size_t>(index)].nativeBlendFromOpacityEligible
                : std::nullopt;
    }
    if (&bitmap == materials.shadowBitmap) materials.shadowTextureIndex = index;
    return index;
}

bool Renderer::NativeBitmapIsDds(const sandbox::PhysicsSandboxMaterialBitmap &bitmap) {
    const std::string &name = bitmap.replacementImage && !bitmap.replacementImage->archiveEntry.empty()
            ? bitmap.replacementImage->archiveEntry
            : bitmap.replacementImage ? bitmap.replacementImage->path : bitmap.imageSourcePath;
    if (name.size() < 4u) return false;
    std::string extension = name.substr(name.size() - 4u);
    for (char &c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return extension == ".dds";
}

int Renderer::NativeRowsTexture(MaterialUpload &materials, const sandbox::PhysicsSandboxMaterialBitmap &bitmap) {
    const std::uint32_t mipSkip = (bitmap.archivedFlags50 & 1u) != 0u ? options_.textureMipSkipCount : 0u;
    const int legacy = UploadMaterialBitmap(materials, bitmap, true, mipSkip);
    if (legacy < 0) return -1;
    {
        const auto &texture = textures_[static_cast<std::size_t>(legacy)];
        if (texture.cube) return -1;
        // A video's frames are uploaded in the game's rows (as images other
        // than DDS) into this texture: the layer reads it as it plays.
        if (texture.video) return legacy;
        if (texture.nativeDxtRows || !NativeBitmapIsDds(bitmap)) return legacy;
    }
    const auto format = gpu_->ImageOf(textures_[static_cast<std::size_t>(legacy)].name).Desc().format;
    if (format >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && format <= VK_FORMAT_BC7_SRGB_BLOCK) {
        const int flipped = UploadMaterialBitmap(materials, bitmap, true, mipSkip, true);
        return flipped >= 0 && textures_[static_cast<std::size_t>(flipped)].nativeDxtRows ? flipped : -1;
    }
    if (const auto found = materials.nativeRowsTextures.find(legacy); found != materials.nativeRowsTextures.end())
        return found->second;
    const int index = NativeRowsCopy(textures_[static_cast<std::size_t>(legacy)].name);
    if (index >= 0) materials.nativeRowsTextures.emplace(legacy, index);
    return index;
}

vk::TextureId Renderer::ReversedRowsTexture(vk::TextureId texture) {
    if (texture == 0u) return 0u;
    auto &source = gpu_->ImageOf(texture);
    const auto format = source.Desc().format;
    if (source.Desc().kind != vk::ImageKind::Tex2D ||
            (format >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && format <= VK_FORMAT_BC7_SRGB_BLOCK)) return 0u;
    const vk::TextureId copy = gpu_->CreateTexture(source.Desc(), "native rows");
    gpu_->Tex(copy).sampling = gpu_->Tex(texture).sampling;
    gpu_->Tex(copy).baseLevel = gpu_->Tex(texture).baseLevel;
    gpu_->Tex(copy).maxLevel = gpu_->Tex(texture).maxLevel;
    gpu_->CopyReversedRows(source, gpu_->ImageOf(copy));
    return copy;
}

int Renderer::NativeRowsCopy(vk::TextureId texture) {
    Texture copy;
    copy.name = ReversedRowsTexture(texture);
    if (copy.name == 0u) return -1;
    copy.nativeDxtRows = true;
    const auto index = static_cast<int>(textures_.size());
    textures_.push_back(std::move(copy));
    return index;
}

int Renderer::UploadCubeBitmap(MaterialUpload &materials, const sandbox::PhysicsSandboxMaterialBitmap &bitmap) {
    if (bitmap.imageSourcePath.empty()) {
        return std::int32_t{-1};
    }
    const assets::GameFile installedPath = InstalledPath(
            materials.upload.files, bitmap.imageSourcePath);
    const assets::GameFile path = bitmap.replacementImage
            ? assets::GameFile::FromText(materials.upload.files, bitmap.replacementImage->path)
            : ResolveMoodImagePath(
            bitmap.imageSourcePath, installedPath,
            materials.upload.moodDirectory, materials.upload.moodImageRemaps, false);
    const std::string cacheKey = path.string() +
            (bitmap.replacementImage
                    ? "#entry:" + bitmap.replacementImage->archiveEntry : "") +
            "#cube";
    const auto cached = materials.installedTextures.find(cacheKey);
    if (cached != materials.installedTextures.end()) {
        return cached->second;
    }
    Texture texture;
    texture.cube = true;
    std::vector<unsigned char> replacementBytes;
    const bool archived = bitmap.replacementImage &&
            !bitmap.replacementImage->archiveEntry.empty();
    bool uploaded = archived
            ? ExtractZipFile(path, bitmap.replacementImage->archiveEntry,
                             &replacementBytes) &&
                    UploadDdsCubeBytes(*gpu_, replacementBytes, true, &texture.name)
            : UploadDdsCube(*gpu_, path, true, &texture.name);
    texture.moodRemapped = uploaded && !bitmap.replacementImage &&
            path != installedPath;
    if (!uploaded) {
        std::vector<unsigned char> bytes;
        uploaded = ExtractMaterialTexture(materials, 
                           bitmap.imageSourcePath, &bytes) &&
                UploadDdsCubeBytes(*gpu_, bytes, true, &texture.name);
    }
    if (!uploaded) {
        return std::int32_t{-1};
    }
    const std::int32_t index =
            static_cast<std::int32_t>(textures_.size());
    textures_.push_back(texture);
    materials.installedTextures.emplace(cacheKey, index);
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr, "cube texture uploaded: %s\n",
                     path.string().c_str());
    }
    return index;
}

int Renderer::UploadGeneratedNormalizationCube(MaterialUpload &materials, const sandbox::PhysicsSandboxMaterialBitmap &bitmap) {
    if (bitmap.fileGenKind != 7u || bitmap.fileGenIntegerParameters.size() < 2u ||
        bitmap.fileGenIntegerParameters[1] != 3u ||
        (bitmap.archivedFlags4c & 0xffffu) != 10u ||
        (bitmap.archivedFlags4c & 0x100000u) != 0u ||
        (bitmap.archivedFlags50 & 0x40000000u) == 0u) {
        return std::int32_t{-1};
    }
    const std::uint32_t size = bitmap.fileGenIntegerParameters[0];
    const auto sampler = NativeWorldSampler(bitmap.archivedSamplerFlags,
            bitmap.archivedFlags4c, bitmap.archivedFlags50,
            bitmap.archivedFlags54.value_or(0u), bitmap.archivedMipMapLodBias,
            bitmap.archivedBitmapMipMapLodBias, bitmap.archivedSamplerBorderColor,
            NativeWorldMaximumFiltering(materials.upload.systemDisplay.anisotropicFilterQuality));
    const std::string cacheKey = "#filegen-normalization-cube:" + std::to_string(size) + ":" +
            std::to_string(sampler.filtering);
    const auto cached = materials.installedTextures.find(cacheKey);
    if (cached != materials.installedTextures.end()) return cached->second;
    Texture texture;
    texture.cube = true;
    if (!UploadNormalizationCube(*gpu_, size, sampler.filtering, &texture.name)) return std::int32_t{-1};
    const std::int32_t index = static_cast<std::int32_t>(textures_.size());
    textures_.push_back(texture);
    materials.installedTextures.emplace(cacheKey, index);
    return index;
}

int Renderer::UploadGeneratedCubeInvHemi(MaterialUpload &materials, const sandbox::PhysicsSandboxMaterialBitmap &bitmap) {
    if (!bitmap.fileGenKind || *bitmap.fileGenKind != 0x13u ||
        bitmap.fileGenIntegerParameters.empty()) {
        return std::int32_t{-1};
    }
    const std::uint32_t size = bitmap.fileGenIntegerParameters[0];
    const std::string cacheKey =
            "#filegen-cube-inv-hemi:" + std::to_string(size);
    const auto cached = materials.installedTextures.find(cacheKey);
    if (cached != materials.installedTextures.end()) {
        return cached->second;
    }
    Texture texture;
    texture.cube = true;
    if (!UploadCubeInvHemi(*gpu_, size, &texture.name)) {
        return std::int32_t{-1};
    }
    const std::int32_t index =
            static_cast<std::int32_t>(textures_.size());
    textures_.push_back(texture);
    materials.installedTextures.emplace(cacheKey, index);
    if (RenderDiagnostics::Get().diagnostics) {
        std::fprintf(stderr,
                     "generated CubeInvHemi uploaded: kind=0x%02x size=%u\n",
                     *bitmap.fileGenKind, size);
    }
    return index;
}

int Renderer::UploadGeneratedVolumeRotate(MaterialUpload &materials, const sandbox::PhysicsSandboxMaterialBitmap &bitmap) {
    if (!bitmap.fileGenKind || *bitmap.fileGenKind != 0x17u || bitmap.fileGenIntegerParameters.size() < 3u)
        return -1;
    const std::uint32_t width = bitmap.fileGenIntegerParameters[0], height = bitmap.fileGenIntegerParameters[1],
            depth = bitmap.fileGenIntegerParameters[2];
    if (width == 0u || height == 0u || depth == 0u || width > 256u || height > 256u || depth > 256u) return -1;
    const std::string cacheKey = "#filegen-volume-rotate:" + std::to_string(width) + "x" + std::to_string(height) +
            "x" + std::to_string(depth);
    if (const auto cached = materials.installedTextures.find(cacheKey); cached != materials.installedTextures.end())
        return cached->second;
    // GenVolumeRotate packs four rotations as 127 * component + 127, chosen
    // by (x + y + z) & 3; the upload to the signed Q8W8V8U8 volume stores
    // the components themselves (-1, 0, 1).
    constexpr std::int8_t rotations[4][4]{{127, 0, 127, 0}, {-127, 0, -127, 0}, {0, 127, 0, -127}, {0, -127, 0, 127}};
    vk::ImageDesc desc;
    desc.kind = vk::ImageKind::Tex3D;
    desc.format = VK_FORMAT_R8G8B8A8_SNORM;
    desc.width = width;
    desc.height = height;
    desc.depth = depth;
    Texture texture;
    texture.name = gpu_->CreateTexture(desc, "rotation volume");
    std::vector<std::int8_t> slice(static_cast<std::size_t>(width) * height * 4u);
    for (std::uint32_t z = 0u; z < depth; ++z) {
        for (std::uint32_t y = 0u; y < height; ++y)
            for (std::uint32_t x = 0u; x < width; ++x)
                std::memcpy(&slice[(static_cast<std::size_t>(y) * width + x) * 4u], rotations[(x + y + z) & 3u], 4u);
        gpu_->Upload(texture.name, 0u, z, 0u, 0u, width, height, slice.data(), slice.size());
    }
    const auto index = static_cast<int>(textures_.size());
    textures_.push_back(std::move(texture));
    materials.installedTextures.emplace(cacheKey, index);
    return index;
}

int Renderer::UploadGeneratedSpecularCube(MaterialUpload &materials, const sandbox::PhysicsSandboxMaterialBitmap &bitmap) {
    if (!bitmap.fileGenKind || *bitmap.fileGenKind != 0x11u ||
        bitmap.fileGenIntegerParameters.empty() ||
        bitmap.fileGenFloatParameters.empty()) {
        return std::int32_t{-1};
    }
    const std::uint32_t size = bitmap.fileGenIntegerParameters[0];
    const float exponent = bitmap.fileGenFloatParameters[0];
    const std::string cacheKey = "#filegen-specular-cube:" +
            std::to_string(size) + ":" + std::to_string(exponent);
    const auto cached = materials.installedTextures.find(cacheKey);
    if (cached != materials.installedTextures.end()) {
        return cached->second;
    }
    Texture texture;
    texture.cube = true;
    if (!UploadSpecularCube(*gpu_, size, exponent, &texture.name)) {
        return std::int32_t{-1};
    }
    const std::int32_t index =
            static_cast<std::int32_t>(textures_.size());
    textures_.push_back(texture);
    materials.installedTextures.emplace(cacheKey, index);
    return index;
}

int Renderer::UploadGeneratedSpecularLut(MaterialUpload &materials, const sandbox::PhysicsSandboxMaterialBitmap &bitmap) {
    if (!bitmap.fileGenKind || *bitmap.fileGenKind != 0x0eu ||
        bitmap.fileGenIntegerParameters.empty() ||
        bitmap.fileGenFloatParameters.empty()) {
        return std::int32_t{-1};
    }
    const std::uint32_t size = bitmap.fileGenIntegerParameters[0];
    const float exponent = bitmap.fileGenFloatParameters[0];
    const std::string cacheKey = NativeGeneratedSpecularLutKey(
            size, exponent, bitmap.archivedFlags4c, bitmap.archivedFlags50);
    const auto cached = materials.installedTextures.find(cacheKey);
    if (cached != materials.installedTextures.end()) {
        return cached->second;
    }
    Texture texture;
    if (!UploadNativeSpecularLut(*gpu_, size, exponent,
            bitmap.archivedFlags4c, bitmap.archivedFlags50, &texture.name)) {
        return std::int32_t{-1};
    }
    const std::int32_t index =
            static_cast<std::int32_t>(textures_.size());
    textures_.push_back(texture);
    materials.installedTextures.emplace(cacheKey, index);
    return index;
}

}  // namespace foreverviewer
