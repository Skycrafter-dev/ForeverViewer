#include "format/materials/material_pack_repository.h"
#include <cctype>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "format/pack/installed/byte_buffer.h"
#include "format/materials/material_archive_decoder.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/pack/installed/scene_descriptor_folder_paths.h"
#include "format/materials/skin_material_remap_catalog.h"
#include <cstdio>
#include <cstdlib>
#include <new>
namespace {

struct StoredMaterialAsset {
    std::string path;
    MaterialSurfaceDefinition surface;
    MaterialRenderDefinition render;
};

std::optional<MaterialAssetDefinition> CopyMaterialAssetDefinition(
        u32 index,
        const StoredMaterialAsset &stored) noexcept {
    try {
        return MaterialAssetDefinition{
                MaterialAssetHandle::FromRepositoryIndex(index),
                stored.surface,
                stored.render};
    } catch (const std::bad_alloc &) {
        return std::nullopt;
    }
}

bool ExtractMaterialBytes(const CPlugFilePack &pack,
                          const std::string &path,
                          ByteBuffer &bytes) {
    if (pack.ExtractPath(path.c_str(), &bytes)) {
        return true;
    }
    const std::size_t slash = path.find_last_of('\\');
    if (slash == std::string::npos) {
        return false;
    }
    const std::string base = path.substr(0u, slash + 1u);
    char hashedPath[512]{};
    return SceneDescriptorFolderPaths::HashFileNameDescriptorPathWithBase(
                   path.c_str(),
                   base.c_str(),
                   hashedPath,
                   sizeof(hashedPath)) &&
           pack.ExtractPath(hashedPath, &bytes);
}

bool HasMaterialArchiveExtension(const std::string &path) {
    constexpr char extension[] = ".material.gbx";
    constexpr std::size_t extensionLength = sizeof(extension) - 1u;
    if (path.size() < extensionLength) {
        return false;
    }
    const std::size_t offset = path.size() - extensionLength;
    for (std::size_t index = 0u; index < extensionLength; ++index) {
        const unsigned char character =
                static_cast<unsigned char>(path[offset + index]);
        if (static_cast<char>(std::tolower(character)) != extension[index]) {
            return false;
        }
    }
    return true;
}

}  // namespace

struct MaterialPackRepository::Impl {
    explicit Impl(CPlugFilePack &sourcePack) : pack(sourcePack) {}

    CPlugFilePack &pack;
    std::vector<StoredMaterialAsset> assets;
    // Each asset's index by its path.
    std::unordered_map<std::string, u32> indices;
    SkinMaterialRemapCatalog remaps;
    bool remapsLoaded = false;

    std::optional<MaterialAssetDefinition> Load(
            const std::string &path) noexcept;
};

std::optional<MaterialAssetDefinition> MaterialPackRepository::Impl::Load(
        const std::string &path) noexcept {
    try {
        const auto found = indices.find(path);
        if (found != indices.end()) {
            return CopyMaterialAssetDefinition(found->second, assets[found->second]);
        }
        if (assets.size() >= UINT32_MAX) {
            return std::nullopt;
        }
        ByteBuffer bytes;
        if (!ExtractMaterialBytes(pack, path, bytes) ||
            bytes.Empty() || bytes.Size() > UINT32_MAX) {
            return std::nullopt;
        }
        std::optional<MaterialSurfaceDefinition> surface =
                DecodeMaterialArchive(
                        bytes.Data(), static_cast<u32>(bytes.Size()));
        if (!surface) {
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                std::fprintf(stderr, "material surface decode failed: %s\n",
                             path.c_str());
            }
            return std::nullopt;
        }
        MaterialRenderDefinition render;
        std::optional<MaterialRenderDefinition> decodedRender =
                DecodeMaterialRenderArchive(pack, path.c_str());
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr, "material render %s: %s\n",
                         decodedRender ? "decoded" : "missing",
                         path.c_str());
        }
        if (decodedRender) {
            render = std::move(*decodedRender);
        }
        assets.push_back({path, *surface, std::move(render)});
        indices.emplace(path, static_cast<u32>(assets.size() - 1u));
        return CopyMaterialAssetDefinition(
                static_cast<u32>(assets.size() - 1u), assets.back());
    } catch (const std::bad_alloc &) {
        return std::nullopt;
    }
}

MaterialPackRepository::MaterialPackRepository(CPlugFilePack &pack)
        : impl_(std::make_unique<Impl>(pack)) {}

MaterialPackRepository::~MaterialPackRepository() = default;

bool MaterialPackRepository::SetDecoration(
        const CPlugFilePack &pack, const std::string &decorationPath) {
    return impl_->remaps.LoadDecoration(pack, decorationPath);
}

std::optional<ResolvedMaterialDefinition> MaterialPackRepository::Resolve(
        std::string_view identifier) {
    if (identifier.empty()) {
        return std::nullopt;
    }
    std::string sourcePath;
    try {
        sourcePath = impl_->pack.PackName();
        sourcePath.append("\\Media\\Material\\");
        sourcePath.append(identifier.data(), identifier.size());
    } catch (const std::bad_alloc &) {
        return std::nullopt;
    }
    return ResolvePath(sourcePath);
}

std::optional<ResolvedMaterialDefinition> MaterialPackRepository::ResolvePath(
        std::string_view plainPath) {
    if (plainPath.empty()) {
        return std::nullopt;
    }
    std::string sourcePath;
    try {
        sourcePath.assign(plainPath.data(), plainPath.size());
    } catch (const std::bad_alloc &) {
        return std::nullopt;
    }
    if (!HasMaterialArchiveExtension(sourcePath)) {
        return std::nullopt;
    }
    std::optional<MaterialAssetDefinition> source = impl_->Load(sourcePath);
    if (!source) {
        return std::nullopt;
    }

    if (!impl_->remapsLoaded) {
        if (!impl_->remaps.Load(impl_->pack)) {
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                std::fprintf(stderr, "material remap catalog failed: %s\n",
                             sourcePath.c_str());
            }
            return std::nullopt;
        }
        impl_->remapsLoaded = true;
    }

    try {
        ResolvedMaterialDefinition resolved;
        resolved.material = *source;
        const std::optional<DecorationTerrainModifierRemapPath> remap =
                impl_->remaps.FindDecorationTerrainModifier(sourcePath);
        if (remap) {
            resolved.remaps.terrainModifierDirt = impl_->Load(remap->target);
        }
        const auto skin = impl_->remaps.FindDecorationSkin(sourcePath);
        if (skin) resolved.remaps.decorationSkin = impl_->Load(skin->target);
        return resolved;
    } catch (const std::bad_alloc &) {
        return std::nullopt;
    }
}
