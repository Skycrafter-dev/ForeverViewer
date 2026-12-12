#include "app/viewer/block_skin_images.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <optional>
#include <tuple>
#include <utility>

#include "app/viewer/installed_user_content.h"

namespace foreverviewer {
namespace {

namespace sandbox = forevervalidator::experimental;
using ReplacementImage = sandbox::PhysicsSandboxMaterialBitmap::ReplacementImage;

std::string ImagePathKey(std::string path) {
    std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c) {
        return c == '\\' ? '/' : static_cast<char>(std::tolower(c));
    });
    return path;
}

std::optional<ReplacementImage> ResolveSkinImage(
        const assets::Provider &files,
        const std::string &skinPath,
        const std::string &prefix) {
    if (prefix.empty()) return std::nullopt;
    const assets::GameFile path = ResolveUserContent(files, skinPath);
    if (path.empty()) return std::nullopt;
    const std::string extension = ImagePathKey(path.extension().string());
    if (extension == ".zip") {
        // SimpleGetPackElem removes the leading '*' and searches by exact,
        // case-insensitive base name and image class, not by material name.
        const std::string baseName = prefix.front() == '*'
                ? prefix.substr(1u) : prefix;
        std::string entry;
        std::vector<unsigned char> bytes;
        if (ExtractZipImageByBaseName(path, baseName, &bytes, &entry)) {
            return ReplacementImage{path.Text(), std::move(entry)};
        }
    } else if ((prefix.front() == '*' || prefix == ".") &&
               (extension == ".dds" || extension == ".tga" ||
                extension == ".jpg" || extension == ".jpeg" ||
                extension == ".bik")) {
        return ReplacementImage{path.Text(), {}};
    }
    return std::nullopt;
}

std::optional<ReplacementImage> ResolveRaceAdvertisementImage(
        const assets::Provider &files,
        const std::string &skinPath) {
    const std::string path = ImagePathKey(skinPath);
    constexpr char Prefix[] = "skins/any/advertisement/advert";
    constexpr char Suffix[] = ".zip";
    constexpr std::size_t PrefixLength = sizeof(Prefix) - 1u;
    constexpr std::size_t SuffixLength = sizeof(Suffix) - 1u;
    if (path.size() != PrefixLength + 1u + SuffixLength ||
        path.compare(0u, PrefixLength, Prefix) != 0 ||
        path.compare(path.size() - SuffixLength, SuffixLength, Suffix) != 0) {
        return std::nullopt;
    }
    const char variant = path[PrefixLength];
    if (variant < '1' || variant > '3') return std::nullopt;
    const char imageVariant = static_cast<char>('A' + variant - '1');
    const assets::GameFile image(
            files, assets::Area::GameData,
            std::string("Interface\\Advertising\\Any+Advertisement#RaceAd2x1") +
                    imageVariant + ".dds");
    if (!image.Exists()) return std::nullopt;
    return ReplacementImage{image.Text(), {}};
}

}  // namespace

std::optional<ReplacementImage> ResolveInstalledBlockSkinImage(
        const assets::Provider &files,
        const sandbox::PhysicsSandboxRenderProvenance &provenance,
        const std::string &imageSourcePath) {
    if (provenance.blockSkinPath.empty()) return std::nullopt;
    if (ImagePathKey(imageSourcePath) == "interface/media/texture/image/advertisement.dds") {
        if (auto image = ResolveRaceAdvertisementImage(files, provenance.blockSkinPath)) return image;
    }
    for (const auto &remap : provenance.blockSkinImageRemaps) {
        if (ImagePathKey(imageSourcePath) == ImagePathKey(remap.sourcePath))
            return ResolveSkinImage(files, provenance.blockSkinPath,
                                    remap.replacementPrefix);
    }
    // The parent skin's images from the parent pack.
    for (const auto &remap : provenance.blockSkinParentImageRemaps) {
        if (ImagePathKey(imageSourcePath) == ImagePathKey(remap.sourcePath))
            return ResolveSkinImage(files, provenance.blockSkinPackDescriptors[1].name,
                                    remap.replacementPrefix);
    }
    return std::nullopt;
}

void ApplyInstalledBlockSkinImages(
        sandbox::PhysicsSandboxRenderScene *scene,
        const assets::Provider &files) {
    if (scene == nullptr) return;
    using ImageKey = std::pair<std::string, std::string>;
    std::map<ImageKey, std::optional<ReplacementImage>> images;
    using Binding = std::tuple<std::uint32_t, std::string, std::string>;
    using MaterialKey = std::pair<std::uint32_t, std::vector<Binding>>;
    std::map<MaterialKey, std::uint32_t> materials;
    for (auto &instance : scene->instances) {
        const auto &provenance = instance.provenance;
        if (instance.dynamicVehicle || provenance.blockSkinPath.empty() ||
            instance.materialIndex >= scene->materials.size()) continue;
        const auto raceAdvertisement = ResolveRaceAdvertisementImage(
                files, provenance.blockSkinPath);
        if (!raceAdvertisement && provenance.blockSkinImageRemaps.empty() &&
            provenance.blockSkinParentImageRemaps.empty()) {
            continue;
        }
        const auto &material = scene->materials[instance.materialIndex];
        std::vector<Binding> bindings;
        for (std::uint32_t index = 0u; index < material.bitmaps.size(); ++index) {
            const auto &bitmap = material.bitmaps[index];
            if (raceAdvertisement &&
                ImagePathKey(bitmap.imageSourcePath) ==
                        "interface/media/texture/image/advertisement.dds") {
                bindings.emplace_back(index, raceAdvertisement->path,
                                      raceAdvertisement->archiveEntry);
                continue;
            }
            // The skin's own remaps, then the parent skin's from the
            // parent pack.
            bool remapped = false;
            for (const auto &[remaps, packPath] :
                 {std::pair{&provenance.blockSkinImageRemaps, &provenance.blockSkinPath},
                  std::pair{&provenance.blockSkinParentImageRemaps, &provenance.blockSkinPackDescriptors[1].name}}) {
                for (const auto &remap : *remaps) {
                    if (ImagePathKey(bitmap.imageSourcePath) !=
                        ImagePathKey(remap.sourcePath)) continue;
                    const ImageKey key{*packPath, remap.replacementPrefix};
                    auto found = images.find(key);
                    if (found == images.end()) {
                        found = images.emplace(key, ResolveSkinImage(
                                files, key.first, key.second)).first;
                    }
                    if (found->second) {
                        bindings.emplace_back(index, found->second->path,
                                              found->second->archiveEntry);
                    }
                    remapped = true;
                    break;
                }
                if (remapped) break;
            }
        }
        if (bindings.empty()) continue;
        MaterialKey key{instance.materialIndex, std::move(bindings)};
        const auto found = materials.find(key);
        if (found != materials.end()) {
            instance.materialIndex = found->second;
            continue;
        }
        auto replacement = material;
        for (const auto &[index, path, entry] : key.second) {
            replacement.bitmaps[index].replacementImage = {path, entry};
        }
        const auto index = static_cast<std::uint32_t>(scene->materials.size());
        scene->materials.push_back(std::move(replacement));
        materials.emplace(std::move(key), index);
        instance.materialIndex = index;
    }
}

}  // namespace foreverviewer
